/* This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/.
 *
 *    Copyright 2021 (c) Fraunhofer IOSB (Author: Julius Pfrommer)
 *    Copyright 2021 (c) Fraunhofer IOSB (Author: Jan Hermes)
 *    Copyright 2026 (c) o6 Automation GmbH (Author: Julius Pfrommer)
 */

#ifndef UA_EVENTLOOP_H_
#define UA_EVENTLOOP_H_

#include <open62541/types.h>
#include <open62541/types_generated.h>
#include <open62541/util.h>
#include <open62541/plugin/log.h>
#include <open62541/plugin/certificategroup.h>

_UA_BEGIN_DECLS

struct UA_EventLoop;
typedef struct UA_EventLoop UA_EventLoop;

struct UA_EventSource;
typedef struct UA_EventSource UA_EventSource;

struct UA_ConnectionManager;
typedef struct UA_ConnectionManager UA_ConnectionManager;

struct UA_InterruptManager;
typedef struct UA_InterruptManager UA_InterruptManager;

/**
 * EventLoop Plugin API
 * ====================
 * An OPC UA-enabled application can have several clients and servers. And
 * server can serve different transport-level protocols for OPC UA. The
 * EventLoop is a central module that provides a unified control-flow for all of
 * these. Hence, several clients and servers can share an EventLoop. When they
 * do, every client and server using that EventLoop must set
 * ``externalEventLoop`` in its configuration. Otherwise, one of them may stop
 * and delete the EventLoop during its own shutdown or configuration cleanup,
 * while the others still use it. The application must keep the shared
 * EventLoop alive until all its users have finished, then stop and delete it.
 *
 * The EventLoop and the ConnectionManager implementation is
 * architecture-specific. The goal is to have a single call to "poll" (epoll,
 * kqueue, ...) in the EventLoop that covers all ConnectionManagers. Hence the
 * EventLoop plugin implementation must know implementation details of the
 * ConnectionManager implementations. So the EventLoop can extract socket
 * information, etc. from the ConnectionManagers.
 *
 * Timer Policies
 * --------------
 * A timer comes with a periodic interval in which a callback is executed. If an
 * application is congested the interval can be missed. Two different policies
 * can be used when this happens. Either schedule the next execution after the
 * interval has elapsed again from the current time onwards or stay within the
 * regular interval with respect to the original basetime. */

typedef enum {
    UA_TIMERPOLICY_ONCE = 0,        /* Execute the timer once and remove */
    UA_TIMERPOLICY_CURRENTTIME = 1, /* Repeated timer. Upon cycle miss, execute
                                     * "now" and wait exactly for the interval
                                     * until the next execution (new basetime). */
    UA_TIMERPOLICY_BASETIME = 2     /* Repeated timer. Upon cycle miss, execute
                                     * "now" and fall back into the regular
                                     * cycle from the original basetime (the
                                     * next execution might come after less
                                     * delay than the interval defines). */
} UA_TimerPolicy;

/**
 * Event Loop
 * ----------
 * The EventLoop implementation is part of the selected architecture. For
 * example, "Win32/POSIX" stands for a Windows environment with an EventLoop
 * that uses the POSIX API. Several EventLoops can be instantiated in parallel.
 * But the globally defined functions are the same everywhere. */

typedef void (*UA_Callback)(void *application, void *context);

/* Delayed callbacks are executed not when they are registered, but in the
 * following EventLoop cycle */
typedef struct UA_DelayedCallback {
    UA_atomic(struct UA_DelayedCallback *)next;
    UA_Callback callback;
    void *application;
    void *context;
} UA_DelayedCallback;

typedef enum {
    UA_EVENTLOOPSTATE_FRESH = 0,
    UA_EVENTLOOPSTATE_STOPPED,
    UA_EVENTLOOPSTATE_STARTED,
    UA_EVENTLOOPSTATE_STOPPING /* Stopping in progress, needs EventLoop
                                * cycles to finish */
} UA_EventLoopState;

struct UA_EventLoop {
    /* Configuration
     * ~~~~~~~~~~~~~~~
     * The configuration should be set before the EventLoop is started */

    const UA_Logger *logger;

    /* See the implementation-specific documentation for possible parameters.
     * The params map is cleaned up when the EventLoop is _free'd. */
    UA_KeyValueMap params;

    /* EventLoop Lifecycle
     * ~~~~~~~~~~~~~~~~~~~~
     * The EventLoop state also controls the state of the configured
     * EventSources. Stopping the EventLoop gracefully closes e.g. the open
     * network connections. The only way to process incoming events is to call
     * the 'run' method. Events are then triggering their respective callbacks
     * from within that method.*/

    const volatile UA_EventLoopState state; /* Only read the state from outside */

    /* Start the EventLoop and start all already registered EventSources */
    UA_StatusCode (*start)(UA_EventLoop *el);

    /* Stop all EventSources. This is asynchronous and might need a few
     * iterations of the main-loop to succeed. */
    void (*stop)(UA_EventLoop *el);

    /* Clean up the EventLoop and free allocated memory. Can fail if the
     * EventLoop is not stopped. */
    UA_StatusCode (*free)(UA_EventLoop *el);

    /* Wait for events and process them for at most "timeout" ms or until an
     * unrecoverable error occurs. If timeout==0, then only already received
     * events are processed. Returns immediately after processing the first
     * (batch of) event(s). */
    UA_StatusCode (*run)(UA_EventLoop *el, UA_UInt32 timeout);

    /* The "run" method is blocking and waits for events during a timeout
     * period. This cancels the "run" method to return immediately. */
    void (*cancel)(UA_EventLoop *el);

    /* EventLoop Time Domain
     * ~~~~~~~~~~~~~~~~~~~~~
     * Each EventLoop instance can manage its own time domain. This affects the
     * execution of timed callbacks and time-based sending of network packets.
     * Managing independent time domains is important when different parts of
     * the same system are synchronized to different external master clocks.
     *
     * Each EventLoop uses a "normal" and a "monotonic" clock. The monotonic
     * clock does not (necessarily) conform to the current wallclock date. But
     * its time intervals are more precise. So it is used for all internally
     * scheduled events of the EventLoop (e.g. timed callbacks and time-based
     * sending of network packets). The normal and monotonic clock sources can
     * be configured via parameters before starting the EventLoop. See the
     * architecture-specific documentation for that.
     *
     * Note that the logger configured in the EventLoop generates timestamps
     * independently. If the logger uses a different time domain than the
     * EventLoop, discrepancies may appear in the logs.
     *
     * The EventLoop clocks can be read via the following functions. See
     * `open62541/types.h` for the documentation of their equivalent globally
     * defined functions. */

    UA_DateTime (*dateTime_now)(UA_EventLoop *el);
    UA_DateTime (*dateTime_nowMonotonic)(UA_EventLoop *el);
    UA_Int64    (*dateTime_localTimeUtcOffset)(UA_EventLoop *el);

    /* Timer Callbacks
     * ~~~~~~~~~~~~~~~
     * Timer callbacks are executed at a defined time or regularly with a
     * periodic interval. The timer subsystem always uses the
     * monotonic clock. */

    /* Time of the next timer. Returns the UA_DATETIME_MAX if no timer is
     * registered. Returns the current monotonic time if a delayed
     * callback is registered for immediate execution. */
    UA_DateTime (*nextTimer)(UA_EventLoop *el);

