#include "git_native.h"

#include <errno.h>
#include <limits.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/reent.h>
#include <sys/time.h>
#include <time.h>
#include <unistd.h>

void *solar_os_memory_alloc(size_t bytes, solar_os_memory_class_t memory_class, const char *tag)
{
    return solar_os_git_native.memory->alloc_class(bytes, memory_class, tag);
}

void *solar_os_memory_calloc(size_t count, size_t bytes, solar_os_memory_class_t memory_class, const char *tag)
{
    return solar_os_git_native.memory->calloc_class(count, bytes, memory_class, tag);
}

void *solar_os_memory_realloc(void *ptr, size_t bytes, solar_os_memory_class_t memory_class, const char *tag)
{
    return solar_os_git_native.memory->realloc_class(ptr, bytes, memory_class, tag);
}

void solar_os_memory_free(void *ptr)
{
    if (ptr) solar_os_git_native.memory->free(ptr);
}

void *malloc(size_t size) { return solar_os_memory_alloc(size, SOLAR_OS_MEMORY_EXTERNAL_PREFERRED, "git"); }
void *calloc(size_t count, size_t size) { return solar_os_memory_calloc(count, size, SOLAR_OS_MEMORY_EXTERNAL_PREFERRED, "git"); }
void *realloc(void *ptr, size_t size) { return solar_os_memory_realloc(ptr, size, SOLAR_OS_MEMORY_EXTERNAL_PREFERRED, "git"); }
void free(void *ptr) { solar_os_memory_free(ptr); }

void *_malloc_r(struct _reent *r, size_t size) { (void)r; return malloc(size); }
void *_calloc_r(struct _reent *r, size_t count, size_t size) { (void)r; return calloc(count, size); }
void *_realloc_r(struct _reent *r, void *ptr, size_t size) { (void)r; return realloc(ptr, size); }
void _free_r(struct _reent *r, void *ptr) { (void)r; free(ptr); }

struct _reent *__getreent(void)
{
    static struct _reent state;
    return &state;
}

int *__errno(void) { return &__getreent()->_errno; }

int solar_os_git_native_errno(int result)
{
    switch (result) {
    case SOLAR_OS_NATIVE_OK: return 0;
    case SOLAR_OS_NATIVE_ERROR_NOT_FOUND: errno = ENOENT; break;
    case SOLAR_OS_NATIVE_ERROR_EXISTS: errno = EEXIST; break;
    case SOLAR_OS_NATIVE_ERROR_NO_MEMORY: errno = ENOMEM; break;
    case SOLAR_OS_NATIVE_ERROR_NO_SPACE: errno = ENOSPC; break;
    case SOLAR_OS_NATIVE_ERROR_PERMISSION: errno = EACCES; break;
    case SOLAR_OS_NATIVE_ERROR_NOT_EMPTY: errno = ENOTEMPTY; break;
    case SOLAR_OS_NATIVE_ERROR_BUSY: errno = EBUSY; break;
    case SOLAR_OS_NATIVE_ERROR_INVALID_SIZE: errno = EFBIG; break;
    case SOLAR_OS_NATIVE_ERROR_INVALID_ARGUMENT: errno = EINVAL; break;
    case SOLAR_OS_NATIVE_ERROR_NOT_SUPPORTED: errno = ENOTSUP; break;
    case SOLAR_OS_NATIVE_ERROR_CANCELLED: errno = EINTR; break;
    default: errno = EIO; break;
    }
    return -1;
}

int solar_os_git_native_getentropy(void *data, size_t length)
{
    return solar_os_git_native_errno(solar_os_git_native.crypto->random(data, length));
}

int vsnprintf(char *buffer, size_t capacity, const char *format, va_list args)
{
    return solar_os_git_native.libc->format(buffer, capacity, format, args);
}

int snprintf(char *buffer, size_t capacity, const char *format, ...)
{
    va_list args;
    va_start(args, format);
    int result = vsnprintf(buffer, capacity, format, args);
    va_end(args);
    return result;
}

char *strerror(int error)
{
    static char buffer[96];
    if (solar_os_git_native.libc->error_text(error, buffer, sizeof(buffer)))
        snprintf(buffer, sizeof(buffer), "error %d", error);
    return buffer;
}

static int console_write(const void *data, size_t size)
{
    return solar_os_git_native.host->write_utf8(data, size) ? -1 : (int)size;
}

size_t fwrite(const void *data, size_t size, size_t count, FILE *stream)
{
    (void)stream;
    if (!size || !count || count > SIZE_MAX / size) return 0;
    return console_write(data, size * count) < 0 ? 0 : count;
}

int fputc(int c, FILE *stream)
{
    unsigned char value = (unsigned char)c;
    return fwrite(&value, 1, 1, stream) == 1 ? value : EOF;
}

int putchar(int c) { return fputc(c, NULL); }

int puts(const char *text)
{
    if (console_write(text, strlen(text)) < 0) return EOF;
    return putchar('\n') == EOF ? EOF : 0;
}

static int print_format(const char *format, va_list args)
{
    char buffer[512];
    int length = vsnprintf(buffer, sizeof(buffer), format, args);
    if (length < 0) return -1;
    if ((size_t)length < sizeof(buffer)) return console_write(buffer, (size_t)length);
    return console_write(buffer, sizeof(buffer) - 1U);
}

