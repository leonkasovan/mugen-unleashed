// =============================================================
//   SND Converter Tool
//   Converts WAV sounds in M.U.G.E.N SND files to compressed formats
//   using libsndfile.
//   install libsndfile: pacman -S mingw64/mingw-w64-x86_64-libsndfile
// =============================================================
#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <string.h>
#include <sndfile.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <libgen.h>
#include <limits.h>
#ifdef _WIN32
#include <io.h>
#include <share.h>
#define fileno _fileno
#define fdopen _fdopen
#define fstat _fstat
#define stat_struct struct _stat
#else
#include <unistd.h>
#define stat_struct struct stat
#endif

// ---- SND headers (Preserved from original) ----
#pragma pack(push, 1)
typedef struct {
    char signature[12];   // "ElecbyteSnd"
    uint16_t nHiVer;
    uint16_t nLoVer;
    uint32_t cSounds;
    uint32_t oFirst;
    char comment[488];
} Header;

typedef struct {
    uint32_t oNext;
    uint32_t cbSubfile;
    uint32_t nGroup;
    uint32_t nIndex;
} SubfileHeader;
#pragma pack(pop)

// ---- Memory-backed file for libsndfile (Preserved from original) ----
typedef struct {
    const unsigned char* data;
    sf_count_t size;
    sf_count_t pos;
} MemFile;

static sf_count_t mem_get_filelen(void* user_data) {
    return ((MemFile*)user_data)->size;
}
static sf_count_t mem_seek(sf_count_t offset, int whence, void* user_data) {
    MemFile* m = (MemFile*)user_data;
    sf_count_t np = m->pos;
    if (whence == SEEK_SET) np = offset;
    else if (whence == SEEK_CUR) np += offset;
    else if (whence == SEEK_END) np = m->size + offset;
    if (np < 0 || np > m->size) return -1;
    m->pos = np;
    return m->pos;
}
static sf_count_t mem_read(void* ptr, sf_count_t count, void* user_data) {
    MemFile* m = (MemFile*)user_data;
    if (m->pos + count > m->size) count = m->size - m->pos;
    memcpy(ptr, m->data + m->pos, count);
    m->pos += count;
    return count;
}
static sf_count_t mem_write(const void* ptr, sf_count_t count, void* user_data) {
    (void)ptr; (void)user_data; (void)count;
    return 0; // read-only input
}
static sf_count_t mem_tell(void* user_data) {
    return ((MemFile*)user_data)->pos;
}

/* Keep file descriptors in the tool's CRT, not the libsndfile DLL's. */
static sf_count_t file_len(void* user_data) {
    FILE* file = user_data;
    long pos = ftell(file);
    if (pos < 0 || fseek(file, 0, SEEK_END) != 0) return -1;
    long len = ftell(file);
    return fseek(file, pos, SEEK_SET) == 0 ? len : -1;
}
static sf_count_t file_seek(sf_count_t offset, int whence, void* user_data) {
    FILE* file = user_data;
    if (offset < LONG_MIN || offset > LONG_MAX || fseek(file, (long)offset, whence) != 0) return -1;
    return ftell(file);
}
static sf_count_t file_read(void* ptr, sf_count_t count, void* user_data) {
    return fread(ptr, 1, (size_t)count, user_data);
}
static sf_count_t file_write(const void* ptr, sf_count_t count, void* user_data) {
    return fwrite(ptr, 1, (size_t)count, user_data);
}
static sf_count_t file_tell(void* user_data) {
    return ftell(user_data);
}

// =============================================================
//   CORE CONVERSION LOGIC
// =============================================================

/**
 * Generic helper to convert in-memory WAV data to a target format.
 * * @param wavData Raw input bytes
 * @param wavSize Size of input bytes
 * @param outSize Pointer to store the size of the resulting buffer
 * @param targetFormat libsndfile SF_FORMAT_* flags (Container | Codec)
 * @param ext File extension for the temporary file (e.g., "mp3", "flac")
 */
