/* This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/.
 *
 *    Copyright 2019 (c) Fraunhofer IOSB (Author: Klaus Schick)
 *    Copyright 2014-2018 (c) Fraunhofer IOSB (Author: Julius Pfrommer)
 *    Copyright 2014, 2017 (c) Florian Palm
 *    Copyright 2015-2016 (c) Sten Grüner
 *    Copyright 2015 (c) Chris Iatrou
 *    Copyright 2015-2016 (c) Oleksiy Vasylyev
 *    Copyright 2016-2017 (c) Stefan Profanter, fortiss GmbH
 *    Copyright 2017 (c) Julian Grothoff
 *    Copyright 2019 (c) Kalycito Infotech Private Limited
 *    Copyright 2019 (c) HMS Industrial Networks AB (Author: Jonas Green)
 *    Copyright 2021-2025 (c) Fraunhofer IOSB (Author: Andreas Ebner)
 *    Copyright 2022 (c) Christian von Arnim, ISW University of Stuttgart (for VDW and umati)
 *    Copyright 2026 (c) o6 Automation GmbH (Author: Julius Pfrommer)
 */

#ifndef UA_SERVER_INTERNAL_H_
#define UA_SERVER_INTERNAL_H_

#define UA_INTERNAL
#include <open62541/server.h>
#include <open62541/plugin/nodestore.h>

#include "ua_session.h"
#include "ua_services.h"
#include "ua_server_async.h"
#include "../util/ua_util_internal.h"
#include "ziptree.h"

_UA_BEGIN_DECLS

#ifdef UA_ENABLE_SUBSCRIPTIONS
#include "ua_subscription.h"

typedef struct {
    UA_MonitoredItem monitoredItem;
    void *context;
    union {
        UA_Server_DataChangeNotificationCallback dataChangeCallback;
#ifdef UA_ENABLE_SUBSCRIPTIONS_EVENTS
        UA_Server_EventNotificationCallback eventCallback;
#endif
    } callback;

    /* For Event-MonitoredItems only. The value fields are overwritten before
     * each callback. They can contain stray pointers between callbacks. So
     * don't clean up the value fields. */
    UA_KeyValueMap eventFields;
} UA_LocalMonitoredItem;

#endif /* !UA_ENABLE_SUBSCRIPTIONS */

/********************/
/* Server Structure */
/********************/

#ifdef UA_ENABLE_RBAC

/* Internal role-permission entry with reference counting.
 * Multiple nodes can share the same entry via the permissionIndex stored
 * in the node head. Entries originating from the server configuration
 * presets have refCount set to UA_ROLEPERMISSIONS_REFCOUNT_PROTECTED to
 * prevent deletion during server runtime. */
typedef struct {
    size_t rolePermissionsSize;
    UA_RolePermission *rolePermissions;
    size_t refCount;
} UA_RolePermissionEntry;

/* Namespace metadata for default role permissions.
 * Per OPC UA Part 5: If a node has no explicit RolePermissions,
 * the DefaultRolePermissions from the namespace's NamespaceMetadata apply. */
typedef struct {
    size_t entriesSize;
    UA_RolePermission *entries;
} UA_NamespaceMetadata;

/* Internal RBAC lifecycle */
UA_StatusCode UA_Server_initRBAC(UA_Server *server);
void UA_Server_cleanupRBAC(UA_Server *server);

/* Initialize RBAC information model (NS0 role representations and methods) */
UA_StatusCode initNS0RBAC(UA_Server *server);

#endif /* UA_ENABLE_RBAC */


typedef struct RegisteredServerRecord {
    LIST_ENTRY(RegisteredServerRecord) pointers;
    UA_RegisteredServer registeredServer;
    /* Name of the ServerOnNetwork entry of the registration. That is the
     * mdnsServerName from RegisterServer2 or else the first ServerName. Stored
     * to remove the entry without the original request. */
    UA_String mdnsServerName;
    /* The announce flag of the ServerOnNetwork entry when it was last added
     * or updated */
    UA_Boolean announce;
    UA_DateTime lastSeen;
} RegisteredServerRecord;


typedef struct session_list_entry {
    UA_DelayedCallback cleanupCallback;
    UA_Boolean cleanupAfterPop;
    UA_Boolean notifyingCreation;
    LIST_ENTRY(session_list_entry) pointers;
    ZIP_ENTRY(session_list_entry) idTreeEntry;
    ZIP_ENTRY(session_list_entry) tokenTreeEntry;
    UA_Session session;
} session_list_entry;

ZIP_HEAD(UA_SessionIdTree, session_list_entry);
ZIP_HEAD(UA_SessionTokenTree, session_list_entry);

#ifdef UA_ENABLE_SUBSCRIPTIONS_EVENTS

/* Internal accumulator marker. Reserved ModelChange verb bits must never be
 * serialized; finalization demultiplexes and removes this bit first. */
#define UA_CHANGESTRUCTUREVERBMASK_SEMANTIC_INTERNAL ((UA_Byte)0x80u)

/* Changes accumulated for one logical operation or service request. */
typedef struct {
    UA_ModelChangeStructureDataType change;
    UA_NodeId nodeVersionId;
    UA_Int64 nodeVersion;
} UA_ChangeEntry;

typedef struct {
    size_t changesSize;
    size_t changesCapacity;
    UA_ChangeEntry *changes;
} UA_ModelChangeAccumulator;

#endif

/* Transport metadata for the request being dispatched. Local calls start with
 * an empty context. A nested request saves and restores the entire context. */
typedef struct {
    const UA_RequestHeader *header;
    UA_SecureChannel *channel;
    UA_UInt64 responseToken;
    UA_UInt32 uacpRequestId;
} UA_RequestContext;

/* Driver slots remain valid through detach while nodes still refer to them. */
typedef struct {
    const void *owner;
    size_t uses; /* Registration, live nodes and in-progress operations */
    UA_Boolean registered;
} UA_NodeOwnerSlot;

#ifndef UA_MAX_NODE_OWNERS
# define UA_MAX_NODE_OWNERS 64
#endif
#if UA_MAX_NODE_OWNERS < 2 || UA_MAX_NODE_OWNERS > 256
# error UA_MAX_NODE_OWNERS must be between 2 and 256
#endif
#define UA_NODEOWNER_SERVER      0
#define UA_NODEOWNER_APPLICATION 1
#define UA_NODEOWNER_FIRSTDRIVER 2

struct UA_Server {
    /* Config */
    UA_ServerConfig config;

    /* Runtime state */
    UA_DateTime startTime;
    UA_DateTime endTime; /* Zeroed out. If a time is set, then the server shuts
                          * down once the time has been reached */

    UA_LifecycleState state;
    UA_UInt64 houseKeepingCallbackId;

    /* ServerCapabilities derived from the config during startup */
    UA_UInt64 serverCapabilities;

    /* List of registered drivers. The internally created drivers furthermore
     * have direct pointers for fast access below. */
    UA_Driver *drivers; /* linked-list of all SC */
    UA_Driver *binaryDriver;
    UA_Driver *webSocketDriver;
    UA_Driver *httpDriver;
    UA_Driver *reverseBinaryDriver;
    UA_Driver *discoveryDriver;
    UA_Driver *pubSubDriver;

    UA_AsyncManager asyncManager;

    /* Custom datatypes that are internally created and cleaned up at the end of
     * the server lifecycle. The next->pointer points to the server config. So
     * we can use customTypes_internal as the universal entry. */
    UA_DataTypeArray *customTypes_internal;
    size_t customTypes_internalSize;

    /* Node ownership. Internal scopes save the previous index locally. */
#define UA_NODEOWNERSTACK_MAX 16
    UA_NodeOwnerSlot nodeOwners[UA_MAX_NODE_OWNERS];
    UA_Byte currentOwner;
    UA_Byte ownerStack[UA_NODEOWNERSTACK_MAX];
    UA_Byte ownerStackDepth;
    UA_Byte ownerPopLimit;

    /* Session Management */
    LIST_HEAD(session_list, session_list_entry) sessions; /* Live sessions, newest first */
    struct UA_SessionIdTree sessionsById;
    struct UA_SessionTokenTree sessionsByToken;
    UA_UInt32 sessionCount;
    UA_UInt32 activeSessionCount;
    UA_UInt32 sessionCleanupPending;

    /* Session for local access to the services for upkeep and the C API. Comes
     * equipped with all possible access rights (Session Id: 1). */
    UA_Session adminSession;
    UA_Session nullSession; /* Unregistered, never activated, with a null NodeId */

#define UA_SESSIONSTACK_MAX 16
    /* Slot zero holds admin. The last slot is reserved for notification callbacks. */
    UA_Session *sessionStack[UA_SESSIONSTACK_MAX + 2];
    UA_Byte sessionStackDepth;
    /* First depth public pop can remove. Zero is the unscoped base.
     * Each push saves the enclosing limit for restoration on pop. */
    UA_Byte sessionPopLimit;
    UA_Byte savedPopLimits[UA_SESSIONSTACK_MAX];

