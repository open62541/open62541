/* This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/. */

#ifndef PUBSUB_RUNTIME_FIXTURE_H
#define PUBSUB_RUNTIME_FIXTURE_H

#include <open62541/server_config_default.h>
#include <open62541/server_pubsub.h>
#include "ua_pubsub_internal.h"
#include "test_helpers.h"
#include "testing_networklayers.h"
#include "testing_clock.h"
#include <check.h>

static UA_Server *server;
static UA_NodeId targetId;
static UA_DataSetReader *reader;
static UA_ReaderGroup *readerGroup;

static UA_NodeId
newSession(void) {
    UA_NodeId id;
    ck_assert_uint_eq(UA_Server_createSession(server, NULL, NULL, &id), UA_STATUSCODE_GOOD);
    return id;
}

static void
checkCurrentSession(UA_NodeId expected) {
    ck_assert(UA_NodeId_equal(&currentSession(server)->sessionId, &expected));
}

static UA_NodeId
addStandalone(char *name, UA_NodeId sessionId) {
    UA_SubscribedDataSetConfig data = {0};
    data.sessionId = sessionId;
    data.name = UA_STRING(name);
    data.dataSetMetaData = reader->config.dataSetMetaData;
    data.subscribedDataSet.target = reader->config.subscribedDataSet.target;
    UA_NodeId id;
    ck_assert_uint_eq(UA_Server_addSubscribedDataSet(server, &data, &id), UA_STATUSCODE_GOOD);
    return id;
}

static void
linkSubscribedDataSet(UA_NodeId sessionId) {
    /* Attach a standalone dataset through the public configuration API. */
    addStandalone("standalone", sessionId);
    reader->head.state = UA_PUBSUBSTATE_DISABLED;
    UA_DataSetReaderConfig config = reader->config;
    config.linkedStandaloneSubscribedDataSetName = UA_STRING("standalone");
    ck_assert_uint_eq(UA_Server_updateDataSetReaderConfig(server, reader->head.identifier,
                                                         &config), UA_STATUSCODE_GOOD);
    reader->head.state = UA_PUBSUBSTATE_OPERATIONAL;
}

static UA_StatusCode
acceptState(UA_Server *s, const UA_NodeId id, void *context,
            UA_PubSubState *state, UA_PubSubState target) {
    (void)s; (void)id; (void)context;
    *state = target;
    return UA_STATUSCODE_GOOD;
}

/* Only the transition propagated by the parent fails. The initial
 * request succeeds while the child waits for its parent. */
typedef struct {
    UA_PubSubComponentHead *parent;
    unsigned calls;
} WaitingChild;

static UA_StatusCode
failOnResume(UA_Server *s, UA_NodeId id, void *context,
             UA_PubSubState *state, UA_PubSubState target) {
    WaitingChild *child = (WaitingChild*)context;
    if(target == UA_PUBSUBSTATE_DISABLED) {
        *state = target;
        return UA_STATUSCODE_GOOD;
    }
    child->calls++;
    if(child->parent->state != UA_PUBSUBSTATE_OPERATIONAL) {
        *state = UA_PUBSUBSTATE_PAUSED;
        return UA_STATUSCODE_GOOD;
    }
    *state = UA_PUBSUBSTATE_ERROR;
    return UA_STATUSCODE_BADRESOURCEUNAVAILABLE;
}

