/* This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/.
 *
 *    Copyright 2014-2025 (c) Fraunhofer IOSB (Author: Julius Pfrommer)
 *    Copyright 2015-2016 (c) Sten Grüner
 *    Copyright 2014-2015, 2017 (c) Florian Palm
 *    Copyright 2015-2016 (c) Chris Iatrou
 *    Copyright 2015-2016 (c) Oleksiy Vasylyev
 *    Copyright 2016-2017 (c) Stefan Profanter, fortiss GmbH
 *    Copyright 2017 (c) Henrik Norrman
 *    Copyright 2018 (c) Fabian Arndt, Root-Core
 *    Copyright 2017-2020 (c) HMS Industrial Networks AB (Author: Jonas Green)
 *    Copyright 2020-2022 (c) Christian von Arnim, ISW University of Stuttgart  (for VDW and umati)
 *    Copyright 2025 (c) o6 Automation GmbH (Author: Julius Pfrommer)
 *    Copyright 2025-2026 (c) o6 Automation GmbH (Author: Andreas Ebner)
 *    Copyright 2026 (c) o6 Automation GmbH (Author: Julius Pfrommer)
 */

#ifndef UA_SERVER_H_
#define UA_SERVER_H_

#include <open62541/common.h>
#include <open62541/util.h>
#include <open62541/types.h>
#include <open62541/client.h>

#include <open62541/plugin/log.h>
#include <open62541/plugin/certificategroup.h>
#include <open62541/plugin/eventloop.h>
#include <open62541/plugin/accesscontrol.h>
#include <open62541/plugin/securitypolicy.h>

#ifdef UA_ENABLE_HISTORIZING
#include <open62541/plugin/historydatabase.h>
#endif

#ifdef UA_ENABLE_PUBSUB
#include <open62541/server_pubsub.h>
#endif

/* Forward Declarations */
struct UA_Nodestore;
typedef struct UA_Nodestore UA_Nodestore;

struct UA_ServerConfig;
typedef struct UA_ServerConfig UA_ServerConfig;

_UA_BEGIN_DECLS

/**
 * .. _server:
 *
 * Server
 * ======
 * An OPC UA server contains an object-oriented information model and makes it
 * accessible to clients over the network via the OPC UA :ref:`services`. The
 * information model can be used either used to store "passive data" or as an
 * "active database" that integrates with data-sources and devices. For the
 * latter, user-defined callbacks can be attached to VariableNodes and
 * MethodNodes.
 *
 * .. _server-lifecycle:
 *
 * Server Lifecycle
 * ----------------
 * This section describes the API for creating, running and deleting a server.
 * At runtime, the server continuously listens on the network, accepts incoming
 * connections and processes received messages. Furthermore, timed (cyclic)
 * callbacks are executed. */

/* Create a new server with a default configuration that adds plugins for
 * networking, security, logging and so on. See the "server_config_default.h"
 * for more detailed options.
 *
 * The default configuration can be used as the starting point to adjust the
 * server configuration to individual needs.
 *
 * Returns the configured server or NULL if an error occurs. */
UA_EXPORT UA_Server *
UA_Server_new(void);

/* Create a server, taking ownership of the configuration contents and clearing
 * config. The configuration contents are freed when the server is deleted. */
UA_EXPORT UA_Server *
UA_Server_newWithConfig(UA_ServerConfig *config);

/* Delete the server and its configuration. Requires a fully stopped server.
 * End any current session scope first. See the shutdown APIs below. */
UA_EXPORT UA_StatusCode
UA_Server_delete(UA_Server *server);

/* Get the configuration. Always succeeds as this simply resolves a pointer.
 * Attention! Do not adjust the configuration while the server is running! */
UA_EXPORT UA_ServerConfig *
UA_Server_getConfig(UA_Server *server);

/* Get the current server lifecycle state */
UA_EXPORT UA_LifecycleState
UA_Server_getLifecycleState(UA_Server *server);

/* Runs the server until "running" is set to false. The logical sequence
 * is as follows:
 *
 * - UA_Server_run_startup
 * - Loop UA_Server_run_iterate while "running" is true
 * - UA_Server_run_shutdown */
UA_EXPORT UA_StatusCode
UA_Server_run(UA_Server *server, const volatile UA_Boolean *running);

/* Runs the server until interrupted. On Unix/Windows this registers an
 * interrupt for SIGINT (ctrl-c). The method only returns after having received
 * the interrupt or upon an error condition. The logical sequence is as follows:
 *
 * - Register the interrupt
 * - UA_Server_run_startup
 * - Loop until interrupt: UA_Server_run_iterate
 * - UA_Server_run_shutdown
 * - Deregister the interrupt */
UA_EXPORT UA_StatusCode
UA_Server_runUntilInterrupt(UA_Server *server);

/* Start the server. Called automatically by UA_Server_run and
 * UA_Server_runUntilInterrupt. Fails if a transport (TCP,
 * WebSocket, HTTP) cannot open its server socket and the server cannot be
 * reached otherwise (no other transport listens, no reverse connect is
 * registered). Then the startup is undone as in UA_Server_run_shutdown. The
 * lifecycle notifications report STOPPING and STOPPED without STARTED. */
UA_EXPORT UA_StatusCode
UA_Server_run_startup(UA_Server *server);

/* Executes a single iteration of the server's main loop.
 *
 * @param server The server object.
 * @param waitInternal Should we wait for messages in the networklayer?
 *        Otherwise, the timeouts for the networklayers are set to zero.
 *        The default max wait time is 500ms.
 * @return Returns how long we can wait until the next scheduled
 *         callback (in ms) */
UA_EXPORT UA_UInt16
UA_Server_run_iterate(UA_Server *server, UA_Boolean waitInternal);

/**
 * .. _server-shutdown:
 *
 * Stopping the server
 * ~~~~~~~~~~~~~~~~~~~
 * Choose how to drive shutdown:
 *
 * - ``UA_Server_run_shutdown`` runs the EventLoop until fully stopped. It is
 *   called automatically by ``UA_Server_run`` and ``UA_Server_runUntilInterrupt``.
 * - ``UA_Server_run_shutdown_async`` does not run the EventLoop. While it returns
 *   STOPPING, drive the EventLoop directly or with ``UA_Server_run_iterate``,
 *   then call it again to check for completion.
 *
 * Shutdown cancels pending async operations with BADSHUTDOWN and waits for their
 * result setters. Keep completing deferred operations; see :ref:`async-operations`.
 *
 * The server stops an owned EventLoop and leaves an external one running.
 * Lifecycle notifications report STOPPING and STOPPED. Repeated shutdown calls
 * are safe and do not repeat notifications. A fully stopped server needs no
 * further work.
 *
 * Use nonblocking shutdown from EventLoop callbacks or when application work
 * is needed between iterations. The blocking API's callback restrictions are
 * listed below.
 *
 * Shutdown also waits for deferred operations started by local synchronous calls
 * before startup or after a previous shutdown, even if the lifecycle state is
 * STOPPED. Blocking shutdown starts their EventLoop if needed; for nonblocking
 * shutdown, the caller must start it before driving it. */

/* Shut down the server and run the EventLoop until shutdown completes.
 *
 * @param server The server object.
 * @return GOOD once fully stopped, or an EventLoop error if shutdown could not
 *         complete. Returns BADINVALIDARGUMENT for NULL and BADINVALIDSTATE
 *         from an initiating callback, cancellation notification or result
 *         callback, or while a session scope is active. */
UA_EXPORT UA_StatusCode
UA_Server_run_shutdown(UA_Server *server);

/* Initiate or advance shutdown without running the EventLoop.
 *
 * @param server The server object. NULL is treated as already stopped.
 * @return STOPPING while shutdown is in progress, or STOPPED once fully stopped. */
UA_EXPORT UA_LifecycleState
UA_Server_run_shutdown_async(UA_Server *server);

/**
 * Timed Callbacks
 * ---------------
 * The EventLoop invokes timed callbacks directly, either once or at a cyclic
 * interval. A timer callback that pushes a session or node owner must pop
 * it before returning. */

typedef void (*UA_ServerCallback)(UA_Server *server, void *data);

/* Add a callback for execution at a specified time. If the indicated time lies
 * in the past, then the callback is executed at the next iteration of the
 * server's main loop.
 *
 * @param server The server object.
 * @param callback The callback that shall be added.
 * @param data Data that is forwarded to the callback.
 * @param date The timestamp for the execution time.
 * @param callbackId Set to the identifier of the repeated callback . This can
 *        be used to cancel the callback later on. If the pointer is null, the
 *        identifier is not set.
 * @return Upon success, ``UA_STATUSCODE_GOOD`` is returned. An error code
 *         otherwise. */
UA_StatusCode UA_EXPORT UA_THREADSAFE
UA_Server_addTimedCallback(UA_Server *server, UA_ServerCallback callback,
                           void *data, UA_DateTime date, UA_UInt64 *callbackId);

/* Add a callback for cyclic repetition to the server.
 *
 * @param server The server object.
 * @param callback The callback that shall be added.
 * @param data Data that is forwarded to the callback.
 * @param interval_ms The callback shall be repeatedly executed with the given
 *        interval (in ms). The interval must be positive. The first execution
 *        occurs at now() + interval at the latest.
 * @param callbackId Set to the identifier of the repeated callback . This can
 *        be used to cancel the callback later on. If the pointer is null, the
 *        identifier is not set.
 * @return Upon success, ``UA_STATUSCODE_GOOD`` is returned. An error code
 *         otherwise. */
UA_StatusCode UA_EXPORT UA_THREADSAFE
UA_Server_addRepeatedCallback(UA_Server *server, UA_ServerCallback callback,
                              void *data, UA_Double interval_ms,
                              UA_UInt64 *callbackId);

UA_StatusCode UA_EXPORT UA_THREADSAFE
UA_Server_changeRepeatedCallbackInterval(UA_Server *server, UA_UInt64 callbackId,
                                         UA_Double interval_ms);

/* Remove a repeated callback. Does nothing if the callback is not found. */
void UA_EXPORT UA_THREADSAFE
UA_Server_removeCallback(UA_Server *server, UA_UInt64 callbackId);

#define UA_Server_removeRepeatedCallback(server, callbackId) \
    UA_Server_removeCallback(server, callbackId)

/**
 * Application Notification
 * ------------------------
 * The server defines callbacks to notify the application on defined triggering
 * points. These callbacks are executed with the (re-entrant) server-mutex held.
 * The current session for a notification callback is the admin session.
 *
 * The different types of callback are disambiguated by their type enum. Besides
 * the global notification callback (which is always triggered), the server
 * configuration contains specialized callbacks that trigger only for specific
 * notifications. This can reduce the burden of high-frequency notifications.
 *
 * If a specialized notification callback is set, it always gets called before
 * the global notification callback for the same triggering point.
 *
 * See the section on the :ref:`Application Notification` enum for more
 * documentation on the notifications and their defined payload. */

typedef void (*UA_ServerNotificationCallback)(UA_Server *server,
                                              UA_ApplicationNotificationType type,
                                              const UA_KeyValueMap payload);

/**
 * SecureChannel Handling
 * ----------------------
 * SecureChannel state changes are reported with
 * UA_APPLICATIONNOTIFICATIONTYPE_SECURECHANNEL. SecureChannels can be manually
 * closed. This leaves any attached session alive so that it can potentially
 * reconnect. */

UA_EXPORT UA_StatusCode UA_THREADSAFE
UA_Server_closeSecureChannel(UA_Server *server, UA_UInt32 channelId,
                             UA_ShutdownReason reason);

/**
 * A SecureChannel carries application-defined attributes in a key-value map,
 * mirroring the :ref:`session-attributes` below.
 * This lets the application attach its own per-channel state, for example
 * from the secureChannelNotificationCallback once it has looked at the
 * channel's SecurityMode.
 *
 * Namespace 0 is reserved for the server itself and restricted to a
 * predefined set of keys, for both read and write -- any other ``0:...``
 * key is rejected with UA_STATUSCODE_BADNOTFOUND (get) or
 * UA_STATUSCODE_BADNOTWRITABLE (set/delete). An application is free to use
 * any key in a non-zero namespace as generic, arbitrary storage.
 *
 * The following predefined ns0 keys are read-only and report the current
 * SecureChannel state: ``0:securechannel-id``, ``0:connection-manager-name``,
 * ``0:connection-id``, ``0:remote-address``, ``0:protocol-version``,
 * ``0:recv-buffer-size``, ``0:recv-max-message-size``,
 * ``0:recv-max-chunk-count``, ``0:send-buffer-size``,
 * ``0:send-max-message-size``, ``0:send-max-chunk-count``,
 * ``0:endpoint-url``, ``0:security-mode``, ``0:security-policy-url``,
 * ``0:certificate-type-id`` and ``0:remote-certificate``.
 * UA_Server_setSecureChannelAttribute and
 * UA_Server_deleteSecureChannelAttribute reject writes to these with
 * UA_STATUSCODE_BADNOTWRITABLE.
 *
 * The application may write one ns0 attribute:
 *
 * - ``0:maxMessageSize`` (``UA_UInt32``): If set, tightens (but never
 *   loosens) UA_ServerConfig.tcpMaxMsgSize for this specific channel. Useful
 *   to cap messages on a channel the application does not yet consider
 *   trusted, e.g. because it is unsigned/unencrypted or has no Session with
 *   a completed ActivateSession. Delete the attribute (or never set it) to
 *   fall back to the server-wide tcpMaxMsgSize. */

/* Returns a shallow copy of the attribute (don't _clear or _delete manually).
 * While the method is thread-safe, the returned value is not protected. Only
 * use it in a (callback) context where the server is locked for the current
 * thread. */
UA_EXPORT UA_StatusCode UA_THREADSAFE
UA_Server_getSecureChannelAttribute(UA_Server *server, UA_UInt32 channelId,
                                    const UA_QualifiedName key,
                                    UA_Variant *outValue);

/* Return a deep copy of the attribute */
UA_EXPORT UA_StatusCode UA_THREADSAFE
UA_Server_getSecureChannelAttributeCopy(UA_Server *server, UA_UInt32 channelId,
                                        const UA_QualifiedName key,
                                        UA_Variant *outValue);

/* Returns UA_STATUSCODE_BADNOTFOUND if the attribute is not defined, not a
 * scalar or not of the right datatype. Otherwise a shallow copy of the
 * scalar value is written to the target location of the void pointer (don't
 * _clear or _delete manually). While the method is thread-safe, the
 * returned value is not protected. Only use it in a (callback) context
 * where the server is locked for the current thread. */
UA_EXPORT UA_StatusCode UA_THREADSAFE
UA_Server_getSecureChannelAttribute_scalar(UA_Server *server,
                                           UA_UInt32 channelId,
                                           const UA_QualifiedName key,
                                           const UA_DataType *type,
                                           void *outValue);

UA_EXPORT UA_StatusCode UA_THREADSAFE
UA_Server_setSecureChannelAttribute(UA_Server *server, UA_UInt32 channelId,
                                    const UA_QualifiedName key,
                                    const UA_Variant *value);

UA_EXPORT UA_StatusCode UA_THREADSAFE
UA_Server_deleteSecureChannelAttribute(UA_Server *server, UA_UInt32 channelId,
                                       const UA_QualifiedName key);

/**
 * .. _server-session-handling:
 *
 * Session Handling
 * ----------------
 * A session determines whose access rights apply to a server operation.
 * In addition to local and network sessions, each server has two built-in
 * sessions.
 *
 * - The **admin session** has all rights and bypasses user access checks.
 *   Local C API operations run as admin by default. A NULL session ID pointer
 *   selects admin. Its NodeId is ``g=00000001-0000-0000-0000-000000000000``.
 * - The **null session** has no access rights. The server uses it to dispatch
 *   network requests that can run without a bound session. To run local code
 *   with no session rights, call ``UA_Server_pushNullSession``, or pass
 *   ``&UA_NODEID_NULL`` to ``UA_Server_pushSession``. Closing the null session
 *   or accessing its context or attributes returns ``BadSessionIdInvalid``.
 *
 * Session lifecycle
 * ~~~~~~~~~~~~~~~~~
 * Network clients use the OPC UA Session Service Set to create, activate and
 * close sessions. During activation the :ref:`access-control` plugin
 * authenticates the user. Network sessions expire after their negotiated
 * timeout if the client makes no requests. Applications can also create a
 * local session with the C API. Both kinds of session have a GUID NodeId. */

/* Create an active local session and return its id in *outSessionId.
 * Both server and outSessionId are required. The optional sessionContext
 * and attributes arguments may each be NULL. The application owns the
 * context. Callbacks can access it from creation onwards.
 *
 * Pass NULL or an empty map for no initial attributes. Otherwise, map must
 * point to mapSize entries. The server copies and validates the entries
 * using the rules of UA_Server_setSessionAttribute. An invalid entry aborts
 * creation before the SESSION_CREATED and SESSION_ACTIVATED notifications.
 * With RBAC enabled, set "0:roles" to an array of registered role NodeIds.
 *
 * Use UA_Server_pushSession to run local services with the session's rights.
 * Local sessions count towards maxSessions, have no network authentication
 * token and remain active until explicitly closed or the server shuts down. */
UA_StatusCode UA_EXPORT UA_THREADSAFE
UA_Server_createSession(UA_Server *server, void *sessionContext,
                        const UA_KeyValueMap *attributes, UA_NodeId *outSessionId);

/* Close a local or network session and reject new requests immediately.
 * Closing the admin session returns BadInvalidState. While the server is
 * running, final notifications and session-context cleanup occur asynchronously,
 * after outstanding service responses. */
UA_EXPORT UA_StatusCode UA_THREADSAFE
UA_Server_closeSession(UA_Server *server, const UA_NodeId *sessionId);

/**
 * Session context
 * ~~~~~~~~~~~~~~~
 * Each session carries an application-owned context pointer. Method and
 * Variable callbacks receive it alongside the session id. For a local
 * session, pass the initial pointer to ``UA_Server_createSession``. For a
 * network session, the access control plugin can set it during activation.
 * Coordinate replacements with the plugin, which receives the current
 * pointer on reactivation and close.
 *
 * The admin session's context defaults to NULL. */
UA_StatusCode UA_EXPORT UA_THREADSAFE
UA_Server_getSessionContext(UA_Server *server, const UA_NodeId *sessionId,
                            void **context);
UA_StatusCode UA_EXPORT UA_THREADSAFE
UA_Server_setSessionContext(UA_Server *server, const UA_NodeId *sessionId,
                            void *context);

#define UA_Server_setAdminSessionContext(server, context) \
    ((void)UA_Server_setSessionContext((server), NULL, (context)))