    UA_RequestContext currentRequest;

    /* All server-side SecureChannels. Direct transports remain outside the
     * hard UASC token lifecycle and statistics. */
    TAILQ_HEAD(, UA_SecureChannel) channels;
    UA_UInt32 nextChannelId;
    UA_UInt32 lastTokenId;

    /* Namespaces */
    size_t namespacesSize;
    UA_String *namespaces;

    /* For bootstrapping, omit some consistency checks, creating a reference to
     * the parent and member instantiation */
    UA_Boolean bootstrapNS0;

    /* The ServerProfileArray node holds a declaration from the config */
    UA_Boolean serverProfileArrayDeclared;

    /* Current depth while recursively instantiating node children */
    size_t nodeInstantiationDepth;

    /* Subscriptions */
#ifdef UA_ENABLE_SUBSCRIPTIONS
    /* The admin session is initialized with a special subscription. This
     * subscription generates delayed callbacks with notifications for local
     * processing. */
    UA_Subscription *adminSubscription;

    size_t subscriptionsSize;  /* Number of active subscriptions */
    size_t monitoredItemsSize; /* Number of active monitored items */
    LIST_HEAD(, UA_Subscription) subscriptions; /* All subscriptions in the
                                                 * server. They may be detached
                                                 * from a session. */
    UA_UInt32 lastSubscriptionId; /* To generate unique SubscriptionIds */

#endif

#ifdef UA_ENABLE_SUBSCRIPTIONS_EVENTS
    /* Generates server-wide NodeVersion values. The representation in the
     * AddressSpace is the decimal String form of this counter. */
    UA_Int64 nodeVersionCounter;

    /* Model changes are accumulated across reentrant calls and finalized when
     * the outermost operation returns. */
    size_t modelChangeSuppressionDepth;
    size_t modelChangeDepth;
    UA_ModelChangeAccumulator modelChanges;
#endif

#if UA_MULTITHREADING >= 100
    UA_Lock serviceMutex;
#endif

    /* If we emit audit events for every write, we need to prevent recursions.
     * For the write-audit-event we first need to read the old value. This in
     * turn might trigger another write if a beforeRead-callback is attached to
     * the variable. */
    UA_Boolean preventAuditEventRecursion;

    /* Statistics */
    UA_SecureChannelStatistics secureChannelStatistics;
    UA_ServerDiagnosticsSummaryDataType serverDiagnosticsSummary;

#ifdef UA_ENABLE_RBAC
    /* Internal role-permission configurations. Nodes reference entries
     * in this array via their permissionIndex field. Entries from the
     * initial config presets have refCount set to
     * UA_ROLEPERMISSIONS_REFCOUNT_PROTECTED and are never deleted. */
    size_t rolePermissionsSize;
    UA_RolePermissionEntry *rolePermissions;

    /* Internal role registry. Roles from the config are marked as
     * protected and cannot be removed at runtime. */
    size_t rolesSize;
    UA_Role *roles;
    UA_Boolean *rolesProtected; /* Parallel array: true for config roles */

    /* Namespace metadata: default role permissions per namespace */
    size_t namespaceMetadataSize;
    UA_NamespaceMetadata *namespaceMetadata;
#endif

    /* Registered Servers */
    LIST_HEAD(, RegisteredServerRecord) registeredServers;
    size_t registeredServersSize;
    size_t maxRegisteredServers;

    /* Servers On Network
     * TODO: Use a TAILQ for easier updates */
    UA_UInt32 serversOnNetworkRecordCounter;
    UA_DateTime lastCounterResetTime;
    size_t serversOnNetworkSize;
    UA_ServerOnNetwork *serversOnNetwork;
};

/* In case the configuration was updated. Make the ->next pointer in the
 * internal customTypes point into the configuration. */
const UA_DataTypeArray *
serverCustomTypes(UA_Server *server);

/* Exact lookup followed by simple-alias resolution. Takes the service lock
 * internally. Unregistered structured types and cyclic hierarchies fail. */
const UA_DataType *
resolveDataTypeRepresentation(UA_Server *server, const UA_NodeId *typeId);

/* Add a DiscoveryUrl if it is not already configured. Returns true only if
 * this call added the URL, so temporary transports can remove what they own. */
UA_Boolean
addServerDiscoveryUrl(UA_Server *server, const UA_String *url);

void
removeServerDiscoveryUrl(UA_Server *server, const UA_String *url);

/* Re-derive server->serverCapabilities from the configured bitmask and the
 * ApplicationType. This validates and normalizes the configuration. */
void
setupServerCapabilities(UA_Server *server);

/* Returns the bit of the capability identifier. Zero if it is unknown. */
UA_UInt64
getServerCapability(const UA_String *identifier);

/* Writes the identifiers of the capabilities in the bitmask to out and returns
 * their number. The strings point to static memory. */
#define UA_SERVERCAPABILITIES_MAX 64
size_t
getServerCapabilityIdentifiers(UA_UInt64 capabilities,
                               UA_String out[UA_SERVERCAPABILITIES_MAX]);

/* Whether the URL uses opc.http or opc.https. */
UA_Boolean
getHttpUrlSecurity(const UA_String *url, UA_Boolean *secure);

UA_ConnectionManager *
findConnectionManager(UA_EventLoop *eventLoop, const UA_String *protocol);

/***********************/
/* References Handling */
/***********************/

enum ZIP_CMP
cmpRefTargetId(const void *a, const void *b);

enum ZIP_CMP
cmpRefTargetName(const void *a, const void *b);

/* Static inline methods for tree handling */
typedef ZIP_HEAD(UA_ReferenceIdTree, UA_ReferenceTargetTreeElem) UA_ReferenceIdTree;
ZIP_FUNCTIONS(UA_ReferenceIdTree, UA_ReferenceTargetTreeElem, idTreeEntry,
              UA_ReferenceTargetTreeElem, target, cmpRefTargetId)

typedef ZIP_HEAD(UA_ReferenceNameTree, UA_ReferenceTargetTreeElem) UA_ReferenceNameTree;
ZIP_FUNCTIONS(UA_ReferenceNameTree, UA_ReferenceTargetTreeElem, nameTreeEntry,
              UA_ReferenceTarget, target, cmpRefTargetName)

/**************************/
/* SecureChannel Handling */
/**************************/

/* Validate the certificate using the CertificateGroup and generate the
 * appropriate audit events if the validation fails. If the session is non-NULL,
 * then it gets used for logging. The ApplicationDescription can also be NULL.
 * Then the ApplicationUri doesn't get checked against the certificate. */
UA_StatusCode
validateCertificate(UA_Server *server, UA_CertificateGroup *cg,
                    const UA_SecurityPolicy *securityPolicy,
                    UA_SecureChannel *channel, UA_Session *session,
                    const char *logPrefix,
                    const UA_ApplicationDescription *ad,
                    const UA_ByteString certificate);

void
serverNetworkCallback(UA_ConnectionManager *cm, uintptr_t connectionId,
                      void *application, void **connectionContext,
                      UA_ConnectionState state,
                      const UA_KeyValueMap *params,
                      UA_ByteString msg);

UA_StatusCode
sendServiceFault(UA_Server *server, UA_SecureChannel *channel,
                 UA_UInt64 responseToken, UA_UInt32 requestHandle,
                 UA_StatusCode statusCode);

/* Validate the remote certificate received in the OPN message and create the
 * SecureChannel context. This is needed before OPN is decrypted. */
UA_StatusCode
processOPN_AsymHeader(void *application, UA_SecureChannel *channel,
                      const UA_AsymmetricAlgorithmSecurityHeader *asymHeader);

/* Gets the a pointer to the context of a security policy supported by the
 * server matched by the security policy uri. */
UA_SecurityPolicy *
getSecurityPolicyByUri(const UA_Server *server,
                       const UA_String *securityPolicyUri);

/* Get only the #None or #Basic256Sha256 postfix of a SecurityPolicyUri */
UA_String
securityPolicyUriPostfix(const UA_String uri);

UA_SecurityPolicy *
getSecurityPolicyByPostfix(const UA_Server *server,
                           const UA_String uriPostfix);

void
notifySecureChannel(UA_Server *server, UA_SecureChannel *channel,
                    UA_ApplicationNotificationType type);

/* The built-in, read-only ns0 SecureChannel attribute keys -- the same
 * background information sent with the notifySecureChannel payload. Used to
 * restrict ns0 attribute keys to this predefined set (plus the one writable
 * "maxMessageSize") in UA_Server_{get,set,delete}SecureChannelAttribute. */
#define UA_SECURECHANNEL_BUILTIN_ATTRIBUTES_SIZE 16
extern const UA_QualifiedName
    UA_SecureChannel_builtinAttributeKeys[UA_SECURECHANNEL_BUILTIN_ATTRIBUTES_SIZE];