    /* The execution interval is in ms. The first execution time is baseTime +
     * interval. If baseTime is NULL, then the current time is used for the base
     * time. The timerId is written if the pointer is non-NULL. */
    UA_StatusCode
    (*addTimer)(UA_EventLoop *el, UA_Callback cb, void *application,
                void *data, UA_Double interval_ms, const UA_DateTime *baseTime,
                UA_TimerPolicy timerPolicy, UA_UInt64 *timerId);

    /* If baseTime is NULL, use the current time as the base. */
    UA_StatusCode
    (*modifyTimer)(UA_EventLoop *el, UA_UInt64 timerId,
                   UA_Double interval_ms, const UA_DateTime *baseTime,
                   UA_TimerPolicy timerPolicy);

    void (*removeTimer)(UA_EventLoop *el, UA_UInt64 timerId);

    /* Delayed Callbacks
     * ~~~~~~~~~~~~~~~~~
     * Delayed callbacks are executed once in the next iteration of the
     * EventLoop and then deregistered automatically. A typical use case is to
     * delay a resource cleanup to a point where it is known that the resource
     * has no remaining users.
     *
     * The delayed callbacks are processed in each cycle of the EventLoop
     * between the handling of periodic callbacks and polling for (network)
     * events. The memory for the delayed callback is *NOT* automatically freed
     * after the execution. But this can be done from within the callback.
     *
     * Delayed callbacks are processed in the order in which they are added.
     *
     * The delayed callback API is thread-safe. addDelayedCallback is
     * non-blocking and can be called from an interrupt context.
     * removeDelayedCallback can take a mutex and is blocking. */

    void (*addDelayedCallback)(UA_EventLoop *el, UA_DelayedCallback *dc);
    void (*removeDelayedCallback)(UA_EventLoop *el, UA_DelayedCallback *dc);

    /* EventSources
     * ~~~~~~~~~~~~
     * EventSources are stored in a singly-linked list for direct access. But
     * only the below methods shall be used for adding and removing - this
     * impacts the lifecycle of the EventSource. For example it may be
     * auto-started if the EventLoop is already running. */

    /* Linked list of EventSources */
    UA_EventSource *eventSources;

    /* Register the ES. Immediately starts the ES if the EventLoop is already
     * started. Otherwise the ES is started together with the EventLoop. */
    UA_StatusCode
    (*registerEventSource)(UA_EventLoop *el, UA_EventSource *es);

    /* Stops the EventSource before deregistrering it */
    UA_StatusCode
    (*deregisterEventSource)(UA_EventLoop *el, UA_EventSource *es);

    /* Locking
     * ~~~~~~~
     *
     * For multi-threading the EventLoop is protected by a mutex. The mutex is
     * expected to be recursive (can be taken more than once from the same
     * thread). A common approach to avoid deadlocks is to establish an absolute
     * ordering between the locks. Where the "lower" locks needs to be taken
     * before the "upper" lock. The EventLoop-mutex is exposed here to allow it
     * to be taken from the outside. */
    void (*lock)(UA_EventLoop *el);
    void (*unlock)(UA_EventLoop *el);
};

/**
 * Event Source
 * ------------
 * Event Sources are attached to an EventLoop. Typically the event source and
 * the EventLoop are developed together and share a private API in the
 * background. */

typedef enum {
    UA_EVENTSOURCESTATE_FRESH = 0,
    UA_EVENTSOURCESTATE_STOPPED,      /* Registered but stopped */
    UA_EVENTSOURCESTATE_STARTING,
    UA_EVENTSOURCESTATE_STARTED,
    UA_EVENTSOURCESTATE_STOPPING      /* Stopping in progress, needs
                                       * EventLoop cycles to finish */
} UA_EventSourceState;

/* Type-tag for proper casting of the difference EventSource (e.g. when they are
 * looked up via UA_EventLoop_findEventSource). */
typedef enum {
    UA_EVENTSOURCETYPE_CONNECTIONMANAGER,
    UA_EVENTSOURCETYPE_INTERRUPTMANAGER
} UA_EventSourceType;

struct UA_EventSource {
    struct UA_EventSource *next; /* Singly-linked list for use by the
                                  * application that registered the ES */

    UA_EventSourceType eventSourceType;

    /* Configuration
     * ~~~~~~~~~~~~~ */
    UA_String name;                 /* Unique name of the ES */
    UA_EventLoop *eventLoop;        /* EventLoop where the ES is registered */
    UA_KeyValueMap params;

    /* Lifecycle
     * ~~~~~~~~~ */
    UA_EventSourceState state;
    UA_StatusCode (*start)(UA_EventSource *es);
    void (*stop)(UA_EventSource *es); /* Asynchronous. Iterate theven EventLoop
                                       * until the EventSource is stopped. */
    UA_StatusCode (*free)(UA_EventSource *es);
};

/**
 * Connection Manager
 * ------------------
 * Every Connection is created by a ConnectionManager. Every ConnectionManager
 * belongs to just one application. A ConnectionManager can act purely as a
 * passive "Factory" for Connections. But it can also be stateful. For example,
 * it can keep a session to an MQTT broker open which is used by individual
 * connections that are each bound to an MQTT topic. */

/* The ConnectionCallback is the only interface from the connection back to
 * the application.
 *
 * - The connectionId is initially unknown to the target application and
 *   "announced" to the application when first used first in this callback.
 *
 * - The context is attached to the connection. Initially a default context
 *   is set. The context can be replaced within the callback (via the
 *   double-pointer).
 *
 * - The state argument indicates the lifecycle of the connection. Every
 *   connection calls the callback a last time with UA_CONNECTIONSTATE_CLOSING.
 *   Protocols individually can forward diagnostic information relevant to the
 *   state as part of the key-value parameters.
 *
 * - The parameters are a key-value list with additional information. The
 *   possible keys and their meaning are documented for the individual
 *   ConnectionManager implementations.
 *
 * - The msg ByteString is the message (or packet) received on the
 *   connection. Can be empty. */
typedef void
(*UA_ConnectionManager_connectionCallback)
     (UA_ConnectionManager *cm, uintptr_t connectionId,
      void *application, void **connectionContext, UA_ConnectionState state,
      const UA_KeyValueMap *params, UA_ByteString msg);

/**
 * TLS Configuration
 * -----------------
 * Each HTTP or WebSocket ConnectionManager has one TLS configuration shared by all its
 * connections. Pass it to the constructor. Use separate managers when independent
 * identities or trust policies are required. Construct and register the managers on the
 * client/server EventLoop after configuring security and before connecting or starting
 * the server.
 *
 * A NULL configuration or zero initialization selects system trust without a local
 * identity. A successful constructor moves the configuration and zeros the source. On
 * failure, it returns NULL and leaves ownership with the caller. The manager clears
 * owned material when freed. Private keys must be decrypted DER; use
 * UA_CertificateUtils_decryptPrivateKey to prepare them.
 *
 * UA_TLSVERIFY_BORROWED references an existing CertificateGroup. UA_TLSVERIFY_OWNED
 * embeds a group whose lifecycle is transferred to the manager. A borrowed group must
 * have a stable address and outlive the manager. Use the final client/server object's
 * group or application-owned storage. For managers on a shared external EventLoop, the
 * application must ensure this lifetime and coordinate cleanup.
 *
 * The CertificateGroup decides trust, issuer/CRL handling and rejected-certificate
 * storage. An explicitly selected group with a NULL verifyCertificate accepts any
 * chain, following the CertificateGroup contract. The transport checks the hostname and
 * TLS certificate purpose. The application protocol verifies the OPC UA ApplicationUri.
 *
 * A borrowed group can be shared with SecureChannel verification or other managers when
 * the trust policy is identical. A separate group can represent DefaultHttpsGroup. The
 * application selects the group explicitly.
 *
 * The libwebsockets implementation supports TLS configuration with its OpenSSL backend.
 * Other TLS backends reject non-NULL configurations. TLS session resumption is disabled
 * so each new connection consults current trust settings, including changes made to a
 * borrowed group. Mutating that group must be serialized with the EventLoop or
 * synchronized by the plugin.
 */