static void addReaderComponents(void) {
    UA_PubSubConnectionConfig cc;
    memset(&cc, 0, sizeof(cc));
    cc.name = UA_STRING("connection");
    cc.transportProfileUri = UA_STRING("http://opcfoundation.org/UA-Profile/Transport/pubsub-udp-uadp");
    UA_NetworkAddressUrlDataType address = {UA_STRING_NULL, UA_STRING("opc.udp://224.0.0.22:4840/")};
    UA_Variant_setScalar(&cc.address, &address, &UA_TYPES[UA_TYPES_NETWORKADDRESSURLDATATYPE]);
    UA_NodeId connectionId, groupId, readerId;
    ck_assert_uint_eq(UA_Server_addPubSubConnection(server, &cc, &connectionId), UA_STATUSCODE_GOOD);
    UA_ReaderGroupConfig gc;
    memset(&gc, 0, sizeof(gc));
    gc.name = UA_STRING("group");
    ck_assert_uint_eq(UA_Server_addReaderGroup(server, connectionId, &gc, &groupId), UA_STATUSCODE_GOOD);
    UA_DataSetReaderConfig rc;
    memset(&rc, 0, sizeof(rc));
    rc.name = UA_STRING("reader");
    rc.dataSetWriterId = 17;
    UA_FieldMetaData fmd;
    UA_FieldMetaData_init(&fmd);
    fmd.dataType = UA_TYPES[UA_TYPES_INT32].typeId;
    fmd.builtInType = UA_NS0ID_INT32;
    fmd.valueRank = UA_VALUERANK_SCALAR;
    rc.dataSetMetaData.fields = &fmd;
    rc.dataSetMetaData.fieldsSize = 1;
    ck_assert_uint_eq(UA_Server_addDataSetReader(server, groupId, &rc, &readerId), UA_STATUSCODE_GOOD);
    UA_VariableAttributes attr = UA_VariableAttributes_default;
    attr.dataType = UA_TYPES[UA_TYPES_INT32].typeId;
    attr.valueRank = UA_VALUERANK_SCALAR;
    attr.accessLevel = UA_ACCESSLEVELMASK_READ | UA_ACCESSLEVELMASK_WRITE |
        UA_ACCESSLEVELMASK_STATUSWRITE | UA_ACCESSLEVELMASK_TIMESTAMPWRITE;
    UA_Int32 initial = 123;
    UA_Variant_setScalar(&attr.value, &initial, &UA_TYPES[UA_TYPES_INT32]);
    /* The memory sanitizer detects the use of a string id after the release */
    ck_assert_uint_eq(UA_Server_addVariableNode(server, UA_NODEID_STRING(1, "target"),
        UA_NODEID_NUMERIC(0, UA_NS0ID_OBJECTSFOLDER), UA_NODEID_NUMERIC(0, UA_NS0ID_ORGANIZES),
        UA_QUALIFIEDNAME(1, "target"), UA_NODEID_NUMERIC(0, UA_NS0ID_BASEDATAVARIABLETYPE),
        attr, NULL, NULL), UA_STATUSCODE_GOOD);
    targetId = UA_NODEID_STRING(1, "target");
    UA_FieldTargetDataType target;
    UA_FieldTargetDataType_init(&target);
    target.targetNodeId = targetId;
    target.attributeId = UA_ATTRIBUTEID_VALUE;
    UA_Int32 override = 99;
    UA_Variant_setScalar(&target.overrideValue, &override, &UA_TYPES[UA_TYPES_INT32]);
    ck_assert_uint_eq(UA_Server_setDataSetReaderTargetVariables(server, readerId, 1, &target),
                      UA_STATUSCODE_GOOD);
    reader = UA_DataSetReader_find(getPSM(server), readerId);
    readerGroup = reader->linkedReaderGroup;
    readerGroup->head.state = UA_PUBSUBSTATE_OPERATIONAL;
    reader->hasReceived = true;
    reader->head.state = UA_PUBSUBSTATE_OPERATIONAL;
}

static void setup(void) {
    server = UA_Server_newForUnitTest();
    ck_assert_ptr_nonnull(server);
    addReaderComponents();
}

static void
injectPacket(UA_ByteString packet) {
    UA_NodeId id = readerGroup->linkedConnection->head.identifier;
    ck_assert_uint_eq(UA_Server_processPubSubConnectionReceive(server, id, packet),
                      UA_STATUSCODE_GOOD);
}

static UA_NodeId
addInteger(char *name, UA_Int32 number) {
    UA_NodeId source;
    UA_VariableAttributes attr = UA_VariableAttributes_default;
    attr.accessLevel = UA_ACCESSLEVELMASK_READ | UA_ACCESSLEVELMASK_WRITE;
    attr.dataType = UA_TYPES[UA_TYPES_INT32].typeId;
    attr.valueRank = UA_VALUERANK_SCALAR;
    UA_Variant_setScalar(&attr.value, &number, &UA_TYPES[UA_TYPES_INT32]);
    ck_assert_uint_eq(UA_Server_addVariableNode(server, UA_NODEID_NULL,
        UA_NS0ID(OBJECTSFOLDER), UA_NS0ID(ORGANIZES), UA_QUALIFIEDNAME(1, name),
        UA_NS0ID(BASEDATAVARIABLETYPE), attr, NULL, &source), UA_STATUSCODE_GOOD);
    return source;
}

static void teardown(void) {
    ck_assert_uint_eq(UA_Server_delete(server), UA_STATUSCODE_GOOD);
}

