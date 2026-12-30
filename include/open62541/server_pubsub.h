/* This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/.
 *
 * Copyright (c) 2017-2025 Fraunhofer IOSB (Author: Andreas Ebner)
 * Copyright (c) 2019 Kalycito Infotech Private Limited
 * Copyright (c) 2021 Fraunhofer IOSB (Author: Jan Hermes)
 * Copyright (c) 2022 Siemens AG (Author: Thomas Fischer)
 * Copyright (c) 2022 Linutronix GmbH (Author: Muddasir Shakil)
 * Copyright 2025 (c) o6 Automation GmbH (Author: Julius Pfrommer)
 * Copyright 2026 (c) o6 Automation GmbH (Author: Andreas Ebner)
 */

#ifndef UA_SERVER_PUBSUB_H
#define UA_SERVER_PUBSUB_H

#include <open62541/common.h>
#include <open62541/util.h>
#include <open62541/client.h>
#include <open62541/plugin/securitypolicy.h>

_UA_BEGIN_DECLS

#ifdef UA_ENABLE_PUBSUB

/**
 * .. _pubsub:
 *
 * PubSub
 * ======
 *
 * In PubSub the participating OPC UA Applications take their roles as
 * Publishers and Subscribers. Publishers are the sources of data, while
 * Subscribers consume that data. Communication in PubSub is message-based.
 * Publishers send messages to a Message Oriented Middleware, without knowledge
 * of what, if any, Subscribers there may be. Similarly, Subscribers express
 * interest in specific types of data, and process messages that contain this
 * data, without knowledge of what Publishers there are.
 *
 * Message Oriented Middleware is software or hardware infrastructure that
 * supports sending and receiving messages between distributed systems. OPC UA
 * PubSub supports two different Message Oriented Middleware variants, namely
 * the broker-less form and broker-based form. A broker-less form is where the
 * Message Oriented Middleware is the network infrastructure that is able to
 * route datagram-based messages. Subscribers and Publishers use datagram
 * protocols like UDP. In a broker-based form, the core component of the Message
 * Oriented Middleware is a message Broker. Subscribers and Publishers use
 * standard messaging protocols like AMQP or MQTT to communicate with the
 * Broker.
 *
 * This makes PubSub suitable for applications where location independence
 * and/or scalability are required.
 *
 * The Publish/Subscribe (PubSub) extension for OPC UA enables fast and
 * efficient 1:m communication. The PubSub extension is protocol agnostic and
 * can be used with broker based protocols like MQTT and AMQP or brokerless
 * implementations like UDP-Multicasting.
 *
 * The figure below shows how the PubSub components are related.
 * The PubSub Tutorials have more examples about the API usage::
 *
 *  ┌────────┐
 *  │ Server │
 *  └────────┘
 *    │  │
 *    │  │  ┌────────────────────────┐
 *    │  └─>│ PubSubPublishedDataSet │<─────────┐
 *    │     └────────────────────────┘          │
 *    │       │                                 │
 *    │       │    ┌──────────────┐             │
 *    │       └───>│ DataSetField │             │
 *    │            └──────────────┘             │
 *    │                                         │
 *    │     ┌──────────────────┐                │
 *    └────>│ PubSubConnection │                │
 *          └──────────────────┘                │
 *            │  │                              │
 *            │  │    ┌─────────────┐           │
 *            │  └───>│ WriterGroup │           │
 *            │       └─────────────┘           │
 *            │         │                       │
 *            │         │    ┌───────────────┐  │
 *            │         └───>│ DataSetWriter │<─┘
 *            │              └───────────────┘
 *            │
 *            │    ┌─────────────┐
 *            └───>│ ReaderGroup │
 *                 └─────────────┘
 *                   │
 *                   │    ┌───────────────┐
 *                   └───>│ DataSetReader │
 *                        └───────────────┘
 *                          │
 *                          │    ┌───────────────────┐
 *                          └───>│ SubscribedDataSet │
 *                               └───────────────────┘
 *                                 │
 *                                 │    ┌─────────────────────────┐
 *                                 ├───>│ TargetVariablesDataType │
 *                                 │    └─────────────────────────┘
 *                                 │
 *                                 │    ┌─────────────────────────────────┐
 *                                 └───>│ SubscribedDataSetMirrorDataType │
 *                                      └─────────────────────────────────┘
 *
 * PubSub Information Model Representation
 * ---------------------------------------
 * .. _pubsub_informationmodel:
 *
 * The complete PubSub configuration is available inside the information model.
 * The entry point is the node 'PublishSubscribe', located under the Server
 * node.
 * The standard defines for PubSub no new Service set. The configuration can
 * optionally be done over methods inside the information model.
 * The information model representation of the current PubSub configuration is
 * generated automatically. This feature can be enabled/disabled by changing the
 * UA_ENABLE_PUBSUB_INFORMATIONMODEL option.
 *
 * When a session configures a mapping, it needs read access to the published
 * source attribute or write access to an existing subscribed target. A method
 * that creates a new target uses the session's AddNodes permissions. Mappings
 * remain active after the configuring session closes.
 *
 * Execution sessions
 * ------------------
 * A component's ``sessionId`` determines whose permissions apply to sampling,
 * target writes and offset table computation. Manual publishing and packet
 * injection use the same sessions as timer and transport callbacks.
 *
 * For each operation, the server starts at the component performing it and
 * uses the first activated session it finds in this order.
 *
 * 1. DataSetWriter or DataSetReader
 * 2. Linked PublishedDataSet or SubscribedDataSet, if any
 * 3. WriterGroup or ReaderGroup
 * 4. PubSubConnection
 *
 * ``UA_NODEID_NULL`` (the default) means inherit. The server skips unknown,
 * inactive, closed and expired sessions. If none applies, it uses the session
 * at the top of the stack when the operation began. For background work this
 * is normally the admin session. An access denial never triggers fallback.
 *
 * .. warning::
 *    Closing or expiring a restricted session can leave background operations
 *    running with greater permissions, including admin rights. To prevent
 *    this, disable the affected components or assign a suitable long-lived
 *    session before the restricted session ends.
 *
 * Each component resolves its own session on every state change, including
 * explicit enable and disable. Both state callbacks, the state machine and
 * any writes of status or fallback values use that session. Changes to
 * ``sessionId`` take effect on the next lookup.
 *
 * Management checks and ``componentLifecycleCallback`` use the caller's
 * session. Configuring a component does not assign that session. Authorize
 * callers before letting them trigger operations that may run with greater
 * permissions or return sampled data.
 *
 * For a long-lived session, use ``UA_Server_createSession``. PubSub copies
 * only the id. It neither keeps the session alive nor serializes the id.
 *
 * PublisherId
 * -----------
 * Valid PublisherId types are defined in Part 14, 7.2.2.2.2 NetworkMessage. The
 * PublisherId is sometimes encoded as a variant in the standard (e.g. in some
 * configuration structures). We do however use our own tagged-union structure
 * where we can. */

typedef enum {
    UA_PUBLISHERIDTYPE_BYTE   = 0, /* 000 Byte (default) */
    UA_PUBLISHERIDTYPE_UINT16 = 1, /* 001 UInt16 */
    UA_PUBLISHERIDTYPE_UINT32 = 2, /* 010 UInt32 */
    UA_PUBLISHERIDTYPE_UINT64 = 3, /* 011 UInt64 */
    UA_PUBLISHERIDTYPE_STRING = 4  /* 100 String */
} UA_PublisherIdType;

typedef struct {
    UA_PublisherIdType idType;
    union {
        UA_Byte byte;
        UA_UInt16 uint16;
        UA_UInt32 uint32;
        UA_UInt64 uint64;
        UA_String string;
    } id;
} UA_PublisherId;

UA_EXPORT UA_StatusCode
UA_PublisherId_copy(const UA_PublisherId *src, UA_PublisherId *dst);

UA_EXPORT void
UA_PublisherId_clear(UA_PublisherId *p);

/* The variant must contain a scalar of the five possible identifier types */
UA_EXPORT UA_StatusCode
UA_PublisherId_fromVariant(UA_PublisherId *p, const UA_Variant *src);

/* Makes a shallow copy (no malloc) in the variant */
UA_EXPORT void
UA_PublisherId_toVariant(const UA_PublisherId *p, UA_Variant *dst);

/**
 * PubSub Components
 * -----------------
 * A PubSubComponent is either a PubSubConnection, DataSetReader, ReaderGroup,
 * DataSetWriter, WriterGroup, PublishedDataSet or SubscribedDataSet. The
 * PubSubComponents are represented in the information model (if that is enabled
 * for the server). In the C-API they are identified by a unique NodeId that is
 * assigned during creation. */

