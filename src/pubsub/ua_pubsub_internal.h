/* This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/.
 *
 * Copyright (c) 2017-2019 Fraunhofer IOSB (Author: Andreas Ebner)
 * Copyright (c) 2019 Kalycito Infotech Private Limited
 * Copyright (c) 2020 Yannick Wallerer, Siemens AG
 * Copyright (c) 2020, 2022 Thomas Fischer, Siemens AG
 * Copyright (c) 2021 Fraunhofer IOSB (Author: Jan Hermes)
 * Copyright (c) 2022 Siemens AG (Author: Thomas Fischer)
 * Copyright (c) 2022 Fraunhofer IOSB (Author: Noel Graf)
 * Copyright (c) 2022 Linutronix GmbH (Author: Muddasir Shakil)
 * Copyright 2025 (c) o6 Automation GmbH (Author: Julius Pfrommer)
 */

#ifndef UA_PUBSUB_INTERNAL_H_
#define UA_PUBSUB_INTERNAL_H_

#define UA_INTERNAL
#include <open62541/server.h>
#include <open62541/server_pubsub.h>

#include "mp_printf.h"
#include "ua_pubsub_networkmessage.h"
#include "../server/ua_server_internal.h"

/* PubSub Lifecycle and Reentrancy Rules
 * ------------------------------------
 * The recursive server lock serializes threads. Application and transport
 * callbacks can still re-enter PubSub on the same thread.
 *
 * 1. Remove now, delete later.
 *    A removed component is disabled and unlinked at once. It can no longer be
 *    found or enabled. It moves to the delete list. A delayed callback deletes
 *    the list when no application callback is active. Until then the memory
 *    remains valid, including the links to the parent and the next sibling. So a
 *    plain FOREACH can continue after a callback. (This excludes QUEUE_MACRO_DEBUG,
 *    which overwrites the links of removed elements.) DataSet fields are freed
 *    in the same way, as they are in use while their source is read. But the
 *    delete list reuses their links. So a loop over the fields can end early.
 *    Configurations, targets and the security context are released at once.
 *    Never use a pointer into a configuration across a callback. Copy first.
 *
 * 2. Be consistent before a callback and check the state after it.
 *    Callbacks can change states and add, remove and reconfigure components.
 *    They can also receive, compute offsets and publish, except for a
 *    WriterGroup that is already publishing. The session stack limits the
 *    recursion. Afterwards continue only if the component is still running. A
 *    removed component is Disabled. A reader clears processing when its state
 *    changes. If a callback reconfigures what is being published, the message
 *    can have old values or fail with an error, but must not crash. Without a
 *    state to check, configChanges tells whether the content was changed.
 *
 * The before callback of a state change runs before the state snapshot. Requests
 * from inside the state machine share the outermost notification. Restore the
 * caller's session before the children resolve their own sessions.
 *
 * Register first, then activate. Registration callbacks can configure the new
 * components and add children. All of them stay Disabled until the application
 * has approved the whole hierarchy. Then the enabled flags are applied from
 * parents to children, unless a callback made another request in the meantime.
 * A failed activation leaves the component registered. */

/**
 * PubSub State Machine
 * --------------------
 *
 * UA_PubSubComponent_setState drives all components. The _start, _stop and
 * _settle functions contain what is specific to a type. The application can
 * replace the decision about the state with a custom state machine.
 *
 * State changes propagate to children. A child's state machine never
 * re-enters its parent. But adding a group re-evaluates an Operational
 * connection, which opens the shared channel even if the group starts
 * disabled. Enabling the group later needs no parent transition.
 *
 * The connection owns shared channels. Groups determine which directions
 * to open. Removing the last group or failing to activate it leaves
 * the channel available for reuse until the connection disconnects.
 * A dedicated group channel follows its own group's lifetime.
 *
 * The target state is a request. Disabled and Error stop a component.
 * Paused, PreOperational and Operational all mean that it is enabled.
 * For these three requests the built-in state machine checks what the
 * component can do now, given its parent and its own resources.
 *
 * For example, disabling a connection pauses an enabled WriterGroup.
 * When the connection becomes Operational again, the group can resume.
 * A writer that the application disabled stays Disabled throughout.
 * This is why a parent passes each child's current state as its target.
 *
 * +--------------------+-----------------------+-----------------------+-----------------------+
 * | Enabled component  | Paused                | PreOperational        | Operational           |
 * +====================+=======================+=======================+=======================+
 * | PubSubConnection   | PubSubManager has     | The built-in machine  | Manager started. Open |
 * |                    | not started.          | skips this state.     | channels as needed.   |
 * +--------------------+-----------------------+-----------------------+-----------------------+
 * | WriterGroup        | Manager or connection | Waiting for the first | Register the publish  |
 * |                    | unavailable. Stop     | security token when   | callback.             |
 * |                    | publishing.           | security is enabled.  |                       |
 * +--------------------+-----------------------+-----------------------+-----------------------+
 * | DataSetWriter      | WriterGroup disabled, | WriterGroup is        | WriterGroup is        |
 * |                    | paused or in error.   | PreOperational.       | Operational.          |
 * +--------------------+-----------------------+-----------------------+-----------------------+
 * | ReaderGroup        | Manager or connection | Waiting for the first | Ready to receive.     |
 * |                    | unavailable. Close    | security key when     |                       |
 * |                    | group channels.       | security is enabled.  |                       |
 * +--------------------+-----------------------+-----------------------+-----------------------+
 * | DataSetReader      | ReaderGroup disabled, | Waiting for this      | Start monitoring on   |
 * |                    | paused or in error.   | reader's next         | this reader's next    |
 * |                    |                       | compatible key frame. | compatible key frame. |
 * +--------------------+-----------------------+-----------------------+-----------------------+
 *
 * A parent state change alone leaves Disabled and Error components stopped.
 * The built-in state machines close their channels and remove their timers.
 * Each writer releases its hold on the PublishedDataSet configuration.
 * Readers apply the configured fallback or mark their targets BadOutOfService
 * on disable or pause and BadNoCommunication on error or when they return to
 * PreOperational.
 *
 * A channel can finish closing asynchronously. The PubSubManager waits
 * for the last close before it reports STOPPED.
 */

_UA_BEGIN_DECLS

#ifdef UA_ENABLE_PUBSUB

/* Max number of underlying sockets for sending and receiving for every
 * PubSubConnection. Note that a PubSubConnection may have WriterGroups with
 * dedicated sockets. Because for UDP unicast only the WriterGroup has the
 * target host information. */
#define UA_PUBSUB_MAXCHANNELS 8

#define UA_PUBSUB_PROFILES_SIZE 4

struct UA_WriterGroup;
typedef struct UA_WriterGroup UA_WriterGroup;

struct UA_ReaderGroup;
typedef struct UA_ReaderGroup UA_ReaderGroup;

struct UA_SecurityGroup;
typedef struct UA_SecurityGroup UA_SecurityGroup;

struct UA_DataSetReader;
typedef struct UA_DataSetReader UA_DataSetReader;

struct UA_PubSubManager;
typedef struct UA_PubSubManager UA_PubSubManager;

struct UA_PubSubKeyStorage;
typedef struct UA_PubSubKeyStorage UA_PubSubKeyStorage;

/* Get the matching ConnectionManager from the EventLoop */
UA_ConnectionManager *
getCM(UA_EventLoop *el, UA_String protocol);

/* Exact identity for received streams, including numeric width. */
UA_Boolean
UA_PublisherId_equal(const UA_PublisherId *a, const UA_PublisherId *b);