static unsigned char* convert_generic(const unsigned char* wavData, size_t wavSize,
                                      size_t* outSize, int targetFormat, const char* ext) {
    // 1. Setup Input Virtual I/O
    SF_VIRTUAL_IO vio = {
        mem_get_filelen, mem_seek, mem_read, mem_write, mem_tell
    };
    MemFile mem = { wavData, (sf_count_t)wavSize, 0 };

    SF_INFO sfinfo = {0};
    SNDFILE* snd = sf_open_virtual(&vio, SFM_READ, &sfinfo, &mem);
    if (!snd) {
        fprintf(stderr, "libsndfile: failed to decode input WAV\n");
        return NULL;
    }

    // 2. Format Specific Checks (e.g., GSM Requirements)
    int subType = targetFormat & SF_FORMAT_SUBMASK;
    if (subType == SF_FORMAT_GSM610) {
        if (sfinfo.samplerate != 8000 || sfinfo.channels != 1) {
            fprintf(stderr, "Skip: GSM 6.10 requires 8000Hz Mono input (Current: %dHz %dch)\n",
                    sfinfo.samplerate, sfinfo.channels);
            sf_close(snd);
            return NULL;
        }
    }

    /*
     * 3. Encode to a temporary file.
     *
     * Port fix: the name is opened exclusively, so a stale or planted link or
     * file with that name is never written through, and the file is removed
     * on every path below.
     */
    char tmpName[64];
    snprintf(tmpName, sizeof(tmpName), "tmp_convert.%s", ext);
#ifdef _WIN32
    int tfd = -1;
    int open_error = _sopen_s(&tfd, tmpName, _O_CREAT | _O_EXCL | _O_RDWR | _O_BINARY,
                              _SH_DENYRW, _S_IREAD | _S_IWRITE);
#else
    int tfd = open(tmpName, O_CREAT | O_EXCL | O_RDWR, S_IRUSR | S_IWUSR);
    int open_error = tfd < 0 ? errno : 0;
#endif
    if (open_error != 0) {
        fprintf(stderr, "%s: %s\n", tmpName, strerror(open_error));
        sf_close(snd);
        return NULL;
    }
    FILE* tmp = fdopen(tfd, "w+b");
    if (tmp == NULL) {
        perror(tmpName);
#ifdef _WIN32
        _close(tfd);
#else
        close(tfd);
#endif
        remove(tmpName);
        sf_close(snd);
        return NULL;
    }
    SF_INFO outInfo = sfinfo;
    outInfo.format = targetFormat;
    SF_VIRTUAL_IO output_vio = { file_len, file_seek, file_read, file_write, file_tell };
    SNDFILE* out = sf_open_virtual(&output_vio, SFM_WRITE, &outInfo, tmp);
    if (!out) {
        // Specific check for missing MP3 support in library
        if ((targetFormat & SF_FORMAT_SUBMASK) == SF_FORMAT_MPEG_LAYER_III) {
             int err = sf_error(NULL);
             if (err == SF_ERR_UNRECOGNISED_FORMAT) {
                 fprintf(stderr, "Error: Your libsndfile does not support MP3 (need v1.1.0+ with LAME).\n");
             }
        }
        fprintf(stderr, "libsndfile: cannot open encoder for %s: %s\n", ext, sf_strerror(NULL));
        fclose(tmp);
        remove(tmpName);
        sf_close(snd);
        return NULL;
    }

    /*
     * 4. Copy loop. sf_readf_short and sf_writef_short work in frames, and a
     * frame has one sample per channel; the buffer therefore holds
     * sizeof(pcm) / sizeof(pcm[0]) / channels frames. The original always
     * asked for 8192 frames into a two-channel buffer, which a multichannel
     * input overran. Every write is checked, and a read or write error is
     * reported instead of yielding a truncated encode.
     */
    short pcm[8192 * 2];
    sf_count_t frames = (sf_count_t)(sizeof(pcm) / sizeof(pcm[0]) / (size_t)sfinfo.channels);
    sf_count_t read_count;
    int failed = 0;
    if (frames <= 0) {
        failed = 1;
    }
    while (!failed && (read_count = sf_readf_short(snd, pcm, frames)) > 0) {
        if (sf_writef_short(out, pcm, read_count) != read_count) {
            failed = 1;
        }
    }
    if (!failed && read_count < 0) {
        failed = 1;
    }
    if (sf_error(snd) != SF_ERR_NO_ERROR) {
        failed = 1;
    }
    if (sf_close(out) != 0) {
        failed = 1;
    }
    sf_close(snd);

    // 5. Read the encoded file back into memory.
    unsigned char* buf = NULL;
    size_t size = 0;
    long length;
    if (!failed && !ferror(tmp) && fseek(tmp, 0, SEEK_END) == 0 && (length = ftell(tmp)) > 0 &&
        fseek(tmp, 0, SEEK_SET) == 0) {
        size = (size_t)length;
        buf = malloc(size);
        if (buf != NULL && fread(buf, 1, size, tmp) != size) {
            free(buf);
            buf = NULL;
        }
    }
    failed = fclose(tmp) != 0;
    remove(tmpName);

    if (buf == NULL || failed) {
        free(buf);
        fprintf(stderr, "libsndfile: encoding to %s failed\n", ext);
        return NULL;
    }
    *outSize = size;
    return buf;
}

