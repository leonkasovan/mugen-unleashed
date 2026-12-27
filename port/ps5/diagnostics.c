#include "diagnostics.h"

#include <errno.h>
#include <fcntl.h>
#include <stdarg.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#ifndef MUGEN_PS5_LOG_ROOT
#define MUGEN_PS5_LOG_ROOT "/data/mugen-unleashed"
#endif
#ifndef MUGEN_PS5_SANDBOX_ROOT
#define MUGEN_PS5_SANDBOX_ROOT "/download0"
#endif
#define LOG_ROOT MUGEN_PS5_LOG_ROOT "/logs"
#define SANDBOX_RUNTIME_LOG MUGEN_PS5_SANDBOX_ROOT "/mugen-runtime.log"

int sceKernelDebugOutText(int channel, const char *text) __attribute__((weak));

void MugenPs5_StartupStage(const char *stage)
{
    char message[128];
    int size = snprintf(message, sizeof(message), "MUGEN PS5: %s\n", stage);
    if (size <= 0 || (size_t)size >= sizeof(message)) {
        return;
    }
    if (sceKernelDebugOutText != NULL) {
        sceKernelDebugOutText(0, message);
    }
    int fd = open(MUGEN_PS5_SANDBOX_ROOT "/mugen-bootstrap.log",
                  O_WRONLY | O_CREAT | O_APPEND, 0666);
    if (fd >= 0) {
        (void)write(fd, message, (size_t)size);
        close(fd);
    }
}

static FILE *engine_log;
static FILE *runtime_copy;

FILE *MugenPs5_EngineLog(void)
{
    return engine_log;
}

static int create_run_directory(char *path, size_t size)
{
    time_t now = time(NULL);
    struct tm *utc = gmtime(&now);
    char timestamp[32] = "unknown-time";

    if (utc != NULL) {
        strftime(timestamp, sizeof(timestamp), "%Y%m%dT%H%M%SZ", utc);
    }
    if ((mkdir(MUGEN_PS5_LOG_ROOT, 0777) != 0 && errno != EEXIST) ||
        (mkdir(LOG_ROOT, 0777) != 0 && errno != EEXIST)) {
        return 0;
    }
    /* Reserve a directory so a restart in the same second keeps both runs. */
    for (unsigned int run = 0; run < 1000; ++run) {
        if (snprintf(path, size, "%s/%s-%03u", LOG_ROOT, timestamp, run) >= (int)size) {
            return 0;
        }
        if (mkdir(path, 0777) == 0) {
            return 1;
        }
        if (errno != EEXIST) {
            return 0;
        }
    }
    return 0;
}

/* The persistent file receives stdout and stderr directly. Linked stdio calls
 * below also copy to the sandbox. Keeping the persistent stream unbuffered
 * avoids depending on another thread or a normal exit to collect crash logs. */
void MugenPs5_InitDiagnostics(void)
{
    char dir[256];
    char runtime_path[sizeof(dir) + sizeof("/mugen-runtime.log")];
    char engine_path[sizeof(dir) + sizeof("/mugen.log")];
    const char *runtime_destination = SANDBOX_RUNTIME_LOG;
    FILE *probe;

    MugenPs5_StartupStage("opening runtime logs");
    if (create_run_directory(dir, sizeof(dir))) {
        snprintf(engine_path, sizeof(engine_path), "%s/mugen.log", dir);
        snprintf(runtime_path, sizeof(runtime_path), "%s/mugen-runtime.log", dir);
        engine_log = fopen(engine_path, "wb");
        if (engine_log != NULL) {
            setvbuf(engine_log, NULL, _IONBF, 0);
            fprintf(engine_log, "MUGEN PS5 run %s\n", dir);
        }
        probe = fopen(runtime_path, "wb");
        if (probe != NULL) {
            fclose(probe);
            runtime_destination = runtime_path;
            runtime_copy = fopen(SANDBOX_RUNTIME_LOG, "wb");
            if (runtime_copy != NULL) {
                setvbuf(runtime_copy, NULL, _IONBF, 0);
            }
        }
    }
    if (runtime_destination != runtime_path) {
        probe = fopen(SANDBOX_RUNTIME_LOG, "wb");
        if (probe == NULL) {
            MugenPs5_StartupStage("runtime log destinations unavailable");
            return;
        }
        fclose(probe);
    }
    if (freopen(runtime_destination, "ab", stdout) != NULL) {
        setvbuf(stdout, NULL, _IONBF, 0);
    }
    if (freopen(runtime_destination, "ab", stderr) != NULL) {
        setvbuf(stderr, NULL, _IONBF, 0);
    }
    fprintf(stderr, "MUGEN PS5 runtime log: %s\n", runtime_destination);
    if (runtime_destination != runtime_path) {
        fputs("Persistent runtime logging requires write access to " LOG_ROOT ".\n", stderr);
    }
}

int __real_vfprintf(FILE *, const char *, va_list);
int __real_fputs(const char *, FILE *);
int __real_fputc(int, FILE *);
size_t __real_fwrite(const void *, size_t, size_t, FILE *);

static FILE *copy_for(FILE *stream)
{
    return stream == stdout || stream == stderr ? runtime_copy : NULL;
}

int __wrap_vfprintf(FILE *stream, const char *format, va_list args)
{
    FILE *copy = copy_for(stream);
    va_list duplicate;
    va_copy(duplicate, args);
    int result = __real_vfprintf(stream, format, args);
    if (copy != NULL) {
        __real_vfprintf(copy, format, duplicate);
    }
    va_end(duplicate);
    return result;
}

int __wrap_fprintf(FILE *stream, const char *format, ...)
{
    va_list args;
    va_start(args, format);
    int result = __wrap_vfprintf(stream, format, args);
    va_end(args);
    return result;
}

int __wrap_vprintf(const char *format, va_list args)
{
    return __wrap_vfprintf(stdout, format, args);
}

int __wrap_printf(const char *format, ...)
{
    va_list args;
    va_start(args, format);
    int result = __wrap_vfprintf(stdout, format, args);
    va_end(args);
    return result;
}

int __wrap_fputs(const char *text, FILE *stream)
{
    FILE *copy = copy_for(stream);
    int result = __real_fputs(text, stream);
    if (copy != NULL) {
        __real_fputs(text, copy);
    }
    return result;
}

int __wrap_fputc(int ch, FILE *stream)
{
    FILE *copy = copy_for(stream);
    int result = __real_fputc(ch, stream);
    if (copy != NULL) {
        __real_fputc(ch, copy);
    }
    return result;
}

int __wrap_putchar(int ch)
{
    return __wrap_fputc(ch, stdout);
}

int __real_puts(const char *);

int __wrap_puts(const char *text)
{
    int result = __real_puts(text);
    if (runtime_copy != NULL) {
        __wrap_fprintf(runtime_copy, "%s\n", text);
    }
    return result;
}

size_t __wrap_fwrite(const void *data, size_t size, size_t count, FILE *stream)
{
    FILE *copy = copy_for(stream);
    size_t result = __real_fwrite(data, size, count, stream);
    if (copy != NULL) {
        __real_fwrite(data, size, count, copy);
    }
    return result;
}