typedef enum {
    UA_TLSVERIFY_SYSTEM = 0,
    UA_TLSVERIFY_BORROWED,
    UA_TLSVERIFY_OWNED
} UA_TlsVerificationMode;

typedef struct {
    UA_TlsVerificationMode mode;
    union {
        UA_CertificateGroup *borrowed;
        UA_CertificateGroup owned;
    } group;
} UA_TlsVerification;

typedef struct {
    UA_ByteString certificateChain; /* Concatenated DER or PEM, leaf first */
    UA_ByteString privateKey;       /* Decrypted DER */
    UA_TlsVerification verification;
} UA_TlsConfig;

/* Clears identity material (including zeroing the private key) and an owned
 * group. Never clears a borrowed group. No generic deep-copy operation exists. */
UA_EXPORT void UA_TlsConfig_clear(UA_TlsConfig *config);

struct UA_ConnectionManager {
    /* Every ConnectionManager is treated like an EventSource from the
     * perspective of the EventLoop. */
    UA_EventSource eventSource;

    /* Name of the protocol supported by the ConnectionManager. For example
     * "mqtt", "udp", "mqtt". */
    UA_String protocol;

    /* Open a Connection
     * ~~~~~~~~~~~~~~~~~
     * Connecting is asynchronous. The connection-callback is called when the
     * connection is open (status=GOOD) or aborted (status!=GOOD) when
     * connecting failed.
     *
     * Some ConnectionManagers can also passively listen for new connections.
     * Configuration parameters for this are passed via the key-value list. The
     * `context` pointer of the listening connection is also set as the initial
     * context of newly opened connections.
     *
     * The parameters describe the connection. For example hostname and port
     * (for TCP). Other protocols (e.g. MQTT, AMQP, etc.) may required
     * additional arguments to open a connection in the key-value list.
     *
     * The provided context is set as the initial context attached to this
     * connection. It is already set before the first call to
     * connectionCallback.
     *
     * The connection can be opened synchronously or asynchronously.
     *
     * - For synchronous connection, the connectionCallback is called with the
     *   status UA_CONNECTIONSTATE_ESTABLISHED immediately from within the
     *   openConnection operation.
     *
     * - In the asynchronous case the connectionCallback is called immediately
     *   from within the openConnection operation with the status
     *   UA_CONNECTIONSTATE_OPENING. The connectionCallback is called with the
     *   status UA_CONNECTIONSTATE_ESTABLISHED once the connection has fully
     *   opened.
     *
     * Note that a single call to openConnection might open multiple
     * connections. For example listening on IPv4 and IPv6 for a single
     * hostname. Each protocol implementation documents whether multiple
     * connections might be opened at once. */
    UA_StatusCode
    (*openConnection)(UA_ConnectionManager *cm, const UA_KeyValueMap *params,
                      void *application, void *context,
                      UA_ConnectionManager_connectionCallback connectionCallback);

    /* Send a message over a Connection
     * ~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~
     * Sending is asynchronous. That is, the function returns before the message
     * is ACKed from remote. The memory for the buffer is expected to be
     * allocated with allocNetworkBuffer and is released internally (also if
     * sending fails).
     *
     * Some ConnectionManagers can accept additional parameters for sending. For
     * example a tx-time for sending in time-synchronized TSN settings. */
    UA_StatusCode
    (*sendWithConnection)(UA_ConnectionManager *cm, uintptr_t connectionId,
                          const UA_KeyValueMap *params, UA_ByteString *buf);

    /* Close a Connection
     * ~~~~~~~~~~~~~~~~~~
     * When a connection is closed its `connectionCallback` is called with
     * (status=BadConnectionClosed, msg=empty). Then the connection is cleared
     * up inside the ConnectionManager. This is the case both for connections
     * that are actively closed and those that are closed remotely. The return
     * code is non-good only if the connection is already closed. */
    UA_StatusCode
    (*closeConnection)(UA_ConnectionManager *cm, uintptr_t connectionId);

    /* Buffer Management
     * ~~~~~~~~~~~~~~~~~
     * Each ConnectionManager allocates and frees his own memory for the network
     * buffers. This enables, for example, zero-copy neworking mechanisms. The
     * connectionId is part of the API to enable cases where memory is
     * statically allocated for every connection */
    UA_StatusCode
    (*allocNetworkBuffer)(UA_ConnectionManager *cm, uintptr_t connectionId,
                          UA_ByteString *buf, size_t bufSize);
    void
    (*freeNetworkBuffer)(UA_ConnectionManager *cm, uintptr_t connectionId,
                         UA_ByteString *buf);
};

/**
 * Interrupt Manager
 * -----------------
 * The Interrupt Manager allows to register to listen for system interrupts.
 * Triggering the interrupt calls the callback associated with it.
 *
 * The implementations of the interrupt manager for the different platforms
 * shall be designed such that:
 *
 * - Registered interrupts are only intercepted from within the running EventLoop
 * - Processing an interrupt in the EventLoop is handled similarly to handling a
 *   network event: all methods and also memory allocation are available from
 *   within the interrupt callback. */

/* Interrupts can have additional key-value 'instanceInfos' for each individual
 * triggering. See the architecture-specific documentation. */
typedef void
(*UA_InterruptCallback)(UA_InterruptManager *im,
                        uintptr_t interruptHandle, void *interruptContext,
                        const UA_KeyValueMap *instanceInfos);

struct UA_InterruptManager {
    /* Every InterruptManager is treated like an EventSource from the
     * perspective of the EventLoop. */
    UA_EventSource eventSource;

    /* Register an interrupt. The handle and context information is passed
     * through to the callback.
     *
     * The interruptHandle is a numerical identifier of the interrupt. In some
     * cases, such as POSIX signals, this is enough information to register
     * callback. For other interrupt systems (architectures) additional
     * parameters may be required and can be passed in via the parameters
     * key-value list. See the implementation-specific documentation.
     *
     * The interruptContext is opaque user-defined information and passed
     * through to the callback without modification. */
    UA_StatusCode
    (*registerInterrupt)(UA_InterruptManager *im, uintptr_t interruptHandle,
                         const UA_KeyValueMap *params,
                         UA_InterruptCallback callback, void *interruptContext);

    /* Remove a registered interrupt. Returns no error code if the interrupt is
     * already deregistered. */
    void
    (*deregisterInterrupt)(UA_InterruptManager *im, uintptr_t interruptHandle);
};

#if (defined(UA_ARCHITECTURE_POSIX) && !defined(UA_ARCHITECTURE_LWIP)) || defined(UA_ARCHITECTURE_WIN32)

/**
 * Native EventLoop Implementations
 * --------------------------------
 * POSIX uses readiness polling. Win32 uses I/O completion ports. Configuration
 * parameters must be set before starting the EventLoop.
 *
 * **Clock configuration (Linux and BSDs only)**
 *
 * 0:clock-source [int32]
 *    Clock source (default: CLOCK_REALTIME).
 *
 * 0:clock-source-monotonic [int32]:
 *   Clock source used for time intervals. A non-monotonic source can be used as
 *   well. But expect accordingly longer sleep-times for timed events when the
 *   clock is set to the past. See the man-page of "clock_gettime" on how to get
 *   a clock source id for a character-device such as /dev/ptp0. (default:
 *   CLOCK_MONOTONIC_RAW) */