int fprintf(FILE *stream, const char *format, ...)
{
    (void)stream;
    va_list args;
    va_start(args, format);
    int result = print_format(format, args);
    va_end(args);
    return result;
}

int printf(const char *format, ...)
{
    va_list args;
    va_start(args, format);
    int result = print_format(format, args);
    va_end(args);
    return result;
}

void abort(void) { __builtin_trap(); }
void __assert_func(const char *file, int line, const char *func, const char *expr)
{
    fprintf(NULL, "%s:%d: %s: %s\n", file, line, func, expr);
    abort();
}

char *getenv(const char *name) { (void)name; return NULL; }
pid_t getpid(void) { return 1; }

char *getcwd(char *buffer, size_t size)
{
    size_t needed = strlen(solar_os_git_native.cwd) + 1U;
    if (size && size < needed) { errno = ERANGE; return NULL; }
    if (!buffer) {
        buffer = malloc(size ? size : needed);
        if (!buffer) { errno = ENOMEM; return NULL; }
        if (!size) size = needed;
    }
    if (size < needed) { errno = ERANGE; return NULL; }
    memcpy(buffer, solar_os_git_native.cwd, needed);
    return buffer;
}

long sysconf(int name)
{
    if (name == _SC_PAGESIZE) return 4096;
    if (name == _SC_NPROCESSORS_ONLN) return 1;
    errno = EINVAL;
    return -1;
}

static int wall_milliseconds(uint64_t *value)
{
    return solar_os_git_native_errno(solar_os_git_native.clock->system_epoch_ms(value));
}

time_t time(time_t *destination)
{
    uint64_t value;
    time_t result = wall_milliseconds(&value) ? (time_t)-1 : (time_t)(value / 1000U);
    if (destination) *destination = result;
    return result;
}

int gettimeofday(struct timeval *value, void *zone)
{
    (void)zone;
    uint64_t milliseconds;
    if (wall_milliseconds(&milliseconds)) return -1;
    value->tv_sec = (time_t)(milliseconds / 1000U);
    value->tv_usec = (suseconds_t)((milliseconds % 1000U) * 1000U);
    return 0;
}

int clock_gettime(clockid_t clock, struct timespec *value)
{
    uint64_t us;
    if (clock == CLOCK_MONOTONIC) us = solar_os_git_native.foreground->time_us();
    else if (clock == CLOCK_REALTIME) {
        if (wall_milliseconds(&us)) return -1;
        us *= 1000U;
    } else { errno = EINVAL; return -1; }
    value->tv_sec = (time_t)(us / 1000000U);
    value->tv_nsec = (long)((us % 1000000U) * 1000U);
    return 0;
}

static int64_t days_before_year(int64_t year)
{
    int64_t previous = year - 1;
    return previous * 365 + previous / 4 - previous / 100 + previous / 400;
}

/* Normalize calendar fields in UTC before converting with SolarOS's timezone.
 * The native module has its own libc state, with no firmware TZ environment. */
static time_t calendar_epoch(const struct tm *value)
{
    int64_t year = (int64_t)value->tm_year + 1900 + value->tm_mon / 12;
    int month = value->tm_mon % 12;
    if (month < 0) { month += 12; --year; }
    if (year < 1 || year > 9999) return (time_t)-1;
    static const unsigned month_start[] = {0, 31, 59, 90, 120, 151, 181, 212, 243, 273, 304, 334};
    int64_t days = days_before_year(year) - days_before_year(1970) +
        month_start[month] + (int64_t)value->tm_mday - 1;
    if (month >= 2 && year % 4 == 0 && (year % 100 != 0 || year % 400 == 0)) ++days;
    int64_t seconds = days * 86400 + (int64_t)value->tm_hour * 3600 +
        (int64_t)value->tm_min * 60 + value->tm_sec;
    return (time_t)seconds == seconds ? (time_t)seconds : (time_t)-1;
}

static time_t convert_calendar(const struct tm *value, uint32_t zone)
{
    solar_os_native_datetime_v1_t from = {
        .year = value->tm_year + 1900, .month = value->tm_mon + 1,
        .day = value->tm_mday, .hour = value->tm_hour, .minute = value->tm_min,
        .second = value->tm_sec, .weekday = value->tm_wday,
    }, to;
    if (solar_os_git_native.clock->convert(zone, &from, &to))
        return value->tm_year < 100 ? calendar_epoch(value) : (time_t)-1;
    struct tm converted = {
        .tm_year = (int)to.year - 1900, .tm_mon = (int)to.month - 1,
        .tm_mday = to.day, .tm_hour = to.hour, .tm_min = to.minute,
        .tm_sec = to.second, .tm_wday = to.weekday,
    };
    return calendar_epoch(&converted);
}

struct tm *localtime_r(const time_t *value, struct tm *out)
{
    struct tm utc;
    if (!gmtime_r(value, &utc)) return NULL;
    time_t local = convert_calendar(&utc, SOLAR_OS_NATIVE_CLOCK_LOCAL);
    return local == (time_t)-1 ? NULL : gmtime_r(&local, out);
}

time_t mktime(struct tm *value)
{
    time_t normalized = calendar_epoch(value);
    struct tm local;
    if (normalized == (time_t)-1 || !gmtime_r(&normalized, &local)) return (time_t)-1;
    time_t utc = convert_calendar(&local, SOLAR_OS_NATIVE_CLOCK_UTC);
    if (utc == (time_t)-1 || !localtime_r(&utc, value)) return (time_t)-1;
    return utc;
}
