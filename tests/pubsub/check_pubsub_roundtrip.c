/* This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/. */

#include "pubsub_publisher_fixture.h"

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
    ck_assert_uint_eq(UA_Server_DataSetReader_createTargetVariables(server, id, 1, &tv),
                      UA_STATUSCODE_GOOD);
    UA_DataSetReader *other = UA_DataSetReader_find(getPSM(server), id);
    other->head.state = readerGroup->head.state = UA_PUBSUBSTATE_OPERATIONAL;
    other->hasReceived = true;
    return tv.targetNodeId;
}

/* Change the source after capture so a missed write cannot pass unnoticed. */
static void
publishAndDeliver(UA_WriterGroup *wg) {
    PublishCapture c = capturePublishes(wg, 1);
    ck_assert_uint_eq(c.count, 1);
    UA_Int32 sentinel = 44;
    UA_Variant update;
    UA_Variant_setScalar(&update, &sentinel, &UA_TYPES[UA_TYPES_INT32]);
    ck_assert_uint_eq(UA_Server_writeValue(server, targetId, update), UA_STATUSCODE_GOOD);
    injectPacket(c.messages[0]);
    clearCapture(&c);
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
    tcase_add_loop_test(tc, RawArraysReachSubscriberTargets, 0, 2);
#ifdef UA_ENABLE_JSON_ENCODING
    tcase_add_loop_test(tc, WildcardReversibleJson, 0, 2);
    tcase_add_loop_test(tc, WildcardWireDelivery, 0, 2);
#else
    tcase_add_test(tc, WildcardWireDelivery);
#endif
    tcase_add_loop_test(tc, WildcardMetadataPriority, 0, 2);
    tcase_add_loop_test(tc, PaddedBatchDelivery, 0, 3);
    suite_add_tcase(suite, tc);
    SRunner *runner = srunner_create(suite);
    srunner_set_fork_status(runner, CK_NOFORK);
    srunner_run_all(runner, CK_NORMAL);
    int failed = srunner_ntests_failed(runner);
    srunner_free(runner);
    return failed ? EXIT_FAILURE : EXIT_SUCCESS;
}