#if defined(UA_ARCHITECTURE_POSIX) && !defined(UA_ARCHITECTURE_LWIP)
UA_EXPORT UA_EventLoop *
UA_EventLoop_new_POSIX(const UA_Logger *logger);
#endif

#ifdef UA_ARCHITECTURE_WIN32
UA_EXPORT UA_EventLoop *
UA_EventLoop_new_WIN32(const UA_Logger *logger);
#endif

#ifdef UA_ENABLE_EVENTLOOP_GLIB

/**
 * GLib EventLoop Implementation
 * ------------------------------
 * A drop-in alternative to ``UA_EventLoop_new_POSIX`` that is driven by a
 * GLib ``GMainContext`` instead of directly calling select()/epoll_wait().
 * All ConnectionManagers documented below (TCP, UDP, Ethernet, ...) work
 * unchanged with this EventLoop.
 *
 * Once started, the EventLoop attaches a ``GSource`` to the given
 * ``GMainContext``. From that point on, sockets and timers are serviced
 * automatically whenever that context is iterated -- for example by
 * ``g_main_loop_run()``, ``gtk_main()``, ``g_application_run()``, or any
 * other GLib-based application main loop. It is therefore not necessary to
 * call the EventLoop's own ``run`` method at all; the open62541 stack can be
 * fully driven by GLib. ``run`` is still provided (performing a single
 * bounded iteration of the ``GMainContext``) for backwards compatibility
 * with code that pumps the EventLoop itself (e.g. ``UA_Server_run``).
 *
 * @param logger The logger for the EventLoop.
 * @param glibMainContext The ``GMainContext*`` to attach to. If ``NULL``,
 *        the process-wide default context (``g_main_context_default()``) is
 *        used -- the same context iterated by a plain
 *        ``g_main_loop_new(NULL, ...)`` or by GTK/GNOME applications. */
UA_EXPORT UA_EventLoop *
UA_EventLoop_new_GLib(const UA_Logger *logger, void *glibMainContext);

#endif /* UA_ENABLE_EVENTLOOP_GLIB */

/**
 * TCP Connection Manager
 * ~~~~~~~~~~~~~~~~~~~~~~
 * Listens on the network and manages TCP connections. This should be available
 * for all architectures.
 *
 * The `openConnection` callback is used to create both client and server
 * sockets. A server socket listens and accepts incoming connections (creates an
 * active connection). This is distinguished by the key-value parameters passed
 * to `openConnection`. A single call can create multiple server sockets.
 *
 * For each configured hostname, the POSIX connection manager attempts to
 * listen on all resolved IPv4 and IPv6 addresses using the same port. With
 * port 0, the operating system selects a port independently for each hostname.
 * If the selected port is already in use on another address, up to five
 * candidate ports are tried. Partial success is allowed. The connection
 * manager keeps all listeners successfully established on the final port
 * and reports success if at least one listener was opened across all
 * configured hostnames.
 *
 * The `connectionCallback` of the server socket and `context` of the server
 * socket is reused for each new connection. But the key-value parameters for
 * the first callback are different between server and client connections.
 *
 * **Configuration parameters for the ConnectionManager (set before start)**
 *
 * 0:max-connections [uint32]
 *    max connections (default: 0 -> unbounded).
 *    The server sockets get deactivated if the limit is reached.
 *
 * 0:recv-bufsize [uint32]
 *    Size of the buffer that is statically allocated for receiving messages
 *    (default 64kB).
 *
 * 0:send-bufsize [uint32]
 *    Size of the statically allocated buffer for sending messages. The buffer
 *    is reused for every `allocNetworkBuffer` to avoid a heap allocation per
 *    message; a message larger than the buffer falls back to a fresh
 *    allocation. A dedicated send buffer is used (never the recv buffer), so
 *    sending while received data is still being processed is safe. If
 *    undefined, the send buffer defaults to the recv-bufsize.
 *
 * **Open Connection Parameters:**
 *
 * 0:address [string | array of string]
 *    Hostname or IPv4/v6 address for the connection (scalar parameter required
 *    for active connections). For listen-connections the address contains the
 *    local hostnames or IP addresses for listening. If undefined, listen on all
 *    interfaces INADDR_ANY. (default: undefined)
 *
 * 0:port [uint16]
 *    Port of the target host (required).
 *
 * 0:listen [boolean]
 *    Listen-connection or active-connection (default: false)
 *
 * 0:validate [boolean]
 *    If true, the connection setup will act as a dry-run without actually
 *    creating any connection but solely validating the provided parameters
 *    (default: false)
 *
 * **Active Connection Connection Callback Parameters (first callback only):**
 *
 * 0:remote-address [string]
 *    Address of the remote side (hostname or IP address).
 *
 * **Listen Connection Connection Callback Parameters (at establishment):**
 *
 * Listener setup can be asynchronous: ``openConnection`` may return before
 * binding and listening have completed. In this case, the initial
 * ``UA_CONNECTIONSTATE_OPENING`` callback may omit the bound address and port.
 * These are provided in the ``UA_CONNECTIONSTATE_ESTABLISHED`` callback once
 * the listener is ready to accept connections.
 *
 * 0:listen-address [string]
 *    Local address (IP or hostname) for the new listen-connection.
 *
 * 0:listen-port [uint16]
 *    Port on which the new connection listens.
 *
 * **Send Parameters:**
 *
 * No additional parameters for sending over an established TCP socket
 * defined. */
#if defined(UA_ARCHITECTURE_POSIX) && !defined(UA_ARCHITECTURE_LWIP)
UA_EXPORT UA_ConnectionManager *
UA_ConnectionManager_new_POSIX_TCP(const UA_String eventSourceName);
#endif

#ifdef UA_ARCHITECTURE_WIN32
UA_EXPORT UA_ConnectionManager *
UA_ConnectionManager_new_WIN32_TCP(const UA_String eventSourceName);
#endif

/**
 * UDP Connection Manager
 * ~~~~~~~~~~~~~~~~~~~~~~
 * Manages UDP connections. This should be available for all architectures. The
 * configuration parameters have to set before calling _start to take effect.
 *
 * For each configured hostname, the POSIX connection manager attempts to
 * listen on all resolved IPv4 and IPv6 addresses using the same port. With
 * port 0, the operating system selects a port independently for each hostname.
 * If the selected port is already in use on another address, up to five
 * candidate ports are tried. Partial success is allowed. The connection
 * manager keeps all listeners successfully established on the final port
 * and reports success if at least one listener was opened across all
 * configured hostnames.
 *
 * **Configuration parameters for the ConnectionManager (set before start)**
 *
 * 0:recv-bufsize [uint32]
 *    Size of the buffer that is statically allocated for receiving messages
 *    (default 64kB).
 *
 * 0:send-bufsize [uint32]
 *    Size of the statically allocated buffer for sending messages. The buffer
 *    is reused for every `allocNetworkBuffer` to avoid a heap allocation per
 *    message; a message larger than the buffer falls back to a fresh
 *    allocation. A dedicated send buffer is used (never the recv buffer), so
 *    sending while received data is still being processed is safe. If
 *    undefined, the send buffer defaults to the recv-bufsize.
 *
 * **Open Connection Parameters:**
 *
 * 0:listen [boolean]
 *    Use the connection for listening or for sending (default: false)
 *
 * 0:address [string | string array]
 *    Hostname (or IPv4/v6 address) for sending or receiving. A scalar is
 *    required for sending. For listening a string array for the list-hostnames
 *    is possible as well (default: list on all hostnames).
 *
 * 0:port [uint16]
 *    Port for sending or listening (required).
 *
 * 0:interface [string]
 *    Network interface for listening or sending (e.g. when using multicast
 *    addresses). Can be either the IP address of the network interface
 *    or the interface name (e.g. 'eth0').
 *
 * 0:ttl [uint32]
 *    Multicast time to live, (optional, default: 1 - meaning multicast is
 *    available only to the local subnet).
 *
 * 0:loopback [boolean]
 *    Whether or not to use multicast loopback, enabling local interfaces
 *    belonging to the multicast group to receive packages. (default: enabled).
 *
 * 0:reuse [boolean]
 *    Enables sharing of the same listening address on different sockets
 *    (default: disabled).
 *
 * 0:sockpriority [uint32]
 *    The socket priority (optional) - only available on linux. packets with a
 *    higher priority may be processed first depending on the selected device
 *    queueing discipline. Setting a priority outside the range 0 to 6 requires
 *    the CAP_NET_ADMIN capability (on Linux).
 *
 * 0:validate [boolean]
 *    If true, the connection setup will act as a dry-run without actually
 *    creating any connection but solely validating the provided parameters
 *    (default: false)
 *
 * **Connection Callback Parameters:**
 *
 * 0:remote-address [string]
 *    Contains the remote IP address.
 *
 * 0:remote-port [uint16]
 *    Contains the remote port.
 *
 * **Send Parameters:**
 *
 * No additional parameters for sending over an UDP connection defined. */
