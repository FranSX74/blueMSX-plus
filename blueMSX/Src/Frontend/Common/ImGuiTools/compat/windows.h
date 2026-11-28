/*****************************************************************************
** blueMSX+ native port - the few Win32 names Hesoten's ImGui tools use,
** for those tools only (the bluemsx-tools library's include path)
**
** This program is free software; you can redistribute it and/or modify
** it under the terms of the GNU General Public License as published by
** the Free Software Foundation; either version 2 of the License, or
** (at your option) any later version.
******************************************************************************
*/
#ifndef TOOLS_COMPAT_WINDOWS_H
#define TOOLS_COMPAT_WINDOWS_H

#include <pthread.h>
#include <stdint.h>
#include <time.h>
#include <unistd.h>

/* LONG is 32 bits on Windows, 64-bit builds too. */
typedef int32_t  LONG;
typedef uint64_t ULONGLONG;
typedef union { struct { uint32_t LowPart; int32_t HighPart; } u; int64_t QuadPart; } LARGE_INTEGER;

static inline LONG InterlockedExchange(volatile LONG* target, LONG value)
{
    return __atomic_exchange_n(target, value, __ATOMIC_SEQ_CST);
}
static inline LONG InterlockedIncrement(volatile LONG* target)
{
    return __atomic_add_fetch(target, 1, __ATOMIC_SEQ_CST);
}
static inline LONG InterlockedDecrement(volatile LONG* target)
{
    return __atomic_sub_fetch(target, 1, __ATOMIC_SEQ_CST);
}
static inline LONG InterlockedCompareExchange(volatile LONG* target, LONG exchange, LONG comparand)
{
    __atomic_compare_exchange_n(target, &comparand, exchange, 0, __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST);
    return comparand;
}
static inline void MemoryBarrier(void)
{
    __atomic_thread_fence(__ATOMIC_SEQ_CST);
}

/* Slim reader/writer locks. */
typedef pthread_rwlock_t SRWLOCK;
#define SRWLOCK_INIT PTHREAD_RWLOCK_INITIALIZER
static inline void InitializeSRWLock(SRWLOCK* l)         { pthread_rwlock_init(l, NULL); }
static inline void AcquireSRWLockExclusive(SRWLOCK* l)    { pthread_rwlock_wrlock(l); }
static inline void AcquireSRWLockShared(SRWLOCK* l)       { pthread_rwlock_rdlock(l); }
static inline int  TryAcquireSRWLockExclusive(SRWLOCK* l) { return pthread_rwlock_trywrlock(l) == 0; }
static inline int  TryAcquireSRWLockShared(SRWLOCK* l)    { return pthread_rwlock_tryrdlock(l) == 0; }
static inline void ReleaseSRWLockExclusive(SRWLOCK* l)    { pthread_rwlock_unlock(l); }
static inline void ReleaseSRWLockShared(SRWLOCK* l)       { pthread_rwlock_unlock(l); }

/* Time: a monotonic counter in nanoseconds, and milliseconds. */
static inline int QueryPerformanceFrequency(LARGE_INTEGER* f)
{
    f->QuadPart = 1000000000LL;
    return 1;
}
static inline int QueryPerformanceCounter(LARGE_INTEGER* c)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    c->QuadPart = (int64_t)ts.tv_sec * 1000000000LL + ts.tv_nsec;
    return 1;
}
static inline ULONGLONG GetTickCount64(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (ULONGLONG)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}
static inline void Sleep(unsigned ms)
{
    usleep(ms * 1000u);
}

#endif
