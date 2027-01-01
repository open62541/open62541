/* This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/.
 *
 * Copyright (c) 2017 - 2018 Fraunhofer IOSB (Author: Andreas Ebner)
 */

#include <open62541/server_config_default.h>
#include <open62541/server_pubsub.h>
#include <open62541/types.h>

#include "ua_pubsub_internal.h"
#include "test_helpers.h"
#include "pubsub_test_helpers.h"

#include <check.h>
#include <stdlib.h>

#if defined(__unix__) || defined(__APPLE__)
# include <pthread.h>
#endif

static UA_Server *server = NULL;
static UA_NodeId connection1, writerGroup1, publishedDataSet1, dataSetWriter1;

#if defined(__unix__) || defined(__APPLE__)
typedef struct {
    UA_Server *server;
    UA_WriterGroup *writerGroup;
} PublishContext;

static void *
publishOnSmallStack(void *data) {
    PublishContext *ctx = (PublishContext*)data;
    UA_WriterGroup_publishCallback(getPSM(ctx->server), ctx->writerGroup);
    return NULL;
}
#endif

static void setup(void) {
    server = UA_Server_newForUnitTest();
    ck_assert(server != NULL);
    UA_Server_run_startup(server);

    UA_StatusCode retVal = UA_STATUSCODE_GOOD;
    UA_PubSubConnectionConfig connectionConfig;
    memset(&connectionConfig, 0, sizeof(UA_PubSubConnectionConfig));
    connectionConfig.name = UA_STRING("UADP Connection");
    UA_NetworkAddressUrlDataType networkAddressUrl =
        UA_PUBSUB_TEST_NETWORKADDRESSURL(UA_PUBSUB_TEST_UDP_MULTICAST_URL_4840);
    UA_Variant_setScalar(&connectionConfig.address, &networkAddressUrl,
                         &UA_TYPES[UA_TYPES_NETWORKADDRESSURLDATATYPE]);
    connectionConfig.transportProfileUri =
        UA_STRING("http://opcfoundation.org/UA-Profile/Transport/pubsub-udp-uadp");
    retVal |= UA_Server_addPubSubConnection(server, &connectionConfig, &connection1);
    ck_assert_int_eq(retVal, UA_STATUSCODE_GOOD);
}

static void teardown(void) {
    UA_Server_run_shutdown(server);
    UA_Server_delete(server);
}

/* Keep a copy of the last message that was sent */
static UA_ByteString lastMessage;
static UA_StatusCode
(*originalSend)(UA_ConnectionManager *cm, uintptr_t connectionId,
                const UA_KeyValueMap *params, UA_ByteString *buf);

static UA_StatusCode
captureSend(UA_ConnectionManager *cm, uintptr_t connectionId,
            const UA_KeyValueMap *params, UA_ByteString *buf) {
    UA_ByteString_clear(&lastMessage);
    UA_ByteString_copy(buf, &lastMessage);
    return originalSend(cm, connectionId, params, buf);
}

static UA_Boolean
contains(const UA_ByteString *msg, const char *needle) {
    size_t len = strlen(needle);
    for(size_t i = 0; i + len <= msg->length; i++) {
        if(memcmp(&msg->data[i], needle, len) == 0)
            return true;
    }
    return false;
}

