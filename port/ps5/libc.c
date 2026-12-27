#include "storage.h"

#include <errno.h>
#include <stdint.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <time.h>
#include <unistd.h>

struct tm *localtime_r(const time_t *time, struct tm *result)
{
    static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
    pthread_mutex_lock(&lock);
    const struct tm *value = localtime(time);
    if (value != NULL) {
        *result = *value;
    }
    pthread_mutex_unlock(&lock);
    return value == NULL ? NULL : result;
}

static int open_temporary(char path[L_tmpnam])
{
    static atomic_uint sequence;
    for (unsigned attempt = 0; attempt < 256; ++attempt) {
        unsigned n = atomic_fetch_add_explicit(&sequence, 1, memory_order_relaxed);
        if (snprintf(path, L_tmpnam, "%s/tmp-%ld-%u", MugenPs5_SettingsRoot,
                     (long)getpid(), n) >= L_tmpnam) {
            errno = ENAMETOOLONG;
            return -1;
        }
        int fd = open(path, O_RDWR | O_CREAT | O_EXCL, 0600);
        if (fd >= 0 || errno != EEXIST) {
            return fd;
        }
    }
    errno = EEXIST;
    return -1;
}

FILE *tmpfile(void)
{
    char name[L_tmpnam];
    int fd = open_temporary(name);
    if (fd < 0) {
        return NULL;
    }
    if (unlink(name) != 0) {
        int error = errno;
        close(fd);
        errno = error;
        return NULL;
    }
    FILE *file = fdopen(fd, "w+b");
    if (file == NULL) {
        int error = errno;
        close(fd);
        errno = error;
    }
    return file;
}

/* Lua expects a name it can reopen. Reserve it exclusively before returning. */
char *tmpnam(char *name)
{
    static char shared[L_tmpnam];
    if (name == NULL) {
        name = shared;
    }
    int fd = open_temporary(name);
    if (fd < 0) {
        return NULL;
    }
    if (close(fd) != 0) {
        return NULL;
    }
    return name;
}

/* The PS5 title has no child-process or hard-link workflow. The native
 * application kernel ABI lacks these calls. Config publication handles
 * ENOSYS by exclusively creating the destination. */
pid_t __wrap_fork(void)
{
    errno = ENOSYS;
    return -1;
}

int __wrap_link(const char *source, const char *destination)
{
    (void)source;
    (void)destination;
    errno = ENOSYS;
    return -1;
}

extern int sceKernelUsleep(uint32_t microseconds);
extern int sceSystemServiceLoadExec(const char *path, const char *argv[]);

/* The shell owns application termination. Falling through to the ordinary
 * libc process-exit syscall can raise SIGSYS inside the title sandbox. */
static _Noreturn void exit_to_shell(int status)
{
    static atomic_flag requested = ATOMIC_FLAG_INIT;

    if (!atomic_flag_test_and_set(&requested)) {
        fprintf(stderr, "MUGEN PS5: asking the shell to exit (status %d)\n", status);
        fflush(NULL);
        int result = sceSystemServiceLoadExec("exit", NULL);
        if (result < 0) {
            fprintf(stderr, "MUGEN PS5: shell exit request failed (0x%08x)\n",
                    (unsigned int)result);
        }
    }
    /* The service can return before the shell has unloaded the title. */
    for (;;) {
        sceKernelUsleep(100000);
    }
}

_Noreturn void catchReturnFromMain(int status)
{
    exit_to_shell(status);
}

_Noreturn void __wrap_exit(int status)
{
    exit_to_shell(status);
}

_Noreturn void __wrap__exit(int status)
{
    exit_to_shell(status);
}