/**
 * .. _session-attributes:
 *
 * Session attributes
 * ~~~~~~~~~~~~~~~~~~
 * Session attributes are addressed by qualified name. The following keys in
 * namespace zero have a meaning defined by the server or its default plugins.
 *
 * - ``0:localeIds`` (String array, read-only) contains the preferred locales in
 *   order of preference.
 * - ``0:clientDescription`` (ApplicationDescription, read-only) describes the
 *   client application.
 * - ``0:sessionName`` (String, read-only) contains the name supplied by the
 *   client.
 * - ``0:clientUserId`` (String, read-only) identifies the user who activated
 *   the session.
 * - ``0:secureChannelId`` (UInt32, read-only) identifies the SecureChannel to
 *   which the session is bound. Zero for a local session and for a session
 *   without a SecureChannel.
 * - ``0:roles`` (NodeId array, read/write with RBAC enabled) contains the roles
 *   assigned to the session. Writing replaces the entire list. Each NodeId must
 *   identify a registered role. Deleting the attribute clears the assignment.
 *   With RBAC disabled, this key behaves like a custom attribute.
 * - ``0:channelSecurityPolicyUri`` (String, read/write) is set by the default
 *   access control plugin during network session activation. The plugin uses
 *   the stored endpoint security policy URI when transferring subscriptions.
 *
 * Setting or deleting a read-only attribute returns BadNotWritable.
 * Applications can store additional attributes under their own qualified
 * names. */

/* Returns a shallow copy of the attribute (don't _clear or _delete manually).
 * While the method is thread-safe, the returned value is not protected. Only
 * use it in a (callback) context where the server is locked for the current
 * thread. */
UA_EXPORT UA_StatusCode UA_THREADSAFE
UA_Server_getSessionAttribute(UA_Server *server, const UA_NodeId *sessionId,
                              const UA_QualifiedName key, UA_Variant *outValue);

/* Return a deep copy of the attribute */
UA_EXPORT UA_StatusCode UA_THREADSAFE
UA_Server_getSessionAttributeCopy(UA_Server *server, const UA_NodeId *sessionId,
                                  const UA_QualifiedName key, UA_Variant *outValue);

/* Returns NULL if the attribute is not defined or not a scalar or not of the
 * right datatype. Otherwise a shallow copy of the scalar value is created at
 * the target location of the void pointer (don't _clear or _delete manually).
 * While the method is thread-safe, the returned value is not protected. Only
 * use it in a (callback) context where the server is locked for the current
 * thread. */
UA_EXPORT UA_StatusCode UA_THREADSAFE
UA_Server_getSessionAttribute_scalar(UA_Server *server,
                                     const UA_NodeId *sessionId,
                                     const UA_QualifiedName key,
                                     const UA_DataType *type,
                                     void *outValue);

UA_EXPORT UA_StatusCode UA_THREADSAFE
UA_Server_setSessionAttribute(UA_Server *server, const UA_NodeId *sessionId,
                              const UA_QualifiedName key,
                              const UA_Variant *value);

UA_EXPORT UA_StatusCode UA_THREADSAFE
UA_Server_deleteSessionAttribute(UA_Server *server, const UA_NodeId *sessionId,
                                 const UA_QualifiedName key);

/**
 * .. _server-current-session:
 *
 * Current session
 * ~~~~~~~~~~~~~~~
 * The server maintains a stack with the admin session at its base. The session
 * at the top is the current session. Every operation that checks session
 * access rights uses the rights of the current session.
 *
 * Before dispatching a network service request, the server uses the request's
 * authentication token and SecureChannel to identify the session that sent it
 * and pushes that session onto the stack. For a service that can run without
 * a bound session, the server pushes the null session if none is bound.
 * In that scope, local services requiring an activated session return
 * ``BadSessionIdInvalid``.
 * When dispatch ends, the server pops the session, restoring the previous one.
 *
 * Method and Variable callbacks inherit the current session. For example,
 * when a client calls a Method and its callback calls
 * ``UA_Server_writeValue``, the write checks the client's permissions on the
 * Variable. Use ``UA_Server_getCurrentSessionId`` to identify the current
 * session. */

/* Copy the current session id into outSessionId. The null session yields
 * UA_NODEID_NULL. Outside a session scope this returns the admin session id. */
UA_StatusCode UA_EXPORT UA_THREADSAFE
UA_Server_getCurrentSessionId(UA_Server *server, UA_NodeId *outSessionId);

/**
 * A callback running in a client or null session can push the admin session
 * when it needs to perform server administration. Check the push result.
 * On return from a server-dispatched application callback, the server pops
 * any sessions that callback pushed. To restore the previous session earlier,
 * call ``UA_Server_popSession``. Nested callbacks can only pop their own
 * pushes. Functions called directly by application code share the enclosing
 * scope.
 *
 * An application thread enters the server in the admin session by default.
 * To queue work on behalf of a client, copy its session id in the callback.
 * On the worker thread, push that id and check the result before doing the
 * work. A push fails if the session has closed or expired.
 *
 * A successful push holds the server lock until the matching pop. Keep the
 * scope short. Outside a server-dispatched callback, pop on the same thread
 * on every exit. The server holds its lock while dispatching a callback.
 * Return from that callback before waiting for a thread that needs the
 * server. */

/* Push a session by id. Pass NULL for admin or &UA_NODEID_NULL for the null
 * session. A successful push holds the server lock until its matching pop.
 * Pair calls on the same thread unless the enclosing callback returns first.
 * Returns BadSessionIdInvalid for an unknown, closed or expired session, or
 * BadTooManyOperations when the stack is full. Pushing a session leaves its
 * activation state unchanged. */
UA_StatusCode UA_EXPORT UA_THREADSAFE
UA_Server_pushSession(UA_Server *server, const UA_NodeId *sessionId);

#define UA_Server_pushAdminSession(server) \
    UA_Server_pushSession((server), NULL)

#define UA_Server_pushNullSession(server) \
    UA_Server_pushSession((server), &UA_NODEID_NULL)

/* Pop the most recent session pushed by this callback or application thread.
 * Returns BadInvalidState if there is no such push. */
UA_StatusCode UA_EXPORT UA_THREADSAFE
UA_Server_popSession(UA_Server *server);

/**
 * Attribute Service Set
 * ---------------------
 * Read and write node attributes locally.
 *
 * Local reads of UserWriteMask, UserAccessLevel and UserExecutable return
 * the permissions of the :ref:`server-current-session` for the node. */

/* Read an attribute of a node. Returns a deep copy. */
UA_DataValue UA_EXPORT UA_THREADSAFE
UA_Server_read(UA_Server *server, const UA_ReadValueId *item,
               UA_TimestampsToReturn timestamps);

/**
 * The following specialized read methods are a shorthand for the regular read
 * and set a deep copy of the attribute to the ``out`` pointer (when
 * successful). */

UA_EXPORT UA_THREADSAFE UA_StatusCode
UA_Server_readNodeId(UA_Server *server, const UA_NodeId nodeId,
                     UA_NodeId *out);

UA_EXPORT UA_THREADSAFE UA_StatusCode
UA_Server_readNodeClass(UA_Server *server, const UA_NodeId nodeId,
                        UA_NodeClass *out);

UA_EXPORT UA_THREADSAFE UA_StatusCode
UA_Server_readBrowseName(UA_Server *server, const UA_NodeId nodeId,
                         UA_QualifiedName *out);

UA_EXPORT UA_THREADSAFE UA_StatusCode
UA_Server_readDisplayName(UA_Server *server, const UA_NodeId nodeId,
                          UA_LocalizedText *out);

UA_EXPORT UA_THREADSAFE UA_StatusCode
UA_Server_readDescription(UA_Server *server, const UA_NodeId nodeId,
                          UA_LocalizedText *out);

UA_EXPORT UA_THREADSAFE UA_StatusCode
UA_Server_readWriteMask(UA_Server *server, const UA_NodeId nodeId,
                        UA_UInt32 *out);

UA_EXPORT UA_THREADSAFE UA_StatusCode
UA_Server_readIsAbstract(UA_Server *server, const UA_NodeId nodeId,
                         UA_Boolean *out);

UA_EXPORT UA_THREADSAFE UA_StatusCode
UA_Server_readSymmetric(UA_Server *server, const UA_NodeId nodeId,
                        UA_Boolean *out);

UA_EXPORT UA_THREADSAFE UA_StatusCode
UA_Server_readInverseName(UA_Server *server, const UA_NodeId nodeId,
                          UA_LocalizedText *out);

UA_EXPORT UA_THREADSAFE UA_StatusCode
UA_Server_readContainsNoLoops(UA_Server *server, const UA_NodeId nodeId,
                              UA_Boolean *out);

UA_EXPORT UA_THREADSAFE UA_StatusCode
UA_Server_readEventNotifier(UA_Server *server, const UA_NodeId nodeId,
                            UA_Byte *out);

UA_EXPORT UA_THREADSAFE UA_StatusCode
UA_Server_readValue(UA_Server *server, const UA_NodeId nodeId,
                    UA_Variant *out);

UA_EXPORT UA_THREADSAFE UA_StatusCode
UA_Server_readDataType(UA_Server *server, const UA_NodeId nodeId,
                       UA_NodeId *out);

UA_EXPORT UA_THREADSAFE UA_StatusCode
UA_Server_readValueRank(UA_Server *server, const UA_NodeId nodeId,
                        UA_Int32 *out);

/* Returns a variant with an uint32 array */
UA_EXPORT UA_THREADSAFE UA_StatusCode
UA_Server_readArrayDimensions(UA_Server *server, const UA_NodeId nodeId,
                              UA_Variant *out);

UA_EXPORT UA_THREADSAFE UA_StatusCode
UA_Server_readAccessLevel(UA_Server *server, const UA_NodeId nodeId,
                          UA_Byte *out);

UA_EXPORT UA_THREADSAFE UA_StatusCode
UA_Server_readAccessLevelEx(UA_Server *server, const UA_NodeId nodeId,
                            UA_UInt32 *out);

UA_EXPORT UA_THREADSAFE UA_StatusCode
UA_Server_readMinimumSamplingInterval(UA_Server *server, const UA_NodeId nodeId,
                                      UA_Double *out);

UA_EXPORT UA_THREADSAFE UA_StatusCode
UA_Server_readHistorizing(UA_Server *server, const UA_NodeId nodeId,
                          UA_Boolean *out);

UA_EXPORT UA_THREADSAFE UA_StatusCode
UA_Server_readExecutable(UA_Server *server, const UA_NodeId nodeId,
                         UA_Boolean *out);

/* Returns a variant with a UA_RolePermissionType array */
UA_EXPORT UA_THREADSAFE UA_StatusCode
UA_Server_readRolePermissions(UA_Server *server, const UA_NodeId nodeId,
                              UA_Variant *out);

/* Returns a variant with a UA_RolePermissionType array */
UA_EXPORT UA_THREADSAFE UA_StatusCode
UA_Server_readUserRolePermissions(UA_Server *server, const UA_NodeId nodeId,
                                  UA_Variant *out);

UA_EXPORT UA_THREADSAFE UA_StatusCode
UA_Server_readAccessRestrictions(UA_Server *server, const UA_NodeId nodeId,
                                 UA_AccessRestrictionType *out);

/**
 * The following node attributes cannot be written once a node has been created:
 *
 * - NodeClass
 * - NodeId
 * - Symmetric
 * - ContainsNoLoops
 *
 * The following attributes cannot be written from C-API, as they are specific
 * to the session (context set by the access control callback):
 *
 * - UserWriteMask
 * - UserAccessLevel
 * - UserExecutable
 */

UA_EXPORT UA_THREADSAFE UA_StatusCode
UA_Server_write(UA_Server *server, const UA_WriteValue *value);

UA_EXPORT UA_THREADSAFE UA_StatusCode
UA_Server_writeBrowseName(UA_Server *server, const UA_NodeId nodeId,
                          const UA_QualifiedName browseName);

UA_EXPORT UA_THREADSAFE UA_StatusCode
UA_Server_writeDisplayName(UA_Server *server, const UA_NodeId nodeId,
                           const UA_LocalizedText displayName);

UA_EXPORT UA_THREADSAFE UA_StatusCode
UA_Server_writeDescription(UA_Server *server, const UA_NodeId nodeId,
                           const UA_LocalizedText description);

UA_EXPORT UA_THREADSAFE UA_StatusCode
UA_Server_writeWriteMask(UA_Server *server, const UA_NodeId nodeId,
                         const UA_UInt32 writeMask);

UA_EXPORT UA_THREADSAFE UA_StatusCode
UA_Server_writeIsAbstract(UA_Server *server, const UA_NodeId nodeId,
                          const UA_Boolean isAbstract);

UA_EXPORT UA_THREADSAFE UA_StatusCode
UA_Server_writeInverseName(UA_Server *server, const UA_NodeId nodeId,
                           const UA_LocalizedText inverseName);

UA_EXPORT UA_THREADSAFE UA_StatusCode
UA_Server_writeEventNotifier(UA_Server *server, const UA_NodeId nodeId,
                             const UA_Byte eventNotifier);

/* The value attribute is a DataValue. Here only a variant is provided. The
 * StatusCode is set to UA_STATUSCODE_GOOD, sourceTimestamp and serverTimestamp
 * are set to UA_DateTime_now(). See below for setting the full DataValue. */
UA_EXPORT UA_THREADSAFE UA_StatusCode
UA_Server_writeValue(UA_Server *server, const UA_NodeId nodeId,
                     const UA_Variant value);

UA_EXPORT UA_THREADSAFE UA_StatusCode
UA_Server_writeDataValue(UA_Server *server, const UA_NodeId nodeId,
                         const UA_DataValue value);

UA_EXPORT UA_THREADSAFE UA_StatusCode
UA_Server_writeDataType(UA_Server *server, const UA_NodeId nodeId,
                        const UA_NodeId dataType);

UA_EXPORT UA_THREADSAFE UA_StatusCode
UA_Server_writeValueRank(UA_Server *server, const UA_NodeId nodeId,
                         const UA_Int32 valueRank);

UA_EXPORT UA_THREADSAFE UA_StatusCode
UA_Server_writeArrayDimensions(UA_Server *server, const UA_NodeId nodeId,
                               const UA_Variant arrayDimensions);

UA_EXPORT UA_THREADSAFE UA_StatusCode
UA_Server_writeAccessLevel(UA_Server *server, const UA_NodeId nodeId,
                           const UA_Byte accessLevel);

UA_EXPORT UA_THREADSAFE UA_StatusCode
UA_Server_writeAccessLevelEx(UA_Server *server, const UA_NodeId nodeId,
                             const UA_UInt32 accessLevelEx);

UA_EXPORT UA_THREADSAFE UA_StatusCode
UA_Server_writeMinimumSamplingInterval(UA_Server *server, const UA_NodeId nodeId,
                                       const UA_Double miniumSamplingInterval);

UA_EXPORT UA_THREADSAFE UA_StatusCode
UA_Server_writeHistorizing(UA_Server *server, const UA_NodeId nodeId,
                           const UA_Boolean historizing);

UA_EXPORT UA_THREADSAFE UA_StatusCode
UA_Server_writeExecutable(UA_Server *server, const UA_NodeId nodeId,
                          const UA_Boolean executable);

UA_EXPORT UA_THREADSAFE UA_StatusCode
UA_Server_writeRolePermissions(UA_Server *server, const UA_NodeId nodeId,
                               const UA_Variant rolePermissions);

UA_EXPORT UA_THREADSAFE UA_StatusCode
UA_Server_writeAccessRestrictions(UA_Server *server, const UA_NodeId nodeId,
                                  const UA_AccessRestrictionType accessRestrictions);

/**
 * .. _server-method-call:
 *
 * Method Service Set
 * ------------------
 *
 * The Method Service Set defines the means to invoke methods. A MethodNode is a
 * component of an ObjectNode or of an ObjectTypeNode. The input and output
 * arguments of a method are a list of ``UA_Variant``. The type- and
 * size-requirements of the arguments can be retrieved from the
 * **InputArguments** and **OutputArguments** variable below the MethodNode.
 *
 * For calling a method, both ``methodId`` and ``objectId`` need to be defined
 * by their NodeId. This is required because the same MethodNode can be
 * referenced from multiple objects.
 *
 * By default, Object instances reference the mandatory MethodNodes of their
 * ObjectType. Custom MethodNodes can also be added directly to an instance, and
 * optional methods inherited from the ObjectType can be removed from an instance.
 *
 * The ``methodId`` can point to a MethodNode that exists in the ObjectType but
 * not in the object instance. It is resolved to the actual MethodNode of the
 * object instance by taking the *BrowseName* attribute of the
 * ``methodId``-MethodNode and looking up the member of the ``objectId`` object
 * with the same BrowseName.
 *
 * The resolved MethodNode then is used to
 *
 * - Check permissions for the current Session to call the method
 * - Obtain the ``UA_MethodCallback`` to execute
 * - Forwarded as ``methodId`` to said callback
 *
 * To showcase the resolution of the MethodNode with an example, consider this
 * information model::
 *
 *      ObjectType                      ObjectType                     Object
 *    Creature (i=10)  <-isSubTypeOf-  Insect (i=20)  <-hasTypeDef-   Ant (i=30)
 *          |                               |                            |
 *     hasComponent                    hasComponent                 hasComponent
 *          |                               |                            |
 *          v                               v                            v
 *       Methods                         Methods                      Methods
 *    - Walk (i=11)                   - Walk (i=21)                - Walk (i=31)
 *    - Fly (i=12)                    - Fly (i=22)                 - Amount (i=33)
 *    - Amount (i=13)                 - Amount (i=23)
 *
 * The following table shows what ``methodId`` - ``objectId`` combinations are
 * allowed to be used as parameters for the Call service and the resolved
 * ``methodId``.
 *
 * ========  ========  ====================================  =================
 * objectId  methodId  Corresponds to in OO-languages        Resolved methodId
 * ========  ========  ====================================  =================
 * i=30      i=31      ``Ant a; a.Walk();``                  i=31
 * i=30      i=21      ``Ant a; Insect i = a; i.Walk();``    i=31
 * i=30      i=11      ``Ant a; Creature c = a; c.Walk();``  i=31
 * i=20      i=23      ``Insect::Amount();``                 i=23
 * i=10      i=13      ``Creature::Amount();``               i=13
 * ========  ========  ====================================  =================
 *
 * The next table shows ``methodId`` - ``objectId`` combinations that are not
 * allowed. Note that an ObjecType cannot execute a methodId from a subtype or
 * instance.
 *
 * ========  ========  =====================================================
 * objectId  methodId  Reason
 * ========  ========  =====================================================
 * i=30      i=22      Object "Ant" does not own a method "Fly"
 * i=30      i=12      Object "Ant" does not own a method "Fly"
 * i=10      i=23      The method is not owned by the object type "Creature"
 * i=20      i=13      The method is not owned by the object type "Insect"
 * ========  ========  ===================================================== */

UA_CallMethodResult UA_EXPORT UA_THREADSAFE
UA_Server_call(UA_Server *server, const UA_CallMethodRequest *request);

/**
 * View Service Set
 * ----------------
 * The View Service Set allows Clients to discover Nodes by browsing the
 * information model. */

/* Browse the references of a particular node. See the definition of
 * BrowseDescription structure for details. */