START_TEST(SinglePublishDataSetField){
    UA_WriterGroupConfig writerGroupConfig;
    memset(&writerGroupConfig, 0, sizeof(writerGroupConfig));

    writerGroupConfig.messageSettings.encoding = UA_EXTENSIONOBJECT_DECODED;
    writerGroupConfig.messageSettings.content.decoded.type =
        &UA_TYPES[UA_TYPES_JSONWRITERGROUPMESSAGEDATATYPE];
    UA_JsonDataSetWriterMessageDataType d;
    d.dataSetMessageContentMask = UA_JSONDATASETMESSAGECONTENTMASK_SEQUENCENUMBER;
    writerGroupConfig.messageSettings.content.decoded.data = &d;

    writerGroupConfig.name = UA_STRING("WriterGroup 1");
    writerGroupConfig.publishingInterval = 10;
    writerGroupConfig.encodingMimeType = UA_PUBSUB_ENCODING_JSON;

    UA_DatagramWriterGroupTransport2DataType udpTransportSettings;
    memset(&udpTransportSettings, 0, sizeof(UA_DatagramWriterGroupTransport2DataType));
    UA_NetworkAddressUrlDataType writerGroupAddress =
        UA_PUBSUB_TEST_NETWORKADDRESSURL(UA_PUBSUB_TEST_UDP_MULTICAST_URL_4840);
    UA_ExtensionObject_setValue(&udpTransportSettings.address, &writerGroupAddress,
                         &UA_TYPES[UA_TYPES_NETWORKADDRESSURLDATATYPE]);

    UA_ExtensionObject_setValue(&writerGroupConfig.transportSettings, &udpTransportSettings,
                         &UA_TYPES[UA_TYPES_DATAGRAMWRITERGROUPTRANSPORT2DATATYPE]);

    UA_StatusCode retVal =
        UA_Server_addWriterGroup(server, connection1, &writerGroupConfig, &writerGroup1);
    ck_assert_int_eq(retVal, UA_STATUSCODE_GOOD);

    UA_PublishedDataSetConfig pdsConfig;
    memset(&pdsConfig, 0, sizeof(UA_PublishedDataSetConfig));
    pdsConfig.publishedDataSetType = UA_PUBSUB_DATASET_PUBLISHEDITEMS;
    pdsConfig.name = UA_STRING("PublishedDataSet 1");
    UA_AddPublishedDataSetResult result =
        UA_Server_addPublishedDataSet(server, &pdsConfig, &publishedDataSet1);
    ck_assert_int_eq(result.addResult, UA_STATUSCODE_GOOD);

    UA_DataSetFieldConfig dataSetFieldConfig;
    memset(&dataSetFieldConfig, 0, sizeof(UA_DataSetFieldConfig));
    dataSetFieldConfig.dataSetFieldType = UA_PUBSUB_DATASETFIELD_VARIABLE;
    dataSetFieldConfig.field.variable.fieldNameAlias = UA_STRING("Server localtime");
    dataSetFieldConfig.field.variable.promotedField = UA_FALSE;
    dataSetFieldConfig.field.variable.publishParameters.publishedVariable =
        UA_NODEID_NUMERIC(0, UA_NS0ID_SERVER_SERVERSTATUS_CURRENTTIME);
    dataSetFieldConfig.field.variable.publishParameters.attributeId = UA_ATTRIBUTEID_VALUE;
    UA_DataSetFieldResult dsFieldResult =
        UA_Server_addDataSetField(server, publishedDataSet1, &dataSetFieldConfig, NULL);
    ck_assert_int_eq(dsFieldResult.result, UA_STATUSCODE_GOOD);

    UA_DataSetWriterConfig dataSetWriterConfig;
    memset(&dataSetWriterConfig, 0, sizeof(dataSetWriterConfig));
    dataSetWriterConfig.name = UA_STRING("DataSetWriter 1");
    retVal = UA_Server_addDataSetWriter(server, writerGroup1, publishedDataSet1,
                                        &dataSetWriterConfig, &dataSetWriter1);
    ck_assert_int_eq(retVal, UA_STATUSCODE_GOOD);

    retVal = UA_Server_enableDataSetWriter(server, dataSetWriter1);
    ck_assert_int_eq(retVal, UA_STATUSCODE_GOOD);

    retVal = UA_Server_enableWriterGroup(server, writerGroup1);
    ck_assert_int_eq(retVal, UA_STATUSCODE_GOOD);
    retVal = UA_Server_enableAllPubSubComponents(server);
    ck_assert_int_eq(retVal, UA_STATUSCODE_GOOD);

    UA_Server_WriterGroup_publish(server, writerGroup1);

    UA_PubSubManager *psm = getPSM(server);
    UA_WriterGroup *wg = UA_WriterGroup_find(psm, writerGroup1);
    ck_assert(wg != 0);
    UA_ConnectionManager *cm = wg->linkedConnection->cm;
    ck_assert_ptr_ne(cm, NULL);
    originalSend = cm->sendWithConnection;
    cm->sendWithConnection = captureSend;
    UA_WriterGroup_publishCallback(psm, wg);
    cm->sendWithConnection = originalSend;

    /* The published field contains the type (DateTime) and the value. The member is
     * called UaType or (in the legacy encoding) Type. */
    ck_assert(contains(&lastMessage, "\"Server localtime\":{"));
    ck_assert(contains(&lastMessage, "Type\":13,"));
    UA_ByteString_clear(&lastMessage);

    UA_PubSubState state;
    retVal = UA_Server_WriterGroup_getState(server, writerGroup1, &state);
    ck_assert_int_eq(retVal, UA_STATUSCODE_GOOD);
    ck_assert_int_eq(state, UA_PUBSUBSTATE_OPERATIONAL);
} END_TEST