// ---- Wrappers ----

unsigned char* wav_to_ogg(const unsigned char* data, size_t len, size_t* outLen) {
    return convert_generic(data, len, outLen, SF_FORMAT_OGG | SF_FORMAT_VORBIS, "ogg");
}

void print_all_supported_formats(void) {
    int count;
    // 1. Get the number of supported major formats
    sf_command(NULL, SFC_GET_FORMAT_MAJOR_COUNT, &count, sizeof(int));

    printf("Supported Major Formats:\n");
    for (int i = 0; i < count; i++) {
        SF_FORMAT_INFO info;
        info.format = i;
        // 2. Iterate through them to get names and extensions
        sf_command(NULL, SFC_GET_FORMAT_MAJOR, &info, sizeof(info));
        printf("  0x%08x : %s (extension: .%s)\n", info.format, info.name, info.extension);
    }
    printf("\n\n");

    // 3. Get the number of supported sub formats
    sf_command(NULL, SFC_GET_FORMAT_SUBTYPE_COUNT, &count, sizeof(int));

    printf("Supported Sub Formats:\n");
    for (int i = 0; i < count; i++) {
        SF_FORMAT_INFO info;
        info.format = i;
        // 4. Iterate through them to get names and extensions
        sf_command(NULL, SFC_GET_FORMAT_SUBTYPE, &info, sizeof(info));
        printf("  0x%08x : %s (extension: .%s)\n", info.format, info.name, info.extension);
    }
    printf("\n\n");
}

// =============================================================
//   MAIN REBUILDER
// =============================================================

typedef struct {
    const char* workdir;
    double threshold;
    int recursive;
    int verbose;
} Options;

/* Create a new bank without replacing any existing destination. */
static FILE* create_output(const char* path) {
    int fd;
    FILE* out;
#ifdef _WIN32
    /* The legacy Windows CRT does not support fopen's "x" mode. */
    fd = _open(path, _O_WRONLY | _O_CREAT | _O_EXCL | _O_BINARY, _S_IREAD | _S_IWRITE);
#else
    fd = open(path, O_WRONLY | O_CREAT | O_EXCL, 0666);
#endif
    if (fd < 0) return NULL;

#ifdef _WIN32
    out = _fdopen(fd, "wb");
#else
    out = fdopen(fd, "wb");
#endif
    if (out == NULL) {
        int error = errno;
#ifdef _WIN32
        _close(fd);
#else
        close(fd);
#endif
        remove(path);
        errno = error;
    }
    return out;
}

