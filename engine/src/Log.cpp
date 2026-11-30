#include "ce/Log.h"

namespace ce {
void InitLog(bool verbose)
{
    SDL_SetLogPriority(SDL_LOG_CATEGORY_APPLICATION, verbose ? SDL_LOG_PRIORITY_VERBOSE : SDL_LOG_PRIORITY_INFO);
    SDL_SetLogPriority(SDL_LOG_CATEGORY_GPU, verbose ? SDL_LOG_PRIORITY_VERBOSE : SDL_LOG_PRIORITY_WARN);
}
}