#if defined(UA_ARCHITECTURE_POSIX) && !defined(UA_ARCHITECTURE_LWIP)
UA_EXPORT UA_ConnectionManager *
UA_ConnectionManager_new_POSIX_UDP(const UA_String eventSourceName);
#endif

#ifdef UA_ARCHITECTURE_WIN32
UA_EXPORT UA_ConnectionManager *
UA_ConnectionManager_new_WIN32_UDP(const UA_String eventSourceName);
#endif

#if defined(__linux__) /* Linux only so far */

/**
 * Ethernet Connection Manager
 * ~~~~~~~~~~~~~~~~~~~~~~~~~~~
 * Listens on the network and manages UDP connections. This should be available
 * for all architectures. The configuration parameters have to set before
 * calling _start to take effect.
 *
 * **Configuration parameters for the ConnectionManager (set before start)**
 *
 * 0:recv-bufsize [uint32]
 *    Size of the buffer that is statically allocated for receiving messages
 *    (default 64kB).
 *
 * 0:send-bufsize [uint32]
 *    Size of the statically allocated buffer for sending messages. The buffer
 *    is reused for every `allocNetworkBuffer` to avoid a heap allocation per
 *    message; a message larger than the buffer falls back to a fresh
 *    allocation. A dedicated send buffer is used (never the recv buffer), so
 *    sending while received data is still being processed is safe. If
 *    undefined, the send buffer defaults to the recv-bufsize.
 *
 * **Open Connection Parameters:**
 *
 * 0:listen [bool]
 *    The connection is either for sending or for listening (default: false).
 *
 * 0:interface [string]
 *    The name of the Ethernet interface to use (required).
 *
 * 0:address [string]
 *    MAC target address consisting of six groups of hexadecimal digits
 *    separated by hyphens such as 01-23-45-67-89-ab. For sending this is a
 *    required parameter. For listening this is a multicast address that the
 *    connections tries to register for.
 *
 * 0:priority [int32]
 *    Set the socket priority for sending (cf. SO_PRIORITY)
 *
 * 0:ethertype [uint16]
 *    EtherType for sending and receiving frames (optional). For listening
 *    connections, this filters out all frames with different EtherTypes.
 *
 * 0:promiscuous [bool]
 *    Receive frames also for different target addresses. Defined only for
 *    listening connections (default: false).
 *
 * 0:vid [uint16]
 *    12-bit VLAN identifier (optional for send connections).
 *
 * 0:pcp [byte]
 *    3-bit priority code point (optional for send connections).
 *
 * 0:dei [bool]
 *    1-bit drop eligible indicator (optional for send connections).
 *
 * 0:validate [boolean]
 *    If true, the connection setup will act as a dry-run without actually
 *    creating any connection but solely validating the provided parameters
 *    (default: false)
 *
 * Sending with a txtime (for Time-Sensitive Networking) is possible on recent
 * Linux kernels, If enabled for the socket, then a txtime parameters can be
 * passed to `sendWithConnection`. Note that the clock source for txtime sending
 * is the monotonic clock source set for the entire EventLoop. Check the
 * EventLoop parameters for how to set that e.g. to a PTP clock source. The
 * txtime parameters uses Linux conventions.
 *
 * 0:txtime-enable [bool]
 *    Enable sending with a txtime for the connection (default: false).
 *
 * 0:txtime-flags [uint32]
 *    txtime flags set for the socket (default: SOF_TXTIME_REPORT_ERRORS).
 *
 * **Send Parameters (only with txtime enabled for the connection)**
 *
 * 0:txtime [datetime]
 *    Time when the message is sent out (Datetime has 100ns precision) for the
 *    "monotonic" clock source of the EventLoop.
 *
 * 0:txtime-pico [uint16]
 *    Picoseconds added to the txtime timestamp (default: 0).
 *
 * 0:txtime-drop-late [bool]
 *    Drop message if it cannot be sent in time (default: true). */
UA_EXPORT UA_ConnectionManager *
UA_ConnectionManager_new_POSIX_Ethernet(const UA_String eventSourceName);
#endif


