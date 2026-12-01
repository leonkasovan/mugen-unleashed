#ifndef MUGEN_ASSETIO_H
#define MUGEN_ASSETIO_H

#include <stdio.h>

/*
 * Asset I/O (port addition; docs/FILE_IO_PLAN.md).
 *
 * The engine reads two kinds of file and they do not have the same rules:
 *
 *   - assets (characters, stages, motifs, fonts, sounds, scripts) are looked
 *     up through the game tree and may come from a mounted, read-only asset
 *     pack;
 *   - everything the engine owns or writes (data/mugen.cfg, the platform
 *     overlay, cmdline, saves, logs, screenshots) is a native file and stays
 *     one. Nothing here routes those through a pack.
 *
 * A loose file always wins over the pack, and the pack is consulted only when
 * the loose open failed, so a build with no pack mounted behaves exactly as it
 * did before this layer existed.
 *
 * AssetFile is a plain read handle. Native handles wrap a FILE *; packed ones
 * wrap a PhysicsFS handle and are binary underneath, so the text translation
 * the engine expects from "rt" is done by the caller (src/stream.c) rather than
 * by the backend.
 */

typedef struct AssetFile AssetFile;

/* Names the pack the next AssetIO_Startup mounts. "" clears it. */
void AssetIO_SetPackPath(const char *path);
const char *AssetIO_PackPath(void);

/*
 * Initialises the layer and mounts the requested pack. Returns 1 when there is
 * nothing to mount or the mount succeeded, 0 when it failed; AssetIO_Error()
 * then says why. A build without MUGEN_PHYSFS reports the request as an error
 * instead of ignoring it, so a missing capability cannot look like a missing
 * file.
 */
int AssetIO_Startup(void);
void AssetIO_Shutdown(void);

/* 1 while a pack is mounted. */
int AssetIO_PackActive(void);
const char *AssetIO_Error(void);

/*
 * 1 when the path can be opened for reading, loose or packed; 0 otherwise.
 * Like the File_Exists it replaces, an unreadable file counts as absent.
 */
int AssetIO_Exists(const char *path);

/*
 * Opens path for reading. The loose file is tried first, with `mode` handed to
 * fopen unchanged; the pack answers only when that failed. Returns NULL when
 * neither has it.
 */
AssetFile *AssetIO_Open(const char *path, const char *mode);

int AssetFile_IsPacked(const AssetFile *file);
/* Bytes read: > 0, 0 at end of file, -1 on a read error. */
long AssetFile_Read(void *buf, long size, AssetFile *file);
/* fseek semantics; returns 0 on success. */
int AssetFile_Seek(AssetFile *file, long offset, int origin);
long AssetFile_Tell(AssetFile *file);
long AssetFile_Size(AssetFile *file);
int AssetFile_Eof(const AssetFile *file);
int AssetFile_Error(const AssetFile *file);
void AssetFile_Close(AssetFile *file);

/*
 * Takes the FILE * out of a native handle and frees the wrapper, so a caller
 * that wants stdio can keep the descriptor it already opened instead of
 * reopening by path. Returns NULL for a packed handle (the file has no
 * descriptor) and leaves that handle untouched.
 */
FILE *AssetFile_DetachFile(AssetFile *file);

#endif /* MUGEN_ASSETIO_H */
