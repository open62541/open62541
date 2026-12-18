/* This Source Code Form is subject to the terms of the Mozilla Public
* License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/.
 *
 *    Copyright 2025 (c) Fraunhofer IOSB (Author: Noel Graf)
 *    Copyright 2026 (c) o6 Automation GmbH (Author: Julius Pfrommer)
 */

#include "eventloop_lwip.h"

#if defined(UA_ARCHITECTURE_LWIP)

#include "open62541/plugin/eventloop.h"

#if defined(UA_ARCHITECTURE_POSIX) && !defined(UA_LWIP_MANAGED_EXTERNALLY)
#include <netif/tapif.h>
#include <pthread.h>
#endif

/* Numeric formatting only: logging must never perform another DNS lookup. */
void
UA_TCP_logAddress(const UA_Logger *logger, uintptr_t id, UA_LogLevel level,
                  const char *action, const struct sockaddr *address,
                  size_t addressLength, uintptr_t socket, int error) {
    char host[64] = "?", port[6] = "?";
    if(address) {
        UA_getnameinfo(address, (socklen_t)addressLength, host, sizeof(host),
                       port, sizeof(port), NI_NUMERICHOST | NI_NUMERICSERV);
    }
    const char *left = (address && address->sa_family == AF_INET6) ? "[" : "";
    const char *right = (address && address->sa_family == AF_INET6) ? "]" : "";
    if(error) {
        const char *description = strerror(error);
        UA_LOG_DEBUG(logger, UA_LOGCATEGORY_NETWORK,
                     "TCP %" PRIuPTR " | %s%s%s:%s failed: %s (%d)",
                     id, left, host, right, port, description, error);
    } else if(level == UA_LOGLEVEL_DEBUG) {
        UA_LOG_DEBUG(logger, UA_LOGCATEGORY_NETWORK,
                     "TCP %" PRIuPTR " | %s %s%s%s:%s (socket=%" PRIuPTR ")",
                     id, action, left, host, right, port, socket);
    } else {
        UA_LOG_INFO(logger, UA_LOGCATEGORY_NETWORK,
                    "TCP %" PRIuPTR " | %s %s%s%s:%s",
                    id, action, left, host, right, port);
    }
}

/* Defaults for the first initialization of the POSIX TAP interface. */
#define LWIP_PORT_INIT_IPADDR(addr)   IP4_ADDR(&addr, 192, 168, 0, 200);
#define LWIP_PORT_INIT_GW(addr)       IP4_ADDR(&addr, 192, 168, 0, 1);
#define LWIP_PORT_INIT_NETMASK(addr)  IP4_ADDR(&addr, 255, 255, 255, 0);

#define IPV4_ADDRESS_STRING_LENGTH 16

/* Configuration parameters */
#define LWIPEVENTLOOP_PARAMETERSSIZE 3
#define LWIPEVENTLOOP_PARAMINDEX_IPADDR 0
#define LWIPEVENTLOOP_PARAMINDEX_NETMASK 1
#define LWIPEVENTLOOP_PARAMINDEX_GATEWAY 2

static UA_KeyValueRestriction LWIPEventLoopConfigParameters[LWIPEVENTLOOP_PARAMETERSSIZE] = {
    {{0, UA_STRING_STATIC("ipaddr")}, &UA_TYPES[UA_TYPES_STRING], false, true, false},
    {{0, UA_STRING_STATIC("netmask")}, &UA_TYPES[UA_TYPES_STRING], false, true, false},
    {{0, UA_STRING_STATIC("gateway")}, &UA_TYPES[UA_TYPES_STRING], false, true, false}
};

#include <time.h>

/*********/
/* Timer */
/*********/

static UA_DateTime
UA_EventLoopLWIP_nextTimer(UA_EventLoop *public_el) {
    UA_EventLoopLWIP *el = (UA_EventLoopLWIP*)public_el;
    if(UA_atomic_load(&el->delayedHead1) > (UA_DelayedCallback *)0x01 ||
       UA_atomic_load(&el->delayedHead2) > (UA_DelayedCallback *)0x01)
        return el->eventLoop.dateTime_nowMonotonic(&el->eventLoop);
    return UA_Timer_next(&el->timer);
}

static UA_StatusCode
UA_EventLoopLWIP_addTimer(UA_EventLoop *public_el,
                                    UA_Callback cb,
                                    void *application, void *data,
                                    UA_Double interval_ms,
                                    const UA_DateTime *baseTime,
                                    UA_TimerPolicy timerPolicy,
                                    UA_UInt64 *callbackId) {
    UA_EventLoopLWIP *el = (UA_EventLoopLWIP*)public_el;
    return UA_Timer_add(&el->timer, cb, application, data, interval_ms,
                        public_el->dateTime_nowMonotonic(public_el),
                        baseTime, timerPolicy, callbackId);
}

static UA_StatusCode
UA_EventLoopLWIP_modifyTimer(UA_EventLoop *public_el,
                              UA_UInt64 callbackId,
                              UA_Double interval_ms,
                              const UA_DateTime *baseTime,
                              UA_TimerPolicy timerPolicy) {
    UA_EventLoopLWIP *el = (UA_EventLoopLWIP*)public_el;
    return UA_Timer_modify(&el->timer, callbackId, interval_ms,
                           public_el->dateTime_nowMonotonic(public_el),
                           baseTime, timerPolicy);
}

static void
UA_EventLoopLWIP_removeTimer(UA_EventLoop *public_el,
                              UA_UInt64 callbackId) {
    UA_EventLoopLWIP *el = (UA_EventLoopLWIP*)public_el;
    UA_Timer_remove(&el->timer, callbackId);
}

