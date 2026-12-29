/* This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/. */

#include "pubsub_publisher_fixture.h"

/* Pass the encoded publication through the receiver. Neither an inspection
 * nor a silent interval may introduce a hole in the received data. */
static void
receivePublication(UA_WriterGroup *wg, UA_DataSetMessageType type, UA_UInt32 number) {
    PublishCapture capture = capturePublications(wg, 1, true, UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(capture.count, 1);
    UA_NetworkMessage nm = {0};
    UA_StatusCode res;
#ifdef UA_ENABLE_JSON_ENCODING
    if(wg->config.encodingMimeType == UA_PUBSUB_ENCODING_JSON)
        res = UA_NetworkMessage_decodeJson(&capture.messages[0], &nm, NULL, NULL);
    else
#endif
        res = UA_NetworkMessage_decodeBinary(&capture.messages[0], &nm, NULL, NULL);
    ck_assert_uint_eq(res, UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(nm.messageCount, 1);
    const UA_DataSetMessageHeader *header = &nm.payload.dataSetMessages->header;
    ck_assert_uint_eq(header->dataSetMessageType, type);
    ck_assert(header->dataSetMessageSequenceNrEnabled);
    ck_assert_uint_eq(header->dataSetMessageSequenceNr, number);
    lockServer(server);
    ck_assert(UA_ReaderGroup_process(getPSM(server), readerGroup, &nm));
    unlockServer(server);
    UA_NetworkMessage_clear(&nm);
    clearCapture(&capture);
}

static void
inspectLayout(UA_WriterGroup *wg, UA_UInt16 number, UA_Int32 promoted) {
    UA_PubSubOffsetTable ot;
    ck_assert_uint_eq(UA_Server_computeWriterGroupOffsetTable(server, wg->head.identifier, &ot),
                      UA_STATUSCODE_GOOD);
    ck_assert_uint_gt(ot.offsetsSize, 0);
    UA_NetworkMessage nm = {0};
    ck_assert_uint_eq(UA_NetworkMessage_decodeBinary(&ot.networkMessage, &nm, NULL, NULL),
                      UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(nm.messageCount, 1);
    const UA_DataSetMessage *dsm = nm.payload.dataSetMessages;
    ck_assert_uint_eq(dsm->header.dataSetMessageType, UA_DATASETMESSAGE_DATAKEYFRAME);
    ck_assert_uint_eq(dsm->header.dataSetMessageSequenceNr, number);
    ck_assert_uint_eq(dsm->fieldCount, 2);
    ck_assert_uint_eq(nm.promotedFieldsSize, 1);
    ck_assert(UA_Variant_equal(&nm.promotedFields[0], &dsm->data.keyFrameFields[1].value));
    ck_assert_int_eq(*(UA_Int32*)nm.promotedFields[0].data, promoted);
    UA_NetworkMessage_clear(&nm);
    UA_PubSubOffsetTable_clear(&ot);
}

static void
connectTargets(UA_DataSetWriter *dsw, UA_NodeId first, UA_NodeId second) {
    reader->config.keyFrameCount = dsw->config.keyFrameCount;
    UA_FieldTargetDataType tv[2] = {0};
    tv[0].targetNodeId = first;
    tv[1].targetNodeId = second;
    tv[0].attributeId = tv[1].attributeId = UA_ATTRIBUTEID_VALUE;
    UA_TargetVariablesDataType targets = {2, tv};
    reader->head.state = UA_PUBSUBSTATE_DISABLED;
    UA_DataSetMetaDataType_clear(&reader->config.dataSetMetaData);
    ck_assert_uint_eq(UA_DataSetMetaDataType_copy(&dsw->connectedDataSet->dataSetMetaData,
        &reader->config.dataSetMetaData), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(UA_DataSetReader_copyTargetVariables(getPSM(server), reader, &targets), UA_STATUSCODE_GOOD);
    reader->head.state = UA_PUBSUBSTATE_PREOPERATIONAL;
}

static UA_NodeId
addTargetReader(UA_DataSetReaderConfig *rc) {
    readerGroup->head.state = UA_PUBSUBSTATE_DISABLED;
    rc->name = UA_STRING("second reader");
    rc->dataSetMetaData = reader->config.dataSetMetaData;
    UA_NodeId id;
    ck_assert_uint_eq(UA_Server_addDataSetReader(server, readerGroup->head.identifier, rc, &id),
                      UA_STATUSCODE_GOOD);
    UA_FieldTargetDataType tv = {0};
    tv.targetNodeId = addInteger("second target", 0);
    tv.attributeId = UA_ATTRIBUTEID_VALUE;
    ck_assert_uint_eq(UA_Server_setDataSetReaderTargetVariables(server, id, 1, &tv),
                      UA_STATUSCODE_GOOD);
    UA_DataSetReader *other = UA_DataSetReader_find(getPSM(server), id);
    other->head.state = readerGroup->head.state = UA_PUBSUBSTATE_OPERATIONAL;
    other->hasReceived = true;
    return tv.targetNodeId;
}

/* Change the source after capture so a missed write cannot pass unnoticed. */
static void
publishAndDeliverMessages(UA_WriterGroup *wg, size_t messages) {
    PublishCapture c = capturePublishes(wg, 1);
    ck_assert_uint_eq(c.count, messages);
    UA_Int32 sentinel = 44;
    UA_Variant update;
    UA_Variant_setScalar(&update, &sentinel, &UA_TYPES[UA_TYPES_INT32]);
    ck_assert_uint_eq(UA_Server_writeValue(server, targetId, update), UA_STATUSCODE_GOOD);
    for(size_t i = 0; i < messages; i++)
        injectPacket(c.messages[i]);
    clearCapture(&c);
}

static void
publishAndDeliver(UA_WriterGroup *wg) {
    publishAndDeliverMessages(wg, 1);
}

static void
useDoubleLayout(void) {
    reader->config.dataSetMetaData.fields[0].dataType = UA_TYPES[UA_TYPES_DOUBLE].typeId;
    reader->config.dataSetMetaData.fields[0].builtInType = UA_NS0ID_DOUBLE;
}

/* The wrong group can have an exact id or a wildcard. Neither may
 * shadow the applicable reader or make its metadata ambiguous. */
START_TEST(WriterGroupMetadata) {
    UA_WriterGroup *wg = createPublisher(1, 0);
    uadpSettings(wg)->networkMessageContentMask |= UA_UADPNETWORKMESSAGECONTENTMASK_WRITERGROUPID;
    wg->config.writerGroupId = 42;
    UA_DataSetReaderConfig rc = {0};
    rc.writerGroupId = 42;
    rc.dataSetWriterId = (_i == 0 || _i == 3) ? 17 : 0;
    rc.dataSetFieldContentMask = UA_DATASETFIELDCONTENTMASK_RAWDATA;
    LIST_FIRST(&wg->writers)->config.dataSetFieldContentMask = rc.dataSetFieldContentMask;
    UA_NodeId destination = addTargetReader(&rc);
    reader->config.writerGroupId = 41;
    reader->config.dataSetWriterId = (_i == 1 || _i == 3) ? 0 : 17;
    reader->config.dataSetFieldContentMask = rc.dataSetFieldContentMask;
    useDoubleLayout();

    publishAndDeliver(wg);
    assertTarget(true, 44, UA_STATUSCODE_GOOD);
    assertNode(destination, true, 123, UA_STATUSCODE_GOOD);
} END_TEST

#ifdef UA_ENABLE_JSON_ENCODING
START_TEST(JsonPublisherMetadata) {
    readerGroup->config.encodingMimeType = UA_PUBSUB_ENCODING_JSON;
    reader->config.dataSetMetaData.fields[0].name = UA_STRING_ALLOC("value");
    UA_DataSetReaderConfig rc = {0};
    rc.publisherId.idType = UA_PUBLISHERIDTYPE_UINT16;
    rc.publisherId.id.uint16 = 42;
    rc.dataSetWriterId = _i ? 0 : 17;
    UA_NodeId destination = addTargetReader(&rc);
    reader->config.publisherId = rc.publisherId;
    reader->config.publisherId.id.uint16 = 41;
    useDoubleLayout();

    /* Both identifiers may follow the payload in a JSON object. */
    UA_ByteString packet = UA_STRING(
        "{\"MessageId\":\"A\",\"MessageType\":\"ua-data\",\"Messages\":[{"
        "\"Payload\":{\"value\":63},\"DataSetWriterId\":17,"
        "\"MessageType\":\"ua-keyframe\"}],\"PublisherId\":\"42\"}");
    injectPacket(packet);
    assertTarget(true, 123, UA_STATUSCODE_GOOD);
    assertNode(destination, true, 63, UA_STATUSCODE_GOOD);
} END_TEST
#endif

static size_t
signatureSize(const UA_PubSubSecurityPolicy *policy, const void *context) {
    return 32;
}

/* An exact fit is allowed. One byte less must reject both inspection
 * and publication, even when only the signature exceeds the limit. */
START_TEST(OffsetPacketLimit) {
    UA_WriterGroup *wg = createPublisher(1, 0);
    UA_PubSubSecurityPolicy policy = {0};
    if(_i == 2) {
        policy.messageNonceLength = 8;
        policy.getSignatureSize = signatureSize;
        wg->config.securityPolicy = &policy;
        wg->config.securityMode = UA_MESSAGESECURITYMODE_SIGN;
    }
    UA_UInt32 nonce = wg->nonceSequenceNumber;
    UA_PubSubOffsetTable ot = {0};
    UA_NodeId id = wg->head.identifier;
    ck_assert_uint_eq(UA_Server_computeWriterGroupOffsetTable(server, id, &ot), UA_STATUSCODE_GOOD);
    size_t bytes = ot.networkMessage.length;
    UA_PubSubOffsetTable_clear(&ot);
    wg->config.maxNetworkMessageSize = (UA_UInt32)(bytes + (_i == 2 ? 32 : 0));
    ck_assert_uint_eq(UA_Server_computeWriterGroupOffsetTable(server, id, &ot), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(ot.networkMessage.length, bytes);
    UA_PubSubOffsetTable_clear(&ot);
    if(_i) {
        wg->config.maxNetworkMessageSize--;
        ck_assert_uint_eq(UA_Server_computeWriterGroupOffsetTable(server, id, &ot),
                          UA_STATUSCODE_BADENCODINGLIMITSEXCEEDED);
        ck_assert_ptr_null(ot.offsets);
        ck_assert_ptr_null(ot.networkMessage.data);
    }
    PublishCapture c = capturePublishes(wg, 1);
    ck_assert_uint_eq(c.count, _i ? 0 : 1);
    if(!_i)
        ck_assert_uint_eq(c.messages[0].length, bytes);
    ck_assert_uint_eq(wg->nonceSequenceNumber, nonce);
    ck_assert_uint_eq(wg->head.state, _i ? UA_PUBSUBSTATE_ERROR : UA_PUBSUBSTATE_OPERATIONAL);
    wg->config.securityPolicy = NULL;
    clearCapture(&c);
} END_TEST

START_TEST(RawArraysReachSubscriberTargets) {
    UA_UInt32 dims[2] = {_i == 0 ? 1000 : 2, 3};
    size_t dimsSize = _i == 0 ? 1 : 2;
    size_t count = _i == 0 ? 1000 : 6;
    UA_Int32 values[1000];
    for(size_t i = 0; i < count; i++)
        values[i] = (UA_Int32)i + 1;
    UA_VariableAttributes attr = UA_VariableAttributes_default;
    attr.dataType = UA_TYPES[UA_TYPES_INT32].typeId;
    attr.valueRank = (UA_Int32)dimsSize;
    attr.arrayDimensions = dims;
    attr.arrayDimensionsSize = dimsSize;
    attr.accessLevel = UA_ACCESSLEVELMASK_READ | UA_ACCESSLEVELMASK_WRITE;
    UA_Variant_setArray(&attr.value, values, count, &UA_TYPES[UA_TYPES_INT32]);
    attr.value.arrayDimensions = dims;
    attr.value.arrayDimensionsSize = dimsSize;
    ck_assert_uint_eq(UA_Server_addVariableNode(server, UA_NODEID_NULL,
        UA_NS0ID(OBJECTSFOLDER), UA_NS0ID(ORGANIZES), UA_QUALIFIEDNAME(1, "array source"),
        UA_NS0ID(BASEDATAVARIABLETYPE), attr, NULL, &targetId), UA_STATUSCODE_GOOD);
    UA_WriterGroup *wg = createPublisher(1, 0);
    UA_DataSetWriter *writer = LIST_FIRST(&wg->writers);
    writer->config.dataSetFieldContentMask = UA_DATASETFIELDCONTENTMASK_RAWDATA;

    UA_NodeId subscriberId;
    UA_Int32 zeros[1000] = {0};
    attr.value.data = zeros;
    ck_assert_uint_eq(UA_Server_addVariableNode(server, UA_NODEID_NULL,
        UA_NS0ID(OBJECTSFOLDER), UA_NS0ID(ORGANIZES), UA_QUALIFIEDNAME(1, "array target"),
        UA_NS0ID(BASEDATAVARIABLETYPE), attr, NULL, &subscriberId), UA_STATUSCODE_GOOD);
    reader->head.state = UA_PUBSUBSTATE_DISABLED;
    UA_DataSetReaderConfig config;
    ck_assert_uint_eq(UA_Server_getDataSetReaderConfig(server, reader->head.identifier, &config),
                      UA_STATUSCODE_GOOD);
    UA_DataSetMetaDataType_clear(&config.dataSetMetaData);
    ck_assert_uint_eq(UA_DataSetMetaDataType_copy(&writer->connectedDataSet->dataSetMetaData,
        &config.dataSetMetaData), UA_STATUSCODE_GOOD);
    UA_FieldTargetDataType *target = &config.subscribedDataSet.target.targetVariables[0];
    UA_NodeId_clear(&target->targetNodeId);
    ck_assert_uint_eq(UA_NodeId_copy(&subscriberId, &target->targetNodeId), UA_STATUSCODE_GOOD);
    UA_Variant_clear(&target->overrideValue);
    ck_assert_uint_eq(UA_Server_updateDataSetReaderConfig(server, reader->head.identifier, &config),
                      UA_STATUSCODE_GOOD);
    UA_DataSetReaderConfig_clear(&config);
    reader->head.state = UA_PUBSUBSTATE_OPERATIONAL;

    /* Validate the modern offset-table API on the same large/multidimensional
     * array that is published and delivered through the normal write service. */
    UA_PubSubOffsetTable offsets;
    ck_assert_uint_eq(UA_Server_computeWriterGroupOffsetTable(server, wg->head.identifier,
                                                             &offsets), UA_STATUSCODE_GOOD);
    size_t rawOffsets = 0;
    for(size_t i = 0; i < offsets.offsetsSize; i++) {
        if(offsets.offsets[i].offsetType != UA_PUBSUBOFFSETTYPE_DATASETFIELD_RAW)
            continue;
        rawOffsets++;
        /* Raw array offsets point at the elements, after the dimensions. */
        ck_assert_uint_eq(offsets.networkMessage.length - offsets.offsets[i].offset,
                          count * sizeof(UA_UInt32));
    }
    ck_assert_uint_eq(rawOffsets, 1);
    UA_PubSubOffsetTable_clear(&offsets);

    PublishCapture capture = capturePublishes(wg, 1);
    ck_assert_uint_eq(capture.count, 1);
    UA_DataSetMessage_EncodingMetaData emd;
    memset(&emd, 0, sizeof(emd));
    emd.dataSetWriterId = 17;
    emd.fields = reader->config.dataSetMetaData.fields;
    emd.fieldsSize = reader->config.dataSetMetaData.fieldsSize;
    UA_NetworkMessage_EncodingOptions eo;
    memset(&eo, 0, sizeof(eo));
    eo.metaData = &emd;
    eo.metaDataSize = 1;
    UA_NetworkMessage decoded;
    memset(&decoded, 0, sizeof(decoded));
    ck_assert_uint_eq(UA_NetworkMessage_decodeBinary(&capture.messages[0], &decoded, &eo, NULL),
                      UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(decoded.payload.dataSetMessages[0].header.fieldEncoding,
                      UA_FIELDENCODING_RAWDATA);
    lockServer(server);
    ck_assert(UA_ReaderGroup_process(getPSM(server), readerGroup, &decoded));
    unlockServer(server);
    UA_Variant actual;
    ck_assert_uint_eq(UA_Server_readValue(server, subscriberId, &actual), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(actual.arrayLength, count);
    ck_assert_uint_eq(actual.arrayDimensionsSize, dimsSize);
    ck_assert_mem_eq(actual.arrayDimensions, dims, dimsSize * sizeof(UA_UInt32));
    ck_assert_mem_eq(actual.data, values, count * sizeof(UA_Int32));
    UA_Variant_clear(&actual);
    UA_NetworkMessage_clear(&decoded);
    clearCapture(&capture);
} END_TEST

static UA_DateTime publishTime;

static UA_DateTime
publicationClock(UA_EventLoop *el) {
    return publishTime;
}

/* A monotonic clock can start at zero. Keep-alives depend only on elapsed
 * time since the preceding handoff, even for the first key frame. */
START_TEST(KeepAliveClockOrigin) {
    server->config.pubSubConfig.enableDeltaFrames = true;
    UA_WriterGroup *wg = createPublisher(1, 0);
    UA_DataSetWriter *writer = LIST_FIRST(&wg->writers);
    addSecondField(writer, false);
    writer->config.keyFrameCount = 4;
    /* A fractional tick is due at the first whole tick after the deadline. */
    wg->config.keepAliveTime = _i == 2 ? 100.00005 : 100;
    UA_UadpDataSetWriterMessageDataType *settings =
        (UA_UadpDataSetWriterMessageDataType*)writer->config.messageSettings.content.decoded.data;
    settings->dataSetMessageContentMask = UA_UADPDATASETMESSAGECONTENTMASK_SEQUENCENUMBER;

    UA_EventLoop *el = server->config.eventLoop;
    UA_DateTime (*original)(UA_EventLoop*) = el->dateTime_nowMonotonic;
    el->dateTime_nowMonotonic = publicationClock;
    UA_DateTime due = 100 * UA_DATETIME_MSEC + (_i == 2);
    UA_DateTime early = _i == 2 ? due - 1 : 99 * UA_DATETIME_MSEC;
    const UA_DateTime elapsed[] = {0, early, due, 2 * due, 3 * due};
    for(size_t i = 0; i < 5; i++) {
        publishTime = _i + elapsed[i];
        PublishCapture c = capturePublications(wg, 1, true, UA_STATUSCODE_GOOD);
        if(i == 1) {
            ck_assert_uint_eq(c.count, 0);
            continue;
        }
        ck_assert_uint_eq(c.count, 1);
        UA_NetworkMessage nm = {0};
        ck_assert_uint_eq(UA_NetworkMessage_decodeBinary(&c.messages[0], &nm, NULL, NULL),
                          UA_STATUSCODE_GOOD);
        const UA_DataSetMessageHeader *header = &nm.payload.dataSetMessages[0].header;
        ck_assert_uint_eq(header->dataSetMessageType, i == 0 || i == 4 ?
                          UA_DATASETMESSAGE_DATAKEYFRAME : UA_DATASETMESSAGE_KEEPALIVE);
        ck_assert(header->dataSetMessageSequenceNrEnabled);
        ck_assert_uint_eq(header->dataSetMessageSequenceNr, i == 0 ? 0 : 1);
        UA_NetworkMessage_clear(&nm);
        clearCapture(&c);
    }
    el->dateTime_nowMonotonic = original;
} END_TEST

/* A transport error leaves delivery uncertain. If the receiver got the
 * packet, it must not reject the next one as a duplicate. If it missed
 * the packet, it must be able to resume without the lost baseline. */
START_TEST(TransportErrorRecovery) {
    UA_Boolean delivered = _i == 0;
    server->config.pubSubConfig.enableDeltaFrames = true;
    UA_WriterGroup *wg = createPublisher(1, 0);
    UA_DataSetWriter *writer = LIST_FIRST(&wg->writers);
    UA_NodeId source = addSecondField(writer, false);
    writer->config.keyFrameCount = delivered ? 1 : 4;
    wg->config.publishingInterval = 100;
    uadpSettings(wg)->networkMessageContentMask |= UA_UADPNETWORKMESSAGECONTENTMASK_SEQUENCENUMBER;
    UA_UadpDataSetWriterMessageDataType *settings =
        (UA_UadpDataSetWriterMessageDataType*)writer->config.messageSettings.content.decoded.data;
    settings->dataSetMessageContentMask = UA_UADPDATASETMESSAGECONTENTMASK_SEQUENCENUMBER;

    /* Model a remote subscriber independently of the sender's disconnect. */
    readerGroup->head.state = reader->head.state = UA_PUBSUBSTATE_DISABLED;
    getPSM(server)->drv.state = UA_LIFECYCLESTATE_STARTED;
    wg->linkedConnection->head.state = UA_PUBSUBSTATE_OPERATIONAL;
    PublishCapture c = capturePublications(wg, 1, false, UA_STATUSCODE_BADCOMMUNICATIONERROR);
    ck_assert_uint_eq(c.count, 1);
    ck_assert_uint_eq(wg->head.state, UA_PUBSUBSTATE_ERROR);

    wg->linkedConnection->head.state = UA_PUBSUBSTATE_OPERATIONAL;
    ck_assert_uint_eq(UA_Server_enableWriterGroup(server, wg->head.identifier), UA_STATUSCODE_GOOD);
    UA_NodeId destination = addInteger("destination", 0);
    readerGroup->head.state = UA_PUBSUBSTATE_OPERATIONAL;
    connectTargets(writer, targetId, destination);
    if(delivered) {
        injectPacket(c.messages[0]);
        assertNode(destination, true, 42, UA_STATUSCODE_GOOD);
    }
    clearCapture(&c);

    UA_Int32 value = 77;
    UA_Variant update;
    UA_Variant_setScalar(&update, &value, &UA_TYPES[UA_TYPES_INT32]);
    ck_assert_uint_eq(UA_Server_writeValue(server, source, update), UA_STATUSCODE_GOOD);
    receivePublication(wg, UA_DATASETMESSAGE_DATAKEYFRAME, 1);
    assertNode(destination, true, value, UA_STATUSCODE_GOOD);
    UA_PubSubManager_asyncStop(getPSM(server));
} END_TEST

START_TEST(PublicationRoundTrip) {
    server->config.pubSubConfig.enableDeltaFrames = true;
    UA_WriterGroup *wg = createPublisher(1, 0);
    UA_DataSetWriter *dsw = LIST_FIRST(&wg->writers);
    UA_NodeId source = addPromotedField(dsw);
    enablePromotedFields(wg);
    UA_UadpDataSetWriterMessageDataType *settings =
        (UA_UadpDataSetWriterMessageDataType*)dsw->config.messageSettings.content.decoded.data;
    settings->dataSetMessageContentMask = UA_UADPDATASETMESSAGECONTENTMASK_SEQUENCENUMBER;
    dsw->nextSequenceNumber = UA_UINT16_MAX;
    wg->config.publishingInterval = 100;
    wg->config.keepAliveTime = _i == 1 ? 100 : 0;
    dsw->config.keyFrameCount = 4;

    UA_NodeId destination = addInteger("destination", 0);
    connectTargets(dsw, targetId, destination);

    inspectLayout(wg, UA_UINT16_MAX, 42);
    receivePublication(wg, UA_DATASETMESSAGE_DATAKEYFRAME, UA_UINT16_MAX);
    UA_DateTime published = dsw->lastDataSetMessageTime;
    for(size_t i = 0; i < 2; i++) {
        UA_fakeSleep(101);
        inspectLayout(wg, 0, 42);
        ck_assert_int_eq(dsw->lastDataSetMessageTime, published);
        if(_i == 1) {
            receivePublication(wg, UA_DATASETMESSAGE_KEEPALIVE, 0);
            published = dsw->lastDataSetMessageTime;
        } else {
            PublishCapture quiet = capturePublications(wg, 1, true, UA_STATUSCODE_GOOD);
            ck_assert_uint_eq(quiet.count, 0);
        }
    }

    UA_fakeSleep(101);
    UA_Int32 value = _i == 2 ? 42 : 77;
    UA_Variant update;
    UA_Variant_setScalar(&update, &value, &UA_TYPES[UA_TYPES_INT32]);
    ck_assert_uint_eq(UA_Server_writeValue(server, source, update), UA_STATUSCODE_GOOD);
    inspectLayout(wg, 0, value);
    if(_i == 2) {
        PublishCapture quiet = capturePublishes(wg, 1);
        ck_assert_uint_eq(quiet.count, 0);
    } else {
        receivePublication(wg, UA_DATASETMESSAGE_DATADELTAFRAME, 0);
    }
    UA_Variant result;
    ck_assert_uint_eq(UA_Server_readValue(server, destination, &result), UA_STATUSCODE_GOOD);
    ck_assert(UA_Variant_equal(&result, &update));
    UA_Variant_clear(&result);

    /* A scheduled key frame is due even for a completely quiet period. */
    UA_fakeSleep(101);
    receivePublication(wg, UA_DATASETMESSAGE_DATAKEYFRAME, _i == 2 ? 0 : 1);

    /* A restart establishes a baseline without resetting the wire number. */
    ck_assert_uint_eq(UA_Server_disableDataSetWriter(server, dsw->head.identifier),
                      UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(UA_Server_enableDataSetWriter(server, dsw->head.identifier),
                      UA_STATUSCODE_GOOD);
    receivePublication(wg, UA_DATASETMESSAGE_DATAKEYFRAME, _i == 2 ? 1 : 2);
} END_TEST

START_TEST(QualityDeltaRoundTrip) {
    server->config.pubSubConfig.enableDeltaFrames = true;
    UA_WriterGroup *wg = createPublisher(1, 0);
    UA_DataSetWriter *dsw = LIST_FIRST(&wg->writers);
    UA_NodeId other = addPromotedField(dsw);
    UA_NodeId mirror = addInteger("mirror", 0);
    ck_assert_uint_eq(UA_Server_writeAccessLevel(server, mirror, UA_ACCESSLEVELMASK_READ |
        UA_ACCESSLEVELMASK_WRITE | UA_ACCESSLEVELMASK_STATUSWRITE |
        UA_ACCESSLEVELMASK_TIMESTAMPWRITE), UA_STATUSCODE_GOOD);
    dsw->config.keyFrameCount = 10;
    dsw->config.dataSetFieldContentMask = _i == 2 ?
        UA_DATASETFIELDCONTENTMASK_SERVERTIMESTAMP : UA_DATASETFIELDCONTENTMASK_STATUSCODE;
    UA_DataSetField *field = TAILQ_FIRST(&dsw->connectedDataSet->fields);
    UA_PublishedVariableDataType *params = &field->config.field.variable.publishParameters;
    if(_i == 1) {
        params->deadbandType = UA_DEADBANDTYPE_ABSOLUTE;
        params->deadbandValue = 5;
    }
    connectTargets(dsw, mirror, other);
    PublishCapture c = capturePublishes(wg, 1);
    ck_assert_uint_eq(c.count, 1);
    injectPacket(c.messages[0]);
    clearCapture(&c);
    assertNode(mirror, true, 123, UA_STATUSCODE_GOOD);

    /* A quality change crosses a numeric deadband, but a masked status
     * and changing server timestamps alone must leave the wire quiet. */
    UA_Int32 value = _i == 1 ? 124 : 123;
    UA_DataValue change = {0};
    change.hasValue = change.hasStatus = true;
    UA_Variant_setScalar(&change.value, &value, &UA_TYPES[UA_TYPES_INT32]);
    for(unsigned i = 0; i < 2; i++) {
        UA_fakeSleep(1);
        change.status = i ? UA_STATUSCODE_GOOD : UA_STATUSCODE_UNCERTAIN;
        ck_assert_uint_eq(UA_Server_writeDataValue(server, targetId, change), UA_STATUSCODE_GOOD);
        c = capturePublishes(wg, 1);
        ck_assert_uint_eq(c.count, _i == 2 ? 0 : 1);
        if(c.count) {
            UA_NetworkMessage nm = {0};
            ck_assert_uint_eq(UA_NetworkMessage_decodeBinary(&c.messages[0], &nm, NULL, NULL),
                              UA_STATUSCODE_GOOD);
            const UA_DataSetMessage *dsm = nm.payload.dataSetMessages;
            ck_assert_uint_eq(dsm->header.dataSetMessageType, UA_DATASETMESSAGE_DATADELTAFRAME);
            ck_assert_uint_eq(dsm->fieldCount, 1);
            ck_assert_uint_eq(dsm->data.deltaFrameFields[0].index, 0);
            UA_NetworkMessage_clear(&nm);
            injectPacket(c.messages[0]);
        }
        clearCapture(&c);
        assertNode(mirror, true, value, _i == 2 ? UA_STATUSCODE_GOOD : change.status);
        c = capturePublishes(wg, 1);
        ck_assert_uint_eq(c.count, 0);
        clearCapture(&c);
    }
} END_TEST

static void
assertWireOffsets(const UA_PubSubOffsetTable *out, const UA_PubSubOffsetTable *in,
                  const UA_ByteString *packet) {
    ck_assert_uint_eq(packet->length, out->networkMessage.length);
    size_t i = 0;
    while(i < out->offsetsSize && out->offsets[i].offsetType != UA_PUBSUBOFFSETTYPE_DATASETMESSAGE)
        i++;
    ck_assert_uint_lt(i, out->offsetsSize);
    size_t begin = out->offsets[i++].offset;
    ck_assert_uint_eq(in->networkMessage.length, packet->length - begin);
    ck_assert_uint_eq(in->offsetsSize, out->offsetsSize - i);
    ck_assert_uint_gt(in->offsetsSize, 0);
    for(size_t j = 0; j < in->offsetsSize; j++, i++) {
        ck_assert_uint_eq(in->offsets[j].offsetType, out->offsets[i].offsetType);
        ck_assert_uint_eq(in->offsets[j].offset + begin, out->offsets[i].offset);
    }
    ck_assert_uint_eq(in->networkMessage.data[0], packet->data[begin]);
}

/* Compare the reader's relative offsets with the writer's packet and
 * the bytes actually sent. An explicitly empty mask adds no headers. */
START_TEST(MatchingWireOffsets) {
    const UA_DataSetFieldContentMask fields[] = {
        UA_DATASETFIELDCONTENTMASK_NONE, UA_DATASETFIELDCONTENTMASK_NONE,
        UA_DATASETFIELDCONTENTMASK_SERVERTIMESTAMP,
        UA_DATASETFIELDCONTENTMASK_SOURCETIMESTAMP,
        UA_DATASETFIELDCONTENTMASK_SERVERTIMESTAMP | UA_DATASETFIELDCONTENTMASK_SOURCETIMESTAMP,
        UA_DATASETFIELDCONTENTMASK_RAWDATA
    };
    UA_WriterGroup *wg = createPublisher(1, 0);
    UA_DataSetWriter *writer = LIST_FIRST(&wg->writers);
    UA_UadpDataSetWriterMessageDataType *wm = (UA_UadpDataSetWriterMessageDataType*)
        writer->config.messageSettings.content.decoded.data;
    UA_UadpDataSetReaderMessageDataType rm = {0};
    if(_i)
        rm.dataSetMessageContentMask = UA_UADPDATASETMESSAGECONTENTMASK_SEQUENCENUMBER;
    wm->dataSetMessageContentMask = rm.dataSetMessageContentMask;
    reader->config.dataSetFieldContentMask = writer->config.dataSetFieldContentMask = fields[_i];
    ck_assert_uint_eq(UA_ExtensionObject_setValueCopy(&reader->config.messageSettings, &rm,
        &UA_TYPES[UA_TYPES_UADPDATASETREADERMESSAGEDATATYPE]), UA_STATUSCODE_GOOD);

    UA_PubSubOffsetTable out = {0}, in = {0};
    ck_assert_uint_eq(UA_Server_computeWriterGroupOffsetTable(server, wg->head.identifier, &out),
                      UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(UA_Server_computeDataSetReaderOffsetTable(server, reader->head.identifier, &in),
                      UA_STATUSCODE_GOOD);
    PublishCapture c = capturePublishes(wg, 1);
    ck_assert_uint_eq(c.count, 1);
    assertWireOffsets(&out, &in, &c.messages[0]);
    clearCapture(&c);
    UA_PubSubOffsetTable_clear(&in);
    UA_PubSubOffsetTable_clear(&out);
} END_TEST

#ifdef UA_ENABLE_JSON_ENCODING
START_TEST(JsonSequenceRoundTrip) {
    UA_WriterGroup *wg = createPublisher(1, 0);
    configureJsonPublisher(wg, jsonHeaders);
    readerGroup->config.encodingMimeType = UA_PUBSUB_ENCODING_JSON;
    UA_DataSetWriter *dsw = LIST_FIRST(&wg->writers);
    UA_JsonDataSetWriterMessageDataType *settings =
        (UA_JsonDataSetWriterMessageDataType*)dsw->config.messageSettings.content.decoded.data;
    settings->dataSetMessageContentMask |= UA_JSONDATASETMESSAGECONTENTMASK_SEQUENCENUMBER;
    UA_UInt32 start = _i ? UA_UINT32_MAX : UA_UINT16_MAX;
    dsw->nextSequenceNumber = start;
    receivePublication(wg, UA_DATASETMESSAGE_DATAKEYFRAME, start);

    /* JSON keep-alives omit Payload and announce the next data number. */
    UA_NetworkMessage nm = {0};
    UA_DataSetMessage msg = {0};
    nm.messageCount = 1;
    nm.payloadHeaderEnabled = true;
    nm.dataSetWriterIds[0] = 17;
    nm.payload.dataSetMessages = &msg;
    msg.header.dataSetMessageType = UA_DATASETMESSAGE_KEEPALIVE;
    msg.header.dataSetMessageValid = true;
    msg.header.dataSetMessageSequenceNrEnabled = true;
    msg.header.dataSetMessageSequenceNr = start + 1;
    UA_DataSetMessage_EncodingMetaData emd = {0};
    emd.dataSetWriterId = 17;
    UA_NetworkMessage_EncodingOptions eo = {0};
    eo.metaData = &emd;
    eo.metaDataSize = 1;
    UA_ByteString encoded = UA_BYTESTRING_NULL;
    ck_assert_uint_eq(UA_NetworkMessage_encodeJson(&nm, &encoded, &eo, NULL),
                      UA_STATUSCODE_GOOD);
    UA_NetworkMessage decoded = {0};
    ck_assert_uint_eq(UA_NetworkMessage_decodeJson(&encoded, &decoded, NULL, NULL),
                      UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(decoded.messageCount, 1);
    ck_assert_uint_eq(decoded.payload.dataSetMessages->header.dataSetMessageType,
                      UA_DATASETMESSAGE_KEEPALIVE);
    lockServer(server);
    ck_assert(UA_ReaderGroup_process(getPSM(server), readerGroup, &decoded));
    ck_assert(UA_ReaderGroup_process(getPSM(server), readerGroup, &decoded));
    unlockServer(server);
    UA_NetworkMessage_clear(&decoded);
    UA_ByteString_clear(&encoded);
    receivePublication(wg, UA_DATASETMESSAGE_DATAKEYFRAME, start + 1);
} END_TEST
#endif

#ifdef UA_ENABLE_JSON_ENCODING
/* Reversible values identify their own type. Wildcard readers that
 * have no field names or no metadata at all still use payload order. */
START_TEST(WildcardReversibleJson) {
    readerGroup->config.encodingMimeType = UA_PUBSUB_ENCODING_JSON;
    reader->config.dataSetWriterId = 0;
    if(_i == 0)
        UA_DataSetMetaDataType_clear(&reader->config.dataSetMetaData);
    UA_ByteString packet = UA_STRING(
        "{\"MessageId\":\"A\",\"MessageType\":\"ua-data\",\"Messages\":[{"
        "\"DataSetWriterId\":17,\"MessageType\":\"ua-keyframe\","
        "\"Payload\":{\"Field\":{\"UaType\":6,\"Value\":63}}}]}");
    injectPacket(packet);
    assertTarget(true, 63, UA_STATUSCODE_GOOD);
} END_TEST
#endif

/* Capture a real publication and change the source before delivering it.
 * A wildcard reader must still decode using the configured field type. */
START_TEST(WildcardWireDelivery) {
    UA_WriterGroup *wg = createPublisher(1, 0);
    UA_DataSetWriter *writer = LIST_FIRST(&wg->writers);
    reader->config.dataSetWriterId = 0;
#ifdef UA_ENABLE_JSON_ENCODING
    if(_i == 1) {
        configureJsonPublisher(wg, jsonHeaders);
        readerGroup->config.encodingMimeType = UA_PUBSUB_ENCODING_JSON;
        reader->config.dataSetMetaData.fields[0].name = UA_STRING_ALLOC("value");
    } else
#endif
    {
        reader->config.dataSetFieldContentMask = UA_DATASETFIELDCONTENTMASK_RAWDATA;
        writer->config.dataSetFieldContentMask = UA_DATASETFIELDCONTENTMASK_RAWDATA;
    }
    publishAndDeliver(wg);
    assertTarget(true, 123, UA_STATUSCODE_GOOD);
} END_TEST

/* A matching writer id supplies RawData metadata even if a wildcard
 * appears first. Two wildcard layouts alone cannot identify the type. */
START_TEST(WildcardMetadataPriority) {
    UA_WriterGroup *wg = createPublisher(1, 0);
    LIST_FIRST(&wg->writers)->config.dataSetFieldContentMask = UA_DATASETFIELDCONTENTMASK_RAWDATA;
    UA_DataSetReaderConfig rc = {0};
    rc.dataSetWriterId = _i ? 0 : 17;
    rc.dataSetFieldContentMask = UA_DATASETFIELDCONTENTMASK_RAWDATA;
    UA_NodeId destination = addTargetReader(&rc);
    reader->config.dataSetWriterId = 0;
    useDoubleLayout();
    publishAndDeliver(wg);
    assertNode(destination, true, _i ? 0 : 123, UA_STATUSCODE_GOOD);
} END_TEST

/* Headerless packets have fixed slots. A missing slot or a wrong size
 * must fail decoding before any writes. Explicit wire sizes take priority. */
START_TEST(PaddedBatchDelivery) {
    /* Without a payload header, the reader does not know where the padding of
     * the first message ends. The entire batch is discarded. A single padded
     * message can be received. */
    UA_UInt16 messages = _i == 2 ? 1 : 2;
    UA_WriterGroup *wg = createPublisher(messages, 24);
    wg->config.maxEncapsulatedDataSetMessageCount = (UA_Byte)messages;
    if(_i != 1)
        uadpSettings(wg)->networkMessageContentMask &=
            ~UA_UADPNETWORKMESSAGECONTENTMASK_PAYLOADHEADER;
    UA_NodeId destination = UA_NODEID_NULL;
    if(messages == 2) {
        UA_DataSetReaderConfig rc = {0};
        rc.dataSetWriterId = 18;
        destination = addTargetReader(&rc);
    }
    publishAndDeliver(wg);
    assertTarget(true, _i == 0 ? 44 : 123, UA_STATUSCODE_GOOD);
    if(messages == 2)
        assertNode(destination, true, _i == 0 ? 0 : 123, UA_STATUSCODE_GOOD);
} END_TEST

static unsigned warnings;

static void
countWarnings(void *context, UA_LogLevel level, UA_LogCategory category,
              const char *msg, va_list args) {
    if(level == UA_LOGLEVEL_WARNING)
        warnings++;
}

static void
setReaderPlacement(UA_DataSetReader *dsr, UA_UInt16 number, size_t offset) {
    UA_UadpDataSetReaderMessageDataType settings;
    UA_UadpDataSetReaderMessageDataType_init(&settings);
    settings.networkMessageNumber = number;
    settings.dataSetOffset = (UA_UInt16)offset;
    UA_ExtensionObject_clear(&dsr->config.messageSettings);
    ck_assert_uint_eq(UA_ExtensionObject_setValueCopy(&dsr->config.messageSettings, &settings,
        &UA_TYPES[UA_TYPES_UADPDATASETREADERMESSAGEDATATYPE]), UA_STATUSCODE_GOOD);
}

/* Without a payload header, the offset locates each message independent of the
 * padding, the creation order and the state or layout of the other readers. */
START_TEST(FixedOffsetDelivery) {
    enum {IN_ORDER, REVERSED, SAME_MESSAGE, OTHER_WITHOUT_OFFSET, DISABLED, OTHER_NUMBER,
          OTHER_NUMBER_WITHOUT_OFFSET, INVALID_FLAG, WRONG_LAYOUT, INSIDE_HEADER, BEYOND_END,
          UNUSED_OFFSET};
    /* Two messages in slots of 24 bytes. Change the values afterwards. */
    UA_WriterGroup *wg = createPublisher(2, 24);
    wg->config.maxEncapsulatedDataSetMessageCount = 2;
    uadpSettings(wg)->networkMessageContentMask &=
        ~UA_UADPNETWORKMESSAGECONTENTMASK_PAYLOADHEADER;
    PublishCapture c = capturePublishes(wg, 1);
    ck_assert_uint_eq(c.count, 1);
    UA_ByteString packet = c.messages[0];
    size_t offset1 = packet.length - 48, offset2 = packet.length - 24;
    packet.data[offset1 + 4] = 61; /* After the flags, FieldCount and type */
    packet.data[offset2 + 4] = 62;

    UA_DataSetReaderConfig rc = {0};
    rc.dataSetWriterId = 18;
    UA_NodeId target2 = addTargetReader(&rc);
    UA_DataSetReader *reader2 = LIST_NEXT(reader, listEntry);
    ck_assert_ptr_nonnull(reader2);
    setReaderPlacement(reader, 1, offset1);
    setReaderPlacement(reader2, 1, offset2);

    UA_Int32 value1 = 61, value2 = 62;
    UA_Boolean warn = false;
    switch(_i) {
    case REVERSED:
        setReaderPlacement(reader, 1, offset2);
        setReaderPlacement(reader2, 1, offset1);
        value1 = 62;
        value2 = 61;
        break;
    case SAME_MESSAGE:
        setReaderPlacement(reader2, 1, offset1);
        value2 = 61;
        break;
    case OTHER_WITHOUT_OFFSET:
        /* Must not receive the message of another reader */
        setReaderPlacement(reader2, 0, 0);
        value2 = 0;
        break;
    case UNUSED_OFFSET:
        /* Without an offset for this message, readers keep their position. The
         * padding of the first message prevents that. Remove it. */
        setReaderPlacement(reader, 2, offset1);
        setReaderPlacement(reader2, 0, 0);
        memmove(&packet.data[offset1 + 8], &packet.data[offset2], 24);
        packet.length -= 16;
        value1 = 123;
        break;
    case DISABLED:
        reader->head.state = UA_PUBSUBSTATE_DISABLED;
        useDoubleLayout();
        reader->config.dataSetFieldContentMask = UA_DATASETFIELDCONTENTMASK_RAWDATA;
        value1 = 123;
        break;
    case OTHER_NUMBER:
        setReaderPlacement(reader, 2, packet.length + 10);
        value1 = 123;
        break;
    case OTHER_NUMBER_WITHOUT_OFFSET:
        /* The first message would not decode with its layout */
        setReaderPlacement(reader, 2, 0);
        packet.data[offset1 + 3] = UA_NS0ID_BYTESTRING;
        value1 = 123;
        break;
    case INVALID_FLAG:
        memset(&packet.data[offset1], 0, 24);
        value1 = 123;
        break;
    case WRONG_LAYOUT:
        packet.data[offset1 + 3] = UA_NS0ID_BYTESTRING;
        packet.data[offset1 + 7] = 0x7f;
        value1 = 123;
        warn = true;
        break;
    case INSIDE_HEADER:
        setReaderPlacement(reader, 1, offset1 - 1);
        value1 = 123;
        warn = true;
        break;
    case BEYOND_END:
        setReaderPlacement(reader, 1, packet.length);
        value1 = 123;
        warn = true;
        break;
    default:
        break;
    }

    static UA_Logger logger = {countWarnings, NULL, NULL};
    UA_PubSubManager *psm = getPSM(server);
    UA_Logger *original = psm->logging;
    psm->logging = &logger;
    warnings = 0;
    injectPacket(packet);
    psm->logging = original;
    clearCapture(&c);
    ck_assert_uint_eq(warnings, warn ? 1 : 0);
    assertTarget(true, value1, UA_STATUSCODE_GOOD);
    assertNode(target2, true, value2, UA_STATUSCODE_GOOD);
} END_TEST

/* Fixed layout with RawData. The readers use the offsets of the publisher. */
START_TEST(FixedLayoutRoundTrip) {
    UA_WriterGroup *wg = createPublisher(2, 0);
    uadpSettings(wg)->networkMessageContentMask &=
        ~UA_UADPNETWORKMESSAGECONTENTMASK_PAYLOADHEADER;
    UA_DataSetWriter *first = LIST_FIRST(&wg->writers);
    UA_DataSetWriter *second = LIST_NEXT(first, listEntry);
    first->config.dataSetFieldContentMask = UA_DATASETFIELDCONTENTMASK_RAWDATA;
    second->config.dataSetFieldContentMask = UA_DATASETFIELDCONTENTMASK_RAWDATA;
    setWriterPlacement(first, 1, 16);
    setWriterPlacement(second, 1, 40);

    UA_PubSubOffsetTable ot;
    ck_assert_uint_eq(UA_Server_computeWriterGroupOffsetTable(server, wg->head.identifier, &ot),
                      UA_STATUSCODE_GOOD);
    size_t offsets[2] = {0, 0}, found = 0;
    for(size_t i = 0; i < ot.offsetsSize; i++) {
        if(ot.offsets[i].offsetType == UA_PUBSUBOFFSETTYPE_DATASETMESSAGE && found < 2)
            offsets[found++] = ot.offsets[i].offset;
    }
    UA_PubSubOffsetTable_clear(&ot);
    ck_assert_uint_eq(found, 2);

    UA_DataSetReaderConfig rc = {0};
    rc.dataSetWriterId = 18;
    rc.dataSetFieldContentMask = UA_DATASETFIELDCONTENTMASK_RAWDATA;
    reader->config.dataSetFieldContentMask = rc.dataSetFieldContentMask;
    UA_NodeId target2 = addTargetReader(&rc);
    setReaderPlacement(reader, 1, offsets[0]);
    setReaderPlacement(LIST_NEXT(reader, listEntry), 1, offsets[1]);
    if(_i == 1)
        first->head.state = UA_PUBSUBSTATE_DISABLED;
    if(_i == 2) {
        /* One group receives both NetworkMessages. The first reader must not
         * take the message of the second one. */
        setWriterPlacement(second, 2, 16);
        setReaderPlacement(LIST_NEXT(reader, listEntry), 2, 16);
        first->head.state = UA_PUBSUBSTATE_DISABLED;
    }
    publishAndDeliverMessages(wg, _i == 2 ? 2 : 1);
    assertTarget(true, _i == 0 ? 123 : 44, UA_STATUSCODE_GOOD);
    assertNode(target2, true, 123, UA_STATUSCODE_GOOD);
} END_TEST

/* A reader with a fixed offset uses the built-in state machine */
START_TEST(FixedOffsetActivation) {
    setReaderPlacement(reader, 0, 40);
    UA_NodeId id = reader->head.identifier;
    ck_assert_uint_eq(UA_Server_disableDataSetReader(server, id), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(UA_Server_enableDataSetReader(server, id), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(reader->head.state, UA_PUBSUBSTATE_PREOPERATIONAL);
} END_TEST

/* With a payload header, the writer ids and sizes locate the messages */
START_TEST(PayloadHeaderIgnoresOffset) {
    UA_WriterGroup *wg = createPublisher(2, 24);
    wg->config.maxEncapsulatedDataSetMessageCount = 2;
    setReaderPlacement(reader, 0, 1);
    publishAndDeliver(wg);
    assertTarget(true, 123, UA_STATUSCODE_GOOD);
} END_TEST

/* An inactive reader's stale layout must not prevent a sibling from
 * decoding an independently framed message in the same packet. */
START_TEST(InactiveReaderMetadata) {
    const UA_PubSubState inactive[] = {UA_PUBSUBSTATE_DISABLED,
                                       UA_PUBSUBSTATE_PAUSED,
                                       UA_PUBSUBSTATE_ERROR};
    UA_DataSetReaderConfig rc = {0};
    rc.dataSetWriterId = 18;
    UA_NodeId destination;
#ifdef UA_ENABLE_JSON_ENCODING
    if(_i >= 3) {
        readerGroup->config.encodingMimeType = UA_PUBSUB_ENCODING_JSON;
        reader->config.dataSetMetaData.fields[0].name = UA_STRING_ALLOC("value");
        destination = addTargetReader(&rc);
        reader->head.state = inactive[_i - 3];
        reader->config.dataSetMetaData.fields[0].dataType = UA_TYPES[UA_TYPES_STRING].typeId;
        reader->config.dataSetMetaData.fields[0].builtInType = UA_NS0ID_STRING;
        UA_ByteString packet = UA_STRING(
            "{\"MessageType\":\"ua-data\",\"Messages\":["
            "{\"DataSetWriterId\":17,\"Payload\":{\"value\":61}},"
            "{\"DataSetWriterId\":18,\"Payload\":{\"value\":62}}]}");
        injectPacket(packet);
        assertTarget(true, 123, UA_STATUSCODE_GOOD);
        assertNode(destination, true, 62, UA_STATUSCODE_GOOD);
        return;
    }
#endif
    UA_WriterGroup *wg = createPublisher(2, 0);
    wg->config.maxEncapsulatedDataSetMessageCount = 2;
    rc.dataSetFieldContentMask = UA_DATASETFIELDCONTENTMASK_RAWDATA;
    UA_DataSetWriter *writer;
    LIST_FOREACH(writer, &wg->writers, listEntry)
        writer->config.dataSetFieldContentMask = rc.dataSetFieldContentMask;
    destination = addTargetReader(&rc);
    reader->head.state = inactive[_i];
    reader->config.dataSetFieldContentMask = rc.dataSetFieldContentMask;
    useDoubleLayout();
    publishAndDeliver(wg);
    assertTarget(true, 44, UA_STATUSCODE_GOOD);
    assertNode(destination, true, 123, UA_STATUSCODE_GOOD);
} END_TEST

/* A subscriber to one writer need not have the layouts of the others.
 * Keep the decoder strict for selected fields and for every wire length. */
START_TEST(PartialRawBatch) {
    UA_WriterGroup *wg = createPublisher(2, 0);
    wg->config.maxEncapsulatedDataSetMessageCount = 2;
    uadpSettings(wg)->networkMessageContentMask |= UA_UADPNETWORKMESSAGECONTENTMASK_WRITERGROUPID;
    wg->config.writerGroupId = reader->config.writerGroupId = 42;
    reader->config.dataSetWriterId = (_i == 1) ? 18 : 17;
    reader->config.dataSetFieldContentMask = UA_DATASETFIELDCONTENTMASK_RAWDATA;
    UA_DataSetWriter *writer;
    LIST_FOREACH(writer, &wg->writers, listEntry)
        writer->config.dataSetFieldContentMask = UA_DATASETFIELDCONTENTMASK_RAWDATA;

    if(_i == 2) {
        UA_DataSetReaderConfig rc = {0};
        rc.dataSetWriterId = 18;
        rc.writerGroupId = 41;
        rc.dataSetFieldContentMask = UA_DATASETFIELDCONTENTMASK_RAWDATA;
        UA_NodeId other = addTargetReader(&rc);
        publishAndDeliver(wg);
        assertNode(other, true, 0, UA_STATUSCODE_GOOD);
    } else if(_i == 3) {
        PublishCapture c = capturePublishes(wg, 1);
        ck_assert_uint_eq(c.count, 1);
        c.messages[0].length--; /* Truncated, even though writer 18 is skipped */
        UA_NetworkMessage nm = {0};
        lockServer(server);
        UA_StatusCode res = UA_ReaderGroup_decodeNetworkMessage(
            getPSM(server), readerGroup, c.messages[0], &nm);
        unlockServer(server);
        ck_assert_uint_eq(res, UA_STATUSCODE_BADDECODINGERROR);
        UA_NetworkMessage_clear(&nm);
        clearCapture(&c);
    } else {
        if(_i == 4)
            useDoubleLayout(); /* Selected field is wider than its wire slot */
        publishAndDeliver(wg);
    }
    assertTarget(true, _i == 4 ? 44 : 123, UA_STATUSCODE_GOOD);
} END_TEST

#ifdef UA_ENABLE_JSON_ENCODING
/* An omitted writer id is ambiguous with several readers in the group, even
 * if only one of them can receive. */
START_TEST(OmittedJsonWriterId) {
    readerGroup->config.encodingMimeType = UA_PUBSUB_ENCODING_JSON;
    reader->config.dataSetMetaData.fields[0].name = UA_STRING_ALLOC("value");
    if(_i > 0) {
        UA_DataSetReaderConfig rc = {0};
        rc.dataSetWriterId = 18;
        addTargetReader(&rc);
    }
    if(_i == 2)
        LIST_NEXT(reader, listEntry)->head.state = UA_PUBSUBSTATE_DISABLED;
    injectPacket(UA_STRING("{\"MessageType\":\"ua-data\",\"Messages\":["
                           "{\"Payload\":{\"value\":61}}]}"));
    assertTarget(true, _i == 0 ? 61 : 123, UA_STATUSCODE_GOOD);
} END_TEST

START_TEST(PartialJsonBatch) {
    readerGroup->config.encodingMimeType = UA_PUBSUB_ENCODING_JSON;
    reader->config.dataSetMetaData.fields[0].name = UA_STRING_ALLOC("value");
    reader->config.dataSetWriterId = _i == 1 ? 18 : 17;
    if(_i == 2) {
        UA_DataSetReaderConfig rc = {0};
        rc.dataSetWriterId = 18;
        rc.publisherId.idType = UA_PUBLISHERIDTYPE_UINT16;
        rc.publisherId.id.uint16 = 41;
        addTargetReader(&rc);
    }
    UA_ByteString packet = UA_STRING(
        "{\"MessageType\":\"ua-data\",\"Messages\":["
        "{\"Payload\":{\"value\":61},\"DataSetWriterId\":17},"
        "{\"Payload\":{\"value\":62},\"DataSetWriterId\":18}],\"PublisherId\":\"42\"}");
    if(_i == 3) {
        /* A selected message without a Payload delivers nothing. */
        UA_ByteString invalid = UA_STRING(
            "{\"MessageType\":\"ua-data\",\"Messages\":["
            "{\"DataSetWriterId\":17},{\"DataSetWriterId\":18,\"Payload\":{}}]}");
        packet = invalid;
    }
    injectPacket(packet);
    assertTarget(true, _i == 3 ? 123 : (_i == 1 ? 62 : 61), UA_STATUSCODE_GOOD);
} END_TEST

/* A wildcard reader selects every message, including those that do not fit
 * its fields. They must not affect the reader of another writer. */
START_TEST(InvalidJsonMessageKeepsBatch) {
    readerGroup->config.encodingMimeType = UA_PUBSUB_ENCODING_JSON;
    reader->config.dataSetMetaData.fields[0].name = UA_STRING_ALLOC("value");
    UA_DataSetReaderConfig rc = {0};
    UA_NodeId other = addTargetReader(&rc);
    UA_ByteString packets[2] = {
        UA_STRING_STATIC("{\"MessageType\":\"ua-data\",\"Messages\":["
            "{\"DataSetWriterId\":18,\"Payload\":{\"a\":1,\"b\":{\"c\":2}}},"
            "{\"DataSetWriterId\":17,\"Payload\":{\"value\":61}}]}"),
        UA_STRING_STATIC("{\"MessageType\":\"ua-data\",\"Messages\":["
            "{\"DataSetWriterId\":17,\"Payload\":{\"value\":61}},"
            "{\"DataSetWriterId\":18}]}")
    };
    injectPacket(packets[_i]);
    assertTarget(true, 61, UA_STATUSCODE_GOOD);
    assertNode(other, true, 61, UA_STATUSCODE_GOOD);
} END_TEST
#endif

int main(void) {
    Suite *suite = suite_create("PubSub round trips");
    TCase *tc = tcase_create("Round trips");
    tcase_add_checked_fixture(tc, setup, teardown);
    tcase_add_loop_test(tc, PartialRawBatch, 0, 5);
#ifdef UA_ENABLE_JSON_ENCODING
    tcase_add_loop_test(tc, OmittedJsonWriterId, 0, 3);
    tcase_add_loop_test(tc, PartialJsonBatch, 0, 4);
    tcase_add_loop_test(tc, InvalidJsonMessageKeepsBatch, 0, 2);
    tcase_add_loop_test(tc, InactiveReaderMetadata, 0, 6);
#else
    tcase_add_loop_test(tc, InactiveReaderMetadata, 0, 3);
#endif
    tcase_add_loop_test(tc, WriterGroupMetadata, 0, 4);
#ifdef UA_ENABLE_JSON_ENCODING
    tcase_add_loop_test(tc, JsonPublisherMetadata, 0, 2);
#endif
    tcase_add_loop_test(tc, OffsetPacketLimit, 0, 3);
    tcase_add_loop_test(tc, RawArraysReachSubscriberTargets, 0, 2);
    tcase_add_loop_test(tc, KeepAliveClockOrigin, 0, 3);
    tcase_add_loop_test(tc, TransportErrorRecovery, 0, 2);
    tcase_add_loop_test(tc, PublicationRoundTrip, 0, 3);
    tcase_add_loop_test(tc, QualityDeltaRoundTrip, 0, 3);
    tcase_add_loop_test(tc, MatchingWireOffsets, 0, 6);
#ifdef UA_ENABLE_JSON_ENCODING
    tcase_add_loop_test(tc, JsonSequenceRoundTrip, 0, 2);
    tcase_add_loop_test(tc, WildcardReversibleJson, 0, 2);
    tcase_add_loop_test(tc, WildcardWireDelivery, 0, 2);
#else
    tcase_add_test(tc, WildcardWireDelivery);
#endif
    tcase_add_loop_test(tc, WildcardMetadataPriority, 0, 2);
    tcase_add_loop_test(tc, PaddedBatchDelivery, 0, 3);
    tcase_add_loop_test(tc, FixedOffsetDelivery, 0, 12);
    tcase_add_loop_test(tc, FixedLayoutRoundTrip, 0, 3);
    tcase_add_test(tc, FixedOffsetActivation);
    tcase_add_test(tc, PayloadHeaderIgnoresOffset);
    suite_add_tcase(suite, tc);
    SRunner *runner = srunner_create(suite);
    srunner_set_fork_status(runner, CK_NOFORK);
    srunner_run_all(runner, CK_NORMAL);
    int failed = srunner_ntests_failed(runner);
    srunner_free(runner);
    return failed ? EXIT_FAILURE : EXIT_SUCCESS;
}