/* Computes the current value of one built-in attribute directly from the
 * live channel state -- nothing is cached in channel->attributes. Returns
 * false if key does not match one of UA_SecureChannel_builtinAttributeKeys.
 * *out may shallow-reference a stable channel member, or (for values that
 * need a conversion or a default, e.g. connection-id) channel-owned scratch
 * storage in channel->builtinAttributeScratch -- valid for as long as the
 * channel is, but overwritten by the next call for that same key on this
 * channel. */
UA_Boolean
UA_SecureChannel_getBuiltinAttribute(UA_SecureChannel *channel,
                                     const UA_QualifiedName *key,
                                     UA_Variant *out);

/********************/
/* Session Handling */
/********************/

UA_StatusCode
getNamespaceByName(UA_Server *server, const UA_String namespaceUri,
                   UA_UInt16 *foundIndex);

UA_StatusCode
getNamespaceByIndex(UA_Server *server, const UA_UInt16 namespaceIndex,
                    UA_String *foundUri);

UA_StatusCode
getBoundSession(UA_Server *server, const UA_SecureChannel *channel,
                const UA_NodeId *token, UA_Session **session);

UA_StatusCode
UA_Session_create(UA_Server *server, UA_SecureChannel *channel,
                  const UA_CreateSessionRequest *request,
                  UA_Session **session);

void
UA_Session_remove(UA_Server *server, UA_Session *session,
                  UA_ShutdownReason shutdownReason);

void
cleanupSessions(UA_Server *server, UA_DateTime nowMonotonic);

/* Registered sessions, without timeout or channel-binding checks. */
UA_Session *
findSessionById(UA_Server *server, const UA_NodeId *sessionId);

UA_Session *
findSessionByToken(UA_Server *server, const UA_NodeId *token);

/* Update a network session and its token index together under the server lock. */
UA_StatusCode
replaceSessionAuthenticationToken(UA_Server *server, UA_Session *session,
                                  const UA_NodeId *token);

/* Return the current session if it is registered (or admin) and still live. */
UA_Session *
currentSessionIfLive(UA_Server *server);

/* Apply the session timeout as well. */
UA_Session *
getSessionById(UA_Server *server, const UA_NodeId *sessionId);

UA_Session *
getSessionByToken(UA_Server *server, const UA_NodeId *token);

/* Session management in the public C API accepts NULL for the admin session. */
static UA_INLINE UA_Session *
getSessionByIdOrAdmin(UA_Server *server, const UA_NodeId *sessionId) {
    return sessionId ? getSessionById(server, sessionId) : &server->adminSession;
}

/*****************/
/* Node Handling */
/*****************/

/* Calls the callback with the node retrieved from the nodestore on top of the
 * stack. Either a copy or the original node for in-situ editing. Depends on
 * multithreading and the nodestore.*/
typedef UA_StatusCode (*UA_EditNodeCallback)(UA_Node *node, void *data);
UA_StatusCode
editNode(UA_Server *server, const UA_NodeId *nodeId,
         UA_UInt32 attributeMask, UA_ReferenceTypeSet references,
         UA_BrowseDirection referenceDirections,
         UA_EditNodeCallback callback, void *data);

/* Visit stored and then nodestore-provided references. A non-NULL callback
 * result stops iteration. Targets are borrowed only during the callback.
 * A name hash selects candidates, callers still verify the QualifiedName.
 * Access checks are the responsibility of the calling service. */
UA_StatusCode
iterateReferences(UA_Server *server, const UA_NodeHead *head,
                  const UA_ReferenceTypeSet *types, UA_BrowseDirection direction,
                  const UA_UInt32 *nameHash,
                  UA_NodeReferenceKind_iterateCallback callback, void *context);

/* Visit borrowed chunks of one type and direction. Return true to stop. */
typedef UA_Boolean (*ReferenceChunkCallback)(void *context, UA_NodeReferenceKind *kind);

UA_StatusCode
iterateAdditionalReferences(UA_Nodestore *ns, const UA_NodeId *id,
                            const UA_ReferenceTypeSet *types, UA_BrowseDirection direction,
                            ReferenceChunkCallback callback, void *context);

/* Search a borrowed parent. If the matching child is already held, return
 * it unchanged. Release any other result with UA_NODESTORE_RELEASE. */
UA_StatusCode
resolveKnownChild(UA_Server *server, const UA_Node *parent, const UA_Node *child,
                  UA_Byte refType, const UA_Node **result);

/* Search for a child with a given BrowseName. Returns the first match. Does
 * not touch outChildNodeId if no child is found. */
UA_StatusCode
findChildByBrowsename(UA_Server *server, const UA_NodeId parentId,
                      UA_NodeClass nodeClassMask,
                      UA_Byte refType,
                      const UA_QualifiedName *browseName,
                      UA_NodeId *outChildNodeId);

/*********************/
/* Utility Functions */
/*********************/

#ifdef UA_ENABLE_AUDITING
void
auditOpenSecureChannelEvent(UA_Server *server, UA_SecureChannel *channel,
                            const UA_OpenSecureChannelRequest *req,
                            const UA_OpenSecureChannelResponse *resp);

void
auditCloseSecureChannelEvent(UA_Server *server, UA_SecureChannel *channel);

void
auditCreateSessionEvent(UA_Server *server, UA_SecureChannel *channel,
                        UA_Session *session, const UA_CreateSessionRequest *req,
                        const UA_CreateSessionResponse *resp);

void
auditActivateSessionEvent(UA_Server *server, UA_SecureChannel *channel, UA_Session *session,
                          const UA_ActivateSessionRequest *req,
                          const UA_ActivateSessionResponse *resp);

void
auditCloseSessionEvent(UA_Server *server, UA_Session *session);

void
auditCancelEvent(UA_Server *server, UA_SecureChannel *channel, UA_Session *session,
                 UA_Boolean status, UA_StatusCode statusCodeId, UA_UInt32 requestHandle);

void
auditCertificateEvent(UA_Server *server, UA_ApplicationNotificationType type,
                      UA_SecureChannel *channel, UA_Session *session,
                      const char *serviceName, UA_StatusCode statusCodeId,
                      UA_ByteString certificate, UA_String message);

void
auditCertificateDataMismatchEvent(UA_Server *server,
                                  UA_SecureChannel *channel, UA_Session *session,
                                  const char *serviceName, UA_StatusCode statusCodeId,
                                  UA_ByteString certificate, UA_String invalidUri);

void
auditAddNodesEvent(UA_Server *server, UA_SecureChannel *channel, UA_Session *session,
                   UA_Boolean status, size_t itemsSize, UA_AddNodesItem *items);

void
auditDeleteNodesEvent(UA_Server *server, UA_SecureChannel *channel, UA_Session *session,
                      UA_Boolean status, size_t itemsSize, UA_DeleteNodesItem *items);

void
auditAddReferencesEvent(UA_Server *server, UA_SecureChannel *channel, UA_Session *session,
                        UA_Boolean status, size_t itemsSize, UA_AddReferencesItem *items);

void
auditDeleteReferencesEvent(UA_Server *server, UA_SecureChannel *channel, UA_Session *session,
                           UA_Boolean status, size_t itemsSize, UA_DeleteReferencesItem *items);

void
auditWriteUpdateEvent(UA_Server *server, UA_SecureChannel *channel, UA_Session *session,
                      UA_Boolean status, const UA_NodeId *sourceNode,
                      UA_UInt32 attributeId, const UA_String indexRange,
                      const UA_Variant *newValue, const UA_Variant *oldValue);

void
auditMethodUpdateEvent(UA_Server *server, UA_SecureChannel *channel, UA_Session *session,
                       UA_Boolean status, const UA_NodeId *sourceNode,
                       const UA_NodeId *methodNode, UA_StatusCode statusCodeId,
                       size_t inputsSize, const UA_Variant *inputs,
                       size_t outputsSize, const UA_Variant *outputs);
#endif

void setServerLifecycleState(UA_Server *server, UA_LifecycleState state);

void
notifyApplication(UA_Server *server, UA_ApplicationNotificationType type,
                  const UA_KeyValueMap payload);

void setupNs1Uri(UA_Server *server);
UA_UInt16 addNamespace(UA_Server *server, const UA_String name);

UA_StatusCode
getNodeTypeId(UA_Server *server, const UA_NodeHead *head, UA_NodeId *outTypeId);

UA_StatusCode
hasSubTypeOrInstances(UA_Server *server, const UA_NodeHead *head, UA_Boolean *found);

UA_StatusCode
hasReferenceOfKind(UA_Server *server, const UA_NodeHead *head, UA_Byte index,
                   UA_BrowseDirection direction, UA_Boolean *found);

/* Return the NodeVersion Property of the node. HasProperty subtypes are
 * included. The returned NodeId is a deep copy and has to be cleared by the
 * caller. */
UA_StatusCode
getNodeVersionProperty(UA_Server *server, const UA_NodeHead *head,
                       const UA_ReferenceTypeSet *propertyRefs, UA_NodeId *outPropertyId);