void
UA_EventLoopLWIP_addDelayedCallback(UA_EventLoop *public_el,
                                     UA_DelayedCallback *dc) {
    UA_EventLoopLWIP *el = (UA_EventLoopLWIP*)public_el;
    dc->next = NULL;

    /* el->delayedTail points either to prev->next or to the head. In an atomic
     * xchg-operation we make the tail point to dc. This also gives us
     * prev->next. Then we make prev->next point to dc.
     *
     * This is thread-safe. Another thread might retrieve dc from the tail.
     * Then he can set dc->next while we are still updating prev->next.
     * It is ensured that only on thread can updated dc->next. */
    UA_atomic(UA_atomic(UA_DelayedCallback*)*) prev_next;
    UA_atomic_xchg(&el->delayedTail, &dc->next, &prev_next);
    UA_atomic_store(prev_next, dc);
}

/* Resets the delayed queue and returns the previous head and tail */
static void
resetDelayedQueue(UA_EventLoopLWIP *el,
                  UA_atomic(UA_DelayedCallback*)* oldHead,
                  UA_atomic(UA_atomic(UA_DelayedCallback*)*)* oldTail) {
    if(UA_atomic_load(&el->delayedHead1) <= (UA_DelayedCallback *)0x01 &&
       UA_atomic_load(&el->delayedHead2) <= (UA_DelayedCallback *)0x01)
        return; /* The queue is empty */

    UA_Boolean active1 = (UA_atomic_load(&el->delayedHead1) != (UA_DelayedCallback*)0x01);
    UA_atomic(UA_DelayedCallback*)* activeHead = (active1) ? &el->delayedHead1 : &el->delayedHead2;
    UA_atomic(UA_DelayedCallback*)* inactiveHead = (active1) ? &el->delayedHead2 : &el->delayedHead1;

    /* Set NULL to the inactive head. This indicates it is now active. */
    UA_atomic_store(inactiveHead, NULL);

    /* Set a sentinel value to "inactivate" the active head. Return the old
     * active head. Parallel threads may continue to add elements below the old
     * "activeHead" if they already have a pointer. */
    UA_atomic_xchg(activeHead, (UA_DelayedCallback*)0x01, oldHead);

    /* Make the inactiveHead the new "active" by pointing to it from the tail.
     * Also return the old tail. From the consumer-thread we can then iterate
     * the linked-list until we find the old tail as the last element. */
    UA_atomic_xchg(&el->delayedTail, inactiveHead, oldTail);
}

static void
UA_EventLoopLWIP_removeDelayedCallback(UA_EventLoop *public_el,
                                        UA_DelayedCallback *dc) {
    UA_EventLoopLWIP *el = (UA_EventLoopLWIP*)public_el;
    UA_LOCK(&el->elMutex);

    /* Reset and get the old head and tail */
    UA_atomic(UA_DelayedCallback *) cur = NULL;
    UA_atomic(UA_atomic(UA_DelayedCallback*)*) tail = NULL;
    resetDelayedQueue(el, &cur, &tail);

    /* tail points to the location where the next element shall be inserted: The
     * next-pointer of the last element. Since the next-pointer is the first
     * struct member, we can directly cast to the last element. */
    UA_DelayedCallback *last = (UA_DelayedCallback*)(uintptr_t)tail;

    /* Loop until we reach the tail (or head and tail are both NULL) */
    UA_DelayedCallback *next;
    for(; cur; cur = next) {
        /* Spin-loop until the next-pointer of cur is updated.
         * The element pointed to by tail must appear eventually. */
        next = UA_atomic_load(&cur->next);
        while(!next && cur != last)
            next = UA_atomic_load(&cur->next);
        if(cur == dc)
            continue;
        UA_EventLoopLWIP_addDelayedCallback(public_el, cur);
    }

    UA_UNLOCK(&el->elMutex);
}

static void
processDelayed(UA_EventLoopLWIP *el) {
    UA_LOG_TRACE(el->eventLoop.logger, UA_LOGCATEGORY_EVENTLOOP,
                 "Process delayed callbacks");

    UA_LOCK_ASSERT(&el->elMutex);

    /* Reset and get the old head and tail */
    UA_atomic(UA_DelayedCallback *) dc = NULL;
    UA_atomic(UA_atomic(UA_DelayedCallback*)*) tail = NULL;
    resetDelayedQueue(el, &dc, &tail);

    /* tail points to the location where the next element shall be inserted: The
     * next-pointer of the last element. Since the next-pointer is the first
     * struct member, we can directly cast to the last element. */
    UA_DelayedCallback *last = (UA_DelayedCallback*)(uintptr_t)tail;

    /* Loop until we reach the tail (or head and tail are both NULL) */
    UA_DelayedCallback *next;
    for(; dc; dc = next) {
        next = UA_atomic_load(&dc->next);
        while(!next && dc != last)
            next = UA_atomic_load(&dc->next);
        if(!dc->callback)
            continue;
        dc->callback(dc->application, dc->context);
    }
}

/***********************/
/* EventLoop Lifecycle */
/***********************/

