/* This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/. */

#include "pubsub_publisher_fixture.h"

static unsigned promotedReads;

static void
countPromotedRead(UA_Server *s, const UA_NodeId *sessionId, void *sessionContext,
                  const UA_NodeId *nodeId, void *nodeContext,
                  const UA_NumericRange *range, const UA_DataValue *value) {
    promotedReads++;
    /* On the shared key frame source each read yields a different value. */
    if(UA_NodeId_equal(nodeId, &targetId)) {
        UA_Int32 next = (UA_Int32)promotedReads;
        UA_Variant update;
        UA_Variant_setScalar(&update, &next, &UA_TYPES[UA_TYPES_INT32]);
        ck_assert_uint_eq(UA_Server_writeValue(s, *nodeId, update), UA_STATUSCODE_GOOD);
    }
}

static void
observePromotedReads(UA_NodeId source) {
    UA_ValueSourceNotifications n = {countPromotedRead, NULL};
    ck_assert_uint_eq(UA_Server_setVariableNode_internalValueSource(server, source, NULL, &n),
                      UA_STATUSCODE_GOOD);
    promotedReads = 0;
}

START_TEST(PromotedKeyFrameSample) {
    server->config.pubSubConfig.enableDeltaFrames = false;
    UA_WriterGroup *wg = createPublisherWithIds(2, 0, _i ? 17 : 0);
    promoteFirstField(wg);
    observePromotedReads(targetId);

    PublishCapture capture = capturePublishes(wg, 1);
    ck_assert_uint_eq(capture.count, 2);
    ck_assert_uint_eq(promotedReads, 2);
    for(size_t i = 0; i < capture.count; i++) {
        UA_NetworkMessage nm = {0};
        ck_assert_uint_eq(UA_NetworkMessage_decodeBinary(&capture.messages[i], &nm, NULL, NULL),
                          UA_STATUSCODE_GOOD);
        ck_assert_uint_eq(nm.promotedFieldsSize, 1);
        ck_assert_uint_eq(nm.messageCount, 1);
        const UA_DataSetMessage *dsm = nm.payload.dataSetMessages;
        ck_assert_uint_eq(dsm->header.dataSetMessageType, UA_DATASETMESSAGE_DATAKEYFRAME);
        ck_assert_uint_eq(dsm->fieldCount, 1);
        ck_assert(UA_Variant_hasScalarType(&nm.promotedFields[0], &UA_TYPES[UA_TYPES_INT32]));
        ck_assert_int_eq(*(UA_Int32*)nm.promotedFields[0].data, (UA_Int32)i + 1);
        ck_assert(UA_Variant_equal(&nm.promotedFields[0], &dsm->data.keyFrameFields[0].value));
        UA_NetworkMessage_clear(&nm);
    }
    clearCapture(&capture);
} END_TEST

