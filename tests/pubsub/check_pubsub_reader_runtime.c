/* This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/. */

#include "pubsub_runtime_fixture.h"

START_TEST(FallbackQualityAndInitialDefault) {
    setMode((unsigned)_i);
    processValue(20, UA_STATUSCODE_BADNOCOMMUNICATION);
    ck_assert_ptr_null(reader->lastUsableValues);
    assertTarget(_i != 0, _i == 1 ? 0 : 99, _i == 0 ? UA_STATUSCODE_BADNOCOMMUNICATION :
        (_i == 1 ? UA_STATUSCODE_UNCERTAINLASTUSABLEVALUE : UA_STATUSCODE_GOODLOCALOVERRIDE));
    processValue(30, UA_STATUSCODE_UNCERTAIN);
    assertTarget(true, 30, UA_STATUSCODE_UNCERTAIN);
    ck_assert_uint_eq(reader->lastUsableValuesSize, _i == 1 ? 1 : 0);
    processValue(40, UA_STATUSCODE_BADNOCOMMUNICATION);
    assertTarget(_i != 0, _i == 1 ? 30 : 99, _i == 0 ? UA_STATUSCODE_BADNOCOMMUNICATION :
        (_i == 1 ? UA_STATUSCODE_UNCERTAINLASTUSABLEVALUE : UA_STATUSCODE_GOODLOCALOVERRIDE));
    processValue(50, UA_STATUSCODE_GOOD);
    assertTarget(true, 50, UA_STATUSCODE_GOOD);
} END_TEST

static unsigned gateCalls;

static UA_Boolean
denyTarget(UA_Server *s, UA_NodeId id, const UA_FieldTargetDataType *target) {
    ck_assert_ptr_eq(s, server);
    ck_assert(UA_NodeId_equal(&id, &reader->head.identifier));
    ck_assert(UA_NodeId_equal(&targetId, &target->targetNodeId));
    gateCalls++;
    return false;
}

START_TEST(TargetPolicyAppliesToDataAndFallback) {
    setMode(0);
    processValue(42, UA_STATUSCODE_GOOD);
    gateCalls = 0;
    UA_Server_getConfig(server)->pubSubConfig.allowTargetWrite = denyTarget;
    processValue(43, UA_STATUSCODE_GOOD);
    processValue(44, UA_STATUSCODE_BADNOCOMMUNICATION);
    ck_assert_uint_eq(reader->head.state, UA_PUBSUBSTATE_OPERATIONAL);
    ck_assert_uint_eq(UA_Server_disableDataSetReader(server, reader->head.identifier), 0);
    ck_assert_uint_eq(gateCalls, 3);
    assertTarget(true, 42, UA_STATUSCODE_GOOD);
    UA_Server_getConfig(server)->pubSubConfig.allowTargetWrite = NULL;
} END_TEST

static UA_Boolean
observeTargetScope(UA_Server *s, UA_NodeId id, const UA_FieldTargetDataType *target) {
    UA_NodeId current;
    ck_assert_uint_eq(UA_Server_getCurrentSessionId(s, &current), 0);
    ck_assert(UA_NodeId_equal(&current, &reader->config.sessionId));
    gateCalls++;
    UA_NodeId_clear(&current);
    ck_assert_ptr_null(UA_Server_getCurrentNodeOwner(s));
    ck_assert_uint_eq(UA_Server_popSession(s), UA_STATUSCODE_BADINVALIDSTATE);
    ck_assert_uint_eq(UA_Server_popNodeOwner(s), UA_STATUSCODE_BADINVALIDSTATE);
    /* Both unbalanced pushes must be local to this callback. */
    ck_assert_uint_eq(UA_Server_pushNodeOwner(s, NULL), 0);
    ck_assert_uint_eq(UA_Server_pushNullSession(s), 0);
    return false;
}