static void
processValue(UA_Int32 value, UA_StatusCode status) {
    UA_DataValue field;
    UA_DataValue_init(&field);
    UA_Variant_setScalar(&field.value, &value, &UA_TYPES[UA_TYPES_INT32]);
    field.hasValue = true;
    field.hasStatus = true;
    field.status = status;
    UA_DataSetMessage message;
    memset(&message, 0, sizeof(message));
    message.header.dataSetMessageValid = true;
    message.fieldCount = 1;
    message.data.keyFrameFields = &field;
    UA_NetworkMessage nm = {0};
    nm.messageCount = 1;
    nm.payload.dataSetMessages = &message;
    lockServer(server);
    UA_DataSetReader_process(getPSM(server), reader, &nm, 0);
    unlockServer(server);
}

static void
assertNode(UA_NodeId nodeId, UA_Boolean hasValue, UA_Int32 value, UA_StatusCode status) {
    UA_ReadValueId rv;
    UA_ReadValueId_init(&rv);
    rv.nodeId = nodeId;
    rv.attributeId = UA_ATTRIBUTEID_VALUE;
    UA_DataValue actual = UA_Server_read(server, &rv, UA_TIMESTAMPSTORETURN_NEITHER);
    ck_assert_uint_eq(actual.status, status);
    if(!hasValue)
        ck_assert(UA_Variant_isEmpty(&actual.value));
    if(hasValue) {
        ck_assert(actual.hasValue);
        ck_assert_ptr_eq(actual.value.type, &UA_TYPES[UA_TYPES_INT32]);
        ck_assert_int_eq(*(UA_Int32*)actual.value.data, value);
    }
    UA_DataValue_clear(&actual);
}

static void assertTarget(UA_Boolean hasValue, UA_Int32 value, UA_StatusCode status) {
    assertNode(targetId, hasValue, value, status);
}

static void setMode(unsigned mode) {
    static const UA_OverrideValueHandling modes[] = {
        UA_OVERRIDEVALUEHANDLING_DISABLED, UA_OVERRIDEVALUEHANDLING_LASTUSABLEVALUE,
        UA_OVERRIDEVALUEHANDLING_OVERRIDEVALUE
    };
    reader->config.subscribedDataSet.target.targetVariables[0].overrideValueHandling = modes[mode];
}

static UA_Boolean
processVersionedSequence(UA_UInt32 number, UA_Int32 value, UA_Boolean network,
                         UA_UInt16 writerId, UA_UInt16 publisherId, UA_Boolean delta,
                         const UA_ConfigurationVersionDataType *version) {
    UA_NetworkMessage nm;
    memset(&nm, 0, sizeof(nm));
    nm.publisherIdEnabled = true;
    nm.publisherId.idType = UA_PUBLISHERIDTYPE_UINT16;
    nm.publisherId.id.uint16 = publisherId;
    nm.payloadHeaderEnabled = true;
    nm.messageCount = 1;
    nm.dataSetWriterIds[0] = writerId;
    nm.groupHeaderEnabled = network;
    nm.groupHeader.sequenceNumberEnabled = network;
    nm.groupHeader.sequenceNumber = (UA_UInt16)number;
    UA_DataSetMessage dsm;
    memset(&dsm, 0, sizeof(dsm));
    dsm.header.dataSetMessageValid = true;
    if(version) {
        dsm.header.configVersionMajorVersionEnabled = true;
        dsm.header.configVersionMajorVersion = version->majorVersion;
        dsm.header.configVersionMinorVersionEnabled = true;
        dsm.header.configVersionMinorVersion = version->minorVersion;
    }
    dsm.header.dataSetMessageSequenceNrEnabled = !network;
    dsm.header.dataSetMessageSequenceNr = number;
    dsm.fieldCount = 1;
    UA_DataValue field;
    UA_DataValue_init(&field);
    UA_Variant_setScalar(&field.value, &value, &UA_TYPES[UA_TYPES_INT32]);
    field.hasValue = true;
    UA_DataSetMessage_DeltaFrameField deltaField;
    memset(&deltaField, 0, sizeof(deltaField));
    deltaField.value = field;
    if(delta) {
        dsm.header.dataSetMessageType = UA_DATASETMESSAGE_DATADELTAFRAME;
        dsm.data.deltaFrameFields = &deltaField;
    } else {
        dsm.data.keyFrameFields = &field;
    }
    nm.payload.dataSetMessages = &dsm;
    lockServer(server);
    UA_Boolean processed = UA_ReaderGroup_process(getPSM(server), readerGroup, &nm);
    unlockServer(server);
    return processed;
}

static UA_Boolean
processSequence(UA_UInt32 number, UA_Int32 value, UA_Boolean network,
                UA_UInt16 writerId, UA_UInt16 publisherId, UA_Boolean delta) {
    return processVersionedSequence(number, value, network, writerId, publisherId, delta, NULL);
}

#endif /* PUBSUB_RUNTIME_FIXTURE_H */