START_TEST(PromotedDeltaSample) {
    server->config.pubSubConfig.enableDeltaFrames = true;
    UA_WriterGroup *wg = createPublisher(1, 0);
    UA_DataSetWriter *dsw = LIST_FIRST(&wg->writers);
    dsw->config.keyFrameCount = 10;

    /* Only the second field is promoted. Its position in a delta can differ
     * from its DataSet index, or it can be absent altogether. */
    UA_NodeId source = addPromotedField(dsw);
    enablePromotedFields(wg);
    observePromotedReads(source);

    /* A metadata change resets the delta counter. Publish the initial key
     * frames before changing just one field or letting the keep-alive expire. */
    PublishCapture capture = capturePublishes(wg, 2);
    clearCapture(&capture);
    ck_assert_uint_eq(promotedReads, 2);
    if(_i == 2) {
        wg->config.keepAliveTime = 100;
        UA_fakeSleep(101);
    } else {
        UA_Int32 changed = 77;
        UA_Variant update;
        UA_Variant_setScalar(&update, &changed, &UA_TYPES[UA_TYPES_INT32]);
        ck_assert_uint_eq(UA_Server_writeValue(server, _i ? source : targetId, update),
                          UA_STATUSCODE_GOOD);
    }

    capture = capturePublishes(wg, 1);
    ck_assert_uint_eq(promotedReads, 3);
    ck_assert_uint_eq(capture.count, 1);
    UA_NetworkMessage nm = {0};
    ck_assert_uint_eq(UA_NetworkMessage_decodeBinary(&capture.messages[0], &nm, NULL, NULL),
                      UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(nm.messageCount, 1);
    ck_assert_uint_eq(nm.promotedFieldsSize, 1);
    ck_assert(UA_Variant_hasScalarType(&nm.promotedFields[0], &UA_TYPES[UA_TYPES_INT32]));
    ck_assert_int_eq(*(UA_Int32*)nm.promotedFields[0].data, _i == 1 ? 77 : 42);
    const UA_DataSetMessage *dsm = nm.payload.dataSetMessages;
    if(_i == 2) {
        ck_assert_uint_eq(dsm->header.dataSetMessageType, UA_DATASETMESSAGE_KEEPALIVE);
    } else {
        ck_assert_uint_eq(dsm->header.dataSetMessageType, UA_DATASETMESSAGE_DATADELTAFRAME);
        ck_assert_uint_eq(dsm->fieldCount, 1);
        ck_assert_uint_eq(dsm->data.deltaFrameFields[0].index, _i);
    }
    UA_NetworkMessage_clear(&nm);
    clearCapture(&capture);
} END_TEST

START_TEST(UpdateWriterOrder) {
    UA_WriterGroup *wg = createPublisher(2, 0);
    UA_UadpWriterGroupMessageDataType *settings = uadpSettings(wg);
    settings->dataSetOrdering = UA_DATASETORDERINGTYPE_ASCENDINGWRITERID;
    wg->config.maxEncapsulatedDataSetMessageCount = 2;

    UA_NodeId id = LIST_FIRST(&wg->writers)->head.identifier;
    ck_assert_uint_eq(UA_Server_disableDataSetWriter(server, id), UA_STATUSCODE_GOOD);
    UA_DataSetWriterConfig config;
    ck_assert_uint_eq(UA_Server_getDataSetWriterConfig(server, id, &config), UA_STATUSCODE_GOOD);
    config.dataSetWriterId = _i == 0 ? 18 : 19;
    if(_i == 1) {
        UA_UadpDataSetWriterMessageDataType *ms =
            (UA_UadpDataSetWriterMessageDataType*)config.messageSettings.content.decoded.data;
        ms->dataSetOffset = 1;
    }
    const UA_StatusCode expected[] = {UA_STATUSCODE_BADCONFIGURATIONERROR,
                                      UA_STATUSCODE_BADNOTSUPPORTED, UA_STATUSCODE_GOOD};
    ck_assert_uint_eq(UA_Server_updateDataSetWriterConfig(server, id, &config), expected[_i]);
    UA_DataSetWriterConfig_clear(&config);
    ck_assert_uint_eq(UA_Server_enableDataSetWriter(server, id), UA_STATUSCODE_GOOD);

    /* A rejected update must leave the previous writer usable and in order. */
    PublishCapture c = capturePublishes(wg, 1);
    ck_assert_uint_eq(c.count, 1);
    UA_NetworkMessage nm = {0};
    ck_assert_uint_eq(UA_NetworkMessage_decodeBinary(&c.messages[0], &nm, NULL, NULL),
                      UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(nm.messageCount, 2);
    ck_assert_uint_eq(nm.dataSetWriterIds[0], _i == 2 ? 18 : 17);
    ck_assert_uint_eq(nm.dataSetWriterIds[1], _i == 2 ? 19 : 18);
    UA_NetworkMessage_clear(&nm);
    UA_PubSubOffsetTable ot;
    ck_assert_uint_eq(UA_Server_computeWriterGroupOffsetTable(server, wg->head.identifier, &ot),
                      UA_STATUSCODE_GOOD);
    ck_assert(UA_ByteString_equal(&ot.networkMessage, &c.messages[0]));
    UA_PubSubOffsetTable_clear(&ot);
    clearCapture(&c);
} END_TEST

START_TEST(UnassignedWriterSizes) {
    UA_WriterGroup *wg = createPublisherWithIds(2, 32, 0);
    UA_DataSetWriter *second = LIST_NEXT(LIST_FIRST(&wg->writers), listEntry);
    UA_UadpDataSetWriterMessageDataType *settings = (UA_UadpDataSetWriterMessageDataType*)
        second->config.messageSettings.content.decoded.data;
    settings->configuredSize = 48;
    wg->config.maxEncapsulatedDataSetMessageCount = _i ? 2 : 1;

    PublishCapture capture = capturePublishes(wg, 1);
    if(_i) {
        ck_assert_uint_eq(capture.count, 1);
        /* Nine bytes of headers followed by two UInt16 payload sizes. */
        const UA_ByteString *msg = &capture.messages[0];
        ck_assert_uint_eq(msg->length, 13 + 32 + 48);
        ck_assert_uint_eq(msg->data[9], 32);
        ck_assert_uint_eq(msg->data[11], 48);
    } else {
        ck_assert_uint_eq(capture.count, 2);
        ck_assert_uint_eq(capture.messages[1].length, capture.messages[0].length + 16);
    }
    clearCapture(&capture);
} END_TEST

/* The DataSetMessage counter rolls over at the width of the message encoding:
 * UInt16 for UADP and UInt32 for JSON (Part 14, 7.2.3). */
START_TEST(WriterSequenceRollover) {
    UA_Boolean json = (_i % 2) != 0;
    UA_Boolean last = _i >= 2;
    UA_UadpDataSetWriterMessageDataType uadpSettings;
    UA_UadpDataSetWriterMessageDataType_init(&uadpSettings);
    uadpSettings.dataSetMessageContentMask = UA_UADPDATASETMESSAGECONTENTMASK_SEQUENCENUMBER;
    UA_JsonDataSetWriterMessageDataType jsonSettings;
    UA_JsonDataSetWriterMessageDataType_init(&jsonSettings);
    jsonSettings.dataSetMessageContentMask = UA_JSONDATASETMESSAGECONTENTMASK_SEQUENCENUMBER;
    UA_DataSetWriter dsw;
    memset(&dsw, 0, sizeof(dsw));
    if(json)
        UA_ExtensionObject_setValue(&dsw.config.messageSettings, &jsonSettings,
                                    &UA_TYPES[UA_TYPES_JSONDATASETWRITERMESSAGEDATATYPE]);
    else
        UA_ExtensionObject_setValue(&dsw.config.messageSettings, &uadpSettings,
                                    &UA_TYPES[UA_TYPES_UADPDATASETWRITERMESSAGEDATATYPE]);

    /* A subscriber has to accept the messages before and after the rollover */
    if(json)
        readerGroup->config.encodingMimeType = UA_PUBSUB_ENCODING_JSON;
    UA_UInt32 number = last ? UA_UINT32_MAX - 1 : UA_UINT16_MAX - 1;
    dsw.actualDataSetMessageSequenceCount = number;
    for(UA_Int32 i = 0; i < 4; i++, number++) {
        UA_DataSetMessage dsm;
        lockServer(server);
        UA_StatusCode res = UA_DataSetWriter_generateDataSetMessage(getPSM(server), &dsw, &dsm);
        unlockServer(server);
        ck_assert_uint_eq(res, UA_STATUSCODE_GOOD);
        ck_assert(dsm.header.dataSetMessageSequenceNrEnabled);
        ck_assert_uint_eq(dsm.header.dataSetMessageSequenceNr, json ? number : (UA_UInt16)number);
        ck_assert(processSequence(dsm.header.dataSetMessageSequenceNr, i, false, 17, 1, false));
        assertTarget(true, i, UA_STATUSCODE_GOOD);
    }
} END_TEST

static UA_NodeId sampledWriter;
static UA_NodeId sampledField;
static size_t sourceReads;

static UA_StatusCode
removeSampledField(UA_Server *s, const UA_NodeId *sessionId, void *sessionContext,
                   const UA_NodeId *nodeId, void *nodeContext, UA_Boolean sourceTimeStamp,
                   const UA_NumericRange *range, UA_DataValue *value) {
    sourceReads++;
    ck_assert_uint_eq(UA_Server_disableDataSetWriter(s, sampledWriter), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(UA_Server_removeDataSetField(s, sampledField).result,
                      UA_STATUSCODE_BADCONFIGURATIONERROR);
    value->hasStatus = true;
    value->status = UA_STATUSCODE_BADNOCOMMUNICATION;
    return UA_STATUSCODE_GOOD;
}

/* The substitute value is used after the read. Disabling the writer in the
 * read callback must not release the field to the application. */
START_TEST(SampledFieldCannotBeRemoved) {
    UA_WriterGroup *wg = createPublisher(1, 0);
    UA_DataSetWriter *dsw = LIST_FIRST(&wg->writers);
    UA_PublishedDataSet *pds = dsw->connectedDataSet;
    UA_DataSetField *field = TAILQ_FIRST(&pds->fields);
    sampledWriter = dsw->head.identifier;
    sampledField = field->identifier;
    UA_Int32 substitute = 7;
    ck_assert_uint_eq(UA_Variant_setScalarCopy(
        &field->config.field.variable.publishParameters.substituteValue,
        &substitute, &UA_TYPES[UA_TYPES_INT32]), UA_STATUSCODE_GOOD);

    /* The fixture sets the state directly. Take the regular transition. */
    dsw->head.state = UA_PUBSUBSTATE_DISABLED;
    ck_assert_uint_eq(UA_Server_enableDataSetWriter(server, sampledWriter), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(pds->configurationFreezeCounter, 1);

    UA_CallbackValueSource source = {removeSampledField, NULL};
    ck_assert_uint_eq(UA_Server_setVariableNode_callbackValueSource(server, targetId, source),
                      UA_STATUSCODE_GOOD);
    sourceReads = 0;
    PublishCapture capture = capturePublishes(wg, 1);
    clearCapture(&capture);
    ck_assert_uint_eq(sourceReads, 1);

    /* The hold ends with the sample. */
    ck_assert_uint_eq(pds->configurationFreezeCounter, 0);
    ck_assert_uint_eq(UA_Server_removeDataSetField(server, sampledField).result,
                      UA_STATUSCODE_GOOD);
} END_TEST

START_TEST(PublishBaseTimeControlsSchedule) {
    /* Missing/wrongly typed properties retain the default policy. Both past
     * and future basetimes align publications to the configured phase. */
    UA_Boolean aligned = (_i == 1 || _i == 3);
    UA_WriterGroup *wg = createPublisher(1, 0);
    UA_EventLoop *el = UA_Server_getConfig(server)->eventLoop;
    UA_DateTime now = el->dateTime_nowMonotonic(el);
    const UA_DateTime baseTime = now + (_i == 3 ? -75 : 25) * UA_DATETIME_MSEC;
    wg->head.state = UA_PUBSUBSTATE_DISABLED;
    UA_WriterGroupConfig config;
    ck_assert_uint_eq(UA_Server_getWriterGroupConfig(server, wg->head.identifier, &config),
                      UA_STATUSCODE_GOOD);
    config.publishingInterval = 100;
    if(_i != 0) {
        const UA_DataType *type = &UA_TYPES[_i == 2 ? UA_TYPES_INT64 : UA_TYPES_DATETIME];
        ck_assert_uint_eq(UA_KeyValueMap_setScalar(&config.groupProperties,
            UA_QUALIFIEDNAME(0, "__publish-basetime"), &baseTime, type), UA_STATUSCODE_GOOD);
    }
    ck_assert_uint_eq(UA_Server_updateWriterGroupConfig(server, wg->head.identifier, &config),
                      UA_STATUSCODE_GOOD);
    UA_WriterGroupConfig_clear(&config);
    wg->head.state = UA_PUBSUBSTATE_OPERATIONAL;

    PublishCapture capture;
    memset(&capture, 0, sizeof(capture));
    UA_PubSubConnection *connection = wg->linkedConnection;
    UA_ConnectionManager *originalCm = connection->cm;
    uintptr_t originalChannel = connection->sendChannel;
    UA_ConnectionManager *cm = TestConnectionManager_new("udp", NULL);
    ck_assert_ptr_nonnull(cm);
    uintptr_t channel;
    ck_assert_uint_eq(TestConnectionManager_createConnection(cm, NULL, NULL,
        connectionCallback, &channel), UA_STATUSCODE_GOOD);
    TestConnectionManager_setContext(cm, &capture);
    cm->sendWithConnection = captureMessage;
    connection->cm = cm;
    connection->sendChannel = channel;
    if(el->state != UA_EVENTLOOPSTATE_STARTED)
        ck_assert_uint_eq(el->start(el), UA_STATUSCODE_GOOD);

    lockServer(server);
    ck_assert_uint_eq(UA_WriterGroup_addPublishCallback(getPSM(server), wg), UA_STATUSCODE_GOOD);
    UA_UInt64 timerId = wg->publishCallbackId;
    ck_assert_uint_ne(timerId, 0);
    /* Registering twice must not create duplicate publications. */
    ck_assert_uint_eq(UA_WriterGroup_addPublishCallback(getPSM(server), wg), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(wg->publishCallbackId, timerId);
    unlockServer(server);

    UA_UInt32 firstDelay = aligned ? 25 : 100;
    UA_fakeSleep(firstDelay - 1);
    ck_assert_uint_eq(el->run(el, 0), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(capture.count, 0);
    UA_fakeSleep(1);
    ck_assert_uint_eq(el->run(el, 0), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(capture.count, 1);

    /* Miss two cycles: basetime resumes at the original phase, while the
     * default policy waits a full interval from the delayed execution. */
    UA_fakeSleep(260);
    ck_assert_uint_eq(el->run(el, 0), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(capture.count, 2);
    UA_UInt32 nextDelay = aligned ? 40 : 100;
    UA_fakeSleep(nextDelay - 1);
    ck_assert_uint_eq(el->run(el, 0), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(capture.count, 2);
    UA_fakeSleep(1);
    ck_assert_uint_eq(el->run(el, 0), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(capture.count, 3);

    lockServer(server);
    UA_WriterGroup_removePublishCallback(getPSM(server), wg);
    ck_assert_uint_eq(wg->publishCallbackId, 0);
    unlockServer(server);
    UA_fakeSleep(130);
    ck_assert_uint_eq(el->run(el, 0), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(capture.count, 3);

    /* Restarting uses the original basetime, not the time of registration. */
    lockServer(server);
    ck_assert_uint_eq(UA_WriterGroup_addPublishCallback(getPSM(server), wg), UA_STATUSCODE_GOOD);
    unlockServer(server);
    UA_fakeSleep(aligned ? 69 : 99);
    ck_assert_uint_eq(el->run(el, 0), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(capture.count, 3);
    UA_fakeSleep(1);
    ck_assert_uint_eq(el->run(el, 0), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(capture.count, 4);
    lockServer(server);
    UA_WriterGroup_removePublishCallback(getPSM(server), wg);
    unlockServer(server);
    connection->cm = originalCm;
    connection->sendChannel = originalChannel;
    cm->eventSource.free(&cm->eventSource);
    clearCapture(&capture);
} END_TEST

START_TEST(NetworkMessageNumbersRestartEachCycle) {
    UA_WriterGroup *wg = createPublisher(3, 0);
    PublishCapture capture = capturePublishes(wg, 2);
    ck_assert_uint_eq(capture.count, 6);
    for(size_t i = 0; i < capture.count; i++) {
        UA_NetworkMessage nm;
        memset(&nm, 0, sizeof(nm));
        ck_assert_uint_eq(UA_NetworkMessage_decodeBinary(&capture.messages[i], &nm, NULL, NULL),
                          UA_STATUSCODE_GOOD);
        ck_assert(nm.groupHeader.networkMessageNumberEnabled);
        ck_assert_uint_eq(nm.groupHeader.networkMessageNumber, i % 3 + 1);
        UA_NetworkMessage_clear(&nm);
    }
    clearCapture(&capture);
} END_TEST

START_TEST(ConfiguredSizeReachesRuntimeEncoder) {
    UA_UInt16 size = _i == 0 ? 32 : 1;
    UA_WriterGroup *wg = createPublisher(2, size);
    wg->config.maxEncapsulatedDataSetMessageCount = 2;
    PublishCapture capture = capturePublishes(wg, 1);
    ck_assert_uint_eq(capture.count, 1);
    const UA_ByteString *buf = &capture.messages[0];
    /* UADP flags, GroupFlags/NetworkMessageNumber, payload count/writer ids,
     * then two UInt16 DataSetMessage sizes. */
    size_t sizesOffset = 9;
    ck_assert_uint_gt(buf->length, sizesOffset + 4);
    UA_UInt16 firstSize = (UA_UInt16)(buf->data[sizesOffset] | buf->data[sizesOffset + 1] << 8);
    UA_UInt16 secondSize = (UA_UInt16)(buf->data[sizesOffset + 2] | buf->data[sizesOffset + 3] << 8);
    ck_assert_uint_eq(firstSize, size); /* Fixed, even if the message does not fit */
    ck_assert_uint_eq(secondSize, firstSize);
    size_t payload = sizesOffset + 4;
    ck_assert_uint_eq(buf->length, payload + 2 * (size_t)size);
    ck_assert_int_eq((buf->data[payload] & 1) != 0, _i == 0);
    ck_assert_int_eq((buf->data[payload + firstSize] & 1) != 0, _i == 0);
    if(_i == 0) {
        for(size_t i = 8; i < 32; i++) {
            ck_assert_uint_eq(buf->data[payload + i], 0);
            ck_assert_uint_eq(buf->data[payload + 32 + i], 0);
        }
    }
    clearCapture(&capture);
} END_TEST

START_TEST(UnsupportedFixedPlacementIsRejected) {
    UA_WriterGroup *wg = createPublisher(1, 0);
    wg->head.state = UA_PUBSUBSTATE_DISABLED;
    UA_DataSetWriter *existing = LIST_FIRST(&wg->writers);
    UA_UadpDataSetWriterMessageDataType ms;
    UA_UadpDataSetWriterMessageDataType_init(&ms);
    if(_i == 0) ms.networkMessageNumber = 2;
    else ms.dataSetOffset = 40;
    UA_DataSetWriterConfig dc;
    memset(&dc, 0, sizeof(dc));
    dc.name = UA_STRING("fixed");
    dc.dataSetWriterId = 42;
    UA_ExtensionObject_setValue(&dc.messageSettings, &ms,
                               &UA_TYPES[UA_TYPES_UADPDATASETWRITERMESSAGEDATATYPE]);
    ck_assert_uint_eq(UA_Server_addDataSetWriter(server, wg->head.identifier,
        existing->connectedDataSet->head.identifier, &dc, NULL), UA_STATUSCODE_BADNOTSUPPORTED);
} END_TEST

START_TEST(ConfiguredSizePadsEmptyMessages) {
    UA_DataSetMessage dsm;
    memset(&dsm, 0, sizeof(dsm));
    dsm.header.dataSetMessageValid = true;
    if(_i % 3 == 1) dsm.header.fieldEncoding = UA_FIELDENCODING_RAWDATA;
    if(_i % 3 == 2) dsm.header.dataSetMessageType = UA_DATASETMESSAGE_KEEPALIVE;
    UA_DataSetMessage_EncodingMetaData emd;
    memset(&emd, 0, sizeof(emd));
    emd.dataSetWriterId = 17;
    emd.configuredSize = _i < 3 ? 32 : 0;
    UA_NetworkMessage_EncodingOptions eo;
    memset(&eo, 0, sizeof(eo));
    eo.metaDataSize = 1;
    eo.metaData = &emd;
    UA_NetworkMessage nm;
    memset(&nm, 0, sizeof(nm));
    nm.version = 1;
    nm.payloadHeaderEnabled = true;
    nm.messageCount = 1;
    nm.dataSetWriterIds[0] = 17;
    nm.payload.dataSetMessages = &dsm;
    size_t payloadSize = _i < 3 ? 32 : (_i % 3 == 0 ? 3 : (_i % 3 == 1 ? 1 : 2));
    ck_assert_uint_eq(UA_NetworkMessage_calcSizeBinary(&nm, &eo), 4 + payloadSize);
    UA_ByteString buf = UA_BYTESTRING_NULL;
    ck_assert_uint_eq(UA_NetworkMessage_encodeBinary(&nm, &buf, &eo), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(buf.length, 4 + payloadSize);
    if(_i < 3) {
        for(size_t i = 7; i < buf.length; i++)
            ck_assert_uint_eq(buf.data[i], 0);
    }
    UA_ByteString_clear(&buf);
} END_TEST

#ifdef UA_ENABLE_JSON_ENCODING
START_TEST(JsonNetworkContentMaskControlsOutput) {
    UA_WriterGroup *wg = createPublisher(2, 0);
    UA_UInt32 mask = jsonHeaders;
    if(_i & 1) mask |= UA_JSONNETWORKMESSAGECONTENTMASK_PUBLISHERID;
    if(_i & 2) mask |= UA_JSONNETWORKMESSAGECONTENTMASK_DATASETCLASSID;
    if(_i & 4) mask |= UA_JSONNETWORKMESSAGECONTENTMASK_SINGLEDATASETMESSAGE;
    configureJsonPublisher(wg, mask);
    UA_Guid classId = {0x12345678, 0x1234, 0x5678, {1, 2, 3, 4, 5, 6, 7, 8}};
    LIST_FIRST(&wg->writers)->connectedDataSet->dataSetMetaData.dataSetClassId = classId;
    PublishCapture capture = capturePublishes(wg, 1);
    ck_assert_uint_eq(capture.count, (_i & 4) ? 2 : 1);
    for(size_t i = 0; i < capture.count; i++) {
        char json[4096];
        ck_assert_uint_lt(capture.messages[i].length, sizeof(json));
        memcpy(json, capture.messages[i].data, capture.messages[i].length);
        json[capture.messages[i].length] = 0;
        ck_assert_int_eq(strstr(json, "\"PublisherId\":") != NULL, (_i & 1) != 0);
        ck_assert_int_eq(strstr(json, "\"DataSetClassId\":") != NULL, (_i & 2) != 0);
        if(_i & 2)
            ck_assert_ptr_nonnull(strstr(json, "12345678-1234-5678-0102-030405060708"));
        ck_assert_ptr_nonnull(strstr(json, (_i & 4) ? "\"Messages\":{" : "\"Messages\":[{"));
        ck_assert_ptr_nonnull(strstr(json, "\"DataSetWriterId\":"));
        ck_assert_ptr_nonnull(strstr(json, "ua-keyframe"));
        ck_assert_ptr_nonnull(strstr(json, "\"value\":"));
        ck_assert_ptr_null(strstr(json, "\"SequenceNumber\":"));
        ck_assert_ptr_null(strstr(json, "\"Timestamp\":"));
        UA_NetworkMessage decoded;
        memset(&decoded, 0, sizeof(decoded));
        ck_assert_uint_eq(UA_NetworkMessage_decodeJson(&capture.messages[i], &decoded, NULL, NULL),
                          UA_STATUSCODE_GOOD);
        ck_assert_uint_eq(decoded.messageCount, (_i & 4) ? 1 : 2);
        ck_assert_int_eq(decoded.jsonSingleDataSetMessage, (_i & 4) != 0);
        ck_assert_uint_eq(decoded.payload.dataSetMessages[0].fieldCount, 1);
        ck_assert_int_eq(*(UA_Int32*)decoded.payload.dataSetMessages[0].data.keyFrameFields[0].value.data, 123);
        UA_NetworkMessage_clear(&decoded);
    }
    clearCapture(&capture);
} END_TEST

START_TEST(JsonClassIdsControlBatching) {
    UA_WriterGroup *wg = createPublisher(2, 0);
    UA_PublishedDataSetConfig pc;
    memset(&pc, 0, sizeof(pc));
    pc.name = UA_STRING("other source");
    UA_NodeId otherId;
    ck_assert_uint_eq(UA_Server_addPublishedDataSet(server, &pc, &otherId).addResult, UA_STATUSCODE_GOOD);
    UA_DataSetFieldConfig fc;
    memset(&fc, 0, sizeof(fc));
    fc.field.variable.fieldNameAlias = UA_STRING("value");
    fc.field.variable.publishParameters.publishedVariable = targetId;
    fc.field.variable.publishParameters.attributeId = UA_ATTRIBUTEID_VALUE;
    ck_assert_uint_eq(UA_Server_addDataSetField(server, otherId, &fc, NULL).result, UA_STATUSCODE_GOOD);
    UA_PublishedDataSet *otherPds = UA_PublishedDataSet_find(getPSM(server), otherId);
    otherPds->dataSetMetaData.dataSetClassId.data1 = 1234;
    wg->head.state = UA_PUBSUBSTATE_DISABLED;
    UA_DataSetWriterConfig dc;
    memset(&dc, 0, sizeof(dc));
    dc.name = UA_STRING("other class");
    dc.dataSetWriterId = 42;
    ck_assert_uint_eq(UA_Server_addDataSetWriter(server, wg->head.identifier,
        otherPds->head.identifier, &dc, NULL), UA_STATUSCODE_GOOD);
    configureJsonPublisher(wg, jsonHeaders | (_i ? UA_JSONNETWORKMESSAGECONTENTMASK_DATASETCLASSID : 0));
    PublishCapture capture = capturePublishes(wg, 1);
    ck_assert_uint_eq(capture.count, _i ? 2 : 1);
    for(size_t i = 0; i < capture.count; i++) {
        UA_NetworkMessage nm;
        memset(&nm, 0, sizeof(nm));
        ck_assert_uint_eq(UA_NetworkMessage_decodeJson(&capture.messages[i], &nm, NULL, NULL),
                          UA_STATUSCODE_GOOD);
        ck_assert_uint_eq(nm.messageCount, _i ? (i == 0 ? 2 : 1) : 3);
        ck_assert_int_eq(nm.dataSetClassIdEnabled, _i != 0);
        if(_i)
            ck_assert_uint_eq(nm.dataSetClassId.data1, i == 0 ? 0 : 1234);
        UA_NetworkMessage_clear(&nm);
    }
    clearCapture(&capture);
} END_TEST

START_TEST(UnsupportedJsonLayoutsAreRejected) {
    UA_JsonWriterGroupMessageDataType ms;
    UA_JsonWriterGroupMessageDataType_init(&ms);
    UA_UInt32 masks[] = {0, UA_JSONNETWORKMESSAGECONTENTMASK_NETWORKMESSAGEHEADER,
        UA_JSONNETWORKMESSAGECONTENTMASK_DATASETMESSAGEHEADER,
        jsonHeaders | UA_JSONNETWORKMESSAGECONTENTMASK_REPLYTO, jsonHeaders | 0x40};
    ms.networkMessageContentMask = (UA_JsonNetworkMessageContentMask)masks[_i];
    UA_WriterGroupConfig wc;
    memset(&wc, 0, sizeof(wc));
    wc.name = UA_STRING("unsupported json layout");
    wc.encodingMimeType = UA_PUBSUB_ENCODING_JSON;
    UA_ExtensionObject_setValue(&wc.messageSettings, &ms,
                               &UA_TYPES[UA_TYPES_JSONWRITERGROUPMESSAGEDATATYPE]);
    ck_assert_uint_eq(UA_Server_addWriterGroup(server, readerGroup->linkedConnection->head.identifier,
                                              &wc, NULL), UA_STATUSCODE_BADNOTSUPPORTED);
    UA_WriterGroup *wg = createPublisher(1, 0);
    wg->head.state = UA_PUBSUBSTATE_DISABLED;
    ck_assert_uint_eq(UA_Server_updateWriterGroupConfig(server, wg->head.identifier, &wc),
                      UA_STATUSCODE_BADNOTSUPPORTED);
    ck_assert_uint_eq(wg->config.encodingMimeType, UA_PUBSUB_ENCODING_UADP);
} END_TEST

START_TEST(UnsupportedJsonDataSetHeadersAreRejected) {
    UA_WriterGroup *wg = createPublisher(1, 0);
    configureJsonPublisher(wg, jsonHeaders);
    wg->head.state = UA_PUBSUBSTATE_DISABLED;
    UA_JsonDataSetWriterMessageDataType ms;
    UA_JsonDataSetWriterMessageDataType_init(&ms);
    UA_UInt32 required = UA_JSONDATASETMESSAGECONTENTMASK_DATASETWRITERID |
        UA_JSONDATASETMESSAGECONTENTMASK_MESSAGETYPE;
    UA_UInt32 masks[] = {0, UA_JSONDATASETMESSAGECONTENTMASK_DATASETWRITERID,
        UA_JSONDATASETMESSAGECONTENTMASK_MESSAGETYPE,
        required | UA_JSONDATASETMESSAGECONTENTMASK_DATASETWRITERNAME, required | 0x100};
    ms.dataSetMessageContentMask = (UA_JsonDataSetMessageContentMask)masks[_i];
    UA_DataSetWriterConfig dc;
    memset(&dc, 0, sizeof(dc));
    dc.name = UA_STRING("json writer");
    dc.dataSetWriterId = 42;
    UA_ExtensionObject_setValue(&dc.messageSettings, &ms,
                               &UA_TYPES[UA_TYPES_JSONDATASETWRITERMESSAGEDATATYPE]);
    ck_assert_uint_eq(UA_Server_addDataSetWriter(server, wg->head.identifier,
        LIST_FIRST(&wg->writers)->connectedDataSet->head.identifier, &dc, NULL),
        UA_STATUSCODE_BADNOTSUPPORTED);
    ms.dataSetMessageContentMask = (UA_JsonDataSetMessageContentMask)required;
    ck_assert_uint_eq(UA_Server_addDataSetWriter(server, wg->head.identifier,
        LIST_FIRST(&wg->writers)->connectedDataSet->head.identifier, &dc, NULL), UA_STATUSCODE_GOOD);
    /* Bit 7 is ReversibleFieldEncoding in the bundled schema and FieldEncoding1
     * in newer schemas. Both names must remain accepted. */
    ms.dataSetMessageContentMask = (UA_JsonDataSetMessageContentMask)(required | 0x80);
    dc.dataSetWriterId++;
    ck_assert_uint_eq(UA_Server_addDataSetWriter(server, wg->head.identifier,
        LIST_FIRST(&wg->writers)->connectedDataSet->head.identifier, &dc, NULL), UA_STATUSCODE_GOOD);
} END_TEST
#endif

int main(void) {
    Suite *suite = suite_create("PubSub writer runtime");
    TCase *tc = tcase_create("Writer");
    tcase_add_checked_fixture(tc, setup, teardown);
    tcase_add_test(tc, SampledFieldCannotBeRemoved);
    tcase_add_loop_test(tc, PromotedKeyFrameSample, 0, 2);
    tcase_add_loop_test(tc, PromotedDeltaSample, 0, 3);
    tcase_add_loop_test(tc, UpdateWriterOrder, 0, 3);
    tcase_add_loop_test(tc, UnassignedWriterSizes, 0, 2);
    tcase_add_loop_test(tc, WriterSequenceRollover, 0, 4);
    tcase_add_loop_test(tc, PublishBaseTimeControlsSchedule, 0, 4);
    tcase_add_test(tc, NetworkMessageNumbersRestartEachCycle);
    tcase_add_loop_test(tc, ConfiguredSizeReachesRuntimeEncoder, 0, 2);
    tcase_add_loop_test(tc, UnsupportedFixedPlacementIsRejected, 0, 2);
    tcase_add_loop_test(tc, ConfiguredSizePadsEmptyMessages, 0, 6);
#ifdef UA_ENABLE_JSON_ENCODING
    tcase_add_loop_test(tc, JsonNetworkContentMaskControlsOutput, 0, 8);
    tcase_add_loop_test(tc, JsonClassIdsControlBatching, 0, 2);
    tcase_add_loop_test(tc, UnsupportedJsonLayoutsAreRejected, 0, 5);
    tcase_add_loop_test(tc, UnsupportedJsonDataSetHeadersAreRejected, 0, 5);
#endif
    suite_add_tcase(suite, tc);
    SRunner *runner = srunner_create(suite);
    srunner_set_fork_status(runner, CK_NOFORK);
    srunner_run_all(runner, CK_NORMAL);
    int failed = srunner_ntests_failed(runner);
    srunner_free(runner);
    return failed ? EXIT_FAILURE : EXIT_SUCCESS;
}