UA_BrowseResult UA_EXPORT UA_THREADSAFE
UA_Server_browse(UA_Server *server, UA_UInt32 maxReferences,
                 const UA_BrowseDescription *bd);

UA_BrowseResult UA_EXPORT UA_THREADSAFE
UA_Server_browseNext(UA_Server *server, UA_Boolean releaseContinuationPoint,
                     const UA_ByteString *continuationPoint);

/* Non-standard version of the Browse service that recurses into child nodes.
 *
 * Each node appears at most once in the results, even if references form cycles.
 *
 * Nodes are only added if they match the NodeClassMask in the
 * BrowseDescription. However, child nodes are still recursed into if the
 * NodeClass does not match. So it is possible, for example, to get all
 * VariableNodes below a certain ObjectNode, with additional objects in the
 * hierarchy below. */
UA_StatusCode UA_EXPORT UA_THREADSAFE
UA_Server_browseRecursive(UA_Server *server, const UA_BrowseDescription *bd,
                          size_t *resultsSize, UA_ExpandedNodeId **results);

/* Translate abrowse path to (potentially several) NodeIds. Each browse path is
 * constructed of a starting Node and a RelativePath. The specified starting
 * Node identifies the Node from which the RelativePath is based. The
 * RelativePath contains a sequence of ReferenceTypes and BrowseNames. */
UA_BrowsePathResult UA_EXPORT UA_THREADSAFE
UA_Server_translateBrowsePathToNodeIds(UA_Server *server,
                                       const UA_BrowsePath *browsePath);

/* A simplified TranslateBrowsePathsToNodeIds based on the
 * SimpleAttributeOperand type (Part 4, 7.4.4.5).
 *
 * This specifies a relative path using a list of BrowseNames instead of the
 * RelativePath structure. The list of BrowseNames is equivalent to a
 * RelativePath that specifies forward references which are subtypes of the
 * HierarchicalReferences ReferenceType. All Nodes followed by the browsePath
 * shall be of the NodeClass Object or Variable.
 *
 * Only fully resolved targets on this server are returned. A reference to a
 * target on another server does not resolve the remaining path and its NodeId
 * must not be used locally. */
UA_BrowsePathResult UA_EXPORT UA_THREADSAFE
UA_Server_browseSimplifiedBrowsePath(UA_Server *server, const UA_NodeId origin,
                                     size_t browsePathSize,
                                     const UA_QualifiedName *browsePath);

/* Returns the target of a "HasTypeDefinition" reference (or inverse
 * "HasSubtype" reference for type nodes) */
UA_StatusCode UA_EXPORT UA_THREADSAFE
UA_Server_getNodeType(UA_Server *server, const UA_NodeId nodeId,
                      UA_NodeId *outTypeId);

/* Iterate over all nodes referenced by parentNodeId by calling the callback
 * function for each child node. */
typedef UA_StatusCode
(*UA_ServerNodeIteratorCallback)(UA_NodeId childId, UA_Boolean isInverse,
                           UA_NodeId referenceTypeId, void *handle);

UA_StatusCode UA_EXPORT UA_THREADSAFE
UA_Server_forEachChildNodeCall(UA_Server *server, UA_NodeId parentNodeId,
                               UA_ServerNodeIteratorCallback callback,
                               void *handle);

/**
 * .. _local-monitoreditems:
 *
 * MonitoredItem Service Set
 * -------------------------
 * MonitoredItems are used with the Subscription mechanism of OPC UA to
 * transport notifications for data changes and events. MonitoredItems can
 * also be registered locally. Notifications are then forwarded to a
 * user-defined callback instead of a remote client. The local creation and
 * deletion functions use the admin session, even inside another session scope.
 *
 * Local notifications are delivered asynchronously when control next returns
 * to the EventLoop. */

#ifdef UA_ENABLE_SUBSCRIPTIONS

/* Delete a local DataChange- or Event-MonitoredItem. */
UA_StatusCode UA_EXPORT UA_THREADSAFE
UA_Server_deleteMonitoredItem(UA_Server *server, UA_UInt32 monitoredItemId);

typedef void (*UA_Server_DataChangeNotificationCallback)
    (UA_Server *server, UA_UInt32 monitoredItemId, void *monitoredItemContext,
     const UA_NodeId *nodeId, void *nodeContext, UA_UInt32 attributeId,
     const UA_DataValue *value);

/**
 * DataChange MonitoredItem use a sampling interval and filter criteria to
 * notify the userland about value changes. Note that the sampling interval can
 * also be zero to be notified about changes "right away". For this we hook the
 * MonitoredItem into the observed Node and check the filter after every call of
 * the Write-Service.
 *
 * Sampling occurs only while the server is STARTED. Items created before
 * startup wait for their next sampling trigger, not startup itself. This is
 * the next write for zero-interval items sampled on writes. */

/* Create a local MonitoredItem to detect data changes.
 *
 * @param server The server executing the MonitoredItem
 * @param timestampsToReturn Shall timestamps be added to the value for the
 *        callback?
 * @param item The parameters of the new MonitoredItem. Note that the attribute
 *        of the ReadValueId (the node that is monitored) can not be
 *        ``UA_ATTRIBUTEID_EVENTNOTIFIER``. See below for event notifications.
 * @param monitoredItemContext A pointer that is forwarded with the callback
 * @param callback The callback that is executed on detected data changes
 * @return Returns a description of the created MonitoredItem. The structure
 *         also contains a StatusCode (in case of an error) and the identifier
 *         of the new MonitoredItem. */
UA_MonitoredItemCreateResult UA_EXPORT UA_THREADSAFE
UA_Server_createDataChangeMonitoredItem(UA_Server *server,
          UA_TimestampsToReturn timestampsToReturn,
          const UA_MonitoredItemCreateRequest item,
          void *monitoredItemContext,
          UA_Server_DataChangeNotificationCallback callback);

/**
 * See the section on :ref`events` for how to emit events in the server.
 *
 * Event-MonitoredItems emit notifications with a list of "fields" (variants).
 * The fields are specified as *SimpleAttributeOperands* in the select-clause of
 * the MonitoredItem's event filter. For the local event callback, instead of
 * using a list of variants, we use a key-value map for the event fields. They
 * key names are generated with ``UA_SimpleAttributeOperand_print`` to get a
 * human-readable representation.
 *
 * The received event-fields map could look like this::
 *
 *   /Severity   => UInt16(1000)
 *   /Message    => LocalizedText("en-US", "My Event Message")
 *   /EventType  => NodeId(i=50831)
 *   /SourceNode => NodeId(i=2253)
 *
 * The order of the keys is identical to the order of SimpleAttributeOperands in
 * the select-clause. */

#ifdef UA_ENABLE_SUBSCRIPTIONS_EVENTS

typedef void (*UA_Server_EventNotificationCallback)
    (UA_Server *server, UA_UInt32 monitoredItemId, void *monitoredItemContext,
     const UA_KeyValueMap eventFields);

/* Create a local MonitoredItem for Events. The API is simplified compared to a
 * UA_MonitoredItemCreateRequest. The unavailable options are not relevant for
 * local MonitoredItems (e.g. the queue size) or not relevant for Event
 * MonitoredItems (e.g. the sampling interval).
 *
 * @param server The server executing the MonitoredItem
 * @param nodeId The node where events are collected. Note that events "bubble
 *        up" to their parents (via hierarchical references).
 * @param filter The filter defined which event fields are selected (select
 *        clauses) and which events are considered for this particular
 *        MonitoredItem (where clause).
 * @param monitoredItemContext A pointer that is forwarded with the callback
 * @param callback The callback that is executed for each event
 * @return Returns a description of the created MonitoredItem. The structure
 *         also contains a StatusCode (in case of an error) and the identifier
 *         of the new MonitoredItem. */
UA_MonitoredItemCreateResult UA_EXPORT UA_THREADSAFE
UA_Server_createEventMonitoredItem(UA_Server *server, const UA_NodeId nodeId,
                                   const UA_EventFilter filter,
                                   void *monitoredItemContext,
                                   UA_Server_EventNotificationCallback callback);

/* Extended version UA_Server_createEventMonitoredItem that allows setting of
 * uncommon parameters (for local MonitoredItems) like the MonitoringMode and
 * queue sizes.
 *
 * @param server The server executing the MonitoredItem
 * @param item The description of the MonitoredItem. Must use
 *        UA_ATTRIBUTEID_EVENTNOTIFIER and an EventFilter.
 * @param monitoredItemContext A pointer that is forwarded with the callback
 * @param callback The callback that is executed for each event
 * @return Returns a description of the created MonitoredItem. The structure
 *         also contains a StatusCode (in case of an error) and the identifier
 *         of the new MonitoredItem. */
UA_MonitoredItemCreateResult UA_EXPORT UA_THREADSAFE
UA_Server_createEventMonitoredItemEx(UA_Server *server,
                                     const UA_MonitoredItemCreateRequest item,
                                     void *monitoredItemContext,
                                     UA_Server_EventNotificationCallback callback);

#endif /* UA_ENABLE_SUBSCRIPTIONS_EVENTS */

#endif /* UA_ENABLE_SUBSCRIPTIONS */

/**
 * .. _server-node-management:
 *
 * Node Management Service Set
 * ---------------------------
 * When creating dynamic node instances at runtime, chances are that you will
 * not care about the specific NodeId of the new node, as long as you can
 * reference it later. When passing numeric NodeIds with a numeric identifier 0,
 * the stack evaluates this as "select a random unassigned numeric NodeId in
 * that namespace". To find out which NodeId was actually assigned to the new
 * node, you may pass a pointer `outNewNodeId`, which will (after a successful
 * node insertion) contain the nodeId of the new node. You may also pass a
 * ``NULL`` pointer if this result is not needed.
 *
 * See the Section :ref:`node-lifecycle` on constructors and on attaching
 * user-defined data to nodes. See :ref:`server-node-ownership` for the
 * lifetime of a node and :ref:`server-node-deletion` for recursive deletion.
 *
 * The Section :ref:`default-node-attributes` contains useful starting points
 * for defining node attributes. Forgetting to set the ValueRank or the
 * AccessLevel leads to errors that can be hard to track down for new users. The
 * default attributes have a high likelihood to "do the right thing".
 *
 * The methods for node addition and deletion take mostly const arguments that
 * are not modified. When creating a node, a deep copy of the node identifier,
 * node attributes, etc. is created. Therefore, it is possible to call for
 * example ``UA_Server_addVariablenode`` with a value attribute (a
 * :ref:`variant`) pointing to a memory location on the stack.
 *
 * .. _variable-node:
 *
 * VariableNode
 * ~~~~~~~~~~~~
 * Variables store values as well as constraints for possible values. There are
 * three options for storing the value: Internal in the VariableNode data
 * structure itself, external with a double-pointer (to switch to an updated
 * value with an atomic pointer-replacing operation) or with a callback
 * registered by the application. */

typedef enum {
    UA_VALUESOURCETYPE_INTERNAL = 0,
    UA_VALUESOURCETYPE_EXTERNAL = 1,
    UA_VALUESOURCETYPE_CALLBACK = 2
} UA_ValueSourceType;

typedef struct {
    /* Notify the application before the value attribute is read. Ignored if
     * NULL. It is possible to write into the value attribute during onRead
     * (using the write service). Such changes are reflected in the read result.
     *
     * @param handle Points to user-provided data for the callback.
     * @param nodeid The identifier of the node.
     * @param data Points to the current node value.
     * @param range Points to the numeric range the client wants to read from
     *        (or NULL). */
    void (*onRead)(UA_Server *server, const UA_NodeId *sessionId,
                   void *sessionContext, const UA_NodeId *nodeid,
                   void *nodeContext, const UA_NumericRange *range,
                   const UA_DataValue *value);

    /* Notify the application after writing the value attribute. Ignored if
     * NULL. The callback receives the updated value.
     *
     * @param server The server executing the callback
     * @sessionId The identifier of the session
     * @sessionContext Additional data attached to the session
     *                 in the access control layer
     * @param nodeid The identifier of the node.
     * @param nodeUserContext Additional data attached to the node by
     *        the user.
     * @param nodeConstructorContext Additional data attached to the node
     *        by the type constructor(s).
     * @param range Points to the numeric range the client wants to write to (or
     *        NULL). */
    void (*onWrite)(UA_Server *server, const UA_NodeId *sessionId,
                    void *sessionContext, const UA_NodeId *nodeId,
                    void *nodeContext, const UA_NumericRange *range,
                    const UA_DataValue *data);
} UA_ValueSourceNotifications;

typedef struct {
    /* Read from a data source into value. Set hasValue when supplying a value.
     *
     * On synchronous completion with GOOD and hasValue, Variant data marked
     * UA_VARIANT_DATA_NODELETE is copied after the callback returns. It must
     * remain valid and unchanged until that copy completes; it must not point
     * into the callback's stack.
     *
     * For deferred completion, see Async Operations and
     * UA_Server_setAsyncReadResult.
     *
     * @param server The server executing the callback
     * @param sessionId The identifier of the session
     * @param sessionContext Additional data attached to the session in the
     *        access control layer
     * @param nodeId The identifier of the node being read from
     * @param nodeContext Additional data attached to the node by the user
     * @param includeSourceTimeStamp If true, then the datasource is expected to
     *        set the source timestamp in the returned value
     * @param range If not null, then the datasource shall return only a
     *        selection of the (nonscalar) data. Set
     *        UA_STATUSCODE_BADINDEXRANGEINVALID in the value if this does not
     *        apply
     * @param value The (non-null) DataValue that is returned to the client. The
     *        data source sets the read data, the result status and optionally a
     *        sourcetimestamp.
     * @return GOOD on synchronous completion, GOODCOMPLETESASYNCHRONOUSLY to
     *         defer completion, or an error reported to the caller. A status
     *         set in value is also returned to the caller (set hasStatus). */
    UA_StatusCode (*read)(UA_Server *server, const UA_NodeId *sessionId,
                          void *sessionContext, const UA_NodeId *nodeId,
                          void *nodeContext, UA_Boolean includeSourceTimeStamp,
                          const UA_NumericRange *range, UA_DataValue *value);

    /* Write into a data source. This method pointer can be NULL if the
     * operation is unsupported.
     *
     * For deferred completion, see Async Operations and
     * UA_Server_setAsyncWriteResult.
     *
     * @param server The server executing the callback
     * @param sessionId The identifier of the session
     * @param sessionContext Additional data attached to the session in the
     *        access control layer
     * @param nodeId The identifier of the node being written to
     * @param nodeContext Additional data attached to the node by the user
     * @param range If not NULL, write only the selected range of the array.
     *        Return BADINDEXRANGEINVALID if the range is invalid.
     * @param value The (non-NULL) DataValue that has been written by the client.
     *        Its contents are borrowed for the duration of this callback.
     * @return The write status, or GOODCOMPLETESASYNCHRONOUSLY to defer
     *         completion and supply the write status via the result setter. */
    UA_StatusCode (*write)(UA_Server *server, const UA_NodeId *sessionId,
                           void *sessionContext, const UA_NodeId *nodeId,
                           void *nodeContext, const UA_NumericRange *range,
                           const UA_DataValue *value);
} UA_CallbackValueSource;

/**
 * By default, when adding a VariableNode, the value from the
 * ``UA_VariableAttributes`` is used. The methods following afterwards can be
 * used to override the value source. */

UA_EXPORT UA_THREADSAFE UA_StatusCode
UA_Server_addVariableNode(UA_Server *server, const UA_NodeId requestedNewNodeId,
                          const UA_NodeId parentNodeId,
                          const UA_NodeId referenceTypeId,
                          const UA_QualifiedName browseName,
                          const UA_NodeId typeDefinition,
                          const UA_VariableAttributes attr,
                          void *nodeContext, UA_NodeId *outNewNodeId);

/* Add a VariableNode with a callback value-source */
UA_StatusCode UA_EXPORT UA_THREADSAFE
UA_Server_addCallbackValueSourceVariableNode(UA_Server *server,
                                             const UA_NodeId requestedNewNodeId,
                                             const UA_NodeId parentNodeId,
                                             const UA_NodeId referenceTypeId,
                                             const UA_QualifiedName browseName,
                                             const UA_NodeId typeDefinition,
                                             const UA_VariableAttributes attr,
                                             const UA_CallbackValueSource evs,
                                             void *nodeContext, UA_NodeId *outNewNodeId);

/* Legacy API */
#define UA_Server_addDataSourceVariableNode(server, requestedNewNodeId, parentNodeId,    \
                                            referenceTypeId, browseName, typeDefinition, \
                                            attr, dataSource, nodeContext, outNewNodeId) \
    UA_Server_addCallbackValueSourceVariableNode(server, requestedNewNodeId,             \
                                                 parentNodeId, referenceTypeId,          \
                                                 browseName, typeDefinition,             \
                                                 attr, dataSource, nodeContext,          \
                                                 outNewNodeId)

/* Set an internal value source. Both the value argument and the notifications
 * argument can be NULL. If value is NULL, an existing internal value is kept;
 * switching from another value source creates an empty internal value. If
 * notifications is NULL, then all onRead/onWrite notifications are disabled. */
UA_StatusCode UA_EXPORT UA_THREADSAFE
UA_Server_setVariableNode_internalValueSource(UA_Server *server,
    const UA_NodeId nodeId, const UA_DataValue *value,
    const UA_ValueSourceNotifications *notifications);

/* Set an external value source. The value is referenced through the provided
 * double-pointer without copying it. Notifications work as for an internal
 * value source. */
UA_StatusCode UA_EXPORT UA_THREADSAFE
UA_Server_setVariableNode_externalValueSource(UA_Server *server,
    const UA_NodeId nodeId, UA_DataValue** value,
    const UA_ValueSourceNotifications *notifications);

/* It is expected that the read callback is implemented. Whenever the value
 * attribute is read, the function will be called and asked to fill a
 * UA_DataValue structure that contains the value content and additional
 * metadata like timestamps.
 *
 * The write callback can be set to a null-pointer. Then writing into the value
 * is disabled. */
UA_StatusCode UA_EXPORT UA_THREADSAFE
UA_Server_setVariableNode_callbackValueSource(UA_Server *server,
    const UA_NodeId nodeId, const UA_CallbackValueSource evs);

/* Deprecated API */
typedef UA_CallbackValueSource UA_DataSource;
#define UA_Server_setVariableNode_dataSource(server, nodeId, dataSource) \
    UA_Server_setVariableNode_callbackValueSource(server, nodeId, dataSource)

/* Deprecated API */
typedef UA_ValueSourceNotifications UA_ValueCallback;
#define UA_Server_setVariableNode_valueCallback(server, nodeId, callback) \
    UA_Server_setVariableNode_internalValueSource(server, nodeId, NULL, &callback)

/* VariableNodes that are "dynamic" (default for user-created variables) receive
 * and store a SourceTimestamp. For non-dynamic VariableNodes the current time
 * is used for the SourceTimestamp. */
UA_StatusCode UA_EXPORT UA_THREADSAFE
UA_Server_setVariableNodeDynamic(UA_Server *server, const UA_NodeId nodeId,
                                 UA_Boolean isDynamic);