/**
 * HTTP Connection Manager
 * ~~~~~~~~~~~~~~~~~~~~~~~
 *
 * The HTTP ConnectionManager uses libwebsockets for HTTP client and server
 * connections. A server listener announces each accepted peer connection
 * with its own connection id and context. Request bodies are reassembled and
 * delivered in a callback on that accepted connection. Send the response with
 * ``sendWithConnection`` and the accepted connection id. Sequential HTTP/1.1
 * keep-alive requests reuse the same id and context.
 *
 * The constructor's ``tlsConfig`` may be NULL. This selects system trust without a
 * local certificate or private key. With TLS support enabled, the manager can open TLS
 * client connections but cannot present a client certificate or create TLS listeners.
 * Plain connections are supported. The ``tls`` connection parameter controls whether a
 * connection uses TLS; passing NULL does not disable TLS.
 *
 * **Open Connection Parameters:**
 *
 * 0:address [string]
 *    Remote hostname or IPv4/IPv6 address for clients (required), or local
 *    interface for listeners. Listeners default to all interfaces.
 *
 * 0:port [uint16]
 *    Remote or listening port (required; zero selects a dynamic server port).
 *
 * 0:content-coding-policy [string]
 *    Server responses only. ``identity`` forces an uncompressed response;
 *    ``gzip`` restricts negotiation to gzip or identity. This lets an
 *    application protocol narrow the generic HTTP coding set.
 *
 * 0:timeout [uint16]
 *    Connection or request timeout in seconds (default: 30). For listeners,
 *    this is also the absolute deadline for receiving each complete request;
 *    receiving more bytes does not extend that deadline.

 * 0:max-connections [uint32]
 *    Maximum accepted connections per HTTP listener (default: 100). A zero
 *    value selects the default.
 *
 * 0:listen [boolean]
 *    Create a listening connection (default: false).
 *
 * 0:tls [boolean]
 *    Encrypt the connection with TLS (default: false).
 *
 * 0:tls-verify-hostname [boolean]
 *    Clients only. Verify the peer's hostname (default: true). For HTTP this also
 *    applies after an HTTP-to-HTTPS redirect, even if ``tls`` is initially false.
 *
 * 0:tls-client-auth [string]
 *    TLS listeners only. "none" (default), "optional" (verify a certificate if
 *    presented), or "required" (require and verify a client certificate).
 *
 * These behavior parameters are captured when opening the connection. Listener settings
 * apply to accepted connections. Wrong types, values and roles are rejected. Identity
 * and trust come from the constructor configuration.
 *
 * TLS uses the manager-wide configuration. A TLS listener requires a local certificate
 * and key. HTTP clients also use this configuration when a plain HTTP request redirects
 * to HTTPS.
 *
 * 0:recv-max-message-size [uint32]
 *    Maximum size of a reassembled response body for clients or request body
 *    on the wire for listeners. Zero or omission means unlimited.
 *
 * 0:recv-max-decompressed-message-size [uint32]
 *    Maximum request body size after HTTP Content-Encoding decompression for
 *    listeners, or response body size after decompression for clients. It
 *    defaults to ``recv-max-message-size`` when that limit is set, otherwise
 *    to 64 MiB for listeners. A client only advertises supported compression
 *    when this limit is non-zero.
 *
 * 0:send-max-message-size [uint32]
 *    Maximum request body size for clients or response body size for listeners.
 *    Zero or omission means unlimited.
 *
 * 0:validate [boolean]
 *    Validate parameters without opening a connection.
 *
 * **Send Parameters:**
 *
 * 0:path [string]
 *    Request-target path (default: ``/``).
 *
 * 0:method [string]
 *    HTTP request method (default: ``GET``).
 *
 * 0:status-code [uint16]
 *    HTTP response status for server requests (default: 200). Not valid for
 *    client requests.
 *
 * 0:headers [KeyValuePair array]
 *    Additional request or response headers. Every pair uses the header name as
 *    its QualifiedName with namespace index zero and a scalar String value.
 *    Header names are case-insensitive. Content-Length, Transfer-Encoding and
 *    Connection are managed internally and cannot be supplied.
 *
 * 0:request-handle [Variant]
 *    Opaque caller-defined metadata for an HTTP client request. Scalar, array
 *    and custom DataTypes are accepted. The value is copied when sending,
 *    returned unchanged in every response callback and never transmitted as
 *    an HTTP header. Concurrent client requests require handles; callers are
 *    responsible for choosing values that distinguish their requests. Without
 *    a handle only one request may be outstanding.
 *
 * 0:timeout [uint16]
 *    Timeout in seconds for this request. Zero or omission uses the timeout
 *    configured when opening the client binding.
 *
 * The ``buf`` argument passed to ``sendWithConnection`` is used as the request
 * body. It may be ``NULL`` for an empty body and, like all ConnectionManager
 * send buffers, is released internally even if sending fails.
 *
 * Listener callbacks provide ``listen-address`` and ``listen-port``. An
 * accepted connection is first announced with ``remote-address`` and an empty
 * body. Its subsequent request callbacks provide ``method``, ``path``,
 * ``headers``, ``remote-address`` and ``request-random``. The latter is a
 * 32-byte ByteString filled by the libwebsockets platform random source. Client
 * response callbacks provide ``status-code`` and ``headers`` when the response
 * is established. Identity response-body fragments also provide
 * ``content-length``. Decompressed fragments omit it because the wire length
 * no longer describes the delivered body. A final callback contains
 * ``response-complete`` set to true and an
 * empty body. It also contains ``request-status`` with the terminal transport
 * StatusCode. All callbacks contain ``request-handle`` when it was supplied
 * by the caller. A failed client request does not close sibling requests or
 * the client binding.
 *
 * Every accepted peer connection has an independent connection context and
 * produces exactly one final ``UA_CONNECTIONSTATE_CLOSING`` callback. Its
 * connection id remains valid across sequential requests until it is
 * explicitly closed, the peer disconnects or the configured inactivity
 * timeout expires. Only one request is active at a time on an HTTP/1.1
 * connection. Closing a listener also closes all of its accepted connections
 * before the ConnectionManager reaches the stopped state. Incoming chunked
 * request bodies are decoded and delivered as one reassembled message. */
UA_EXPORT UA_ConnectionManager *
UA_ConnectionManager_new_HTTP(const UA_String eventSourceName,
                              UA_TlsConfig *tlsConfig);

/**
 * libwebsockets WebSocket Connection Manager
 * ~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~
 * Provides WebSocket client and server connections. Each buffer passed to
 * ``sendWithConnection`` is sent as one binary WebSocket message. Incoming
 * fragments belonging to one WebSocket message are reassembled and delivered
 * together in one connection callback.
 *
 * The constructor's ``tlsConfig`` may be NULL. This selects system trust without a
 * local certificate or private key. With TLS support enabled, the manager can open TLS
 * client connections but cannot present a client certificate or create TLS listeners.
 * Plain connections are supported. The ``tls`` connection parameter controls whether a
 * connection uses TLS; passing NULL does not disable TLS.
 *
 * **Open Connection Parameters:**
 *
 * 0:address [string]
 *    Remote hostname for clients or local interface for listeners. Listeners
 *    default to all interfaces.
 *
 * 0:port [uint16]
 *    Remote or listening port (required; zero selects a dynamic server port).
 *
 * 0:listen [boolean]
 *    Create a listening connection (default: false).
 *
 * 0:path [string]
 *    WebSocket request path (default: ``/``). Clients request this path and
 *    listeners reject upgrade requests for any other path.
 *
 * 0:subprotocol [string]
 *    WebSocket subprotocol to request or accept. By default no subprotocol is
 *    negotiated. When configured, listeners reject clients that do not
 *    offer this exact subprotocol. A client may offer additional protocols.
 *
 * 0:binary-only [boolean]
 *    Reject incoming text messages and accept only binary WebSocket messages
 *    (default: true).
 *
 * 0:tls [boolean]
 *    Encrypt the connection with TLS (default: false).
 *
 * 0:tls-verify-hostname [boolean]
 *    Clients only. Verify the peer's hostname (default: true).
 *
 * 0:tls-client-auth [string]
 *    TLS listeners only. "none" (default), "optional" (verify a certificate if
 *    presented), or "required" (require and verify a client certificate).
 *
 * These behavior parameters are captured when opening the connection. Listener settings
 * apply to accepted connections. Wrong types, values and roles are rejected. Identity
 * and trust come from the constructor configuration.
 *
 * TLS uses the manager-wide configuration. A TLS listener requires a local certificate
 * and key.
 *
 * 0:recv-max-message-size [uint32]
 *    Maximum size of one reconstructed incoming WebSocket message. Zero or
 *    omission means unlimited. For ``opcua+uacp`` this is the negotiated
 *    receive buffer size because each WebSocket message carries one UACP
 *    MessageChunk.
 *
 * 0:send-max-message-size [uint32]
 *    Maximum size of one outgoing WebSocket message. Zero or omission means
 *    unlimited. For ``opcua+uacp`` this is the negotiated send buffer size.
 *    ``allocNetworkBuffer`` returns BadOutOfRange for larger requests.
 *
 * 0:send-max-queue-size [uint32]
 *    Maximum total payload size queued for sending on one connection. Zero or
 *    omission means unlimited. ``sendWithConnection`` returns BadOutOfRange
 *    if the message alone exceeds the limit and BadWouldBlock if queued
 *    messages leave too little space. Both errors consume the buffer.
 *
 * 0:validate [boolean]
 *    Validate parameters without opening a connection.
 *
 * Listener callbacks provide ``listen-address`` and ``listen-port``. Active and
 * accepted connections provide ``remote-address``. Secure client connections validate
 * the server certificate and hostname using the selected CertificateGroup or the system
 * trust store. On a TLS verification failure, closing callbacks include ``status``
 * [StatusCode] with the group result when available.
 */