static UA_StatusCode
UA_EventLoopLWIP_start(UA_EventLoop *public_el) {
    UA_EventLoopLWIP *el = (UA_EventLoopLWIP*)public_el;
    UA_LOCK(&el->elMutex);

    if(el->eventLoop.state != UA_EVENTLOOPSTATE_FRESH &&
       el->eventLoop.state != UA_EVENTLOOPSTATE_STOPPED) {
        UA_UNLOCK(&el->elMutex);
        return UA_STATUSCODE_BADINTERNALERROR;
    }

    UA_LOG_DEBUG(el->eventLoop.logger, UA_LOGCATEGORY_EVENTLOOP,
                 "Starting the EventLoop");

    UA_StatusCode res = UA_STATUSCODE_GOOD;
    if(el->netifInit && !el->netifInitialized) {
        const UA_String *ipaddr = (const UA_String*)
            UA_KeyValueMap_getScalar(&el->config.params, LWIPEventLoopConfigParameters[LWIPEVENTLOOP_PARAMINDEX_IPADDR].name,
                             &UA_TYPES[UA_TYPES_STRING]);
        const UA_String *netmask = (const UA_String*)
            UA_KeyValueMap_getScalar(&el->config.params, LWIPEventLoopConfigParameters[LWIPEVENTLOOP_PARAMINDEX_NETMASK].name,
                                     &UA_TYPES[UA_TYPES_STRING]);
        const UA_String *gateway = (const UA_String*)
            UA_KeyValueMap_getScalar(&el->config.params, LWIPEventLoopConfigParameters[LWIPEVENTLOOP_PARAMINDEX_GATEWAY].name,
                                     &UA_TYPES[UA_TYPES_STRING]);

        res = el->netifInit((UA_EventLoop*)el, ipaddr, netmask, gateway);
        if(res != UA_STATUSCODE_GOOD) {
            UA_LOG_ERROR(el->eventLoop.logger, UA_LOGCATEGORY_EVENTLOOP,
                         "Error during the initialisation of the network interface");
            UA_UNLOCK(&el->elMutex);
            return res;
        }
        el->netifInitialized = true;
    } else if(!el->netifInit) {
        UA_LOG_WARNING(el->eventLoop.logger, UA_LOGCATEGORY_EVENTLOOP,
                      "No function defined to initialize the network interface."
                      "Initialization must be performed externally");
    }

    /* Setting the clock source */
    const UA_Int32 *cs = (const UA_Int32*)
        UA_KeyValueMap_getScalar(&el->eventLoop.params,
                                 UA_QUALIFIEDNAME(0, "clock-source"),
                                 &UA_TYPES[UA_TYPES_INT32]);
    const UA_Int32 *csm = (const UA_Int32*)
        UA_KeyValueMap_getScalar(&el->eventLoop.params,
                                 UA_QUALIFIEDNAME(0, "clock-source-monotonic"),
                                 &UA_TYPES[UA_TYPES_INT32]);
#if defined(UA_ARCHITECTURE_LWIP) && !defined(UA_ARCHITECTURE_FREERTOS) && !defined(__APPLE__) && !defined(__MACH__)
    el->clockSource = CLOCK_REALTIME;
    if(cs)
        el->clockSource = *cs;

# ifdef CLOCK_MONOTONIC_RAW
    el->clockSourceMonotonic = CLOCK_MONOTONIC_RAW;
# else
    el->clockSourceMonotonic = CLOCK_MONOTONIC;
# endif
    if(csm)
        el->clockSourceMonotonic = *csm;
#else
    if(cs || csm) {
        UA_LOG_WARNING(el->eventLoop.logger, UA_LOGCATEGORY_NETWORK,
                       "Eventloop\t| Cannot set a custom clock source");
    }
#endif

    /* Create the self-pipe */
    int err = UA_EventLoopLWIP_pipe(el->selfpipe);
    if(err != 0) {
        UA_LOG_SOCKET_ERRNO_WRAP(
           UA_LOG_WARNING(el->eventLoop.logger, UA_LOGCATEGORY_NETWORK,
                          "Eventloop\t| Could not create the self-pipe (%s)",
                          errno_str));
        UA_UNLOCK(&el->elMutex);
        return UA_STATUSCODE_BADINTERNALERROR;
    }

    /* Start the EventSources */
    UA_EventSource *es = el->eventLoop.eventSources;
    while(es) {
        res |= es->start(es);
        es = es->next;
    }

    /* Dirty-write the state that is const "from the outside" */
    *(UA_EventLoopState*)(uintptr_t)&el->eventLoop.state =
        UA_EVENTLOOPSTATE_STARTED;

    UA_UNLOCK(&el->elMutex);
    return res;
}

static void
checkClosed(UA_EventLoopLWIP *el) {
    UA_LOCK_ASSERT(&el->elMutex);

    UA_EventSource *es = el->eventLoop.eventSources;
    while(es) {
        if(es->state != UA_EVENTSOURCESTATE_STOPPED)
            return;
        es = es->next;
    }

    /* Not closed until all delayed callbacks are processed */
    if(UA_atomic_load(&el->delayedHead1) != NULL &&
       UA_atomic_load(&el->delayedHead2) != NULL)
        return;

    /* Close the self-pipe when everything else is done */
    UA_close(el->selfpipe[0]);
    UA_close(el->selfpipe[1]);

    /* Dirty-write the state that is const "from the outside" */
    *(UA_EventLoopState*)(uintptr_t)&el->eventLoop.state =
        UA_EVENTLOOPSTATE_STOPPED;

    UA_LOG_DEBUG(el->eventLoop.logger, UA_LOGCATEGORY_EVENTLOOP,
                 "The EventLoop has stopped");
}

static void
UA_EventLoopLWIP_stop(UA_EventLoop *public_el) {
    UA_EventLoopLWIP *el = (UA_EventLoopLWIP*)public_el;
    UA_LOCK(&el->elMutex);

    if(el->eventLoop.state != UA_EVENTLOOPSTATE_STARTED) {
        UA_LOG_WARNING(el->eventLoop.logger, UA_LOGCATEGORY_EVENTLOOP,
                       "The EventLoop is not running, cannot be stopped");
        UA_UNLOCK(&el->elMutex);
        return;
    }

    UA_LOG_DEBUG(el->eventLoop.logger, UA_LOGCATEGORY_EVENTLOOP,
                 "Stopping the EventLoop");

    /* Set to STOPPING to prevent "normal use" */
    *(UA_EventLoopState*)(uintptr_t)&el->eventLoop.state =
        UA_EVENTLOOPSTATE_STOPPING;

    /* Stop all event sources (asynchronous) */
    UA_EventSource *es = el->eventLoop.eventSources;
    for(; es; es = es->next) {
        if(es->state == UA_EVENTSOURCESTATE_STARTING ||
           es->state == UA_EVENTSOURCESTATE_STARTED) {
            es->stop(es);
        }
    }

    /* Set to STOPPED if all EventSources are STOPPED */
    checkClosed(el);

    UA_UNLOCK(&el->elMutex);
}