/**
 * VariableTypeNode
 * ~~~~~~~~~~~~~~~~ */

UA_EXPORT UA_THREADSAFE UA_StatusCode
UA_Server_addVariableTypeNode(UA_Server *server,
                              const UA_NodeId requestedNewNodeId,
                              const UA_NodeId parentNodeId,
                              const UA_NodeId referenceTypeId,
                              const UA_QualifiedName browseName,
                              const UA_NodeId typeDefinition,
                              const UA_VariableTypeAttributes attr,
                              void *nodeContext, UA_NodeId *outNewNodeId);

/**
 * MethodNode
 * ~~~~~~~~~~
 * Please refer to the :ref:`Method Service Set <server-method-call>` to get
 * information about which MethodNodes may get executed and would thus require
 * callbacks to be registered.
 *
 * The method callback fills the server-provided output array and returns the
 * operation status. To defer completion, return
 * ``UA_STATUSCODE_GOODCOMPLETESASYNCHRONOUSLY``; see :ref:`async-operations`
 * and ``UA_Server_setAsyncCallMethodResult``. */

typedef UA_StatusCode
(*UA_MethodCallback)(UA_Server *server,
                     const UA_NodeId *sessionId, void *sessionContext,
                     const UA_NodeId *methodId, void *methodContext,
                     const UA_NodeId *objectId, void *objectContext,
                     size_t inputSize, const UA_Variant *input,
                     size_t outputSize, UA_Variant *output);


UA_EXPORT UA_THREADSAFE UA_StatusCode
UA_Server_addMethodNode(UA_Server *server, const UA_NodeId requestedNewNodeId,
                        const UA_NodeId parentNodeId, const UA_NodeId referenceTypeId,
                        const UA_QualifiedName browseName, const UA_MethodAttributes attr,
                        UA_MethodCallback method,
                        size_t inputArgumentsSize, const UA_Argument *inputArguments,
                        size_t outputArgumentsSize, const UA_Argument *outputArguments,
                        void *nodeContext, UA_NodeId *outNewNodeId);

/* Extended version, allows the additional definition of fixed NodeIds for the
 * InputArgument/OutputArgument child variables */
UA_StatusCode UA_EXPORT UA_THREADSAFE
UA_Server_addMethodNodeEx(UA_Server *server, const UA_NodeId requestedNewNodeId,
                          const UA_NodeId parentNodeId,
                          const UA_NodeId referenceTypeId,
                          const UA_QualifiedName browseName,
                          const UA_MethodAttributes attr, UA_MethodCallback method,
                          size_t inputArgumentsSize, const UA_Argument *inputArguments,
                          const UA_NodeId inputArgumentsRequestedNewNodeId,
                          UA_NodeId *inputArgumentsOutNewNodeId,
                          size_t outputArgumentsSize, const UA_Argument *outputArguments,
                          const UA_NodeId outputArgumentsRequestedNewNodeId,
                          UA_NodeId *outputArgumentsOutNewNodeId,
                          void *nodeContext, UA_NodeId *outNewNodeId);

UA_StatusCode UA_EXPORT UA_THREADSAFE
UA_Server_setMethodNodeCallback(UA_Server *server,
                                const UA_NodeId methodNodeId,
                                UA_MethodCallback methodCallback);

/* Backwards compatibility definition */
#define UA_Server_setMethodNode_callback(server, methodNodeId, methodCallback) \
    UA_Server_setMethodNodeCallback(server, methodNodeId, methodCallback)

UA_StatusCode UA_EXPORT UA_THREADSAFE
UA_Server_getMethodNodeCallback(UA_Server *server,
                                const UA_NodeId methodNodeId,
                                UA_MethodCallback *outMethodCallback);


/**
 * ObjectNode
 * ~~~~~~~~~~ */

UA_EXPORT UA_THREADSAFE UA_StatusCode
UA_Server_addObjectNode(UA_Server *server, const UA_NodeId requestedNewNodeId,
                        const UA_NodeId parentNodeId,
                        const UA_NodeId referenceTypeId,
                        const UA_QualifiedName browseName,
                        const UA_NodeId typeDefinition,
                        const UA_ObjectAttributes attr,
                        void *nodeContext, UA_NodeId *outNewNodeId);

/**
 * ObjectTypeNode
 * ~~~~~~~~~~~~~~ */

UA_EXPORT UA_THREADSAFE UA_StatusCode
UA_Server_addObjectTypeNode(UA_Server *server, const UA_NodeId requestedNewNodeId,
                            const UA_NodeId parentNodeId,
                            const UA_NodeId referenceTypeId,
                            const UA_QualifiedName browseName,
                            const UA_ObjectTypeAttributes attr,
                            void *nodeContext, UA_NodeId *outNewNodeId);

/**
 * ReferenceTypeNode
 * ~~~~~~~~~~~~~~~~~ */

UA_EXPORT UA_THREADSAFE UA_StatusCode
UA_Server_addReferenceTypeNode(UA_Server *server,
                               const UA_NodeId requestedNewNodeId,
                               const UA_NodeId parentNodeId,
                               const UA_NodeId referenceTypeId,
                               const UA_QualifiedName browseName,
                               const UA_ReferenceTypeAttributes attr,
                               void *nodeContext, UA_NodeId *outNewNodeId);

/**
 * DataTypeNode
 * ~~~~~~~~~~~~ */

UA_EXPORT UA_THREADSAFE UA_StatusCode
UA_Server_addDataTypeNode(UA_Server *server,
                          const UA_NodeId requestedNewNodeId,
                          const UA_NodeId parentNodeId,
                          const UA_NodeId referenceTypeId,
                          const UA_QualifiedName browseName,
                          const UA_DataTypeAttributes attr,
                          void *nodeContext, UA_NodeId *outNewNodeId);

/**
 * DataTypeAttributes does not describe a DataType's layout. To register that
 * layout, use one of these descriptions:
 *
 * - SimpleTypeDescription
 * - EnumDescription
 * - StructureDescription
 *
 * ``UA_Server_addDataTypeFromDescription`` registers the type for decoding
 * incoming messages and makes the corresponding DataTypeNode's
 * ``DataTypeDefinition`` attribute available through the Read service.
 * Simple aliases used as structure members are resolved to their storage
 * representation without modifying the supplied description.
 *
 * The generated ``UA_DataType`` uses the layout of the matching C-structure,
 * including padding.
 *
 * A DataTypeDescription can be added only once during the server's lifetime;
 * the layout of a registered type cannot be changed. */

/* Register a DataType from its description. */
UA_EXPORT UA_THREADSAFE UA_StatusCode
UA_Server_addDataTypeFromDescription(UA_Server *server,
                                     const UA_ExtensionObject *description);

/* Zero-initialize the options. Additional fields may be added in the future.
 * All pointers are borrowed for the duration of the call. */
typedef struct {
    /* Map source namespace indexes to server indexes using local2Remote.
     * Applies to the description AND both encoding-ID overrides below.
     * NULL: all supplied indexes already refer to server namespaces. */
    const UA_NamespaceMapping *namespaceMapping;

    /* Optional overrides, expressed in the SAME source namespace context as
     * the description. Both binaryEncodingId and xmlEncodingId are mapped
     * through namespaceMapping when it is present.
     * NULL: retain the description's encoding ID, if available.
     * A pointer to a null NodeId explicitly clears the encoding ID. */
    const UA_NodeId *binaryEncodingId;
    const UA_NodeId *xmlEncodingId;
} UA_AddDataTypeFromDescriptionOptions;

/* Extended description loading. The description must contain a decoded
 * SimpleTypeDescription, EnumDescription or StructureDescription. All its
 * namespace indexes, including member references and the QualifiedName, use
 * the source namespace context specified by the options.
 *
 * The options can be NULL. Inputs remain unchanged. The server owns the
 * resulting datatype, including copies of both encoding IDs. An already
 * registered datatype returns BADNODEIDEXISTS. */
UA_EXPORT UA_THREADSAFE UA_StatusCode
UA_Server_addDataTypeFromDescriptionEx(
    UA_Server *server, const UA_ExtensionObject *description,
    const UA_AddDataTypeFromDescriptionOptions *options);

/* The same as UA_Server_addDataTypeFromDescription, but with the description
 * already converted into a UA_DataType. The server makes its own copy. */
UA_EXPORT UA_THREADSAFE UA_StatusCode
UA_Server_addDataType(UA_Server *server, const UA_NodeId parentNodeId,
                      const UA_DataType *type);

/* Get the entry to the linked list of custom datatypes. This includes both the
 * datatypes from serverConfig->customDataTypes and those registered through
 * UA_Server_addDataType.
 *
 * Attention! The output pointer is only valid until the next call to
 * UA_Server_addDataType. */
UA_EXPORT UA_THREADSAFE const UA_DataTypeArray *
UA_Server_getDataTypes(UA_Server *server);

/**
 * ViewNode
 * ~~~~~~~~ */

UA_EXPORT UA_THREADSAFE UA_StatusCode
UA_Server_addViewNode(UA_Server *server, const UA_NodeId requestedNewNodeId,
                      const UA_NodeId parentNodeId,
                      const UA_NodeId referenceTypeId,
                      const UA_QualifiedName browseName,
                      const UA_ViewAttributes attr,
                      void *nodeContext, UA_NodeId *outNewNodeId);

/**
 * NodeSet Import
 * ~~~~~~~~~~~~~~
 * Load a UANodeSet XML document into the server.
 *
 * Load dependencies first by calling this function once for each document.
 * The XML input is borrowed for the duration of the call. Individual nodes
 * that cannot be added are logged and skipped. The return status reports
 * failures that prevent loading the document as a whole. The operation is not
 * transactional; nodes and namespaces added before a failure remain in the
 * server. */
UA_EXPORT UA_StatusCode
UA_Server_loadNodeset(UA_Server *server, const UA_XmlElement nodesetXml);

/**
 * .. _node-lifecycle:
 *
 * Node Lifecycle: Constructors, Destructors and Node Contexts
 * ~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~
 * To finalize the instantiation of a node, a (user-defined) constructor
 * callback is executed. There can be both a global constructor for all nodes
 * and node-type constructor specific to the TypeDefinition of the new node
 * (attached to an ObjectTypeNode or VariableTypeNode).
 *
 * In the hierarchy of ObjectTypes and VariableTypes, only the constructor of
 * the (lowest) type defined for the new node is executed. Note that every
 * Object and Variable can have only one ``isTypeOf`` reference. But type-nodes
 * can technically have several ``hasSubType`` references to implement multiple
 * inheritance. Issues of (multiple) inheritance in the constructor need to be
 * solved by the user.
 *
 * When a node is destroyed, the node-type destructor is called before the
 * global destructor. So the overall node lifecycle is as follows:
 *
 * 1. Global Early Constructor (set in the server config)
 * 2. Node-Type Early Constructor (for Variables or Objects)
 * 3. Recursive instantiation of the node's children
 * 4. Global Constructor (set in the server config)
 * 5. Node-Type Constructor (for Variables or Objects)
 * 6. (Usage-period of the Node)
 * 7. Node-Type Destructor
 * 8. Global Destructor
 *
 * The constructor and destructor callbacks can be set to ``NULL`` and are not
 * used in that case. If a constructor fails, the global destructor will be
 * called before removing the node. The destructors are assumed to never fail.
 *
 * Every node carries a user-context and a constructor-context pointer. The
 * user-context is used to attach custom data to a node. But the (user-defined)
 * constructors and destructors may replace the user-context pointer if they
 * wish to do so. The initial value for the constructor-context is ``NULL``.
 * When the ``AddNodes`` service is used over the network, the user-context
 * pointer of the new node is also initially set to ``NULL``. */

UA_StatusCode UA_EXPORT UA_THREADSAFE
UA_Server_getNodeContext(UA_Server *server, UA_NodeId nodeId, void **nodeContext);

/* Careful! The user has to ensure that the destructor callbacks still work. */
UA_StatusCode UA_EXPORT UA_THREADSAFE
UA_Server_setNodeContext(UA_Server *server, UA_NodeId nodeId, void *nodeContext);

/**
 * Global constructor and destructor callbacks used for every node.
 * It gets set in the server config. */

typedef struct {
    /* Can be NULL. May replace the nodeContext */
    UA_StatusCode (*constructor)(UA_Server *server,
                                 const UA_NodeId *sessionId, void *sessionContext,
                                 const UA_NodeId *nodeId, void **nodeContext);

    /* Can be NULL. The context cannot be replaced since the node is destroyed
     * immediately afterwards anyway. */
    void (*destructor)(UA_Server *server,
                       const UA_NodeId *sessionId, void *sessionContext,
                       const UA_NodeId *nodeId, void *nodeContext);

    /* Can be NULL. Called during recursive node instantiation. While mandatory
     * child nodes are automatically created if not already present, optional child
     * nodes are not. This callback can be used to define whether an optional child
     * node should be created.
     *
     * @param server The server executing the callback
     * @param sessionId The identifier of the session
     * @param sessionContext Additional data attached to the session in the
     *        access control layer
     * @param sourceNodeId Source node from the type definition. If the new node
     *        shall be created, it will be a copy of this node.
     * @param targetParentNodeId Parent of the potential new child node
     * @param referenceTypeId Identifies the reference type which that the parent
     *        node has to the new node.
     * @return Return UA_TRUE if the child node shall be instantiated,
     *         UA_FALSE otherwise. */
    UA_Boolean (*createOptionalChild)(UA_Server *server,
                                      const UA_NodeId *sessionId,
                                      void *sessionContext,
                                      const UA_NodeId *sourceNodeId,
                                      const UA_NodeId *targetParentNodeId,
                                      const UA_NodeId *referenceTypeId);

    /* Can be NULL. Called when a node is to be copied during recursive
     * node instantiation. Allows definition of the NodeId for the new node.
     * If the callback is set to NULL or the resulting NodeId is UA_NODEID_NUMERIC(X,0)
     * an unused nodeid in namespace X will be used. E.g. passing UA_NODEID_NULL will
     * result in a NodeId in namespace 0.
     *
     * @param server The server executing the callback
     * @param sessionId The identifier of the session
     * @param sessionContext Additional data attached to the session in the
     *        access control layer
     * @param sourceNodeId Source node of the copy operation
     * @param targetParentNodeId Parent node of the new node
     * @param referenceTypeId Identifies the reference type which that the parent
     *        node has to the new node. */
    UA_StatusCode (*generateChildNodeId)(UA_Server *server,
                                         const UA_NodeId *sessionId, void *sessionContext,
                                         const UA_NodeId *sourceNodeId,
                                         const UA_NodeId *targetParentNodeId,
                                         const UA_NodeId *referenceTypeId,
                                         UA_NodeId *targetNodeId);

    /* Can be NULL. Called after the node has been inserted into the Nodestore
     * and its parent and TypeDefinition references have been added, but before
     * automatic child instantiation. This allows the callback to add children
     * that shall take the place of children declared by the TypeDefinition.
     * May replace the nodeContext. */
    UA_StatusCode (*earlyConstructor)(UA_Server *server,
                                      const UA_NodeId *sessionId,
                                      void *sessionContext,
                                      const UA_NodeId *nodeId,
                                      void **nodeContext);
} UA_GlobalNodeLifecycle;

/**
 * The following node-type lifecycle can be set for VariableTypeNodes and
 * ObjectTypeNodes. It gets called for instances of this node-type. */

typedef struct {
    /* Can be NULL. May replace the nodeContext */
    UA_StatusCode (*constructor)(UA_Server *server,
                                 const UA_NodeId *sessionId, void *sessionContext,
                                 const UA_NodeId *typeNodeId, void *typeNodeContext,
                                 const UA_NodeId *nodeId, void **nodeContext);

    /* Can be NULL. May replace the nodeContext. */
    void (*destructor)(UA_Server *server,
                       const UA_NodeId *sessionId, void *sessionContext,
                       const UA_NodeId *typeNodeId, void *typeNodeContext,
                       const UA_NodeId *nodeId, void **nodeContext);

    /* Can be NULL. Called after the global earlyConstructor and before
     * automatic child instantiation. May replace the nodeContext. */
    UA_StatusCode (*earlyConstructor)(UA_Server *server,
                                      const UA_NodeId *sessionId,
                                      void *sessionContext,
                                      const UA_NodeId *typeNodeId,
                                      void *typeNodeContext,
                                      const UA_NodeId *nodeId,
                                      void **nodeContext);
} UA_NodeTypeLifecycle;

UA_StatusCode UA_EXPORT UA_THREADSAFE
UA_Server_setNodeTypeLifecycle(UA_Server *server, UA_NodeId nodeId,
                               UA_NodeTypeLifecycle lifecycle);

/**
 * .. _server-node-ownership:
 *
 * Node Ownership and Locking
 * ~~~~~~~~~~~~~~~~~~~~~~~~~~
 * Every node has an owner responsible for its lifetime. The application
 * (``NULL``) is the default owner. The server uses its ``UA_Server`` pointer
 * and registered drivers use their ``UA_Driver`` pointer. Ownership is
 * independent of the current session and its access rights. Recursive
 * :ref:`server-node-deletion` stops at ownership boundaries.
 *
 * The server keeps a stack of node owners. Node constructors use the current
 * owner, even below a parent with a different owner. Network requests and
 * callbacks invoked by the server start with application ownership.
 * Children instantiated from a type and Method argument properties take
 * the owner of the instance or Method. Referencing an existing node leaves
 * its owner unchanged.
 *
 * Push the owner before creating or capturing nodes. A successful push holds
 * the server lock until the matching pop on the same thread. Keep the scope
 * short and pop on every exit. The server restores both stacks on return
 * from a server-dispatched callback. A callback cannot pop its caller's
 * owner. Functions invoked directly share their caller's scope.
 *
 * Pushing an unknown driver or popping an empty scope returns
 * ``BadInvalidState``. A full stack returns ``BadTooManyOperations``.
 *
 * ``UA_Server_transferNodeOwnership`` transfers a single node to the current
 * owner. The server compares the node's owner with ``expectedOwner`` and
 * updates it atomically. A mismatch returns ``BadInvalidState``. Children
 * keep their owners. Delete or transfer all owned nodes before freeing a
 * driver. */
UA_StatusCode UA_EXPORT UA_THREADSAFE
UA_Server_pushNodeOwner(UA_Server *server, const void *owner);

UA_StatusCode UA_EXPORT UA_THREADSAFE
UA_Server_popNodeOwner(UA_Server *server);

UA_EXPORT UA_THREADSAFE const void *
UA_Server_getCurrentNodeOwner(UA_Server *server);

UA_StatusCode UA_EXPORT UA_THREADSAFE
UA_Server_getNodeOwner(UA_Server *server, UA_NodeId nodeId, const void **outOwner);

UA_StatusCode UA_EXPORT UA_THREADSAFE
UA_Server_transferNodeOwnership(UA_Server *server, UA_NodeId nodeId,
                                const void *expectedOwner);