START_TEST(PublishManyDataSetWritersOnSmallStack) {
#if defined(__unix__) || defined(__APPLE__)
    UA_WriterGroupConfig writerGroupConfig;
    memset(&writerGroupConfig, 0, sizeof(writerGroupConfig));
    writerGroupConfig.name = UA_STRING("WriterGroup with many writers");
    writerGroupConfig.encodingMimeType = UA_PUBSUB_ENCODING_UADP;
    UA_StatusCode res = UA_Server_addWriterGroup(
        server, connection1, &writerGroupConfig, &writerGroup1);
    ck_assert_int_eq(res, UA_STATUSCODE_GOOD);

    UA_WriterGroup *wg = UA_WriterGroup_find(getPSM(server), writerGroup1);
    ck_assert_ptr_ne(wg, NULL);
    const size_t writersCount = 4096;
    UA_DataSetWriter *writers = (UA_DataSetWriter*)
        UA_calloc(writersCount, sizeof(UA_DataSetWriter));
    ck_assert_ptr_ne(writers, NULL);
    for(size_t i = 0; i < writersCount; i++)
        LIST_INSERT_HEAD(&wg->writers, &writers[i], listEntry);
    wg->writersCount = (UA_UInt32)writersCount;

    PublishContext ctx = {server, wg};
    pthread_attr_t attr;
    ck_assert_int_eq(pthread_attr_init(&attr), 0);
    ck_assert_int_eq(pthread_attr_setstacksize(&attr, 128 * 1024), 0);
    pthread_t worker;
    ck_assert_int_eq(pthread_create(&worker, &attr,
                                    publishOnSmallStack, &ctx), 0);
    ck_assert_int_eq(pthread_attr_destroy(&attr), 0);
    ck_assert_int_eq(pthread_join(worker, NULL), 0);

    LIST_INIT(&wg->writers);
    wg->writersCount = 0;
    UA_free(writers);
#endif
}
END_TEST

/* Process a JSON message in the connection. Returns the value of the target
 * variable. */
static UA_Int32
receiveJson(UA_PublisherId publisherId, UA_UInt16 writerId, UA_Int32 value,
            const UA_NodeId target) {
    UA_FieldMetaData field;
    UA_FieldMetaData_init(&field);
    field.name = UA_STRING("Field");
    UA_DataSetMessage_EncodingMetaData emd = {0};
    emd.dataSetWriterId = writerId;
    emd.fields = &field;
    emd.fieldsSize = 1;
    UA_NetworkMessage_EncodingOptions eo = {0};
    eo.metaData = &emd;
    eo.metaDataSize = 1;

    UA_DataValue dv;
    UA_DataValue_init(&dv);
    UA_Variant_setScalar(&dv.value, &value, &UA_TYPES[UA_TYPES_INT32]);
    dv.hasValue = true;
    UA_DataSetMessage dsm = {0};
    dsm.header.dataSetMessageValid = true;
    dsm.header.dataSetMessageType = UA_DATASETMESSAGE_DATAKEYFRAME;
    dsm.header.fieldEncoding = UA_FIELDENCODING_VARIANT;
    dsm.fieldCount = 1;
    dsm.data.keyFrameFields = &dv;
    UA_NetworkMessage nm = {0};
    nm.version = 1;
    nm.networkMessageType = UA_NETWORKMESSAGE_DATASET;
    nm.publisherIdEnabled = true;
    nm.publisherId = publisherId;
    nm.payloadHeaderEnabled = true;
    nm.messageCount = 1;
    nm.dataSetWriterIds[0] = writerId;
    nm.payload.dataSetMessages = &dsm;

    UA_ByteString buf = UA_BYTESTRING_NULL;
    UA_StatusCode res = UA_NetworkMessage_encodeJson(&nm, &buf, &eo, NULL);
    ck_assert_uint_eq(res, UA_STATUSCODE_GOOD);

    lockServer(server);
    UA_PubSubManager *psm = getPSM(server);
    UA_PubSubConnection *c = UA_PubSubConnection_find(psm, connection1);
    ck_assert_ptr_ne(c, NULL);
    UA_PubSubConnection_process(psm, c, buf);
    unlockServer(server);
    UA_ByteString_clear(&buf);

    UA_Variant out;
    UA_Variant_init(&out);
    res = UA_Server_readValue(server, target, &out);
    ck_assert_uint_eq(res, UA_STATUSCODE_GOOD);
    ck_assert(UA_Variant_hasScalarType(&out, &UA_TYPES[UA_TYPES_INT32]));
    UA_Int32 received = *(UA_Int32*)out.data;
    UA_Variant_clear(&out);
    return received;
}