static UA_StatusCode
UA_EventLoopLWIP_run(UA_EventLoop *public_el, UA_UInt32 timeout) {
    UA_EventLoopLWIP *el = (UA_EventLoopLWIP*)public_el;
    UA_LOCK(&el->elMutex);

    if(el->executing) {
        UA_LOG_ERROR(el->eventLoop.logger,
                     UA_LOGCATEGORY_EVENTLOOP,
                     "Cannot run EventLoop from the run method itself");
        UA_UNLOCK(&el->elMutex);
        return UA_STATUSCODE_BADINTERNALERROR;
    }

    el->executing = true;

    if(el->eventLoop.state == UA_EVENTLOOPSTATE_FRESH ||
       el->eventLoop.state == UA_EVENTLOOPSTATE_STOPPED) {
        UA_LOG_WARNING(el->eventLoop.logger, UA_LOGCATEGORY_EVENTLOOP,
                       "Cannot run a stopped EventLoop");
        el->executing = false;
        UA_UNLOCK(&el->elMutex);
        return UA_STATUSCODE_BADINTERNALERROR;
    }

    UA_LOG_TRACE(el->eventLoop.logger, UA_LOGCATEGORY_EVENTLOOP,
                 "Iterate the EventLoop");

    /* Process cyclic callbacks */
    UA_DateTime dateBefore =
        el->eventLoop.dateTime_nowMonotonic(&el->eventLoop);

    UA_DateTime dateNext = UA_Timer_process(&el->timer, dateBefore);

    /* Process delayed callbacks here:
     * - Removes closed sockets already here instead of polling them again.
     * - The timeout for polling is selected to be ready in time for the next
     *   cyclic callback. So we want to do little work between the timeout
     *   running out and executing the due cyclic callbacks. */
    processDelayed(el);

    /* A delayed callback could create another delayed callback (or re-add
     * itself). In that case we don't want to wait (indefinitely) for an event
     * to happen. Process queued events but don't sleep. Then process the
     * delayed callbacks in the next iteration. */
    if(UA_atomic_load(&el->delayedHead1) != NULL &&
       UA_atomic_load(&el->delayedHead2) != NULL)
        timeout = 0;

    /* Compute the remaining time */
    UA_DateTime maxDate = dateBefore + (timeout * UA_DATETIME_MSEC);
    if(dateNext > maxDate)
        dateNext = maxDate;
    UA_DateTime listenTimeout =
        dateNext - el->eventLoop.dateTime_nowMonotonic(&el->eventLoop);
    if(listenTimeout < 0)
        listenTimeout = 0;

    /* Listen on the active file-descriptors (sockets) from the
     * ConnectionManagers */
    UA_StatusCode rv = UA_EventLoopLWIP_pollFDs(el, listenTimeout);

    /* Check if the last EventSource was successfully stopped */
    if(el->eventLoop.state == UA_EVENTLOOPSTATE_STOPPING)
        checkClosed(el);

    el->executing = false;
    UA_UNLOCK(&el->elMutex);
    return rv;
}

/*****************************/
/* Registering Event Sources */
/*****************************/

static UA_StatusCode
UA_EventLoopLWIP_registerEventSource(UA_EventLoop *public_el,
                                   UA_EventSource *es) {
    UA_EventLoopLWIP *el = (UA_EventLoopLWIP*)public_el;
    UA_LOCK(&el->elMutex);

    /* Already registered? */
    if(es->state != UA_EVENTSOURCESTATE_FRESH) {
        UA_LOG_ERROR(el->eventLoop.logger, UA_LOGCATEGORY_NETWORK,
                     "Cannot register the EventSource \"%.*s\": "
                     "already registered",
                     (int)es->name.length, (char*)es->name.data);
        UA_UNLOCK(&el->elMutex);
        return UA_STATUSCODE_BADINTERNALERROR;
    }

    /* Add to linked list */
    es->next = el->eventLoop.eventSources;
    el->eventLoop.eventSources = es;

    es->eventLoop = &el->eventLoop;
    es->state = UA_EVENTSOURCESTATE_STOPPED;

    /* Start if the entire EventLoop is started */
    UA_StatusCode res = UA_STATUSCODE_GOOD;
    if(el->eventLoop.state == UA_EVENTLOOPSTATE_STARTED)
        res = es->start(es);

    UA_UNLOCK(&el->elMutex);
    return res;
}

static UA_StatusCode
UA_EventLoopLWIP_deregisterEventSource(UA_EventLoop *public_el,
                                     UA_EventSource *es) {
    UA_EventLoopLWIP *el = (UA_EventLoopLWIP*)public_el;
    UA_LOCK(&el->elMutex);

    if(es->state != UA_EVENTSOURCESTATE_STOPPED) {
        UA_LOG_WARNING(el->eventLoop.logger, UA_LOGCATEGORY_EVENTLOOP,
                       "Cannot deregister the EventSource %.*s: "
                       "Has to be stopped first",
                       (int)es->name.length, es->name.data);
        UA_UNLOCK(&el->elMutex);
        return UA_STATUSCODE_BADINTERNALERROR;
    }

    /* Remove from the linked list */
    UA_EventSource **s = &el->eventLoop.eventSources;
    while(*s) {
        if(*s == es) {
            *s = es->next;
            break;
        }
        s = &(*s)->next;
    }

    /* Set the state to non-registered */
    es->state = UA_EVENTSOURCESTATE_FRESH;

    UA_UNLOCK(&el->elMutex);
    return UA_STATUSCODE_GOOD;
}

/***************/
/* Time Domain */
/***************/

static UA_DateTime
UA_EventLoopLWIP_DateTime_now(UA_EventLoop *el) {
#if defined(UA_ARCHITECTURE_LWIP) && !defined(UA_ARCHITECTURE_FREERTOS) && !defined(__APPLE__) && !defined(__MACH__)
    UA_EventLoopLWIP *pel = (UA_EventLoopLWIP*)el;
    struct timespec ts;
    int res = clock_gettime(pel->clockSource, &ts);
    if(UA_UNLIKELY(res != 0))
        return 0;
    return (ts.tv_sec * UA_DATETIME_SEC) + (ts.tv_nsec / 100) + UA_DATETIME_UNIX_EPOCH;
#else
    return UA_DateTime_now();
#endif
}

