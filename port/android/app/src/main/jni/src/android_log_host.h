#ifndef MUGEN_ANDROID_LOG_HOST_H
#define MUGEN_ANDROID_LOG_HOST_H

/*
 * <android/log.h> for a non-Android host.
 *
 * port/android/app/src/main/jni/src/android_folder.c builds for the APK and
 * for the Linux host suite in port/android/tests (the engine calls into it on
 * every ANDROID_PORT build). The NDK header is the real one wherever the NDK
 * is used; this supplies the same two entry points on a desktop host so that
 * shared file compiles unchanged. Messages go to stderr.
 */
#include <stdarg.h>
#include <stdio.h>

typedef enum android_LogPriority {
    ANDROID_LOG_UNKNOWN = 0,
    ANDROID_LOG_DEFAULT,
    ANDROID_LOG_VERBOSE,
    ANDROID_LOG_DEBUG,
    ANDROID_LOG_INFO,
    ANDROID_LOG_WARN,
    ANDROID_LOG_ERROR,
    ANDROID_LOG_FATAL,
    ANDROID_LOG_SILENT
} android_LogPriority;

static inline int __android_log_print(int prio, const char *tag, const char *fmt, ...)
{
    va_list ap;
    int n;

    (void)prio;
    va_start(ap, fmt);
    n = fprintf(stderr, "%s: ", tag != NULL ? tag : "");
    n += vfprintf(stderr, fmt, ap);
    n += fputc('\n', stderr);
    va_end(ap);
    return n;
}

static inline int __android_log_write(int prio, const char *tag, const char *text)
{
    return __android_log_print(prio, tag, "%s", text);
}

#endif /* MUGEN_ANDROID_LOG_HOST_H */