const char *
UA_PubSubState_name(UA_PubSubState state);

/* A component is considered enabled if it is not in the DISABLED or ERROR
 * state. All other states (also PAUSED) can lead to automatic recovery into
 * OPERATIONAL. */
static UA_INLINE UA_Boolean
UA_PubSubState_isEnabled(UA_PubSubState state) {
    return (state != UA_PUBSUBSTATE_DISABLED &&
            state != UA_PUBSUBSTATE_ERROR);
}

/* A PreOperational reader waits for its key frame. A Paused reader can resume,
 * but cannot receive a packet yet. */
static UA_INLINE UA_Boolean
UA_PubSubState_canReceive(UA_PubSubState state) {
    return state == UA_PUBSUBSTATE_OPERATIONAL || state == UA_PUBSUBSTATE_PREOPERATIONAL;
}

/* An enabled reader or writer follows its group. While the group is
 * unavailable, pause the child so it can resume without another enable. */
static UA_INLINE UA_PubSubState
UA_PubSubState_fromParent(UA_PubSubState parent) {
    return UA_PubSubState_isEnabled(parent) ? parent : UA_PUBSUBSTATE_PAUSED;
}

/* All PubSubComponents share the same header structure */

typedef struct UA_PubSubComponentHead {
    UA_NodeId identifier;
    UA_PubSubComponentType componentType;
    UA_PubSubState state;
    UA_String logIdString; /* Precomputed logging prefix */
    UA_Boolean registered; /* Accepted by the enclosing add or file load */
    UA_Boolean activationPending; /* The enabled flag was not applied yet */
    UA_Boolean deleteFlag; /* Being removed, or removed and in the delete list */
    UA_Boolean removalPrepared; /* Approved and disabled, but still in its list */
    UA_Boolean suspended; /* Disabled until the end of the configuration update */
    UA_Byte stateChangeDepth; /* Bounded by the session stack */
    struct UA_PubSubComponentHead *nextDeleted;
} UA_PubSubComponentHead;

/* Bulk enable and resume collect the first failure across the hierarchy. A
 * nested API call starts a separate operation. */
static UA_INLINE void
recordFirstFailure(UA_StatusCode *result, UA_StatusCode status) {
    if(result && *result == UA_STATUSCODE_GOOD)
        *result = status;
}

/* Resolve the current assignment on each use. Pair success with popSession. */
UA_StatusCode
UA_PubSubComponent_pushSession(UA_Server *server, const UA_PubSubComponentHead *head);

/* Accepts a NULL manager (no PubSub in the server configuration) */
UA_PubSubComponentHead *
UA_PubSubComponent_findByType(UA_PubSubManager *psm, UA_NodeId id,
                              UA_PubSubComponentType type);

/* The state machine of every component. The target is a request. The type
 * decides which state it can reach now and how to start and stop.
 * Children re-evaluate their own state afterwards. The reason is reported to
 * the application. The first failure of the cascade goes into result. */
UA_StatusCode
UA_PubSubComponent_setState(UA_PubSubManager *psm, UA_PubSubComponentHead *head,
                            UA_PubSubState target, UA_StatusCode reason,
                            UA_StatusCode *result);

/* Notify the application and roll back the component if creation is vetoed. */
UA_StatusCode
UA_PubSubComponent_approveAdd(UA_PubSubManager *psm, UA_PubSubComponentHead *head);

/* Complete one native or method addition. Publish the id only on success. */
UA_StatusCode
UA_PubSubComponent_completeAdd(UA_PubSubManager *psm, UA_PubSubComponentHead *head,
                               UA_NodeId *outId);

/* Children and users can only be added before the removal starts. Otherwise the
 * removal would drop them without asking the application. */
UA_StatusCode
UA_PubSubComponent_checkUsable(UA_PubSubManager *psm, const UA_PubSubComponentHead *head);

/* Disable and unlink the component with its children and delete them later. Does
 * not ask the application. Used directly to roll back a creation. */
UA_StatusCode
UA_PubSubComponent_remove(UA_PubSubManager *psm, UA_PubSubComponentHead *head);

/* A configuration update has to be able to go back until the last change
 * succeeded. So everything that can reject the removal comes first: the checks,
 * the approval and disabling the component with its children. Afterwards, new
 * components can take over the names, ids and the SubscribedDataSet. Complete
 * the removal with _remove, which can no longer fail. _cancelRemove keeps the
 * components, but suspended. */
UA_StatusCode
UA_PubSubComponent_prepareRemove(UA_PubSubManager *psm, UA_PubSubComponentHead *head);

void
UA_PubSubComponent_cancelRemove(UA_PubSubManager *psm, UA_PubSubComponentHead *head);

#define UA_LOG_PUBSUB_INTERNAL(LOGGER, LEVEL, COMPONENT, MSG, ...)      \
    if(UA_LOGLEVEL <= UA_LOGLEVEL_##LEVEL) {                            \
        UA_LOG_##LEVEL(LOGGER, UA_LOGCATEGORY_PUBSUB, "%S" MSG "%.0s",  \
                       (COMPONENT)->head.logIdString, __VA_ARGS__);     \
    }

#define UA_LOG_TRACE_PUBSUB(LOGGER, COMPONENT, ...)                          \
    UA_MACRO_EXPAND(UA_LOG_PUBSUB_INTERNAL(LOGGER, TRACE, COMPONENT, __VA_ARGS__, ""))
#define UA_LOG_DEBUG_PUBSUB(LOGGER, COMPONENT, ...)                          \
    UA_MACRO_EXPAND(UA_LOG_PUBSUB_INTERNAL(LOGGER, DEBUG, COMPONENT, __VA_ARGS__, ""))
#define UA_LOG_INFO_PUBSUB(LOGGER, COMPONENT, ...)                           \
    UA_MACRO_EXPAND(UA_LOG_PUBSUB_INTERNAL(LOGGER, INFO, COMPONENT, __VA_ARGS__, ""))
#define UA_LOG_WARNING_PUBSUB(LOGGER, COMPONENT, ...)                        \
    UA_MACRO_EXPAND(UA_LOG_PUBSUB_INTERNAL(LOGGER, WARNING, COMPONENT, __VA_ARGS__, ""))
#define UA_LOG_ERROR_PUBSUB(LOGGER, COMPONENT, ...)                          \
    UA_MACRO_EXPAND(UA_LOG_PUBSUB_INTERNAL(LOGGER, ERROR, COMPONENT, __VA_ARGS__, ""))
#define UA_LOG_FATAL_PUBSUB(LOGGER, COMPONENT, ...)                          \
    UA_MACRO_EXPAND(UA_LOG_PUBSUB_INTERNAL(LOGGER, FATAL, COMPONENT, __VA_ARGS__, ""))

void
UA_PubSubComponentHead_clear(UA_PubSubComponentHead *psch);

/**********************************************/
/*            PublishedDataSet                */
/**********************************************/

typedef struct UA_PublishedDataSet {
    UA_PubSubComponentHead head;
    TAILQ_ENTRY(UA_PublishedDataSet) listEntry;
    /* One field per metadata entry, in publication order. */
    TAILQ_HEAD(, UA_DataSetField) fields;
    UA_PublishedDataSetConfig config;
    UA_DataSetMetaDataType dataSetMetaData;
    UA_UInt16 promotedFieldsCount;

    /* The counter is required because the PDS has not state.
     * Check if it is actively used when changes are introduced. */
    UA_UInt16 configurationFreezeCounter;
} UA_PublishedDataSet;