static UA_DateTime
UA_EventLoopLWIP_DateTime_nowMonotonic(UA_EventLoop *el) {
#if defined(UA_ARCHITECTURE_LWIP) && !defined(UA_ARCHITECTURE_FREERTOS) && !defined(__APPLE__) && !defined(__MACH__)
    UA_EventLoopLWIP *pel = (UA_EventLoopLWIP*)el;
    struct timespec ts;
    int res = clock_gettime(pel->clockSourceMonotonic, &ts);
    if(UA_UNLIKELY(res != 0))
        return 0;
    /* Also add the unix epoch for the monotonic clock. So we get a "normal"
     * output when a "normal" source is configured. */
    return (ts.tv_sec * UA_DATETIME_SEC) + (ts.tv_nsec / 100) + UA_DATETIME_UNIX_EPOCH;
#else
    return UA_DateTime_nowMonotonic();
#endif
}

static UA_Int64
UA_EventLoopLWIP_DateTime_localTimeUtcOffset(UA_EventLoop *el) {
    /* TODO: Fix for custom clock sources */
    return UA_DateTime_localTimeUtcOffset();
}

/*************************/
/* Initialize and Delete */
/*************************/

static UA_StatusCode
UA_EventLoopLWIP_free(UA_EventLoop *public_el) {
    UA_EventLoopLWIP *el = (UA_EventLoopLWIP*)public_el;
    UA_LOCK(&el->elMutex);

    /* Check if the EventLoop can be deleted */
    if(el->eventLoop.state != UA_EVENTLOOPSTATE_STOPPED &&
       el->eventLoop.state != UA_EVENTLOOPSTATE_FRESH) {
        UA_LOG_WARNING(el->eventLoop.logger, UA_LOGCATEGORY_EVENTLOOP,
                       "Cannot delete a running EventLoop");
        UA_UNLOCK(&el->elMutex);
        return UA_STATUSCODE_BADINTERNALERROR;
    }

    /* Deregister and delete all the EventSources */
    while(el->eventLoop.eventSources) {
        UA_EventSource *es = el->eventLoop.eventSources;
        UA_EventLoopLWIP_deregisterEventSource(public_el, es);
        es->free(es);
    }

    /* Remove the repeated timed callbacks */
    UA_Timer_clear(&el->timer);

    /* Process remaining delayed callbacks */
    processDelayed(el);

    /* Release custom interface resources after all loop activity has ended. */
    if(el->netifInitialized && el->netifShutdown)
        el->netifShutdown((UA_EventLoop*)el);

    UA_KeyValueMap_clear(&el->config.params);
    UA_KeyValueMap_clear(&el->eventLoop.params);

    /* Clean up */
    UA_UNLOCK(&el->elMutex);
    UA_LOCK_DESTROY(&el->elMutex);
    UA_free(el);
    return UA_STATUSCODE_GOOD;
}

#if defined(UA_ARCHITECTURE_POSIX) && !defined(UA_LWIP_MANAGED_EXTERNALLY)

/* The Unix TAP worker and lwIP stack run for the lifetime of the process.
 * They retain the interface pointer, so its storage must outlive every loop. */
static struct {
    struct netif netif;
    ip4_addr_t ipaddr;
    ip4_addr_t netmask;
    ip4_addr_t gateway;
    UA_Boolean initialized;
} defaultNetwork;
static pthread_mutex_t defaultNetworkMutex = PTHREAD_MUTEX_INITIALIZER;

static pthread_once_t tcpipInitOnce = PTHREAD_ONCE_INIT;
static pthread_mutex_t tcpipInitMutex = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t tcpipInitCondition = PTHREAD_COND_INITIALIZER;
static UA_Boolean tcpipInitComplete;

static void
defaultTcpipInitDone(void *context) {
    pthread_mutex_lock(&tcpipInitMutex);
    tcpipInitComplete = true;
    pthread_cond_signal(&tcpipInitCondition);
    pthread_mutex_unlock(&tcpipInitMutex);
}

static void
defaultTcpipInit(void) {
    /* tcpip_init starts a worker asynchronously. Wait until that worker has
     * initialized the stack before adding an interface or opening sockets. */
    tcpip_init(defaultTcpipInitDone, NULL);
    pthread_mutex_lock(&tcpipInitMutex);
    while(!tcpipInitComplete)
        pthread_cond_wait(&tcpipInitCondition, &tcpipInitMutex);
    pthread_mutex_unlock(&tcpipInitMutex);
}

static UA_StatusCode
parseNetifAddress(const UA_String *value, ip4_addr_t *address) {
    if(!value)
        return UA_STATUSCODE_GOOD;
    char buffer[IPV4_ADDRESS_STRING_LENGTH];
    if(value->length == 0 || value->length >= sizeof(buffer) ||
       memchr(value->data, '\0', value->length))
        return UA_STATUSCODE_BADINVALIDARGUMENT;
    memcpy(buffer, value->data, value->length);
    buffer[value->length] = '\0';
    return ip4addr_aton(buffer, address) ?
        UA_STATUSCODE_GOOD : UA_STATUSCODE_BADINVALIDARGUMENT;
}