typedef enum  {
    UA_PUBSUBCOMPONENT_CONNECTION  = 0,
    UA_PUBSUBCOMPONENT_WRITERGROUP  = 1,
    UA_PUBSUBCOMPONENT_DATASETWRITER  = 2,
    UA_PUBSUBCOMPONENT_READERGROUP  = 3,
    UA_PUBSUBCOMPONENT_DATASETREADER  = 4,
    UA_PUBSUBCOMPONENT_PUBLISHEDDATASET  = 5,
    UA_PUBSUBCOMPONENT_SUBSCRIBEDDDATASET = 6
} UA_PubSubComponentType;

/**
 * The datasets are static "configuration containers". The other
 * PubSubComponents are active and have a state machine governing their runtime
 * behavior and state transitions. The state machine API (in C and in the
 * information model) exposes only ``_enable`` and ``_disable`` methods for the
 * different PubSubComponents. Their actual state is more detailed and emerges
 * from the internal behavior. This ``UA_PubSubState`` defines five possible
 * states, part 14 contains a diagram for the possible state transitions:
 *
 * - DISABLED
 * - PAUSED
 * - OPERATIONAL
 * - ERROR
 * - PREOPERATIONAL
 *
 * In open62541 we classify all PubSubStates as either *enabled* or *disabled*.
 * The disabled states are DISABLED and ERROR. These need to be manually enabled
 * to trigger a state change. All other states are enabled and "want to become
 * OPERATIONAL". The state machine triggers internally to automatically reach
 * the OPERATIONAL state when the external conditions allow it. The
 * PREOPERATIONAL state indicates that necessary measures to become OPERATIONAL
 * have been taken, but the OPERATIONAL state has not yet been achieved. For
 * example, a group with message security waits for its first security key and
 * a DataSetReader waits for a compatible key frame. A heartbeat is a key frame
 * for a reader with no fields and no targets.
 *
 * A successful add registers the configuration and returns the component
 * identifier if requested. Once the entire hierarchy is accepted, the server
 * applies the enabled flags from parents to children. Activation failures
 * leave the configuration registered. Inspect the component states or use
 * the state change callback to observe the outcome. To obtain an activation
 * status code directly, add the component disabled and enable it explicitly.
 *
 * Notably, the state machines of the PubSubComponents are cascading. That is,
 * the state depends on the state of the parent component. For example, an
 * OPERATIONAL WriterGroup becomes PAUSED when its parent PubSubConnection goes
 * to DISABLED. The PAUSED WriterGroup automatically returns to OPERATIONAL once
 * the parent PubSubConnection becomes OPERATIONAL again. */

/* Enable PubSub globally and enable components from the leaves up,
 * visiting readers before writers on each connection. Before the EventLoop
 * starts, enabled components wait in PAUSED. After manager startup succeeds,
 * attempt every component and return the first failure, including failures
 * during propagation to children, or Good if all succeeded. Call this function
 * again after a server restart. */
UA_EXPORT UA_StatusCode UA_THREADSAFE
UA_Server_enableAllPubSubComponents(UA_Server *server);

/* Disable PubSub globally until explicitly enabled again or a new
 * configuration is loaded. Components are disabled in the following order:
 * DataSetReader, ReaderGroups, DataSetWriter, WriterGroups, PubSubConnections.
 *
 * A timeout might occur if the writers are disabled before the readers
 * in case of a loopback configuration on the same server.
 * So disable the reader side before the writer side.
 */
UA_EXPORT void UA_THREADSAFE
UA_Server_disableAllPubSubComponents(UA_Server *server);

/**
 * PubSub Custom State Machine
 * ---------------------------
 * Connections, groups, writers and readers share the configuration fields
 * below. Leave customStateMachine NULL to use the default EventLoop resources.
 * For example, a realtime application can supply its own state machine to
 * manage sockets and periodic callbacks outside the server's EventLoop.
 *
 * The callback runs in the component's execution session. It receives the
 * requested ``targetState`` and the current state in ``*state``. Store the
 * resulting state there. On failure, set it to Error and return a bad
 * status code.
 * Each state machine manages only its own component. The server notifies the
 * application of state changes and then re-evaluates the children.
 *
 * While a DataSetReader is PreOperational, each compatible key frame runs
 * its state machine again. The message is delivered only if the reader and
 * its ReaderGroup are Operational afterwards. Otherwise it is discarded.
 *
 * Removal requires a successful transition to Disabled. If the state machine
 * fails, removal returns its error. If a callback redirects the transition
 * and leaves the component in another state, removal returns BadInvalidState.
 * The hierarchy remains registered. Components already disabled stay
 * disabled. Retry explicitly after resolving the failure.
 *
 * Changes from Callbacks
 * ^^^^^^^^^^^^^^^^^^^^^^
 * Callbacks can use the entire PubSub API. This includes the value sources of
 * sampled and written variables. Components can change their state and be added,
 * removed and reconfigured.
 *
 * - A removed component can no longer be found or enabled once the call returns.
 * - An added component takes part from the next message on.
 * - The message of a DataSetWriter is only sent if the writer is still
 *   Operational then. If it was reconfigured, the message can have old values or
 *   fail with an error.
 * - A WriterGroup that is publishing cannot be published again. This returns
 *   BadInvalidState.
 * - Nested calls are limited by the depth of the session stack. Beyond that, the
 *   operation fails with BadTooManyOperations and the component goes to Error.
 *
 * As always, a DataSetWriter or DataSetReader can only be removed while its
 * group is disabled. A state machine cannot remove its own component or the
 * parents. This returns BadInvalidState.
 *
 * A registration callback can configure the new component and add children. Use
 * the configuration's enabled flag to request activation. State requests on
 * components still being registered and their removal return BadInvalidState. */

typedef UA_StatusCode
(*UA_PubSubStateMachine)(UA_Server *server, UA_NodeId componentId,
                         void *componentContext, UA_PubSubState *state,
                         UA_PubSubState targetState);

#define UA_PUBSUBCOMPONENT_COMMON                                     \
    UA_String name; /* For logging and in the information model */    \
    void *context;  /* Custom pointer forwarded to callbacks */       \
    UA_NodeId sessionId; /* Optional execution session */             \
    UA_Boolean enabled; /* Component is auto-enabled at creation */   \
    UA_PubSubStateMachine customStateMachine;

/* Retained for applications declaring their own context and callback pair. */
#define UA_PUBSUB_COMPONENT_CONTEXT                                   \
    void *context;                                                    \
    UA_PubSubStateMachine customStateMachine;

/**
 * Global PubSub Configuration
 * ---------------------------
 * The following PubSub configuration structure is part of the server-config.
 * It configures behavior that is valid for all PubSubComponents. */

typedef struct {
    /* Called in the caller's session when adding or removing a connection,
     * WriterGroup, ReaderGroup, DataSetWriter or DataSetReader, including via
     * information model methods. PublishedDataSets and standalone
     * SubscribedDataSets have no lifecycle callback.
     *
     * Return any status other than UA_STATUSCODE_GOOD to abort. Removal
     * asks for all affected components before disabling any of them.
     * If one of them is vetoed, all remain registered. The removal has to be
     * requested again. On success the components can no longer be found once
     * the call returns, even if transport channels are still closing.
     *
     * During creation, inspect or change the configuration with _getConfig and
     * _updateConfig. Reader targets are installed before this callback.
     * Automatic activation uses the enabled flag in the configuration left by
     * the callback. Children added here remain disabled and cannot be removed
     * until the enclosing registration succeeds. A veto discards the new
     * hierarchy without running state machines or removal callbacks. Acquire
     * operational resources in the state machine, after registration. */
    UA_StatusCode
    (*componentLifecycleCallback)(UA_Server *server, const UA_NodeId id,
                                  const UA_PubSubComponentType componentType,
                                  UA_Boolean remove);

    /* Called in the component's execution session before the state machine
     * runs. Change *targetState to redirect the transition, for example to
     * prevent enabling a component that is not ready. The callback can also
     * update the configuration of a disabled component. */
    void (*beforeStateChangeCallback)(UA_Server *server, const UA_NodeId id,
                                      UA_PubSubState *targetState);

    /* Called in the same execution session if the component changed state.
     * The status code gives the reason for the change. */
    void (*stateChangeCallback)(UA_Server *server, const UA_NodeId id,
                                UA_PubSubState state, UA_StatusCode status);

    UA_Boolean enableDeltaFrames;

#ifdef UA_ENABLE_PUBSUB_INFORMATIONMODEL
    UA_Boolean enableInformationModelMethods;
#endif

    /* PubSub security policies */
    size_t securityPoliciesSize;
    UA_PubSubSecurityPolicy *securityPolicies;
} UA_PubSubConfiguration;

/**
 * PubSub Component Metadata
 * -------------------------
 * The following functions operate on connections, groups, readers and writers. */

/* Get the component-type enum from the identifier */
UA_EXPORT UA_StatusCode UA_THREADSAFE
UA_Server_getPubSubComponentType(UA_Server *server, UA_NodeId componentId,
                                 UA_PubSubComponentType *outType);