/**
 * Nodes start unlocked. Only the current owner can change a node's locks.
 * The check and the update are atomic. An owner mismatch returns
 * ``BadInvalidState``. Transferring ownership preserves the locks.
 *
 * ``UA_NODELOCK_CONTEXT`` protects the context pointer.
 * ``UA_NODELOCK_CALLBACKS`` protects a Method's callback, a Variable's value
 * source and notifications, or an ObjectType's or VariableType's lifecycle
 * callbacks. Attempts to replace a protected field return ``BadNotWritable``.
 * These locks do not prevent value writes or Method calls.
 *
 * ``UA_NODELOCK_DELETE`` prevents deletion through DeleteNodes and
 * ``UA_Server_deleteNode``. The server ignores this bit during shutdown and when
 * it removes its own nodes.
 *
 * ``UA_NODELOCK_ADDREFERENCES`` lets only the owner add references from or to
 * the node. Don't set it for types that others instantiate.
 * ``UA_NODELOCK_DELETEREFERENCES`` lets only the owner of either end delete a
 * reference. Deleting a node still removes its references. Violations return
 * ``BadReferenceNotAllowed``. Clients count as the application.
 *
 * ``UA_NODELOCK_OWNERBITS`` can be used freely by applications and drivers for
 * their own nodes. They are reserved for nodes owned by the server. Changing
 * the owner clears them.
 *
 * ``UA_Server_setNodeLocks`` replaces the entire mask. To unlock only the
 * callbacks, read the mask with ``UA_Server_getNodeLocks`` and clear
 * ``UA_NODELOCK_CALLBACKS`` before setting it again. Passing zero clears all
 * locks. An invalid mask leaves the previous settings intact.
 *
 * The server and its drivers lock the callbacks they install. A driver that
 * also supplies the node context locks that pointer. When releasing a callback
 * on a node with an application-supplied context, the driver preserves the
 * context and its lock. An application replacing either field must keep the
 * callback and context compatible. */
typedef UA_UInt16 UA_NodeLockMask;
#define UA_NODELOCK_CONTEXT          0x01u
#define UA_NODELOCK_CALLBACKS        0x02u
#define UA_NODELOCK_DELETE           0x04u
#define UA_NODELOCK_ADDREFERENCES    0x08u
#define UA_NODELOCK_DELETEREFERENCES 0x10u
#define UA_NODELOCK_OWNERBITS        0xff00u

UA_StatusCode UA_EXPORT UA_THREADSAFE
UA_Server_setNodeLocks(UA_Server *server, UA_NodeId nodeId, UA_NodeLockMask locks);

UA_StatusCode UA_EXPORT UA_THREADSAFE
UA_Server_getNodeLocks(UA_Server *server, UA_NodeId nodeId, UA_NodeLockMask *outLocks);

/**
 * Detailed Node Construction
 * ~~~~~~~~~~~~~~~~~~~~~~~~~~
 * Use ``UA_Server_addNode_begin`` and ``UA_Server_addNode_finish`` to modify a
 * node before instantiation completes. For example, add mandatory children
 * with specific NodeIds between the two calls. The finish step matches
 * existing children by BrowseName and generates NodeIds for missing ones.
 *
 * The _begin method:
 *  - creates the node
 *  - inherits missing attributes from the TypeDefinition node
 *  - adds the references to the parent (and the TypeDefinition if applicable)
 *  - performs type-checking of variables
 *  - calls the global and node-type earlyConstructors, if configured.
 *
 * You can add an object node without a parent if you set the parentNodeId and
 * referenceTypeId to UA_NODEID_NULL. Then you need to add the parent reference
 * and hasTypeDef reference yourself before calling the _finish method.
 * This is only allowed for Object nodes.
 *
 * The _finish method:
 *  - copies mandatory children
 *  - calls the node constructor(s) at the end.
 *
 * If _finish fails, the caller can delete the node created by _begin.
 *
 * Use UA_Server_addMethodNode_finish to set the Method callback and create
 * missing InputArguments and OutputArguments properties. Both finish functions
 * require browse access to the Method and its existing argument properties.
 * They move the argument arrays from the properties into the MethodNode.
 * If a property already exposes another Method's signature, the new Method
 * takes a copy and leaves the shared property unchanged.
 * If finishing the parent already ran the Method's constructors, finishing
 * the Method still captures its signature without running them again.
 * The properties use locked, read-only callbacks to expose the signature.
 * If the constructor fails, finish restores the original argument properties
 * and Method callback. The caller can then retry finish.
 * Later changes to properties or references do not change the signature
 * used by Call. Attach optional input descriptions before finish. To change
 * a signature, remove and recreate the Method. */

/* The ``attr`` argument must have a type according to the NodeClass.
 * ``VariableAttributes`` for variables, ``ObjectAttributes`` for objects, and
 * so on. Missing attributes are taken from the TypeDefinition node if
 * applicable. */
UA_StatusCode UA_EXPORT UA_THREADSAFE
UA_Server_addNode_begin(UA_Server *server, const UA_NodeClass nodeClass,
                        const UA_NodeId requestedNewNodeId,
                        const UA_NodeId parentNodeId,
                        const UA_NodeId referenceTypeId,
                        const UA_QualifiedName browseName,
                        const UA_NodeId typeDefinition,
                        const void *attr, const UA_DataType *attributeType,
                        void *nodeContext, UA_NodeId *outNewNodeId);

UA_StatusCode UA_EXPORT UA_THREADSAFE
UA_Server_addNode_finish(UA_Server *server, const UA_NodeId nodeId);

UA_StatusCode UA_EXPORT UA_THREADSAFE
UA_Server_addMethodNode_finish(UA_Server *server, const UA_NodeId nodeId,
                         UA_MethodCallback method,
                         size_t inputArgumentsSize, const UA_Argument *inputArguments,
                         size_t outputArgumentsSize, const UA_Argument *outputArguments);

/**
 * .. _server-node-deletion:
 *
 * Node Deletion
 * ~~~~~~~~~~~~~
 * DeleteNodes and ``UA_Server_deleteNode`` recursively remove hierarchical
 * children with the same owner as the requested node. A child survives if
 * another hierarchical parent with that owner remains outside the deletion
 * set. Recursion stops at a change of owner. For example, an application
 * node added below a driver-owned directory survives removal of the directory.
 *
 * ``deleteReferences`` controls whether incoming references to the deleted
 * nodes are removed. Deletion is recursive with either setting.
 *
 * For each requested node the server checks delete access and deletion locks
 * on the entire deletion set before running any destructors. A denial leaves
 * that set in place. A deletion lock returns ``BadNoDeleteRights``.
 *
 * ``UA_Server_checkDeleteNode`` runs the same checks for the current session
 * without deleting nodes or running destructors. The result applies to the
 * current address space. ``UA_Server_deleteNode`` repeats the checks. */
UA_StatusCode UA_EXPORT UA_THREADSAFE
UA_Server_checkDeleteNode(UA_Server *server, UA_NodeId nodeId,
                          UA_Boolean deleteReferences);

UA_StatusCode UA_EXPORT UA_THREADSAFE
UA_Server_deleteNode(UA_Server *server, const UA_NodeId nodeId,
                     UA_Boolean deleteReferences);

/**
 * Reference Management
 * ~~~~~~~~~~~~~~~~~~~~
 * Drivers rely on hierarchical references for recursive cleanup. Between
 * nodes of the same driver, AddReferences rejects hierarchical cycles and
 * DeleteReferences requires bidirectional removal and another parent owned
 * by that driver. Reparent a child by adding the new reference first.
 * These rules also apply to the C API. */

UA_StatusCode UA_EXPORT UA_THREADSAFE
UA_Server_addReference(UA_Server *server, const UA_NodeId sourceId,
                       const UA_NodeId refTypeId,
                       const UA_ExpandedNodeId targetId, UA_Boolean isForward);

UA_StatusCode UA_EXPORT UA_THREADSAFE
UA_Server_deleteReference(UA_Server *server, const UA_NodeId sourceNodeId,
                          const UA_NodeId referenceTypeId, UA_Boolean isForward,
                          const UA_ExpandedNodeId targetNodeId,
                          UA_Boolean deleteBidirectional);

/**
 * .. _async-operations:
 *
 * Async Operations
 * ----------------
 * An *initiating callback* implements a Read, Write or Call. It uses a *result
 * setter* to complete deferred work. A local requester receives the outcome in
 * a *result callback*; a remote client receives a service response.
 * See :doc:`tutorial_server_method_async` for an event-loop example.
 *
 * Implementing deferred callbacks
 * ~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~
 * Read/Write use a ``UA_CallbackValueSource``; Call uses a ``UA_MethodCallback``.
 * Values stored directly in a VariableNode are handled synchronously.
 *
 * To finish later, schedule the work and return
 * ``UA_STATUSCODE_GOODCOMPLETESASYNCHRONOUSLY`` from the initiating callback.
 * For synchronous completion, return the operation status normally without
 * calling a result setter.
 *
 * Completion
 * ^^^^^^^^^^
 * After the initiating callback returns, finish the work and call the matching
 * result setter exactly once with the original pointer:
 *
 * - Read: fill the ``UA_DataValue`` with the value, status and optional timestamps.
 * - Write: use the ``const UA_DataValue *`` only as an identifier; do not dereference
 *   it after the initiating callback returns.
 * - Call: fill the ``UA_Variant`` output array.
 *
 * Read/Call output remains valid until the result setter takes ownership,
 * including after cancellation. Do not access it after handoff. Populate it with
 * owned data, for example using ``UA_Variant_setScalarCopy``; the server clears
 * that data after use. Do not use temporary memory.
 *
 * Input data is borrowed for the initiating callback's duration. Copy anything
 * needed later, including Write values, Call arguments, NodeIds and ranges.
 *
 * Cancellation
 * ^^^^^^^^^^^^
 * Cancellation ends the requester's wait without stopping deferred work. Call
 * the result setter even if processing is abandoned. Canceled results are
 * discarded; side effects are not undone.
 *
 * The optional ``asyncOperationCancelCallback`` receives the original pointer
 * for each canceled operation still awaiting its result setter. Notification
 * runs after response handling or local result delivery; it does not complete
 * the operation. Cancellation can occur before the initiating API returns.
 *
 * Synchronous local Read/Write/Call APIs cancel deferred completion and return
 * BadWaitingForResponse. The cancellation rules above still apply. For
 * cancellation during shutdown, see :ref:`server-shutdown`.
 *
 * Threading
 * ^^^^^^^^^
 * Deferred work can run on the EventLoop without multithreading support.
 * Worker threads require ``UA_MULTITHREADING >= 100``. Result setters acquire
 * the server mutex. Output accessed by only one thread needs no external mutex;
 * synchronize shared output, work queues and cancellation flags.
 *
 * Initiating callbacks, cancellation notifications and result callbacks run
 * under the server mutex. Do not wait in them for a thread that needs to call
 * a server API.
 *
 * Result setters
 * ^^^^^^^^^^^^^^
 * For all three result setters, GOOD confirms the ownership handoff, not delivery
 * to the requester. BADNOTFOUND means no pending operation matches the pointer
 * and operation type. */

/* Complete a Call using the original output array and the operation status. */
UA_EXPORT UA_THREADSAFE UA_StatusCode
UA_Server_setAsyncCallMethodResult(UA_Server *server, UA_Variant *output,
                                   UA_StatusCode result);

/* Complete a Read using the original DataValue, including its result status. */
UA_EXPORT UA_THREADSAFE UA_StatusCode
UA_Server_setAsyncReadResult(UA_Server *server, UA_DataValue *result);

/* Complete a Write using the original value pointer as the identifier and
 * result as the write status. */
UA_EXPORT UA_THREADSAFE UA_StatusCode
UA_Server_setAsyncWriteResult(UA_Server *server, const UA_DataValue *value,
                              UA_StatusCode result);

/**
 * Cancelling an individual operation
 * ~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~
 * Use the original pointer from the Read, Write or Call handler while its result
 * setter is outstanding. Synchronize use of the pointer with the result handoff.
 * Returns true if the operation was pending and reason is a Bad StatusCode. The
 * requester receives reason as the operation status. After result delivery,
 * asyncOperationCancelCallback receives the pointer if configured and the result
 * setter is still outstanding. Call the matching result setter exactly once. */
UA_Boolean UA_EXPORT UA_THREADSAFE
UA_Server_cancelAsyncRead(UA_Server *server, UA_DataValue *result,
                          UA_StatusCode reason);

UA_Boolean UA_EXPORT UA_THREADSAFE
UA_Server_cancelAsyncWrite(UA_Server *server, const UA_DataValue *value,
                           UA_StatusCode reason);

UA_Boolean UA_EXPORT UA_THREADSAFE
UA_Server_cancelAsyncCall(UA_Server *server, UA_Variant *output,
                          UA_StatusCode reason);

/**
 * Submitting local async requests
 * ~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~
 * Call ``UA_Server_read_async``, ``UA_Server_write_async`` or
 * ``UA_Server_call_async`` with a non-NULL result callback. The server must be
 * STARTED; otherwise the API returns BADSHUTDOWN.
 *
 * GOOD means the request was accepted and the result callback will run exactly
 * once, including on cancellation. An error return means it will not be called.
 * The return code reports acceptance, not the operation's result.
 *
 * Drive the EventLoop while requests are pending. For synchronous completion,
 * the result callback may run before the API returns; otherwise it runs on the
 * EventLoop. A deferred result callback runs with the session that submitted
 * the request if it is still live, or with the null session if it has closed
 * or expired. See :ref:`server-current-session`.
 *
 * Result data is borrowed for the result callback's duration; copy it to keep it.
 * Keep ``asyncOpContext`` valid until the result callback finishes, or longer if
 * still used by the application.
 *
 * The timeout is in milliseconds; zero disables it. It is independent of
 * ``asyncOperationTimeout``, which applies to service requests. Timeouts are
 * checked periodically, not at an exact deadline. */

typedef void(*UA_ServerAsyncReadResultCallback)
    (UA_Server *server, void *asyncOpContext, const UA_DataValue *result);
typedef void(*UA_ServerAsyncWriteResultCallback)
    (UA_Server *server, void *asyncOpContext, UA_StatusCode result);
typedef void(*UA_ServerAsyncMethodResultCallback)
    (UA_Server *server, void *asyncOpContext, const UA_CallMethodResult *result);

UA_StatusCode UA_EXPORT UA_THREADSAFE
UA_Server_read_async(UA_Server *server, const UA_ReadValueId *operation,
                     UA_TimestampsToReturn timestamps,
                     UA_ServerAsyncReadResultCallback callback,
                     void *asyncOpContext, UA_UInt32 timeout);

UA_StatusCode UA_EXPORT UA_THREADSAFE
UA_Server_write_async(UA_Server *server, const UA_WriteValue *operation,
                      UA_ServerAsyncWriteResultCallback callback,
                      void *asyncOpContext, UA_UInt32 timeout);

UA_StatusCode UA_EXPORT UA_THREADSAFE
UA_Server_call_async(UA_Server *server, const UA_CallMethodRequest *operation,
                     UA_ServerAsyncMethodResultCallback callback,
                     void *asyncOpContext, UA_UInt32 timeout);

/**
 * .. _events:
 *
 * Events
 * ------
 * Events are emitted by objects in the OPC UA information model. Starting at
 * the source-node, the events "bubble up" in the hierarchy of objects and are
 * caught by MonitoredItems listening for them.
 *
 * EventTypes are special ObjectTypeNodes that describe the (data) fields of an
 * event instance. An EventType can simply contain a flat list of VariableNodes.
 * But (deep) nesting of objects and variables is also allowed. The individual
 * MonitoredItems then contain an EventFilter (with a select-clause) that
 * defines the event fields to be transmitted to a particular client.
 *
 * In open62541, there are three possible sources for the event fields. When the
 * select-clause of an EventFilter is resolved, the sources are evaluated in the
 * following order:
 *
 * 1. An key-value map that defines event fields. The key of its entries is a
 *    "path-string", a :ref:``human-readable encoding of a
 *    SimpleAttributeOperand<parse-sao>`. For example ``/SourceNode`` or
 *    ``/EventType``.
 * 2. A NodeId pointing to an ObjectNode that instantiates an EventType. The
 *    ``SimpleAttributeOperands`` from the EventFilter are resolved in its
 *    context.
 * 3. The event fields defined as mandatory for the *BaseEventType* have a
 *    default that gets used if they are not defined otherwise:
 *
 *    /EventId
 *       ByteString to uniquely identify the event instance
 *       (default: random 16-byte ByteString)
 *
 *    /EventType
 *       NodeId of the EventType (default: argument of ``_createEvent``)
 *
 *    /SourceNode
 *       NodeId of the emitting node (default: argument of ``_createEvent``)
 *
 *    /SourceName
 *       LocalizedText with the DisplayName of the source node
 *       (default: read from the information model)
 *
 *    /Time
 *       DateTime with the timestamp when the event occurred
 *       (default: current time)
 *
 *    /ReceiveTime
 *       DateTime when the server received the information about the event from an
 *       underlying device (default: current time)
 *
 *    /Message
 *       LocalizedText with a human-readable description of the event (default:
 *       argument of ``_createEvent``)
 *
 *    /Severity
 *       UInt16 for the urgency of the event defined to be between 1 (lowest) and
 *       1000 (catastrophic) (default: argument of ``_createEvent``)
 *
 * The "path-string" (SimpleAttributeOperand expression) can use
 * namespace-indices and point into nested objects and variables. For example
 * ``/1:Truck/2:Wheel``.
 *
 * The key-value map source for the event-fields uses a QualifiedName for the
 * key. The NamespaceIndex from the key is used as the default NamespaceIndex
 * for the path elements that do not define it explicitly. So the key
 * ``2:"/1:Truck/Wheel"`` becomes ``/1:Truck/2:Wheel``.
 *
 * An event field that is missing from all sources resolves to an empty variant.
 *
 * It is typically faster to define event-fields in the key-value map than to
 * look them up from an event instance in the information model. This is
 * particularly important for events emitted at a high frequency. */

#ifdef UA_ENABLE_SUBSCRIPTIONS_EVENTS

/* Create an event in the server. The eventFields and eventInstance pointer can
 * be NULL and are then not considered as a source of event fields. The
 * outEventId pointer can be NULL. If set, the EventId of a successfully created
 * Event gets copied into the argument. */
UA_StatusCode UA_EXPORT UA_THREADSAFE
UA_Server_createEvent(UA_Server *server, const UA_NodeId sourceNode,
                      const UA_NodeId eventType, UA_UInt16 severity,
                      const UA_LocalizedText message,
                      const UA_KeyValueMap *eventFields,
                      const UA_NodeId *eventInstance,
                      UA_ByteString *outEventId);

/* Extended version of the _createEvent API. The members of the
 * UA_EventDescription structure have the same meaning as above.
 *
 * In addition, the extended version allows the filtering of Events to be only
 * transmitted to a particular Session/Subscription/MonitoredItem. The filtering
 * criteria can be NULL. But the subscriptionId requires a sessionId and the
 * monitoredItemId requires a subscriptionId as context. */