static UA_StatusCode
defaultNetifInit(UA_EventLoop *el, const UA_String *ipaddr,
                 const UA_String *netmask, const UA_String *gw) {
    ip4_addr_t local_ipaddr, local_netmask, local_gw;
    LWIP_PORT_INIT_IPADDR(local_ipaddr);
    LWIP_PORT_INIT_NETMASK(local_netmask);
    LWIP_PORT_INIT_GW(local_gw);

    UA_StatusCode res = parseNetifAddress(ipaddr, &local_ipaddr);
    if(res == UA_STATUSCODE_GOOD)
        res = parseNetifAddress(netmask, &local_netmask);
    if(res == UA_STATUSCODE_GOOD)
        res = parseNetifAddress(gw, &local_gw);
    if(res != UA_STATUSCODE_GOOD)
        return res;

    /* This lock is independent of UA_MULTITHREADING: different EventLoops may
     * start concurrently even when each loop is used by just one thread. */
    pthread_mutex_lock(&defaultNetworkMutex);
    if(defaultNetwork.initialized) {
        /* Omitted parameters reuse the existing configuration. */
        if((ipaddr && !ip4_addr_cmp(&local_ipaddr, &defaultNetwork.ipaddr)) ||
           (netmask && !ip4_addr_cmp(&local_netmask, &defaultNetwork.netmask)) ||
           (gw && !ip4_addr_cmp(&local_gw, &defaultNetwork.gateway)))
            res = UA_STATUSCODE_BADCONFIGURATIONERROR;
        pthread_mutex_unlock(&defaultNetworkMutex);
        if(res != UA_STATUSCODE_GOOD) {
            UA_LOG_ERROR(el->logger, UA_LOGCATEGORY_EVENTLOOP,
                         "The default lwIP interface already has a different IP configuration");
        }
        return res;
    }

    pthread_once(&tcpipInitOnce, defaultTcpipInit);
    LOCK_TCPIP_CORE();
    if(netif_add(&defaultNetwork.netif, &local_ipaddr, &local_netmask,
                 &local_gw, NULL, tapif_init, tcpip_input)) {
        netif_set_default(&defaultNetwork.netif);
        netif_set_up(&defaultNetwork.netif);
        defaultNetwork.ipaddr = local_ipaddr;
        defaultNetwork.netmask = local_netmask;
        defaultNetwork.gateway = local_gw;
        defaultNetwork.initialized = true;
    } else {
        res = UA_STATUSCODE_BADINTERNALERROR;
    }
    UNLOCK_TCPIP_CORE();
    pthread_mutex_unlock(&defaultNetworkMutex);
    return res;
}

static UA_StatusCode defaultNetifPoll(UA_EventLoop *el) {
    return UA_STATUSCODE_GOOD;
}

static void defaultNetifShutdown(UA_EventLoop *el) {
    /* The process owns the default interface and its TAP worker. */
}

#endif

static void
UA_EventLoopLWIP_lock(UA_EventLoop *public_el) {
    UA_LOCK(&((UA_EventLoopLWIP*)public_el)->elMutex);
}

static void
UA_EventLoopLWIP_unlock(UA_EventLoop *public_el) {
    UA_UNLOCK(&((UA_EventLoopLWIP*)public_el)->elMutex);
}

UA_EventLoop *
UA_EventLoop_new_LWIP(const UA_Logger *logger, UA_EventLoopConfiguration *config) {
    UA_EventLoopLWIP *el = (UA_EventLoopLWIP*)
        UA_calloc(1, sizeof(UA_EventLoopLWIP));
    if(!el)
        return NULL;

    UA_LOCK_INIT(&el->elMutex);
    UA_Timer_init(&el->timer);

#if defined(UA_ARCHITECTURE_POSIX) && !defined(UA_LWIP_MANAGED_EXTERNALLY)
    el->netifInit = defaultNetifInit;
    el->netifPoll = defaultNetifPoll;
    el->netifShutdown = defaultNetifShutdown;
#endif

    if(config) {
        el->config = *config;
        if(config->netifInit)
            el->netifInit = config->netifInit;
        if(config->netifPoll)
            el->netifPoll = config->netifPoll;
        if(config->netifShutdown)
            el->netifShutdown = config->netifShutdown;
        /* Reset the old config */
        memset(config, 0, sizeof(UA_EventLoopConfiguration));
    }

    /* Initialize the queue */
    el->delayedTail = &el->delayedHead1;
    el->delayedHead2 = (UA_DelayedCallback*)0x01; /* sentinel value */

    /* Set the public EventLoop content */
    el->eventLoop.logger = logger;

    el->eventLoop.start = UA_EventLoopLWIP_start;
    el->eventLoop.stop = UA_EventLoopLWIP_stop;
    el->eventLoop.free = UA_EventLoopLWIP_free;
    el->eventLoop.run = UA_EventLoopLWIP_run;
    el->eventLoop.cancel = UA_EventLoopLWIP_cancel;

    el->eventLoop.dateTime_now = UA_EventLoopLWIP_DateTime_now;
    el->eventLoop.dateTime_nowMonotonic =
        UA_EventLoopLWIP_DateTime_nowMonotonic;
    el->eventLoop.dateTime_localTimeUtcOffset =
        UA_EventLoopLWIP_DateTime_localTimeUtcOffset;

    el->eventLoop.nextTimer = UA_EventLoopLWIP_nextTimer;
    el->eventLoop.addTimer = UA_EventLoopLWIP_addTimer;
    el->eventLoop.modifyTimer = UA_EventLoopLWIP_modifyTimer;
    el->eventLoop.removeTimer = UA_EventLoopLWIP_removeTimer;
    el->eventLoop.addDelayedCallback = UA_EventLoopLWIP_addDelayedCallback;
    el->eventLoop.removeDelayedCallback = UA_EventLoopLWIP_removeDelayedCallback;

    el->eventLoop.registerEventSource = UA_EventLoopLWIP_registerEventSource;
    el->eventLoop.deregisterEventSource = UA_EventLoopLWIP_deregisterEventSource;

    el->eventLoop.lock = UA_EventLoopLWIP_lock;
    el->eventLoop.unlock = UA_EventLoopLWIP_unlock;

    return &el->eventLoop;
}

/***************************/
/* Network Buffer Handling */
/***************************/

UA_StatusCode
UA_EventLoopLWIP_allocNetworkBuffer(UA_ConnectionManager *cm,
                                     uintptr_t connectionId,
                                     UA_ByteString *buf,
                                     size_t bufSize) {
    UA_LWIPConnectionManager *pcm = (UA_LWIPConnectionManager*)cm;
    /* Reuse the static tx buffer; fall back to allocation for larger messages. */
    if(pcm->txBuffer.length < bufSize)
        return UA_ByteString_allocBuffer(buf, bufSize);
    *buf = pcm->txBuffer;
    buf->length = bufSize;
    return UA_STATUSCODE_GOOD;
}