/* Add a DataSetReader for JSON messages. Returns the target variable. */
static UA_NodeId
addJsonReader(UA_PublisherId publisherId) {
    /* Add the target variable */
    UA_Int32 initial = 0;
    UA_VariableAttributes attr = UA_VariableAttributes_default;
    attr.dataType = UA_TYPES[UA_TYPES_INT32].typeId;
    UA_Variant_setScalar(&attr.value, &initial, &UA_TYPES[UA_TYPES_INT32]);
    UA_NodeId target;
    UA_StatusCode res =
        UA_Server_addVariableNode(server, UA_NODEID_NULL, UA_NS0ID(OBJECTSFOLDER),
                                  UA_NS0ID(ORGANIZES), UA_QUALIFIEDNAME(1, "Target"),
                                  UA_NS0ID(BASEDATAVARIABLETYPE), attr, NULL, &target);
    ck_assert_uint_eq(res, UA_STATUSCODE_GOOD);

    UA_ReaderGroupConfig rgConfig;
    memset(&rgConfig, 0, sizeof(rgConfig));
    rgConfig.name = UA_STRING("ReaderGroup");
    rgConfig.encodingMimeType = UA_PUBSUB_ENCODING_JSON;
    UA_NodeId readerGroup;
    res = UA_Server_addReaderGroup(server, connection1, &rgConfig, &readerGroup);
    ck_assert_uint_eq(res, UA_STATUSCODE_GOOD);

    UA_FieldMetaData field;
    UA_FieldMetaData_init(&field);
    field.name = UA_STRING("Field");
    field.dataType = UA_TYPES[UA_TYPES_INT32].typeId;
    field.builtInType = UA_NS0ID_INT32;
    field.valueRank = UA_VALUERANK_SCALAR;
    UA_FieldTargetDataType targetField;
    UA_FieldTargetDataType_init(&targetField);
    targetField.attributeId = UA_ATTRIBUTEID_VALUE;
    targetField.targetNodeId = target;

    UA_DataSetReaderConfig dsrConfig;
    memset(&dsrConfig, 0, sizeof(dsrConfig));
    dsrConfig.name = UA_STRING("DataSetReader");
    dsrConfig.publisherId = publisherId;
    dsrConfig.writerGroupId = 100;
    dsrConfig.dataSetWriterId = 62541;
    dsrConfig.dataSetMetaData.fields = &field;
    dsrConfig.dataSetMetaData.fieldsSize = 1;
    dsrConfig.subscribedDataSetType = UA_PUBSUB_SDS_TARGET;
    dsrConfig.subscribedDataSet.target.targetVariables = &targetField;
    dsrConfig.subscribedDataSet.target.targetVariablesSize = 1;
    UA_NodeId dataSetReader;
    res = UA_Server_addDataSetReader(server, readerGroup, &dsrConfig, &dataSetReader);
    ck_assert_uint_eq(res, UA_STATUSCODE_GOOD);
    res = UA_Server_enableAllPubSubComponents(server);
    ck_assert_uint_eq(res, UA_STATUSCODE_GOOD);
    return target;
}

static UA_PublisherId
numericId(UA_UInt64 value) {
    UA_PublisherId id;
    memset(&id, 0, sizeof(id));
    id.idType = UA_PUBLISHERIDTYPE_UINT64;
    id.id.uint64 = value;
    return id;
}