UA_StatusCode
UA_PublishedDataSet_getPublishedVariables(const UA_PublishedDataSet *pds, size_t *size,
                                          UA_PublishedVariableDataType **variables);

UA_PublishedDataSet *
UA_PublishedDataSet_find(UA_PubSubManager *psm, const UA_NodeId id);

UA_PublishedDataSet *
UA_PublishedDataSet_findByName(UA_PubSubManager *psm, const UA_String name);

/* File imports may supply initial fields for ordinary PublishedItems. */
UA_AddPublishedDataSetResult
UA_PublishedDataSet_create(UA_PubSubManager *psm,
                           const UA_PublishedDataSetConfig *publishedDataSetConfig,
                           const UA_PublishedDataItemsTemplateConfig *items,
                           UA_PublishedDataSet **out);

/* Replace the settings and fields, but keep the identity. The caller supplies
 * the fields in the same way as for the creation. The optional previous has to
 * be empty. It receives the replaced content, which has to be either restored
 * or discarded. Restoring it cannot fail. */
UA_StatusCode
UA_PublishedDataSet_update(UA_PubSubManager *psm, UA_PublishedDataSet *pds,
                           const UA_PublishedDataSetConfig *config,
                           const UA_PublishedDataItemsTemplateConfig *items,
                           UA_PublishedDataSet *previous);

void
UA_PublishedDataSet_restoreContent(UA_PubSubManager *psm, UA_PublishedDataSet *pds,
                                   UA_PublishedDataSet *previous);

void
UA_PublishedDataSet_discardContent(UA_PubSubManager *psm, UA_PublishedDataSet *pds);

UA_StatusCode
removePublishedDataSet(UA_Server *server, const UA_NodeId pdsId);

/* Clears the content before the component is freed */
void
UA_PublishedDataSet_clear(UA_PublishedDataSet *pds);

/*********************/
/* SubscribedDataSet */
/*********************/

typedef struct UA_SubscribedDataSet {
    UA_PubSubComponentHead head;
    TAILQ_ENTRY(UA_SubscribedDataSet) listEntry;
    UA_SubscribedDataSetConfig config;
    UA_DataSetReader *connectedReader;
} UA_SubscribedDataSet;

UA_StatusCode
UA_SubscribedDataSetConfig_copy(const UA_SubscribedDataSetConfig *src,
                                UA_SubscribedDataSetConfig *dst);

/* The caller registers the DataSet with UA_PubSubComponent_completeAdd */
UA_StatusCode
UA_SubscribedDataSet_create(UA_PubSubManager *psm,
                            const UA_SubscribedDataSetConfig *sdsConfig,
                            UA_SubscribedDataSet **out);

/* Undo an update without another validation. This includes the metadata and
 * targets of the linked reader. Takes the content of both configurations. */
void
UA_SubscribedDataSet_restoreConfig(UA_SubscribedDataSet *sds, UA_SubscribedDataSetConfig *config,
                                   UA_DataSetReader *reader,
                                   UA_DataSetReaderConfig *readerConfig);

UA_SubscribedDataSet *
UA_SubscribedDataSet_find(UA_PubSubManager *psm, const UA_NodeId id);

UA_SubscribedDataSet *
UA_SubscribedDataSet_findByName(UA_PubSubManager *psm, const UA_String name);

/* The field array can be used up to its size. It can be empty. */
UA_Boolean
UA_DataSetMetaData_hasValidFields(const UA_DataSetMetaDataType *meta);

/**********************************************/
/*               Connection                   */
/**********************************************/

/* An untracked channel cannot keep the component alive. Drop its context
 * before asking for closure, which may call back inline or after removal. */
static UA_INLINE void
UA_PubSubChannel_reject(UA_ConnectionManager *cm, uintptr_t id, void **context) {
    *context = NULL;
    cm->closeConnection(cm, id);
}

/* Shared and group-specific receive channels have the same limits.
 * Keep slots stable while synchronous close callbacks detach channels. */
typedef struct {
    uintptr_t ids[UA_PUBSUB_MAXCHANNELS];
    size_t size;
} UA_PubSubRecvChannels;

UA_StatusCode
UA_PubSubRecvChannels_attach(UA_PubSubRecvChannels *channels, uintptr_t id,
                              UA_Boolean *added);

UA_Boolean
UA_PubSubRecvChannels_detach(UA_PubSubRecvChannels *channels, uintptr_t id);

/* Free the delete list from a delayed callback. It waits until no application
 * callback is active. A transport holds its callback context until the last
 * CLOSING event. So components with open channels remain in the list. */
void
UA_PubSubManager_scheduleDelete(UA_PubSubManager *psm);

/* The field must be unlinked from its DataSet */
void
UA_PubSubManager_addDeletedField(UA_PubSubManager *psm, struct UA_DataSetField *field);

/* A packet with the session that delivered it */
typedef struct UA_PendingPacket {
    struct UA_PendingPacket *next;
    UA_ByteString buffer;
    UA_NodeId callerId;
    struct UA_ReaderGroup *target; /* NULL for a shared channel */
} UA_PendingPacket;

typedef struct UA_PubSubConnection {
    UA_PubSubComponentHead head;
    TAILQ_ENTRY(UA_PubSubConnection) listEntry;

    /* The send/recv connections are only opened if the state is operational */
    UA_PubSubConnectionConfig config;
    UA_Boolean json; /* Extracted from the TransportProfileUrl */

    /* Channels belonging to the PubSubConnection. Send channels belong to
     * WriterGroups, recv channels belong to ReaderGroups. We only open channels 
     * if there is at least one WriterGroup/ReaderGroup respectively.
     *
     * Some channels belong exclusively to just one WriterGroup/ReaderGroup that
     * defines additional connection properties. For example an MQTT topic name
     * or QoS parameters. In that case a dedicated NetworkCallback is used that
     * takes this ReaderGroup/WriterGroup directly as context. */
    UA_ConnectionManager *cm;
    UA_PubSubRecvChannels recvChannels;
    uintptr_t sendChannel;

    size_t writerGroupsSize;
    LIST_HEAD(, UA_WriterGroup) writerGroups;

    UA_Boolean receiving; /* Active across all ReaderGroups */
    UA_PendingPacket *receiveQueue; /* Packets that arrive in the meantime */
    size_t receiveQueueSize;
    size_t readerGroupsSize;
    LIST_HEAD(, UA_ReaderGroup) readerGroups;

    UA_DateTime silenceErrorUntil; /* Avoid generating too many logs */

} UA_PubSubConnection;

static UA_INLINE UA_PubSubConnection *
UA_PubSubConnection_find(UA_PubSubManager *psm, const UA_NodeId id) {
    return (UA_PubSubConnection*)UA_PubSubComponent_findByType(psm, id, UA_PUBSUBCOMPONENT_CONNECTION);
}

void
UA_PubSubConnection_process(UA_PubSubManager *psm, UA_PubSubConnection *c,
                            UA_ReaderGroup *target, UA_ByteString msg);

/* The five component constructors register a disabled component and
 * retain the requested enabled flag. The outer add or file load applies
 * these flags once the whole hierarchy has been accepted. */
UA_StatusCode
UA_PubSubConnection_create(UA_PubSubManager *psm,
                           const UA_PubSubConnectionConfig *connectionConfig,
                           UA_PubSubConnection **out);

UA_StatusCode
UA_PubSubConnection_start(UA_PubSubManager *psm, UA_PubSubConnection *c);

void
UA_PubSubConnection_disconnect(UA_PubSubConnection *c);

