/* This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/. */

#include "pubsub_publisher_fixture.h"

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

int main(void) {
    Suite *suite = suite_create("PubSub round trips");
    TCase *tc = tcase_create("Round trips");
    tcase_add_checked_fixture(tc, setup, teardown);
    tcase_add_loop_test(tc, RawArraysReachSubscriberTargets, 0, 2);
    suite_add_tcase(suite, tc);
    SRunner *runner = srunner_create(suite);
    srunner_set_fork_status(runner, CK_NOFORK);
    srunner_run_all(runner, CK_NORMAL);
    int failed = srunner_ntests_failed(runner);
    srunner_free(runner);
    return failed ? EXIT_FAILURE : EXIT_SUCCESS;
}
