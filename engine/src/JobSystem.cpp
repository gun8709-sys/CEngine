#include "ce/JobSystem.h"

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <mutex>
#include <thread>
#include <vector>

namespace ce::Jobs {

namespace {

thread_local bool t_inJob = false; // 중첩 ParallelFor 는 현재 스레드에서 바로 실행 (작업 스레드는 항상 true)

// 조각 가져가기는 짧은 뮤텍스로 보호한다 (조각 수가 수십 개라 비용이 작고, 작업 교체 경쟁이 없다).
// 끝난 조각 수가 전체와 같아지면 어떤 스레드도 fn 을 더 만지지 않으므로 호출자가 돌아가도 안전하다.
struct Pool
{
    std::vector<std::thread> threads;
    std::mutex               wakeMutex;
    std::condition_variable  wakeCv;
    std::atomic<uint64_t>    generation{ 0 };
    bool                     stop = false;

    std::mutex   jobMutex;
    const std::function<void(uint32_t, uint32_t)>* fn = nullptr;
    uint64_t     jobGen = 0;
    uint32_t     count = 0, grain = 1, chunks = 0, nextChunk = 0;
    std::atomic<uint32_t> doneChunks{ 0 };

    bool Claim(uint64_t gen, uint32_t& begin, uint32_t& end, const std::function<void(uint32_t, uint32_t)>*& f)
    {
        std::lock_guard<std::mutex> lk(jobMutex);
        if (jobGen != gen || nextChunk >= chunks) return false;
        const uint32_t c = nextChunk++;
        begin = c * grain;
        end = begin + grain < count ? begin + grain : count;
        f = fn;
        return true;
    }
    void Work(uint64_t gen)
    {
        uint32_t b, e;
        const std::function<void(uint32_t, uint32_t)>* f;
        while (Claim(gen, b, e, f)) {
            (*f)(b, e);
            doneChunks.fetch_add(1, std::memory_order_release);
        }
    }
    void WorkerMain()
    {
        t_inJob = true;
        uint64_t seen = 0;
        for (;;) {
            // 프레임 안에서 작업이 연달아 오므로 잠깐 기다려 본 뒤 잠든다 (깨우기 지연 줄이기)
            const auto spinEnd = std::chrono::steady_clock::now() + std::chrono::microseconds(300);
            while (generation.load(std::memory_order_acquire) == seen && std::chrono::steady_clock::now() < spinEnd)
                std::this_thread::yield();
            if (generation.load(std::memory_order_acquire) == seen) {
                std::unique_lock<std::mutex> lk(wakeMutex);
                wakeCv.wait(lk, [&] { return stop || generation.load(std::memory_order_acquire) != seen; });
                if (stop) return;
            }
            seen = generation.load(std::memory_order_acquire);
            Work(seen);
        }
    }
    void Start()
    {
        const unsigned hw = std::thread::hardware_concurrency();
        const unsigned n = hw > 1 ? (hw - 1 < 31 ? hw - 1 : 31) : 0;
        for (unsigned i = 0; i < n; ++i) threads.emplace_back([this] { WorkerMain(); });
    }
    ~Pool() { StopAll(); }
    void StopAll()
    {
        {
            std::lock_guard<std::mutex> lk(wakeMutex);
            stop = true;
        }
        wakeCv.notify_all();
        for (auto& t : threads)
            if (t.joinable()) t.join();
        threads.clear();
    }
};

Pool& P()
{
    static Pool* pool = [] {
        auto* p = new Pool();
        p->Start();
        return p;
    }();
    return *pool;
}

std::mutex        g_submitMutex;   // 동시에 하나의 작업만

} // namespace

uint32_t WorkerCount() { return static_cast<uint32_t>(P().threads.size()); }

uint32_t ChunkCount(uint32_t count, uint32_t grain) { return grain ? (count + grain - 1) / grain : 0; }

uint32_t PickGrain(uint32_t count, uint32_t minGrain)
{
    const uint32_t target = (WorkerCount() + 1) * 4;
    const uint32_t g = (count + target - 1) / target;
    return g > minGrain ? g : (minGrain ? minGrain : 1);
}

void ParallelFor(uint32_t count, uint32_t grain, const std::function<void(uint32_t, uint32_t)>& fn)
{
    if (count == 0) return;
    if (grain == 0) grain = 1;
    const uint32_t chunks = ChunkCount(count, grain);
    Pool& p = P();
    if (chunks <= 1 || p.threads.empty() || t_inJob) {
        for (uint32_t b = 0; b < count; b += grain) fn(b, b + grain < count ? b + grain : count);
        return;
    }
    std::lock_guard<std::mutex> submit(g_submitMutex);
    uint64_t gen;
    {
        std::lock_guard<std::mutex> lk(p.jobMutex);
        gen = p.jobGen + 1;
        p.fn = &fn;
        p.count = count;
        p.grain = grain;
        p.chunks = chunks;
        p.nextChunk = 0;
        p.doneChunks.store(0, std::memory_order_relaxed);
        p.jobGen = gen;
    }
    {
        std::lock_guard<std::mutex> lk(p.wakeMutex);
        p.generation.store(gen, std::memory_order_release);
    }
    p.wakeCv.notify_all();
    t_inJob = true;
    try {
        p.Work(gen);
    } catch (...) {
        // 호출 스레드 조각이 예외: 남은 조각은 취소(완료로 계산)하고, 워커가 잡고 있는 조각이 끝난 뒤에 되던진다
        // (fn·캡처가 스택에서 풀리기 전에 워커가 손을 떼야 한다)
        {
            std::lock_guard<std::mutex> lk(p.jobMutex);
            const uint32_t skipped = p.chunks - p.nextChunk;
            p.nextChunk = p.chunks;
            p.doneChunks.fetch_add(skipped + 1, std::memory_order_release); // +1: 예외 난 조각
        }
        t_inJob = false;
        while (p.doneChunks.load(std::memory_order_acquire) < chunks) std::this_thread::yield();
        throw;
    }
    t_inJob = false;
    while (p.doneChunks.load(std::memory_order_acquire) < chunks) std::this_thread::yield();
}

void Shutdown() { P().StopAll(); }

} // namespace ce::Jobs