// Process a single SND file
int process_snd_file(const char* input_path, Options opts) {
    // Generate output filename: opt.<basename> in the same directory as input
    char output_path[512];
    char* full_path = input_path ? strdup(input_path) : NULL;
    if (full_path == NULL) {
        return 0;
    }
    
    // Find the last directory separator
    char* last_sep = strrchr(full_path, '/');
    if (!last_sep) last_sep = strrchr(full_path, '\\');
    
    char* basename;
    char dir_path[512];
    
    if (!last_sep) {
        // File in current directory
        basename = full_path;
        snprintf(dir_path, sizeof(dir_path), "%s", ".");
    } else {
        // Extract directory and basename
        basename = last_sep + 1;
        *last_sep = '\0';
        if (strlen(full_path) >= sizeof(dir_path)) {
            fprintf(stderr, "Path too long: %s\n", full_path);
            free(full_path);
            return 0;
        }
        snprintf(dir_path, sizeof(dir_path), "%s", full_path);
    }
    
    // Do not re-encode either current or legacy converter output.
    if (strncmp(basename, "opt.", 4) == 0 || strncmp(basename, "z.", 2) == 0) {
        free(full_path);
        return 0;
    }
    
    // Output goes to the same directory as input
    {
        int n = snprintf(output_path, sizeof(output_path), "%s/opt.%s", dir_path, basename);
        if (n < 0 || (size_t)n >= sizeof(output_path)) {
            fprintf(stderr, "Output path too long: %s/%s\n", dir_path, basename);
            free(full_path);
            return 0;
        }
    }
    free(full_path);

    FILE* in = fopen(input_path, "rb");
    if (!in) {
        perror("File error");
        return 0;
    }

    Header hdr;
    stat_struct input_stat;
    if (fread(&hdr, sizeof(hdr), 1, in) != 1 ||
        memcmp(hdr.signature, "ElecbyteSnd", 11) != 0 ||
        fstat(fileno(in), &input_stat) != 0 ||
        hdr.oFirst < sizeof(Header) || hdr.oFirst > (uint64_t)input_stat.st_size ||
        hdr.cSounds > ((uint64_t)input_stat.st_size - hdr.oFirst) / sizeof(SubfileHeader)) {
        fprintf(stderr, "Not a valid M.U.G.E.N SND file: %s\n", input_path);
        fclose(in);
        return 0;
    }

    /* Validate every chained record before creating the destination. */
    uint32_t nextOffset = hdr.oFirst;
    for (uint32_t i = 0; i < hdr.cSounds; ++i) {
        SubfileHeader sub;
        if (nextOffset < sizeof(Header) ||
            (uint64_t)nextOffset + sizeof(sub) > (uint64_t)input_stat.st_size ||
            fseek(in, nextOffset, SEEK_SET) != 0 ||
            fread(&sub, sizeof(sub), 1, in) != 1 ||
            sub.cbSubfile > (uint64_t)input_stat.st_size - nextOffset - sizeof(sub) ||
            (i + 1 < hdr.cSounds && sub.oNext <= nextOffset) ||
            (i + 1 < hdr.cSounds && sub.oNext > (uint64_t)input_stat.st_size)) {
            fprintf(stderr, "Invalid SND record chain: %s\n", input_path);
            fclose(in);
            return 0;
        }
        nextOffset = sub.oNext;
    }

    /* Keep reading the file we validated. Exclusive creation also refuses
     * a destination that already aliases the input, without using CRT inodes. */
    FILE* out = create_output(output_path);
    if (out == NULL) {
        if (errno == EEXIST)
            fprintf(stderr, "Output already exists: %s\n", output_path);
        else
            perror(output_path);
        fclose(in);
        return 0;
    }
    /*
     * Port fix: the first record is written right after the header, so
     * hdr.oFirst is set to that offset (the original copied the input's
     * first offset, which pointed at wherever the input's first record was).
     * Unexpected end-of-data (an empty input has no oFirst to copy) still
     * leaves a usable header. Every write is checked; a failure removes the
     * partial destination below instead of leaving a corrupt opt.*.snd.
     */
    hdr.oFirst = (uint32_t)sizeof(Header);
    int failed = fwrite(&hdr, sizeof(hdr), 1, out) != 1;

    // if (opts.verbose) {
        printf("Processing: %s -> %s\n", input_path, output_path);
    // }

    nextOffset = hdr.oFirst;
    int count_converted = 0, count_skipped = 0;

    for (uint32_t i = 0; i < hdr.cSounds && !failed; i++) {
        SubfileHeader sub;
        if (fseek(in, (long)nextOffset, SEEK_SET) != 0 ||
            fread(&sub, sizeof(sub), 1, in) != 1) {
            fprintf(stderr, "Invalid SND record chain: %s\n", input_path);
            failed = 1;
            break;
        }

        unsigned char* wavData = sub.cbSubfile != 0 ? malloc(sub.cbSubfile) : NULL;
        if (sub.cbSubfile != 0 && wavData == NULL) {
            fprintf(stderr, "Memory allocation error\n");
            failed = 1;
            break;
        }
        if (sub.cbSubfile != 0 && fread(wavData, sub.cbSubfile, 1, in) != 1) {
            fprintf(stderr, "Short read in SND record: %s\n", input_path);
            free(wavData);
            failed = 1;
            break;
        }

        size_t newSize = 0;
        unsigned char* newData = NULL;

        // Convert to OGG
        if (sub.cbSubfile != 0) {
            newData = wav_to_ogg(wavData, sub.cbSubfile, &newSize);
        }

        SubfileHeader newSub;
        newSub.nGroup = sub.nGroup;
        newSub.nIndex = sub.nIndex;

        // Compression ratio threshold check
        int useConverted = 0;
        double ratio = 1.0;
        if (newData && newSize > 0) {
            ratio = (double)newSize / (double)sub.cbSubfile;
            if (ratio <= opts.threshold) {
                useConverted = 1;
                count_converted++;
            } else {
                count_skipped++;
            }
        } else {
            count_skipped++;
        }

        newSub.cbSubfile = useConverted ? (uint32_t)newSize : sub.cbSubfile;
        {
            /* The next record follows this one: offset of this record (the
             * current output position) + header + payload. */
            long here = ftell(out);
            uint64_t next = (here < 0 ? 0 : (uint64_t)here) + sizeof(SubfileHeader) + newSub.cbSubfile;
            if (here < 0 || next > UINT32_MAX) {
                fprintf(stderr, "Output too large: %s\n", output_path);
                free(wavData);
                free(newData);
                failed = 1;
                break;
            }
            newSub.oNext = (uint32_t)next;
        }

        if (fwrite(&newSub, sizeof(newSub), 1, out) != 1 ||
            (newSub.cbSubfile != 0 &&
             fwrite(useConverted ? newData : wavData, newSub.cbSubfile, 1, out) != 1)) {
            fprintf(stderr, "Write error: %s\n", output_path);
            free(wavData);
            if (newData) free(newData);
            failed = 1;
            break;
        }

        if (opts.verbose) {
            printf("  [%u,%u]: %lu -> %lu bytes (%.1f%%)%s\n",
               sub.nGroup, sub.nIndex,
               (unsigned long)sub.cbSubfile, (unsigned long)newSize, ratio * 100,
               useConverted ? " [converted]" : " [skipped]");
        }

        free(wavData);
        if (newData) free(newData);

        nextOffset = sub.oNext;
    }

    // if (opts.verbose) {
        // Get file size ratio
        fseek(in, 0, SEEK_END);
        long inSize = ftell(in);
        fseek(out, 0, SEEK_END);
        long outSize = ftell(out);
        double totalRatio = inSize > 0 ? (double)outSize / (double)inSize * 100.0 : 0.0;
        printf("\t-> Converted: %d, Skipped: %d\n", count_converted, count_skipped);
        // print original size vs new size
        printf("\t-> Original Size: %lu bytes\n\t-> Converted Size: %lu bytes\n\t-> Overall Ratio: %.1f%%\n\n",
               (unsigned long)inSize, (unsigned long)outSize, totalRatio);
        
    // }

    if (fflush(out) != 0 || fclose(out) != 0) {
        failed = 1;
    }
    fclose(in);
    if (failed) {
        remove(output_path);    /* never leave a truncated bank behind */
        return 0;
    }
    return 1;
}

