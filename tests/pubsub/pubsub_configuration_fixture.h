/* This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/.
 *
 * Copyright (c) 2020 Siemens AG (Author: Thomas Fischer)
 * Copyright 2025 (c) o6 Automation GmbH (Author: Julius Pfrommer)
 */

#ifndef PUBSUB_CONFIGURATION_FIXTURE_H
#define PUBSUB_CONFIGURATION_FIXTURE_H

#include <open62541/server_config_default.h>
#include <open62541/server_pubsub.h>

#include "test_helpers.h"
#include "testing_networklayers.h"
#include "ua_pubsub_internal.h"
#include "ua_server_internal.h"

#include <check.h>
#include <stdlib.h>

static UA_Server *server;

static UA_INLINE void setup(void) {
    server = UA_Server_newForUnitTest();
    ck_assert(server != NULL);
    UA_Server_run_startup(server);
}

static void teardown(void) {
    ck_assert_uint_eq(UA_Server_run_shutdown(server), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(UA_Server_delete(server), UA_STATUSCODE_GOOD);
}

/* Configuration validation only needs the EventLoop, without listening for
 * client connections or enabling any PubSub components. */
static void
setupFileValidation(void) {
    server = UA_Server_newForUnitTest();
    ck_assert_ptr_nonnull(server);
    UA_EventLoop *el = UA_Server_getConfig(server)->eventLoop;
    ck_assert_uint_eq(el->start(el), UA_STATUSCODE_GOOD);
}

static UA_StatusCode
loadEncodedFile(UA_ExtensionObject *file) {
    UA_ByteString encoded = UA_BYTESTRING_NULL;
    ck_assert_uint_eq(UA_encodeBinary(file, &UA_TYPES[UA_TYPES_EXTENSIONOBJECT],
                                      &encoded, NULL), UA_STATUSCODE_GOOD);
    UA_StatusCode res = UA_Server_loadPubSubConfigFromByteString(server, encoded);
    UA_ByteString_clear(&encoded);
    return res;
}

static UA_StatusCode
loadFileConfig(UA_PubSubConfigurationDataType *config) {
    UA_UABinaryFileDataType file = {0};
    UA_Variant_setScalar(&file.body, config,
                         &UA_TYPES[UA_TYPES_PUBSUBCONFIGURATIONDATATYPE]);
    UA_ExtensionObject wrapper;
    UA_ExtensionObject_setValueNoDelete(&wrapper, &file,
                                       &UA_TYPES[UA_TYPES_UABINARYFILEDATATYPE]);
    return loadEncodedFile(&wrapper);
}

static void
assertEmptyFileConfig(void) {
    UA_PubSubManager *psm = getPSM(server);
    ck_assert_uint_eq(psm->connectionsSize, 0);
    ck_assert(TAILQ_EMPTY(&psm->connections));
    ck_assert_uint_eq(psm->publishedDataSetsSize, 0);
    ck_assert(TAILQ_EMPTY(&psm->publishedDataSets));
}

static void
initFileConnection(UA_PubSubConnectionDataType *connection,
                   UA_NetworkAddressUrlDataType *address, UA_UInt32 *publisherId) {
    UA_PubSubConnectionDataType_init(connection);
    connection->name = UA_STRING("File connection");
    connection->transportProfileUri = UA_STRING(
        "http://opcfoundation.org/UA-Profile/Transport/pubsub-udp-uadp");
    UA_Variant_setScalar(&connection->publisherId, publisherId,
                         &UA_TYPES[UA_TYPES_UINT32]);
    UA_ExtensionObject_setValueNoDelete(&connection->address, address,
                                       &UA_TYPES[UA_TYPES_NETWORKADDRESSURLDATATYPE]);
}

static UA_INLINE UA_PubSubConnection *
reloadFileConnection(void) {
    UA_ByteString saved = UA_BYTESTRING_NULL;
    ck_assert_uint_eq(UA_Server_writePubSubConfigurationToByteString(server, &saved),
                      UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(UA_Server_loadPubSubConfigFromByteString(server, saved), UA_STATUSCODE_GOOD);
    UA_ByteString_clear(&saved);
    UA_PubSubConnection *c = TAILQ_FIRST(&getPSM(server)->connections);
    ck_assert_ptr_nonnull(c);
    return c;
}

/* Count transport requests without binding a shared UDP port. */
static size_t openRequests;

static UA_StatusCode
countOpenRequests(UA_ConnectionManager *cm, const UA_KeyValueMap *params,
                  void *application, void *context,
                  UA_ConnectionManager_connectionCallback callback) {
    openRequests++;
    return UA_STATUSCODE_GOOD;
}

static UA_INLINE void
countUdpOpenRequests(void) {
    UA_ConnectionManager *cm = getCM(server->config.eventLoop, UA_STRING("udp"));
    ck_assert_ptr_nonnull(cm);
    cm->openConnection = countOpenRequests;
    openRequests = 0;
}

static UA_StatusCode
failActivation(UA_Server *s, const UA_NodeId id, void *context,
               UA_PubSubState *state, UA_PubSubState target) {
    UA_Boolean enable = target != UA_PUBSUBSTATE_DISABLED && target != UA_PUBSUBSTATE_ERROR;
    *state = enable ? UA_PUBSUBSTATE_ERROR : target;
    return enable ? UA_STATUSCODE_BADNOTSUPPORTED : UA_STATUSCODE_GOOD;
}

/* Attach the failing state machine while the file is loaded */
static UA_StatusCode
failReaderActivation(UA_Server *s, const UA_NodeId id,
                     const UA_PubSubComponentType type, UA_Boolean removing) {
    if(type != UA_PUBSUBCOMPONENT_DATASETREADER || removing)
        return UA_STATUSCODE_GOOD;
    UA_DataSetReaderConfig config;
    UA_StatusCode res = UA_Server_getDataSetReaderConfig(s, id, &config);
    if(res != UA_STATUSCODE_GOOD)
        return res;
    config.customStateMachine = failActivation;
    res = UA_Server_updateDataSetReaderConfig(s, id, &config);
    UA_DataSetReaderConfig_clear(&config);
    return res;
}

static UA_INLINE UA_StatusCode
loadReader(UA_FieldTargetDataType *target, UA_Boolean enabled, UA_Boolean fail) {
    UA_NetworkAddressUrlDataType address = {
        UA_STRING_NULL, UA_STRING("opc.udp://127.0.0.1:4840/")};
    UA_UInt32 publisherId = 23;
    UA_PubSubConnectionDataType connection;
    initFileConnection(&connection, &address, &publisherId);
    connection.enabled = true;
    UA_ReaderGroupDataType group = {0};
    group.name = UA_STRING("Group");
    group.enabled = true;
    connection.readerGroupsSize = 1;
    connection.readerGroups = &group;

    UA_DataSetReaderDataType reader = {0};
    reader.name = UA_STRING("Reader");
    reader.enabled = enabled;
    group.dataSetReadersSize = 1;
    group.dataSetReaders = &reader;
    UA_FieldMetaData field = {0};
    field.dataType = UA_TYPES[UA_TYPES_INT32].typeId;
    field.builtInType = UA_NS0ID_INT32;
    field.valueRank = UA_VALUERANK_SCALAR;
    if(target) {
        reader.dataSetMetaData.fieldsSize = 1;
        reader.dataSetMetaData.fields = &field;
    }
    UA_TargetVariablesDataType targets = {target ? 1u : 0u, target};
    UA_ExtensionObject_setValueNoDelete(&reader.subscribedDataSet, &targets,
                                       &UA_TYPES[UA_TYPES_TARGETVARIABLESDATATYPE]);

    UA_PubSubConfigurationDataType config = {0};
    config.enabled = true;
    config.connectionsSize = 1;
    config.connections = &connection;
    if(!fail)
        return loadFileConfig(&config);
    server->config.pubSubConfig.componentLifecycleCallback = failReaderActivation;
    UA_StatusCode res = loadFileConfig(&config);
    server->config.pubSubConfig.componentLifecycleCallback = NULL;
    return res;
}

static UA_INLINE UA_FieldTargetDataType
addInt32Target(char *name, UA_Int32 initial) {
    UA_VariableAttributes attr = UA_VariableAttributes_default;
    attr.dataType = UA_TYPES[UA_TYPES_INT32].typeId;
    attr.valueRank = UA_VALUERANK_SCALAR;
    attr.accessLevel = UA_ACCESSLEVELMASK_READ | UA_ACCESSLEVELMASK_WRITE |
        UA_ACCESSLEVELMASK_STATUSWRITE;
    UA_Variant_setScalar(&attr.value, &initial, &UA_TYPES[UA_TYPES_INT32]);
    UA_FieldTargetDataType target = {0};
    ck_assert_uint_eq(UA_Server_addVariableNode(server, UA_NODEID_NULL,
        UA_NODEID_NUMERIC(0, UA_NS0ID_OBJECTSFOLDER), UA_NODEID_NUMERIC(0, UA_NS0ID_ORGANIZES),
        UA_QUALIFIEDNAME(1, name), UA_NODEID_NUMERIC(0, UA_NS0ID_BASEDATAVARIABLETYPE),
        attr, NULL, &target.targetNodeId), UA_STATUSCODE_GOOD);
    target.attributeId = UA_ATTRIBUTEID_VALUE;
    return target;
}

/* Record the close request. The test delivers the final callback later. */
static UA_StatusCode
deferClose(UA_ConnectionManager *cm, uintptr_t connectionId) {
    uintptr_t *pending = (uintptr_t*)TestConnectionManager_getContext(cm);
    ck_assert_uint_eq(*pending, 0);
    *pending = connectionId;
    return UA_STATUSCODE_GOOD;
}

static UA_INLINE UA_ConnectionManager *
testTransport(const char *protocol, uintptr_t *pending) {
    TestConnectionManager_CallbackOverloads callbacks = {0};
    if(pending)
        callbacks.closeConnection = deferClose;
    UA_ConnectionManager *cm = TestConnectionManager_new(protocol, &callbacks);
    ck_assert_ptr_nonnull(cm);
    TestConnectionManager_setContext(cm, pending);
    UA_EventLoop *el = server->config.eventLoop;
    ck_assert_uint_eq(el->registerEventSource(el, &cm->eventSource), UA_STATUSCODE_GOOD);
    ck_assert_ptr_eq(getCM(el, UA_STRING((char*)(uintptr_t)protocol)), cm);

    return cm;
}

#ifdef UA_ENABLE_PUBSUB_INFORMATIONMODEL
static UA_INLINE UA_StatusCode
callConfigurationMethod(UA_NodeId method, UA_ByteString *configuration) {
    UA_CallMethodRequest request;
    UA_CallMethodRequest_init(&request);
    request.objectId = UA_NODEID_NUMERIC(0, UA_NS0ID_PUBLISHSUBSCRIBE);
    request.methodId = method;
    UA_Variant input;
    if(configuration) {
        UA_Variant_setScalar(&input, configuration, &UA_TYPES[UA_TYPES_BYTESTRING]);
        request.inputArgumentsSize = 1;
        request.inputArguments = &input;
    }
    UA_CallMethodResult result = UA_Server_call(server, &request);
    UA_StatusCode res = result.statusCode;
    ck_assert_uint_eq(result.outputArgumentsSize, 0);
    UA_CallMethodResult_clear(&result);
    return res;
}

static UA_INLINE void
assertRootState(UA_PubSubState expected) {
    UA_Variant value;
    ck_assert_uint_eq(UA_Server_readValue(server, UA_NS0ID(PUBLISHSUBSCRIBE_STATUS_STATE),
                                          &value), UA_STATUSCODE_GOOD);
    ck_assert(UA_Variant_hasScalarType(&value, &UA_TYPES[UA_TYPES_PUBSUBSTATE]));
    ck_assert_uint_eq(*(UA_PubSubState*)value.data, expected);
    UA_Variant_clear(&value);
}
#endif

#endif /* PUBSUB_CONFIGURATION_FIXTURE_H */