void
UA_EventLoopLWIP_freeNetworkBuffer(UA_ConnectionManager *cm,
                                    uintptr_t connectionId,
                                    UA_ByteString *buf) {
    UA_LWIPConnectionManager *pcm = (UA_LWIPConnectionManager*)cm;
    if(pcm->txBuffer.data == buf->data)
        UA_ByteString_init(buf);
    else
        UA_ByteString_clear(buf);
}

UA_StatusCode
UA_EventLoopLWIP_allocateStaticBuffers(UA_LWIPConnectionManager *pcm) {
    UA_StatusCode res =
        UA_EventLoopCommon_allocStaticBuffer(&pcm->cm.eventSource.params,
                                             UA_QUALIFIEDNAME(0, "recv-bufsize"),
                                             1u << 13, /* The default is 8 kb */
                                             &pcm->rxBuffer);

    /* Default the tx buffer to the rx size so a dedicated static send buffer
     * always exists. This avoids a malloc/free on every send without reusing
     * the rx buffer (which may still hold unprocessed received data). */
    res |= UA_EventLoopCommon_allocStaticBuffer(&pcm->cm.eventSource.params,
                                                UA_QUALIFIEDNAME(0, "send-bufsize"),
                                                (UA_UInt32)pcm->rxBuffer.length,
                                                &pcm->txBuffer);
    return res;
}

/******************/
/* Socket Options */
/******************/

enum ZIP_CMP
cmpConnectionId(const uintptr_t *a, const uintptr_t *b) {
    if(*a == *b)
        return ZIP_CMP_EQ;
    return (*a < *b) ? ZIP_CMP_LESS : ZIP_CMP_MORE;
}

UA_StatusCode
UA_EventLoopLWIP_setNonBlocking(UA_FD sockfd) {
    int opts = lwip_fcntl(sockfd, F_GETFL, 0);
    if(opts < 0 || lwip_fcntl(sockfd, F_SETFL, opts | O_NONBLOCK) < 0)
        return UA_STATUSCODE_BADINTERNALERROR;
    return UA_STATUSCODE_GOOD;
}

UA_StatusCode
UA_EventLoopLWIP_setNoSigPipe(UA_FD sockfd) {
    return UA_STATUSCODE_GOOD;
}

UA_StatusCode
UA_EventLoopLWIP_setReusable(UA_FD sockfd) {
#if SO_REUSE
    int enableReuseVal = 1;
    int res = UA_setsockopt(sockfd, SOL_SOCKET, SO_REUSEADDR,
                            (const char*)&enableReuseVal, sizeof(enableReuseVal));
    return (res == 0) ? UA_STATUSCODE_GOOD : UA_STATUSCODE_BADINTERNALERROR;
#else
    return UA_STATUSCODE_GOOD;
#endif
}

/************************/
/* Select / epoll Logic */
/************************/

/* Re-arm the self-pipe socket for the next signal by reading from it */
static void
flushSelfPipe(UA_SOCKET s) {
    char buf[128];
    ssize_t i;
    do {
        i = lwip_read(s, buf, 128);
    } while(i > 0);
}

UA_StatusCode
UA_EventLoopLWIP_registerFD(UA_EventLoopLWIP *el, UA_RegisteredFD *rfd) {
    UA_LOCK_ASSERT(&el->elMutex);
    UA_LOG_DEBUG(el->eventLoop.logger, UA_LOGCATEGORY_EVENTLOOP,
                 "Registering fd: %u", (unsigned)rfd->fd);

    /* Realloc */
    UA_RegisteredFD **fds_tmp = (UA_RegisteredFD**)
        UA_realloc(el->fds, sizeof(UA_RegisteredFD*) * (el->fdsSize + 1));
    if(!fds_tmp) {
        return UA_STATUSCODE_BADOUTOFMEMORY;
    }
    el->fds = fds_tmp;

    /* Add to the last entry */
    el->fds[el->fdsSize] = rfd;
    el->fdsSize++;
    return UA_STATUSCODE_GOOD;
}

UA_StatusCode
UA_EventLoopLWIP_modifyFD(UA_EventLoopLWIP *el, UA_RegisteredFD *rfd) {
    /* Do nothing, it is enough if the data was changed in the rfd */
    UA_LOCK_ASSERT(&el->elMutex);
    return UA_STATUSCODE_GOOD;
}

void
UA_EventLoopLWIP_deregisterFD(UA_EventLoopLWIP *el, UA_RegisteredFD *rfd) {
    UA_LOCK_ASSERT(&el->elMutex);
    UA_LOG_DEBUG(el->eventLoop.logger, UA_LOGCATEGORY_EVENTLOOP,
                 "Unregistering fd: %u", (unsigned)rfd->fd);

    /* Find the entry */
    size_t i = 0;
    for(; i < el->fdsSize; i++) {
        if(el->fds[i] == rfd)
            break;
    }

    /* Not found? */
    if(i == el->fdsSize)
        return;

    if(el->fdsSize > 1) {
        /* Move the last entry in the ith slot and realloc. */
        el->fdsSize--;
        el->fds[i] = el->fds[el->fdsSize];
        UA_RegisteredFD **fds_tmp = (UA_RegisteredFD**)
            UA_realloc(el->fds, sizeof(UA_RegisteredFD*) * el->fdsSize);
        /* if realloc fails the fds are still in a correct state with
         * possibly lost memory, so failing silently here is ok */
        if(fds_tmp)
            el->fds = fds_tmp;
    } else {
        /* Remove the last entry */
        UA_free(el->fds);
        el->fds = NULL;
        el->fdsSize = 0;
    }
}