static UA_INLINE UA_StatusCode
UA_PubSubConnection_setPubSubState(UA_PubSubManager *psm, UA_PubSubConnection *c,
                                    UA_PubSubState target) {
    return UA_PubSubComponent_setState(psm, &c->head, target, UA_STATUSCODE_GOOD, NULL);
}

/**********************************************/
/*              DataSetWriter                 */
/**********************************************/

typedef struct UA_DataSetWriterSample {
    UA_Boolean valueChanged;
    UA_DataValue value;
} UA_DataSetWriterSample;

typedef struct UA_DataSetWriter {
    UA_PubSubComponentHead head;
    LIST_ENTRY(UA_DataSetWriter) listEntry;

    UA_DataSetWriterConfig config;
    UA_WriterGroup *linkedWriterGroup;
    UA_PublishedDataSet *connectedDataSet;
    UA_ConfigurationVersionDataType connectedDataSetVersion;

    /* Deltaframes */
    UA_UInt32 intervalsUntilKeyFrame; /* Includes quiet publishing intervals */
    size_t lastSamplesCount;
    UA_DataSetWriterSample *lastSamples;

    UA_UInt32 nextSequenceNumber; /* UADP uses the low 16 bits */
    UA_Boolean publishFailed; /* Go to Error at the end of the interval */
    UA_DateTime lastDataSetMessageTime;
    UA_Boolean configurationFrozen;
} UA_DataSetWriter;

/* Advance the wire number and publication clock only when the message
 * is handed off for transmission. */
static UA_INLINE void
UA_DataSetWriter_commitPublication(UA_DataSetWriter *dsw, const UA_DataSetMessage *dsm,
                                   UA_DateTime now) {
    if(dsm->header.dataSetMessageType != UA_DATASETMESSAGE_KEEPALIVE)
        dsw->nextSequenceNumber++;
    dsw->lastDataSetMessageTime = now;
}

UA_StatusCode
UA_DataSetWriterConfig_copy(const UA_DataSetWriterConfig *src,
                            UA_DataSetWriterConfig *dst);

static UA_INLINE UA_DataSetWriter *
UA_DataSetWriter_find(UA_PubSubManager *psm, const UA_NodeId id) {
    return (UA_DataSetWriter*)UA_PubSubComponent_findByType(psm, id, UA_PUBSUBCOMPONENT_DATASETWRITER);
}

UA_StatusCode
UA_DataSetWriter_validateMessageSettings(const UA_ExtensionObject *ms,
                                         UA_PubSubEncodingType encoding);

void
UA_DataSetWriter_stop(UA_DataSetWriter *dsw);

/* Runs after the built-in and the custom state machine */
void
UA_DataSetWriter_settle(UA_DataSetWriter *dsw);

static UA_INLINE UA_StatusCode
UA_DataSetWriter_setPubSubState(UA_PubSubManager *psm, UA_DataSetWriter *dsw,
                                 UA_PubSubState target) {
    return UA_PubSubComponent_setState(psm, &dsw->head, target, UA_STATUSCODE_GOOD, NULL);
}

/* Returns GoodNoData if there is nothing to send. A read callback can stop the
 * writer. So the caller checks the state before sending. It commits the sequence
 * and time at handoff. */
UA_StatusCode
UA_DataSetWriter_generateDataSetMessage(UA_PubSubManager *psm,
                                        UA_DataSetWriter *dsw,
                                        UA_DataSetMessage *dsm);

UA_StatusCode
UA_DataSetWriter_sampleKeyFrame(UA_PubSubManager *psm, UA_DataSetWriter *dsw,
                                UA_DataSetMessage *dsm);

#ifdef UA_ENABLE_PUBSUB_SKS
void
updateSKSKeyStorage(void *application, void *context);

UA_StatusCode
UA_SecurityGroup_invalidateKeys(UA_PubSubManager *psm, UA_SecurityGroup *sg);

UA_StatusCode
UA_SecurityGroup_rotateKeys(UA_PubSubManager *psm, UA_SecurityGroup *sg);
#endif

UA_StatusCode
UA_DataSetWriter_create(UA_PubSubManager *psm, UA_WriterGroup *wg,
                        UA_PublishedDataSet *pds,
                        const UA_DataSetWriterConfig *dataSetWriterConfig,
                        UA_DataSetWriter **out);

/* Clears the content before the component is freed */
void
UA_DataSetWriter_clear(UA_DataSetWriter *dsw);

/**********************************************/
/*               WriterGroup                  */
/**********************************************/

struct UA_WriterGroup {
    UA_PubSubComponentHead head;
    LIST_ENTRY(UA_WriterGroup) listEntry;

    UA_WriterGroupConfig config;

    LIST_HEAD(, UA_DataSetWriter) writers;
    UA_UInt32 writersCount;

    UA_Boolean publishing; /* Refuse a nested publication */
    UA_UInt64 publishCallbackId; /* registered if != 0 */
    UA_UInt16 sequenceNumber; /* Increased after every sent message */
    UA_DateTime lastPublishTimeStamp;
    UA_DateTime silenceWarningUntil; /* For oversized messages */

    /* The ConnectionManager pointer is stored in the Connection. The channels
     * are either stored here or in the Connection, but never both. */
    UA_PubSubConnection *linkedConnection;
    uintptr_t sendChannel;

    UA_UInt32 securityTokenId;
    UA_UInt32 nonceSequenceNumber; /* To be part of the MessageNonce */
    void *securityPolicyContext;
#ifdef UA_ENABLE_PUBSUB_SKS
    UA_PubSubKeyStorage *keyStorage; /* non-owning pointer to keyStorage*/
#endif
};

UA_StatusCode
UA_WriterGroup_create(UA_PubSubManager *psm, UA_PubSubConnection *c,
                      const UA_WriterGroupConfig *writerGroupConfig,
                      UA_WriterGroup **out);

/* Clears the content before the component is freed */
void
UA_WriterGroup_clear(UA_WriterGroup *wg);

/* Exposed so we can change the publish interval without having to stop */
UA_StatusCode
UA_WriterGroup_addPublishCallback(UA_PubSubManager *psm, UA_WriterGroup *wg);

void
UA_WriterGroup_removePublishCallback(UA_PubSubManager *psm, UA_WriterGroup *wg);

UA_StatusCode
UA_WriterGroup_setEncryptionKeys(UA_PubSubManager *psm, UA_WriterGroup *wg,
                                 UA_UInt32 securityTokenId,
                                 const UA_ByteString signingKey,
                                 const UA_ByteString encryptingKey,
                                 const UA_ByteString keyNonce);

UA_StatusCode
UA_WriterGroupConfig_copy(const UA_WriterGroupConfig *src,
                          UA_WriterGroupConfig *dst);

static UA_INLINE UA_WriterGroup *
UA_WriterGroup_find(UA_PubSubManager *psm, const UA_NodeId id) {
    return (UA_WriterGroup*)UA_PubSubComponent_findByType(psm, id, UA_PUBSUBCOMPONENT_WRITERGROUP);
}

UA_StatusCode
UA_WriterGroup_start(UA_PubSubManager *psm, UA_WriterGroup *wg);

void
UA_WriterGroup_stop(UA_PubSubManager *psm, UA_WriterGroup *wg);

static UA_INLINE UA_StatusCode
UA_WriterGroup_setPubSubState(UA_PubSubManager *psm, UA_WriterGroup *wg,
                               UA_PubSubState target) {
    return UA_PubSubComponent_setState(psm, &wg->head, target, UA_STATUSCODE_GOOD, NULL);
}