// Recursively scan directory for *.snd files
void scan_directory(const char* path, Options opts) {
    DIR* dir = opendir(path);
    if (!dir) {
        perror("opendir");
        return;
    }

    struct dirent* entry;
    while ((entry = readdir(dir)) != NULL) {
        if (entry->d_name[0] == '.') continue;

        /* Port fix: a path that does not fit is skipped with a message
         * instead of being truncated into a different file's name. */
        char full_path[1024];
        int needed = snprintf(full_path, sizeof(full_path), "%s/%s", path, entry->d_name);
        if (needed < 0 || (size_t)needed >= sizeof(full_path)) {
            fprintf(stderr, "Path too long, skipped: %s/%s\n", path, entry->d_name);
            continue;
        }

        struct stat st;
        if (stat(full_path, &st) == -1) continue;

        if (S_ISDIR(st.st_mode)) {
            if (opts.recursive) {
                scan_directory(full_path, opts);
            }
        } else if (S_ISREG(st.st_mode)) {
            // Check if file ends with .snd
            int len = strlen(entry->d_name);
            if (len > 4 && strcmp(entry->d_name + len - 4, ".snd") == 0) {
                process_snd_file(full_path, opts);
            }
        }
    }

    closedir(dir);
}

int main(int argc, char** argv) {
    if (argc < 2) {
        printf("Usage: %s <workdir> [options]\n", argv[0]);
        printf("Writes opt.<name>.snd beside each source; skips opt.* and legacy z.* inputs.\n");
        printf("Options:\n");
        printf("  -t <ratio>   Compression ratio threshold (default: 0.30 = 30%%)\n");
        printf("  -r           Recursive directory scan\n");
        printf("  -i           Verbose information\n");
        printf("\nExample: %s ./data -t 0.50 -r -i\n", argv[0]);
        return 1;
    }

    Options opts = {
        .workdir = argv[1],
        .threshold = 0.30,
        .recursive = 0,
        .verbose = 0
    };

    // Parse command-line options
    for (int i = 2; i < argc; i++) {
        if (strcmp(argv[i], "-r") == 0) {
            opts.recursive = 1;
        } else if (strcmp(argv[i], "-i") == 0) {
            opts.verbose = 1;
        } else if (strcmp(argv[i], "-t") == 0 && i + 1 < argc) {
            opts.threshold = atof(argv[++i]);
        }
    }

    // Verify working directory exists
    struct stat st;
    if (stat(opts.workdir, &st) == -1 || !S_ISDIR(st.st_mode)) {
        fprintf(stderr, "Error: Invalid working directory: %s\n", opts.workdir);
        return 1;
    }

    // if (opts.verbose) {
        printf("=== SND Converter ===\n");
        printf("Working directory: %s\n", opts.workdir);
        printf("Compression ratio threshold: %.0f%%\n", opts.threshold * 100);
        printf("Recursive: %s\n", opts.recursive ? "Yes" : "No");
        printf("====================\n\n");
    // }

    scan_directory(opts.workdir, opts);

    // if (opts.verbose) {
        printf("Done!\n");
    // }

    return 0;
}
