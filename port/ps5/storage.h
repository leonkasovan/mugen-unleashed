#ifndef MUGEN_PS5_STORAGE_H
#define MUGEN_PS5_STORAGE_H

#define MUGEN_PS5_APP_ROOT "/app0"
#define MUGEN_PS5_INSTALL_ROOT "/data/homebrew/PPSA99141"
#define MUGEN_PS5_EXTERNAL_GAME "/data/mugen-unleashed/mugen"
#define MUGEN_PS5_SANDBOX_STATE "/download0/mugen"
#define MUGEN_PS5_SHARED_STATE "/data/mugen-unleashed/state"

extern const char *MugenPs5_AssetRoot;
extern const char *MugenPs5_SettingsRoot;
extern const char *MugenPs5_PortConfig;

void MugenPs5_BeginAssetIo(const char *phase);
void MugenPs5_EndAssetIo(void);

#endif