void
UA_WriterGroup_publishCallback(void *application /* UA_PubSubManager */,
                               void *context /* UA_WriterGroup */);

/**********************************************/
/*               DataSetField                 */
/**********************************************/

typedef struct UA_DataSetField {
    UA_DataSetFieldConfig config;
    TAILQ_ENTRY(UA_DataSetField) listEntry;
    UA_NodeId identifier;
    UA_PublishedDataSet *publishedDataSet; /* Non-owning parent */
} UA_DataSetField;

UA_StatusCode
UA_DataSetFieldConfig_copy(const UA_DataSetFieldConfig *src,
                           UA_DataSetFieldConfig *dst);

void
UA_DataSetField_delete(UA_DataSetField *field);

UA_DataSetField *
UA_DataSetField_find(UA_PubSubManager *psm, const UA_NodeId id);

/* Remove one native handle or a selection indexed by original field position. */
UA_StatusCode
UA_PublishedDataSet_removeFields(UA_PubSubManager *psm, UA_PublishedDataSet *pds,
                                 UA_DataSetField *single, const UA_Boolean *selected);

UA_DataSetFieldResult
UA_DataSetField_create(UA_PubSubManager *psm, UA_PublishedDataSet *pds,
                       const UA_DataSetFieldConfig *fieldConfig,
                       UA_DataSetField **out);

UA_StatusCode
UA_PubSubField_defaultValue(UA_Server *server, const UA_FieldMetaData *fmd,
                            UA_Variant *value);

/* Fill the enabled header fields after applying the encoding's content
 * mask. Heartbeats have no DataSet and carry version zero. */
static UA_INLINE void
setHeaderVersionAndTime(UA_Server *server, UA_DataSetMessageHeader *header,
                        const UA_ConfigurationVersionDataType *version) {
    if(version && header->configVersionMajorVersionEnabled)
        header->configVersionMajorVersion = version->majorVersion;
    if(version && header->configVersionMinorVersionEnabled)
        header->configVersionMinorVersion = version->minorVersion;
    if(header->timestampEnabled) {
        UA_EventLoop *el = server->config.eventLoop;
        header->timestamp = el->dateTime_now(el);
    }
}

void
UA_PubSubDataSetField_sampleValue(UA_PubSubManager *psm,
                                  UA_DataSetField *field,
                                  UA_DataValue *value);

/**********************************************/
/*               DataSetReader                */
/**********************************************/

/* A wildcard reader can receive several publishers and writers. Store the
 * key-frame period with the corresponding stream, even without a counter.
 * NetworkMessage counters have their own entries and no delta history. */
typedef struct UA_ReaderStream {
    struct UA_ReaderStream *next;
    UA_PublisherId publisherId;
    UA_Boolean publisherIdEnabled;
    UA_Boolean writerGroupIdEnabled;
    UA_UInt16 writerGroupId;
    UA_UInt32 writerId; /* UInt16 or NETWORK_STREAM */
    UA_Boolean hasSequence;
    UA_UInt32 sequenceNumber;
    UA_UInt32 remainingDeltas; /* Zero until a complete key frame arrives */
    UA_DateTime lastReceived;
} UA_ReaderStream;

struct UA_DataSetReader {
    UA_PubSubComponentHead head;
    LIST_ENTRY(UA_DataSetReader) listEntry;

    UA_DataSetReaderConfig config;
    UA_ReaderGroup *linkedReaderGroup;
    UA_SubscribedDataSet *connectedDataSet;

    UA_Boolean hasReceived; /* A compatible key frame for this reader */
    UA_Boolean processing; /* Cleared if a transition interrupts the packet */
    UA_ReaderStream *streams;
    UA_DateTime silenceWarningUntil; /* For discarded messages */

    /* MessageReceiveTimeout handling */
    UA_UInt64 msgRcvTimeoutTimerId;

    /* LastUsableValue belongs to the target, independent of which stream
     * last wrote it. Never use these values to establish a delta baseline. */
    UA_DataValue *lastUsableValues;
    size_t lastUsableValuesSize;
};

static UA_INLINE UA_DataSetReader *
UA_DataSetReader_find(UA_PubSubManager *psm, const UA_NodeId id) {
    return (UA_DataSetReader*)UA_PubSubComponent_findByType(psm, id, UA_PUBSUBCOMPONENT_DATASETREADER);
}

/* Apply all matching DataSetMessages and commit the network sequence once. */
UA_Boolean
UA_DataSetReader_process(UA_PubSubManager *psm, UA_DataSetReader *reader,
                         UA_NetworkMessage *nm, size_t position);

/* The encoding required by the reader's message settings. Returns false if the
 * settings are empty or not for a reader. A reader with empty settings uses the
 * encoding of its group. */
UA_Boolean
UA_DataSetReader_getEncoding(const UA_ExtensionObject *settings,
                             UA_PubSubEncodingType *encoding);

/* The zero-initialized PublisherId is a wildcard. Zero is not a valid
 * PublisherId. Part 14, 6.2.7.1. */
static UA_INLINE UA_Boolean
UA_DataSetReader_hasPublisherIdFilter(const UA_DataSetReaderConfig *config) {
    return config->publisherId.idType != UA_PUBLISHERIDTYPE_BYTE ||
        config->publisherId.id.byte != 0;
}

UA_Boolean
UA_DataSetReader_matchesNetworkMessage(UA_PubSubManager *psm, UA_DataSetReader *dsr,
                                       UA_NetworkMessage *msg);

UA_StatusCode
UA_DataSetReader_checkIdentifier(UA_PubSubManager *psm, UA_DataSetReader *dsr,
                                 UA_NetworkMessage *msg);

UA_StatusCode
UA_DataSetReader_create(UA_PubSubManager *psm, UA_ReaderGroup *rg,
                        const UA_DataSetReaderConfig *dataSetReaderConfig,
                        const UA_TargetVariablesDataType *methodTargets,
                        UA_DataSetReader **out);

/* Clears the content before the component is freed */
void
UA_DataSetReader_clear(UA_DataSetReader *dsr);

UA_StatusCode
loadPubSubConfigFromByteString(UA_Server *server, const UA_ByteString buffer);

/* Apply a reader configuration after checking the caller's target access. */
UA_StatusCode
UA_DataSetReader_updateConfig(UA_PubSubManager *psm, UA_DataSetReader *dsr,
                              const UA_DataSetReaderConfig *config);

/* Undo an update without another validation. Only changing the link in the
 * information model can fail. Takes the content of the configuration. */
UA_StatusCode
UA_DataSetReader_restoreConfig(UA_PubSubManager *psm, UA_DataSetReader *dsr,
                               UA_SubscribedDataSet *linked, UA_DataSetReaderConfig *config);

UA_StatusCode
removePubSubConnection(UA_Server *server, const UA_NodeId cId);

/* Check after callbacks that the reader can still move from one standalone
 * DataSet to the other (both can be NULL). */
UA_StatusCode
UA_DataSetReader_checkRelink(UA_PubSubManager *psm, const UA_DataSetReader *dsr,
                             const UA_SubscribedDataSet *previous,
                             const UA_SubscribedDataSet *next);

/* Cannot fail and calls nothing in the application. Takes over the content of
 * the configuration, if there is one. */
void
UA_DataSetReader_commitConfig(UA_DataSetReader *dsr, UA_SubscribedDataSet *linked,
                              UA_DataSetReaderConfig *config);