/* Get the parent of a PubSubComponent (PubSubConnections have no parent).
 * Returns a deep copy of the parent's NodeId. */
UA_EXPORT UA_StatusCode UA_THREADSAFE
UA_Server_getPubSubComponentParent(UA_Server *server, UA_NodeId componentId,
                                   UA_NodeId *outParent);

/* Get the list of child-components. Allocates the output array. For
 * PubSubConnections, both the ReaderGroups and WriterGroups attached to it are
 * returned. */
UA_EXPORT UA_StatusCode UA_THREADSAFE
UA_Server_getPubSubComponentChildren(UA_Server *server, UA_NodeId componentId,
                                     size_t *outChildrenSize,
                                     UA_NodeId **outChildren);

/**
 * PubSubConnection
 * ----------------
 * PubSubConnections are the abstraction between the concrete transport protocol
 * and the PubSub functionality. It is possible to create multiple
 * PubSubConnections with (possibly) different transport protocols at
 * runtime. */

typedef struct {
    UA_PUBSUBCOMPONENT_COMMON
    /* Configuration parameters from PubSubConnectionDataType */
    UA_PublisherId publisherId;
    UA_String transportProfileUri;
    UA_Variant address;
    UA_KeyValueMap connectionProperties;    /* Stored, but not evaluated */
    UA_Variant connectionTransportSettings; /* Stored, but not evaluated */
} UA_PubSubConnectionConfig;

UA_EXPORT UA_StatusCode
UA_PubSubConnectionConfig_copy(const UA_PubSubConnectionConfig *src,
                               UA_PubSubConnectionConfig *dst);

UA_EXPORT void
UA_PubSubConnectionConfig_clear(UA_PubSubConnectionConfig *cfg);

/* Add a PubSub connection to the server. The connectionId can be NULL. If
 * defined, it is set to the NodeId of the created PubSubConnection.
 *
 * Shared channels belong to the connection. An operational connection
 * can retain a shared listener or send channel after the last group is
 * removed or its activation fails. Disable the connection to close them. */
UA_StatusCode UA_EXPORT UA_THREADSAFE
UA_Server_addPubSubConnection(UA_Server *server,
                              const UA_PubSubConnectionConfig *connectionConfig,
                              UA_NodeId *connectionId);

UA_EXPORT UA_StatusCode UA_THREADSAFE
UA_Server_enablePubSubConnection(UA_Server *server,
                                 const UA_NodeId connectionId);

UA_EXPORT UA_StatusCode UA_THREADSAFE
UA_Server_disablePubSubConnection(UA_Server *server,
                                  const UA_NodeId connectionId);

/* Manually "inject" a packet as if it had been received by the
 * PubSubConnection. This is intended to be used in combination with a custom
 * state machine where sockets (connections) are handled by user code.
 * Packets that arrive while the connection processes another packet wait until
 * this is done. They are processed in arrival order before the outer call
 * returns. To bound callback feedback, up to 16 packets can wait per outer call.
 * Excess packets and packets whose caller session has ended before delivery are
 * discarded. Good means the connection was found and dispatch was attempted. It
 * does not guarantee delivery. */
UA_EXPORT UA_StatusCode UA_THREADSAFE
UA_Server_processPubSubConnectionReceive(UA_Server *server,
                                         const UA_NodeId connectionId,
                                         const UA_ByteString packet);

/* Returns a deep copy of the config */
UA_StatusCode UA_EXPORT UA_THREADSAFE
UA_Server_getPubSubConnectionConfig(UA_Server *server,
                                    const UA_NodeId connectionId,
                                    UA_PubSubConnectionConfig *config);

/* The PubSubConnection must be disabled to update the config */
UA_EXPORT UA_StatusCode UA_THREADSAFE
UA_Server_updatePubSubConnectionConfig(UA_Server *server,
                                       const UA_NodeId connectionId,
                                       const UA_PubSubConnectionConfig *config);

/* Deletion of a PubSubConnection removes all "below" WriterGroups and
 * ReaderGroups. */
UA_StatusCode UA_EXPORT UA_THREADSAFE
UA_Server_removePubSubConnection(UA_Server *server,
                                 const UA_NodeId connectionId);

/**
 * PublishedDataSet
 * ----------------
 * The PublishedDataSets (PDS) are containers for the published information. The
 * PDS contain the published variables and meta information. The metadata is
 * commonly autogenerated or given as constant argument as part of the template
 * functions. The template functions are standard defined and intended for
 * configuration tools. You should normally create an empty PDS and call the
 * functions to add new fields. */

typedef enum {
    UA_PUBSUB_DATASET_PUBLISHEDITEMS,
    UA_PUBSUB_DATASET_PUBLISHEDEVENTS, /* Not supported */
    UA_PUBSUB_DATASET_PUBLISHEDITEMS_TEMPLATE,
    UA_PUBSUB_DATASET_PUBLISHEDEVENTS_TEMPLATE /* Not supported */
} UA_PublishedDataSetType;

typedef struct {
    UA_DataSetMetaDataType metaData;
    size_t variablesToAddSize;
    UA_PublishedVariableDataType *variablesToAdd;
} UA_PublishedDataItemsTemplateConfig;

typedef struct {
    UA_NodeId eventNotfier;
    UA_ContentFilter filter;
} UA_PublishedEventConfig;

typedef struct {
    UA_DataSetMetaDataType metaData;
    UA_NodeId eventNotfier;
    size_t selectedFieldsSize;
    UA_SimpleAttributeOperand *selectedFields;
    UA_ContentFilter filter;
} UA_PublishedEventTemplateConfig;

/* Configuration structure for PublishedDataSet */
typedef struct {
    UA_String name;
    UA_PublishedDataSetType publishedDataSetType;
    union {
        /* The UA_PUBSUB_DATASET_PUBLISHEDITEMS has currently no additional
         * members and thus no dedicated config structure.*/
        UA_PublishedDataItemsTemplateConfig itemsTemplate;
        UA_PublishedEventConfig event;
        UA_PublishedEventTemplateConfig eventTemplate;
    } config;

    void *context; /* Context Configuration (PublishedDataSet has no state
                    * machine) */
    UA_NodeId sessionId; /* Optional execution session */
} UA_PublishedDataSetConfig;

void UA_EXPORT
UA_PublishedDataSetConfig_clear(UA_PublishedDataSetConfig *pdsConfig);

typedef struct {
    UA_StatusCode addResult;
    size_t fieldAddResultsSize;     /* Reserved, always zero */
    UA_StatusCode *fieldAddResults; /* Reserved, always NULL */
    UA_ConfigurationVersionDataType configurationVersion;
} UA_AddPublishedDataSetResult;

UA_EXPORT UA_AddPublishedDataSetResult UA_THREADSAFE
UA_Server_addPublishedDataSet(UA_Server *server,
                              const UA_PublishedDataSetConfig *pdsConfig,
                              UA_NodeId *pdsId);

/* Return an owned copy; release it with UA_PublishedDataSetConfig_clear. */
UA_EXPORT UA_StatusCode UA_THREADSAFE
UA_Server_getPublishedDataSetConfig(UA_Server *server, const UA_NodeId pdsId,
                                    UA_PublishedDataSetConfig *config);

/* Update the settings of a disabled dataset in place. Name and NodeId are
 * immutable. Disable attached writers/readers before updating and restore
 * their states afterwards. Updating only the session or context preserves
 * the fields. */
UA_EXPORT UA_StatusCode UA_THREADSAFE
UA_Server_updatePublishedDataSetConfig(UA_Server *server, const UA_NodeId pdsId,
                                       const UA_PublishedDataSetConfig *config);

/* Returns a deep copy of the DataSetMetaData for a specific PDS */
UA_EXPORT UA_StatusCode UA_THREADSAFE
UA_Server_getPublishedDataSetMetaData(UA_Server *server, const UA_NodeId pdsId,
                                      UA_DataSetMetaDataType *metaData);

/* Remove PublishedDataSet, identified by the NodeId. Deletion of PDS removes
 * all contained and linked PDS Fields and the connected DataSetWriters. Returns
 * Bad_ConfigurationError while a connected DataSetWriter is enabled and
 * Bad_InvalidState (without changes) while the WriterGroup of a connected
 * DataSetWriter is enabled. */
UA_StatusCode UA_EXPORT UA_THREADSAFE
UA_Server_removePublishedDataSet(UA_Server *server, const UA_NodeId pdsId);

/**
 * DataSetField
 * ------------
 * The description of published variables is named DataSetField. Each
 * DataSetField contains the selection of one information model node. The
 * DataSetField has additional parameters for the publishing, sampling and error
 * handling process. */