#ifdef UA_ENABLE_SUBSCRIPTIONS_EVENTS

void
UA_ModelChangeAccumulator_init(UA_ModelChangeAccumulator *acc);

void
UA_ModelChangeAccumulator_clear(UA_ModelChangeAccumulator *acc);

UA_StatusCode UA_INTERNAL_FUNC_ATTR_WARN_UNUSED_RESULT
UA_ModelChangeAccumulator_record(UA_Server *server,
                                 UA_ModelChangeAccumulator *acc,
                                 const UA_NodeId *affected,
                                 UA_Byte verb);

/* Emit one GeneralModelChangeEvent for the accumulated changes and clear the
 * accumulator. Requires the service mutex. An empty accumulator is simply
 * cleared and does not emit an Event. */
void
UA_ModelChangeAccumulator_finalize(UA_Server *server,
                                   UA_ModelChangeAccumulator *acc);

void beginModelChange(UA_Server *server);
void endModelChange(UA_Server *server);
void recordModelChangeEvent(UA_Server *server, const UA_NodeId *affected,
                            UA_Byte verb);
void recordSemanticPropertyChange(UA_Server *server,
                                  const UA_NodeHead *property);

#endif /* UA_ENABLE_SUBSCRIPTIONS_EVENTS */

#ifndef UA_ENABLE_SUBSCRIPTIONS_EVENTS
static UA_INLINE void beginModelChange(UA_Server *server) { (void)server; }
static UA_INLINE void endModelChange(UA_Server *server) { (void)server; }
static UA_INLINE void
recordModelChangeEvent(UA_Server *server, const UA_NodeId *affected, UA_Byte verb) {
    (void)server;
    (void)affected;
    (void)verb;
}
static UA_INLINE void
recordSemanticPropertyChange(UA_Server *server, const UA_NodeHead *property) {
    (void)server;
    (void)property;
}
#endif

/* Recursively searches "upwards" in the tree following specific reference types */
UA_Boolean
isNodeInTree(UA_Server *server, const UA_NodeId *leafNode,
             const UA_NodeId *nodeToFind, const UA_ReferenceTypeSet *relevantRefs);

/* Convenience function with just a single ReferenceTypeIndex */
UA_Boolean
isNodeInTree_singleRef(UA_Server *server, const UA_NodeId *leafNode,
                       const UA_NodeId *nodeToFind, const UA_Byte relevantRefTypeIndex);

/* Returns an array with the hierarchy of nodes. The start nodes can be returned
 * as well. The returned array starts at the leaf and continues "upwards" or
 * "downwards". Duplicate entries are removed. */
UA_BrowseResult
browse(UA_Server *server, UA_UInt32 maxReferences, const UA_BrowseDescription *bd);

UA_StatusCode
browseRecursiveInternal(UA_Server *server, UA_Boolean checkAccess,
                        size_t startNodesSize, const UA_NodeId *startNodes,
                        UA_BrowseDirection browseDirection, const UA_ReferenceTypeSet *refTypes,
                        UA_UInt32 nodeClassMask, UA_Boolean includeStartNodes,
                        size_t *resultsSize, UA_ExpandedNodeId **results);

UA_StatusCode
browseRecursive(UA_Server *server, size_t startNodesSize, const UA_NodeId *startNodes,
                UA_BrowseDirection browseDirection, const UA_ReferenceTypeSet *refTypes,
                UA_UInt32 nodeClassMask, UA_Boolean includeStartNodes,
                size_t *resultsSize, UA_ExpandedNodeId **results);

/* Get the bitfield indices of a ReferenceType and possibly its subtypes.
 * refType must point to a ReferenceTypeNode. */
UA_StatusCode
referenceTypeIndices(UA_Server *server, const UA_NodeId *refType,
                     UA_ReferenceTypeSet *indices, UA_Boolean includeSubtypes);

/* Returns the recursive type hierarchy for an Object/ObjectType or
 * Variable/VariableType. Does not return interfaces. */
UA_StatusCode
getTypeAndInterfaceHierarchy(UA_Server *server, const UA_NodeId *leafNode,
                             UA_Boolean includeLeaf, UA_NodeId **typeHierarchy,
                             size_t *typeHierarchySize);

/* Returns the recursive interface hierarchy of the node */
UA_StatusCode
getAllInterfaces(UA_Server *server, const UA_NodeId *objectNode,
                 UA_NodeId **interfaceNodes, size_t *interfaceNodesSize);

/* Returns the first "HasTypeDefinition" or "HasSubtype" reference to the
 * (parent) type. Some types have very many instances. If the type is created
 * ad-hoc by the Nodestore, the attributeMask and reference characterization can
 * be used to return only relevant attributes/references. A missing type is
 * GOOD with *type == NULL. Release a returned type via the nodestore. */
UA_StatusCode
getNodeType(UA_Server *server, const UA_NodeHead *nodeHead,
            UA_UInt32 attributeMask, UA_ReferenceTypeSet references,
            UA_BrowseDirection referenceDirections, const UA_Node **type);

/* Returns whether the response is done (async call or not) */
UA_Boolean
processRequest(UA_Server *server, UA_SecureChannel *channel,
               UA_UInt64 responseToken, UA_ServiceDescription *sd,
               const UA_Request *request, UA_Response *response);

/* Initialize and process an already decoded service request. The caller owns
 * the response storage, may amend a synchronous response, and is responsible
 * for sending and clearing it. The server must be locked. */
UA_Boolean
processDecodedServiceRequest(UA_Server *server, UA_SecureChannel *channel,
                             UA_UInt64 responseToken,
                             UA_ServiceDescription *sd,
                             const UA_Request *request, UA_Response *response);

/* Abandon service state after its transport can no longer deliver a response.
 * The server must be locked. */
void
abandonServiceRequest(UA_Server *server, UA_SecureChannel *channel,
                      UA_UInt64 responseToken);

UA_StatusCode
sendResponse(UA_Server *server, UA_SecureChannel *channel,
             UA_UInt64 responseToken, UA_Response *response,
             const UA_DataType *responseType);

typedef void (*UA_ServiceOperation)(UA_Server *server, const void *context,
                                    const void *request, void *response);

UA_StatusCode
processServiceOperations(UA_Server *server,
                         UA_ServiceOperation operationCallback,
                         const void *context,
                         const size_t *requestOperations,
                         const UA_DataType *requestOperationsType,
                         size_t *responseOperations,
                         const UA_DataType *responseOperationsType)
    UA_INTERNAL_FUNC_ATTR_WARN_UNUSED_RESULT;

/*********************/
/* Locking/Unlocking */
/*********************/

/* In order to prevent deadlocks between the EventLoop mutex and the
 * server-mutex, we always take the EventLoop mutex first. */

void lockServer(UA_Server *server);
void unlockServer(UA_Server *server);

/* All stack operations require the server lock. Pushing NULL masks the caller with nullSession. */
static UA_INLINE UA_Session *
currentSession(UA_Server *server) {
    UA_LOCK_ASSERT(&server->serviceMutex);
    return server->sessionStack[server->sessionStackDepth];
}

UA_StatusCode pushSession(UA_Server *server, UA_Session *session);
void popSession(UA_Server *server);

/* Internal owner scopes use the C stack. Pin the slot across callbacks. */
#define UA_WITH_NODEOWNER(server, index, call) do {                  \
    UA_Byte savedOwner = (server)->currentOwner;                     \
    (server)->currentOwner = (index);                                \
    retainNodeOwner(server, (server)->currentOwner);                 \
    (void)(call);                                                    \
    releaseNodeOwner(server, (server)->currentOwner);                \
    (server)->currentOwner = savedOwner;                             \
} while(0)

/* Hide both stacks from public pop and unwind pushes left by a callback. */
void unwindSessionCallback(UA_Server *server);
void unwindNodeOwners(UA_Server *server);

typedef struct {
    UA_Byte sessionLimit;
    UA_Byte ownerLimit;
    UA_Byte owner;
} UA_CallbackContext;

static UA_INLINE UA_CallbackContext
enterSessionCallback(UA_Server *server) {
    UA_LOCK_ASSERT(&server->serviceMutex);
    UA_CallbackContext saved = {server->sessionPopLimit, server->ownerPopLimit,
                                server->currentOwner};
    server->sessionPopLimit = (UA_Byte)(server->sessionStackDepth + 1);
    server->ownerPopLimit = server->ownerStackDepth;
    server->currentOwner = UA_NODEOWNER_APPLICATION;
    return saved;
}

static UA_INLINE void
leaveSessionCallback(UA_Server *server, UA_CallbackContext saved) {
    if(server->ownerStackDepth > server->ownerPopLimit)
        unwindNodeOwners(server);
    if(server->sessionStackDepth >= server->sessionPopLimit)
        unwindSessionCallback(server);
    server->currentOwner = saved.owner;
    server->ownerPopLimit = saved.ownerLimit;
    server->sessionPopLimit = saved.sessionLimit;
}

/* An application callback or an operation in a pushed session is on the call
 * stack. The code below it can continue to use its data. */
