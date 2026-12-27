#ifndef MUGEN_PS5_DIAGNOSTICS_H
#define MUGEN_PS5_DIAGNOSTICS_H

#include <stdio.h>

void MugenPs5_StartupStage(const char *stage);
void MugenPs5_InitDiagnostics(void);
FILE *MugenPs5_EngineLog(void);

#endif