typedef struct {
    /* Not used. See the metadata of the PublishedDataSet. */
    UA_ConfigurationVersionDataType configurationVersion;
    UA_String fieldNameAlias;
    UA_Boolean promotedField;
    UA_PublishedVariableDataType publishParameters;

    UA_UInt32 maxStringLength;
    UA_LocalizedText description;
    /* If dataSetFieldId is not set, the GUID will be generated on adding the
     * field */
    UA_Guid dataSetFieldId;
} UA_DataSetVariableConfig;

typedef enum {
    UA_PUBSUB_DATASETFIELD_VARIABLE,
    UA_PUBSUB_DATASETFIELD_EVENT
} UA_DataSetFieldType;

typedef struct {
    UA_DataSetFieldType dataSetFieldType;
    union {
        /* events need other config later */
        UA_DataSetVariableConfig variable;
    } field;
} UA_DataSetFieldConfig;

void UA_EXPORT
UA_DataSetFieldConfig_clear(UA_DataSetFieldConfig *dataSetFieldConfig);

typedef struct {
    UA_StatusCode result;
    UA_ConfigurationVersionDataType configurationVersion;
} UA_DataSetFieldResult;

/* A PublishedDataSet supports at most 65535 fields, including those supplied
 * by a template. Exceeding this limit returns BadOutOfRange. */
UA_EXPORT UA_DataSetFieldResult UA_THREADSAFE
UA_Server_addDataSetField(UA_Server *server,
                          const UA_NodeId publishedDataSet,
                          const UA_DataSetFieldConfig *fieldConfig,
                          UA_NodeId *fieldId);

/* Returns a deep copy of the config */
UA_EXPORT UA_StatusCode UA_THREADSAFE
UA_Server_getDataSetFieldConfig(UA_Server *server, const UA_NodeId dsfId,
                                UA_DataSetFieldConfig *config);

UA_EXPORT UA_DataSetFieldResult UA_THREADSAFE
UA_Server_removeDataSetField(UA_Server *server, const UA_NodeId dsfId);

/**
 * WriterGroup
 * -----------
 * All WriterGroups are created within a PubSubConnection and automatically
 * deleted if the connection is removed. The WriterGroup is primary used as
 * container for :ref:`dsw` and network message settings. The WriterGroup can be
 * imagined as producer of the network messages. The creation of network
 * messages is controlled by parameters like the publish interval, which is e.g.
 * contained in the WriterGroup. */

typedef enum {
    UA_PUBSUB_ENCODING_UADP = 0,
    UA_PUBSUB_ENCODING_JSON
} UA_PubSubEncodingType;

typedef struct {
    UA_PUBSUBCOMPONENT_COMMON
    UA_UInt16 writerGroupId;
    UA_Duration publishingInterval;
    UA_Double keepAliveTime;
    UA_Byte priority; /* Stored, but not evaluated */
    UA_ExtensionObject transportSettings;
    UA_ExtensionObject messageSettings;

    /* The group properties are a key-value map whose members are defined in
     * future versions of the OPC UA standard. We prefix the non-standard fields
     * defined for open62541 with __.
     *
     * 0:__publish-basetime [datetime]: Defines the basetime for the cyclic
     *     publishing interval. This also sets the timer policy
     *     UA_TIMERPOLICY_BASETIME for the publishing interval. The basetime uses
     *     the EventLoop's monotonic clock, in the same units as dateTime_nowMonotonic.
     */
    UA_KeyValueMap groupProperties;

    /* Explicit DataSetWriter message settings must match this encoder.
     * To switch encodings, clear the disabled writers' message settings
     * first. Empty settings inherit the group encoding. */
    UA_PubSubEncodingType encodingMimeType;

    /* non std. config parameter. maximum count of embedded DataSetMessage in
     * one NetworkMessage. Zero means one message. Not used for writers with a
     * networkMessageNumber. */
    UA_UInt16 maxEncapsulatedDataSetMessageCount;

    /* Security Configuration
     * Message are encrypted if a SecurityPolicy is configured and the
     * securityMode set accordingly. The symmetric key is a runtime information
     * and has to be set via UA_Server_setWriterGroupEncryptionKeys. */
    UA_MessageSecurityMode securityMode; /* via the UA_WriterGroupDataType */
    UA_PubSubSecurityPolicy *securityPolicy;
    UA_String securityGroupId;

    UA_UInt32 maxNetworkMessageSize; /* No limit if zero */

    /* Stored, but not evaluated. The header layout results from the content
     * masks in the messageSettings. */
    size_t securityKeyServicesSize;
    UA_EndpointDescription *securityKeyServices;
    size_t localeIdsSize;
    UA_String *localeIds;
    UA_String headerLayoutUri;
} UA_WriterGroupConfig;

void UA_EXPORT
UA_WriterGroupConfig_clear(UA_WriterGroupConfig *writerGroupConfig);

UA_EXPORT UA_StatusCode UA_THREADSAFE
UA_Server_addWriterGroup(UA_Server *server, const UA_NodeId connection,
                         const UA_WriterGroupConfig *writerGroupConfig,
                         UA_NodeId *wgId);

/* Returns a deep copy of the config */
UA_EXPORT UA_StatusCode UA_THREADSAFE
UA_Server_getWriterGroupConfig(UA_Server *server, const UA_NodeId wgId,
                               UA_WriterGroupConfig *config);

/* The WriterGroup must be disabled to update the config */
UA_EXPORT UA_StatusCode UA_THREADSAFE
UA_Server_updateWriterGroupConfig(UA_Server *server, const UA_NodeId wgId,
                                  const UA_WriterGroupConfig *config);

UA_EXPORT UA_StatusCode UA_THREADSAFE
UA_Server_getWriterGroupState(UA_Server *server, const UA_NodeId wgId,
                              UA_PubSubState *state);

/* Sample all Operational writers before sending. The message of a writer is only
 * sent, including promoted fields, if the writer is still Operational then.
 * Re-enabling a writer requests a fresh key frame.
 * Returns BadInvalidState if called from a callback while the same WriterGroup
 * is publishing. Other WriterGroups can be published.
 * Good does not guarantee transmission. At transport handoff the publication
 * timestamp and applicable sequence numbers advance. A send error forces a
 * fresh key frame on recovery without rolling back those numbers. */
UA_EXPORT UA_StatusCode UA_THREADSAFE
UA_Server_triggerWriterGroupPublish(UA_Server *server,
                                    const UA_NodeId wgId);

UA_EXPORT UA_StatusCode UA_THREADSAFE
UA_Server_getWriterGroupLastPublishTimestamp(UA_Server *server,
                                             const UA_NodeId wgId,
                                             UA_DateTime *timestamp);

/* Remove the group and its DataSetWriters */
UA_EXPORT UA_StatusCode UA_THREADSAFE
UA_Server_removeWriterGroup(UA_Server *server, const UA_NodeId wgId);

UA_EXPORT UA_StatusCode UA_THREADSAFE
UA_Server_enableWriterGroup(UA_Server *server, const UA_NodeId wgId);

UA_EXPORT UA_StatusCode UA_THREADSAFE
UA_Server_disableWriterGroup(UA_Server *server, const UA_NodeId wgId);

/* Set the group key for the message encryption */
UA_StatusCode UA_EXPORT UA_THREADSAFE
UA_Server_setWriterGroupEncryptionKeys(UA_Server *server, const UA_NodeId wgId,
                                       UA_UInt32 securityTokenId,
                                       const UA_ByteString signingKey,
                                       const UA_ByteString encryptingKey,
                                       const UA_ByteString keyNonce);

/**
 * .. _dsw:
 *
 * DataSetWriter
 * -------------
 * The DataSetWriters are the glue between the WriterGroups and the
 * PublishedDataSets. The DataSetWriter contain configuration parameters and
 * flags which influence the creation of DataSet messages. These messages are
 * encapsulated inside the network message. The DataSetWriter must be linked
 * with an existing PublishedDataSet and be contained within a WriterGroup.
 *
 * The ``UadpDataSetWriterMessageDataType`` in the ``messageSettings`` can define
 * where the DataSetMessage is placed. Zero leaves the choice to the server.
 *
 * - ``networkMessageNumber``: Number of the NetworkMessage within the
 *   PublishingInterval, starting at one. Writers with the same number share the
 *   NetworkMessage, regardless of ``maxEncapsulatedDataSetMessageCount``.
 * - ``dataSetOffset``: Position in bytes from the beginning of the
 *   NetworkMessage. Not used with a payload header.
 * - ``configuredSize``: Size in bytes. Shorter messages are padded with zeros.
 *   Without a size, a message can use the space up to the next
 *   ``dataSetOffset``.
 *
 * A message that is too large is replaced by zeros, which mark it as invalid.
 * This also happens at the ``dataSetOffset`` of a writer that is disabled or has
 * nothing to send, unless no writer of the group has anything to send.
 *
 * The WriterGroup goes to ``Error`` when it publishes with contradicting
 * settings, for example if messages overlap. */