static UA_INLINE UA_Boolean
insideCallback(const UA_Server *server) {
    return server->sessionPopLimit != 0;
}

#define UA_SESSION_CALLBACK(server, call) do {                       \
    UA_CallbackContext savedContext = enterSessionCallback(server);  \
    (void)(call);                                                    \
    leaveSessionCallback(server, savedContext);                      \
} while(0)

/* Return the active caller, or NULL with the session error in status. */
UA_Session *getServiceSession(UA_Server *server, UA_StatusCode *status);

/******************************************/
/* Internal function calls, without locks */
/******************************************/
/* With a driver, skip roots that have disappeared or changed owner. */
UA_StatusCode
checkDeleteNode(UA_Server *server, UA_NodeId nodeId, UA_Boolean deleteReferences,
                const UA_Driver *driver);

/* Ask the AccessControl if the current session can add or delete a reference.
 * This changes nothing. */
UA_StatusCode
checkReferenceChange(UA_Server *server, UA_NodeId sourceId, UA_NodeId referenceTypeId,
                     UA_NodeId targetId, UA_Boolean add);

UA_StatusCode
deleteNodeWithCurrentSession(UA_Server *server, UA_NodeId nodeId,
                             UA_Boolean deleteReferences, const UA_Driver *driver);

UA_StatusCode
deleteNode(UA_Server *server, const UA_NodeId nodeId,
           UA_Boolean deleteReferences);

/* Remove a node of the server and its children. Their delete locks only hold
 * back others. */
UA_StatusCode
deleteServerNode(UA_Server *server, const UA_NodeId nodeId);

UA_StatusCode
addReference(UA_Server *server, const UA_NodeId sourceId,
             const UA_NodeId refTypeId,
             const UA_ExpandedNodeId targetId,
             UA_Boolean isForward);

UA_StatusCode
addRef(UA_Server *server, const UA_NodeId sourceId,
       const UA_NodeId referenceTypeId, const UA_NodeId targetId,
       UA_Boolean forward);

UA_StatusCode
deleteReference(UA_Server *server, const UA_NodeId sourceNodeId,
                const UA_NodeId referenceTypeId, UA_Boolean isForward,
                const UA_ExpandedNodeId targetNodeId,
                UA_Boolean deleteBidirectional);

UA_StatusCode
addRefWithSession(UA_Server *server, UA_Session *session, const UA_NodeId *sourceId,
                  const UA_NodeId *referenceTypeId, const UA_NodeId *targetId,
                  UA_Boolean forward);

UA_StatusCode
addCallbackValueSourceVariableNode(UA_Server *server, UA_Boolean lock,
                                   UA_NodeId requestedNewNodeId, UA_NodeId parentNodeId,
                                   UA_NodeId referenceTypeId, UA_QualifiedName browseName,
                                   UA_NodeId typeDefinition, const UA_VariableAttributes *attr,
                                   UA_CallbackValueSource evs, void *nodeContext,
                                   UA_NodeId *outNewNodeId);

/* If requested, lock the callback and any supplied context in the same edit. */
UA_StatusCode
setVariableNode_callbackValueSourceEx(UA_Server *server, const UA_NodeId nodeId,
                                      UA_CallbackValueSource evs, void *nodeContext,
                                      UA_Boolean lock);

static UA_INLINE UA_StatusCode
setServerCallbackValueSource(UA_Server *server, UA_NodeId id, UA_CallbackValueSource source) {
    return setVariableNode_callbackValueSourceEx(server, id, source, NULL, true);
}

UA_StatusCode
setVariableNode_internalValueSource(UA_Server *server, const UA_NodeId nodeId,
                                    const UA_DataValue *value,
                                    const UA_ValueSourceNotifications *notifications);

UA_StatusCode
setMethodNode_callbackEx(UA_Server *server, const UA_NodeId methodNodeId,
                         UA_MethodCallback methodCallback, UA_Boolean lock);

/* Verify that the Method signature matches the installed callback. */
static UA_INLINE UA_StatusCode
checkMethodOutputArguments(size_t outputSize, size_t expectedOutputSize) {
    if(outputSize < expectedOutputSize)
        return UA_STATUSCODE_BADARGUMENTSMISSING;
    if(outputSize > expectedOutputSize)
        return UA_STATUSCODE_BADTOOMANYARGUMENTS;
    return UA_STATUSCODE_GOOD;
}

UA_StatusCode
setNodeTypeLifecycle(UA_Server *server, UA_NodeId nodeId,
                     UA_NodeTypeLifecycle lifecycle);

#ifdef UA_ENABLE_PUBSUB
UA_StatusCode
checkTargetVariables(UA_Server *server, const UA_TargetVariablesDataType *targets);
#endif

UA_Boolean
Operation_Read(UA_Server *server, UA_TimestampsToReturn ttr, const UA_ReadValueId *rvi,
               UA_DataValue *dv, UA_Boolean *nonNullable);

UA_Boolean
Operation_ReadWithNode(UA_Server *server, const UA_Node *node, UA_TimestampsToReturn ttr,
                       const UA_ReadValueId *rvi, UA_DataValue *dv, UA_Boolean *nonNullable);

/* Synchronous facades. Initialize the result before calling. The caller holds
 * the service mutex and keeps any supplied node alive for the entire read. */
void
readNoAsyncWithNode(UA_Server *server, const UA_Node *node, UA_TimestampsToReturn ttr,
                    const UA_ReadValueId *rvi, UA_DataValue *result);

static UA_INLINE void
readNoAsync(UA_Server *server, UA_TimestampsToReturn ttr,
            const UA_ReadValueId *rvi, UA_DataValue *result) {
    readNoAsyncWithNode(server, NULL, ttr, rvi, result);
}

/* Attribute service entry points for callers holding the service mutex.
 * They use the current session, just like the public API. */
UA_StatusCode
readAttribute(UA_Server *server, const UA_NodeId *id, UA_AttributeId attrId, void *out);

UA_StatusCode
writeAttribute(UA_Server *server, const UA_NodeId *id, UA_AttributeId attrId,
               const void *value, const UA_DataType *type, UA_WriteOrigin origin);

static UA_INLINE UA_StatusCode
writeValueAttribute(UA_Server *server, UA_NodeId id, const UA_Variant *value) {
    return writeAttribute(server, &id, UA_ATTRIBUTEID_VALUE, value,
                          &UA_TYPES[UA_TYPES_VARIANT], UA_WRITE_SERVICE);
}

