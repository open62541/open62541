/* This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/. */

/* Simple wrapper for unit test threads */

#include <open62541/config.h>

/* Threads */

#ifndef UA_ARCHITECTURE_WIN32
#include <pthread.h>
#define THREAD_HANDLE pthread_t
#define THREAD_CREATE(handle, callback) pthread_create(&handle, NULL, callback, NULL)
#define THREAD_CREATE_PARAM(handle, callback, param) pthread_create(&(handle), NULL, callback, (void*) &(param))
#define THREAD_JOIN(handle) pthread_join(handle, NULL)
#define THREAD_CALLBACK(name) static void * name(void *_)
#define THREAD_CALLBACK_PARAM(name, param) static void * name(void *param)
#else

#include <windows.h>
#define THREAD_HANDLE HANDLE
#define THREAD_CREATE(handle, callback) { handle = CreateThread( NULL, 0, callback, NULL, 0, NULL); }
#define THREAD_CREATE_PARAM(handle, callback, param) { handle = CreateThread( NULL, 0, callback,  (LPVOID) &param, 0, NULL); }
#define THREAD_JOIN(handle) WaitForSingleObject(handle, INFINITE)
#define THREAD_CALLBACK(name) static DWORD WINAPI name( LPVOID lpParam )
#define THREAD_CALLBACK_PARAM(name, param) static DWORD WINAPI name( LPVOID param )

#endif

/* Server threads
 *
 * Tests often iterate a server in a background thread that loops while the
 * "running" flag is set, and use the server as the peer of a client in the test
 * thread. Without multithreading (UA_MULTITHREADING < 100) the server API is
 * not thread-safe. Then the test thread pauses the server thread before it
 * uses the server directly, and resumes it before a client needs the server
 * again. With multithreading the server synchronizes itself and the thread
 * keeps running.
 *
 * SERVER_THREAD_STOP ends the thread in the teardown. Tests that run without
 * fork (CK_NOFORK) enter the teardown also when an assertion fails. Without
 * multithreading the thread may then still be paused. */

#if UA_MULTITHREADING < 100
#define SERVER_THREAD_PAUSE(handle, running)                \
    do {                                                    \
        UA_atomic_store(&(running), false);                 \
        THREAD_JOIN(handle);                                \
    } while(0)
#define SERVER_THREAD_RESUME(handle, running, callback)     \
    do {                                                    \
        UA_atomic_store(&(running), true);                  \
        THREAD_CREATE(handle, callback);                    \
    } while(0)
#define SERVER_THREAD_STOP(handle, running)                 \
    do {                                                    \
        if(UA_atomic_load(&(running)))                      \
            SERVER_THREAD_PAUSE(handle, running);           \
    } while(0)
#else
#define SERVER_THREAD_PAUSE(handle, running) do { } while(0)
#define SERVER_THREAD_RESUME(handle, running, callback) do { } while(0)
#define SERVER_THREAD_STOP(handle, running)                 \
    do {                                                    \
        UA_atomic_store(&(running), false);                 \
        THREAD_JOIN(handle);                                \
    } while(0)
#endif

/* Mutex */

/* Windows returns non-zero on success and pthread returns zero,
 * so compare to zero to achieve consistent return values */

#ifndef UA_ARCHITECTURE_WIN32
#define MUTEX_HANDLE pthread_mutex_t

/* Will return UA_TRUE when zero */
#define MUTEX_INIT(name) (pthread_mutex_init(&(name), NULL) == 0)
#define MUTEX_LOCK(name) (pthread_mutex_lock(&(name)) == 0)
#define MUTEX_UNLOCK(name) (pthread_mutex_unlock(&(name)) == 0)
#define MUTEX_DESTROY(name) (pthread_mutex_destroy(&(name)) == 0)

#else

#define MUTEX_HANDLE HANDLE

/* Will return UA_FALSE when zero */
#define MUTEX_INIT(name) (((name) = CreateMutex(NULL, FALSE, NULL)) != 0)
#define MUTEX_LOCK(name) (WaitForSingleObject((name), INFINITE) == WAIT_OBJECT_0)
#define MUTEX_UNLOCK(name) (ReleaseMutex((name)) != 0)
#define MUTEX_DESTROY(name) (CloseHandle((name)) != 0)
#endif