typedef struct {
    UA_PUBSUBCOMPONENT_COMMON
    UA_UInt16 dataSetWriterId;
    UA_DataSetFieldContentMask dataSetFieldContentMask;
    UA_UInt32 keyFrameCount; /* Maximum publishing intervals between key
                              * frames, including intervals without data. */
    UA_ExtensionObject messageSettings;
    UA_ExtensionObject transportSettings;
    UA_String dataSetName;
    UA_KeyValueMap dataSetWriterProperties; /* Stored, but not evaluated */
} UA_DataSetWriterConfig;

void UA_EXPORT
UA_DataSetWriterConfig_clear(UA_DataSetWriterConfig *pdsConfig);

/* Add a new DataSetWriter to an existing WriterGroup. The DataSetWriter must be
 * coupled with a PublishedDataSet on creation.
 *
 * Part 14, 7.1.5.2.1 defines: The link between the PublishedDataSet and
 * DataSetWriter shall be created when an instance of the DataSetWriterType is
 * created. */
UA_EXPORT UA_StatusCode UA_THREADSAFE
UA_Server_addDataSetWriter(UA_Server *server,
                           const UA_NodeId writerGroup, const UA_NodeId dataSet,
                           const UA_DataSetWriterConfig *dataSetWriterConfig,
                           UA_NodeId *dswId);

/* Returns a deep copy of the config */
UA_EXPORT UA_StatusCode UA_THREADSAFE
UA_Server_getDataSetWriterConfig(UA_Server *server, const UA_NodeId dswId,
                                 UA_DataSetWriterConfig *config);

/* The DataSetWriter must be disabled to update the config */
UA_EXPORT UA_StatusCode UA_THREADSAFE
UA_Server_updateDataSetWriterConfig(UA_Server *server, const UA_NodeId dswId,
                                    const UA_DataSetWriterConfig *config);

UA_EXPORT UA_StatusCode UA_THREADSAFE
UA_Server_enableDataSetWriter(UA_Server *server, const UA_NodeId dswId);

UA_EXPORT UA_StatusCode UA_THREADSAFE
UA_Server_disableDataSetWriter(UA_Server *server, const UA_NodeId dswId);

UA_EXPORT UA_StatusCode UA_THREADSAFE
UA_Server_getDataSetWriterState(UA_Server *server, const UA_NodeId dswId,
                                UA_PubSubState *state);

/* The WriterGroup must be disabled */
UA_EXPORT UA_StatusCode UA_THREADSAFE
UA_Server_removeDataSetWriter(UA_Server *server, const UA_NodeId dswId);

/**
 * SubscribedDataSet
 * -----------------
 * With the OPC UA Part 14 1.0.5, the concept of StandaloneSubscribedDataSet
 * (SSDS) was introduced. The SSDS is the counterpart to the PublishedDataSet
 * and has its own lifecycle. The SSDS can be connected to exactly one
 * DataSetReader. In general, the SSDS is optional and a DataSetReader can still
 * be defined without referencing a SSDS.
 *
 * The SubscribedDataSet has two sub-types called the TargetVariablesType and
 * SubscribedDataSetMirrorType. SubscribedDataSetMirrorType is currently not
 * supported. SubscribedDataSet is set to TargetVariablesType and then the list
 * of target Variables are created in the Subscriber AddressSpace.
 * TargetVariables are a list of variables that are to be added in the
 * Subscriber AddressSpace. It defines a list of Variable mappings between
 * received DataSet fields and added Variables in the Subscriber
 * AddressSpace. */

typedef enum {
    UA_PUBSUB_SDS_TARGET,
    UA_PUBSUB_SDS_MIRROR /* Not supported */
} UA_SubscribedDataSetType;

typedef struct {
    UA_String name;
    UA_SubscribedDataSetType subscribedDataSetType;
    union {
        /* DataSetMirror is currently not implemented */
        UA_TargetVariablesDataType target;
    } subscribedDataSet;
    UA_DataSetMetaDataType dataSetMetaData;

    void *context; /* Context Configuration (SubscribedDataSet has no state
                    * machine) */
    UA_NodeId sessionId; /* Optional execution session */
} UA_SubscribedDataSetConfig;

UA_EXPORT void
UA_SubscribedDataSetConfig_clear(UA_SubscribedDataSetConfig *sdsConfig);

/* Readers select a standalone SubscribedDataSet by its non-empty name.
 * A duplicate name returns UA_STATUSCODE_BADBROWSENAMEDUPLICATED.
 * Only UA_PUBSUB_SDS_TARGET is supported. Provide one target variable
 * per metadata field on both creation and update. */
UA_EXPORT UA_StatusCode UA_THREADSAFE
UA_Server_addSubscribedDataSet(UA_Server *server,
                               const UA_SubscribedDataSetConfig *sdsConfig,
                               UA_NodeId *sdsId);

UA_EXPORT UA_StatusCode UA_THREADSAFE
UA_Server_removeSubscribedDataSet(UA_Server *server, const UA_NodeId sdsId);

/* Return an owned copy; release it with UA_SubscribedDataSetConfig_clear. */
UA_EXPORT UA_StatusCode UA_THREADSAFE
UA_Server_getSubscribedDataSetConfig(UA_Server *server, const UA_NodeId sdsId,
                                     UA_SubscribedDataSetConfig *config);

/* Disable the attached reader before updating. Changing only the session or
 * context preserves reader-specific targets and history. Changing metadata
 * or targets replaces the reader's mapping with the DataSet's mapping. */
UA_EXPORT UA_StatusCode UA_THREADSAFE
UA_Server_updateSubscribedDataSetConfig(UA_Server *server, const UA_NodeId sdsId,
                                        const UA_SubscribedDataSetConfig *config);

/**
 * DataSetReader
 * -------------
 * DataSetReader can receive NetworkMessages with the DataSetMessage
 * of interest sent by the Publisher. DataSetReaders represent
 * the configuration necessary to receive and process DataSetMessages
 * on the Subscriber side. DataSetReader must be linked with a
 * SubscribedDataSet and be contained within a ReaderGroup.
 *
 * Reader States
 * ~~~~~~~~~~~~~
 * A DataSetReader is either disabled (``Disabled``, ``Error``) or enabled
 * (``Paused``, ``PreOperational``, ``Operational``). A disabled reader starts
 * again only when it is explicitly enabled. An enabled reader moves between
 * its three states on its own. It is ``Paused`` while its ReaderGroup is not
 * running, for example because the connection is down. While the group is
 * running, the reader waits in ``PreOperational`` for a compatible key frame
 * and then becomes ``Operational``. If it receives no new message within the
 * receive timeout, it returns to ``PreOperational`` with the reason
 * ``BadTimeout``. The receive timeout only runs while the reader is
 * ``Operational``. A reader that never receives a key frame stays in
 * ``PreOperational``. Only a failure of the reader itself leads to ``Error``.
 *
 * Whenever the reader is disabled, pauses, fails or returns to
 * ``PreOperational``, each target variable is updated once according to its
 * ``overrideValueHandling``: it keeps the last usable value with an uncertain
 * status, takes the configured override value, or has no value and a bad
 * status. A target with a ``writeIndexRange`` keeps its value in the last case,
 * as the bad status applies to the complete variable. The reader also forgets
 * all senders and needs a new key frame to become ``Operational`` again.
 *
 * Senders and Sequence Numbers
 * ~~~~~~~~~~~~~~~~~~~~~~~~~~~~
 * A reader with a configured publisher id accepts messages from that publisher
 * and messages without a publisher id. Otherwise it accepts messages from
 * every publisher. Each sender, identified by publisher, group and writer id,
 * is checked separately. Older messages and duplicates are ignored and do not
 * count towards the receive timeout. After a gap, delta frames are not applied
 * until the next key frame, but they still show that the sender is alive.
 *
 * A sender without a new message within the receive timeout is forgotten. This
 * is how a restarted publisher is accepted again, even while other senders
 * keep the reader ``Operational``. Without a receive timeout, the reader has
 * to be disabled and enabled. Groups with message security additionally need a
 * new key, because their replay protection rejects lower numbers for the
 * current one. */