typedef struct {
    /* Event fields */
    UA_NodeId sourceNode;
    UA_NodeId eventType;
    UA_UInt16 severity;
    UA_LocalizedText message;
    const UA_KeyValueMap *eventFields;
    const UA_NodeId *eventInstance;

    /* Restrict who can receive the event */
    const UA_NodeId *sessionId;
    const UA_UInt32 *subscriptionId;
    const UA_UInt32 *monitoredItemId;
} UA_EventDescription;

UA_StatusCode UA_EXPORT UA_THREADSAFE
UA_Server_createEventEx(UA_Server *server,
                        const UA_EventDescription *ed,
                        UA_ByteString *outEventId);

#endif /* UA_ENABLE_SUBSCRIPTIONS_EVENTS */

/**
 * .. _model-semantic-changes:
 *
 * Model and Semantic Changes
 * ~~~~~~~~~~~~~~~~~~~~~~~~~~
 * With ``UA_ENABLE_SUBSCRIPTIONS_EVENTS``, the server automatically emits the
 * standard ``GeneralModelChangeEventType`` and ``SemanticChangeEventType`` for
 * changes made through OPC UA Services and the corresponding local
 * ``UA_Server_*`` APIs. Changes made while the server's namespace is initially
 * populated are suppressed. Both EventTypes are emitted by the Server object.
 *
 * A structural change is reported only if the affected Node has a
 * scalar ``NodeVersion`` Property with the String DataType. The server updates
 * that Property when reporting structural changes. Nodes without a suitable
 * ``NodeVersion`` Property are not included in a ModelChangeEvent. The following
 * successful operations are reported:
 *
 * .. list-table::
 *    :header-rows: 1
 *
 *    * - Operation
 *      - ModelChange verb
 *    * - Add a Node
 *      - ``NodeAdded``
 *    * - Delete a Node
 *      - ``NodeDeleted``
 *    * - Add a Reference
 *      - ``ReferenceAdded``
 *    * - Delete a Reference
 *      - ``ReferenceDeleted``
 *    * - Change the DataType Attribute
 *      - ``DataTypeChanged``
 *
 * Changes to ValueRank and ArrayDimensions are not structural ModelChanges.
 *
 * A SemanticChange is reported when a successful Value write changes a
 * Variable whose AccessLevel contains ``UA_ACCESSLEVELMASK_SEMANTICCHANGE``.
 * The Variable must be a Property connected to its owner by ``HasProperty`` or
 * a subtype. The owner is reported as the affected Node. Same-value writes are
 * suppressed when the previous value is available. For callback-based value
 * sources, every successful write is treated as a SemanticChange.
 *
 * A SemanticChange also marks Value MonitoredItems on the affected Variable.
 * Their next DataChange notification contains the ``SemanticsChanged``
 * StatusCode bit. MonitoredItems with a zero SamplingInterval are sampled
 * immediately. For cyclic sampling the bit remains pending until the next
 * notification.
 *
 * Changes are reported when the outermost local API call or Service request
 * completes. For each affected Node, its ModelChange verbs are combined into
 * one entry. Model and Semantic changes are emitted as separate standard
 * Events. Failed operations are not reported.
 *
 * See ``examples/events/server_modelchange.c`` for a complete local example. */


/**
 * Remote Discovery Server Registration
 * ------------------------------------
 * Register this server with a remote discovery server. */

/* Register the given server instance at a discovery server. This should be
 * called periodically, for example every 10 minutes, depending on the
 * configuration of the discovery server.
 *
 * Takes ownership of the supplied client configuration and clears *cc. The
 * server's EventLoop and logging plugins are used instead of those in cc. */
UA_StatusCode UA_EXPORT UA_THREADSAFE
UA_Server_registerDiscovery(UA_Server *server, UA_ClientConfig *cc,
                            const UA_String discoveryServerUrl,
                            const UA_String semaphoreFilePath);

/* Deregister the given server instance from the discovery server.
 * This should be called when the server is shutting down. */
UA_StatusCode UA_EXPORT UA_THREADSAFE
UA_Server_deregisterDiscovery(UA_Server *server, UA_ClientConfig *cc,
                              const UA_String discoveryServerUrl);

/**
 * Local Discovery Server Records
 * ------------------------------
 * The Discovery Service-Set allows the registering of local (for FindServers)
 * and also remote servers (for FindServersOnNetwork).
 *
 * We uniquely identify records by their combination of ServerUri + one matching
 * DiscoveryUrl. */

UA_StatusCode UA_EXPORT UA_THREADSAFE
UA_Server_findServers(UA_Server *server, UA_String endpointUrl,
                      size_t localeIdsSize, UA_LocaleId *localeIds,
                      size_t serverUrisSize, UA_String *serverUris,
                      size_t *outServersSize,
                      UA_ApplicationDescription **outServers);

/* Local API for the RegisterServer2 service. If configurationResults is
 * non-Null, then it must point to an array of discoveryConfigurationSize
 * length. */
UA_StatusCode UA_EXPORT UA_THREADSAFE
UA_Server_registerServer(UA_Server *server,
                         const UA_RegisteredServer *registeredServer,
                         const size_t discoveryConfigurationSize,
                         const UA_ExtensionObject *discoveryConfiguration,
                         UA_StatusCode *configurationResults);

/* Remove the servers matching the ServerUri and at least one of the
 * provided DiscoveryUrls */
UA_StatusCode UA_EXPORT UA_THREADSAFE
UA_Server_deregisterServer(UA_Server *server, const UA_String serverUri,
                           size_t discoveryUrlsSize,
                           const UA_String *discoveryUrls);

/**
 * Query and maintain ServerOnNetwork records. Multicast discovery requires an
 * mDNS driver. */

UA_StatusCode UA_EXPORT UA_THREADSAFE
UA_Server_findServersOnNetwork(UA_Server *server, UA_String endpointUrl,
                               UA_UInt32 startingRecordId,
                               UA_UInt32 maxRecordsToReturn,
                               size_t serverCapabilityFilterSize,
                               const UA_String *serverCapabilityFilter,
                               UA_DateTime *outLastCounterResetTime,
                               size_t *outServersSize,
                               UA_ServerOnNetwork **outServers);

/* Register a received or local server. If the server name was previously
 * known, the existing entry gets updated. The parameter kv-map can be extended
 * with additional parameters in the future. Currently supported are:
 *
 * 0:remote-address [String]
 *    IP-address or other host identifier from which the information
 *    was received.
 * 0:ttl [UInt32]
 *    Time-to-live of DNS information. Zero means infinite.
 * 0:announce [Boolean]
 *    Announce the entry on the network, for example by an attached mDNS
 *    driver. Default is false.
 *
 * The entry of a registered server (see RegisterServer) is changed only by the
 * registration. For such an entry, UA_STATUSCODE_BADNOTWRITABLE is returned. */
UA_StatusCode UA_EXPORT UA_THREADSAFE
UA_Server_registerServerOnNetwork(UA_Server *server,
                                  const UA_ServerOnNetwork *son,
                                  const UA_KeyValueMap params);

/* Remove the entry of the remote server with the matching ServerName. The entry
 * of a registered server (see RegisterServer) is removed only with the
 * registration. For such an entry, UA_STATUSCODE_BADNODELETERIGHTS is
 * returned. */
UA_StatusCode UA_EXPORT UA_THREADSAFE
UA_Server_deregisterServerOnNetwork(UA_Server *server,
                                    UA_String serverName);


/**
 * .. _drivers:
 *
 * Drivers
 * -------
 * Drivers are different from other "plugins" in that they have an explicit
 * stateful lifecycle and can be started/stopped at runtime. Their lifecycle is
 * however dependent on the server into which the drivers are embedded. When the
 * server shuts down, the drivers are also stopped.
 *
 * Drivers can use the server's public API to the full extent. For example
 * add/remove nodes, or register connections and timers in the server's
 * EventLoop.
 *
 * Register a driver with ``UA_Server_addDriver`` before it creates or captures
 * nodes (see :ref:`server-node-ownership`). By default the server has 62
 * driver slots, including built-in drivers. Registration returns
 * ``BadResourceUnavailable`` when all slots are occupied. A detached driver
 * retains its slot while it owns nodes or is on the owner stack. It can
 * unlock, delete or transfer its nodes and must register again before
 * acquiring any more. Pop all its owner scopes before freeing it.
 *
 * A stopped driver may retain nodes for restart. Before freeing itself, the
 * driver deletes every node it still owns in the order its resources require.
 * Each driver keeps its own cleanup roots and starts recursive deletion there.
 * When transferring a node, account for any children that become independent
 * roots. Transfer their ownership too or keep them for separate deletion.
 * On surviving nodes the driver releases callbacks and contexts that depend
 * on it, and removes references it added between surviving nodes. */

/* GENERIC permits multiple instances. Other driver types
 * can be added only once to a server. */
typedef enum {
    UA_DRIVERTYPE_GENERIC = 0,
    UA_DRIVERTYPE_GDS_RECEIVER
} UA_DriverType;

struct UA_Driver;
typedef struct UA_Driver UA_Driver;

/* Receive application notifications selected by notificationFilter. */
typedef void
(*UA_DriverNotificationCallback)(UA_Driver *drv,
                                 UA_ApplicationNotificationType type,
                                 const UA_KeyValueMap payload);

struct UA_Driver {
    UA_Driver *next; /* linked-list */

    /*
     * Configuration
     */

    UA_DriverType driverType;
    UA_String name;

    /* See the driver-specific documentation for possible parameters.
     * The params need to be cleaned up within the _free method. */
    UA_KeyValueMap params;

    /* Backpointer to the server. Must be set before _start is called. If NULL
     * this is set by the server during registering. Generally the server must
     * not be switched out once the driver has been started. */
    UA_Server *server;

    /* Select notifications by setting notificationFilter. A notification is
     * delivered when its type shares a bit with the filter in the upper 32 bits.
     * See common.h for notification types and their payloads. */
    UA_DriverNotificationCallback notificationCallback;
    UA_ApplicationNotificationType notificationFilter;

    /*
     * Lifecycle management
     */

    UA_LifecycleState state;

    /* Start the Driver. Can fail if the server has not started.
     * The server calls start on all registered drivers during startup. */
    UA_StatusCode (*start)(UA_Driver *sc);

    /* Stopping is asynchronous and might need a few iterations of the eventloop
     * to succeed. All Drivers are stopped during the shutdown of the server.
     * A fully stopped driver can be detached. The server must remain available
     * until the driver has finished cleaning up its address-space resources. */
    void (*stop)(UA_Driver *sc);

    /* Clean up and delete the Driver. Can fail if it is not fully stopped. When
     * successfully removed, the Driver must no longer be accessed from the
     * server.
     *
     * The server frees its drivers when deleted. To free a driver manually,
     * first detach it with UA_Server_removeDriver. */
    UA_StatusCode (*free)(UA_Driver *sc);
};

/* Register the driver before it creates or captures address-space nodes.
 * Adds the Driver to the server. Starts the driver if the server is already
 * started and returns the start result. A failed start rolls back registration
 * and leaves ownership with the caller. The server backpointer is retained
 * for cleanup; stop the driver if needed before freeing it. */
UA_StatusCode UA_EXPORT
UA_Server_addDriver(UA_Server *server, UA_Driver *drv);

/* Remove the Driver from the server. This will fail if the driver is not fully
 * stopped. */
UA_StatusCode UA_EXPORT
UA_Server_removeDriver(UA_Server *server, UA_Driver *drv);

/* Get the first entry of the server's driver linked list. */
UA_EXPORT UA_Driver *
UA_Server_getDrivers(UA_Server *server);

/**
 * Statistics
 * ----------
 * Statistic counters keeping track of the current state of the stack. Counters
 * are structured per OPC UA communication layer. */

typedef struct {
   UA_SecureChannelStatistics scs;
   UA_SessionStatistics ss;
} UA_ServerStatistics;

UA_ServerStatistics UA_EXPORT UA_THREADSAFE
UA_Server_getStatistics(UA_Server *server);

/**
 * Reverse Connect
 * ---------------
 * The reverse connect feature of OPC UA permits the server instead of the
 * client to establish the connection. The client must expose the listening port
 * so the server is able to reach it. */

/* The reverse connect state change callback is called whenever the state of a
 * reverse connect is changed by a connection attempt, a successful connection
 * or a connection loss.
 *
 * The reverse connect states reflect the state of the secure channel currently
 * associated with a reverse connect. The state will remain
 * UA_SECURECHANNELSTATE_CONNECTING while the server attempts repeatedly to
 * establish a connection. */
typedef void (*UA_Server_ReverseConnectStateCallback)(UA_Server *server,
                                                      UA_UInt64 handle,
                                                      UA_SecureChannelState state,
                                                      void *context);

/* Registers a reverse connect in the server. The server periodically attempts
 * to establish a connection if the initial connect fails or if the connection
 * breaks.
 *
 * @param server The server object
 * @param url The URL of the remote client
 * @param stateCallback The callback which will be called on state changes
 * @param callbackContext The context for the state callback
 * @param handle Is set to the handle of the reverse connect if not NULL
 * @return Returns UA_STATUSCODE_GOOD if the reverse connect has been registered */
UA_StatusCode UA_EXPORT
UA_Server_addReverseConnect(UA_Server *server, UA_String url,
                            UA_Server_ReverseConnectStateCallback stateCallback,
                            void *callbackContext, UA_UInt64 *handle);

/* Removes a reverse connect from the server and closes the connection if it is
 * currently open.
 *
 * @param server The server object
 * @param handle The handle of the reverse connect to remove
 * @return Returns UA_STATUSCODE_GOOD if the reverse connect has been
 *         successfully removed */
UA_StatusCode UA_EXPORT
UA_Server_removeReverseConnect(UA_Server *server, UA_UInt64 handle);

/**
 * Utility Functions
 * ----------------- */

/* Lookup a datatype by its NodeId. Takes the custom types in the server
 * configuration into account. Return NULL if none found. */
UA_EXPORT const UA_DataType *
UA_Server_findDataType(UA_Server *server, const UA_NodeId *typeId);

/* Add a new namespace to the server. Returns the index of the new namespace */
UA_UInt16 UA_EXPORT UA_THREADSAFE
UA_Server_addNamespace(UA_Server *server, const char* name);

/* Get namespace by name from the server. */
UA_StatusCode UA_EXPORT UA_THREADSAFE
UA_Server_getNamespaceByName(UA_Server *server, const UA_String namespaceUri,
                             UA_UInt16* foundIndex);

/* Get namespace by id from the server. */
UA_StatusCode UA_EXPORT UA_THREADSAFE
UA_Server_getNamespaceByIndex(UA_Server *server, const UA_UInt16 namespaceIndex,
                              UA_String *foundUri);

/**
 * Some convenience functions are provided to simplify the interaction with
 * objects. */

/* Write an object property. The property is represented as a VariableNode with
 * a ``HasProperty`` reference from the ObjectNode. The VariableNode is
 * identified by its BrowseName. Writing the property sets the value attribute
 * of the VariableNode.
 *
 * @param server The server object
 * @param objectId The identifier of the object (node)
 * @param propertyName The name of the property
 * @param value The value to be set for the event attribute
 * @return The StatusCode for setting the event attribute */
UA_StatusCode UA_EXPORT UA_THREADSAFE
UA_Server_writeObjectProperty(UA_Server *server, const UA_NodeId objectId,
                              const UA_QualifiedName propertyName,
                              const UA_Variant value);

/* Directly point to the scalar value instead of a variant */
UA_StatusCode UA_EXPORT UA_THREADSAFE
UA_Server_writeObjectProperty_scalar(UA_Server *server, const UA_NodeId objectId,
                                     const UA_QualifiedName propertyName,
                                     const void *value, const UA_DataType *type);

/* Read an object property.
 *
 * @param server The server object
 * @param objectId The identifier of the object (node)
 * @param propertyName The name of the property
 * @param value Contains the property value after reading. Must not be NULL.
 * @return The StatusCode for setting the event attribute */
UA_StatusCode UA_EXPORT UA_THREADSAFE
UA_Server_readObjectProperty(UA_Server *server, const UA_NodeId objectId,
                             const UA_QualifiedName propertyName,
                             UA_Variant *value);

/**
 * .. _server-rbac:
 *
 * Role-Based Access Control (RBAC)
 * --------------------------------
 *
 * Role-Based Access Control implementation per OPC UA Part 18 v1.05.
 *
 * **WARNING**: This feature is EXPERIMENTAL and NOT FOR PRODUCTION USE.
 * The RBAC implementation is under active development and the API may change.
 * Use only for testing and development purposes.
 *
 * RBAC allows fine-grained access control by assigning roles to sessions and
 * defining permissions per role on individual nodes or entire namespaces.
 *
 * See :ref:`security-rbac` for the concepts and the default RolePermissions.
 *
 * Type Definitions
 * ~~~~~~~~~~~~~~~~
 */

#ifdef UA_ENABLE_RBAC

/* UA_RolePermission
 * Maps a single role to its permissions bitmask. Used in the server
 * configuration to define presets and in the public API to set or query
 * role permissions on nodes. */
typedef struct {
    UA_NodeId roleId;
    UA_PermissionType permissions;
} UA_RolePermission;

/* UA_RolePermissionSet
 * A set of role-permission mappings. Used in the server configuration
 * to define initial role-permission presets. */
typedef struct {
    size_t rolePermissionsSize;
    UA_RolePermission *rolePermissions;
} UA_RolePermissionSet;

/* UA_RolePermissionSet Type Management */
void UA_EXPORT
UA_RolePermissionSet_init(UA_RolePermissionSet *rps);

void UA_EXPORT
UA_RolePermissionSet_clear(UA_RolePermissionSet *rps);

UA_StatusCode UA_EXPORT
UA_RolePermissionSet_copy(const UA_RolePermissionSet *src,
                          UA_RolePermissionSet *dst);

/* UA_Role
 * Represents an OPC UA role with identity mapping rules and optional
 * application/endpoint restrictions per OPC UA Part 18 v1.05 §4.4. */
typedef struct {
    UA_NodeId roleId;
    UA_QualifiedName roleName;              /* BrowseName of the role */

    /* Identity Mapping Rules - determine which sessions get this role */
    size_t identityMappingRulesSize;
    UA_IdentityMappingRuleType *identityMappingRules;

    /* Application restrictions  (empty list = ignore) */
    UA_Boolean applicationsExclude;
    size_t applicationsSize;
    UA_String *applications;

    /* Endpoint restrictions (empty list = ignore) */
    UA_Boolean endpointsExclude;
    size_t endpointsSize;
    UA_EndpointType *endpoints;
} UA_Role;

/* UA_Role Type Management */
void UA_EXPORT
UA_Role_init(UA_Role *role);

void UA_EXPORT
UA_Role_clear(UA_Role *role);

UA_StatusCode UA_EXPORT
UA_Role_copy(const UA_Role *src, UA_Role *dst);