UA_EXPORT UA_ConnectionManager *
UA_ConnectionManager_new_LWS_WebSocket(const UA_String eventSourceName,
                                       UA_TlsConfig *tlsConfig);

/**
 * MQTT Connection Manager
 * ~~~~~~~~~~~~~~~~~~~~~~~
 * The MQTT ConnectionManager reuses the TCP ConnectionManager that is
 * configured in the EventLoop. Hence the MQTT ConnectionManager is platform
 * agnostic and does not require porting. An MQTT connection is for a
 * combination of broker and topic. The MQTT ConnectionManager can group
 * connections to the same broker in the background. Hence adding multiple
 * connections for the same broker is "cheap". To have individual control,
 * separate connections are created for each topic and for each direction
 * (publishing / subscribing).
 *
 * **Open Connection Parameters:**
 *
 * 0:address [string]
 *    Hostname or IPv4/v6 address of the MQTT broker (required).
 *
 * 0:port [uint16]
 *    Port of the MQTT broker (default: 1883).
 *
 * 0:username [string]
 *    Username to use (default: none)
 *
 * 0:password [string]
 *    Password to use (default: none)
 *
 * 0:useSSL [bool]
 *    Encrypt the broker connection with TLS (default: false).
 *
 * 0:certificate [bytestring]
 *    DER or PEM encoded client certificate for mutual TLS.
 *
 * 0:private-key [bytestring]
 *    DER or PEM encoded private key for ``certificate``.
 *
 * 0:private-key-password [string]
 *    Password for an encrypted private key.
 *
 * 0:ca-certificate [bytestring]
 *    DER or PEM encoded CA certificate used to validate the broker
 *    certificate. If omitted, the system trust store is used. The broker
 *    certificate and hostname are always validated for TLS connections.
 *
 * 0:keep-alive [uint16]
 *   Number of seconds for the keep-alive (ping) (default: 400).
 *
 * 0:validate [boolean]
 *    If true, the connection setup will act as a dry-run without actually
 *    creating any connection but solely validating the provided parameters
 *    (default: false)
 *
 * 0:topic [string]
 *    Topic to which the connection is associated (required).
 *
 * 0:subscribe [bool]
 *    Subscribe to the topic (default: false). Otherwise it is only possible to
 *    publish on the topic. Subscribed topics can also be published to.
 *
 * **Connection Callback Parameters:**
 *
 * 0:topic [string]
 *    The value set during connect.
 *
 * 0:subscribe [bool]
 *    The value set during connect.
 *
 * **Send Parameters:**
 *
 * No additional parameters for sending over an Ethernet connection defined. */
UA_EXPORT UA_ConnectionManager *
UA_ConnectionManager_new_MQTT(const UA_String eventSourceName);

/**
 * Libwebsockets MQTT Connection Manager
 * ~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~
 * Implements the same MQTT ConnectionManager contract and parameters as
 * ``UA_ConnectionManager_new_MQTT``, using the MQTT client role provided by
 * libwebsockets. Enable this implementation with ``UA_ENABLE_LWS_MQTT``. The
 * libwebsockets library must be built with
 * ``LWS_ROLE_MQTT=ON``. */
UA_EXPORT UA_ConnectionManager *
UA_ConnectionManager_new_LWS_MQTT(const UA_String eventSourceName);

/**
 * Signal Interrupt Manager
 * ~~~~~~~~~~~~~~~~~~~~~~~~
 * Create an instance of the interrupt manager that handles POSX signals. This
 * interrupt manager takes the numerical interrupt identifiers from <signal.h>
 * for the interruptHandle. */
#if defined(UA_ARCHITECTURE_POSIX) && !defined(UA_ARCHITECTURE_LWIP)
UA_EXPORT UA_InterruptManager *
UA_InterruptManager_new_POSIX(const UA_String eventSourceName);
#endif

#ifdef UA_ARCHITECTURE_WIN32
UA_EXPORT UA_InterruptManager *
UA_InterruptManager_new_WIN32(const UA_String eventSourceName);
#endif

#ifdef UA_ENABLE_EVENTLOOP_GLIB

/**
 * GLib Signal Interrupt Manager
 * ~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~
 * Same contract as UA_InterruptManager_new_POSIX (interruptHandle is a
 * <signal.h> signal number), but each interrupt is registered as a native
 * GLib GSource (g_unix_signal_source_new) attached to the GMainContext of
 * the owning EventLoop (see UA_EventLoop_new_GLib), instead of installing a
 * sigaction handler writing to a self-pipe. GLib handles the OS-level signal
 * reception itself.
 *
 * Two behavioral differences from UA_InterruptManager_new_POSIX, both
 * inherent to GLib:
 *
 * - Delivery is asynchronous: GLib forwards a received signal to the
 *   EventLoop via an internal worker thread. A signal may therefore not yet
 *   be visible to a single non-blocking EventLoop iteration performed
 *   immediately after it was raised; callers polling for a specific
 *   interrupt should use one or more blocking iterations (a nonzero `run`
 *   timeout), not assume synchronous delivery.
 * - If the same signal number is registered on two independent GLib-backed
 *   InterruptManagers (or GSources) in the same process, GLib delivers each
 *   occurrence to only one of them, not both -- unlike
 *   UA_InterruptManager_new_POSIX, which fans a signal out to every one of
 *   its own registered listeners. Use different signal numbers if multiple
 *   independent GLib InterruptManagers need to run side by side.
 *
 * Do not register the same signal on both a UA_InterruptManager_new_POSIX
 * and a UA_InterruptManager_new_GLib instance in the same process -- they
 * install the OS-level handler through different, mutually-unaware
 * mechanisms and will race over it. Only available on Unix (Linux/Darwin),
 * not Win32. */
UA_EXPORT UA_InterruptManager *
UA_InterruptManager_new_GLib(const UA_String eventSourceName);

#endif /* UA_ENABLE_EVENTLOOP_GLIB */

#elif defined(UA_ARCHITECTURE_ZEPHYR)

UA_EXPORT UA_EventLoop *
UA_EventLoop_new_Zephyr(const UA_Logger *logger);

UA_EXPORT UA_ConnectionManager *
UA_ConnectionManager_new_Zephyr_TCP(const UA_String eventSourceName);

#elif defined(UA_ARCHITECTURE_LWIP)

struct UA_EventLoopConfiguration;
typedef struct UA_EventLoopConfiguration UA_EventLoopConfiguration;

/**
 * Event Loop Configuration
 * ------------------------
 * Defines the configuration parameters and optional callback functions for managing
 * the network interface within the EventLoop.
 *
 * The interface callbacks are optional. On POSIX, omitted callbacks use the
 * default TAP interface. It and the lwIP stack are shared by all default
 * EventLoops and remain alive until process exit, independently of EventLoop,
 * server, and client lifetimes. The first EventLoop start initializes them.
 * Subsequent loops reuse that configuration; explicitly conflicting IP settings
 * return BadConfigurationError. Omitted IP settings reuse the existing values.
 *
 * On other platforms the application must provide callbacks or manage the
 * network interface externally. Custom callbacks retain application-defined
 * ownership: netifInit is called during start and retried until it succeeds.
 * The interface then remains initialized through loop stop/start. netifShutdown
 * is called during deletion, after all loop activity has ended, only if
 * netifInit succeeded. Shared custom interfaces
 * must outlive every EventLoop using them.
 *
 * ** Configuration Parameters for the EventLoop**
 *
 * 0:ipaddr [string]
 *    IPv4 address of the network interface (optional).
 *
 * 0:netmask [string]
 *    Netmask of the network interface (optional).
 *
 * 0:gateway [string]
 *    Gateway of the network interface (optional).
 */