typedef struct {
    UA_PUBSUBCOMPONENT_COMMON
    UA_PublisherId publisherId; /* Zero-initialized accepts every publisher.
                                 * Zero is not a valid PublisherId. */
    UA_UInt16 writerGroupId; /* Zero accepts every WriterGroup */
    /* Zero accepts any writer id. UADP messages without a payload header have
     * no writer ids. Then the reader finds its message at the dataSetOffset
     * from its messageSettings, counted from the beginning of the
     * NetworkMessage. If no reader of the NetworkMessage has an offset, the
     * messages are assigned in the order in which the readers were created,
     * including disabled readers. This requires messages without padding. */
    UA_UInt16 dataSetWriterId;
    UA_DataSetMetaDataType dataSetMetaData;
    UA_DataSetFieldContentMask dataSetFieldContentMask;
    /* The maximum interval (in milliseconds) between two new messages.
     * No timeout if <= 0.0. See the reader states above. */
    UA_Double messageReceiveTimeout;
    UA_UInt32 keyFrameCount; /* Maximum key-frame period. A value <= 1
                              * accepts key frames only. */
    UA_String headerLayoutUri; /* Stored, but not evaluated */
    UA_KeyValueMap dataSetReaderProperties; /* Stored, but not evaluated */
    UA_ExtensionObject messageSettings;
    UA_ExtensionObject transportSettings;
    UA_SubscribedDataSetType subscribedDataSetType; /* Only UA_PUBSUB_SDS_TARGET */
    union {
        /* TODO: UA_SubscribedDataSetMirrorDataType subscribedDataSetMirror */
        UA_TargetVariablesDataType target;
    } subscribedDataSet;
    /* non std. fields */
    UA_String linkedStandaloneSubscribedDataSetName;
} UA_DataSetReaderConfig;

UA_EXPORT UA_StatusCode
UA_DataSetReaderConfig_copy(const UA_DataSetReaderConfig *src,
                            UA_DataSetReaderConfig *dst);

UA_EXPORT void
UA_DataSetReaderConfig_clear(UA_DataSetReaderConfig *cfg);

/* Get the configuration (deep copy) of the DataSetReader */
UA_EXPORT UA_StatusCode UA_THREADSAFE
UA_Server_getDataSetReaderConfig(UA_Server *server, const UA_NodeId dsrId,
                                 UA_DataSetReaderConfig *config);

UA_EXPORT UA_StatusCode UA_THREADSAFE
UA_Server_getDataSetReaderState(UA_Server *server, const UA_NodeId dsrId,
                                UA_PubSubState *state);

UA_EXPORT UA_StatusCode UA_THREADSAFE
UA_Server_addDataSetReader(UA_Server *server, UA_NodeId readerGroupId,
                           const UA_DataSetReaderConfig *config,
                           UA_NodeId *dsrId);

/* Update a disabled reader. On success the reader waits for a new key
 * frame, with empty sequence and fallback history. A rejected update
 * preserves the previous mapping and history. */
UA_EXPORT UA_StatusCode UA_THREADSAFE
UA_Server_updateDataSetReaderConfig(UA_Server *server,
                                    const UA_NodeId dsrId,
                                    const UA_DataSetReaderConfig *config);

/* The ReaderGroup must be disabled */
UA_EXPORT UA_StatusCode UA_THREADSAFE
UA_Server_removeDataSetReader(UA_Server *server, const UA_NodeId dsrId);

UA_EXPORT UA_StatusCode UA_THREADSAFE
UA_Server_enableDataSetReader(UA_Server *server, const UA_NodeId dsrId);

UA_EXPORT UA_StatusCode UA_THREADSAFE
UA_Server_disableDataSetReader(UA_Server *server, const UA_NodeId dsrId);

/* Replacing targets resets the same history as a full reader update. */
UA_EXPORT UA_StatusCode UA_THREADSAFE
UA_Server_setDataSetReaderTargetVariables(
    UA_Server *server, const UA_NodeId dsrId,
    size_t targetVariablesSize,
    const UA_FieldTargetDataType *targetVariables);

/* Update all target variables according to their overrideValueHandling, in the
 * execution session of the reader. The status has to be Bad. It applies to
 * targets that have neither an override value nor keep the last usable value.
 * All targets are attempted. Returns an error if one of them failed.
 *
 * The built-in state machine does this on its own. A custom state machine can
 * call this function from its callback. It does not change the state of the
 * reader. */
UA_EXPORT UA_StatusCode UA_THREADSAFE
UA_Server_updateDataSetReaderTargetValues(UA_Server *server, const UA_NodeId dsrId,
                                          UA_StatusCode badStatus);

/**
 * ReaderGroup
 * -----------
 * ReaderGroups contain a list of DataSetReaders. All ReaderGroups are
 * created within a PubSubConnection and automatically deleted if the connection
 * is removed. All network message related filters are only available in the
 * DataSetReader.
 *
 * ReaderGroup States
 * ~~~~~~~~~~~~~~~~~~
 * A disabled ReaderGroup is in ``Disabled`` or ``Error``. It starts again only
 * when it is explicitly enabled. An enabled group is in one of three states
 * and moves between them on its own. In ``Paused``, its PubSubConnection is
 * not running. In ``PreOperational``, the group has message security
 * configured and waits for its first security key. In ``Operational``, the
 * group is ready to receive. Only a failure of the group itself leads to
 * ``Error``, for example if its network channel cannot be opened. Received
 * messages, or the lack of them, never change the state of the group. */

typedef struct {
    UA_PUBSUBCOMPONENT_COMMON

    UA_KeyValueMap groupProperties; /* Stored, but not evaluated */

    /* Non std. field. Explicit DataSetReader message settings must match this
     * encoding. To switch encodings, clear the disabled readers' message
     * settings first. Empty settings inherit the group encoding. */
    UA_PubSubEncodingType encodingMimeType;

    UA_ExtensionObject transportSettings;
    UA_ExtensionObject messageSettings; /* Stored, but not evaluated */

    /* Messages are decrypted if a SecurityPolicy is configured and the
     * securityMode set accordingly. The symmetric key is a runtime information
     * and has to be set via UA_Server_setReaderGroupEncryptionKeys. */
    UA_MessageSecurityMode securityMode;
    UA_PubSubSecurityPolicy *securityPolicy;
    UA_String securityGroupId;
    UA_UInt32 maxNetworkMessageSize; /* No limit if zero */

    /* Stored, but not evaluated */
    size_t securityKeyServicesSize;
    UA_EndpointDescription *securityKeyServices;
} UA_ReaderGroupConfig;

void UA_EXPORT
UA_ReaderGroupConfig_clear(UA_ReaderGroupConfig *readerGroupConfig);

/* Get configuration of ReaderGroup (deep copy) */
UA_EXPORT UA_StatusCode UA_THREADSAFE
UA_Server_getReaderGroupConfig(UA_Server *server, const UA_NodeId rgId,
                               UA_ReaderGroupConfig *config);

UA_EXPORT UA_StatusCode UA_THREADSAFE
UA_Server_getReaderGroupState(UA_Server *server, const UA_NodeId rgId,
                              UA_PubSubState *state);

UA_EXPORT UA_StatusCode UA_THREADSAFE
UA_Server_addReaderGroup(UA_Server *server, const UA_NodeId connectionId,
                         const UA_ReaderGroupConfig *config,
                         UA_NodeId *rgId);

/* The ReaderGroup must be disabled to update the config */
UA_EXPORT UA_StatusCode UA_THREADSAFE
UA_Server_updateReaderGroupConfig(UA_Server *server,
                                  const UA_NodeId rgId,
                                  const UA_ReaderGroupConfig *config);

UA_EXPORT UA_StatusCode UA_THREADSAFE
UA_Server_removeReaderGroup(UA_Server *server, const UA_NodeId rgId);

UA_EXPORT UA_StatusCode UA_THREADSAFE
UA_Server_enableReaderGroup(UA_Server *server, const UA_NodeId rgId);

UA_EXPORT UA_StatusCode UA_THREADSAFE
UA_Server_disableReaderGroup(UA_Server *server, const UA_NodeId rgId);

/* Set the group key for the message encryption */
UA_EXPORT UA_StatusCode UA_THREADSAFE
UA_Server_setReaderGroupEncryptionKeys(UA_Server *server,
                                       const UA_NodeId rgId,
                                       UA_UInt32 securityTokenId,
                                       const UA_ByteString signingKey,
                                       const UA_ByteString encryptingKey,
                                       const UA_ByteString keyNonce);

#ifdef UA_ENABLE_PUBSUB_FILE_CONFIG

/**
 * PubSub Configuration
 * --------------------
 * The complete PubSub configuration is a ``UA_PubSubConfiguration2DataType``
 * (Part 14, 6.2.12.4). The functions below get, update, load and save it. They
 * need ``UA_ENABLE_PUBSUB_FILE_CONFIG``, but not the information model. The
 * PubSub Configuration driver (see :doc:`driver_pubsub_configuration`) uses them
 * to give clients access to the configuration.
 *
 * The ``enabled`` flags of the components are the configured ones. They do not
 * change when a component is enabled or disabled at runtime. The top-level flag
 * is the global setting of UA_Server_enableAllPubSubComponents and
 * UA_Server_disableAllPubSubComponents. If it is false, loading the configuration
 * does not enable any component. An update does not change it.
 *
 * Some settings are not part of the configuration. The DataTypes do not name the
 * SecurityPolicy of a group. A group with message security uses the PubSub
 * SecurityPolicy of the server if there is exactly one. Otherwise it is
 * rejected. The DataSetFolders and ExtensionFields of DataSets, the security
 * settings of DataSetReaders, the SecurityGroups and the PubSubKeyPushTargets
 * are ignored. PublishedEvents and the SubscribedDataSetMirror are not
 * supported. A DataSetReader that is linked to a standalone SubscribedDataSet,
 * but has its own targets, is returned with these targets and without the link.
 *
 * PublishedItems templates are returned as ordinary PublishedItems with their
 * current fields. Session ids are not returned. The group properties
 * ``0:__max-encapsulated-dataset-message-count`` and ``0:__reader-encoding`` are
 * reserved for settings that the DataTypes cannot express. */