START_TEST(TargetPolicyRestoresCaller) {
    setMode(0);
    UA_NodeId session, after;
    ck_assert_uint_eq(UA_Server_createSession(server, NULL, NULL,
                                              &reader->config.sessionId), 0);
    ck_assert_uint_eq(UA_Server_createSession(server, NULL, NULL, &session), 0);
    ck_assert_uint_eq(UA_Server_pushSession(server, &session), 0);
    ck_assert_uint_eq(UA_Server_pushNodeOwner(server, server), 0);
    UA_Server_getConfig(server)->pubSubConfig.allowTargetWrite = observeTargetScope;
    gateCalls = 0;
    processValue(42, UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(gateCalls, 1);
    UA_Server_getConfig(server)->pubSubConfig.allowTargetWrite = NULL;
    ck_assert_uint_eq(UA_Server_getCurrentSessionId(server, &after), 0);
    ck_assert(UA_NodeId_equal(&after, &session));
    ck_assert_ptr_eq(UA_Server_getCurrentNodeOwner(server), server);
    UA_NodeId_clear(&after);
    ck_assert_uint_eq(UA_Server_popNodeOwner(server), 0);
    ck_assert_uint_eq(UA_Server_popSession(server), 0);
    ck_assert_uint_eq(UA_Server_closeSession(server, &session), 0);
    ck_assert_uint_eq(UA_Server_closeSession(server, &reader->config.sessionId), 0);
    UA_NodeId_clear(&session);
} END_TEST

static UA_Boolean
skipFirstTarget(UA_Server *s, UA_NodeId id, const UA_FieldTargetDataType *target) {
    return !UA_NodeId_equal(&targetId, &target->targetNodeId);
}

START_TEST(TargetPolicyChangesBetweenFrames) {
    UA_VariableAttributes attr = UA_VariableAttributes_default;
    attr.dataType = UA_TYPES[UA_TYPES_INT32].typeId;
    attr.accessLevel = UA_ACCESSLEVELMASK_READ | UA_ACCESSLEVELMASK_WRITE;
    UA_Int32 value = 12;
    UA_Variant_setScalar(&attr.value, &value, &UA_TYPES[UA_TYPES_INT32]);
    UA_NodeId other;
    ck_assert_uint_eq(UA_Server_addVariableNode(server, UA_NODEID_NULL,
        UA_NS0ID(OBJECTSFOLDER), UA_NS0ID(ORGANIZES), UA_QUALIFIEDNAME(1, "other"),
        UA_NS0ID(BASEDATAVARIABLETYPE), attr, NULL, &other), 0);
    UA_TargetVariablesDataType *targets = &reader->config.subscribedDataSet.target;
    UA_TargetVariablesDataType_clear(targets);
    targets->targetVariables = (UA_FieldTargetDataType*)
        UA_Array_new(2, &UA_TYPES[UA_TYPES_FIELDTARGETDATATYPE]);
    ck_assert_ptr_nonnull(targets->targetVariables);
    targets->targetVariablesSize = 2;
    ck_assert_uint_eq(UA_NodeId_copy(&targetId, &targets->targetVariables[0].targetNodeId), 0);
    targets->targetVariables[1].targetNodeId = other;
    reader->config.keyFrameCount = 3;
    UA_DataValue fields[2];
    memset(fields, 0, sizeof(fields));
    for(size_t i = 0; i < 2; i++) {
        targets->targetVariables[i].attributeId = UA_ATTRIBUTEID_VALUE;
        fields[i].hasValue = true;
        UA_Variant_setScalar(&fields[i].value, &value, &UA_TYPES[UA_TYPES_INT32]);
    }
    UA_DataSetMessage msg;
    memset(&msg, 0, sizeof(msg));
    msg.header.dataSetMessageValid = true;
    msg.fieldCount = 2;
    msg.data.keyFrameFields = fields;
    UA_NetworkMessage nm;
    memset(&nm, 0, sizeof(nm));
    nm.messageCount = 1;
    nm.payload.dataSetMessages = &msg;
    UA_Server_getConfig(server)->pubSubConfig.allowTargetWrite = skipFirstTarget;
    value = 42;
    lockServer(server);
    ck_assert(UA_DataSetReader_process(getPSM(server), reader, &nm, 0));
    assertTarget(true, 123, UA_STATUSCODE_GOOD);
    UA_Variant result;
    ck_assert_uint_eq(UA_Server_readValue(server, other, &result), 0);
    ck_assert_int_eq(*(UA_Int32*)result.data, 42);
    UA_Variant_clear(&result);
    UA_DataSetMessage_DeltaFrameField delta;
    memset(&delta, 0, sizeof(delta));
    delta.value = fields[0];
    msg.header.dataSetMessageType = UA_DATASETMESSAGE_DATADELTAFRAME;
    msg.fieldCount = 1;
    msg.data.deltaFrameFields = &delta;
    ck_assert(UA_DataSetReader_process(getPSM(server), reader, &nm, 0));
    assertTarget(true, 123, UA_STATUSCODE_GOOD);
    UA_Server_getConfig(server)->pubSubConfig.allowTargetWrite = NULL;
    ck_assert(UA_DataSetReader_process(getPSM(server), reader, &nm, 0));
    assertTarget(true, 42, UA_STATUSCODE_GOOD);
    unlockServer(server);
} END_TEST

static unsigned readerNotifications;

static void
countReaderChanges(UA_Server *s, UA_NodeId id, UA_PubSubState state, UA_StatusCode reason) {
    ck_assert(UA_NodeId_equal(&id, &reader->head.identifier));
    readerNotifications++;
}

START_TEST(StateChangesUpdateTargetsOnce) {
    unsigned mode = (unsigned)_i % 3;
    static const UA_PubSubState states[] = {UA_PUBSUBSTATE_DISABLED, UA_PUBSUBSTATE_PAUSED,
                                         UA_PUBSUBSTATE_ERROR};
    UA_PubSubState state = states[_i / 3];
    setMode(mode);
    processValue(30, UA_STATUSCODE_GOOD);
    readerNotifications = 0;
    server->config.pubSubConfig.stateChangeCallback = countReaderChanges;
    if(state == UA_PUBSUBSTATE_PAUSED)
        readerGroup->head.state = UA_PUBSUBSTATE_PAUSED;
    lockServer(server);
    UA_StatusCode res = UA_DataSetReader_setPubSubState(getPSM(server), reader, state,
                                                       UA_STATUSCODE_GOOD);
    unlockServer(server);
    ck_assert_uint_eq(res, UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(readerNotifications, 1);
    UA_StatusCode status = mode == 1 ? UA_STATUSCODE_UNCERTAINLASTUSABLEVALUE :
        (mode == 2 ? UA_STATUSCODE_GOODLOCALOVERRIDE : (state == UA_PUBSUBSTATE_ERROR ?
        UA_STATUSCODE_BADNOCOMMUNICATION : UA_STATUSCODE_BADOUTOFSERVICE));
    assertTarget(mode != 0, mode == 1 ? 30 : 99, status);
    UA_Int32 changed = 77;
    UA_Variant v;
    UA_Variant_setScalar(&v, &changed, &UA_TYPES[UA_TYPES_INT32]);
    ck_assert_uint_eq(UA_Server_writeValue(server, targetId, v), UA_STATUSCODE_GOOD);
    lockServer(server);
    res = UA_DataSetReader_setPubSubState(getPSM(server), reader, state,
                                         UA_STATUSCODE_GOOD);
    unlockServer(server);
    ck_assert_uint_eq(res, UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(readerNotifications, 1);
    server->config.pubSubConfig.stateChangeCallback = NULL;
    assertTarget(true, 77, UA_STATUSCODE_GOOD);
} END_TEST

START_TEST(UadpReaderFiltersAreEnforced) {
    UA_UadpDataSetReaderMessageDataType settings;
    UA_UadpDataSetReaderMessageDataType_init(&settings);
    UA_Guid classId = UA_GUID("01234567-89ab-cdef-0123-456789abcdef");
    if(_i == 0) settings.groupVersion = 42;
    if(_i == 1) settings.networkMessageNumber = 2;
    if(_i == 2) settings.dataSetClassId = classId;
    ck_assert_uint_eq(UA_ExtensionObject_setValueCopy(&reader->config.messageSettings,
        &settings, &UA_TYPES[UA_TYPES_UADPDATASETREADERMESSAGEDATATYPE]), UA_STATUSCODE_GOOD);
    UA_NetworkMessage nm;
    memset(&nm, 0, sizeof(nm));
    nm.groupHeaderEnabled = true;
    nm.groupHeader.groupVersionEnabled = true;
    nm.groupHeader.groupVersion = 42;
    nm.groupHeader.networkMessageNumberEnabled = true;
    nm.groupHeader.networkMessageNumber = 2;
    nm.dataSetClassIdEnabled = true;
    nm.dataSetClassId = classId;
    nm.payloadHeaderEnabled = true;
    nm.messageCount = 1;
    nm.dataSetWriterIds[0] = 17;
    UA_Int32 value = 31;
    UA_DataValue field;
    UA_DataValue_init(&field);
    UA_Variant_setScalar(&field.value, &value, &UA_TYPES[UA_TYPES_INT32]);
    field.hasValue = true;
    UA_DataSetMessage dsm;
    memset(&dsm, 0, sizeof(dsm));
    dsm.header.dataSetMessageValid = true;
    dsm.fieldCount = 1;
    dsm.data.keyFrameFields = &field;
    nm.payload.dataSetMessages = &dsm;
    lockServer(server);
    UA_Boolean processed = UA_ReaderGroup_process(getPSM(server), readerGroup, &nm);
    unlockServer(server);
    ck_assert(processed);
    assertTarget(true, 31, UA_STATUSCODE_GOOD);
    value = 88;
    if(_i == 0) nm.groupHeader.groupVersion++;
    if(_i == 1) nm.groupHeader.networkMessageNumber++;
    if(_i == 2) nm.dataSetClassId.data1++;
    lockServer(server);
    processed = UA_ReaderGroup_process(getPSM(server), readerGroup, &nm);
    unlockServer(server);
    ck_assert(!processed);
    assertTarget(true, 31, UA_STATUSCODE_GOOD);
    if(_i == 0) nm.groupHeader.groupVersionEnabled = false;
    if(_i == 1) nm.groupHeader.networkMessageNumberEnabled = false;
    if(_i == 2) nm.dataSetClassIdEnabled = false;
    ck_assert_uint_eq(UA_DataSetReader_checkIdentifier(getPSM(server), reader, &nm),
                      UA_STATUSCODE_BADNOTFOUND);
    /* Null settings disable the filters. */
    UA_UadpDataSetReaderMessageDataType *stored =
        (UA_UadpDataSetReaderMessageDataType*)reader->config.messageSettings.content.decoded.data;
    stored->groupVersion = 0;
    stored->networkMessageNumber = 0;
    stored->dataSetClassId = UA_GUID_NULL;
    ck_assert_uint_eq(UA_DataSetReader_checkIdentifier(getPSM(server), reader, &nm),
                      UA_STATUSCODE_GOOD);
} END_TEST

static UA_ByteString
encodeFields(UA_UInt16 groupId, UA_UInt16 number, UA_Int32 value,
             UA_Boolean network, UA_UInt16 count) {
    UA_NetworkMessage nm = {0};
    nm.version = 1;
    nm.networkMessageType = UA_NETWORKMESSAGE_DATASET;
    nm.payloadHeaderEnabled = true;
    nm.messageCount = 1;
    nm.dataSetWriterIds[0] = 17;
    nm.groupHeaderEnabled = true;
    nm.groupHeader.writerGroupIdEnabled = groupId != 0;
    nm.groupHeader.writerGroupId = groupId;
    nm.groupHeader.sequenceNumberEnabled = network;
    nm.groupHeader.sequenceNumber = number;
    UA_DataValue fields[2] = {0};
    UA_Int32 second = value + 100;
    fields[0].hasValue = fields[1].hasValue = true;
    UA_Variant_setScalar(&fields[0].value, &value, &UA_TYPES[UA_TYPES_INT32]);
    UA_Variant_setScalar(&fields[1].value, &second, &UA_TYPES[UA_TYPES_INT32]);
    UA_DataSetMessage msg = {0};
    msg.header.dataSetMessageValid = true;
    /* This fixture uses zero to request an unnumbered packet. */
    msg.header.dataSetMessageSequenceNrEnabled = !network && number != 0;
    msg.header.dataSetMessageSequenceNr = number;
    msg.fieldCount = count;
    msg.data.keyFrameFields = fields;
    nm.payload.dataSetMessages = &msg;
    UA_ByteString packet = UA_BYTESTRING_NULL;
    ck_assert_uint_eq(UA_NetworkMessage_encodeBinary(&nm, &packet, NULL), UA_STATUSCODE_GOOD);
    return packet;
}

static UA_ByteString
encodeSample(UA_UInt16 groupId, UA_UInt16 number, UA_Int32 value, UA_Boolean network) {
    return encodeFields(groupId, number, value, network, 1);
}

static void
waitForFirstPacket(void) {
    getPSM(server)->drv.state = UA_LIFECYCLESTATE_STARTED;
    readerGroup->linkedConnection->head.state = UA_PUBSUBSTATE_OPERATIONAL;
    readerGroup->head.state = UA_PUBSUBSTATE_OPERATIONAL;
    reader->head.state = UA_PUBSUBSTATE_PREOPERATIONAL;
    reader->hasReceived = false;
    reader->config.messageReceiveTimeout = 100;
}

static void
expectReaderActivation(UA_Server *s, UA_NodeId id, UA_PubSubState *target) {
    ck_assert(UA_NodeId_equal(&id, &reader->head.identifier));
    readerNotifications++;
}

/* Receive a message with a timestamp. Return the SourceTimestamp of the target. */
static UA_DateTime
receiveTimestamp(UA_FieldEncoding encoding, UA_Boolean delta, UA_UInt16 number,
                 UA_Int32 value, UA_DateTime timestamp) {
    UA_DataSetMessage_DeltaFrameField field = {0};
    field.value.hasValue = true;
    UA_Variant_setScalar(&field.value.value, &value, &UA_TYPES[UA_TYPES_INT32]);
    UA_DataSetMessage msg = {0};
    msg.header.dataSetMessageValid = true;
    msg.header.fieldEncoding = encoding;
    msg.header.dataSetMessageSequenceNrEnabled = true;
    msg.header.dataSetMessageSequenceNr = number;
    msg.header.timestampEnabled = true;
    msg.header.timestamp = timestamp;
    msg.fieldCount = 1;
    if(delta) {
        msg.header.dataSetMessageType = UA_DATASETMESSAGE_DATADELTAFRAME;
        msg.data.deltaFrameFields = &field;
    } else {
        msg.data.keyFrameFields = &field.value;
    }
    UA_NetworkMessage nm = {0};
    nm.version = 1;
    nm.networkMessageType = UA_NETWORKMESSAGE_DATASET;
    nm.payloadHeaderEnabled = true;
    nm.messageCount = 1;
    nm.dataSetWriterIds[0] = 17;
    nm.payload.dataSetMessages = &msg;
    UA_DataSetMessage_EncodingMetaData emd = {0};
    emd.dataSetWriterId = 17;
    emd.fieldsSize = 1;
    emd.fields = reader->config.dataSetMetaData.fields;
    UA_NetworkMessage_EncodingOptions eo = {1, &emd};
    UA_ByteString packet = UA_BYTESTRING_NULL;
    ck_assert_uint_eq(UA_NetworkMessage_encodeBinary(&nm, &packet, &eo), UA_STATUSCODE_GOOD);
    injectPacket(packet);
    UA_ByteString_clear(&packet);
    assertTarget(true, value, UA_STATUSCODE_GOOD);

    UA_ReadValueId rvi;
    UA_ReadValueId_init(&rvi);
    rvi.nodeId = targetId;
    rvi.attributeId = UA_ATTRIBUTEID_VALUE;
    UA_DataValue dv = UA_Server_read(server, &rvi, UA_TIMESTAMPSTORETURN_SOURCE);
    ck_assert(dv.hasSourceTimestamp);
    UA_DateTime res = dv.sourceTimestamp;
    UA_DataValue_clear(&dv);
    return res;
}

START_TEST(SharedMessageTimestamp) {
    UA_DateTime ts = 1000 * UA_DATETIME_SEC;
    reader->config.keyFrameCount = 10;
    ck_assert_int_eq(receiveTimestamp(UA_FIELDENCODING_VARIANT, false, 1, 10, ts), ts);
    ck_assert_int_eq(receiveTimestamp(UA_FIELDENCODING_VARIANT, true, 2, 11, ts + 1), ts + 1);
    ck_assert_int_eq(receiveTimestamp(UA_FIELDENCODING_RAWDATA, false, 3, 12, ts + 2), ts + 2);

    /* The publisher has left out the timestamp of the DataValue */
    ck_assert_int_ne(receiveTimestamp(UA_FIELDENCODING_DATAVALUE, false, 4, 13, ts + 3), ts + 3);
} END_TEST

/* Without TimestampWrite the session still updates the value */
START_TEST(SharedTimestampWithoutPermission) {
    UA_FieldEncoding encoding = _i ? UA_FIELDENCODING_RAWDATA : UA_FIELDENCODING_VARIANT;
    UA_DateTime ts = 1000 * UA_DATETIME_SEC;
    ck_assert_uint_eq(UA_Server_writeAccessLevel(server, targetId, UA_ACCESSLEVELMASK_READ |
                                                 UA_ACCESSLEVELMASK_WRITE), UA_STATUSCODE_GOOD);
    reader->config.sessionId = newSession();
    ck_assert_int_ne(receiveTimestamp(encoding, false, 1, 10, ts), ts);
} END_TEST

START_TEST(FirstPacketStartsReader) {
    /* Only the waiting reader enters its state machine. */
    waitForFirstPacket();
    readerNotifications = 0;
    server->config.pubSubConfig.beforeStateChangeCallback = expectReaderActivation;
    UA_ByteString packet = encodeSample(0, 1, 11, true);
    injectPacket(packet);
    server->config.pubSubConfig.beforeStateChangeCallback = NULL;
    ck_assert_uint_eq(readerNotifications, 1);
    ck_assert_uint_eq(reader->head.state, UA_PUBSUBSTATE_OPERATIONAL);
    assertTarget(true, 11, UA_STATUSCODE_GOOD);
    UA_ByteString_clear(&packet);
    UA_PubSubManager_asyncStop(getPSM(server));
} END_TEST

START_TEST(FailedReaderActivation) {
    waitForFirstPacket();
    UA_ByteString first = encodeSample(0, 1, 11, true);
    for(size_t i = 0; i < UA_SESSIONSTACK_MAX; i++)
        ck_assert_uint_eq(UA_Server_pushSession(server, NULL), UA_STATUSCODE_GOOD);
    injectPacket(first);
    for(size_t i = 0; i < UA_SESSIONSTACK_MAX; i++)
        ck_assert_uint_eq(UA_Server_popSession(server), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(readerGroup->head.state, UA_PUBSUBSTATE_OPERATIONAL);
    ck_assert_uint_eq(reader->head.state, UA_PUBSUBSTATE_ERROR);
    ck_assert(!reader->hasReceived);
    assertTarget(true, 123, UA_STATUSCODE_GOOD);

    /* The failed reader waits for a retry of its first key frame. */
    injectPacket(first);
    ck_assert_uint_eq(reader->head.state, UA_PUBSUBSTATE_ERROR);
    ck_assert_uint_eq(UA_Server_enableDataSetReader(server, reader->head.identifier),
                      UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(reader->head.state, UA_PUBSUBSTATE_PREOPERATIONAL);
    ck_assert_uint_eq(reader->msgRcvTimeoutTimerId, 0);
    injectPacket(first);
    UA_ByteString_clear(&first);
    ck_assert_uint_ne(reader->msgRcvTimeoutTimerId, 0);
    assertTarget(true, 11, UA_STATUSCODE_GOOD);
    UA_PubSubManager_asyncStop(getPSM(server));
} END_TEST

static unsigned fallbackWrites;

static void
remapDuringFallback(UA_Server *s, const UA_NodeId *sessionId, void *sessionContext,
                    const UA_NodeId *nodeId, void *nodeContext,
                    const UA_NumericRange *range, const UA_DataValue *value) {
    fallbackWrites++;
    UA_NodeId id = reader->head.identifier;
    ck_assert_uint_eq(UA_Server_updateDataSetReaderConfig(s, id, &reader->config),
                      UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(UA_Server_setDataSetReaderTargetVariables(s, id, 0, NULL),
                      UA_STATUSCODE_GOOD);
}

/* The reader is already disabled when writing fallback values. The remaining
 * writes end when a callback replaces the mapping. */
START_TEST(ReplaceFallbackTargets) {
    UA_ValueSourceNotifications n = {NULL, remapDuringFallback};
    ck_assert_uint_eq(UA_Server_setVariableNode_internalValueSource(server, targetId, NULL, &n),
                      UA_STATUSCODE_GOOD);
    fallbackWrites = 0;
    UA_NodeId id = reader->head.identifier;
    ck_assert_uint_eq(UA_Server_disableDataSetReader(server, id), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(fallbackWrites, 1);
    ck_assert_uint_eq(reader->config.subscribedDataSet.target.targetVariablesSize, 0);
} END_TEST

static UA_ByteString newerPacket;

static void
receiveDuringActivation(UA_Server *s, UA_NodeId id, UA_PubSubState state,
                        UA_StatusCode reason) {
    if(state != UA_PUBSUBSTATE_OPERATIONAL || !UA_NodeId_equal(&id, &reader->head.identifier))
        return;
    s->config.pubSubConfig.stateChangeCallback = NULL;
    injectPacket(newerPacket);
    /* Activation belongs to the outer packet. Neither packet has written yet. */
    assertTarget(true, 123, UA_STATUSCODE_GOOD);
}

START_TEST(WireGroupFilter) {
    waitForFirstPacket();
    reader->config.writerGroupId = _i ? 42 : 0;
    UA_ByteString a = encodeSample(42, 1, 11, true);
    UA_ByteString b = encodeSample(43, 1, 22, true);
    injectPacket(a);
    assertTarget(true, 11, UA_STATUSCODE_GOOD);
    injectPacket(b);
    assertTarget(true, _i ? 11 : 22, UA_STATUSCODE_GOOD);
    /* Retransmitting the first group must not overwrite the second. */
    injectPacket(a);
    assertTarget(true, _i ? 11 : 22, UA_STATUSCODE_GOOD);
    UA_ByteString_clear(&a);
    UA_ByteString_clear(&b);
    UA_PubSubManager_asyncStop(getPSM(server));
} END_TEST

static UA_NodeId nestedCaller;
static unsigned targetWrites;
static UA_Boolean interruptWrite;
static UA_Boolean stopOnWrite;
static UA_ByteString followingPacket;

static void
receiveDuringWrite(UA_Server *s, const UA_NodeId *sessionId, void *sessionContext,
                   const UA_NodeId *nodeId, void *nodeContext,
                   const UA_NumericRange *range, const UA_DataValue *value) {
    /* Disabling the reader can itself write the initial fallback. */
    if(value->hasStatus && value->status == UA_STATUSCODE_UNCERTAINLASTUSABLEVALUE)
        return;
    if(value->hasValue && value->value.data) {
        targetWrites++;
        ck_assert_int_eq(*(UA_Int32*)value->value.data, (UA_Int32)targetWrites * 11);
        if(targetWrites == 2)
            ck_assert(UA_NodeId_equal(sessionId, &nestedCaller));
        else
            ck_assert(UA_NodeId_equal(sessionId, &s->adminSession.sessionId));
    }
    if(!interruptWrite)
        return;
    interruptWrite = false;
    if(stopOnWrite) {
        ck_assert_uint_eq(UA_Server_disableDataSetReader(s, reader->head.identifier),
                          UA_STATUSCODE_GOOD);
        return;
    }
    ck_assert_uint_eq(UA_Server_pushSession(s, &nestedCaller), UA_STATUSCODE_GOOD);
    injectPacket(newerPacket);
    ck_assert_uint_eq(UA_Server_popSession(s), UA_STATUSCODE_GOOD);
    injectPacket(followingPacket);
    /* The caller owns the buffers only until the injection returns. */
    UA_ByteString_clear(&newerPacket);
    UA_ByteString_clear(&followingPacket);
    assertTarget(true, 11, UA_STATUSCODE_GOOD);
}

/* The first target needs no history. The second keeps its own last
 * sample until its mapping is replaced, even with the same target count. */
START_TEST(MixedTargetHistory) {
    UA_NodeId other = addInteger("other", 0);
    ck_assert_uint_eq(UA_Server_writeAccessLevel(server, other, UA_ACCESSLEVELMASK_READ |
        UA_ACCESSLEVELMASK_WRITE | UA_ACCESSLEVELMASK_STATUSWRITE), UA_STATUSCODE_GOOD);
    UA_FieldTargetDataType tv[2] = {0};
    tv[0].targetNodeId = targetId;
    tv[1].targetNodeId = other;
    tv[0].attributeId = tv[1].attributeId = UA_ATTRIBUTEID_VALUE;
    tv[1].overrideValueHandling = UA_OVERRIDEVALUEHANDLING_LASTUSABLEVALUE;
    UA_TargetVariablesDataType targets = {2, tv};
    reader->head.state = UA_PUBSUBSTATE_DISABLED;
    ck_assert_uint_eq(UA_DataSetReader_copyTargetVariables(getPSM(server), reader, &targets), UA_STATUSCODE_GOOD);
    reader->head.state = UA_PUBSUBSTATE_OPERATIONAL;
    UA_ByteString packet = encodeFields(0, 1, 11, false, 2);
    injectPacket(packet);
    UA_ByteString_clear(&packet);
    assertTarget(true, 11, UA_STATUSCODE_GOOD);
    assertNode(other, true, 111, UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(reader->lastUsableValuesSize, 2);
    ck_assert(!reader->lastUsableValues[0].hasValue);
    ck_assert(reader->lastUsableValues[1].hasValue);

    ck_assert_uint_eq(UA_Server_disableDataSetReader(server, reader->head.identifier),
                      UA_STATUSCODE_GOOD);
    assertTarget(false, 0, UA_STATUSCODE_BADOUTOFSERVICE);
    assertNode(other, true, 111, UA_STATUSCODE_UNCERTAINLASTUSABLEVALUE);
    tv[1].overrideValueHandling = UA_OVERRIDEVALUEHANDLING_DISABLED;
    ck_assert_uint_eq(UA_DataSetReader_copyTargetVariables(getPSM(server), reader, &targets), UA_STATUSCODE_GOOD);
    ck_assert_ptr_null(reader->lastUsableValues);
    ck_assert_uint_eq(reader->lastUsableValuesSize, 0);
} END_TEST

START_TEST(NestedTargetWrite) {
    UA_NodeId other = addInteger("second target", 0);
    ck_assert_uint_eq(UA_Server_writeAccessLevel(server, other, UA_ACCESSLEVELMASK_READ |
        UA_ACCESSLEVELMASK_WRITE | UA_ACCESSLEVELMASK_STATUSWRITE), UA_STATUSCODE_GOOD);
    UA_DataSetMetaDataType *md = &reader->config.dataSetMetaData;
    UA_FieldMetaData field = md->fields[0];
    ck_assert_uint_eq(UA_Array_appendCopy((void**)&md->fields, &md->fieldsSize, &field,
                                         &UA_TYPES[UA_TYPES_FIELDMETADATA]), UA_STATUSCODE_GOOD);
    UA_FieldTargetDataType tv[2] = {0};
    tv[0].targetNodeId = targetId;
    tv[1].targetNodeId = other;
    tv[0].attributeId = tv[1].attributeId = UA_ATTRIBUTEID_VALUE;
    UA_Boolean keepHistory = _i >= 3;
    if(keepHistory)
        tv[0].overrideValueHandling = tv[1].overrideValueHandling =
            UA_OVERRIDEVALUEHANDLING_LASTUSABLEVALUE;
    UA_TargetVariablesDataType targets = {2, tv};
    reader->head.state = UA_PUBSUBSTATE_DISABLED;
    ck_assert_uint_eq(UA_DataSetReader_copyTargetVariables(getPSM(server), reader, &targets), UA_STATUSCODE_GOOD);
    reader->head.state = UA_PUBSUBSTATE_PREOPERATIONAL;

    UA_ValueSourceNotifications n = {NULL, receiveDuringWrite};
    ck_assert_uint_eq(UA_Server_setVariableNode_internalValueSource(server, targetId, NULL, &n),
                      UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(UA_Server_createSession(server, NULL, NULL, &nestedCaller),
                      UA_STATUSCODE_GOOD);
    targetWrites = 0;
    interruptWrite = true;
    stopOnWrite = _i % 3 == 2;
    UA_Boolean network = _i % 3 == 1;
    UA_ByteString first = encodeFields(0, 1, 11, network, 2);
    if(!stopOnWrite) {
        newerPacket = encodeFields(0, 2, 22, network, 2);
        followingPacket = encodeFields(0, 3, 33, network, 2);
    }
    injectPacket(first);
    UA_ByteString_clear(&first);
    ck_assert(!interruptWrite);
    ck_assert_uint_eq(targetWrites, stopOnWrite ? 1 : 3);
    ck_assert_uint_eq(UA_Server_closeSession(server, &nestedCaller), UA_STATUSCODE_GOOD);
    if(stopOnWrite) {
        ck_assert_uint_eq(reader->head.state, UA_PUBSUBSTATE_DISABLED);
        assertNode(other, keepHistory, 0, keepHistory ?
                   UA_STATUSCODE_UNCERTAINLASTUSABLEVALUE : UA_STATUSCODE_BADOUTOFSERVICE);
    } else {
        assertTarget(true, 33, UA_STATUSCODE_GOOD);
        assertNode(other, true, 133, UA_STATUSCODE_GOOD);
    }

    if(keepHistory && !stopOnWrite) {
        ck_assert_uint_eq(reader->lastUsableValuesSize, 2);
        ck_assert_int_eq(*(UA_Int32*)reader->lastUsableValues[0].value.data, 33);
        ck_assert_int_eq(*(UA_Int32*)reader->lastUsableValues[1].value.data, 133);
    } else {
        ck_assert_ptr_null(reader->lastUsableValues);
    }
} END_TEST

static UA_Boolean restartReader, closeCaller;

static void
queueDuringWrite(UA_Server *s, const UA_NodeId *sessionId, void *sessionContext,
                 const UA_NodeId *nodeId, void *nodeContext,
                 const UA_NumericRange *range, const UA_DataValue *value) {
    if(!value->hasValue || !value->value.data)
        return;
    UA_Int32 current = *(UA_Int32*)value->value.data;
    targetWrites++;
    ck_assert_int_eq(current, (UA_Int32)targetWrites * 11);
    if(restartReader || closeCaller) {
        if(targetWrites != 1)
            return;
        ck_assert_uint_eq(UA_Server_pushSession(s, &nestedCaller), UA_STATUSCODE_GOOD);
        injectPacket(newerPacket);
        ck_assert_uint_eq(UA_Server_popSession(s), UA_STATUSCODE_GOOD);
        if(closeCaller) {
            ck_assert_uint_eq(UA_Server_closeSession(s, &nestedCaller), UA_STATUSCODE_GOOD);
            return;
        }
        /* Stopping this write must not let the next packet jump the queue. */
        UA_NodeId id = reader->head.identifier;
        ck_assert_uint_eq(UA_Server_disableDataSetReader(s, id), UA_STATUSCODE_GOOD);
        ck_assert_uint_eq(UA_Server_enableDataSetReader(s, id), UA_STATUSCODE_GOOD);
        injectPacket(followingPacket);
        return;
    }

    /* Only one packet is pending at a time. Bound total feedback, even
     * when draining the queue triggers another write. */
    ck_assert_uint_le(targetWrites, 17);
    UA_ByteString next = encodeSample(0, 0, current + 11, false);
    injectPacket(next);
    UA_ByteString_clear(&next);
}

START_TEST(DeferredPackets) {
    waitForFirstPacket();
    restartReader = _i == 0;
    closeCaller = _i == 1;
    targetWrites = 0;
    UA_ValueSourceNotifications n = {NULL, queueDuringWrite};
    ck_assert_uint_eq(UA_Server_setVariableNode_internalValueSource(server, targetId, NULL, &n),
                      UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(UA_Server_createSession(server, NULL, NULL, &nestedCaller),
                      UA_STATUSCODE_GOOD);
    UA_ByteString first = encodeSample(0, 0, 11, false);
    newerPacket = encodeSample(0, 0, 22, false);
    followingPacket = encodeSample(0, 0, 33, false);
    injectPacket(first);
    ck_assert_uint_eq(targetWrites, restartReader ? 3 : closeCaller ? 1 : 17);
    assertTarget(true, (UA_Int32)targetWrites * 11, UA_STATUSCODE_GOOD);
    if(!closeCaller)
        ck_assert_uint_eq(UA_Server_closeSession(server, &nestedCaller), UA_STATUSCODE_GOOD);
    UA_ByteString_clear(&first);
    UA_ByteString_clear(&newerPacket);
    UA_ByteString_clear(&followingPacket);
    UA_PubSubManager_asyncStop(getPSM(server));
} END_TEST

START_TEST(NestedWireDelivery) {
    /* Start the reader with either sequence counter enabled or both omitted. */
    waitForFirstPacket();
    UA_Boolean numbered = _i != 2;
    UA_Boolean network = _i == 1;
    UA_ByteString first = encodeSample(0, numbered ? 1 : 0, 11, network);
    newerPacket = encodeSample(0, numbered ? 2 : 0, 22, network);
    server->config.pubSubConfig.stateChangeCallback = receiveDuringActivation;
    injectPacket(first);
    ck_assert(!server->config.pubSubConfig.stateChangeCallback);
    assertTarget(true, 22, UA_STATUSCODE_GOOD);
    if(numbered) {
        injectPacket(first);
        assertTarget(true, 22, UA_STATUSCODE_GOOD);
    }
    UA_ByteString_clear(&first);
    UA_ByteString_clear(&newerPacket);
    UA_PubSubManager_asyncStop(getPSM(server));
} END_TEST

static void
injectFromFirstGroup(UA_Server *s, const UA_NodeId *sessionId, void *sessionContext,
                     const UA_NodeId *nodeId, void *nodeContext,
                     const UA_NumericRange *range, const UA_DataValue *value) {
    if(!value->hasValue || !value->value.data)
        return;
    targetWrites++;
    ck_assert_int_eq(*(UA_Int32*)value->value.data, (UA_Int32)targetWrites * 11);
    if(targetWrites == 1) {
        injectPacket(newerPacket);
        /* The second group has yet to see even the first packet. */
        assertTarget(true, 123, UA_STATUSCODE_GOOD);
    } else {
        assertTarget(true, 11, UA_STATUSCODE_GOOD);
    }
}

START_TEST(NestedGroupDelivery) {
    UA_NodeId connection = readerGroup->linkedConnection->head.identifier;
    UA_ReaderGroupConfig gc = {0};
    gc.name = UA_STRING("second group");
    UA_NodeId groupId, readerId;
    ck_assert_uint_eq(UA_Server_addReaderGroup(server, connection, &gc, &groupId),
                      UA_STATUSCODE_GOOD);
    UA_DataSetReaderConfig rc = {0};
    rc.name = UA_STRING("second reader");
    rc.dataSetWriterId = 17;
    rc.dataSetMetaData = reader->config.dataSetMetaData;
    ck_assert_uint_eq(UA_Server_addDataSetReader(server, groupId, &rc, &readerId),
                      UA_STATUSCODE_GOOD);
    UA_FieldTargetDataType tv = {0};
    tv.targetNodeId = addInteger("other", 0);
    tv.attributeId = UA_ATTRIBUTEID_VALUE;
    ck_assert_uint_eq(UA_Server_setDataSetReaderTargetVariables(server, readerId, 1, &tv),
                      UA_STATUSCODE_GOOD);
    UA_DataSetReader *other = UA_DataSetReader_find(getPSM(server), readerId);
    other->head.state = other->linkedReaderGroup->head.state = UA_PUBSUBSTATE_OPERATIONAL;
    other->hasReceived = true;

    /* Groups are inserted at the head. Inject from the first group visited. */
    ck_assert_ptr_eq(LIST_FIRST(&readerGroup->linkedConnection->readerGroups),
                     other->linkedReaderGroup);
    UA_ValueSourceNotifications n = {NULL, injectFromFirstGroup};
    ck_assert_uint_eq(UA_Server_setVariableNode_internalValueSource(server, tv.targetNodeId,
                                                                    NULL, &n),
                      UA_STATUSCODE_GOOD);
    targetWrites = 0;
    UA_ByteString first = encodeSample(0, _i ? 1 : 0, 11, _i == 2);
    newerPacket = encodeSample(0, _i ? 2 : 0, 22, _i == 2);
    injectPacket(first);
    ck_assert_uint_eq(targetWrites, 2);
    assertNode(tv.targetNodeId, true, 22, UA_STATUSCODE_GOOD);
    assertTarget(true, 22, UA_STATUSCODE_GOOD);
    UA_ByteString_clear(&first);
    UA_ByteString_clear(&newerPacket);
} END_TEST

static unsigned stopAt;

static void
removeDuringWrite(UA_Server *s, const UA_NodeId *sessionId, void *sessionContext,
                  const UA_NodeId *nodeId, void *nodeContext,
                  const UA_NumericRange *range, const UA_DataValue *value) {
    if(!value->hasValue || !value->value.data)
        return;
    targetWrites++;
    UA_NodeId group = readerGroup->head.identifier;
    injectPacket(newerPacket); /* Dropped, as its target is removed */
    UA_StatusCode res;
    if(stopAt == 0) {
        ck_assert_uint_eq(UA_Server_disableReaderGroup(s, group), UA_STATUSCODE_GOOD);
        res = UA_Server_removeDataSetReader(s, reader->head.identifier);
    } else if(stopAt == 1) {
        res = UA_Server_removeReaderGroup(s, group);
    } else {
        res = UA_Server_removePubSubConnection(s, readerGroup->linkedConnection->head.identifier);
    }
    ck_assert_uint_eq(res, UA_STATUSCODE_GOOD);
}

/* The current delivery ends without touching freed memory */
START_TEST(RemoveDuringDelivery) {
    UA_ValueSourceNotifications n = {NULL, removeDuringWrite};
    ck_assert_uint_eq(UA_Server_setVariableNode_internalValueSource(server, targetId, NULL, &n),
                      UA_STATUSCODE_GOOD);
    UA_PubSubManager *psm = getPSM(server);
    UA_NodeId readerId = reader->head.identifier;
    targetWrites = 0;
    stopAt = (unsigned)_i;
    UA_ByteString first = encodeSample(0, 1, 11, false);
    newerPacket = encodeSample(0, 2, 22, false);
    injectPacket(first);
    ck_assert_uint_eq(targetWrites, 1);
    ck_assert_ptr_null(UA_DataSetReader_find(psm, readerId));
    ck_assert_ptr_nonnull(psm->deleteList);
    UA_ByteString_clear(&first);
    UA_ByteString_clear(&newerPacket);
    reader = NULL;
} END_TEST

static void
stopDuringBatch(UA_Server *s, const UA_NodeId *sessionId, void *sessionContext,
                const UA_NodeId *nodeId, void *nodeContext,
                const UA_NumericRange *range, const UA_DataValue *value) {
    if(!value->hasValue || !value->value.data || ++targetWrites != stopAt)
        return;
    UA_NodeId id = reader->head.identifier;
    ck_assert_uint_eq(UA_Server_disableDataSetReader(s, id), UA_STATUSCODE_GOOD);
    if(restartReader)
        ck_assert_uint_eq(UA_Server_enableDataSetReader(s, id), UA_STATUSCODE_GOOD);
}

static UA_ByteString
encodeBatch(UA_Boolean payloadHeader) {
    UA_NetworkMessage nm = {0};
    nm.version = 1;
    nm.messageCount = 2;
    nm.payloadHeaderEnabled = payloadHeader;
    nm.dataSetWriterIds[0] = 17;
    nm.dataSetWriterIds[1] = 18;
    nm.groupHeaderEnabled = true;
    nm.groupHeader.sequenceNumberEnabled = true;
    nm.groupHeader.sequenceNumber = 9;
    UA_DataValue fields[2] = {0};
    UA_Int32 values[2] = {11, 22};
    UA_DataSetMessage msg[2] = {0};
    for(size_t i = 0; i < 2; i++) {
        fields[i].hasValue = true;
        UA_Variant_setScalar(&fields[i].value, &values[i], &UA_TYPES[UA_TYPES_INT32]);
        msg[i].header.dataSetMessageValid = true;
        msg[i].fieldCount = 1;
        msg[i].data.keyFrameFields = &fields[i];
    }
    nm.payload.dataSetMessages = msg;
    UA_ByteString packet = UA_BYTESTRING_NULL;
    ck_assert_uint_eq(UA_NetworkMessage_encodeBinary(&nm, &packet, NULL), UA_STATUSCODE_GOOD);
    return packet;
}

/* The PayloadHeader delimits every message. One that cannot be decoded
 * must not take the data of its neighbors with it. */
START_TEST(InvalidMessageKeepsBatch) {
    readerGroup->head.state = UA_PUBSUBSTATE_DISABLED;
    UA_DataSetReaderConfig rc = {0};
    rc.name = UA_STRING("second reader");
    rc.dataSetWriterId = 18;
    rc.dataSetMetaData = reader->config.dataSetMetaData;
    UA_NodeId id;
    ck_assert_uint_eq(UA_Server_addDataSetReader(server, readerGroup->head.identifier, &rc, &id),
                      UA_STATUSCODE_GOOD);
    UA_FieldTargetDataType tv = {0};
    tv.targetNodeId = addInteger("second target", 0);
    tv.attributeId = UA_ATTRIBUTEID_VALUE;
    ck_assert_uint_eq(UA_Server_setDataSetReaderTargetVariables(server, id, 1, &tv),
                      UA_STATUSCODE_GOOD);
    UA_DataSetReader *other = UA_DataSetReader_find(getPSM(server), id);
    other->head.state = readerGroup->head.state = UA_PUBSUBSTATE_OPERATIONAL;
    other->hasReceived = true;

    /* Each message ends in a Variant with the type and an Int32. Turn the
     * type into a ByteString whose length exceeds the packet. */
    UA_ByteString packet = encodeBatch(true);
    size_t type = packet.length - (_i == 0 ? 13 : 5);
    ck_assert_uint_eq(packet.data[type], UA_NS0ID_INT32);
    packet.data[type] = UA_NS0ID_BYTESTRING;
    injectPacket(packet);
    assertTarget(true, _i == 0 ? 123 : 11, UA_STATUSCODE_GOOD);
    assertNode(tv.targetNodeId, true, _i == 0 ? 22 : 0, UA_STATUSCODE_GOOD);
    UA_ByteString_clear(&packet);
} END_TEST

START_TEST(BatchRouting) {
    /* The decoder assigns headerless slots in configuration order.
     * Disabled readers retain their slots, even with repeated zero ids. */
    UA_Boolean header = _i == 0;
    UA_Boolean unassigned = _i >= 2;
    readerGroup->head.state = UA_PUBSUBSTATE_DISABLED;
    if(unassigned)
        reader->config.dataSetWriterId = 0;
    UA_DataSetReaderConfig rc = {0};
    rc.name = UA_STRING("second slot");
    rc.dataSetWriterId = unassigned ? 0 : 18;
    rc.dataSetMetaData = reader->config.dataSetMetaData;
    UA_NodeId id;
    ck_assert_uint_eq(UA_Server_addDataSetReader(server, readerGroup->head.identifier, &rc, &id),
                      UA_STATUSCODE_GOOD);
    UA_FieldTargetDataType tv = {0};
    tv.targetNodeId = addInteger("second target", 0);
    tv.attributeId = UA_ATTRIBUTEID_VALUE;
    ck_assert_uint_eq(UA_Server_setDataSetReaderTargetVariables(server, id, 1, &tv),
                      UA_STATUSCODE_GOOD);
    UA_DataSetReader *other = UA_DataSetReader_find(getPSM(server), id);
    other->head.state = readerGroup->head.state = UA_PUBSUBSTATE_OPERATIONAL;
    other->hasReceived = true;
    if(_i == 3)
        reader->head.state = UA_PUBSUBSTATE_DISABLED;
    UA_ByteString packet = encodeBatch(header);
    injectPacket(packet);
    assertTarget(true, _i == 3 ? 123 : 11, UA_STATUSCODE_GOOD);
    assertNode(tv.targetNodeId, true, 22, UA_STATUSCODE_GOOD);
    UA_ByteString_clear(&packet);
} END_TEST

START_TEST(InterruptedBatch) {
    waitForFirstPacket();
    reader->config.dataSetWriterId = 0;
    UA_ByteString packet = encodeBatch(true);
    targetWrites = 0;
    stopAt = (unsigned)(_i % 2) + 1;
    restartReader = _i >= 2;
    UA_ValueSourceNotifications n = {NULL, stopDuringBatch};
    ck_assert_uint_eq(UA_Server_setVariableNode_internalValueSource(server, targetId, NULL, &n),
                      UA_STATUSCODE_GOOD);
    injectPacket(packet);
    ck_assert_uint_eq(targetWrites, stopAt);
    ck_assert_ptr_null(reader->streams);
    if(!restartReader) {
        ck_assert_uint_eq(reader->head.state, UA_PUBSUBSTATE_DISABLED);
        ck_assert_uint_eq(UA_Server_enableDataSetReader(server, reader->head.identifier),
                          UA_STATUSCODE_GOOD);
    }

    /* A fresh activation accepts the same packet exactly once. */
    ck_assert_uint_eq(reader->head.state, UA_PUBSUBSTATE_PREOPERATIONAL);
    injectPacket(packet);
    injectPacket(packet);
    ck_assert_uint_eq(targetWrites, stopAt + 2);
    ck_assert_uint_eq(reader->head.state, UA_PUBSUBSTATE_OPERATIONAL);
    assertTarget(true, 22, UA_STATUSCODE_GOOD);
    UA_ByteString_clear(&packet);
    UA_PubSubManager_asyncStop(getPSM(server));
} END_TEST

/* A matching writer id alone must not start receive monitoring. */
START_TEST(FirstMessageVersion) {
    UA_Boolean waiting = (_i == 0);
    UA_DataSetReaderConfig siblingConfig;
    memset(&siblingConfig, 0, sizeof(siblingConfig));
    siblingConfig.name = UA_STRING("other reader");
    siblingConfig.dataSetWriterId = 18;
    siblingConfig.messageReceiveTimeout = 100;
    readerGroup->head.state = UA_PUBSUBSTATE_DISABLED;
    UA_NodeId siblingId;
    ck_assert_uint_eq(UA_Server_addDataSetReader(server, readerGroup->head.identifier,
                                                 &siblingConfig, &siblingId),
                      UA_STATUSCODE_GOOD);
    UA_PubSubManager *psm = getPSM(server);
    psm->drv.state = UA_LIFECYCLESTATE_STARTED;
    UA_DataSetReader *sibling = UA_DataSetReader_find(psm, siblingId);
    ck_assert_ptr_nonnull(sibling);
    readerGroup->linkedConnection->head.state = UA_PUBSUBSTATE_OPERATIONAL;
    readerGroup->head.state = UA_PUBSUBSTATE_OPERATIONAL;
    sibling->head.state = waiting ? UA_PUBSUBSTATE_PREOPERATIONAL : UA_PUBSUBSTATE_DISABLED;
    reader->hasReceived = false;
    reader->head.state = UA_PUBSUBSTATE_PREOPERATIONAL;
    reader->config.messageReceiveTimeout = 100;
    reader->config.dataSetMetaData.configurationVersion.majorVersion = 7;
    reader->config.dataSetMetaData.configurationVersion.minorVersion = 3;

    UA_ConfigurationVersionDataType version = {8, 3};
    ck_assert(!processVersionedSequence(1, 42, false, 17, 1, false, &version));
    version.majorVersion = 7;
    version.minorVersion = 4;
    ck_assert(!processVersionedSequence(1, 42, false, 17, 1, false, &version));
    ck_assert_uint_eq(reader->head.state, UA_PUBSUBSTATE_PREOPERATIONAL);
    ck_assert_uint_eq(reader->msgRcvTimeoutTimerId, 0);
    ck_assert_uint_eq(sibling->msgRcvTimeoutTimerId, 0);
    ck_assert_ptr_null(reader->streams);
    assertTarget(true, 123, UA_STATUSCODE_GOOD);

    /* Retry the same sequence. Only the matching reader starts. */
    version.minorVersion = 3;
    ck_assert(processVersionedSequence(1, 42, false, 17, 1, false, &version));
    ck_assert_uint_eq(readerGroup->head.state, UA_PUBSUBSTATE_OPERATIONAL);
    ck_assert_uint_eq(reader->head.state, UA_PUBSUBSTATE_OPERATIONAL);
    ck_assert_uint_gt(reader->msgRcvTimeoutTimerId, 0);
    ck_assert_uint_eq(sibling->msgRcvTimeoutTimerId, 0);
    ck_assert_uint_eq(sibling->head.state, waiting ? UA_PUBSUBSTATE_PREOPERATIONAL :
                      UA_PUBSUBSTATE_DISABLED);
    UA_DataSetMessage heartbeat = {0};
    heartbeat.header.dataSetMessageValid = true;
    UA_NetworkMessage nm = {0};
    nm.messageCount = 1;
    nm.payloadHeaderEnabled = true;
    nm.dataSetWriterIds[0] = 18;
    nm.payload.dataSetMessages = &heartbeat;
    lockServer(server);
    ck_assert_uint_eq(UA_ReaderGroup_process(psm, readerGroup, &nm), waiting);
    unlockServer(server);
    ck_assert_uint_eq(sibling->msgRcvTimeoutTimerId != 0, waiting);

    /* The group remains active. A fresh enable still needs a new key frame. */
    ck_assert_uint_eq(UA_Server_disableDataSetReader(server, siblingId), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(UA_Server_enableDataSetReader(server, siblingId), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(sibling->head.state, UA_PUBSUBSTATE_PREOPERATIONAL);
    ck_assert_uint_eq(sibling->msgRcvTimeoutTimerId, 0);
    lockServer(server);
    heartbeat.header.dataSetMessageType = UA_DATASETMESSAGE_KEEPALIVE;
    ck_assert(!UA_ReaderGroup_process(psm, readerGroup, &nm));
    heartbeat.header.dataSetMessageType = UA_DATASETMESSAGE_DATAKEYFRAME;
    ck_assert(UA_ReaderGroup_process(psm, readerGroup, &nm));
    unlockServer(server);
    ck_assert_uint_ne(sibling->msgRcvTimeoutTimerId, 0);
    ck_assert_ptr_nonnull(reader->streams);
    assertTarget(true, 42, UA_STATUSCODE_GOOD);
    UA_PubSubManager_asyncStop(psm);
} END_TEST

/* Only a received message moves the deadline. Re-evaluating the reader
 * while it remains Operational must preserve the original timer. */
START_TEST(ReceiveTimerDeadline) {
    UA_EventLoop *el = server->config.eventLoop;
    if(el->state != UA_EVENTLOOPSTATE_STARTED)
        ck_assert_uint_eq(el->start(el), UA_STATUSCODE_GOOD);
    reader->config.messageReceiveTimeout = 100;
    UA_NodeId id = reader->head.identifier;
    ck_assert_uint_eq(UA_Server_enableDataSetReader(server, id), UA_STATUSCODE_GOOD);
    UA_UInt64 timer = reader->msgRcvTimeoutTimerId;
    ck_assert_uint_ne(timer, 0);
    if(_i == 2) {
        /* Simulate a dispatched timer arriving after the reader has
         * returned to waiting for its first key frame. */
        reader->head.state = UA_PUBSUBSTATE_PREOPERATIONAL;
        UA_fakeSleep(101);
        ck_assert_uint_eq(el->run(el, 0), UA_STATUSCODE_GOOD);
        ck_assert_uint_eq(reader->head.state, UA_PUBSUBSTATE_PREOPERATIONAL);
        ck_assert_uint_eq(UA_Server_disableDataSetReader(server, id), UA_STATUSCODE_GOOD);
        ck_assert_uint_eq(reader->msgRcvTimeoutTimerId, 0);
        return;
    }
    UA_fakeSleep(60);
    if(_i == 0)
        ck_assert_uint_eq(UA_Server_enableDataSetReader(server, id), UA_STATUSCODE_GOOD);
    else
        processValue(42, UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(reader->msgRcvTimeoutTimerId, timer);
    UA_fakeSleep(41);
    ck_assert_uint_eq(el->run(el, 0), UA_STATUSCODE_GOOD);
    if(_i != 0) {
        ck_assert_uint_eq(reader->head.state, UA_PUBSUBSTATE_OPERATIONAL);
        assertTarget(true, 42, UA_STATUSCODE_GOOD);
        UA_fakeSleep(60);
        ck_assert_uint_eq(el->run(el, 0), UA_STATUSCODE_GOOD);
    }
    ck_assert_uint_eq(reader->head.state, UA_PUBSUBSTATE_PREOPERATIONAL);
    ck_assert_uint_eq(reader->msgRcvTimeoutTimerId, 0);
    assertTarget(false, 0, UA_STATUSCODE_BADNOCOMMUNICATION);
} END_TEST

static void
countWarnings(void *context, UA_LogLevel level, UA_LogCategory category,
              const char *msg, va_list args) {
    if(level == UA_LOGLEVEL_WARNING)
        (*(unsigned*)context)++;
}

/* Messages for other writers or for a disabled reader are not a failure, also
 * on a dedicated channel where only this group receives. */
START_TEST(UnwantedMessageIsNotReported) {
    UA_Boolean json = _i == 2 || _i == 3;
    UA_ByteString packet;
    if(json) {
#ifdef UA_ENABLE_JSON_ENCODING
        readerGroup->config.encodingMimeType = UA_PUBSUB_ENCODING_JSON;
        UA_ByteString text = UA_STRING("{\"MessageType\":\"ua-data\",\"Messages\":["
                                       "{\"DataSetWriterId\":17,\"Payload\":{\"value\":61}}]}");
        ck_assert_uint_eq(UA_ByteString_copy(&text, &packet), UA_STATUSCODE_GOOD);
#else
        return;
#endif
    } else {
        packet = encodeBatch(_i != 4);
        if(_i == 4) /* Undecodable, but the only reader is disabled */
            packet.data[packet.length - 13] = UA_NS0ID_BYTESTRING;
    }
    if(_i == 0 || _i == 2)
        reader->config.dataSetWriterId = 99;
    else
        reader->head.state = UA_PUBSUBSTATE_DISABLED;
    unsigned warnings = 0;
    UA_Logger logger = {countWarnings, &warnings, NULL};
    UA_PubSubManager *psm = getPSM(server);
    UA_Logger *original = psm->logging;
    psm->logging = &logger;
    lockServer(server);
    UA_PubSubConnection_process(psm, readerGroup->linkedConnection, readerGroup, packet);
    unlockServer(server);
    psm->logging = original;
    UA_ByteString_clear(&packet);
    ck_assert_uint_eq(warnings, 0);
    assertTarget(true, 123, UA_STATUSCODE_GOOD);
} END_TEST

/* A waiting reader needs a compatible key frame. Keep-alives only renew
 * the deadline of an already operational reader (Part 14, 6.2.1, 6.2.9.6). */
START_TEST(FirstMessageEligibility) {
    UA_PubSubManager *psm = getPSM(server);
    psm->drv.state = UA_LIFECYCLESTATE_STARTED;
    readerGroup->linkedConnection->head.state = UA_PUBSUBSTATE_OPERATIONAL;
    reader->hasReceived = false;
    reader->head.state = UA_PUBSUBSTATE_PREOPERATIONAL;
    reader->config.messageReceiveTimeout = 100;
    reader->config.keyFrameCount = 10;
    UA_DataSetMessage dsm = {0};
    UA_DataValue fields[2] = {0};
    dsm.header.dataSetMessageValid = true;
    UA_NetworkMessage nm = {0};
    nm.messageCount = 1;
    nm.payload.dataSetMessages = &dsm;
    nm.payloadHeaderEnabled = true;
    nm.dataSetWriterIds[0] = 17;
    if(_i == 0) {
        dsm.fieldCount = 2;
        dsm.data.keyFrameFields = fields;
    } else if(_i == 1) {
        dsm.header.dataSetMessageType = UA_DATASETMESSAGE_DATADELTAFRAME;
    } else {
        dsm.header.dataSetMessageType = UA_DATASETMESSAGE_KEEPALIVE;
    }
    lockServer(server);
    ck_assert(!UA_ReaderGroup_process(psm, readerGroup, &nm));
    ck_assert_uint_eq(reader->head.state, UA_PUBSUBSTATE_PREOPERATIONAL);
    ck_assert_uint_eq(reader->msgRcvTimeoutTimerId, 0);
    ck_assert_ptr_null(reader->streams);

    /* Only a heartbeat reader can start on a zero-field key frame. */
    dsm.header.dataSetMessageType = UA_DATASETMESSAGE_DATAKEYFRAME;
    dsm.fieldCount = 0;
    ck_assert(!UA_ReaderGroup_process(psm, readerGroup, &nm));
    UA_TargetVariablesDataType_clear(&reader->config.subscribedDataSet.target);
    ck_assert(!UA_ReaderGroup_process(psm, readerGroup, &nm));
    UA_DataSetMetaDataType_clear(&reader->config.dataSetMetaData);
    dsm.header.configVersionMajorVersionEnabled = true;
    dsm.header.configVersionMajorVersion = 1;
    ck_assert(!UA_ReaderGroup_process(psm, readerGroup, &nm));
    dsm.header.configVersionMajorVersion = 0;
    ck_assert(UA_ReaderGroup_process(psm, readerGroup, &nm));
    ck_assert_uint_eq(reader->head.state, UA_PUBSUBSTATE_OPERATIONAL);
    ck_assert_uint_ne(reader->msgRcvTimeoutTimerId, 0);
    unsigned warnings = 0;
    UA_Logger logger = {countWarnings, &warnings, NULL};
    UA_Logger *original = psm->logging;
    psm->logging = &logger;
    dsm.header.dataSetMessageType = UA_DATASETMESSAGE_KEEPALIVE;
    UA_Boolean accepted = UA_ReaderGroup_process(psm, readerGroup, &nm);
    psm->logging = original;
    ck_assert(accepted);
    ck_assert_uint_eq(warnings, 0);
    unlockServer(server);
    assertTarget(true, 123, UA_STATUSCODE_GOOD);
    UA_PubSubManager_asyncStop(psm);
} END_TEST

/* A message that cannot be decoded is dropped on its own. Report it also on a
 * dedicated channel, where no other warning follows. */
START_TEST(UndecodableMessageIsReported) {
    UA_ByteString packet;
    if(_i == 0) {
        packet = encodeBatch(true);
        packet.data[packet.length - 13] = UA_NS0ID_BYTESTRING;
    } else {
#ifdef UA_ENABLE_JSON_ENCODING
        readerGroup->config.encodingMimeType = UA_PUBSUB_ENCODING_JSON;
        UA_ByteString json = UA_STRING("{\"MessageType\":\"ua-data\",\"Messages\":["
                                       "{\"DataSetWriterId\":17}]}");
        ck_assert_uint_eq(UA_ByteString_copy(&json, &packet), UA_STATUSCODE_GOOD);
#else
        return;
#endif
    }
    unsigned warnings = 0;
    UA_Logger logger = {countWarnings, &warnings, NULL};
    UA_PubSubManager *psm = getPSM(server);
    UA_Logger *original = psm->logging;
    psm->logging = &logger;
    lockServer(server);
    for(size_t i = 0; i < 5; i++)
        UA_PubSubConnection_process(psm, readerGroup->linkedConnection, readerGroup, packet);
    unsigned first = warnings;
    UA_fakeSleep(10001);
    UA_PubSubConnection_process(psm, readerGroup->linkedConnection, readerGroup, packet);
    unlockServer(server);
    psm->logging = original;
    UA_ByteString_clear(&packet);
    ck_assert_uint_eq(first, 1);
    ck_assert_uint_eq(warnings, 2);
    assertTarget(true, 123, UA_STATUSCODE_GOOD);
} END_TEST

/* A keep-alive confirms the next data number without consuming it. A
 * jump announces a missing delta and requires a new key frame. */
START_TEST(KeepAliveSequence) {
    if(_i)
        readerGroup->config.encodingMimeType = UA_PUBSUB_ENCODING_JSON;
    reader->config.keyFrameCount = 2;
    ck_assert(processSequence(10, 10, false, 17, 1, false));
    UA_DataSetMessage msg = {0};
    msg.header.dataSetMessageValid = true;
    msg.header.dataSetMessageType = UA_DATASETMESSAGE_KEEPALIVE;
    msg.header.dataSetMessageSequenceNrEnabled = true;
    msg.header.dataSetMessageSequenceNr = 11;
    UA_NetworkMessage nm = {0};
    nm.publisherIdEnabled = true;
    nm.publisherId.idType = UA_PUBLISHERIDTYPE_UINT16;
    nm.publisherId.id.uint16 = 1;
    nm.messageCount = 1;
    nm.payloadHeaderEnabled = true;
    nm.dataSetWriterIds[0] = 17;
    nm.payload.dataSetMessages = &msg;
    lockServer(server);
    ck_assert(UA_ReaderGroup_process(getPSM(server), readerGroup, &nm));
    ck_assert(UA_ReaderGroup_process(getPSM(server), readerGroup, &nm));
    unlockServer(server);
    ck_assert(processSequence(11, 11, false, 17, 1, true));
    ck_assert(processSequence(12, 12, false, 17, 1, false));
    msg.header.dataSetMessageSequenceNr = 14;
    lockServer(server);
    ck_assert(UA_ReaderGroup_process(getPSM(server), readerGroup, &nm));
    unlockServer(server);
    ck_assert(!processSequence(13, 13, false, 17, 1, true));
    assertTarget(true, 12, UA_STATUSCODE_GOOD);
    ck_assert(processSequence(14, 14, false, 17, 1, false));
    assertTarget(true, 14, UA_STATUSCODE_GOOD);
} END_TEST

START_TEST(InvalidDeltaLeavesTargetsIntact) {
    reader->config.keyFrameCount = 2;
    ck_assert(processSequence(1, 10, false, 17, 1, false));
    UA_DataSetMessage_DeltaFrameField fields[2] = {0};
    UA_Int32 value = 99;
    fields[0].value.hasValue = true;
    UA_Variant_setScalar(&fields[0].value.value, &value, &UA_TYPES[UA_TYPES_INT32]);
    fields[1].index = 1; /* No such target. The first field must not be written. */
    UA_DataSetMessage dsm = {0};
    dsm.header.dataSetMessageValid = true;
    dsm.header.dataSetMessageType = UA_DATASETMESSAGE_DATADELTAFRAME;
    dsm.header.dataSetMessageSequenceNrEnabled = true;
    dsm.header.dataSetMessageSequenceNr = 2;
    dsm.fieldCount = 2;
    dsm.data.deltaFrameFields = fields;
    UA_NetworkMessage nm = {0};
    nm.publisherIdEnabled = true;
    nm.publisherId.idType = UA_PUBLISHERIDTYPE_UINT16;
    nm.publisherId.id.uint16 = 1;
    nm.messageCount = 1;
    nm.payloadHeaderEnabled = true;
    nm.dataSetWriterIds[0] = 17;
    nm.payload.dataSetMessages = &dsm;
    lockServer(server);
    ck_assert(!UA_ReaderGroup_process(getPSM(server), readerGroup, &nm));
    unlockServer(server);
    assertTarget(true, 10, UA_STATUSCODE_GOOD);
    ck_assert(processSequence(2, 20, false, 17, 1, true));
    assertTarget(true, 20, UA_STATUSCODE_GOOD);
} END_TEST

START_TEST(SequenceOrderingAndRollover) {
    UA_Boolean network = _i == 0;
    if(_i == 2)
        readerGroup->config.encodingMimeType = UA_PUBSUB_ENCODING_JSON;
    UA_UInt32 max = _i == 2 ? UA_UINT32_MAX : UA_UINT16_MAX;
    ck_assert(processSequence(max - 1, 10, network, 17, 1, false));
    ck_assert(!processSequence(max - 1, 99, network, 17, 1, false));
    ck_assert(!processSequence(max - 2, 99, network, 17, 1, false));
    assertTarget(true, 10, UA_STATUSCODE_GOOD);
    ck_assert(processSequence(max, 20, network, 17, 1, false));
    ck_assert(processSequence(0, 30, network, 17, 1, false));
    ck_assert(!processSequence(max, 99, network, 17, 1, false));
    ck_assert(!processSequence((max >> 2) + 2, 99, network, 17, 1, false));
    assertTarget(true, 30, UA_STATUSCODE_GOOD);
    ck_assert(processSequence(1, 40, network, 17, 1, false));
    assertTarget(true, 40, UA_STATUSCODE_GOOD);
} END_TEST

START_TEST(SequenceHistoriesArePerStream) {
    reader->config.dataSetWriterId = 0;
    ck_assert(processSequence(100, 10, false, 17, 1, false));
    ck_assert(processSequence(0, 20, false, 18, 1, false));
    ck_assert(processSequence(0, 30, false, 17, 2, false));
    ck_assert(!processSequence(99, 99, false, 17, 1, false));
    ck_assert(!processSequence(0, 99, false, 18, 1, false));
    assertTarget(true, 30, UA_STATUSCODE_GOOD);
    ck_assert(processSequence(101, 40, false, 17, 1, false));
    assertTarget(true, 40, UA_STATUSCODE_GOOD);
} END_TEST

/* After an error, the reader needs a fresh first key frame, whether or not
 * the target was replaced. */
START_TEST(RemapAfterReaderError) {
    UA_Boolean network = _i >= 3;
    unsigned change = _i % 3;
    UA_NodeId id = reader->head.identifier;
    ck_assert(processSequence(113, 12, network, 17, 1, false));
    lockServer(server);
    UA_StatusCode res = UA_DataSetReader_setPubSubState(getPSM(server), reader,
        UA_PUBSUBSTATE_ERROR, UA_STATUSCODE_BADINTERNALERROR);
    unlockServer(server);
    ck_assert_uint_eq(res, UA_STATUSCODE_GOOD);

    UA_NodeId target = targetId;
    if(change) {
        target = addInteger("replacement", 0);
        UA_FieldTargetDataType tv = reader->config.subscribedDataSet.target.targetVariables[0];
        tv.targetNodeId = target;
        if(change == 1) {
            res = UA_Server_setDataSetReaderTargetVariables(server, id, 1, &tv);
        } else {
            UA_DataSetReaderConfig config = reader->config;
            config.subscribedDataSet.target.targetVariables = &tv;
            res = UA_Server_updateDataSetReaderConfig(server, id, &config);
        }
        ck_assert_uint_eq(res, UA_STATUSCODE_GOOD);
    }

    ck_assert_uint_eq(UA_Server_enableDataSetReader(server, id), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(reader->head.state, UA_PUBSUBSTATE_PREOPERATIONAL);
    ck_assert(!processSequence(1, 21, network, 17, 1, true));
    ck_assert(processSequence(1, 22, network, 17, 1, false));
    assertNode(target, true, 22, UA_STATUSCODE_GOOD);
} END_TEST

/* Forget a restarted sender after one timeout without a new message, even if
 * another sender keeps the reader Operational. Old numbers do not count. */
START_TEST(RestartWithActiveSibling) {
    UA_EventLoop *el = server->config.eventLoop;
    if(el->state != UA_EVENTLOOPSTATE_STARTED)
        ck_assert_uint_eq(el->start(el), UA_STATUSCODE_GOOD);
    UA_Boolean network = _i == 1;
    reader->config.dataSetWriterId = 0;
    reader->config.messageReceiveTimeout = 100;
    ck_assert(processSequence(1000, 10, network, 17, 1, false));
    UA_UInt32 accepted = 0;
    for(UA_UInt32 i = 0; i < 20; i++) {
        UA_fakeSleep(30);
        ck_assert_uint_eq(el->run(el, 0), UA_STATUSCODE_GOOD);
        ck_assert_uint_eq(reader->head.state, UA_PUBSUBSTATE_OPERATIONAL);
        ck_assert(processSequence(500 + i, 20, network, 17, 2, false));
        if(processSequence(i, 30, network, 17, 1, false))
            accepted++;
        else
            ck_assert_uint_lt(i, 3);
    }
    ck_assert_uint_eq(accepted, 17);
    assertTarget(true, 30, UA_STATUSCODE_GOOD);
} END_TEST

/* Interleave streams through one wildcard reader. Neither an exhausted
 * delta period nor a sequence gap on B may discard A's key frame. */
START_TEST(IndependentDeltaStreams) {
    reader->config.dataSetWriterId = 0;
    reader->config.keyFrameCount = 3;
    UA_UInt16 writerB = _i == 0 ? 18 : 17;
    UA_UInt16 publisherB = _i == 0 ? 1 : 2;
    UA_Boolean network = _i == 2; /* No DataSetMessage counter */
    ck_assert(processSequence(1, 10, network, 17, 1, false));
    ck_assert(!processSequence(1, 99, network, writerB, publisherB, true));
    ck_assert(processSequence(1, 20, network, writerB, publisherB, false));
    ck_assert(processSequence(2, 11, network, 17, 1, true));
    if(network) {
        ck_assert(processSequence(2, 21, true, writerB, publisherB, true));
        ck_assert(processSequence(3, 22, true, writerB, publisherB, true));
        ck_assert(!processSequence(4, 23, true, writerB, publisherB, true));
    } else {
        ck_assert(!processSequence(4, 23, false, writerB, publisherB, true));
        ck_assert(!processSequence(2, 21, false, writerB, publisherB, true));
    }
    ck_assert(processSequence(3, 12, network, 17, 1, true));
    assertTarget(true, 12, UA_STATUSCODE_GOOD);
    ck_assert(!processSequence(4, 13, network, 17, 1, true));
    ck_assert(processSequence(5, 24, network, writerB, publisherB, false));
    ck_assert(processSequence(6, 25, network, writerB, publisherB, true));
    assertTarget(true, 25, UA_STATUSCODE_GOOD);
} END_TEST

START_TEST(IncompatibleDeltaPreservesKeyFrame) {
    reader->config.keyFrameCount = 10;
    UA_ConfigurationVersionDataType version = {7, 3};
    reader->config.dataSetMetaData.configurationVersion = version;
    ck_assert(processVersionedSequence(1, 10, false, 17, 1, false, &version));

    /* A gap in a different metadata version cannot invalidate this stream. */
    UA_ConfigurationVersionDataType other = version;
    if(_i == 0)
        other.majorVersion++;
    else
        other.minorVersion++;
    ck_assert(!processVersionedSequence(3, 30, false, 17, 1, true, &other));
    assertTarget(true, 10, UA_STATUSCODE_GOOD);
    ck_assert(processVersionedSequence(2, 20, false, 17, 1, true, &version));
    assertTarget(true, 20, UA_STATUSCODE_GOOD);

    /* A gap in the current version still requires a new key frame. */
    ck_assert(!processVersionedSequence(4, 40, false, 17, 1, true, &version));
    ck_assert(!processVersionedSequence(3, 30, false, 17, 1, true, &version));
    assertTarget(true, 20, UA_STATUSCODE_GOOD);
    ck_assert(processVersionedSequence(5, 50, false, 17, 1, false, &version));
    assertTarget(true, 50, UA_STATUSCODE_GOOD);
} END_TEST

START_TEST(DeltaGapRequiresNewKeyFrame) {
    reader->config.keyFrameCount = 10;
    ck_assert(processSequence(1, 10, false, 17, 1, false));
    ck_assert(processSequence(2, 20, false, 17, 1, true));
    assertTarget(true, 20, UA_STATUSCODE_GOOD);
    processSequence(4, 40, false, 17, 1, true);
    assertTarget(true, 20, UA_STATUSCODE_GOOD);
    processSequence(5, 50, false, 17, 1, true);
    assertTarget(true, 20, UA_STATUSCODE_GOOD);
    ck_assert(processSequence(6, 60, false, 17, 1, false));
    ck_assert(processSequence(7, 70, false, 17, 1, true));
    assertTarget(true, 70, UA_STATUSCODE_GOOD);
} END_TEST

/* After a receive timeout the reader stays enabled. It waits for a new key
 * frame before monitoring the timeout again. */
START_TEST(ResumeAfterReceiveTimeout) {
    UA_EventLoop *el = server->config.eventLoop;
    if(el->state != UA_EVENTLOOPSTATE_STARTED)
        ck_assert_uint_eq(el->start(el), UA_STATUSCODE_GOOD);
    reader->config.messageReceiveTimeout = 100;
    reader->config.keyFrameCount = 10;
    ck_assert(processSequence(1, 10, false, 17, 1, false));
    for(UA_UInt32 i = 0; i < 2; i++) {
        UA_fakeSleep(101);
        ck_assert_uint_eq(el->run(el, 0), UA_STATUSCODE_GOOD);
        ck_assert_uint_eq(reader->head.state, UA_PUBSUBSTATE_PREOPERATIONAL);
        ck_assert_uint_eq(readerGroup->head.state, UA_PUBSUBSTATE_OPERATIONAL);
        ck_assert_uint_eq(reader->msgRcvTimeoutTimerId, 0);
        ck_assert_ptr_null(reader->streams);
        assertTarget(false, 0, UA_STATUSCODE_BADNOCOMMUNICATION);
        ck_assert(!processSequence(2 + i, 20, false, 17, 1, true));
        ck_assert_uint_eq(reader->head.state, UA_PUBSUBSTATE_PREOPERATIONAL);
        ck_assert(processSequence(2 + i, 30, false, 17, 1, false));
        ck_assert_uint_eq(reader->head.state, UA_PUBSUBSTATE_OPERATIONAL);
        ck_assert_uint_ne(reader->msgRcvTimeoutTimerId, 0);
        assertTarget(true, 30, UA_STATUSCODE_GOOD);
    }
} END_TEST

/* A pause ends reception. The reader resumes with a new key frame. */
START_TEST(ResumeAfterPause) {
    UA_PubSubManager *psm = getPSM(server);
    reader->config.messageReceiveTimeout = 100;
    reader->config.keyFrameCount = 10;
    ck_assert(processSequence(1000, 10, false, 17, 1, false));
    lockServer(server);
    readerGroup->head.state = UA_PUBSUBSTATE_PAUSED;
    ck_assert_uint_eq(UA_DataSetReader_setPubSubState(psm, reader, reader->head.state,
                                                      UA_STATUSCODE_GOOD), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(reader->head.state, UA_PUBSUBSTATE_PAUSED);
    ck_assert_uint_eq(reader->msgRcvTimeoutTimerId, 0);
    readerGroup->head.state = UA_PUBSUBSTATE_OPERATIONAL;
    ck_assert_uint_eq(UA_DataSetReader_setPubSubState(psm, reader, reader->head.state,
                                                      UA_STATUSCODE_GOOD), UA_STATUSCODE_GOOD);
    unlockServer(server);
    ck_assert_uint_eq(reader->head.state, UA_PUBSUBSTATE_PREOPERATIONAL);
    ck_assert_uint_eq(reader->msgRcvTimeoutTimerId, 0);
    /* Resuming does not update the targets again */
    assertTarget(false, 0, UA_STATUSCODE_BADOUTOFSERVICE);
    ck_assert(!processSequence(1001, 20, false, 17, 1, true));
    ck_assert(processSequence(5, 30, false, 17, 1, false));
    ck_assert_uint_eq(reader->head.state, UA_PUBSUBSTATE_OPERATIONAL);
    assertTarget(true, 30, UA_STATUSCODE_GOOD);
} END_TEST

/* Newer delta frames without a usable key frame are not applied. They still
 * show that the sender is alive. A lost packet does not cause a timeout. */
START_TEST(UnusableDeltasKeepReaderAlive) {
    UA_EventLoop *el = server->config.eventLoop;
    if(el->state != UA_EVENTLOOPSTATE_STARTED)
        ck_assert_uint_eq(el->start(el), UA_STATUSCODE_GOOD);
    /* A gap in the DataSetMessage numbers, or an exhausted delta period */
    UA_Boolean network = _i == 1;
    reader->config.messageReceiveTimeout = 100;
    reader->config.keyFrameCount = network ? 1 : 100;
    ck_assert(processSequence(1, 10, network, 17, 1, false));
    for(UA_UInt32 i = 3; i < 20; i++) {
        UA_fakeSleep(60);
        ck_assert_uint_eq(el->run(el, 0), UA_STATUSCODE_GOOD);
        ck_assert_uint_eq(reader->head.state, UA_PUBSUBSTATE_OPERATIONAL);
        ck_assert(!processSequence(i, 20, network, 17, 1, true));
    }
    assertTarget(true, 10, UA_STATUSCODE_GOOD);
    ck_assert(processSequence(20, 30, network, 17, 1, false));
    ck_assert(processSequence(21, 40, network, 17, 1, true) != network);
    assertTarget(true, network ? 30 : 40, UA_STATUSCODE_GOOD);
} END_TEST

/* A reader without targets can still monitor its writer. */
START_TEST(ReaderWithoutTargets) {
    UA_NodeId id = reader->head.identifier;
    ck_assert_uint_eq(UA_Server_disableDataSetReader(server, id), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(UA_Server_setDataSetReaderTargetVariables(server, id, 0, NULL),
                      UA_STATUSCODE_GOOD);
    reader->config.keyFrameCount = 10;
    ck_assert_uint_eq(UA_Server_enableDataSetReader(server, id), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(reader->head.state, UA_PUBSUBSTATE_PREOPERATIONAL);
    ck_assert(processSequence(1, 10, false, 17, 1, false));
    ck_assert(processSequence(2, 20, false, 17, 1, true));
    ck_assert_uint_eq(reader->head.state, UA_PUBSUBSTATE_OPERATIONAL);
} END_TEST

/* Report discarded messages without repeating the warning each time. */
START_TEST(DiscardedDeltaIsReported) {
    unsigned warnings = 0;
    UA_Logger logger = {countWarnings, &warnings, NULL};
    UA_PubSubManager *psm = getPSM(server);
    UA_Logger *original = psm->logging;
    psm->logging = &logger;
    /* The default keyFrameCount accepts key frames only. */
    UA_Boolean accepted = processSequence(1, 10, false, 17, 1, false);
    for(UA_UInt32 i = 2; i < 6; i++)
        accepted &= !processSequence(i, 20, false, 17, 1, true);
    unsigned first = warnings;
    UA_fakeSleep(10001);
    accepted &= !processSequence(6, 20, false, 17, 1, true);
    psm->logging = original;
    ck_assert(accepted);
    ck_assert_uint_eq(first, 1);
    ck_assert_uint_eq(warnings, 2);
} END_TEST

/* The lower numbers of a restarted publisher are ignored until the receive
 * timeout. The next key frame is then accepted without the application. */
START_TEST(PublisherRestart) {
    UA_EventLoop *el = server->config.eventLoop;
    if(el->state != UA_EVENTLOOPSTATE_STARTED)
        ck_assert_uint_eq(el->start(el), UA_STATUSCODE_GOOD);
    UA_Boolean network = _i == 1;
    reader->config.messageReceiveTimeout = 100;
    unsigned warnings = 0;
    UA_Logger logger = {countWarnings, &warnings, NULL};
    UA_PubSubManager *psm = getPSM(server);
    UA_Logger *original = psm->logging;
    ck_assert(processSequence(1000, 10, network, 17, 1, false));

    /* A duplicate is ignored without a warning */
    psm->logging = &logger;
    UA_Boolean duplicate = processSequence(1000, 99, network, 17, 1, false);
    unsigned duplicateWarnings = warnings;
    unsigned accepted = 0, timeouts = 0;
    for(UA_UInt32 i = 0; i < 50; i++) {
        UA_fakeSleep(30);
        el->run(el, 0);
        if(reader->head.state != UA_PUBSUBSTATE_OPERATIONAL) {
            timeouts++;
            if(reader->head.state != UA_PUBSUBSTATE_PREOPERATIONAL)
                break;
        }
        if(processSequence(i, 20, network, 17, 1, false))
            accepted++;
    }
    psm->logging = original;
    ck_assert(!duplicate);
    ck_assert_uint_eq(duplicateWarnings, 0);
    ck_assert_uint_eq(warnings, 1);
    ck_assert_uint_eq(timeouts, 1);
    ck_assert_uint_eq(accepted, 47);
    ck_assert_uint_eq(reader->head.state, UA_PUBSUBSTATE_OPERATIONAL);
    assertTarget(true, 20, UA_STATUSCODE_GOOD);
} END_TEST

/* Only an explicit enable ends the Error state. */
START_TEST(ErrorRequiresEnable) {
    UA_EventLoop *el = server->config.eventLoop;
    if(el->state != UA_EVENTLOOPSTATE_STARTED)
        ck_assert_uint_eq(el->start(el), UA_STATUSCODE_GOOD);
    reader->config.messageReceiveTimeout = 100;
    ck_assert(processSequence(1000, 10, false, 17, 1, false));
    UA_PubSubManager *psm = getPSM(server);
    lockServer(server);
    ck_assert_uint_eq(UA_DataSetReader_setPubSubState(psm, reader, UA_PUBSUBSTATE_ERROR,
                                                      UA_STATUSCODE_BADINTERNALERROR),
                      UA_STATUSCODE_GOOD);
    unlockServer(server);
    for(UA_UInt32 i = 0; i < 10; i++) {
        UA_fakeSleep(101);
        ck_assert_uint_eq(el->run(el, 0), UA_STATUSCODE_GOOD);
        ck_assert(!processSequence(1001 + i, 20, false, 17, 1, false));
        ck_assert_uint_eq(reader->head.state, UA_PUBSUBSTATE_ERROR);
    }
    assertTarget(false, 0, UA_STATUSCODE_BADNOCOMMUNICATION);
    ck_assert_uint_eq(UA_Server_enableDataSetReader(server, reader->head.identifier),
                      UA_STATUSCODE_GOOD);
    ck_assert(processSequence(5, 30, false, 17, 1, false));
    ck_assert_uint_eq(reader->head.state, UA_PUBSUBSTATE_OPERATIONAL);
    assertTarget(true, 30, UA_STATUSCODE_GOOD);
} END_TEST

static UA_Boolean readerReady;

static UA_StatusCode
waitUntilReady(UA_Server *s, const UA_NodeId id, void *context,
               UA_PubSubState *state, UA_PubSubState target) {
    (void)s; (void)id; (void)context;
    *state = target;
    if(UA_PubSubState_isEnabled(target))
        *state = readerReady ? UA_PUBSUBSTATE_OPERATIONAL : UA_PUBSUBSTATE_PREOPERATIONAL;
    return UA_STATUSCODE_GOOD;
}

/* Key frames are discarded until the state machine sets Operational. */
START_TEST(CustomReaderStartsDelivery) {
    reader->config.customStateMachine = waitUntilReady;
    readerReady = false;
    UA_NodeId id = reader->head.identifier;
    ck_assert_uint_eq(UA_Server_disableDataSetReader(server, id), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(UA_Server_enableDataSetReader(server, id), UA_STATUSCODE_GOOD);
    UA_Variant before;
    ck_assert_uint_eq(UA_Server_readValue(server, targetId, &before), UA_STATUSCODE_GOOD);
    processValue(42, UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(reader->head.state, UA_PUBSUBSTATE_PREOPERATIONAL);
    UA_Variant after;
    ck_assert_uint_eq(UA_Server_readValue(server, targetId, &after), UA_STATUSCODE_GOOD);
    ck_assert(UA_Variant_equal(&before, &after));
    UA_Variant_clear(&before);
    UA_Variant_clear(&after);

    readerReady = true;
    processValue(43, UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(reader->head.state, UA_PUBSUBSTATE_OPERATIONAL);
    assertTarget(true, 43, UA_STATUSCODE_GOOD);
} END_TEST

START_TEST(CustomReaderOwnsTimeout) {
    reader->config.customStateMachine = acceptState;
    reader->config.messageReceiveTimeout = 100;
    UA_NodeId id = reader->head.identifier;
    for(UA_Int32 i = 0; i < 2; i++) {
        ck_assert_uint_eq(UA_Server_enableDataSetReader(server, id), UA_STATUSCODE_GOOD);
        processValue(42 + i, UA_STATUSCODE_GOOD);
        assertTarget(true, 42 + i, UA_STATUSCODE_GOOD);
        ck_assert_uint_eq(reader->msgRcvTimeoutTimerId, 0);
        ck_assert_uint_eq(UA_Server_disableDataSetReader(server, id), UA_STATUSCODE_GOOD);
        ck_assert_uint_eq(reader->msgRcvTimeoutTimerId, 0);
    }
    readerGroup->head.state = UA_PUBSUBSTATE_DISABLED;
    ck_assert_uint_eq(UA_Server_removeDataSetReader(server, id), UA_STATUSCODE_GOOD);
} END_TEST

typedef struct {
    UA_StatusCode result;
    unsigned calls;
} EnableResult;

static UA_StatusCode
recordEnable(UA_Server *s, UA_NodeId id, void *context,
             UA_PubSubState *state, UA_PubSubState target) {
    *state = target;
    if(target == UA_PUBSUBSTATE_DISABLED)
        return UA_STATUSCODE_GOOD;
    EnableResult *result = (EnableResult*)context;
    result->calls++;
    if(result->result != UA_STATUSCODE_GOOD)
        *state = UA_PUBSUBSTATE_ERROR;
    return result->result;
}

START_TEST(EnableAllFirstError) {
    EnableResult child = {(_i == 1 || _i == 3) ?
                           UA_STATUSCODE_GOOD : UA_STATUSCODE_BADOUTOFMEMORY, 0};
    EnableResult parent = {_i == 0 ? UA_STATUSCODE_GOOD : UA_STATUSCODE_BADRESOURCEUNAVAILABLE, 0};
    /* A failed transition must be reported even if the group was
     * already in Error and no child propagation takes place. */
    if(_i == 3)
        readerGroup->head.state = UA_PUBSUBSTATE_ERROR;
    reader->config.customStateMachine = recordEnable;
    reader->config.context = &child;
    readerGroup->config.customStateMachine = recordEnable;
    readerGroup->config.context = &parent;

    UA_StatusCode res = UA_Server_enableAllPubSubComponents(server);
    ck_assert_uint_eq(res, child.result == UA_STATUSCODE_GOOD ? parent.result : child.result);
    ck_assert_uint_gt(child.calls, 0);
    ck_assert_uint_gt(parent.calls, 0);
    reader->config.context = readerGroup->config.context = NULL;
    reader->config.customStateMachine = readerGroup->config.customStateMachine = NULL;
} END_TEST

/* First diagnose a missing target and a type mismatch individually. Then
 * fail both in order and verify the last, valid mapping is still updated. */
START_TEST(EnableAllTargetErrors) {
    readerGroup->head.state = reader->head.state = UA_PUBSUBSTATE_DISABLED;
    UA_FieldTargetDataType targets[3] = {0};
    targets[0].targetNodeId = addInteger("obsolete", 1);
    targets[0].attributeId = UA_ATTRIBUTEID_VALUE;
    targets[1].targetNodeId = targetId;
    targets[1].attributeId = UA_ATTRIBUTEID_VALUE;
    targets[1].overrideValueHandling = UA_OVERRIDEVALUEHANDLING_OVERRIDEVALUE;
    UA_String mismatch = UA_STRING("not an integer");
    UA_Variant_setScalar(&targets[1].overrideValue, &mismatch, &UA_TYPES[UA_TYPES_STRING]);
    targets[2].targetNodeId = addInteger("remaining", 2);
    targets[2].attributeId = UA_ATTRIBUTEID_VALUE;
    ck_assert_uint_eq(UA_Server_setDataSetReaderTargetVariables(
        server, reader->head.identifier, _i == 2 ? 3 : 1, &targets[_i == 1 ? 1 : 0]),
        UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(UA_Server_deleteNode(server, targets[0].targetNodeId, true),
                      UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(UA_Server_enableAllPubSubComponents(server),
                      _i == 1 ? UA_STATUSCODE_BADTYPEMISMATCH : UA_STATUSCODE_BADNODEIDUNKNOWN);
    if(_i == 2)
        assertNode(targets[2].targetNodeId, false, 0, UA_STATUSCODE_BADOUTOFSERVICE);
} END_TEST

static UA_StatusCode
resumeWithConnection(UA_Server *s, UA_NodeId id, void *context,
                     UA_PubSubState *state, UA_PubSubState target) {
    *state = UA_PubSubState_isEnabled(target) ?
        UA_PubSubState_fromParent(readerGroup->linkedConnection->head.state) : target;
    return UA_STATUSCODE_GOOD;
}

START_TEST(EnableAllPropagation) {
    UA_PubSubConnection *connection = readerGroup->linkedConnection;
    connection->head.state = UA_PUBSUBSTATE_DISABLED;
    connection->config.customStateMachine = acceptState;
    readerGroup->head.state = reader->head.state = UA_PUBSUBSTATE_DISABLED;
    WaitingChild child = {&readerGroup->head, 0};
    readerGroup->config.customStateMachine = acceptState;
    if(_i == 1) {
        child.parent = &connection->head;
        readerGroup->config.customStateMachine = failOnResume;
        readerGroup->config.context = &child;
    } else {
        reader->config.customStateMachine = failOnResume;
        reader->config.context = &child;
    }
    if(_i == 2) {
        /* Wait until the connection resumes the group. */
        readerGroup->config.customStateMachine = resumeWithConnection;
    }
    ck_assert_uint_eq(UA_Server_enableAllPubSubComponents(server),
                      UA_STATUSCODE_BADRESOURCEUNAVAILABLE);
    ck_assert_uint_eq(child.calls, _i == 2 ? 3 : 2);
    ck_assert_uint_eq(connection->head.state, UA_PUBSUBSTATE_OPERATIONAL);
    ck_assert_uint_eq(readerGroup->head.state, _i == 1 ? UA_PUBSUBSTATE_ERROR :
                                                        UA_PUBSUBSTATE_OPERATIONAL);
    if(_i != 1)
        ck_assert_uint_eq(reader->head.state, UA_PUBSUBSTATE_ERROR);
    readerGroup->config.context = reader->config.context = NULL;
    readerGroup->config.customStateMachine = reader->config.customStateMachine = NULL;
} END_TEST

int main(void) {
    Suite *suite = suite_create("PubSub reader runtime");
    TCase *tc = tcase_create("Reader");
    tcase_add_checked_fixture(tc, setup, teardown);
    tcase_add_test(tc, ReplaceFallbackTargets);
    tcase_add_loop_test(tc, EnableAllTargetErrors, 0, 3);
    tcase_add_loop_test(tc, EnableAllFirstError, 0, 4);
    tcase_add_loop_test(tc, EnableAllPropagation, 0, 3);
    tcase_add_loop_test(tc, FallbackQualityAndInitialDefault, 0, 3);
    tcase_add_test(tc, TargetPolicyAppliesToDataAndFallback);
    tcase_add_test(tc, TargetPolicyRestoresCaller);
    tcase_add_test(tc, TargetPolicyChangesBetweenFrames);
    tcase_add_loop_test(tc, StateChangesUpdateTargetsOnce, 0, 9);
    tcase_add_loop_test(tc, UadpReaderFiltersAreEnforced, 0, 3);
    tcase_add_test(tc, SharedMessageTimestamp);
    tcase_add_loop_test(tc, SharedTimestampWithoutPermission, 0, 2);
    tcase_add_test(tc, FirstPacketStartsReader);
    tcase_add_test(tc, FailedReaderActivation);
    tcase_add_loop_test(tc, WireGroupFilter, 0, 2);
    tcase_add_test(tc, MixedTargetHistory);
    tcase_add_loop_test(tc, NestedTargetWrite, 0, 6);
    tcase_add_loop_test(tc, DeferredPackets, 0, 3);
    tcase_add_loop_test(tc, NestedWireDelivery, 0, 3);
    tcase_add_loop_test(tc, NestedGroupDelivery, 0, 3);
    tcase_add_loop_test(tc, RemoveDuringDelivery, 0, 3);
    tcase_add_loop_test(tc, InvalidMessageKeepsBatch, 0, 2);
    tcase_add_loop_test(tc, BatchRouting, 0, 4);
    tcase_add_loop_test(tc, InterruptedBatch, 0, 4);
    tcase_add_loop_test(tc, FirstMessageVersion, 0, 2);
    tcase_add_loop_test(tc, ReceiveTimerDeadline, 0, 3);
    tcase_add_loop_test(tc, UnwantedMessageIsNotReported, 0, 5);
    tcase_add_loop_test(tc, FirstMessageEligibility, 0, 3);
    tcase_add_loop_test(tc, UndecodableMessageIsReported, 0, 2);
    tcase_add_loop_test(tc, KeepAliveSequence, 0, 2);
    tcase_add_test(tc, InvalidDeltaLeavesTargetsIntact);
    tcase_add_loop_test(tc, SequenceOrderingAndRollover, 0, 3);
    tcase_add_test(tc, SequenceHistoriesArePerStream);
    tcase_add_loop_test(tc, RemapAfterReaderError, 0, 6);
    tcase_add_loop_test(tc, RestartWithActiveSibling, 0, 2);
    tcase_add_loop_test(tc, IndependentDeltaStreams, 0, 3);
    tcase_add_loop_test(tc, IncompatibleDeltaPreservesKeyFrame, 0, 2);
    tcase_add_test(tc, DeltaGapRequiresNewKeyFrame);
    tcase_add_test(tc, ResumeAfterReceiveTimeout);
    tcase_add_test(tc, ResumeAfterPause);
    tcase_add_loop_test(tc, UnusableDeltasKeepReaderAlive, 0, 2);
    tcase_add_test(tc, ReaderWithoutTargets);
    tcase_add_test(tc, DiscardedDeltaIsReported);
    tcase_add_loop_test(tc, PublisherRestart, 0, 2);
    tcase_add_test(tc, ErrorRequiresEnable);
    tcase_add_test(tc, CustomReaderStartsDelivery);
    tcase_add_test(tc, CustomReaderOwnsTimeout);
    suite_add_tcase(suite, tc);
    SRunner *runner = srunner_create(suite);
    srunner_set_fork_status(runner, CK_NOFORK);
    srunner_run_all(runner, CK_NORMAL);
    int failed = srunner_ntests_failed(runner);
    srunner_free(runner);
    return failed ? EXIT_FAILURE : EXIT_SUCCESS;
}