UA_Boolean UA_EXPORT
UA_Role_equal(const UA_Role *r1, const UA_Role *r2);

#endif /* UA_ENABLE_RBAC */

/**
 * .. _server-configuration:
 *
 * Server Configuration
 * --------------------
 * Do not modify the configuration while the server is running. A configuration
 * belongs to one server at a time. The usual usage is:
 *
 * 1. Create a configuration with default settings.
 * 2. Adjust it, for example by adding a server certificate.
 * 3. Pass it to ``UA_Server_newWithConfig``, which takes ownership of its contents.
 * 4. Shut down and delete the server; deletion also frees its configuration.
 *
 * The :ref:`tutorials` provide a good starting point for this. */

/* Encryption mode requirement for OPC UA Binary over WebSockets */
typedef enum {
    UA_WEBSOCKET_ENCRYPTION_OPTIONAL = 0, /* Allow both opc.ws:// (unencrypted) and opc.wss:// (TLS) */
    UA_WEBSOCKET_ENCRYPTION_REQUIRED = 1, /* Allow only opc.wss:// (TLS); reject opc.ws:// */
    UA_WEBSOCKET_ENCRYPTION_DISABLED = 2  /* Allow only opc.ws:// (unencrypted); reject opc.wss:// */
} UA_WebSocketEncryptionMode;

struct UA_ServerConfig {
    void *context; /* Used to attach custom data to a server config. This can
                    * then be retrieved e.g. in a callback that forwards a
                    * pointer to the server. */
    UA_Logger *logging; /* Plugin for log output */

    /* Server Description
     * ~~~~~~~~~~~~~~~~~~
     * The ApplicationUri in the ApplicationDescription must match the URI in the
     * certificate.
     * The applicationType is not just descriptive, it changes the actual
     * functionality of the server. The RegisterServer service is available only
     * if the server is a DiscoveryServer and the applicationType is set to the
     * appropriate value.*/
    UA_BuildInfo buildInfo;
    UA_ApplicationDescription applicationDescription;

    /* Profile URIs advertised in ServerCapabilities.ServerProfileArray. Declare
     * only the Server Profiles and Facets that the server fully supports in its
     * current configuration. The list is empty by default, and the server logs
     * a warning at startup when it advertises an empty list. Empty entries are
     * rejected.
     *
     * The config owns the array and its strings: allocate them with
     * UA_Array_copy, UA_ServerConfig_clear frees them. Change the list only
     * while the server is stopped. A nonempty list is written to the node on
     * creation and before every startup, which fails if the node cannot take
     * it. An empty list does not touch a read-only value source, nor (with
     * MINIMAL or NONE namespace zero) a node supplied by the application or an
     * external nodestore. */
    size_t serverProfileArraySize;
    UA_String *serverProfileArray;

    /* Server Lifecycle
     * ~~~~~~~~~~~~~~~~
     * Delay in ms from the shutdown signal (ctrl-c) until the actual shutdown.
     * Clients need to be able to get a notification ahead of time. */
    UA_Double shutdownDelay;

    /* If an asynchronous server shutdown is used, this callback notifies about
     * the current lifecycle state (notably the STOPPING -> STOPPED
     * transition). */
    void (*notifyLifecycleState)(UA_Server *server, UA_LifecycleState state);

    /* Rule Handling
     * ~~~~~~~~~~~~~
     * Override the handling of standard-defined behavior. These settings are
     * used to balance the following contradicting requirements:
     *
     * - Strict conformance with the standard (for certification).
     * - Ensure interoperability with old/non-conforming implementations
     *   encountered in the wild.
     *
     * The defaults are set for compatibility with the largest number of OPC UA
     * vendors (with log warnings activated). Cf. Postel's Law "be conservative
     * in what you send, be liberal in what you accept".
     *
     * See the section :ref:`rule-handling` for the possible settings. */

    /* Verify that the server sends a timestamp in the request header */
    UA_RuleHandling verifyRequestTimestamp;

    /* Variables (that don't have a DataType of BaseDataType) must not have an
     * empty variant value. The default behaviour is to auto-create a matching
     * zeroed-out value for empty VariableNodes when they are added. */
    UA_RuleHandling allowEmptyVariables;

    /* Methods shall be the target of at least one HasComponent reference from
     * an Object or ObjectType. Some legacy NodeSets contain detached Methods.
     * DEFAULT and WARN log and accept them, ABORT rejects them and ACCEPT
     * accepts them silently. */
    UA_RuleHandling allowUnattachedMethods;

    UA_RuleHandling allowAllCertificateUris;

    /* Verify that client ApplicationInstanceCertificates and X509IdentityTokens
     * permit clientAuth. For RSA application certificates the EKU extension is
     * mandatory. For ECC application certificates and user certificates it is
     * optional, but must permit clientAuth when present. ABORT rejects invalid
     * usage, DEFAULT and WARN log and continue, and ACCEPT continues silently. */
    UA_RuleHandling certificateEkuRule;

    /* Custom Data Types
     * ~~~~~~~~~~~~~~~~~
     * The following is a linked list of arrays with custom data types. All data
     * types that are accessible from here are automatically considered for the
     * decoding of received messages. Custom data types are not cleaned up
     * together with the configuration. So it is possible to allocate them on
     * ROM.
     *
     * See the section on :ref:`generic-types`. Examples for working with custom
     * data types are provided in ``/examples/custom_datatype/``. */
    UA_DataTypeArray *customDataTypes;

    /* EventLoop
     * ~~~~~~~~~
     * A shared EventLoop must be external to every client and server using it.
     * Otherwise, one of them can stop or delete it while others still use it.
     * The application owns the shared EventLoop's lifetime. */
    UA_EventLoop *eventLoop;
    UA_Boolean externalEventLoop; /* Do not stop or delete the EventLoop */

    /* Application Notification
     * ~~~~~~~~~~~~~~~~~~~~~~~~
     * The notification callbacks can be NULL. The global callback receives all
     * notifications. The specialized callbacks receive only the subset
     * indicated by their name. */
    UA_ServerNotificationCallback globalNotificationCallback;
    UA_ServerNotificationCallback lifecycleNotificationCallback;
    UA_ServerNotificationCallback secureChannelNotificationCallback;
    UA_ServerNotificationCallback sessionNotificationCallback;
    UA_ServerNotificationCallback serviceNotificationCallback;
    UA_ServerNotificationCallback subscriptionNotificationCallback;
    UA_ServerNotificationCallback discoveryNotificationCallback;
#ifdef UA_ENABLE_AUDITING
    UA_ServerNotificationCallback auditNotificationCallback;
#endif

    /* Networking
     * ~~~~~~~~~~
     * The `serverUrls` array contains the server URLs like
     * `opc.tcp://my-server:4840`, `opc.wss://localhost:443` or
     * `opc.https://localhost:443/ua`. The non-standard `opc.ws` and
     * `opc.http` schemes can be enabled explicitly for testing. The URLs are
     * used both for discovery and to set up the server sockets based on the
     * defined hostnames, ports and WebSocket paths.
     *
     * - If the list is empty: Listen on all network interfaces with TCP port 4840.
     * - If the hostname of a URL is empty: Use the define protocol and port and
     *   listen on all interfaces. */
    UA_String *serverUrls;
    size_t serverUrlsSize;

    /* The following settings are specific to OPC UA with TCP transport. */
    UA_Boolean tcpEnabled;    /* Enable the TCP listener (default: true) */
    UA_UInt32 tcpBufSize;    /* Max length of sent and received chunks (packets)
                              * (default: 64kB) */
    UA_UInt32 tcpMaxMsgSize; /* Max length of messages
                              * (default: 0 -> unbounded) */
    UA_UInt32 tcpMaxChunks;  /* Max number of chunks per message
                              * (default: 0 -> unbounded) */
    UA_Boolean tcpReuseAddr;

    /* The following settings are specific to OPC UA Binary over WebSockets.
     * The transport is opt-in and controlled via webSocketEnabled (default: false).
     * TLS credentials protect opc.wss:// endpoints independently of OPC UA SecurityPolicies. */
    UA_Boolean webSocketEnabled; /* Enable the WebSocket listener (default: false) */
    UA_Boolean webSocketAllowUnencrypted; /* Allow non-standard unencrypted opc.ws:// endpoints (default: false) */
    UA_WebSocketEncryptionMode webSocketEncryptionMode; /* Encryption requirement (default: UA_WEBSOCKET_ENCRYPTION_OPTIONAL) */
    UA_UInt32 webSocketBufSize;    /* Max length of sent and received chunks
                                    * (default: 64kB) */
    UA_UInt32 webSocketMaxMsgSize; /* Max length of messages
                                    * (default: 0 -> unbounded) */
    UA_UInt32 webSocketMaxChunks;  /* Max number of chunks per message
                                    * (default: 0 -> unbounded) */
    UA_UInt32 webSocketMaxQueueSize; /* Max bytes queued for a slow WebSocket
                                      * peer (default: 16 * webSocketBufSize) */

    UA_Boolean httpEnabled; /* Default: false */
    /* Allow the non-standard, unencrypted opc.http scheme. This removes
     * transport confidentiality and is intended for testing only. Passwords
     * still require an encrypted UserTokenPolicy unless
     * allowNonePolicyPassword is enabled separately. */
    UA_Boolean httpAllowUnencrypted; /* Default: false */

    /* OPC UA services over HTTP(S) (Part 6, 7.4 defines HTTPS). Unlike
     * opc.wss, service structures are encoded directly in the request and
     * response body. The opc.http scheme is an open62541 extension. */
    UA_UInt32 httpMaxMsgSize;       /* Default: 0 -> unbounded */
    UA_UInt32 httpMaxDecompressedMsgSize; /* Expanded request-body limit.
                                           * Default: 0 -> 64 MiB */
    UA_UInt16 httpTimeout;          /* Request timeout in seconds (default: 60) */
    /* Bind address for HTTP(S) listeners. A null String uses the hostname from
     * the corresponding ServerUrl. An explicitly set empty String
     * listens on all interfaces without changing the advertised hostname. */
    UA_String httpListenAddress;

    /* Security and Encryption
     * ~~~~~~~~~~~~~~~~~~~~~~~ */
    size_t securityPoliciesSize;
    UA_SecurityPolicy* securityPolicies;

#ifdef UA_ENABLE_KEYLOG
    UA_KeyLog keyLog; /* Export the SecureChannel keys. */
#endif

    /* Endpoints with combinations of SecurityPolicy and SecurityMode. If the
     * UserIdentityToken array of the Endpoint is not set, then it will be
     * filled by the server for all UserTokenPolicies that are configured in the
     * AccessControl plugin. */
    size_t endpointsSize;
    UA_EndpointDescription *endpoints;

    /* Only allow the following discovery services to be executed on a
     * SecureChannel with SecurityPolicyNone: GetEndpointsRequest,
     * FindServersRequest and FindServersOnNetworkRequest.
     *
     * Only enable this option if there is no endpoint with SecurityPolicy#None
     * in the endpoints list. The SecurityPolicy#None must be present in the
     * securityPolicies list. */
    UA_Boolean securityPolicyNoneDiscoveryOnly;

    /* Allow clients without encryption support to connect with username and password.
     * This requires to transmit the password in plain text over the network which is
     * why this option is disabled by default.
     * Make sure you really need this before enabling plain text passwords. */
    UA_Boolean allowNonePolicyPassword;

    /* Different sets of certificates are trusted for SecureChannel / Session.
     * They correspond to the CertificateGroups "DefaultApplicationGroup" and
     * "DefaultUserTokenGroup" from Part 12.
     *
     * If the client authenticates with an X509IdentityToken (ActivateSession
     * Service), then this certificate is validated with the sessionPKI before
     * forwarding the token to the AccessControl plugin. */
    UA_CertificateGroup secureChannelPKI;
    UA_CertificateGroup sessionPKI;

    /* See the AccessControl Plugin API */
    UA_AccessControl accessControl;

    /* Nodes and Node Lifecycle
     * ~~~~~~~~~~~~~~~~~~~~~~~~
     * See the section for :ref:`node lifecycle handling<node-lifecycle>`. */
    UA_Nodestore *nodestore;
    UA_GlobalNodeLifecycle *nodeLifecycle;

    /* Copy the HasModellingRule reference in instances from the type
     * definition in UA_Server_addObjectNode and UA_Server_addVariableNode.
     *
     * Part 3 - 6.4.4: [...] it is not required that newly created or referenced
     * instances based on InstanceDeclarations have a ModellingRule, however, it
     * is allowed that they have any ModellingRule independent of the
     * ModellingRule of their InstanceDeclaration */
    UA_Boolean modellingRulesOnInstances;

    /* Copy Method declarations and their argument definitions into each Object
     * instance. By default instances reference the Method on the ObjectType. */
    UA_Boolean copyMethodsOnInstances;

    /* Limits
     * ~~~~~~ */
    /* Limits for SecureChannels */
    UA_UInt16 maxSecureChannels; /* 0 => unlimited */
    UA_UInt32 maxSecurityTokenLifetime; /* in ms */

    /* Limits for Sessions */
    UA_UInt16 maxSessions; /* 0 => unlimited */
    UA_Double maxSessionTimeout; /* in ms */

    /* Operation limits */
    UA_UInt32 maxNodesPerRead;
    UA_UInt32 maxNodesPerWrite;
    UA_UInt32 maxNodesPerMethodCall;
    UA_UInt32 maxNodesPerBrowse;
    UA_UInt32 maxNodesPerRegisterNodes;
    UA_UInt32 maxNodesPerTranslateBrowsePathsToNodeIds;
    UA_UInt32 maxNodesPerNodeManagement;
    UA_UInt32 maxMonitoredItemsPerCall;

    /* Limits for Requests */
    UA_UInt32 maxReferencesPerNode;

    /* Reverse Connect
     * ~~~~~~~~~~~~~~~ */
    UA_UInt32 reverseReconnectInterval; /* Default is 15000 ms */

    /* Async Operations
     * ~~~~~~~~~~~~~~~~
     * See the section for :ref:`async operations<async-operations>`. */
    UA_Double asyncOperationTimeout; /* Service requests only, in ms; 0 disables.
                                     * Local requests use their timeout argument. */
    size_t maxAsyncOperationQueueSize; /* Admission limit; 0 => unlimited.
                                       * Canceled operations count until their setter call.
                                       * Not a hard limit on retained memory. */

    /* Optional cancellation notification. See Async Operations for the out
     * pointer, notification timing and completion rules. */
    void (*asyncOperationCancelCallback)(UA_Server *server, const void *out);

#ifdef UA_ENABLE_ENCRYPTION
    /* Limits for TrustList */
    UA_UInt32 maxTrustListSize; /* in bytes, 0 => unlimited */
    UA_UInt32 maxRejectedListSize; /* 0 => unlimited */
#endif

    /* Discovery
     * ~~~~~~~~~ */
    /* Bitmask of the UA_SERVERCAPABILITY_* constants. At startup, the
     * capabilities that are announced are derived from this bitmask and the
     * ApplicationType (Part 12, 7.10.14). */
    UA_UInt64 serverCapabilities;

    /* Enable registration and discovery of other servers through the
     * RegisterServer and FindServers services. */
    UA_Boolean registeredServersEnabled;

    /* Timeout in seconds when to automatically remove a registered server from
     * the list, if it doesn't re-register within the given time frame. A value
     * of 0 disables automatic removal. Default is 60 Minutes (60*60). Must be
     * greater than 10 seconds; expiration is not an exact deadline. Removal
     * based on the semaphore file is independent of this timeout. */
    UA_UInt32 registeredServerCleanupTimeout;

    /* Enable ServerOnNetwork records and the FindServersOnNetwork service.
     * Use an mDNS driver to discover other servers on the network.
     * If registeredServersEnabled is also set, every registered
     * server gets a ServerOnNetwork entry under its mDNS name (the
     * mdnsServerName from RegisterServer2 or else the first ServerName). See
     * announceRegisteredServers for the announcement of these entries. */
    UA_Boolean serversOnNetworkEnabled;

    /* Announce the ServerOnNetwork entries of locally registered servers on the
     * network. The entries are created and returned by FindServersOnNetwork
     * also without this. An attached mDNS driver with the 0:announce parameter
     * announces them. Default is true, as an LDS-ME announces all applications
     * that it knows about (OPC 10000-12, 5.1). */
    UA_Boolean announceRegisteredServers;

    /* Subscriptions
     * ~~~~~~~~~~~~~ */
    UA_Boolean subscriptionsEnabled;
#ifdef UA_ENABLE_SUBSCRIPTIONS
    /* Limits for Subscriptions */
    UA_UInt32 maxSubscriptions; /* 0 => unlimited */
    UA_UInt32 maxSubscriptionsPerSession; /* 0 => unlimited */
    UA_DurationRange publishingIntervalLimits; /* in ms (must not be less than 5) */
    UA_UInt32Range lifeTimeCountLimits;
    UA_UInt32Range keepAliveCountLimits;
    UA_UInt32 maxNotificationsPerPublish;
    UA_Boolean enableRetransmissionQueue;
    UA_UInt32 maxRetransmissionQueueSize; /* 0 -> unlimited size */
# ifdef UA_ENABLE_SUBSCRIPTIONS_EVENTS
    UA_UInt32 maxEventsPerNode; /* 0 -> unlimited size */
# endif

    /* Limits for MonitoredItems */
    UA_UInt32 maxMonitoredItems; /* 0 => unlimited */
    UA_UInt32 maxMonitoredItemsPerSubscription; /* 0 => unlimited */
    UA_DurationRange samplingIntervalLimits; /* in ms (must not be less than 5) */
    UA_UInt32Range queueSizeLimits; /* Negotiated with the client */

    /* Limits for PublishRequests */
    UA_UInt32 maxPublishReqPerSession;

    /* Register MonitoredItem in Userland.
     * Deprecated now. Use the ServerNotificationCallback mechanism with
     * UA_APPLICATIONNOTIFICATIONTYPE_MONITOREDITEM for the same feature.
    void (*monitoredItemRegisterCallback)(UA_Server *server,
                                          const UA_NodeId *sessionId,
                                          void *sessionContext,
                                          const UA_NodeId *nodeId,
                                          void *nodeContext,
                                          UA_UInt32 attibuteId,
                                          UA_Boolean removed);
    */
#endif

    /* PubSub
     * ~~~~~~ */
#ifdef UA_ENABLE_PUBSUB
    UA_Boolean pubsubEnabled;
    UA_PubSubConfiguration pubSubConfig;
#endif

    /* Auditing
     * ~~~~~~~~
     * Drops audit events into the auditNotificationCallback and generates
     * the corresponding Audit Events (if Events are enabled). */
    UA_Boolean auditingEnabled;
#ifdef UA_ENABLE_AUDITING
    UA_Boolean auditWriteUpdateEnabled;  /* Mind the runtime overhead */
    UA_Boolean auditMethodUpdateEnabled; /* Synchronous calls only. Argument values
                                          * are hidden by default. */
#endif

