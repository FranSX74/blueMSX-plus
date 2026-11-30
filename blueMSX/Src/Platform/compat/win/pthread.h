/* blueMSX+ platform layer, Windows: the little of <pthread.h> the shared
** platform code needs without a Windows branch of its own (plain mutexes,
** statically initialised). On the include path of the MSVC build only. */
#ifndef BLUEMSX_COMPAT_WIN_PTHREAD_H
#define BLUEMSX_COMPAT_WIN_PTHREAD_H

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

typedef SRWLOCK pthread_mutex_t;
#define PTHREAD_MUTEX_INITIALIZER SRWLOCK_INIT

static __inline int pthread_mutex_init(pthread_mutex_t* m, const void* attr)
{
    (void)attr;
    InitializeSRWLock(m);
    return 0;
}
static __inline int pthread_mutex_destroy(pthread_mutex_t* m) { (void)m; return 0; }
static __inline int pthread_mutex_lock(pthread_mutex_t* m)    { AcquireSRWLockExclusive(m); return 0; }
static __inline int pthread_mutex_unlock(pthread_mutex_t* m)  { ReleaseSRWLockExclusive(m); return 0; }
static __inline int pthread_mutex_trylock(pthread_mutex_t* m) { return TryAcquireSRWLockExclusive(m) ? 0 : 16 /* EBUSY */; }

#endif
