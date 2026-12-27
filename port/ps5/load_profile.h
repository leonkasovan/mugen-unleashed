#ifndef MUGEN_PS5_LOAD_PROFILE_H
#define MUGEN_PS5_LOAD_PROFILE_H

#include <stdint.h>

typedef enum MugenPs5LoadMetric {
    PS5_LOAD_DECODE,
    PS5_LOAD_UPLOAD,
    PS5_LOAD_ALLOCATE,
    PS5_LOAD_READBACK,
    PS5_LOAD_WINDOW,
    PS5_LOAD_CONTEXT,
    PS5_LOAD_LOADER,
    PS5_LOAD_CALIBRATION,
    PS5_LOAD_SHADERS,
    PS5_LOAD_METRIC_COUNT
} MugenPs5LoadMetric;

int MugenPs5_LoadBegin(const char *phase, const char *asset);
void MugenPs5_LoadEnd(int active, int complete_gl);
uint64_t MugenPs5_LoadTick(void);
void MugenPs5_LoadRecord(MugenPs5LoadMetric metric, uint64_t started);

#endif