/* Get the current configuration. The ConfigurationVersion changes whenever the
 * returned content differs from the previous call or the loaded file, except for
 * the top-level enabled flag. Release the configuration with
 * UA_PubSubConfiguration2DataType_clear. */
UA_EXPORT UA_StatusCode UA_THREADSAFE
UA_Server_getPubSubConfiguration(UA_Server *server,
                                 UA_PubSubConfiguration2DataType *config);

/* The output arguments of the CloseAndUpdate Method (Part 14, 9.1.3.7.6) */
typedef struct {
    UA_Boolean changesApplied;

    /* The result for every reference */
    size_t referencesResultsSize;
    UA_StatusCode *referencesResults;

    /* The names and identifiers of the added and matched components that had no
     * name or identifier in the configuration */
    size_t configurationValuesSize;
    UA_PubSubConfigurationValueDataType *configurationValues;

    /* The component for every reference. Null if the operation failed or if the
     * component was removed. */
    size_t configurationObjectsSize;
    UA_NodeId *configurationObjects;
} UA_PubSubConfigurationUpdateResult;

UA_EXPORT void
UA_PubSubConfigurationUpdateResult_clear(UA_PubSubConfigurationUpdateResult *result);

/**
 * Update of Elements
 * ~~~~~~~~~~~~~~~~~~
 * An update adds, matches, modifies and removes individual elements with the
 * rules of the CloseAndUpdate Method (Part 14, 9.1.3.7.6). Every reference
 * selects an element of the configuration by its index and the operation for it.
 * An index that is not used has to be zero. All other elements are ignored,
 * including those below the selected element. Only their name is used to find the
 * parent. The components are identified by their name. A name that is used more
 * than once below the same parent is not found. If the update also adds or
 * matches the parent, this has to succeed.
 *
 * - Elements are removed first. Then DataSets and parents are processed before
 *   their users and children. The order of the references is only relevant for
 *   elements of the same type. There, every operation has to be valid on its own.
 *   For example, two DataSetWriters of a group cannot swap their ids.
 * - ``ElementAdd`` assigns a missing name, PublisherId, WriterGroupId and
 *   DataSetWriterId. A new WriterGroupId or DataSetWriterId has to be unique for
 *   the PublisherId and transport profile. An id from the ReserveIds Method can
 *   only be used by the same session. The C API itself does not check this.
 * - ``ElementMatch`` finds a connection or group with the same settings.
 * - ``ElementModify`` replaces the settings. Fields without a counterpart in the
 *   DataTypes keep their value, for example the context and the custom state
 *   machine. Missing identifiers keep their value as well. A changed ``enabled``
 *   flag also enables or disables the component. The ConfigurationVersion of a
 *   PublishedDataSet always advances if its fields change. The DataSet of a
 *   DataSetWriter cannot be changed. If the DataSetReader or its standalone
 *   SubscribedDataSet is modified, targets that the reader had in addition to the
 *   link are lost.
 * - ``ElementRemove`` includes the children. Removing a DataSet removes its
 *   DataSetWriters or its DataSetReader.
 *
 * Changing a component disables it. Adding and removing writers and readers
 * disables their group. In the end, the components are enabled again, together
 * with the added ones. All other components continue to run.
 *
 * The callbacks of the PubSub configuration are called as usual. So the
 * ``componentLifecycleCallback`` can reject the operation. An update from a
 * callback returns BadInvalidState if it was called during another update, the
 * loading of a configuration or the creation of a component.
 *
 * From the top-level fields, the ``defaultSecurityKeyServices`` are replaced if
 * there are any. The ``configurationProperties`` are merged. A property without
 * a value is deleted. */

/* With requireCompleteUpdate, a failed operation reverts the entire update. The
 * previous configuration is not validated again. The components keep their
 * NodeId and are enabled again. The other references then still have a Good
 * result.
 *
 * Returns Good if the update was processed, even if all operations failed.
 * Returns BadNothingToDo without references. The result can be NULL. Then the
 * first failed operation is returned instead. */
UA_EXPORT UA_StatusCode UA_THREADSAFE
UA_Server_updatePubSubConfiguration(UA_Server *server,
                                    const UA_PubSubConfiguration2DataType *config,
                                    size_t referencesSize,
                                    const UA_PubSubConfigurationRefDataType *references,
                                    UA_Boolean requireCompleteUpdate,
                                    UA_PubSubConfigurationUpdateResult *result);

/**
 * Configuration File
 * ~~~~~~~~~~~~~~~~~~
 * The binary format of the file is defined in Part 5, 12.36. The file lists the
 * namespaces of the server. All of them need to have the same index when the file
 * is read. Only loading a complete configuration ignores the first entry, which
 * is the namespace of the local application. So several servers can load the
 * same file. */

/* Load a file, replacing the current configuration. Disable all components with
 * UA_Server_disableAllPubSubComponents before loading. Loading returns
 * BadInvalidState while the PubSub driver is still stopping. Wait for its
 * channels to close first.
 *
 * First the old configuration is removed. Then all new components are
 * registered. If this fails, the incomplete new configuration is discarded and
 * the old one is not restored. Last, the enabled components are activated from
 * parents to children. Children of disabled parents wait in PAUSED. Activation
 * errors only show up in the component states.
 *
 * Also reads files with the older PubSubConfigurationDataType. */
UA_EXPORT UA_StatusCode UA_THREADSAFE
UA_Server_loadPubSubConfigFromByteString(UA_Server *server,
                                         const UA_ByteString buffer);

/* Save the current configuration as a file. Logs a warning for secured groups
 * whose SecurityPolicy would not be selected when the file is loaded. */
UA_EXPORT UA_StatusCode UA_THREADSAFE
UA_Server_writePubSubConfigurationToByteString(UA_Server *server,
                                               UA_ByteString *buffer);

/* Decode a file without changing the server, for example to update individual
 * elements from it. Returns BadTypeMismatch if the content is not a
 * PubSubConfiguration2DataType with the namespaces of this server. */
UA_EXPORT UA_StatusCode UA_THREADSAFE
UA_Server_decodePubSubConfiguration(UA_Server *server, const UA_ByteString file,
                                    UA_PubSubConfiguration2DataType *config);

#endif /* UA_ENABLE_PUBSUB_FILE_CONFIG */

#ifdef UA_ENABLE_PUBSUB_SKS

/**
 * SecurityGroup
 * -------------
 * A SecurityGroup is an abstraction that represents the message security
 * settings and security keys for a subset of NetworkMessages exchanged between
 * Publishers and Subscribers. The SecurityGroup objects are created on a
 * Security Key Service (SKS). The SKS manages the access to the keys based on
 * the role permission for a user assigned to a SecurityGroup Object. A
 * SecurityGroup is identified with a unique identifier called the
 * SecurityGroupId. It is unique within the SKS.
 *
 * .. note:: The access to the SecurityGroup and therefore the securitykeys
 *           managed by SKS requires management of Roles and Permissions in the
 *           SKS. The Role Permission model is not supported at the time of
 *           writing. However, the access control plugin can be used to create
 *           and manage role permission on SecurityGroup object. */
typedef struct {
    UA_String securityGroupName;
    UA_Duration keyLifeTime;
    UA_String securityPolicyUri;
    UA_UInt32 maxFutureKeyCount;
    UA_UInt32 maxPastKeyCount;
} UA_SecurityGroupConfig;

/* Creates a SecurityGroup object and add it to the list in PubSub Manager. If
 * the information model is enabled then the SecurityGroup object Node is also
 * created in the server. A keyStorage with initial list of keys is created with
 * a SecurityGroup. A callback is added to new SecurityGroup which updates the
 * keys periodically at each KeyLifeTime expire.
 *
 * @param server The server instance
 * @param securityGroupFolderNodeId The parent node of the SecurityGroup. It
 *        must be of SecurityGroupFolderType
 * @param securityGroupConfig The security settings of a SecurityGroup
 * @param securityGroupNodeId The output nodeId of the new SecurityGroup
 * @return UA_StatusCode The return status code */