    /* Historical Access
     * ~~~~~~~~~~~~~~~~~ */
    UA_Boolean historizingEnabled;
#ifdef UA_ENABLE_HISTORIZING
    UA_HistoryDatabase historyDatabase;

    UA_Boolean accessHistoryDataCapability;
    UA_UInt32  maxReturnDataValues; /* 0 -> unlimited size */

    UA_Boolean accessHistoryEventsCapability;
    UA_UInt32  maxReturnEventValues; /* 0 -> unlimited size */

    UA_Boolean insertDataCapability;
    UA_Boolean insertEventCapability;
    UA_Boolean insertAnnotationsCapability;

    UA_Boolean replaceDataCapability;
    UA_Boolean replaceEventCapability;

    UA_Boolean updateDataCapability;
    UA_Boolean updateEventCapability;

    UA_Boolean deleteRawCapability;
    UA_Boolean deleteEventCapability;
    UA_Boolean deleteAtTimeDataCapability;
#endif

    /* Certificate Password Callback
     * ~~~~~~~~~~~~~~~~~~~~~~~~~~~~~ */
#ifdef UA_ENABLE_ENCRYPTION
    /* If the private key is in PEM format and password protected, this callback
     * is called during initialization to get the password to decrypt the
     * private key. The memory containing the password is freed by the client
     * after use. The callback should be set early, other parts of the client
     * config setup may depend on it. */
    UA_StatusCode (*privateKeyPasswordCallback)(UA_ServerConfig *sc,
                                                UA_ByteString *password);
#endif

#ifdef UA_ENABLE_RBAC
    /* Initial Role-Permission Presets
     * ~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~
     * Array of initial role-permission presets. Each entry is a set of
     * UA_RolePermission mappings that define which roles get which
     * permissions on nodes that reference this preset.
     *
     * Presets cannot be deleted during runtime and their indices remain stable
     * throughout the server's lifetime. Custom nodestores can rely on these
     * indices when assigning permissions to nodes.
     *
     * Additional role-permission sets can be assigned at runtime through
     * UA_Server_setNodeRolePermissions. */
    size_t rolePermissionPresetsSize;
    UA_RolePermissionSet *rolePermissionPresets;

    /* Initial Role Definitions
     * ~~~~~~~~~~~~~~~~~~~~~~~~
     * Configured roles are **protected**: they cannot be removed at runtime
     * via UA_Server_removeRole.
     *
     * Additional roles can be added at runtime through UA_Server_addRole.
     * Runtime-added roles can be removed via UA_Server_removeRole. */
    size_t rolesSize;
    UA_Role *roles;

    /* If true, nodes without own or namespace-default RolePermissions grant
     * all permissions regardless of roles. Defaults to true for backwards
     * compatibility.
     * WARNING: Disables authorization for unconfigured nodes. */
    UA_Boolean allPermissionsForAnonymous;
#endif
};

void UA_EXPORT
UA_ServerConfig_clear(UA_ServerConfig *config);

UA_DEPRECATED static UA_INLINE void
UA_ServerConfig_clean(UA_ServerConfig *config) {
    UA_ServerConfig_clear(config);
}

/* Adds certificates and Certificate Revocation Lists (CRLs) to a specific
 * certificate group on the server.
 *
 * @param server The server object
 * @param certificateGroupId The NodeId of the certificate group where
 *        certificates will be added
 * @param certificates The certificates to be added
 * @param certificatesSize The number of certificates
 * @param crls The associated CRLs for the certificates, required when adding
 *        issuer certificates
 * @param crlsSize The number of CRLs
 * @param isTrusted Indicates whether the certificates should be added to the
 *        trusted list or the issuer list
 * @param appendCertificates Indicates whether the certificates should be added
 *        to the list or replace the existing list
 * @return ``UA_STATUSCODE_GOOD`` on success, ``UA_STATUSCODE_BADNOTSUPPORTED``
 *         if the certificate group has no TrustList (e.g.
 *         UA_CertificateGroup_AcceptAll) */
UA_StatusCode UA_EXPORT
UA_Server_addCertificates(UA_Server *server,
                          const UA_NodeId certificateGroupId,
                          UA_ByteString *certificates,
                          size_t certificatesSize,
                          UA_ByteString *crls,
                          size_t crlsSize,
                          const UA_Boolean isTrusted,
                          const UA_Boolean appendCertificates);

/* Removes certificates from a specific certificate group on the server. The
 * corresponding CRLs are removed automatically.
 *
 * @param server The server object
 * @param certificateGroupId The NodeId of the certificate group from which
 *        certificates will be removed
 * @param certificates The certificates to be removed
 * @param certificatesSize The number of certificates
 * @param isTrusted Indicates whether the certificates are being removed from
 *        the trusted list or the issuer list
 * @return ``UA_STATUSCODE_GOOD`` on success, ``UA_STATUSCODE_BADNOTSUPPORTED``
 *         if the certificate group has no TrustList (e.g.
 *         UA_CertificateGroup_AcceptAll) */
UA_StatusCode UA_EXPORT
UA_Server_removeCertificates(UA_Server *server,
                             const UA_NodeId certificateGroupId,
                             UA_ByteString *certificates,
                             size_t certificatesSize,
                             const UA_Boolean isTrusted);

/**
 * RBAC API
 * ~~~~~~~~
 */

#ifdef UA_ENABLE_RBAC

/**
 * Node Role-Permission Management
 * ^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^
 * Functions for managing role permissions on individual nodes. */

/* Set role permissions for a node.
 *
 * Assigns the given set of role-permission mappings to the specified node.
 *
 * @param server The server instance
 * @param nodeId The NodeId of the node
 * @param rolePermissionsSize Number of role-permission entries
 * @param rolePermissions Array of role-permission mappings
 * @param recursive If true, also set for all hierarchically referenced
 *        child nodes
 * @param options Reserved for future use (e.g. to restrict the reference
 *        type for recursive traversal). Pass NULL for now.
 * @return UA_STATUSCODE_GOOD on success */
UA_StatusCode UA_EXPORT UA_THREADSAFE
UA_Server_setNodeRolePermissions(UA_Server *server,
                                 const UA_NodeId nodeId,
                                 size_t rolePermissionsSize,
                                 const UA_RolePermission *rolePermissions,
                                 UA_Boolean recursive,
                                 const UA_KeyValueMap *options);

/* Get the role permissions of a node.
 *
 * Returns a copy of the role-permission mappings currently assigned to
 * the node. The output array and its entries are allocated and must be
 * freed by the caller.
 *
 * If the node has no specific role permissions assigned, the output size
 * is set to 0 and the output pointer to NULL.
 *
 * @param server The server instance
 * @param nodeId The NodeId of the node
 * @param rolePermissionsSize Output: number of entries
 * @param rolePermissions Output: deep-copy array of role-permission mappings
 * @return UA_STATUSCODE_GOOD on success */
UA_StatusCode UA_EXPORT UA_THREADSAFE
UA_Server_getNodeRolePermissions(UA_Server *server,
                                 const UA_NodeId nodeId,
                                 size_t *rolePermissionsSize,
                                 UA_RolePermission **rolePermissions);

/* Remove role permissions from a node.
 *
 * Resets the node to have no specific role permissions. Default access
 * control behavior then applies.
 *
 * @param server The server instance
 * @param nodeId The NodeId of the node
 * @param recursive If true, also remove from all hierarchically referenced
 *        child nodes
 * @return UA_STATUSCODE_GOOD on success */
UA_StatusCode UA_EXPORT UA_THREADSAFE
UA_Server_removeNodeRolePermissions(UA_Server *server,
                                    const UA_NodeId nodeId,
                                    UA_Boolean recursive);

/**
 * Role Management
 * ^^^^^^^^^^^^^^^
 * Functions for managing the server's role registry. Roles define which
 * sessions get which access rights. Config-provided roles are protected
 * and cannot be removed at runtime. */

/* Add a role to the server's role registry.
 *
 * The role's BrowseName (roleName) is the primary unique identifier,
 * per OPC UA Part 18 v1.05 §4.2.2 (AddRole: "The BrowseName shall be
 * unique within the RoleSet Object"). A role with the same roleName or
 * roleId must not already exist.
 *
 * If role->roleId is null, the server auto-assigns a random numeric
 * NodeId in namespace 0. To control the namespace or identifier, set
 * role->roleId before calling.
 *
 * @param server The server instance
 * @param role The role definition to add (deep-copied)
 * @param outRoleNodeId Output: the assigned NodeId (deep copy). May be NULL.
 * @return UA_STATUSCODE_GOOD on success,
 *         UA_STATUSCODE_BADALREADYEXISTS if a role with the same
 *         roleName or roleId already exists */
UA_StatusCode UA_EXPORT UA_THREADSAFE
UA_Server_addRole(UA_Server *server, const UA_Role *role,
                  UA_NodeId *outRoleNodeId);

/* Remove a role from the server's role registry.
 *
 * Config-provided (protected) roles cannot be removed.
 *
 * @param server The server instance
 * @param roleName The BrowseName (QualifiedName) of the role to remove
 * @return UA_STATUSCODE_GOOD on success,
 *         UA_STATUSCODE_BADUSERACCESSDENIED if the role is protected,
 *         UA_STATUSCODE_BADNOTFOUND if the role does not exist */
UA_StatusCode UA_EXPORT UA_THREADSAFE
UA_Server_removeRole(UA_Server *server,
                     const UA_QualifiedName roleName);

/* Get a copy of a role by its BrowseName.
 *
 * @param server The server instance
 * @param roleName The BrowseName (QualifiedName) of the role
 * @param outRole Output: deep copy of the role (caller must clear)
 * @return UA_STATUSCODE_GOOD on success,
 *         UA_STATUSCODE_BADNOTFOUND if the role does not exist */
UA_StatusCode UA_EXPORT UA_THREADSAFE
UA_Server_getRole(UA_Server *server,
                  const UA_QualifiedName roleName,
                  UA_Role *outRole);

/* Get a copy of a role by its NodeId.
 *
 * @param server The server instance
 * @param roleId The NodeId of the role
 * @param outRole Output: deep copy of the role (caller must clear)
 * @return UA_STATUSCODE_GOOD on success,
 *         UA_STATUSCODE_BADNOTFOUND if the role does not exist */
UA_StatusCode UA_EXPORT UA_THREADSAFE
UA_Server_getRoleById(UA_Server *server, UA_NodeId roleId,
                      UA_Role *outRole);

/* Get the BrowseNames of all registered roles.
 *
 * @param server The server instance
 * @param rolesSize Output: number of roles
 * @param roleNames Output: array of role BrowseNames (caller must
 *        clear each entry and free the array)
 * @return UA_STATUSCODE_GOOD on success */
UA_StatusCode UA_EXPORT UA_THREADSAFE
UA_Server_getRoles(UA_Server *server, size_t *rolesSize,
                   UA_QualifiedName **roleNames);

/* Update a role in the server's role registry.
 *
 * The existing role is matched by roleId, roleName (QualifiedName) or
 * both. At least one must be set. If both are provided they must
 * identify the same role. Replaces all mutable fields (identityMappingRules,
 * applications, endpoints and their exclude flags) with deep copies
 * from the provided role. The roleId and roleName of the stored role
 * are not changed.
 *
 * Anonymous and AuthenticatedUser are well-known roles defined by the
 * OPC UA specification and cannot be modified.
 *
 * @param server The server instance
 * @param role The role with updated fields
 * @return UA_STATUSCODE_GOOD on success,
 *         UA_STATUSCODE_BADINVALIDARGUMENT if neither roleId nor
 *         roleName is set,
 *         UA_STATUSCODE_BADNOTFOUND if no matching role exists,
 *         UA_STATUSCODE_BADUSERACCESSDENIED if the matched role is
 *         Anonymous or AuthenticatedUser */
UA_StatusCode UA_EXPORT UA_THREADSAFE
UA_Server_updateRole(UA_Server *server, const UA_Role *role);

/**
 * Session Role Management
 * ^^^^^^^^^^^^^^^^^^^^^^^
 * The following examples use the ``0:roles`` attribute described under
 * :ref:`session-attributes`.
 *
 * **Set roles:**
 *
 * .. code-block:: c
 *
 *    UA_NodeId roles[2] = { role1Id, role2Id };
 *    UA_Variant v;
 *    UA_Variant_setArray(&v, roles, 2, &UA_TYPES[UA_TYPES_NODEID]);
 *    UA_Server_setSessionAttribute(server, &sessionId,
 *                                  UA_QUALIFIEDNAME(0, "roles"), &v);
 *
 * **Get roles (deep copy):**
 *
 * .. code-block:: c
 *
 *    UA_Variant out;
 *    UA_Server_getSessionAttributeCopy(server, &sessionId,
 *                                      UA_QUALIFIEDNAME(0, "roles"), &out);
 *    UA_NodeId *roles = (UA_NodeId *)out.data;
 *    size_t count = out.arrayLength;
 *    // ... use roles ...
 *    UA_Variant_clear(&out);
 *
 * **Clear roles:**
 *
 * .. code-block:: c
 *
 *    UA_Server_deleteSessionAttribute(server, &sessionId,
 *                                     UA_QUALIFIEDNAME(0, "roles")); */

/* Convenience: Get role QualifiedNames assigned to a session.
 * Returns a deep copy of the role names. Free the result with
 * UA_Array_delete(roleNames, count, &UA_TYPES[UA_TYPES_QUALIFIEDNAME]).
 *
 * @param server The server instance
 * @param sessionId The session to query
 * @param outSize Output: number of roles
 * @param outRoleNames Output: deep-copy array of QualifiedNames
 * @return UA_STATUSCODE_GOOD on success */
UA_StatusCode UA_EXPORT UA_THREADSAFE
UA_Server_getSessionRoleNames(UA_Server *server, const UA_NodeId sessionId,
                              size_t *outSize, UA_QualifiedName **outRoleNames);

/* Convenience bitmask: all permission bits set */
#define UA_PERMISSIONTYPE_ALL ((UA_PermissionType)0xFFFFFFFF)

/**
 * Per-Role Node Permission Management
 * ^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^
 * Functions that add or remove permissions for a specific role on a node.
 * Unlike setNodeRolePermissions (which replaces the entire set), these
 * functions modify individual role entries within the node's permission
 * configuration. */

/* Add role permissions to a node for a specific role.
 *
 * @param server The server instance
 * @param nodeId The node to modify
 * @param roleId The role to add permissions for
 * @param permissions Permission bitmask to set
 * @param overwriteExisting If true, replace the role's existing permission
 *        bitmask entirely; if false, OR (merge) the new bits into the
 *        existing bitmask
 * @param recursive If true, apply recursively to child nodes
 * @return UA_STATUSCODE_GOOD on success */
UA_StatusCode UA_EXPORT UA_THREADSAFE
UA_Server_addRolePermissions(UA_Server *server, const UA_NodeId nodeId,
                             const UA_NodeId roleId,
                             UA_PermissionType permissions,
                             UA_Boolean overwriteExisting,
                             UA_Boolean recursive);

/* Remove role permissions from a node for a specific role.
 *
 * @param server The server instance
 * @param nodeId The node to modify
 * @param roleId The role to remove permissions for
 * @param permissions Permission bitmask to clear
 * @param recursive If true, apply recursively to child nodes
 * @return UA_STATUSCODE_GOOD on success */
UA_StatusCode UA_EXPORT UA_THREADSAFE
UA_Server_removeRolePermissions(UA_Server *server, const UA_NodeId nodeId,
                                const UA_NodeId roleId,
                                UA_PermissionType permissions,
                                UA_Boolean recursive);

/**
 * Namespace Default Role Permissions
 * ~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~
 * Per OPC UA Part 5: if a node has no explicit RolePermissions,
 * the DefaultRolePermissions from the NamespaceMetadata apply.
 *
 * Permission resolution order:
 *  1. Explicit node RolePermissions (set via addRolePermissions)
 *  2. Namespace default RolePermissions (set via this API) */

/* Set default role permissions for a namespace.
 * Overwrites any previously set defaults for the given namespace.
 *
 * @param server The server instance
 * @param namespaceIndex The namespace index
 * @param entriesSize Number of role-permission entries
 * @param entries Array of role-permission entries (deep-copied)
 * @return UA_STATUSCODE_GOOD on success */
UA_StatusCode UA_EXPORT UA_THREADSAFE
UA_Server_setNamespaceDefaultRolePermissions(UA_Server *server,
                                             UA_UInt16 namespaceIndex,
                                             size_t entriesSize,
                                             const UA_RolePermission *entries);

/* Get default role permissions for a namespace.
 * Returns a deep copy. The caller must free each entry's roleId
 * with UA_NodeId_clear and the array with UA_free.
 *
 * @param server The server instance
 * @param namespaceIndex The namespace index
 * @param entriesSize Output: number of entries
 * @param entries Output: deep-copied array (caller must free)
 * @return UA_STATUSCODE_GOOD on success */
UA_StatusCode UA_EXPORT UA_THREADSAFE
UA_Server_getNamespaceDefaultRolePermissions(UA_Server *server,
                                             UA_UInt16 namespaceIndex,
                                             size_t *entriesSize,
                                             UA_RolePermission **entries);

#endif /* UA_ENABLE_RBAC */

/**
 * .. _server-json-config:
 *
 * Configuration from File
 * -----------------------
 *
 * The server can be configured from JSON5-formatted content stored in a
 * ``UA_ByteString``.
 *
 * The example files ``examples/json_config/server_json_config.json5`` and
 * ``examples/server_json_config.c`` document the intended workflow and the
 * currently supported keys. They cover the common runtime limits as well as
 * optional blocks for discovery, subscriptions, historizing, PubSub and
 * security policy configuration. TCP is enabled by default. WebSockets and
 * OPC UA services over HTTPS are disabled by default. When ``UA_ENABLE_LWS``
 * is compiled in, configure them with ``webSocketEnabled`` / ``webSocket`` and
 * ``httpEnabled`` / ``http`` respectively.
 *
 * The optional ``serverProfileArray`` property is an array of profile URI
 * strings. It defaults to an empty list; ``[]`` clears any preceding declaration.
 *
 * The following functions require JSON encoding support
 * (``UA_ENABLE_JSON_ENCODING``). */

#ifdef UA_ENABLE_JSON_ENCODING

/* Loads the server configuration from a Json5 file into the server.
 *
 * @param jsonConfig The configuration in json5 format.
 */
UA_EXPORT UA_Server *
UA_Server_newFromFile(const UA_ByteString jsonConfig);

/* Loads a server configuration from a file.  The passed server configuration
 * is cleared.  Memory will be allocated for fields in config.
 *
 * @param config The server configuration.
 * @param jsonConfig The configuration in json5 format.
 */
UA_EXPORT UA_StatusCode
UA_ServerConfig_loadFromFile(UA_ServerConfig *config, const UA_ByteString jsonConfig);

#endif /* UA_ENABLE_JSON_ENCODING */

_UA_END_DECLS

#ifdef UA_ENABLE_PUBSUB
#include <open62541/server_pubsub.h>
#endif

#endif /* UA_SERVER_H_ */