/* The caller has authorized the targets. Transfer ownership only on success. */
UA_StatusCode
UA_DataSetReader_takeTargetVariables(UA_PubSubManager *psm, UA_DataSetReader *dsr,
                                     UA_TargetVariablesDataType *targets);

UA_StatusCode
UA_DataSetReader_copyTargetVariables(UA_PubSubManager *psm, UA_DataSetReader *dsr,
                                     const UA_TargetVariablesDataType *targets);

UA_StatusCode
UA_DataSetReader_start(UA_PubSubManager *psm, UA_DataSetReader *dsr);

void
UA_DataSetReader_stop(UA_PubSubManager *psm, UA_DataSetReader *dsr);

/* Runs after the built-in and the custom state machine */
UA_StatusCode
UA_DataSetReader_settle(UA_PubSubManager *psm, UA_DataSetReader *dsr,
                        UA_PubSubState oldState);

static UA_INLINE UA_StatusCode
UA_DataSetReader_setPubSubState(UA_PubSubManager *psm, UA_DataSetReader *dsr,
                                 UA_PubSubState target,
                                 UA_StatusCode reason) {
    return UA_PubSubComponent_setState(psm, &dsr->head, target, reason, NULL);
}

/**********************************************/
/*                ReaderGroup                 */
/**********************************************/

#define UA_PUBSUB_REPLAY_HISTORY_SIZE 64

typedef struct {
    UA_Boolean inUse;
    UA_Boolean publisherIdEnabled;
    UA_PublisherId publisherId;
    UA_UInt32 securityTokenId;
    UA_UInt32 sequenceNumber;
    UA_UInt64 useCounter;
} UA_PubSubReplayHistoryEntry;

struct UA_ReaderGroup {
    UA_PubSubComponentHead head;
    LIST_ENTRY(UA_ReaderGroup) listEntry;

    UA_ReaderGroupConfig config;

    LIST_HEAD(, UA_DataSetReader) readers;
    UA_UInt32 readersCount;

    /* The ConnectionManager pointer is stored in the Connection. The channels 
     * are either stored here or in the Connection, but never both. */
    UA_PubSubConnection *linkedConnection;
    UA_PubSubRecvChannels recvChannels;
    UA_DateTime silenceWarningUntil; /* For undecodable messages */

    UA_UInt32 securityTokenId;
    UA_UInt64 replayUseCounter;
    UA_PubSubReplayHistoryEntry replayHistory[UA_PUBSUB_REPLAY_HISTORY_SIZE];
    UA_UInt32 nonceSequenceNumber; /* To be part of the MessageNonce */
    void *securityPolicyContext;
#ifdef UA_ENABLE_PUBSUB_SKS
    UA_PubSubKeyStorage *keyStorage;
#endif
};

UA_StatusCode
UA_ReaderGroup_create(UA_PubSubManager *psm, UA_PubSubConnection *c,
                      const UA_ReaderGroupConfig *rgc,
                      UA_ReaderGroup **out);

/* Clears the content before the component is freed */
void
UA_ReaderGroup_clear(UA_ReaderGroup *rg);

UA_StatusCode
UA_ReaderGroup_setEncryptionKeys(UA_PubSubManager *psm, UA_ReaderGroup *rg,
                                 UA_UInt32 securityTokenId,
                                 const UA_ByteString signingKey,
                                 const UA_ByteString encryptingKey,
                                 const UA_ByteString keyNonce);

UA_StatusCode
UA_ReaderGroupConfig_copy(const UA_ReaderGroupConfig *src,
                          UA_ReaderGroupConfig *dst);

static UA_INLINE UA_ReaderGroup *
UA_ReaderGroup_find(UA_PubSubManager *psm, const UA_NodeId id) {
    return (UA_ReaderGroup*)UA_PubSubComponent_findByType(psm, id, UA_PUBSUBCOMPONENT_READERGROUP);
}

UA_StatusCode
UA_ReaderGroup_start(UA_PubSubManager *psm, UA_ReaderGroup *rg);

void
UA_ReaderGroup_disconnect(UA_ReaderGroup *rg);

static UA_INLINE UA_StatusCode
UA_ReaderGroup_setPubSubState(UA_PubSubManager *psm, UA_ReaderGroup *rg,
                               UA_PubSubState target) {
    return UA_PubSubComponent_setState(psm, &rg->head, target, UA_STATUSCODE_GOOD, NULL);
}

UA_Boolean
UA_ReaderGroup_process(UA_PubSubManager *psm, UA_ReaderGroup *rg,
                       UA_NetworkMessage *nm);

/* The buffer is the entire message. The ctx->pos points after the decoded
 * header. The ctx->end is modified to remove padding, etc. */
UA_StatusCode
verifyAndDecryptNetworkMessage(const UA_Logger *logger, UA_ByteString buffer,
                               Ctx *ctx, UA_NetworkMessage *nm,
                               UA_ReaderGroup *rg);

UA_StatusCode
UA_ReaderGroup_checkReplay(UA_ReaderGroup *readerGroup, const UA_NetworkMessage *nm);

/* Receive one packet. The caller supplies a private buffer if decryption
 * would otherwise change the packet for another group. */
UA_StatusCode
UA_ReaderGroup_receive(UA_PubSubManager *psm, UA_ReaderGroup *rg,
                       UA_ByteString buffer);

UA_StatusCode
UA_ReaderGroup_decodeNetworkMessage(UA_PubSubManager *psm,
                                    UA_ReaderGroup *rg,
                                    UA_ByteString buffer,
                                    UA_NetworkMessage *nm);

#ifdef UA_ENABLE_JSON_ENCODING
UA_StatusCode
UA_ReaderGroup_decodeNetworkMessageJSON(UA_PubSubManager *psm,
                                        UA_ReaderGroup *rg,
                                        UA_ByteString buffer,
                                        UA_NetworkMessage *nm);
#endif

#ifdef UA_ENABLE_PUBSUB_SKS

/*********************************************************/
/*                    SecurityGroup                      */
/*********************************************************/

struct UA_SecurityGroup {
    UA_String securityGroupId;
    UA_SecurityGroupConfig config;
    UA_PubSubKeyStorage *keyStorage;
    UA_NodeId securityGroupNodeId;
    UA_UInt64 callbackId;
    UA_DateTime baseTime;
#ifdef UA_ENABLE_PUBSUB_INFORMATIONMODEL
    UA_NodeId securityGroupFolderId;
#endif
    TAILQ_ENTRY(UA_SecurityGroup) listEntry;
};

UA_StatusCode
UA_SecurityGroupConfig_copy(const UA_SecurityGroupConfig *src,
                            UA_SecurityGroupConfig *dst);

UA_SecurityGroup *
UA_SecurityGroup_findByName(UA_PubSubManager *psm, const UA_String name);

UA_SecurityGroup *
UA_SecurityGroup_find(UA_PubSubManager *psm, const UA_NodeId id);

UA_StatusCode
UA_SecurityGroup_remove(UA_PubSubManager *psm, UA_SecurityGroup *sg);

#endif /* UA_ENABLE_PUBSUB_SKS */

/******************/
/* PubSub Manager */
/******************/

typedef enum {
    UA_WRITER_GROUP = 0,
    UA_DATA_SET_WRITER = 1,
} UA_ReserveIdType;

typedef struct UA_ReserveId {
    UA_UInt16 id;
    UA_ReserveIdType reserveIdType;
    UA_String transportProfileUri;
    UA_NodeId sessionId;
    ZIP_ENTRY(UA_ReserveId) treeEntry;
} UA_ReserveId;