#define UA_WRITEATTRIBUTEFUNC(ATTR, ATTRID, TYPE, TYPENAME)             \
    static UA_INLINE UA_StatusCode                                      \
    write##ATTR##Attribute(UA_Server *server, UA_NodeId id, TYPE value) { \
        return writeAttribute(server, &id, ATTRID, &value,               \
                              &UA_TYPES[UA_TYPES_##TYPENAME], UA_WRITE_SERVICE); \
    }

UA_WRITEATTRIBUTEFUNC(ValueRank, UA_ATTRIBUTEID_VALUERANK, UA_Int32, INT32)
UA_WRITEATTRIBUTEFUNC(AccessLevel, UA_ATTRIBUTEID_ACCESSLEVEL, UA_Byte, BYTE)
UA_WRITEATTRIBUTEFUNC(MinimumSamplingInterval, UA_ATTRIBUTEID_MINIMUMSAMPLINGINTERVAL,
                      UA_Double, DOUBLE)
#undef UA_WRITEATTRIBUTEFUNC

UA_StatusCode
readObjectProperty(UA_Server *server, UA_NodeId objectId, UA_QualifiedName propertyName,
                   UA_Variant *value);

UA_StatusCode
writeObjectProperty(UA_Server *server, UA_NodeId objectId, UA_QualifiedName propertyName,
                    const UA_Variant *value, UA_WriteOrigin origin);

UA_StatusCode
writeNoAsync(UA_Server *server, const UA_WriteValue *value, UA_WriteOrigin origin);

/* Only for values maintained by the server, including read-only properties. */
static UA_INLINE UA_StatusCode
writeServerProperty(UA_Server *server, UA_NodeId id, const UA_Variant *value) {
    return writeAttribute(server, &id, UA_ATTRIBUTEID_VALUE, value,
                          &UA_TYPES[UA_TYPES_VARIANT], UA_WRITE_SERVER_PROPERTY);
}

void
callNoAsync(UA_Server *server, const UA_CallMethodRequest *request,
            UA_CallMethodResult *result);

UA_StatusCode
readValueAttributeRaw(UA_Server *server,
                      const UA_VariableNode *node, UA_DataValue *result);

void
Operation_Read_complete(UA_Server *server, UA_DataValue *value,
                        UA_TimestampsToReturn ttr, UA_UInt32 attributeId,
                        UA_Boolean nonNullable);

UA_Boolean
canBrowseNode(UA_Server *server, const UA_Node *node);

UA_BrowsePathResult
translateBrowsePathToNodeIds(UA_Server *server, const UA_BrowsePath *browsePath);

/* Return the first matching node along one forward reference. */
UA_StatusCode
browseSingleTarget(UA_Server *server, UA_NodeId origin, UA_NodeId referenceType,
                   UA_QualifiedName targetName, UA_NodeId *target);

/* Translate from a node that is already borrowed from the nodestore. The
 * caller must hold the service mutex and keep the node alive for the duration
 * of the operation. */
UA_BrowsePathResult
translateBrowsePathToNodeIdsWithNode(UA_Server *server,
                                     const UA_Node *startingNode,
                                     const UA_BrowsePath *browsePath);

/* Returns the "best" configured SecurityPolicy with encryption. The _NONE type
 * is the wildcard for any SecurityPolicy. */
UA_SecurityPolicy *
getDefaultEncryptedSecurityPolicy(UA_Server *server,
                                  UA_SecurityPolicyType type);

/* Returns the Server certificate a Client needs to encrypt a UserIdentityToken
 * for the endpoint. */
const UA_ByteString *
getUserTokenEncryptionCertificate(UA_Server *server,
                                  const UA_EndpointDescription *ed);

/* If the channel is non-NULL, then only compatible endpoints are returned.
 * Depending on ECC/RSA for the SecurityPolicy of the existing channel. */
UA_StatusCode
setCurrentEndpointsArray(UA_Server *server, const UA_String endpointUrl,
                         UA_String *profileUris, size_t profileUrisSize,
                         UA_EndpointDescription **arr, size_t *arrSize);

UA_BrowsePathResult
browseSimplifiedBrowsePath(UA_Server *server, const UA_NodeId origin,
                           size_t browsePathSize, const UA_QualifiedName *browsePath);

/* Internal bit from UA_NODELOCK_OWNERBITS. Only used for nodes owned by the
 * server. The access to the node can depend on the Session. This is decided by
 * filterNodePermissions before asking the AccessControl plugin. The plugin can
 * restrict the access further. Other nodes only pay for the bit test.
 *
 * For hidden nodes, the services return the same StatusCodes as for missing
 * nodes. The exceptions are AddNodes with the NodeId of a hidden node and
 * DeleteNodes for the parent of a hidden node. Both fail. Without RBAC, Events
 * are still received if a hidden node is their source. Don't hide type nodes.
 * They are used without this check. */
#define UA_NODELOCK_ACCESS 0x0100u

static UA_INLINE UA_Boolean
nodeHasAnyLock(const UA_NodeHead *head, UA_NodeLockMask locks) {
    return (head->lockMask & locks) != 0;
}

/* Adjusts the permissions of the Session for the node. Without Browse, the node
 * is hidden. Without Read, the Value attribute can neither be read nor
 * written. */
static UA_INLINE UA_PermissionType
filterNodePermissions(UA_Server *server, const UA_NodeHead *head,
                      const UA_Session *session, UA_PermissionType permissions) {
    /* The bit has no internal meaning if the node has a different owner. The
     * local admin is never restricted. */
    if(UA_LIKELY(!nodeHasAnyLock(head, UA_NODELOCK_ACCESS)) ||
       head->ownerIndex != UA_NODEOWNER_SERVER || session == &server->adminSession)
        return permissions;
    return 0; /* Hidden from all clients */
}

/* Can the Session know that the node exists? The filter is asked with the Browse
 * permission set. So this does not consider the RolePermissions or the
 * AccessControl plugin. They are checked separately. */
static UA_INLINE UA_Boolean
isNodeVisibleTo(UA_Server *server, const UA_NodeHead *head, const UA_Session *session) {
    return (filterNodePermissions(server, head, session, UA_PERMISSIONTYPE_BROWSE) &
            UA_PERMISSIONTYPE_BROWSE) != 0;
}

/* For the Session that calls the current service */
static UA_INLINE UA_Boolean
isNodeVisible(UA_Server *server, const UA_NodeHead *head) {
    return isNodeVisibleTo(server, head, currentSession(server));
}

/* A visible node can still have a protected value. The result applies for both
 * reading and writing. */
static UA_INLINE UA_Boolean
isNodeValueAccessible(UA_Server *server, const UA_NodeHead *head) {
    return (filterNodePermissions(server, head, currentSession(server),
                                  UA_PERMISSIONTYPE_READ) & UA_PERMISSIONTYPE_READ) != 0;
}

UA_StatusCode
getNodeContext(UA_Server *server, UA_NodeId nodeId, void **nodeContext);

UA_StatusCode
setNodeContext(UA_Server *server, UA_NodeId nodeId, void *nodeContext);

void
removeCallback(UA_Server *server, UA_UInt64 callbackId);

UA_StatusCode
changeRepeatedCallbackInterval(UA_Server *server, UA_UInt64 callbackId,
                               UA_Double interval_ms);

UA_StatusCode
addRepeatedCallback(UA_Server *server, UA_ServerCallback callback,
                    void *data, UA_Double interval_ms, UA_UInt64 *callbackId);

UA_Driver * UA_DiscoveryManager_new(void);

/* Narrow registration-state access for white-box tests. */
UA_Client *
UA_DiscoveryManager_getPendingRegistration(UA_Server *server,
                                           UA_Boolean *register2);
UA_StatusCode
UA_DiscoveryManager_cancelPendingRegistration(UA_Server *server);
void cleanupRegisteredServers(UA_Server *server);

/* Binary protocol handling shared by stream-based server transports */
#define UA_MAXSERVERCONNECTIONS 16

typedef struct {
    UA_ConnectionState state;
    uintptr_t connectionId;
    UA_ConnectionManager *connectionManager;
    UA_String serverUrl; /* Points into the server config */
} UA_ServerConnection;

typedef struct UA_BinaryProtocolManager UA_BinaryProtocolManager;

typedef UA_StatusCode
(*UA_BinaryProtocolManagerStartTransport)(UA_BinaryProtocolManager *bpm);

typedef void
(*UA_BinaryProtocolManagerAddDiscoveryUrl)(UA_BinaryProtocolManager *bpm,
                                           const UA_ServerConnection *sc,
                                           const UA_KeyValueMap *params);

struct UA_BinaryProtocolManager {
    UA_Driver drv;
    const UA_Logger *logging; /* shortcut */
    UA_String protocolName;   /* Transport name used for logging */
    UA_UInt64 houseKeepingCallbackId;
    UA_ConnectionConfig connectionConfig;

    UA_ServerConnection serverConnections[UA_MAXSERVERCONNECTIONS];
    size_t serverConnectionsSize;
    UA_String openingUrl; /* For the server sockets currently being opened */

    /* Discovery urls to be removed when the server sockets are closed */
    UA_String *discoveryUrls;
    size_t discoveryUrlsSize;

    /* SecureChannels */
    TAILQ_HEAD(, UA_SecureChannel) channels;

    /* Transport-specific setup and discovery handling */
    UA_BinaryProtocolManagerStartTransport startTransport;
    UA_BinaryProtocolManagerAddDiscoveryUrl addDiscoveryUrl;
};

void
UA_BinaryProtocolManager_init(UA_BinaryProtocolManager *bpm,
                              const UA_String name,
                              const UA_String protocolName,
                              UA_BinaryProtocolManagerStartTransport startTransport,
                              UA_BinaryProtocolManagerAddDiscoveryUrl addDiscoveryUrl);

void
UA_BinaryConnectionConfig_set(UA_ConnectionConfig *connectionConfig,
                              UA_UInt32 bufSize, UA_UInt32 maxMsgSize,
                              UA_UInt32 maxChunks);

UA_Driver * UA_BinaryProtocolManager_new(void);

UA_Driver * UA_WebSocketProtocolManager_new(void);
UA_Driver * UA_HttpProtocolManager_new(void);
UA_StatusCode UA_HttpProtocolManager_validateConfig(UA_Driver *drv);
UA_Boolean UA_HttpProtocolManager_isListening(const UA_Driver *drv);

UA_StatusCode registerSecureChannel(UA_Server *server,
                                    UA_SecureChannel *channel);
void unregisterSecureChannel(UA_Server *server, UA_SecureChannel *channel);
void shutdownSecureChannel(UA_Server *server, UA_SecureChannel *channel,
                           UA_ShutdownReason reason);

void shutdownHttpSecureChannel(UA_Server *server, UA_SecureChannel *channel,
                               UA_ShutdownReason reason);
UA_StatusCode sendHttpServiceResponse(UA_Server *server,
                                      UA_SecureChannel *channel,
                                      UA_UInt64 responseToken, void *payload,
                                      const UA_DataType *payloadType);

UA_Driver * UA_ReverseBinaryProtocolManager_new(void);
UA_Boolean UA_ReverseBinaryProtocolManager_hasReverseConnects(const UA_Driver *drv);

UA_StatusCode
processSecureChannelMessage(UA_Server *server, UA_SecureChannel *channel,
                            UA_MessageType messagetype, UA_UInt32 requestId,
                            UA_ByteString *message);

UA_StatusCode
createServerSecureChannel(UA_Server *server,
                          const UA_ConnectionConfig *connectionConfig,
                          UA_ConnectionManager *cm,
                          uintptr_t connectionId, const UA_KeyValueMap *params,
                          UA_SecureChannel **outChannel);

void
deleteServerSecureChannel(UA_Server *server, UA_SecureChannel *channel);

#ifdef UA_ENABLE_PUBSUB
UA_Driver * UA_PubSubManager_new(UA_Server *server);
#ifdef UA_ENABLE_PUBSUB_INFORMATIONMODEL
UA_StatusCode initPubSubNS0(UA_Server *server);
#endif
#endif

#ifdef FUZZING_BUILD_MODE_UNSAFE_FOR_PRODUCTION
/* AuthenticationToken of the session prepared by the message fuzzer. */
extern UA_NodeId unsafe_fuzz_authenticationToken;
#endif

/***********/
/* RefTree */
/***********/

/* A RefTree is a sorted set of NodeIds that ensures we consider each node just
 * once. It holds a single array for both the ExpandedNodeIds and the entries of
 * a tree-structure for fast lookup. A single realloc operation (with some
 * pointer repairing) can be used to increase the capacity of the RefTree.
 *
 * When the RefTree is complete, the tree-part at the end of the targets array
 * can be ignored / cut away to use it as a simple ExpandedNodeId array.
 *
 * The layout of the targets array is as follows:
 *
 * | Targets [ExpandedNodeId, n times] | Tree [RefEntry, n times] | */

#define UA_REFTREE_INITIAL_SIZE 16

typedef struct RefEntry {
    ZIP_ENTRY(RefEntry) zipfields;
    const UA_ExpandedNodeId *target;
    UA_UInt32 targetHash; /* Hash of the target nodeid */
} RefEntry;

ZIP_HEAD(RefHead, RefEntry);
typedef struct RefHead RefHead;

typedef struct {
    UA_ExpandedNodeId *targets;
    RefHead head;
    size_t capacity; /* available space */
    size_t size;     /* used space */
} RefTree;

UA_StatusCode UA_INTERNAL_FUNC_ATTR_WARN_UNUSED_RESULT
RefTree_init(RefTree *rt);

void RefTree_clear(RefTree *rt);

UA_StatusCode UA_INTERNAL_FUNC_ATTR_WARN_UNUSED_RESULT
RefTree_addNodeId(RefTree *rt, const UA_NodeId *target, UA_Boolean *duplicate);

UA_Boolean
RefTree_contains(RefTree *rt, const UA_ExpandedNodeId *target);

UA_Boolean
RefTree_containsNodeId(RefTree *rt, const UA_NodeId *target);

/* Browse recursive starting from all nodes already in the rt. Add matching
 * targets to the rt and continue. Does not clean up the rt in case of an
 * error. */
UA_StatusCode
browseRecursiveRefTree(UA_Server *server, RefTree *rt,
                       UA_BrowseDirection browseDirection,
                       const UA_ReferenceTypeSet *refTypes,
                       UA_UInt32 nodeClassMask);

/***************************************/
/* Check Information Model Consistency */
/***************************************/

UA_StatusCode
readValueAttribute(UA_Server *server, const UA_VariableNode *vn, UA_DataValue *v);

/* Borrow the Variable's constraints for typeCheckValue. Do not clear the
 * returned Argument or use it after releasing the node. */
static UA_INLINE UA_Argument
variableValueDefinition(const UA_VariableNode *node, const UA_Variant *value) {
    UA_Argument def = {0};
    def.dataType = node->dataType;
    def.valueRank = node->valueRank;
    def.arrayDimensionsSize = node->arrayDimensionsSize;
    def.arrayDimensions = node->arrayDimensions;

    /* Variables permit a null array or an empty ExtensionObject array in
     * place of a scalar. Keep this exception local to Variable constraints. */
    if(def.valueRank == UA_VALUERANK_SCALAR &&
       (!value->data || (value->type == &UA_TYPES[UA_TYPES_EXTENSIONOBJECT] &&
                         value->data == UA_EMPTY_ARRAY_SENTINEL)))
        def.valueRank = UA_VALUERANK_ANY;
    return def;
}

/* A scalar definition requires a scalar after conversion. The caller supplies
 * the resolved descriptor for definition->dataType, or NULL if unresolved.
 *
 * The caller chooses whether and where to allow a conversion:
 * - adjusted == NULL: validate only.
 * - adjusted == value: adjust a writable, shallow copy of the Variant header
 *   in place. Keep the original owning Variant for cleanup.
 * - Otherwise, pass a spare Variant header with no owned contents. The input
 *   stays unchanged. The spare header need not be initialized.
 *
 * Return value if no conversion was needed, or adjusted for a converted view.
 * On failure return NULL and set *reason if requested. Only a successful
 * conversion writes to adjusted. The view borrows its data and dimensions.
 * Copy it to retain it and clear only the original owning Variant. */
const UA_Variant *
typeCheckValue(UA_Server *server, const UA_Argument *definition,
               const UA_DataType *type, const UA_Variant *value,
               UA_Variant *adjusted, const char **reason);

/* Is the DataType compatible */
UA_Boolean
compatibleDataTypes(UA_Server *server, const UA_NodeId *dataType,
                    const UA_NodeId *constraintDataType);

UA_Boolean
compatibleArrayDimensions(size_t constraintArrayDimensionsSize,
                          const UA_UInt32 *constraintArrayDimensions,
                          size_t testArrayDimensionsSize,
                          const UA_UInt32 *testArrayDimensions);

UA_Boolean
compatibleValueRankArrayDimensions(UA_Server *server,
                                   UA_Int32 valueRank, size_t arrayDimensionsSize);

UA_Boolean
compatibleValueRanks(UA_Int32 valueRank, UA_Int32 constraintValueRank);

struct BrowseOpts {
    UA_UInt32 maxReferences;
    UA_Boolean recursive;
};

/* Return all matching references without creating a continuation point. */
UA_BrowseResult
browseAll(UA_Server *server, const UA_BrowseDescription *bd);

/* Browse a node already borrowed from the nodestore. The caller must hold the
 * service mutex and keep the node alive for the duration of the operation. */
void
Operation_BrowseWithNode(UA_Server *server, const UA_Node *node,
                         const void *context /* UA_UInt32 */,
                         const void *request /* UA_BrowseDescription */,
                         void *response /* UA_BrowseResult */);

/* External data either from a datasource callback or with a _beforeRead
 * callback where fresh values get switched in on demand. Variables with an
 * external data source require monitoring with a sampling interval. As we
 * cannot just hook into the write service to get all changes. */
UA_Boolean
VariableNode_externalDataSource(const UA_VariableNode *vn);

/************/
/* AddNodes */
/************/

UA_StatusCode
addNode(UA_Server *server, const UA_NodeClass nodeClass,
        const UA_NodeId requestedNewNodeId,
        const UA_NodeId parentNodeId, const UA_NodeId referenceTypeId,
        const UA_QualifiedName browseName, const UA_NodeId typeDefinition,
        const void *attr, const UA_DataType *attributeType,
        void *nodeContext, UA_NodeId *outNewNodeId);

typedef UA_StatusCode
(*UA_InstantiateChild)(UA_Server *server, const UA_NodeId *parent,
                       const UA_ReferenceDescription *child);

UA_StatusCode
copyChildren(UA_Server *server, const UA_NodeId *source, const UA_NodeId *destination,
             UA_InstantiateChild instantiate);

UA_StatusCode
instantiateNewChild(UA_Server *server, const UA_NodeId *parent,
                    const UA_ReferenceDescription *child,
                    const UA_CallbackValueSource *valueSource);

UA_StatusCode
instantiateDeclaredChild(UA_Server *server,
                         const UA_NodeId *destinationNodeId,
                         const UA_ReferenceDescription *rd);

UA_StatusCode
getNodeForCallbackEdit(UA_Server *server, const UA_NodeId *id, UA_UInt32 classes,
                       UA_NodeLockMask fields, UA_Boolean lock, UA_Node **out);

void
installCallbackValueSource(UA_VariableNode *vn, UA_CallbackValueSource source);

UA_StatusCode
recursiveCallConstructors(UA_Server *server, const UA_NodeId *nodeId,
                          const UA_Node *type);

/* Undo registration internally. With a driver, preserve transferred roots. */
UA_StatusCode
rollbackNode(UA_Server *server, UA_NodeId nodeId, const UA_Driver *driver);

UA_StatusCode
finishMethodNode(UA_Server *server, const UA_MethodNode *method,
                 const UA_NodeId *declarationId);

UA_StatusCode
addMethodNode(UA_Server *server, UA_Boolean lock,
              const UA_NodeId requestedNewNodeId,
              const UA_NodeId parentNodeId, const UA_NodeId referenceTypeId,
              const UA_QualifiedName browseName,
              const UA_MethodAttributes *attr, UA_MethodCallback method,
              size_t inputArgumentsSize, const UA_Argument *inputArguments,
              const UA_NodeId inputArgumentsRequestedNewNodeId,
              UA_NodeId *inputArgumentsOutNewNodeId,
              size_t outputArgumentsSize, const UA_Argument *outputArguments,
              const UA_NodeId outputArgumentsRequestedNewNodeId,
              UA_NodeId *outputArgumentsOutNewNodeId,
              void *nodeContext, UA_NodeId *outNewNodeId);

UA_StatusCode
addNode_begin(UA_Server *server, const UA_NodeClass nodeClass,
              const UA_NodeId requestedNewNodeId, const UA_NodeId parentNodeId,
              const UA_NodeId referenceTypeId, const UA_QualifiedName browseName,
              const UA_NodeId typeDefinition, const void *attr,
              const UA_DataType *attributeType, void *nodeContext,
              UA_NodeId *outNewNodeId);

/* Creates a new node in the nodestore. */
UA_StatusCode
addNode_raw(UA_Server *server, void *nodeContext,
            const UA_AddNodesItem *item, UA_NodeId *outNewNodeId);

/* Check the reference to the parent node; Add references. */
UA_StatusCode
addNode_addRefs(UA_Server *server, const UA_NodeId *nodeId,
                const UA_NodeId *parentNodeId, const UA_NodeId *referenceTypeId,
                const UA_NodeId *typeDefinitionId);

/* Complete the begin phase for a node already inserted by addNode_raw. Adds
 * defining references and runs the early constructors. Deletes the raw node
 * on failure. */
UA_StatusCode
addNode_prepare(UA_Server *server, const UA_NodeId *nodeId,
                const UA_NodeId *parentNodeId, const UA_NodeId *referenceTypeId,
                const UA_NodeId *typeDefinitionId);

/* Type-check type-definition; Run the constructors */
UA_StatusCode
addNode_finish(UA_Server *server, const UA_NodeId *nodeId);

/* Call the global early constructor after the defining references have been
 * added and before automatic child instantiation. */
UA_StatusCode
callEarlyConstructors(UA_Server *server, const UA_NodeId *nodeId);

/**********************/
/* Create Namespace 0 */
/**********************/

UA_StatusCode initNS0(UA_Server *server);

/* Connect data sources to existing NS0 nodes */
UA_StatusCode initNS0_dataSources(UA_Server *server);

/* Write the ServerConfiguration variables that mirror the
 * ApplicationDescription of the server config */
UA_StatusCode writeNs0ApplicationDescription(UA_Server *server);

/* Reduce the full value to the elements selected by the IndexRange. No-op if
 * the range is NULL. The value is cleared if an error is returned, e.g.
 * BadIndexRangeNoData if the range selects nothing (Part 4, 7.27). */
UA_StatusCode
applyIndexRange(UA_DataValue *value, const UA_NumericRange *range);

/* Copy the configured profile declarations into the AddressSpace. During
 * startup, an empty declaration is reported. */
UA_StatusCode writeNs0ServerProfileArray(UA_Server *server, UA_Boolean startup);

/* Write the ServerCapabilities derived during startup */
UA_StatusCode writeNs0ServerCapabilities(UA_Server *server);

/* Write the MaxTrustListSize of the server config */
UA_StatusCode writeNs0MaxTrustListSize(UA_Server *server);

#ifdef UA_ENABLE_DIAGNOSTICS
void createSessionObject(UA_Server *server, UA_Session *session);

void createSubscriptionObject(UA_Server *server, UA_Subscription *sub);

UA_StatusCode
readDiagnostics(UA_Server *server, const UA_NodeId *sessionId, void *sessionContext,
                const UA_NodeId *nodeId, void *nodeContext, UA_Boolean sourceTimestamp,
                const UA_NumericRange *range, UA_DataValue *value);

UA_StatusCode
readSubscriptionDiagnosticsArray(UA_Server *server,
                                 const UA_NodeId *sessionId, void *sessionContext,
                                 const UA_NodeId *nodeId, void *nodeContext,
                                 UA_Boolean sourceTimestamp,
                                 const UA_NumericRange *range, UA_DataValue *value);

UA_StatusCode
readSessionDiagnosticsArray(UA_Server *server,
                            const UA_NodeId *sessionId, void *sessionContext,
                            const UA_NodeId *nodeId, void *nodeContext,
                            UA_Boolean sourceTimestamp,
                            const UA_NumericRange *range, UA_DataValue *value);

UA_StatusCode
readSessionSecurityDiagnostics(UA_Server *server,
                               const UA_NodeId *sessionId, void *sessionContext,
                               const UA_NodeId *nodeId, void *nodeContext,
                               UA_Boolean sourceTimestamp,
                               const UA_NumericRange *range, UA_DataValue *value);
#endif

/***************************/
/* Nodestore Access Macros */
/***************************/

#define UA_NODESTORE_NEW(server, nodeClass)                             \
    server->config.nodestore->newNode(server->config.nodestore, nodeClass)

#define UA_NODESTORE_DELETE(server, node)                               \
    server->config.nodestore->deleteNode(server->config.nodestore, node)

/* Get the node with all attributes and references */
static UA_INLINE const UA_Node *
UA_NODESTORE_GET(UA_Server *server, const UA_NodeId *nodeId) {
    return server->config.nodestore->
        getNode(server->config.nodestore, nodeId, UA_NODEATTRIBUTESMASK_ALL,
                UA_REFERENCETYPESET_ALL, UA_BROWSEDIRECTION_BOTH);
}

/* Get the editable node with all attributes and references */
static UA_INLINE UA_Node *
UA_NODESTORE_GET_EDIT(UA_Server *server, const UA_NodeId *nodeId) {
    return server->config.nodestore->
        getEditNode(server->config.nodestore, nodeId,
                    UA_NODEATTRIBUTESMASK_ALL, UA_REFERENCETYPESET_ALL,
                    UA_BROWSEDIRECTION_BOTH);
}

/* Get the node with all attributes and references */
static UA_INLINE const UA_Node *
UA_NODESTORE_GETFROMREF(UA_Server *server, UA_NodePointer target) {
    return server->config.nodestore->
        getNodeFromPtr(server->config.nodestore,
                       target, UA_NODEATTRIBUTESMASK_ALL,
                       UA_REFERENCETYPESET_ALL, UA_BROWSEDIRECTION_BOTH);
}

#define UA_NODESTORE_GET_SELECTIVE(server, nodeid, attrMask, refs, refDirs) \
    server->config.nodestore->getNode(server->config.nodestore,             \
                                      nodeid, attrMask, refs, refDirs)

#define UA_NODESTORE_GET_EDIT_SELECTIVE(server, nodeid, attrMask, refs, refDirs) \
    server->config.nodestore->getEditNode(server->config.nodestore,              \
                                          nodeid, attrMask, refs, refDirs)

#define UA_NODESTORE_GETFROMREF_SELECTIVE(server, target, attrMask, refs, refDirs) \
    server->config.nodestore->getNodeFromPtr(server->config.nodestore,             \
                                             target, attrMask, refs, refDirs)

#define UA_NODESTORE_RELEASE(server, node)                              \
    server->config.nodestore->releaseNode(server->config.nodestore, node)

#define UA_NODESTORE_GETCOPY(server, nodeid, outnode)                      \
    server->config.nodestore->getNodeCopy(server->config.nodestore, nodeid, outnode)

UA_StatusCode
getDriverOwnerIndex(UA_Server *server, const UA_Driver *driver, UA_Byte *index);

static UA_INLINE const void *
nodeOwnerPointer(UA_Server *server, UA_Byte index) {
    return server->nodeOwners[index].owner;
}

static UA_INLINE void
retainNodeOwner(UA_Server *server, UA_Byte index) {
    if(index >= UA_NODEOWNER_FIRSTDRIVER)
        server->nodeOwners[index].uses++;
}

static UA_INLINE void
releaseNodeOwner(UA_Server *server, UA_Byte index) {
    if(index < UA_NODEOWNER_FIRSTDRIVER)
        return;
    UA_NodeOwnerSlot *slot = &server->nodeOwners[index];
    UA_assert(slot->uses > 0);
    if(--slot->uses == 0)
        slot->owner = NULL;
}

#define UA_NODESTORE_REPLACE(server, node)                              \
    server->config.nodestore->replaceNode(server->config.nodestore, node)

#define UA_NODESTORE_GETREFERENCETYPEID(server, index)                  \
    server->config.nodestore->getReferenceTypeId(server->config.nodestore, index)

/* Handling of Locales */

/* Returns a shallow copy */
UA_LocalizedText
UA_Session_getNodeDisplayName(const UA_Session *session,
                              const UA_NodeHead *head);

UA_LocalizedText
UA_Session_getNodeDescription(const UA_Session *session,
                              const UA_NodeHead *head);

_UA_END_DECLS

#endif /* UA_SERVER_INTERNAL_H_ */