UA_EXPORT UA_StatusCode UA_THREADSAFE
UA_Server_addSecurityGroup(UA_Server *server,
                           UA_NodeId securityGroupFolderNodeId,
                           const UA_SecurityGroupConfig *securityGroupConfig,
                           UA_NodeId *securityGroupNodeId);

/* Removes the SecurityGroup from PubSub Manager. It removes the KeyStorage
 * associated with the SecurityGroup from the server.
 *
 * @param server The server instance
 * @param securityGroup The nodeId of the securityGroup to be removed
 * @return UA_StatusCode The returned status code. */
UA_EXPORT UA_StatusCode UA_THREADSAFE
UA_Server_removeSecurityGroup(UA_Server *server,
                              const UA_NodeId securityGroup);

/* This is a repeated callback which is triggered on each iteration of SKS Pull
 * request. The server uses this callback to notify user about the status of
 * current Pull request iteration. The period is calculated based on the
 * KeylifeTime of specified in the SecurityGroup object node on the SKS server.
 *
 * @param server The server instance managing the publisher/subscriber.
 * @param sksPullRequestStatus The current status of sks pull request.
 * @param context The pointer to user defined data passed to this callback. */
typedef void
(*UA_Server_sksPullRequestCallback)(UA_Server *server,
                                    UA_StatusCode sksPullRequestStatus,
                                    void* context);

/* Sets the SKS client config used to call the GetSecurityKeys Method on SKS and
 * get the initial set of keys for a SecurityGroupId and adds timedCallback for
 * the next GetSecurityKeys method Call. This uses async Client API for SKS Pull
 * request. The SKS Client instance is created and destroyed at runtime on each
 * iteration of SKS Pull request by the server. The key Rollover mechanism will
 * check if the new keys are needed then it will call the getSecurityKeys Method
 * on SKS Server. At the end of SKS Pull request iteration, the sks client will
 * be deleted by a delayed callback (in next server iteration).
 *
 * Note: It is be called before setting Reader/Writer Group into Operational
 * because this also allocates a channel context for the pubsub security policy.
 *
 * Note: The stateCallback of sksClientConfig will be overwritten by an internal
 * callback.
 *
 * @param server the server instance
 * @param clientConfig holds the required configuration to make encrypted
 *        connection with SKS Server. The input client config takes the
 *        lifecycle as long as SKS request are made. It is deleted with its
 *        plugins when the server is deleted or the last Reader/Writer Group of
 *        the securityGroupId is deleted. The input config is copied to an
 *        internal config object and the content of input config object will be
 *        reset to zero.
 * @param endpointUrl holds the endpointUrl of the SKS server. It is copied and
 *        does not need to outlive this call.
 * @param securityGroupId the SecurityGroupId of the securityGroup on SKS and
 *        reader/writergroups
 * @param callback the user defined callback to notify the user about the status
 *        of SKS Pull request.
 * @param context passed to the callback function
 * @return UA_StatusCode the returned status */
UA_StatusCode UA_EXPORT UA_THREADSAFE
UA_Server_setSksClient(UA_Server *server, UA_String securityGroupId,
                       UA_ClientConfig *clientConfig, const char *endpointUrl,
                       UA_Server_sksPullRequestCallback callback, void *context);

UA_EXPORT UA_StatusCode UA_THREADSAFE
UA_Server_setReaderGroupActivateKey(UA_Server *server,
                                    const UA_NodeId readerGroupId);

UA_EXPORT UA_StatusCode UA_THREADSAFE
UA_Server_setWriterGroupActivateKey(UA_Server *server,
                                    const UA_NodeId writerGroup);

#endif /* UA_ENABLE_PUBSUB_SKS */

/**
 * Offset Table
 * ------------
 * When the content of a PubSub Networkmessage has a fixed length, then only a
 * few "content bytes" at known locations within the NetworkMessage change
 * between publish cycles. The so-called offset table exposes this to enable
 * fast-path implementations for realtime applications.
 *
 * String and ByteString fields with RawData encoding have a fixed length when
 * MaxStringLength is configured in the FieldMetaData. This is supported for
 * direct fields, but not for String and ByteString members nested inside
 * structures. */

typedef enum {
    UA_PUBSUBOFFSETTYPE_NETWORKMESSAGE_GROUPVERSION,   /* UInt32 */
    UA_PUBSUBOFFSETTYPE_NETWORKMESSAGE_SEQUENCENUMBER, /* UInt16 */
    UA_PUBSUBOFFSETTYPE_NETWORKMESSAGE_TIMESTAMP,      /* DateTime */
    UA_PUBSUBOFFSETTYPE_NETWORKMESSAGE_PICOSECONDS,    /* UInt16 */
    UA_PUBSUBOFFSETTYPE_DATASETMESSAGE, /* no content, marks the DSM beginning */
    UA_PUBSUBOFFSETTYPE_DATASETMESSAGE_SEQUENCENUMBER, /* UInt16 */
    UA_PUBSUBOFFSETTYPE_DATASETMESSAGE_STATUS,         /* UInt16 */
    UA_PUBSUBOFFSETTYPE_DATASETMESSAGE_TIMESTAMP,      /* DateTime */
    UA_PUBSUBOFFSETTYPE_DATASETMESSAGE_PICOSECONDS,    /* UInt16 */
    UA_PUBSUBOFFSETTYPE_DATASETFIELD_DATAVALUE,
    UA_PUBSUBOFFSETTYPE_DATASETFIELD_VARIANT,
    UA_PUBSUBOFFSETTYPE_DATASETFIELD_RAW
} UA_PubSubOffsetType;

typedef struct {
    UA_PubSubOffsetType offsetType; /* Content type at the offset */
    size_t offset;                  /* Offset in the NetworkMessage */

    /* The PubSub component that originates / receives the offset content.
     * - For NetworkMessage-offsets this is the ReaderGroup / WriterGroup.
     * - For DataSetMessage-offsets this is DataSetReader / DataSetWriter.
     * - For DataSetFields this is the NodeId associated with the field:
     *   - For Writers the NodeId of the DataSetField (in a PublishedDataSet).
     *   - For Readers the TargetNodeId of the FieldTargetDataType (this can
     *     come from a SubscribedDataSet or a StandaloneSubscribedDataSets).
     *     Access more metadata from the FieldTargetVariable by counting the
     *     index of the current DataSetField-offset within the DataSetMessage
     *     and use that index for the lookup in the DataSetReader configuration. */
    UA_NodeId component;
} UA_PubSubOffset;

typedef struct {
    UA_PubSubOffset *offsets;      /* Array of offset entries */
    size_t offsetsSize;            /* Number of entries */
    UA_ByteString networkMessage;  /* Current NetworkMessage in binary encoding */
} UA_PubSubOffsetTable;

UA_EXPORT void
UA_PubSubOffsetTable_clear(UA_PubSubOffsetTable *ot);

/* Compute the offsets of a single UADP key-frame packet. Use operational
 * writers and those with a dataSetOffset, or all configured writers when none
 * are operational (e.g. before startup). Returns BadConfigurationError if the
 * DataSetMessages do not share one NetworkMessage or if one of them is larger
 * than the space reserved for it. JSON returns BadNotSupported.
 * Returns BadEncodingLimitsExceeded if the packet including its signature
 * exceeds maxNetworkMessageSize. The offset table omits the signature.
 * Sampling for offsets does not advance the publication schedule.
 *
 * The value sources are read. If a callback removes the group, this returns
 * BadNotFound. If it changes the configuration of the publishers or removes any
 * component, this returns BadInvalidState. Then call it again. */
UA_EXPORT UA_StatusCode UA_THREADSAFE
UA_Server_computeWriterGroupOffsetTable(UA_Server *server,
                                        const UA_NodeId writerGroupId,
                                        UA_PubSubOffsetTable *ot);

/**
 * For ReaderGroups we cannot compute the offset table up front, because it is
 * not ensured that all Readers end up with their DataSetMessage in the same
 * NetworkMessage. Furthermore the ReaderGroup might receive messages from
 * multiple different publishers.
 *
 * Instead the offset tables are computed beforehand for each DataSetReader. At
 * runtime, use UA_NetworkMessage_decodeBinaryHeaders to decode the
 * NetworkMessage headers. The information therein (e.g. the MessageCount and
 * and the DataSetWriterIds) can then be used to iterate over the
 * DataSetMessages in the payload with their respective offset tables. */

/* The offsets begin at zero for the DataSetMessage. This can read the target
 * variables. The table describes the configuration at the time of the call.
 * Returns BadNotFound if a callback removes the reader. */
UA_EXPORT UA_StatusCode UA_THREADSAFE
UA_Server_computeDataSetReaderOffsetTable(UA_Server *server,
                                          const UA_NodeId dataSetReaderId,
                                          UA_PubSubOffsetTable *ot);

#endif /* UA_ENABLE_PUBSUB */

_UA_END_DECLS

#endif /* UA_SERVER_PUBSUB_H */