static UA_PublisherId
stringId(char *value) {
    UA_PublisherId id;
    memset(&id, 0, sizeof(id));
    id.idType = UA_PUBLISHERIDTYPE_STRING;
    id.id.string = UA_STRING(value);
    return id;
}

START_TEST(SubscribeJson) {
    const UA_NodeId target = addJsonReader(numericId(2234));
    ck_assert_int_eq(receiveJson(numericId(2234), 62541, 1, target), 1);

    /* Messages for another reader are ignored */
    ck_assert_int_eq(receiveJson(numericId(2234), 62542, 2, target), 1);
    ck_assert_int_eq(receiveJson(numericId(2235), 62541, 3, target), 1);
    ck_assert_int_eq(receiveJson(stringId("publisher"), 62541, 4, target), 1);
} END_TEST

/* The original type of the PublisherId is not visible in JSON */
START_TEST(SubscribeJsonSmallNumericPublisherId) {
    UA_PublisherId id;
    memset(&id, 0, sizeof(id));
    id.idType = UA_PUBLISHERIDTYPE_UINT16;
    id.id.uint16 = 2234;
    const UA_NodeId target = addJsonReader(id);
    ck_assert_int_eq(receiveJson(id, 62541, 1, target), 1);
    ck_assert_int_eq(receiveJson(numericId(2234), 62541, 2, target), 2);
    ck_assert_int_eq(receiveJson(stringId("2234"), 62541, 3, target), 3);
    ck_assert_int_eq(receiveJson(numericId(2234 + 65536), 62541, 4, target), 3);
    ck_assert_int_eq(receiveJson(stringId("02234"), 62541, 5, target), 3);
} END_TEST

START_TEST(SubscribeJsonStringPublisherId) {
    const UA_NodeId target = addJsonReader(stringId("2234"));
    ck_assert_int_eq(receiveJson(stringId("2234"), 62541, 1, target), 1);
    ck_assert_int_eq(receiveJson(numericId(2234), 62541, 2, target), 2);
    ck_assert_int_eq(receiveJson(stringId("02234"), 62541, 3, target), 2);
    ck_assert_int_eq(receiveJson(stringId("publisher"), 62541, 4, target), 2);
} END_TEST

START_TEST(SubscribeJsonLeadingZeroPublisherId) {
    const UA_NodeId target = addJsonReader(stringId("02234"));
    ck_assert_int_eq(receiveJson(stringId("02234"), 62541, 1, target), 1);
    ck_assert_int_eq(receiveJson(stringId("2234"), 62541, 2, target), 1);
} END_TEST

int main(void) {
    TCase *tc_pubsub_publish = tcase_create("PubSub publish");
    tcase_add_checked_fixture(tc_pubsub_publish, setup, teardown);
    tcase_add_test(tc_pubsub_publish, SinglePublishDataSetField);

    TCase *tc_stack_hardening = tcase_create("PubSub stack hardening");
    tcase_add_checked_fixture(tc_stack_hardening, setup, teardown);
    tcase_add_test(tc_stack_hardening, PublishManyDataSetWritersOnSmallStack);

    TCase *tc_pubsub_subscribe = tcase_create("PubSub subscribe");
    tcase_add_checked_fixture(tc_pubsub_subscribe, setup, teardown);
    tcase_add_test(tc_pubsub_subscribe, SubscribeJson);
    tcase_add_test(tc_pubsub_subscribe, SubscribeJsonSmallNumericPublisherId);
    tcase_add_test(tc_pubsub_subscribe, SubscribeJsonStringPublisherId);
    tcase_add_test(tc_pubsub_subscribe, SubscribeJsonLeadingZeroPublisherId);

    Suite *s = suite_create("PubSub publishing json via udp");
    suite_add_tcase(s, tc_pubsub_publish);
    suite_add_tcase(s, tc_stack_hardening);
    suite_add_tcase(s, tc_pubsub_subscribe);

    SRunner *sr = srunner_create(s);
    srunner_set_fork_status(sr, CK_NOFORK);
    srunner_run_all(sr,CK_NORMAL);
    int number_failed = srunner_ntests_failed(sr);
    srunner_free(sr);
    return (number_failed == 0) ? EXIT_SUCCESS : EXIT_FAILURE;
}
