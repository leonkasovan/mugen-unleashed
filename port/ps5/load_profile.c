#include "load_profile.h"

#include <glad.h>
#include <SDL.h>
#include <stdatomic.h>
#include <stdio.h>
#include <string.h>

typedef struct LoadSample {
    uint64_t ticks;
    unsigned int calls;
} LoadSample;

static _Atomic SDL_threadID owner;
static struct {
    const char *phase;
    const char *asset;
    uint64_t started;
    LoadSample samples[PS5_LOAD_METRIC_COUNT];
} profile;

int MugenPs5_LoadBegin(const char *phase, const char *asset)
{
    SDL_threadID idle = 0;
    if (!atomic_compare_exchange_strong(&owner, &idle, SDL_ThreadID())) {
        return 0;
    }
    memset(&profile, 0, sizeof(profile));
    profile.phase = phase;
    profile.asset = asset;
    profile.started = SDL_GetPerformanceCounter();
    return 1;
}

uint64_t MugenPs5_LoadTick(void)
{
    SDL_threadID thread = atomic_load_explicit(&owner, memory_order_relaxed);
    return thread != 0 && thread == SDL_ThreadID() ? SDL_GetPerformanceCounter() : 0;
}

void MugenPs5_LoadRecord(MugenPs5LoadMetric metric, uint64_t started)
{
    if (started != 0) {
        LoadSample *sample = &profile.samples[metric];
        sample->ticks += SDL_GetPerformanceCounter() - started;
        ++sample->calls;
    }
}

void MugenPs5_LoadEnd(int active, int complete_gl)
{
    static const char *const metrics[] = {
        "cpu_decode", "texture_upload", "texture_allocate", "readback",
        "window", "context", "gl_loader", "calibration", "shaders",
    };
    if (!active) {
        return;
    }

    const uint64_t submitted = SDL_GetPerformanceCounter();
    const int finish = complete_gl && glFinish != NULL && SDL_GL_GetCurrentContext() != NULL;
    uint64_t finish_ticks = 0;
    if (finish) {
        /* One completion boundary per phase, like the cubes finish profile.
         * No per-texture wait: the driver can still batch the uploads. */
        const uint64_t started = SDL_GetPerformanceCounter();
        glFinish();
        finish_ticks = SDL_GetPerformanceCounter() - started;
    }
    const double ms = 1000.0 / (double)SDL_GetPerformanceFrequency();
    char details[448];
    size_t used = 0;
    for (unsigned int i = 0; i < PS5_LOAD_METRIC_COUNT; ++i) {
        const LoadSample *sample = &profile.samples[i];
        const int count = snprintf(details + used, sizeof(details) - used,
                                    " %s_ms=%.3f %s_calls=%u", metrics[i],
                                    (double)sample->ticks * ms, metrics[i], sample->calls);
        if (count < 0 || (size_t)count >= sizeof(details) - used) {
            break;
        }
        used += (size_t)count;
    }
    details[used] = '\0';
    fprintf(stderr, "[ps5-load] phase=%s asset=\"%s\" work_ms=%.3f gpu_finish_ms=%.3f gpu_finish_calls=%d%s\n",
            profile.phase, profile.asset != NULL ? profile.asset : "",
            (double)(submitted - profile.started) * ms, (double)finish_ticks * ms, finish, details);
    atomic_store(&owner, 0);
}