struct UA_EventLoopConfiguration {
 UA_KeyValueMap params;

 UA_StatusCode (*netifInit)(UA_EventLoop *el, const UA_String *ipaddr,
                            const UA_String *netmask, const UA_String *gw);
 UA_StatusCode (*netifPoll)(UA_EventLoop *el);
 void (*netifShutdown)(UA_EventLoop *el);
};

/**
 * LWIP EventLoop Implementation
 * -----------------------------
 * This EventLoop is built on LWIP's socket-like API.
 * The configuration parameters must be set before starting the EventLoop.
 *
 * **Clock configuration (Linux and BSDs only)**
 *
 * 0:clock-source [int32]
 *    Clock source (default: CLOCK_REALTIME).
 *
 * 0:clock-source-monotonic [int32]:
 *   Clock source used for time intervals. A non-monotonic source can be used as
 *   well. But expect accordingly longer sleep-times for timed events when the
 *   clock is set to the past. See the man-page of "clock_gettime" on how to get
 *   a clock source id for a character-device such as /dev/ptp0. (default:
 *   CLOCK_MONOTONIC_RAW) */

UA_EXPORT UA_EventLoop *
UA_EventLoop_new_LWIP(const UA_Logger *logger, UA_EventLoopConfiguration *config);

/**
 * TCP Connection Manager
 * ~~~~~~~~~~~~~~~~~~~~~~
 * Listens on the network and manages TCP connections. This should be available
 * for all architectures.
 *
 * The `openConnection` callback is used to create both client and server
 * sockets. A server socket listens and accepts incoming connections (creates an
 * active connection). This is distinguished by the key-value parameters passed
 * to `openConnection`. Note that a single call to `openConnection` for a server
 * connection may actually create multiple connections (one per hostname /
 * device).
 *
 * The `connectionCallback` of the server socket and `context` of the server
 * socket is reused for each new connection. But the key-value parameters for
 * the first callback are different between server and client connections.
 *
 * **Configuration parameters for the ConnectionManager (set before start)**
 *
 * 0:recv-bufsize [uint32]
 *    Size of the buffer that is statically allocated for receiving messages
 *    (default 64kB).
 *
 * 0:send-bufsize [uint32]
 *    Size of the statically allocated buffer for sending messages. The buffer
 *    is reused for every `allocNetworkBuffer` to avoid a heap allocation per
 *    message; a message larger than the buffer falls back to a fresh
 *    allocation. A dedicated send buffer is used (never the recv buffer), so
 *    sending while received data is still being processed is safe. If
 *    undefined, the send buffer defaults to the recv-bufsize.
 *
 * **Open Connection Parameters:**
 *
 * 0:address [string | array of string]
 *    Hostname or IPv4/v6 address for the connection (scalar parameter required
 *    for active connections). For listen-connections the address contains the
 *    local hostnames or IP addresses for listening. If undefined, listen on all
 *    interfaces INADDR_ANY. (default: undefined)
 *
 * 0:port [uint16]
 *    Port of the target host (required).
 *
 * 0:listen [boolean]
 *    Listen-connection or active-connection (default: false)
 *
 * 0:validate [boolean]
 *    If true, the connection setup will act as a dry-run without actually
 *    creating any connection but solely validating the provided parameters
 *    (default: false)
 *
 * **Active Connection Connection Callback Parameters (first callback only):**
 *
 * 0:remote-address [string]
 *    Address of the remote side (hostname or IP address).
 *
 * **Listen Connection Connection Callback Parameters (at establishment):**
 *
 * Listener setup can be asynchronous: ``openConnection`` may return before
 * binding and listening have completed. In this case, the initial
 * ``UA_CONNECTIONSTATE_OPENING`` callback may omit the bound address and port.
 * These are provided in the ``UA_CONNECTIONSTATE_ESTABLISHED`` callback once
 * the listener is ready to accept connections.
 *
 * 0:listen-address [string]
 *    Local address (IP or hostname) for the new listen-connection.
 *
 * 0:listen-port [uint16]
 *    Port on which the new connection listens.
 *
 * **Send Parameters:**
 *
 * No additional parameters for sending over an established TCP socket
 * defined. */
UA_EXPORT UA_ConnectionManager *
UA_ConnectionManager_new_LWIP_TCP(const UA_String eventSourceName);

/**
 * UDP Connection Manager
 * ~~~~~~~~~~~~~~~~~~~~~~
 * Manages UDP connections. This should be available for all architectures. The
 * configuration parameters have to set before calling _start to take effect.
 *
 * **Configuration parameters for the ConnectionManager (set before start)**
 *
 * 0:recv-bufsize [uint32]
 *    Size of the buffer that is statically allocated for receiving messages
 *    (default 64kB).
 *
 * 0:send-bufsize [uint32]
 *    Size of the statically allocated buffer for sending messages. The buffer
 *    is reused for every `allocNetworkBuffer` to avoid a heap allocation per
 *    message; a message larger than the buffer falls back to a fresh
 *    allocation. A dedicated send buffer is used (never the recv buffer), so
 *    sending while received data is still being processed is safe. If
 *    undefined, the send buffer defaults to the recv-bufsize.
 *
 * **Open Connection Parameters:**
 *
 * 0:listen [boolean]
 *    Use the connection for listening or for sending (default: false)
 *
 * 0:address [string | string array]
 *    Hostname (or IPv4/v6 address) for sending or receiving. A scalar is
 *    required for sending. For listening a string array for the list-hostnames
 *    is possible as well (default: list on all hostnames).
 *
 * 0:port [uint16]
 *    Port for sending or listening (required).
 *
 * 0:interface [string]
 *    Network interface for listening or sending (e.g. when using multicast
 *    addresses). Can be either the IP address of the network interface
 *    or the interface name (e.g. 'eth0').
 *
 * 0:ttl [uint32]
 *    Multicast time to live, (optional, default: 1 - meaning multicast is
 *    available only to the local subnet).
 *
 * 0:loopback [boolean]
 *    Whether or not to use multicast loopback, enabling local interfaces
 *    belonging to the multicast group to receive packages. (default: enabled).
 *
 * 0:reuse [boolean]
 *    Enables sharing of the same listening address on different sockets
 *    (default: disabled).
 *
 * 0:sockpriority [uint32]
 *    The socket priority (optional) - only available on linux. packets with a
 *    higher priority may be processed first depending on the selected device
 *    queueing discipline. Setting a priority outside the range 0 to 6 requires
 *    the CAP_NET_ADMIN capability (on Linux).
 *
 * 0:validate [boolean]
 *    If true, the connection setup will act as a dry-run without actually
 *    creating any connection but solely validating the provided parameters
 *    (default: false)
 *
 * **Connection Callback Parameters:**
 *
 * 0:remote-address [string]
 *    Contains the remote IP address.
 *
 * 0:remote-port [uint16]
 *    Contains the remote port.
 *
 * **Send Parameters:**
 *
 * No additional parameters for sending over an UDP connection defined. */
UA_EXPORT UA_ConnectionManager *
UA_ConnectionManager_new_LWIP_UDP(const UA_String eventSourceName);

#endif

_UA_END_DECLS

#endif /* UA_EVENTLOOP_H_ */