static UA_FD
setFDSets(UA_EventLoopLWIP *el, fd_set *readset, fd_set *writeset, fd_set *errset) {
    UA_LOCK_ASSERT(&el->elMutex);

    FD_ZERO(readset);
    FD_ZERO(writeset);
    FD_ZERO(errset);

    /* Always listen on the read-end of the pipe */
    UA_FD highestfd = el->selfpipe[0];
    FD_SET(el->selfpipe[0], readset);

    for(size_t i = 0; i < el->fdsSize; i++) {
        UA_FD currentFD = el->fds[i]->fd;

        /* Add to the fd_sets */
        if(el->fds[i]->listenEvents & UA_FDEVENT_IN)
            FD_SET(currentFD, readset);
        if(el->fds[i]->listenEvents & UA_FDEVENT_OUT)
            FD_SET(currentFD, writeset);

        /* Always return errors */
        FD_SET(currentFD, errset);

        /* Highest fd? */
        if(currentFD > highestfd)
            highestfd = currentFD;
    }
    return highestfd;
}

UA_StatusCode
UA_EventLoopLWIP_pollFDs(UA_EventLoopLWIP *el, UA_DateTime listenTimeout) {
    UA_assert(listenTimeout >= 0);
    UA_LOCK_ASSERT(&el->elMutex);

    /* Call netif poll*/
    if(el->netifPoll)
        el->netifPoll((UA_EventLoop*)el);

    fd_set readset, writeset, errset;
    UA_FD highestfd = setFDSets(el, &readset, &writeset, &errset);

    /* Nothing to do? */
    if(highestfd == UA_INVALID_FD) {
        UA_LOG_TRACE(el->eventLoop.logger, UA_LOGCATEGORY_EVENTLOOP,
                     "No valid FDs for processing");
        return UA_STATUSCODE_GOOD;
    }

    struct timeval tmptv = {
        (long)(listenTimeout / UA_DATETIME_SEC),
        (long)((listenTimeout % UA_DATETIME_SEC) / UA_DATETIME_USEC)
    };

    UA_UNLOCK(&el->elMutex);
    int selectStatus = UA_select(highestfd+1, &readset, &writeset, &errset, &tmptv);
    UA_LOCK(&el->elMutex);
    if(selectStatus < 0) {
        /* We will retry, only log the error */
        UA_LOG_SOCKET_ERRNO_WRAP(
            UA_LOG_WARNING(el->eventLoop.logger, UA_LOGCATEGORY_EVENTLOOP,
                           "Error during select: %s", errno_str));
        return UA_STATUSCODE_GOOD;
    }

    /* The self-pipe has received. Clear the buffer by reading. */
    if(UA_UNLIKELY(FD_ISSET(el->selfpipe[0], &readset)))
        flushSelfPipe(el->selfpipe[0]);

    /* Loop over all registered FD to see if an event arrived. Yes, this is why
     * select is slow for many open sockets. */
    for(size_t i = 0; i < el->fdsSize; i++) {
        UA_RegisteredFD *rfd = el->fds[i];

        /* The rfd is already registered for removal. Don't process incoming
         * events any longer. */
        if(rfd->dc.callback)
            continue;

        /* Event signaled for the fd? */
        short event = 0;
        if(FD_ISSET(rfd->fd, &readset)) {
            event = UA_FDEVENT_IN;
        } else if(FD_ISSET(rfd->fd, &writeset)) {
            event = UA_FDEVENT_OUT;
        } else if(FD_ISSET(rfd->fd, &errset)) {
            event = UA_FDEVENT_ERR;
        } else {
            continue;
        }

        UA_LOG_DEBUG(el->eventLoop.logger, UA_LOGCATEGORY_EVENTLOOP,
                     "Processing event %u on fd %u", (unsigned)event,
                     (unsigned)rfd->fd);

        /* Call the EventSource callback */
        rfd->eventSourceCB(rfd->es, rfd, event);

        /* The fd has removed itself */
        if(i == el->fdsSize || rfd != el->fds[i])
            i--;
    }
    return UA_STATUSCODE_GOOD;
}

int UA_EventLoopLWIP_pipe(UA_FD fds[2]) {
    struct sockaddr_in inaddr;
    memset(&inaddr, 0, sizeof(inaddr));
    inaddr.sin_family = AF_INET;
    inaddr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    inaddr.sin_port = 0;

    UA_FD lst = UA_socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if(lst == UA_INVALID_FD)
        return -1;

    struct sockaddr_storage addr;
    memset(&addr, 0, sizeof(addr));
    socklen_t len = sizeof(addr);
    if(UA_bind(lst, (struct sockaddr*)&inaddr, sizeof(inaddr)) != 0 ||
       UA_listen(lst, 1) != 0 ||
       UA_getsockname(lst, (struct sockaddr*)&addr, &len) != 0) {
        UA_close(lst);
        return -1;
    }

    fds[0] = UA_socket(AF_INET, SOCK_STREAM, 0);
    if(fds[0] == UA_INVALID_FD ||
       UA_connect(fds[0], (struct sockaddr*)&addr, len) != 0) {
        if(fds[0] != UA_INVALID_FD)
            UA_close(fds[0]);
        UA_close(lst);
        return -1;
    }
    fds[1] = UA_accept(lst, 0, 0);
    UA_close(lst);
    if(fds[1] == UA_INVALID_FD) {
        UA_close(fds[0]);
        return -1;
    }

    UA_EventLoopLWIP_setNoSigPipe(fds[0]);
    UA_EventLoopLWIP_setReusable(fds[0]);
    UA_EventLoopLWIP_setNonBlocking(fds[0]);
    UA_EventLoopLWIP_setNoSigPipe(fds[1]);
    UA_EventLoopLWIP_setReusable(fds[1]);
    UA_EventLoopLWIP_setNonBlocking(fds[1]);
    return 0;
}

void
UA_EventLoopLWIP_cancel(UA_EventLoop *public_el) {
    UA_EventLoopLWIP *el = (UA_EventLoopLWIP*)public_el;
    /* Nothing to do if the EventLoop is not executing */
    if(!el->executing)
        return;

    /* Trigger the self-pipe */
    ssize_t err = lwip_write(el->selfpipe[1], ".", 1);
    if(err <= 0) {
        UA_LOG_SOCKET_ERRNO_WRAP(
            UA_LOG_WARNING(el->eventLoop.logger, UA_LOGCATEGORY_EVENTLOOP,
                           "Eventloop\t| Error signaling self-pipe (%s)", errno_str));
    }
}

#endif