typedef ZIP_HEAD(UA_ReserveIdTree, UA_ReserveId) UA_ReserveIdTree;

struct UA_PubSubManager {
    UA_Driver drv;

    UA_Logger *logging; /* shortcut to sc->server.logging */

    UA_Boolean enabled; /* Requested globally, independent of driver startup/shutdown */
    UA_PubSubComponentHead *deleteList; /* Removed, but not freed yet */
    TAILQ_HEAD(, UA_DataSetField) deletedFields; /* The same for DataSet fields */
    UA_DelayedCallback dc; /* Frees both lists */
    size_t configChanges; /* Detect changes of the published content after a callback */
    UA_UInt64 defaultPublisherId;
    /* Connections and PublishedDataSets can exist alone (own lifecycle) -> top
     * level components */
    size_t connectionsSize;
    TAILQ_HEAD(, UA_PubSubConnection) connections;

    size_t publishedDataSetsSize;
    TAILQ_HEAD(, UA_PublishedDataSet) publishedDataSets;

    size_t subscribedDataSetsSize;
    TAILQ_HEAD(, UA_SubscribedDataSet) subscribedDataSets;

    size_t reserveIdsSize;
    UA_ReserveIdTree reserveIds;

#ifdef UA_ENABLE_PUBSUB_SKS
    LIST_HEAD(, UA_PubSubKeyStorage) pubSubKeyList;

    size_t securityGroupsSize;
    TAILQ_HEAD(, UA_SecurityGroup) securityGroups;
#endif

#ifdef UA_ENABLE_PUBSUB_FILE_CONFIG
    UA_Boolean updatingConfiguration; /* Refuse a nested update or load */
    /* Top-level fields of the PubSubConfiguration2DataType without a
     * component. Stored, but not evaluated. */
    UA_UInt32 configurationVersion;
    UA_UInt32 configurationHash; /* Detect changes with the C API and Methods */
    UA_KeyValueMap configurationProperties;
    size_t defaultSecurityKeyServicesSize;
    UA_EndpointDescription *defaultSecurityKeyServices;
#endif

#ifdef UA_ENABLE_PUBSUB_INFORMATIONMODEL
#ifdef UA_ENABLE_PUBSUB_FILE_CONFIG
    UA_NodeId loadConfigMethod, deleteConfigMethod;
#endif
    UA_Byte ns0References;
#else
    UA_UInt32 uniqueIdCount;
#endif
};

static UA_INLINE UA_PubSubManager *
getPSM(UA_Server *server) {
    return (UA_PubSubManager*)server->pubSubDriver;
}

/* Logical removal completes in the caller. Replacement and driver destruction
 * additionally require any asynchronous SKS cleanup to have finished. */
UA_StatusCode
UA_PubSubManager_removeConfiguration(UA_PubSubManager *psm);

UA_StatusCode
UA_PubSubManager_clear(UA_PubSubManager *psm);

/* Explicit requests change the preference. Driver start and stop preserve it. */
UA_StatusCode
UA_PubSubManager_setEnabled(UA_PubSubManager *psm, UA_Boolean enabled);

#ifdef UA_ENABLE_PUBSUB_FILE_CONFIG
/* The file adapter builds disabled components. The manager owns removal,
 * rollback and activation of the complete hierarchy. */
UA_StatusCode
UA_PubSubConfig_createComponents(UA_PubSubManager *psm,
                                 const UA_PubSubConfiguration2DataType *config);

UA_StatusCode
UA_PubSubManager_replaceConfiguration(UA_PubSubManager *psm,
                                      const UA_PubSubConfiguration2DataType *config);

/* The creation of a component is not complete. For example, the application is
 * asked for its approval. */
UA_Boolean
UA_PubSubManager_isCreating(UA_PubSubManager *psm);

/* Register the components that were added by a configuration update. Then
 * activate them and the suspended components, parents before children. */
void
UA_PubSubManager_completeUpdate(UA_PubSubManager *psm);
#endif

/* Both groups pause until the server and their connection are ready. */
static UA_INLINE UA_Boolean
UA_PubSubConnection_isReady(const UA_PubSubManager *psm, const UA_PubSubConnection *c) {
    return psm->drv.state == UA_LIFECYCLESTATE_STARTED &&
        c->head.state == UA_PUBSUBSTATE_OPERATIONAL;
}

/* Returns immediately. The manager remains in STOPPING until the last transport
 * channel has closed. */
void
UA_PubSubManager_asyncStop(UA_PubSubManager *psm);

void
UA_PubSubManager_checkStopped(UA_PubSubManager *psm);

UA_PubSubState
UA_PubSubManager_getPubSubState(const UA_PubSubManager *psm);

UA_StatusCode
UA_PubSubComponent_setEnabled(UA_PubSubManager *psm, UA_PubSubComponentHead *head,
                              UA_Boolean enabled);

/* Remove a component if the application approves */
UA_StatusCode
UA_PubSubComponent_requestRemove(UA_PubSubManager *psm, UA_PubSubComponentHead *head);

/* Find a component with a state machine in the connection hierarchy. */
UA_PubSubComponentHead *
UA_PubSubComponent_find(UA_PubSubManager *psm, const UA_NodeId *id);

UA_StatusCode
UA_PubSubManager_reserveIds(UA_PubSubManager *psm, UA_NodeId sessionId,
                            UA_UInt16 numRegWriterGroupIds,
                            UA_UInt16 numRegDataSetWriterIds,
                            UA_String transportProfileUri, UA_UInt16 **writerGroupIds,
                            UA_UInt16 **dataSetWriterIds);

void
UA_PubSubManager_freeIds(UA_PubSubManager *psm);

/* An id that is neither used nor reserved for the transport profile. Zero if
 * there is none. */
UA_UInt16
UA_PubSubManager_findFreeId(UA_PubSubManager *psm, UA_String transportProfileUri,
                            UA_ReserveIdType type);

/* The default for the transport profile. The variant borrows from the server. */
void
UA_PubSubManager_defaultPublisherId(UA_PubSubManager *psm, UA_String transportProfileUri,
                                    UA_Variant *publisherId);

#ifndef UA_ENABLE_PUBSUB_INFORMATIONMODEL
void
UA_PubSubManager_generateUniqueNodeId(UA_PubSubManager *psm, UA_NodeId *nodeId);
#endif

UA_Guid
UA_PubSubManager_generateUniqueGuid(UA_PubSubManager *psm);

/* The reservation of an id is for one session and ends when the id is used
 * (Part 14, 9.1.3.7.5) */
UA_Boolean
UA_PubSubManager_isReservedByOther(UA_PubSubManager *psm, UA_UInt16 id,
                                   UA_String transportProfileUri,
                                   UA_ReserveIdType reserveIdType);

void
UA_PubSubManager_endReservation(UA_PubSubManager *psm, UA_UInt16 id,
                                UA_String transportProfileUri,
                                UA_ReserveIdType reserveIdType);

/* Set the version to the current VersionTime. It always increases. Fails if no
 * newer version can be represented. */
UA_StatusCode
UA_PubSubManager_advanceVersionTime(UA_PubSubManager *psm, UA_UInt32 *version);

/* Check that the encoding is available and the SecurityPolicy is complete. For
 * ReaderGroups and WriterGroups. Logs the reason with the prefix of logHead. */
UA_StatusCode
UA_PubSubManager_validateGroup(UA_PubSubManager *psm,
                               const UA_PubSubComponentHead *logHead,
                               UA_PubSubEncodingType encoding,
                               const UA_PubSubSecurityPolicy *policy,
                               UA_MessageSecurityMode securityMode);

