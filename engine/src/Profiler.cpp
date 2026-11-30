#include "ce/Profiler.h"

#include <SDL3/SDL.h>
#include <cstring>

namespace ce::Profiler {

namespace {
std::vector<Entry> g_entries;
uint64_t g_frameStart = 0;
double   g_frameMs = 0.0, g_avgFrameMs = 0.0;
double   ToMs(uint64_t ticks) { return static_cast<double>(ticks) * 1000.0 / static_cast<double>(SDL_GetPerformanceFrequency()); }
} // namespace

void BeginFrame()
{
    const uint64_t now = SDL_GetPerformanceCounter();
    if (g_frameStart) {
        g_frameMs = ToMs(now - g_frameStart);
        g_avgFrameMs = g_avgFrameMs <= 0.0 ? g_frameMs : g_avgFrameMs * 0.95 + g_frameMs * 0.05;
    }
    g_frameStart = now;
}

void EndFrame()
{
    for (Entry& e : g_entries) {
        e.lastMs = e.accumMs;
        e.avgMs = e.avgMs <= 0.0 ? e.accumMs : e.avgMs * 0.95 + e.accumMs * 0.05;
        e.accumMs = 0.0;
        e.calls = 0;
    }
}

double FrameMs() { return g_frameMs; }
double AvgFrameMs() { return g_avgFrameMs; }

void Add(const char* name, double ms)
{
    for (Entry& e : g_entries)
        if (e.name == name || std::strcmp(e.name, name) == 0) {
            e.accumMs += ms;
            ++e.calls;
            return;
        }
    Entry e;
    e.name = name;
    e.accumMs = ms;
    e.calls = 1;
    g_entries.push_back(e);
}

const std::vector<Entry>& Entries() { return g_entries; }

Scope::Scope(const char* name) : m_name(name), m_start(SDL_GetPerformanceCounter()) {}
Scope::~Scope() { Add(m_name, ToMs(SDL_GetPerformanceCounter() - m_start)); }

} // namespace ce::Profiler