/* The application can clear its SecurityPolicy once it is no longer configured
 * for a group. So the context cannot wait for the delete list. */
void
UA_PubSubSecurityPolicy_releaseContext(UA_PubSubSecurityPolicy *policy, void **context);

/************************************/
/* Information Model Representation */
/************************************/

#if defined(UA_ENABLE_PUBSUB_FILE_CONFIG) || defined(UA_ENABLE_PUBSUB_INFORMATIONMODEL)

/* Reserved UInt16 group properties in files. The writer limit is saved if it
 * differs from the default of 255. The reader encoding is saved if the transport
 * and reader settings cannot convey it. */
#define UA_PUBSUB_WRITER_LIMIT UA_QUALIFIEDNAME(0, "__max-encapsulated-dataset-message-count")
#define UA_PUBSUB_READER_ENCODING UA_QUALIFIEDNAME(0, "__reader-encoding")

/* The input source selects validation and target binding rules, never
 * execution state. The caller owns rollback if a child fails to install. */
typedef enum {
    UA_PUBSUB_CONFIG_FILE,
    UA_PUBSUB_CONFIG_ELEMENT, /* As in a file, but without the elements below */
    UA_PUBSUB_CONFIG_METHOD
} UA_PubSubConfigSource;

/* An optional output id is set before installing children so a method
 * caller can roll back the entire subtree if a child fails. Resolve parent
 * ids afresh for each sibling as lifecycle callbacks can change the tree. */
UA_StatusCode
UA_PubSubConfig_createWriterGroup(UA_PubSubManager *psm, UA_NodeId parent,
                                  const UA_WriterGroupDataType *src,
                                  UA_PubSubConfigSource source, UA_NodeId *id);

UA_StatusCode
UA_PubSubConfig_createDataSetWriter(UA_PubSubManager *psm, UA_NodeId parent,
                                    const UA_DataSetWriterDataType *src,
                                    UA_PubSubConfigSource source, UA_NodeId *id);

UA_StatusCode
UA_PubSubConfig_createReaderGroup(UA_PubSubManager *psm, UA_NodeId parent,
                                  const UA_ReaderGroupDataType *src,
                                  UA_PubSubConfigSource source, UA_NodeId *id);

UA_StatusCode
UA_PubSubConfig_createDataSetReader(UA_PubSubManager *psm, UA_NodeId parent,
                                    const UA_DataSetReaderDataType *src,
                                    UA_PubSubConfigSource source, UA_NodeId *id);

UA_StatusCode
UA_PubSubConfig_createConnection(UA_PubSubManager *psm, const UA_PubSubConnectionDataType *src,
                                 UA_PubSubConfigSource source, UA_NodeId *id);

#endif

#ifdef UA_ENABLE_PUBSUB_INFORMATIONMODEL /* conditional compilation */

UA_StatusCode
UA_DataSetReader_addSubscribedVariables(UA_PubSubManager *psm, UA_DataSetReader *dsr,
                                        const UA_TargetVariablesDataType *targetVars);

UA_StatusCode
clearPubSubNodes(UA_PubSubManager *psm);

UA_StatusCode
configurePubSubMethod(UA_Server *server, UA_NodeId id,
                      UA_MethodCallback callback, UA_Boolean install);

#ifdef UA_ENABLE_PUBSUB_SKS
UA_StatusCode
configurePubSubSKSMethods(UA_Server *server, UA_Boolean install);
#endif

/* Check in the current session if the node can be deleted */
UA_StatusCode
checkPubSubNodeRemoval(UA_PubSubManager *psm, UA_NodeId id);

UA_StatusCode
deletePubSubNode(UA_PubSubManager *psm, UA_NodeId id);

/* Rollback may undo our own registration without DeleteNodes grants.
 * Both paths preserve nodes transferred to another owner. */
UA_StatusCode
deletePubSubComponentNode(UA_PubSubManager *psm, const UA_PubSubComponentHead *head);

/* Create the component and its children in the caller's session. */
#define UA_WITH_PUBSUB_OWNER(srv, result, call) do {                \
    UA_Byte index;                                                  \
    (result) = getDriverOwnerIndex(srv, (srv)->pubSubDriver, &index); \
    if((result) == UA_STATUSCODE_GOOD)                              \
        UA_WITH_NODEOWNER(srv, index, (result) = (call));           \
} while(0)

UA_StatusCode
addPubSubConnectionRepresentation(UA_Server *server, UA_PubSubConnection *connection);

UA_StatusCode
addWriterGroupRepresentation(UA_Server *server, UA_WriterGroup *writerGroup);

UA_StatusCode
addReaderGroupRepresentation(UA_Server *server, UA_ReaderGroup *readerGroup);

UA_StatusCode
addDataSetWriterRepresentation(UA_Server *server, UA_DataSetWriter *dataSetWriter);

UA_StatusCode
addPublishedDataItemsRepresentation(UA_Server *server, UA_PublishedDataSet *publishedDataSet);

UA_StatusCode
addSubscribedDataSetRepresentation(UA_Server *server, UA_SubscribedDataSet *subscribedDataSet);

UA_StatusCode
addDataSetReaderRepresentation(UA_Server *server, UA_DataSetReader *dataSetReader);

/* Let the reader show the nodes of the standalone DataSet, or its own nodes if
 * NULL. Commits the configuration in between, when no callback can interfere. */
UA_StatusCode
relinkReader(UA_PubSubManager *psm, UA_DataSetReader *reader,
             UA_SubscribedDataSet *next, UA_DataSetReaderConfig *config);

#ifdef UA_ENABLE_PUBSUB_SKS
UA_StatusCode
addSecurityGroupRepresentation(UA_Server *server, UA_SecurityGroup *securityGroup);
#endif /* UA_ENABLE_PUBSUB_SKS */

#else

/* Without the information model there are no nodes to delete */
static UA_INLINE UA_StatusCode
clearPubSubNodes(UA_PubSubManager *psm) {
    return UA_STATUSCODE_GOOD;
}

static UA_INLINE UA_StatusCode
checkPubSubNodeRemoval(UA_PubSubManager *psm, UA_NodeId id) {
    return UA_STATUSCODE_GOOD;
}

static UA_INLINE UA_StatusCode
deletePubSubComponentNode(UA_PubSubManager *psm, const UA_PubSubComponentHead *head) {
    return UA_STATUSCODE_GOOD;
}

#endif /* UA_ENABLE_PUBSUB_INFORMATIONMODEL */

/* Recursively check whether a data type contains String or ByteString
 * members. Used to warn about RawData encoding where maxStringLength
 * padding is not applied for strings inside structures. */
static UA_INLINE UA_Boolean
typeContainsString(const UA_DataType *type, size_t depth) {
    if(!type || depth > 10)
        return false;
    if(type->typeKind == UA_DATATYPEKIND_STRING ||
       type->typeKind == UA_DATATYPEKIND_BYTESTRING)
        return true;
    if(type->typeKind != UA_DATATYPEKIND_STRUCTURE &&
       type->typeKind != UA_DATATYPEKIND_OPTSTRUCT &&
       type->typeKind != UA_DATATYPEKIND_UNION)
        return false;
    if(type->pointerFree)
        return false;
    for(size_t i = 0; i < type->membersSize; i++) {
        if(typeContainsString(type->members[i].memberType, depth + 1))
            return true;
    }
    return false;
}

#endif /* UA_ENABLE_PUBSUB */

_UA_END_DECLS

#endif /* UA_PUBSUB_INTERNAL_H_ */
