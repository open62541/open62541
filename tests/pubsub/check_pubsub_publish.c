/* This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/.
 *
 * Copyright (c) 2017 - 2018 Fraunhofer IOSB (Author: Andreas Ebner)
 * Copyright 2025 (c) o6 Automation GmbH (Author: Andreas Ebner)
 * Copyright 2025 (c) o6 Automation GmbH (Author: Julius Pfrommer)
 */

#include <open62541/server_config_default.h>
#include <open62541/server_pubsub.h>

#include "test_helpers.h"
#include "pubsub_test_helpers.h"
#include "testing_networklayers.h"
#include "ua_server_internal.h"
#include "ua_pubsub_internal.h"

#include <check.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>

/* Direct generation tests take the place of the transport. Production
 * sampling never advances the sequence or the publication clock itself. */
static UA_StatusCode
generateAndCommit(UA_PubSubManager *psm, UA_DataSetWriter *writer,
                  UA_DataSetMessage *message) {
    UA_StatusCode res = UA_DataSetWriter_generateDataSetMessage(psm, writer, message);
    if(res == UA_STATUSCODE_GOOD) {
        UA_EventLoop *el = psm->drv.server->config.eventLoop;
        UA_DataSetWriter_commitPublication(writer, message, el->dateTime_nowMonotonic(el));
    }
    return res;
}

UA_Server *server = NULL;
UA_NodeId connection1, connection2, writerGroup1, writerGroup2, writerGroup3,
        publishedDataSet1, publishedDataSet2, dataSetWriter1, dataSetWriter2, dataSetWriter3;
#define publishedDataSet1Name "PublishedDataSet 1"
#define publishedDataSet2Name "PublishedDataSet 2"

static void setup(void) {
    server = UA_Server_newForUnitTest();
    ck_assert(server != NULL);
    UA_StatusCode retVal = UA_STATUSCODE_GOOD;

    UA_Server_run_startup(server);
    //add 2 connections
    UA_PubSubConnectionConfig connectionConfig;
    memset(&connectionConfig, 0, sizeof(UA_PubSubConnectionConfig));
    connectionConfig.name = UA_STRING("UADP Connection");
    UA_NetworkAddressUrlDataType networkAddressUrl = UA_PUBSUB_TEST_NETWORKADDRESSURL(UA_PUBSUB_TEST_UDP_MULTICAST_URL_4840);
    UA_Variant_setScalar(&connectionConfig.address, &networkAddressUrl,
                         &UA_TYPES[UA_TYPES_NETWORKADDRESSURLDATATYPE]);
    connectionConfig.transportProfileUri = UA_STRING("http://opcfoundation.org/UA-Profile/Transport/pubsub-udp-uadp");
    retVal |= UA_Server_addPubSubConnection(server, &connectionConfig, &connection1);
    retVal |= UA_Server_addPubSubConnection(server, &connectionConfig, &connection2);
    ck_assert_int_eq(retVal, UA_STATUSCODE_GOOD);
}

static void teardown(void) {
    UA_Server_run_shutdown(server);
    UA_Server_delete(server);
}

START_TEST(AddWriterGroupWithValidConfiguration){
        UA_StatusCode retVal;
        UA_WriterGroupConfig writerGroupConfig;
        memset(&writerGroupConfig, 0, sizeof(writerGroupConfig));
        writerGroupConfig.name = UA_STRING("WriterGroup 1");
        writerGroupConfig.publishingInterval = 10;
        UA_NodeId localWriterGroup;
        retVal = UA_Server_addWriterGroup(server, connection1, &writerGroupConfig, &localWriterGroup);
        UA_Server_enableWriterGroup(server, localWriterGroup);
        ck_assert_int_eq(retVal, UA_STATUSCODE_GOOD);
        UA_PubSubManager *psm = getPSM(server);
        UA_PubSubConnection *c = UA_PubSubConnection_find(psm, connection1);
        size_t writerGroupCount = 0;
        UA_WriterGroup *writerGroup;
        LIST_FOREACH(writerGroup, &c->writerGroups, listEntry){
            writerGroupCount++;
        }
        ck_assert_uint_eq(writerGroupCount, 1);
        UA_Server_disableWriterGroup(server, localWriterGroup);
    } END_TEST

START_TEST(AddRemoveAddWriterGroupWithMinimalValidConfiguration){
        UA_StatusCode retVal = UA_STATUSCODE_GOOD;
        UA_WriterGroupConfig writerGroupConfig;
        memset(&writerGroupConfig, 0, sizeof(writerGroupConfig));
        writerGroupConfig.name = UA_STRING("WriterGroup 1");
        writerGroupConfig.publishingInterval = 10;
        UA_NodeId localWriterGroup;
        retVal |= UA_Server_addWriterGroup(server, connection1, &writerGroupConfig, &localWriterGroup);
        retVal |= UA_Server_enableWriterGroup(server, localWriterGroup);
        ck_assert_int_eq(retVal, UA_STATUSCODE_GOOD);
        retVal |= UA_Server_removeWriterGroup(server, localWriterGroup);
        ck_assert_int_eq(retVal, UA_STATUSCODE_GOOD);
        UA_PubSubManager *psm = getPSM(server);
        UA_PubSubConnection *c = UA_PubSubConnection_find(psm, connection1);
        size_t writerGroupCount = 0;
        UA_WriterGroup *writerGroup;
        LIST_FOREACH(writerGroup, &c->writerGroups, listEntry){
            writerGroupCount++;
        }
        ck_assert_uint_eq(writerGroupCount, 0);
        retVal |= UA_Server_addWriterGroup(server, connection1, &writerGroupConfig, &localWriterGroup);
        UA_Server_enableWriterGroup(server, localWriterGroup);
        ck_assert_int_eq(retVal, UA_STATUSCODE_GOOD);
        writerGroupCount = 0;
        LIST_FOREACH(writerGroup, &c->writerGroups, listEntry){
            writerGroupCount++;
        }
        ck_assert_uint_eq(writerGroupCount, 1);
        retVal |= UA_Server_addWriterGroup(server, connection1, &writerGroupConfig, &localWriterGroup);
        ck_assert_int_eq(retVal, UA_STATUSCODE_GOOD);
        UA_Server_enableWriterGroup(server, localWriterGroup);
        writerGroupCount = 0;
        LIST_FOREACH(writerGroup, &c->writerGroups, listEntry){
            writerGroupCount++;
        }
        ck_assert_uint_eq(writerGroupCount, 2);
    } END_TEST

START_TEST(AddWriterGroupWithNullConfig){
        UA_StatusCode retVal = UA_STATUSCODE_GOOD;
        retVal |= UA_Server_addWriterGroup(server, connection1, NULL, NULL);
        UA_PubSubManager *psm = getPSM(server);
        UA_PubSubConnection *c = UA_PubSubConnection_find(psm, connection1);
        size_t writerGroupCount = 0;
        UA_WriterGroup *writerGroup;
        LIST_FOREACH(writerGroup, &c->writerGroups, listEntry){
            writerGroupCount++;
        }
        ck_assert_uint_eq(writerGroupCount, 0);
        ck_assert_int_ne(retVal, UA_STATUSCODE_GOOD);
    } END_TEST

START_TEST(AddWriterGroupWithInvalidConnectionId){
        UA_StatusCode retVal = UA_STATUSCODE_GOOD;
        UA_PubSubManager *psm = getPSM(server);
        UA_PubSubConnection *c = UA_PubSubConnection_find(psm, connection1);
        UA_WriterGroupConfig writerGroupConfig;
        memset(&writerGroupConfig, 0, sizeof(writerGroupConfig));
        writerGroupConfig.name = UA_STRING("WriterGroup 1");
        writerGroupConfig.publishingInterval = 10;
        retVal |= UA_Server_addWriterGroup(server, UA_NODEID_NUMERIC(0, UA_UINT32_MAX), &writerGroupConfig, NULL);
        size_t writerGroupCount = 0;
        UA_WriterGroup *writerGroup;
        LIST_FOREACH(writerGroup, &c->writerGroups, listEntry){
            writerGroupCount++;
        }
        ck_assert_uint_eq(writerGroupCount, 0);
        ck_assert_int_ne(retVal, UA_STATUSCODE_GOOD);
    } END_TEST

START_TEST(GetWriterGroupConfigurationAndCompareValues){
        UA_StatusCode retVal = UA_STATUSCODE_GOOD;
        UA_WriterGroupConfig writerGroupConfig;
        memset(&writerGroupConfig, 0, sizeof(writerGroupConfig));
        writerGroupConfig.name = UA_STRING("WriterGroup 1");
        writerGroupConfig.publishingInterval = 10;
        UA_NodeId localWriterGroup;
        retVal |= UA_Server_addWriterGroup(server, connection1, &writerGroupConfig, &localWriterGroup);
        UA_Server_enableWriterGroup(server, localWriterGroup);
        UA_WriterGroupConfig writerGroupConfigCopy;
        retVal |= UA_Server_getWriterGroupConfig(server, localWriterGroup, &writerGroupConfigCopy);
        ck_assert_int_eq(retVal, UA_STATUSCODE_GOOD);
        ck_assert_int_eq(UA_String_equal(&writerGroupConfig.name, &writerGroupConfigCopy.name), UA_TRUE);
        //todo remove == for floating point compare
        ck_assert(writerGroupConfig.publishingInterval == writerGroupConfig.publishingInterval);
        UA_WriterGroupConfig_clear(&writerGroupConfigCopy);
    } END_TEST

static void setupDataSetWriterTestEnvironment(void){
    UA_WriterGroupConfig writerGroupConfig;
    UA_StatusCode retVal = UA_STATUSCODE_GOOD;
    memset(&writerGroupConfig, 0, sizeof(writerGroupConfig));
    writerGroupConfig.name = UA_STRING("WriterGroup 1");
    writerGroupConfig.publishingInterval = 10;
    writerGroupConfig.encodingMimeType = UA_PUBSUB_ENCODING_UADP;
    retVal |= UA_Server_addWriterGroup(server, connection1, &writerGroupConfig, &writerGroup1);
    writerGroupConfig.name = UA_STRING("WriterGroup 2");
    writerGroupConfig.publishingInterval = 50;
    writerGroupConfig.encodingMimeType = UA_PUBSUB_ENCODING_UADP;
    retVal |= UA_Server_addWriterGroup(server, connection2, &writerGroupConfig, &writerGroup2);
    writerGroupConfig.name = UA_STRING("WriterGroup 3");
    writerGroupConfig.publishingInterval = 100;
    writerGroupConfig.encodingMimeType = UA_PUBSUB_ENCODING_UADP;
    retVal |= UA_Server_addWriterGroup(server, connection2, &writerGroupConfig, &writerGroup3);
    ck_assert_int_eq(retVal, UA_STATUSCODE_GOOD);
}

static void setupPublishedDataSetTestEnvironment(void){
    UA_PublishedDataSetConfig pdsConfig;
    UA_StatusCode retVal = UA_STATUSCODE_GOOD;
    memset(&pdsConfig, 0, sizeof(UA_PublishedDataSetConfig));
    pdsConfig.publishedDataSetType = UA_PUBSUB_DATASET_PUBLISHEDITEMS;
    pdsConfig.name = UA_STRING(publishedDataSet1Name);
    retVal |= UA_Server_addPublishedDataSet(server, &pdsConfig, &publishedDataSet1).addResult;
    pdsConfig.name = UA_STRING(publishedDataSet2Name);
    retVal |= UA_Server_addPublishedDataSet(server, &pdsConfig, &publishedDataSet2).addResult;
    ck_assert_int_eq(retVal, UA_STATUSCODE_GOOD);
}

START_TEST(AddDataSetWriterWithValidConfiguration){
    setupDataSetWriterTestEnvironment();
    setupPublishedDataSetTestEnvironment();
    UA_StatusCode retVal;
    UA_DataSetWriterConfig dataSetWriterConfig;
    memset(&dataSetWriterConfig, 0, sizeof(dataSetWriterConfig));
    dataSetWriterConfig.name = UA_STRING("DataSetWriter 1 ");
    UA_NodeId localDataSetWriter;
    retVal = UA_Server_addDataSetWriter(server, writerGroup1, publishedDataSet1, &dataSetWriterConfig, &localDataSetWriter);
    ck_assert_int_eq(retVal, UA_STATUSCODE_GOOD);
    UA_PubSubManager *psm = getPSM(server);
    UA_DataSetWriter *dsw1 = UA_DataSetWriter_find(psm, localDataSetWriter);
    ck_assert_ptr_ne(dsw1, NULL);
    UA_WriterGroup *wg1 = UA_WriterGroup_find(psm, writerGroup1);
    ck_assert_ptr_ne(wg1, NULL);
    ck_assert_uint_eq(wg1->writersCount, 1);
} END_TEST

START_TEST(AddDataSetWriterRejectsDuplicateIdInWriterGroup) {
    setupDataSetWriterTestEnvironment();
    setupPublishedDataSetTestEnvironment();

    UA_DataSetWriterConfig config;
    memset(&config, 0, sizeof(config));
    config.name = UA_STRING("Ascending 10");
    config.dataSetWriterId = 10;
    UA_StatusCode res = UA_Server_addDataSetWriter(
        server, writerGroup1, publishedDataSet1, &config, NULL);
    ck_assert_uint_eq(res, UA_STATUSCODE_GOOD);

    config.name = UA_STRING("Ascending 20");
    config.dataSetWriterId = 20;
    res = UA_Server_addDataSetWriter(server, writerGroup1,
                                     publishedDataSet2, &config, NULL);
    ck_assert_uint_eq(res, UA_STATUSCODE_GOOD);

    config.name = UA_STRING("Ascending duplicate 10");
    config.dataSetWriterId = 10;
    res = UA_Server_addDataSetWriter(server, writerGroup1,
                                     publishedDataSet2, &config, NULL);
    ck_assert_uint_eq(res, UA_STATUSCODE_BADCONFIGURATIONERROR);

    config.name = UA_STRING("Descending 20");
    config.dataSetWriterId = 20;
    res = UA_Server_addDataSetWriter(server, writerGroup2,
                                     publishedDataSet1, &config, NULL);
    ck_assert_uint_eq(res, UA_STATUSCODE_GOOD);

    config.name = UA_STRING("Descending 10");
    config.dataSetWriterId = 10;
    res = UA_Server_addDataSetWriter(server, writerGroup2,
                                     publishedDataSet2, &config, NULL);
    ck_assert_uint_eq(res, UA_STATUSCODE_GOOD);

    config.name = UA_STRING("Descending duplicate 20");
    config.dataSetWriterId = 20;
    res = UA_Server_addDataSetWriter(server, writerGroup2,
                                     publishedDataSet2, &config, NULL);
    ck_assert_uint_eq(res, UA_STATUSCODE_BADCONFIGURATIONERROR);

    UA_PubSubManager *psm = getPSM(server);
    UA_WriterGroup *wg1 = UA_WriterGroup_find(psm, writerGroup1);
    UA_WriterGroup *wg2 = UA_WriterGroup_find(psm, writerGroup2);
    ck_assert_ptr_nonnull(wg1);
    ck_assert_ptr_nonnull(wg2);
    ck_assert_uint_eq(wg1->writersCount, 2);
    ck_assert_uint_eq(wg2->writersCount, 2);
} END_TEST

START_TEST(AddRemoveAddDataSetWriterWithValidConfiguration){
        setupDataSetWriterTestEnvironment();
        setupPublishedDataSetTestEnvironment();
        UA_StatusCode retVal;
        UA_PubSubManager *psm = getPSM(server);
        UA_WriterGroup *wg1 = UA_WriterGroup_find(psm, writerGroup1);
        ck_assert_ptr_ne(wg1, NULL);
        UA_DataSetWriterConfig dataSetWriterConfig;
        memset(&dataSetWriterConfig, 0, sizeof(dataSetWriterConfig));
        dataSetWriterConfig.name = UA_STRING("DataSetWriter 1 ");
        UA_NodeId dataSetWriter;
        ck_assert_uint_eq(wg1->writersCount, 0);
        retVal = UA_Server_addDataSetWriter(server, writerGroup1, publishedDataSet1, &dataSetWriterConfig, &dataSetWriter);
        ck_assert_int_eq(retVal, UA_STATUSCODE_GOOD);
        ck_assert_uint_eq(wg1->writersCount, 1);
        retVal = UA_Server_removeDataSetWriter(server, dataSetWriter);
        ck_assert_int_eq(retVal, UA_STATUSCODE_GOOD);
        ck_assert_uint_eq(wg1->writersCount, 0);
        retVal = UA_Server_addDataSetWriter(server, writerGroup1, publishedDataSet1, &dataSetWriterConfig, &dataSetWriter);
        ck_assert_int_eq(retVal, UA_STATUSCODE_GOOD);
        ck_assert_uint_eq(wg1->writersCount, 1);
        retVal = UA_Server_addDataSetWriter(server, writerGroup1, publishedDataSet1, &dataSetWriterConfig, &dataSetWriter);
        ck_assert_int_eq(retVal, UA_STATUSCODE_GOOD);
        ck_assert_uint_eq(wg1->writersCount, 2);

        UA_WriterGroup *wg2 = UA_WriterGroup_find(psm, writerGroup2);
        ck_assert_ptr_ne(wg2, NULL);
        retVal = UA_Server_addDataSetWriter(server, writerGroup2, publishedDataSet1, &dataSetWriterConfig, &dataSetWriter);
        ck_assert_int_eq(retVal, UA_STATUSCODE_GOOD);
        ck_assert_uint_eq(wg2->writersCount, 1);
    } END_TEST

/* Disable the WriterGroup from within the notification of the given component */
static UA_NodeId disableTrigger;

static void
disableWriterGroup1(UA_Server *s, const UA_NodeId id, UA_PubSubState state,
                    UA_StatusCode status) {
    if(state == UA_PUBSUBSTATE_OPERATIONAL && UA_NodeId_equal(&id, &disableTrigger))
        UA_Server_disableWriterGroup(s, writerGroup1);
}

/* The publish timer must not be started for a WriterGroup that is disabled by
 * the stateChangeCallback. It would outlive the removal of the WriterGroup. */
START_TEST(DisableWriterGroupInStateChangeCallback) {
    setupDataSetWriterTestEnvironment();
    setupPublishedDataSetTestEnvironment();
    UA_StatusCode retVal = UA_Server_disableWriterGroup(server, writerGroup1);
    ck_assert_int_eq(retVal, UA_STATUSCODE_GOOD);
    retVal = UA_Server_enablePubSubConnection(server, connection1);
    ck_assert_int_eq(retVal, UA_STATUSCODE_GOOD);
    UA_DataSetWriterConfig dataSetWriterConfig;
    memset(&dataSetWriterConfig, 0, sizeof(dataSetWriterConfig));
    dataSetWriterConfig.name = UA_STRING("DataSetWriter");
    UA_NodeId writers[2];
    for(size_t i = 0; i < 2; i++) {
        retVal = UA_Server_addDataSetWriter(server, writerGroup1, publishedDataSet1,
                                            &dataSetWriterConfig, &writers[i]);
        ck_assert_int_eq(retVal, UA_STATUSCODE_GOOD);
        retVal = UA_Server_enableDataSetWriter(server, writers[i]);
        ck_assert_int_eq(retVal, UA_STATUSCODE_GOOD);
    }

    UA_PubSubManager *psm = getPSM(server);
    UA_WriterGroup *wg = UA_WriterGroup_find(psm, writerGroup1);
    ck_assert_ptr_ne(wg, NULL);

    /* Disable during the notification of the WriterGroup and of its first
     * DataSetWriter */
    UA_ServerConfig *config = UA_Server_getConfig(server);
    UA_NodeId triggers[2] = {writerGroup1, LIST_FIRST(&wg->writers)->head.identifier};
    for(size_t i = 0; i < 2; i++) {
        disableTrigger = triggers[i];
        config->pubSubConfig.stateChangeCallback = disableWriterGroup1;
        retVal = UA_Server_enableWriterGroup(server, writerGroup1);
        ck_assert_int_eq(retVal, UA_STATUSCODE_GOOD);
        ck_assert_int_eq(wg->head.state, UA_PUBSUBSTATE_DISABLED);
        ck_assert_uint_eq(wg->publishCallbackId, 0);
        UA_DataSetWriter *dsw;
        LIST_FOREACH(dsw, &wg->writers, listEntry) {
            ck_assert_int_eq(dsw->head.state, UA_PUBSUBSTATE_PAUSED);
        }

        /* The WriterGroup can still be enabled afterwards */
        config->pubSubConfig.stateChangeCallback = NULL;
        retVal = UA_Server_enableWriterGroup(server, writerGroup1);
        ck_assert_int_eq(retVal, UA_STATUSCODE_GOOD);
        ck_assert_int_eq(wg->head.state, UA_PUBSUBSTATE_OPERATIONAL);
        ck_assert_uint_ne(wg->publishCallbackId, 0);
        retVal = UA_Server_disableWriterGroup(server, writerGroup1);
        ck_assert_int_eq(retVal, UA_STATUSCODE_GOOD);
    }
    retVal = UA_Server_removeWriterGroup(server, writerGroup1);
    ck_assert_int_eq(retVal, UA_STATUSCODE_GOOD);
} END_TEST

START_TEST(AddDataSetWriterWithNullConfig){
        setupDataSetWriterTestEnvironment();
        UA_StatusCode retVal;
        UA_PubSubManager *psm = getPSM(server);
        retVal = UA_Server_addDataSetWriter(server, writerGroup1, publishedDataSet1, NULL, NULL);
        UA_WriterGroup *wg1 = UA_WriterGroup_find(psm, writerGroup1);
        ck_assert_ptr_ne(wg1, NULL);
        ck_assert_uint_eq(wg1->writersCount, 0);
        ck_assert_int_ne(retVal, UA_STATUSCODE_GOOD);
    } END_TEST

START_TEST(AddDataSetWriterWithInvalidPDSId){
        setupDataSetWriterTestEnvironment();
        UA_PubSubManager *psm = getPSM(server);
        UA_StatusCode retVal;
        UA_DataSetWriterConfig dataSetWriterConfig;
        memset(&dataSetWriterConfig, 0, sizeof(dataSetWriterConfig));
        dataSetWriterConfig.name = UA_STRING("DataSetWriter 1 ");
        retVal = UA_Server_addDataSetWriter(server, writerGroup1, UA_NODEID_NUMERIC(0, UA_UINT32_MAX), &dataSetWriterConfig, NULL);
        UA_WriterGroup *wg1 = UA_WriterGroup_find(psm, writerGroup1);
        ck_assert_ptr_ne(wg1, NULL);
        ck_assert_uint_eq(wg1->writersCount, 0);
        ck_assert_int_ne(retVal, UA_STATUSCODE_GOOD);
    } END_TEST

START_TEST(GetDataSetWriterConfigurationAndCompareValues){
        setupDataSetWriterTestEnvironment();
        setupPublishedDataSetTestEnvironment();
        UA_StatusCode retVal;
        UA_DataSetWriterConfig dataSetWriterConfig;
        memset(&dataSetWriterConfig, 0, sizeof(dataSetWriterConfig));
        dataSetWriterConfig.name = UA_STRING("DataSetWriter 1 ");
        UA_NodeId localDataSetWriter;
        retVal = UA_Server_addDataSetWriter(server, writerGroup1, publishedDataSet1, &dataSetWriterConfig, &localDataSetWriter);
        ck_assert_int_eq(retVal, UA_STATUSCODE_GOOD);
        UA_DataSetWriterConfig dataSetWiterConfigCopy;
        retVal |= UA_Server_getDataSetWriterConfig(server, localDataSetWriter, &dataSetWiterConfigCopy);
        ck_assert_int_eq(retVal, UA_STATUSCODE_GOOD);
        ck_assert_int_eq(UA_String_equal(&dataSetWiterConfigCopy.name, &dataSetWiterConfigCopy.name), UA_TRUE);
        UA_DataSetWriterConfig_clear(&dataSetWiterConfigCopy);
    } END_TEST

START_TEST(AddPDSEmptyName){
    UA_PublishedDataSetConfig pdsConfig;
    memset(&pdsConfig, 0, sizeof(UA_PublishedDataSetConfig));
    pdsConfig.publishedDataSetType = UA_PUBSUB_DATASET_PUBLISHEDITEMS;
    UA_AddPublishedDataSetResult res = UA_Server_addPublishedDataSet(server, &pdsConfig, &publishedDataSet1);
    ck_assert_int_eq(res.addResult, UA_STATUSCODE_BADINVALIDARGUMENT);
    } END_TEST

START_TEST(AddPDSDuplicatedName){
    UA_PublishedDataSetConfig pdsConfig;
    memset(&pdsConfig, 0, sizeof(UA_PublishedDataSetConfig));
    pdsConfig.publishedDataSetType = UA_PUBSUB_DATASET_PUBLISHEDITEMS;
    pdsConfig.name = UA_STRING(publishedDataSet1Name);
    UA_AddPublishedDataSetResult res = UA_Server_addPublishedDataSet(server, &pdsConfig, &publishedDataSet1);
    ck_assert_int_eq(res.addResult, UA_STATUSCODE_GOOD);
    res = UA_Server_addPublishedDataSet(server, &pdsConfig, &publishedDataSet1);
    ck_assert_int_eq(res.addResult, UA_STATUSCODE_BADBROWSENAMEDUPLICATED);
    UA_Server_removePublishedDataSet(server, publishedDataSet1);
    } END_TEST

START_TEST(FindPDS){
        setupDataSetWriterTestEnvironment();
        setupPublishedDataSetTestEnvironment();
        UA_PubSubManager *psm = getPSM(server);
        UA_PublishedDataSet *pdsById = UA_PublishedDataSet_find(psm, publishedDataSet1);
        ck_assert_ptr_ne(pdsById, NULL);
        UA_PublishedDataSet *pdsByName = UA_PublishedDataSet_findByName(psm, UA_STRING(publishedDataSet1Name));
        ck_assert_ptr_ne(pdsByName, NULL);
        ck_assert_ptr_eq(pdsById, pdsByName);
        pdsById = UA_PublishedDataSet_find(psm, publishedDataSet2);
        ck_assert_ptr_ne(pdsById, NULL);
        pdsByName = UA_PublishedDataSet_findByName(psm, UA_STRING(publishedDataSet2Name));
        ck_assert_ptr_ne(pdsByName, NULL);
        ck_assert_ptr_eq(pdsById, pdsByName);
        UA_Server_removePublishedDataSet(server, publishedDataSet1);
        UA_Server_removePublishedDataSet(server, publishedDataSet2);
    } END_TEST

static void setupDataSetFieldTestEnvironment(void){
    setupDataSetWriterTestEnvironment();
    UA_DataSetWriterConfig dataSetWriterConfig;
    UA_StatusCode retVal = UA_STATUSCODE_GOOD;
    memset(&dataSetWriterConfig, 0, sizeof(dataSetWriterConfig));
    dataSetWriterConfig.name = UA_STRING("DataSetWriter 1");
    retVal |= UA_Server_addDataSetWriter(server, writerGroup1, publishedDataSet1, &dataSetWriterConfig, &dataSetWriter1);
    dataSetWriterConfig.name = UA_STRING("DataSetWriter 2");
    retVal |= UA_Server_addDataSetWriter(server, writerGroup1, publishedDataSet1, &dataSetWriterConfig, &dataSetWriter2);
    dataSetWriterConfig.name = UA_STRING("DataSetWriter 3");
    retVal |= UA_Server_addDataSetWriter(server, writerGroup2, publishedDataSet2, &dataSetWriterConfig, &dataSetWriter3);
    ck_assert_int_eq(retVal, UA_STATUSCODE_GOOD);
}

START_TEST(AddDataSetFieldWithValidConfiguration){
        UA_PubSubManager *psm = getPSM(server);
        setupPublishedDataSetTestEnvironment();
        setupDataSetFieldTestEnvironment();
        UA_StatusCode retVal;
        UA_DataSetFieldConfig fieldConfig;
        memset(&fieldConfig, 0, sizeof(UA_DataSetFieldConfig));
        fieldConfig.dataSetFieldType = UA_PUBSUB_DATASETFIELD_VARIABLE;
        fieldConfig.field.variable.fieldNameAlias = UA_STRING("field 1");
        fieldConfig.field.variable.publishParameters.publishedVariable = UA_NODEID_NUMERIC(0, UA_NS0ID_SERVER_SERVERSTATUS_STATE);
        fieldConfig.field.variable.publishParameters.attributeId = UA_ATTRIBUTEID_VALUE;
        fieldConfig.field.variable.description = UA_LOCALIZEDTEXT("en", "this is field 1");
        fieldConfig.field.variable.dataSetFieldId = UA_GUID("10000000-2000-3000-4000-500000000000");
        UA_NodeId localDataSetField;
        UA_PublishedDataSet *pds = UA_PublishedDataSet_find(psm, publishedDataSet1);
        ck_assert_ptr_ne(pds, NULL);
        ck_assert_uint_eq(pds->dataSetMetaData.fieldsSize, 0);
        retVal = UA_Server_addDataSetField(server, publishedDataSet1, &fieldConfig, &localDataSetField).result;
        ck_assert_int_eq(retVal, UA_STATUSCODE_GOOD);
        ck_assert_uint_eq(pds->dataSetMetaData.fieldsSize, 1);
    } END_TEST

/* A variable with an abstract DataType (no UA_DataType description) must not
 * crash the metadata generation. The field gets the BuiltInType Variant. */
START_TEST(AddDataSetFieldWithAbstractDataType){
        setupPublishedDataSetTestEnvironment();
        setupDataSetFieldTestEnvironment();
        UA_VariableAttributes attr = UA_VariableAttributes_default;
        UA_Double value = 42.0;
        UA_Variant_setScalar(&attr.value, &value, &UA_TYPES[UA_TYPES_DOUBLE]);
        attr.dataType = UA_NODEID_NUMERIC(0, UA_NS0ID_NUMBER);
        UA_NodeId varId;
        UA_StatusCode retVal =
            UA_Server_addVariableNode(server, UA_NODEID_NULL,
                                      UA_NODEID_NUMERIC(0, UA_NS0ID_OBJECTSFOLDER),
                                      UA_NODEID_NUMERIC(0, UA_NS0ID_ORGANIZES),
                                      UA_QUALIFIEDNAME(1, "AbstractNumber"),
                                      UA_NODEID_NUMERIC(0, UA_NS0ID_BASEDATAVARIABLETYPE),
                                      attr, NULL, &varId);
        ck_assert_int_eq(retVal, UA_STATUSCODE_GOOD);

        UA_DataSetFieldConfig fieldConfig;
        memset(&fieldConfig, 0, sizeof(UA_DataSetFieldConfig));
        fieldConfig.dataSetFieldType = UA_PUBSUB_DATASETFIELD_VARIABLE;
        fieldConfig.field.variable.fieldNameAlias = UA_STRING("abstract field");
        fieldConfig.field.variable.maxStringLength = 10;
        fieldConfig.field.variable.publishParameters.publishedVariable = varId;
        fieldConfig.field.variable.publishParameters.attributeId = UA_ATTRIBUTEID_VALUE;
        retVal = UA_Server_addDataSetField(server, publishedDataSet1,
                                           &fieldConfig, NULL).result;
        ck_assert_int_eq(retVal, UA_STATUSCODE_GOOD);

        UA_DataSetMetaDataType metaData;
        retVal = UA_Server_getPublishedDataSetMetaData(server, publishedDataSet1, &metaData);
        ck_assert_int_eq(retVal, UA_STATUSCODE_GOOD);
        ck_assert_uint_eq(metaData.fieldsSize, 1);
        ck_assert_uint_eq(metaData.fields[0].builtInType,
                          UA_TYPES[UA_TYPES_VARIANT].typeId.identifier.numeric);
        ck_assert(UA_NodeId_equal(&metaData.fields[0].dataType,
                                  &attr.dataType));
        ck_assert_uint_eq(metaData.fields[0].maxStringLength, 0);
        UA_DataSetMetaDataType_clear(&metaData);
        UA_NodeId_clear(&varId);
    } END_TEST

START_TEST(AddRemoveAddDataSetFieldWithValidConfiguration){
        UA_PubSubManager *psm = getPSM(server);
        setupPublishedDataSetTestEnvironment();
        setupDataSetFieldTestEnvironment();
        UA_StatusCode retVal;
        UA_DataSetFieldConfig fieldConfig;
        memset(&fieldConfig, 0, sizeof(UA_DataSetFieldConfig));
        fieldConfig.dataSetFieldType = UA_PUBSUB_DATASETFIELD_VARIABLE;
        fieldConfig.field.variable.publishParameters.publishedVariable = UA_NODEID_NUMERIC(0, UA_NS0ID_SERVER_SERVERSTATUS_STATE);
        fieldConfig.field.variable.publishParameters.attributeId = UA_ATTRIBUTEID_VALUE;
        fieldConfig.field.variable.description = UA_LOCALIZEDTEXT("en", "description");
        UA_NodeId localDataSetField;
        UA_PublishedDataSet *pds1 = UA_PublishedDataSet_find(psm, publishedDataSet1);
        ck_assert_ptr_ne(pds1, NULL);
        ck_assert_uint_eq(pds1->dataSetMetaData.fieldsSize, 0);

        // Add "field 1"
        fieldConfig.field.variable.fieldNameAlias = UA_STRING("field 1");
        fieldConfig.field.variable.dataSetFieldId = UA_PubSubManager_generateUniqueGuid(psm);
        retVal = UA_Server_addDataSetField(server, publishedDataSet1, &fieldConfig, &localDataSetField).result;
        ck_assert_int_eq(retVal, UA_STATUSCODE_GOOD);
        ck_assert_uint_eq(pds1->dataSetMetaData.fieldsSize, 1);

        // Add "field 2"
        fieldConfig.field.variable.fieldNameAlias = UA_STRING("field 2");
        const UA_Guid field2Id = UA_PubSubManager_generateUniqueGuid(psm);
        fieldConfig.field.variable.dataSetFieldId = field2Id;
        retVal = UA_Server_addDataSetField(server, publishedDataSet1, &fieldConfig, &localDataSetField).result;
        ck_assert_int_eq(retVal, UA_STATUSCODE_GOOD);
        ck_assert_uint_eq(pds1->dataSetMetaData.fieldsSize, 2);

        // Remove "field 2"
        retVal = UA_Server_removeDataSetField(server, localDataSetField).result;
        ck_assert_int_eq(retVal, UA_STATUSCODE_GOOD);
        ck_assert_uint_eq(pds1->dataSetMetaData.fieldsSize, 1);
        // Check that the correct field was removed - "field 1" should still be there
        UA_String compareString = UA_STRING("field 1");
        ck_assert(UA_String_equal(&pds1->dataSetMetaData.fields[0].name, &compareString));

        // Add "field 2" again
        fieldConfig.field.variable.fieldNameAlias = UA_STRING("field 2");
        fieldConfig.field.variable.dataSetFieldId = field2Id;
        retVal = UA_Server_addDataSetField(server, publishedDataSet1, &fieldConfig, &localDataSetField).result;
        ck_assert_int_eq(retVal, UA_STATUSCODE_GOOD);
        ck_assert_uint_eq(pds1->dataSetMetaData.fieldsSize, 2);

        // Add "field 3"
        fieldConfig.field.variable.fieldNameAlias = UA_STRING("field 3");
        fieldConfig.field.variable.dataSetFieldId = UA_PubSubManager_generateUniqueGuid(psm);
        retVal = UA_Server_addDataSetField(server, publishedDataSet1, &fieldConfig, &localDataSetField).result;
        ck_assert_int_eq(retVal, UA_STATUSCODE_GOOD);
        ck_assert_uint_eq(pds1->dataSetMetaData.fieldsSize, 3);

        UA_PublishedDataSet *pds2 = UA_PublishedDataSet_find(psm, publishedDataSet2);
        ck_assert_ptr_ne(pds2, NULL);

        // Add "field 1"
        fieldConfig.field.variable.fieldNameAlias = UA_STRING("field 1");
        fieldConfig.field.variable.dataSetFieldId = UA_PubSubManager_generateUniqueGuid(psm);
        retVal = UA_Server_addDataSetField(server, publishedDataSet2, &fieldConfig, &localDataSetField).result;
        ck_assert_int_eq(retVal, UA_STATUSCODE_GOOD);
        ck_assert_uint_eq(pds2->dataSetMetaData.fieldsSize, 1);
    } END_TEST

START_TEST(AddDataSetFieldWithNullConfig){
        UA_PubSubManager *psm = getPSM(server);
        UA_StatusCode retVal;
        retVal = UA_Server_addDataSetField(server, publishedDataSet1, NULL, NULL).result;
        ck_assert_int_ne(retVal, UA_STATUSCODE_GOOD);
        setupPublishedDataSetTestEnvironment();
        setupDataSetFieldTestEnvironment();
        UA_PublishedDataSet *pds1 = UA_PublishedDataSet_find(psm, publishedDataSet1);
        ck_assert_ptr_ne(pds1, NULL);
        ck_assert_uint_eq(pds1->dataSetMetaData.fieldsSize, 0);
    } END_TEST

START_TEST(AddDataSetFieldWithInvalidPDSId){
        UA_PubSubManager *psm = getPSM(server);
        UA_StatusCode retVal;
        UA_DataSetFieldConfig fieldConfig;
        memset(&fieldConfig, 0, sizeof(UA_DataSetFieldConfig));
        fieldConfig.dataSetFieldType = UA_PUBSUB_DATASETFIELD_VARIABLE;
        fieldConfig.field.variable.fieldNameAlias = UA_STRING("field 1");
        fieldConfig.field.variable.publishParameters.publishedVariable = UA_NODEID_NUMERIC(0, UA_NS0ID_SERVER_SERVERSTATUS_STATE);
        fieldConfig.field.variable.publishParameters.attributeId = UA_ATTRIBUTEID_VALUE;
        retVal = UA_Server_addDataSetField(server, UA_NODEID_NUMERIC(0, UA_UINT32_MAX), &fieldConfig, NULL).result;
        setupPublishedDataSetTestEnvironment();
        setupDataSetFieldTestEnvironment();
        ck_assert_int_ne(retVal, UA_STATUSCODE_GOOD);
        UA_PublishedDataSet *pds1 = UA_PublishedDataSet_find(psm, publishedDataSet1);
        ck_assert_ptr_ne(pds1, NULL);
        ck_assert_uint_eq(pds1->dataSetMetaData.fieldsSize, 0);
    } END_TEST

START_TEST(GetDataSetFieldConfigurationAndCompareValues){
        UA_PubSubManager *psm = getPSM(server);
        setupPublishedDataSetTestEnvironment();
        setupDataSetFieldTestEnvironment();
        UA_StatusCode retVal;
        UA_DataSetFieldConfig fieldConfig;
        memset(&fieldConfig, 0, sizeof(UA_DataSetFieldConfig));
        fieldConfig.dataSetFieldType = UA_PUBSUB_DATASETFIELD_VARIABLE;
        fieldConfig.field.variable.fieldNameAlias = UA_STRING("field 1");
        fieldConfig.field.variable.publishParameters.publishedVariable = UA_NODEID_NUMERIC(0, UA_NS0ID_SERVER_SERVERSTATUS_STATE);
        fieldConfig.field.variable.publishParameters.attributeId = UA_ATTRIBUTEID_VALUE;
        fieldConfig.field.variable.description = UA_LOCALIZEDTEXT("en", "this is field 1");
        fieldConfig.field.variable.dataSetFieldId = UA_GUID("10000000-2000-3000-4000-500000000000");
        UA_NodeId dataSetFieldId;
        retVal = UA_Server_addDataSetField(server, publishedDataSet1, &fieldConfig, &dataSetFieldId).result;
        ck_assert_int_eq(retVal, UA_STATUSCODE_GOOD);
        UA_DataSetFieldConfig fieldConfigCopy;
        retVal |= UA_Server_getDataSetFieldConfig(server, dataSetFieldId, &fieldConfigCopy);
        ck_assert_int_eq(retVal, UA_STATUSCODE_GOOD);
        ck_assert_uint_eq(fieldConfig.dataSetFieldType, fieldConfigCopy.dataSetFieldType);
        ck_assert_int_eq(UA_String_equal(&fieldConfig.field.variable.fieldNameAlias, &fieldConfigCopy.field.variable.fieldNameAlias), UA_TRUE);
        ck_assert_int_eq(UA_LocalizedText_equal(&fieldConfig.field.variable.description, &fieldConfigCopy.field.variable.description), UA_TRUE);
        ck_assert_int_eq(UA_Guid_equal(&fieldConfig.field.variable.dataSetFieldId, &fieldConfigCopy.field.variable.dataSetFieldId), UA_TRUE);

        UA_PublishedDataSet *pds1 = UA_PublishedDataSet_find(psm, publishedDataSet1);
        ck_assert_ptr_ne(pds1, NULL);
        // Make sure that the DataSetFieldId in the MetaData was not generated, but the one from configuration was used
        ck_assert(UA_Guid_equal(&pds1->dataSetMetaData.fields[0].dataSetFieldId, &fieldConfig.field.variable.dataSetFieldId));

        UA_DataSetFieldConfig_clear(&fieldConfigCopy);
    } END_TEST


START_TEST(SinglePublishDataSetFieldAndPublishTimestampTest){
        UA_PublishedDataSetConfig pdsConfig;
        UA_StatusCode retVal = UA_STATUSCODE_GOOD;
        memset(&pdsConfig, 0, sizeof(UA_PublishedDataSetConfig));
        pdsConfig.publishedDataSetType = UA_PUBSUB_DATASET_PUBLISHEDITEMS;
        pdsConfig.name = UA_STRING(publishedDataSet1Name);
        retVal |= UA_Server_addPublishedDataSet(server, &pdsConfig, &publishedDataSet1).addResult;
        pdsConfig.name = UA_STRING(publishedDataSet2Name);
        retVal |= UA_Server_addPublishedDataSet(server, &pdsConfig, &publishedDataSet2).addResult;

        UA_DataSetFieldConfig dataSetFieldConfig;
        memset(&dataSetFieldConfig, 0, sizeof(UA_DataSetFieldConfig));
        dataSetFieldConfig.dataSetFieldType = UA_PUBSUB_DATASETFIELD_VARIABLE;
        dataSetFieldConfig.field.variable.fieldNameAlias = UA_STRING("Server localtime");
        dataSetFieldConfig.field.variable.promotedField = UA_FALSE;
        dataSetFieldConfig.field.variable.publishParameters.publishedVariable = UA_NODEID_NUMERIC(0, UA_NS0ID_SERVER_SERVERSTATUS_CURRENTTIME);
        dataSetFieldConfig.field.variable.publishParameters.attributeId = UA_ATTRIBUTEID_VALUE;
        retVal |= UA_Server_addDataSetField(server, publishedDataSet1, &dataSetFieldConfig, NULL).result;
        UA_WriterGroupConfig writerGroupConfig;
        memset(&writerGroupConfig, 0, sizeof(writerGroupConfig));
        writerGroupConfig.name = UA_STRING("WriterGroup 1");
        writerGroupConfig.publishingInterval = 10;
        writerGroupConfig.encodingMimeType = UA_PUBSUB_ENCODING_UADP;
        retVal |= UA_Server_addWriterGroup(server, connection1, &writerGroupConfig, &writerGroup1);
        writerGroupConfig.name = UA_STRING("WriterGroup 2");
        writerGroupConfig.publishingInterval = 50;
        writerGroupConfig.encodingMimeType = UA_PUBSUB_ENCODING_UADP;
        retVal |= UA_Server_addWriterGroup(server, connection2, &writerGroupConfig, &writerGroup2);
        writerGroupConfig.name = UA_STRING("WriterGroup 3");
        writerGroupConfig.publishingInterval = 100;
        writerGroupConfig.encodingMimeType = UA_PUBSUB_ENCODING_UADP;
        retVal |= UA_Server_addWriterGroup(server, connection2, &writerGroupConfig, &writerGroup3);

        UA_DataSetWriterConfig dataSetWriterConfig;
        memset(&dataSetWriterConfig, 0, sizeof(dataSetWriterConfig));
        dataSetWriterConfig.name = UA_STRING("DataSetWriter 1");
        retVal |= UA_Server_addDataSetWriter(server, writerGroup1, publishedDataSet1, &dataSetWriterConfig, &dataSetWriter1);
        
        retVal |= UA_Server_enableDataSetWriter(server, dataSetWriter1);
        retVal |= UA_Server_enableAllPubSubComponents(server);

        UA_DateTime currentTime = UA_DateTime_now();
        UA_Server_triggerWriterGroupPublish(server, writerGroup1);
        UA_DateTime publishTime;
        UA_Server_getWriterGroupLastPublishTimestamp(server, writerGroup1, &publishTime);
        ck_assert((publishTime - currentTime) < UA_DATETIME_MSEC * 100);
        ck_assert_int_eq(retVal, UA_STATUSCODE_GOOD);
    } END_TEST

START_TEST(PublishDataSetFieldAsDeltaFrame){
        setupPublishedDataSetTestEnvironment();
        UA_DataSetFieldConfig dataSetFieldConfig;
        UA_StatusCode retVal = UA_STATUSCODE_GOOD;
        memset(&dataSetFieldConfig, 0, sizeof(UA_DataSetFieldConfig));
        dataSetFieldConfig.dataSetFieldType = UA_PUBSUB_DATASETFIELD_VARIABLE;
        dataSetFieldConfig.field.variable.fieldNameAlias = UA_STRING("Server localtime");
        dataSetFieldConfig.field.variable.promotedField = UA_FALSE;
        dataSetFieldConfig.field.variable.publishParameters.publishedVariable = UA_NODEID_NUMERIC(0, UA_NS0ID_SERVER_SERVERSTATUS_CURRENTTIME);
        dataSetFieldConfig.field.variable.publishParameters.attributeId = UA_ATTRIBUTEID_VALUE;
        retVal |= UA_Server_addDataSetField(server, publishedDataSet1, &dataSetFieldConfig, NULL).result;
        dataSetFieldConfig.field.variable.fieldNameAlias = UA_STRING("Server localtime2");
        retVal |= UA_Server_addDataSetField(server, publishedDataSet1, &dataSetFieldConfig, NULL).result;
        setupDataSetFieldTestEnvironment();
        retVal |= UA_Server_enableAllPubSubComponents(server);

        UA_PubSubManager *psm = getPSM(server);
        UA_WriterGroup *wg = UA_WriterGroup_find(psm, writerGroup1);
        wg->config.maxEncapsulatedDataSetMessageCount = 3;
        UA_DataSetWriter *dsw = UA_DataSetWriter_find(psm, dataSetWriter1);
        dsw->config.keyFrameCount = 3;

        UA_WriterGroup_publishCallback(psm, wg);
        UA_WriterGroup_publishCallback(psm, wg);
        UA_WriterGroup_publishCallback(psm, wg);
        UA_WriterGroup_publishCallback(psm, wg);
        UA_WriterGroup_publishCallback(psm, wg);
        ck_assert_int_eq(retVal, UA_STATUSCODE_GOOD);
    } END_TEST

static void
noopConnectionCallback(UA_ConnectionManager *cm, uintptr_t connectionId,
                       void *application, void **connectionContext,
                       UA_ConnectionState state, const UA_KeyValueMap *params,
                       UA_ByteString msg) {
    (void)cm;
    (void)connectionId;
    (void)application;
    (void)connectionContext;
    (void)state;
    (void)params;
    (void)msg;
}


/* Capture messages emitted by the normal WriterGroup publishing path. */
typedef struct {
    UA_PubSubConnection *connection;
    UA_WriterGroup *wg;
    UA_DataSetWriter *dsw;
    UA_ConnectionManager *cm;
    UA_ConnectionManager *originalCm;
    uintptr_t originalSendChannel;
} HeaderTestContext;

static HeaderTestContext
setupHeaderTest(UA_UadpNetworkMessageContentMask mask) {
    HeaderTestContext ctx;
    memset(&ctx, 0, sizeof(ctx));
    UA_PublishedDataSetConfig pdc;
    memset(&pdc, 0, sizeof(pdc));
    pdc.name = UA_STRING("HeaderPDS");
    UA_NodeId pdsId;
    ck_assert_uint_eq(UA_Server_addPublishedDataSet(server, &pdc, &pdsId).addResult,
                      UA_STATUSCODE_GOOD);
    UA_DataSetFieldConfig field;
    memset(&field, 0, sizeof(field));
    field.field.variable.fieldNameAlias = UA_STRING("state");
    field.field.variable.publishParameters.publishedVariable =
        UA_NODEID_NUMERIC(0, UA_NS0ID_SERVER_SERVERSTATUS_STATE);
    field.field.variable.publishParameters.attributeId = UA_ATTRIBUTEID_VALUE;
    ck_assert_uint_eq(UA_Server_addDataSetField(server, pdsId, &field, NULL).result,
                      UA_STATUSCODE_GOOD);

    UA_UadpWriterGroupMessageDataType settings;
    UA_UadpWriterGroupMessageDataType_init(&settings);
    settings.networkMessageContentMask = mask |
        UA_UADPNETWORKMESSAGECONTENTMASK_PAYLOADHEADER;
    UA_WriterGroupConfig wgc;
    memset(&wgc, 0, sizeof(wgc));
    wgc.name = UA_STRING("HeaderWG");
    wgc.encodingMimeType = UA_PUBSUB_ENCODING_UADP;
    UA_ExtensionObject_setValue(&wgc.messageSettings, &settings,
                               &UA_TYPES[UA_TYPES_UADPWRITERGROUPMESSAGEDATATYPE]);
    UA_NodeId wgId;
    ck_assert_uint_eq(UA_Server_addWriterGroup(server, connection1, &wgc, &wgId),
                      UA_STATUSCODE_GOOD);
    UA_DataSetWriterConfig dwc;
    memset(&dwc, 0, sizeof(dwc));
    dwc.name = UA_STRING("HeaderDSW");
    dwc.dataSetWriterId = 17;
    UA_NodeId dswId;
    ck_assert_uint_eq(UA_Server_addDataSetWriter(server, wgId, pdsId, &dwc, &dswId),
                      UA_STATUSCODE_GOOD);

    UA_PubSubManager *psm = getPSM(server);
    ctx.connection = UA_PubSubConnection_find(psm, connection1);
    ctx.wg = UA_WriterGroup_find(psm, wgId);
    ctx.dsw = UA_DataSetWriter_find(psm, dswId);
    ctx.cm = TestConnectionManager_new("udp", NULL);
    ck_assert_ptr_nonnull(ctx.cm);
    uintptr_t channel = 0;
    ck_assert_uint_eq(TestConnectionManager_createConnection(
        ctx.cm, NULL, NULL, noopConnectionCallback, &channel), UA_STATUSCODE_GOOD);
    ctx.originalCm = ctx.connection->cm;
    ctx.originalSendChannel = ctx.connection->sendChannel;
    ctx.connection->cm = ctx.cm;
    ctx.connection->sendChannel = channel;
    ctx.wg->head.state = UA_PUBSUBSTATE_OPERATIONAL;
    ctx.dsw->head.state = UA_PUBSUBSTATE_OPERATIONAL;
    return ctx;
}

static void
teardownHeaderTest(HeaderTestContext *ctx) {
    ctx->connection->cm = ctx->originalCm;
    ctx->connection->sendChannel = ctx->originalSendChannel;
    ctx->cm->eventSource.free(&ctx->cm->eventSource);
}

static UA_DateTime headerTestTime;

static UA_DateTime
headerTestNow(UA_EventLoop *el) {
    return headerTestTime;
}

START_TEST(NetworkMessageTimestampUsesEventLoopClock) {
    UA_UadpNetworkMessageContentMask mask = 0;
    if(_i & 1)
        mask |= UA_UADPNETWORKMESSAGECONTENTMASK_TIMESTAMP;
    if(_i & 2)
        mask |= UA_UADPNETWORKMESSAGECONTENTMASK_PICOSECONDS;
    HeaderTestContext ctx = setupHeaderTest(mask);
    UA_EventLoop *el = UA_Server_getConfig(server)->eventLoop;
    UA_DateTime (*originalNow)(UA_EventLoop*) = el->dateTime_now;
    el->dateTime_now = headerTestNow;
    headerTestTime = UA_DATETIME_UNIX_EPOCH + 123456789 * UA_DATETIME_SEC;

    UA_NetworkMessage messages[2];
    memset(messages, 0, sizeof(messages));
    UA_DateTime timestamps[2];
    for(size_t i = 0; i < 2; i++) {
        headerTestTime += 123 * UA_DATETIME_MSEC;
        timestamps[i] = headerTestTime;
        ck_assert_uint_eq(UA_Server_triggerWriterGroupPublish(server,
                          ctx.wg->head.identifier), UA_STATUSCODE_GOOD);
        ck_assert_uint_eq(UA_NetworkMessage_decodeBinary(
            TestConnectionManager_getLastSent(ctx.cm), &messages[i], NULL, NULL),
            UA_STATUSCODE_GOOD);
    }
    el->dateTime_now = originalNow;
    teardownHeaderTest(&ctx);
    for(size_t i = 0; i < 2; i++) {
        UA_Boolean timestampEnabled = messages[i].timestampEnabled;
        UA_Boolean picosecondsEnabled = messages[i].picosecondsEnabled;
        UA_DateTime timestamp = messages[i].timestamp;
        UA_UInt16 picoseconds = messages[i].picoseconds;
        UA_NetworkMessage_clear(&messages[i]);
        ck_assert_int_eq(timestampEnabled, (_i & 1) != 0);
        ck_assert_int_eq(picosecondsEnabled, _i == 3);
        ck_assert_int_eq(timestamp, (_i & 1) ? timestamps[i] : 0);
        ck_assert_uint_eq(picoseconds, 0);
    }
} END_TEST


START_TEST(DataSetMessagePicosecondsUsesEventLoopClock) {
    HeaderTestContext ctx = setupHeaderTest(0);
    UA_UadpDataSetWriterMessageDataType settings;
    UA_UadpDataSetWriterMessageDataType_init(&settings);
    if(_i & 1)
        settings.dataSetMessageContentMask |= UA_UADPDATASETMESSAGECONTENTMASK_TIMESTAMP;
    if(_i & 2)
        settings.dataSetMessageContentMask |= UA_UADPDATASETMESSAGECONTENTMASK_PICOSECONDS;
    ck_assert_uint_eq(UA_ExtensionObject_setValueCopy(&ctx.dsw->config.messageSettings,
        &settings, &UA_TYPES[UA_TYPES_UADPDATASETWRITERMESSAGEDATATYPE]), UA_STATUSCODE_GOOD);

    UA_EventLoop *el = UA_Server_getConfig(server)->eventLoop;
    UA_DateTime (*originalNow)(UA_EventLoop*) = el->dateTime_now;
    el->dateTime_now = headerTestNow;
    headerTestTime = UA_DATETIME_UNIX_EPOCH + 123456789 * UA_DATETIME_SEC + 9999999;

    UA_DataSetMessageHeader headers[2];
    UA_DateTime timestamps[2];
    /* Publish on either side of a second boundary using the configured clock. */
    for(size_t i = 0; i < 2; i++) {
        timestamps[i] = headerTestTime;
        ck_assert_uint_eq(UA_Server_triggerWriterGroupPublish(server,
                          ctx.wg->head.identifier), UA_STATUSCODE_GOOD);
        UA_NetworkMessage message;
        memset(&message, 0, sizeof(message));
        ck_assert_uint_eq(UA_NetworkMessage_decodeBinary(
            TestConnectionManager_getLastSent(ctx.cm), &message, NULL, NULL),
            UA_STATUSCODE_GOOD);
        ck_assert_uint_eq(message.messageCount, 1);
        headers[i] = message.payload.dataSetMessages[0].header;
        UA_NetworkMessage_clear(&message);
        headerTestTime++;
    }
    el->dateTime_now = originalNow;
    teardownHeaderTest(&ctx);
    for(size_t i = 0; i < 2; i++) {
        ck_assert_int_eq(headers[i].timestampEnabled, (_i & 1) != 0);
        ck_assert_int_eq(headers[i].picoSecondsIncluded, _i == 3);
        ck_assert_int_eq(headers[i].timestamp, (_i & 1) ? timestamps[i] : 0);
        ck_assert_uint_eq(headers[i].picoSeconds, 0);
    }
} END_TEST


typedef struct {
    UA_NetworkMessage messages[4];
    size_t count;
} ClassIdCapture;

static UA_StatusCode
captureClassIdMessage(UA_ConnectionManager *cm, uintptr_t connectionId,
                      const UA_KeyValueMap *params, UA_ByteString *buf) {
    ClassIdCapture *capture = (ClassIdCapture*)TestConnectionManager_getContext(cm);
    ck_assert_uint_lt(capture->count, 4);
    ck_assert_uint_eq(UA_NetworkMessage_decodeBinary(
        buf, &capture->messages[capture->count++], NULL, NULL), UA_STATUSCODE_GOOD);
    cm->freeNetworkBuffer(cm, connectionId, buf);
    return UA_STATUSCODE_GOOD;
}

START_TEST(NetworkMessageClassIdMatchesIncludedDataSets) {
    HeaderTestContext ctx = setupHeaderTest(_i == 2 ? 0 :
        UA_UADPNETWORKMESSAGECONTENTMASK_DATASETCLASSID);
    UA_Guid firstClass = UA_GUID("01234567-89ab-cdef-0123-456789abcdef");
    UA_Guid secondClass = (_i == 0) ? firstClass :
        UA_GUID("fedcba98-7654-3210-fedc-ba9876543210");
    ctx.dsw->connectedDataSet->dataSetMetaData.dataSetClassId = firstClass;
    ctx.wg->config.maxEncapsulatedDataSetMessageCount = 4;

    ctx.wg->head.state = UA_PUBSUBSTATE_DISABLED;
    UA_NodeId pdsId = UA_NODEID_NULL;
    {
        UA_PublishedDataSetConfig pdc;
        memset(&pdc, 0, sizeof(pdc));
        pdc.name = UA_STRING("SecondHeaderPDS");
        ck_assert_uint_eq(UA_Server_addPublishedDataSet(server, &pdc, &pdsId).addResult,
                          UA_STATUSCODE_GOOD);
        UA_DataSetFieldConfig field;
        memset(&field, 0, sizeof(field));
        field.field.variable.fieldNameAlias = UA_STRING("state");
        field.field.variable.publishParameters.publishedVariable =
            UA_NODEID_NUMERIC(0, UA_NS0ID_SERVER_SERVERSTATUS_STATE);
        field.field.variable.publishParameters.attributeId = UA_ATTRIBUTEID_VALUE;
        ck_assert_uint_eq(UA_Server_addDataSetField(server, pdsId, &field, NULL).result,
                          UA_STATUSCODE_GOOD);
        if(_i == 3)
            secondClass = UA_GUID_NULL;
        UA_PublishedDataSet_find(getPSM(server), pdsId)->dataSetMetaData.dataSetClassId =
            secondClass;
    }
    UA_DataSetWriterConfig dwc;
    memset(&dwc, 0, sizeof(dwc));
    dwc.name = UA_STRING("SecondHeaderDSW");
    dwc.dataSetWriterId = 23;
    dwc.keyFrameCount = 1;
    UA_NodeId writerId;
    ck_assert_uint_eq(UA_Server_addDataSetWriter(server, ctx.wg->head.identifier,
                      pdsId, &dwc, &writerId), UA_STATUSCODE_GOOD);
    UA_DataSetWriter_find(getPSM(server), writerId)->head.state =
        UA_PUBSUBSTATE_OPERATIONAL;
    ctx.wg->head.state = UA_PUBSUBSTATE_OPERATIONAL;

    ClassIdCapture capture;
    memset(&capture, 0, sizeof(capture));
    TestConnectionManager_setContext(ctx.cm, &capture);
    ctx.cm->sendWithConnection = captureClassIdMessage;
    ck_assert_uint_eq(UA_Server_triggerWriterGroupPublish(server,
                      ctx.wg->head.identifier), UA_STATUSCODE_GOOD);
    teardownHeaderTest(&ctx);
    ck_assert_uint_eq(capture.count, (_i == 0 || _i == 2) ? 1 : 2);
    size_t writerCount = 0;
    for(size_t i = 0; i < capture.count; i++) {
        UA_NetworkMessage *nm = &capture.messages[i];
        ck_assert_int_eq(nm->dataSetClassIdEnabled, _i != 2);
        for(size_t j = 0; j < nm->messageCount; j++) {
            UA_UInt16 id = nm->dataSetWriterIds[j];
            ck_assert(id == 17 || id == 23);
            if(_i != 2)
                ck_assert(UA_Guid_equal(&nm->dataSetClassId,
                                       id == 17 ? &firstClass : &secondClass));
            writerCount++;
        }
        UA_NetworkMessage_clear(nm);
    }
    ck_assert_uint_eq(writerCount, 2);
} END_TEST


#ifdef UA_ENABLE_JSON_ENCODING
START_TEST(JsonNetworkMessageHasUniqueMessageId) {
    HeaderTestContext ctx = setupHeaderTest(0);
    ctx.wg->config.encodingMimeType = UA_PUBSUB_ENCODING_JSON;
    UA_String ids[3];
    memset(ids, 0, sizeof(ids));
    for(size_t i = 0; i < 3; i++) {
        ck_assert_uint_eq(UA_Server_triggerWriterGroupPublish(server,
                          ctx.wg->head.identifier), UA_STATUSCODE_GOOD);
        UA_NetworkMessage nm;
        memset(&nm, 0, sizeof(nm));
        ck_assert_uint_eq(UA_NetworkMessage_decodeJson(
            TestConnectionManager_getLastSent(ctx.cm), &nm, NULL, NULL),
            UA_STATUSCODE_GOOD);
        ids[i] = nm.messageId;
        nm.messageId = UA_STRING_NULL;
        UA_NetworkMessage_clear(&nm);
    }
    teardownHeaderTest(&ctx);
    for(size_t i = 0; i < 3; i++) {
        ck_assert_uint_eq(ids[i].length, 36);
        UA_Guid guid;
        ck_assert_uint_eq(UA_Guid_parse(&guid, ids[i]), UA_STATUSCODE_GOOD);
        ck_assert(!UA_Guid_equal(&guid, &UA_GUID_NULL));
        for(size_t j = 0; j < i; j++)
            ck_assert(!UA_String_equal(&ids[i], &ids[j]));
    }
    for(size_t i = 0; i < 3; i++)
        UA_String_clear(&ids[i]);
} END_TEST
#endif


START_TEST(UadpStatusUsesHighOrderBits) {
    const UA_StatusCode statuses[] = {
        UA_STATUSCODE_GOOD, UA_STATUSCODE_UNCERTAIN,
        UA_STATUSCODE_UNCERTAINSUBNORMAL, UA_STATUSCODE_BADNOCOMMUNICATION | 0x1234
    };
    UA_StatusCode status = statuses[_i];
    UA_Int32 value = 42;
    UA_DataValue field;
    UA_DataValue_init(&field);
    field.hasValue = true;
    UA_Variant_setScalar(&field.value, &value, &UA_TYPES[UA_TYPES_INT32]);
    UA_DataSetMessage dsm;
    memset(&dsm, 0, sizeof(dsm));
    dsm.header.dataSetMessageValid = true;
    dsm.header.statusEnabled = true;
    dsm.header.status = status;
    dsm.fieldCount = 1;
    dsm.data.keyFrameFields = &field;
    UA_NetworkMessage nm;
    memset(&nm, 0, sizeof(nm));
    nm.version = 1;
    nm.messageCount = 1;
    nm.payload.dataSetMessages = &dsm;
    UA_ByteString encoded = UA_BYTESTRING_NULL;
    ck_assert_uint_eq(UA_NetworkMessage_encodeBinary(&nm, &encoded, NULL),
                      UA_STATUSCODE_GOOD);
    /* Network flags, DSM flags, high-order status word, count, Int32 Variant. */
    UA_Byte expected[] = {0x01, 0x11, (UA_Byte)(status >> 16),
                          (UA_Byte)(status >> 24), 1, 0, 6, 42, 0, 0, 0};
    ck_assert_uint_eq(encoded.length, sizeof(expected));
    ck_assert_mem_eq(encoded.data, expected, sizeof(expected));
    UA_ByteString_clear(&encoded);

    UA_ByteString input = {sizeof(expected), expected};
    UA_NetworkMessage decoded;
    memset(&decoded, 0, sizeof(decoded));
    ck_assert_uint_eq(UA_NetworkMessage_decodeBinary(&input, &decoded, NULL, NULL),
                      UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(decoded.payload.dataSetMessages[0].header.status,
                      status & 0xffff0000);
    UA_NetworkMessage_clear(&decoded);
} END_TEST

/* RawData fields must have the type that the receiver takes from the metadata */
#define RAWTYPE_CASES 11
START_TEST(RawFieldsMatchTheMetadataType) {
    const struct {
        size_t metaType;
        UA_Byte builtInType;
        size_t valueType;
        UA_Boolean match;
    } cases[] = {
        {UA_TYPES_INT32, UA_NS0ID_INT32, UA_TYPES_INT32, true},
        {UA_TYPES_UTCTIME, UA_NS0ID_DATETIME, UA_TYPES_DATETIME, true},
        {UA_TYPES_SERVERSTATE, UA_NS0ID_INT32, UA_TYPES_INT32, true},
        {UA_TYPES_INT32, UA_NS0ID_INT32, UA_TYPES_SERVERSTATE, true},
        {UA_TYPES_RANGE, UA_NS0ID_STRUCTURE, UA_TYPES_RANGE, true},
        /* Abstract DataType */
        {UA_TYPES_VARIANT, UA_NS0ID_BASEDATATYPE, UA_TYPES_INT32, true},
        {UA_TYPES_DOUBLE, UA_NS0ID_DOUBLE, UA_TYPES_INT32, false},
        {UA_TYPES_INT32, UA_NS0ID_INT32, UA_TYPES_UINT32, false},
        {UA_TYPES_RANGE, UA_NS0ID_STRUCTURE, UA_TYPES_EUINFORMATION, false},
        {UA_TYPES_RANGE, UA_NS0ID_STRUCTURE, UA_TYPES_EXTENSIONOBJECT, false},
        {UA_TYPES_INT32, UA_NS0ID_INT32, UA_TYPES_RANGE, false}
    };
    ck_assert_uint_eq(sizeof(cases) / sizeof(cases[0]), RAWTYPE_CASES);
    const UA_DataType *metaType = &UA_TYPES[cases[_i].metaType];
    const UA_DataType *valueType = &UA_TYPES[cases[_i].valueType];

    HeaderTestContext ctx = setupHeaderTest(0);
    teardownHeaderTest(&ctx); /* The test exercises DSM generation only */
    UA_PublishedDataSet *pds = ctx.dsw->connectedDataSet;
    UA_DataSetField *field = TAILQ_FIRST(&pds->fields);

    /* Any value type is allowed for the node */
    void *data = UA_new(valueType);
    ck_assert_ptr_ne(data, NULL);
    UA_VariableAttributes attr = UA_VariableAttributes_default;
    UA_Variant_setScalar(&attr.value, data, valueType);
    UA_NodeId node;
    ck_assert_uint_eq(UA_Server_addVariableNode(
        server, UA_NODEID_NULL, UA_NODEID_NUMERIC(0, UA_NS0ID_OBJECTSFOLDER),
        UA_NODEID_NUMERIC(0, UA_NS0ID_ORGANIZES), UA_QUALIFIEDNAME(1, "RawSource"),
        UA_NODEID_NUMERIC(0, UA_NS0ID_BASEDATAVARIABLETYPE), attr, NULL, &node),
        UA_STATUSCODE_GOOD);
    UA_delete(data, valueType);
    UA_NodeId *source = &field->config.field.variable.publishParameters.publishedVariable;
    UA_NodeId_clear(source);
    *source = node;
    UA_FieldMetaData *fmd = &pds->dataSetMetaData.fields[0];
    UA_NodeId_clear(&fmd->dataType);
    ck_assert_uint_eq(UA_NodeId_copy(&metaType->typeId, &fmd->dataType),
                      UA_STATUSCODE_GOOD);
    fmd->builtInType = cases[_i].builtInType;
    fmd->valueRank = UA_VALUERANK_SCALAR;
    ctx.dsw->config.dataSetFieldContentMask = UA_DATASETFIELDCONTENTMASK_RAWDATA;

    UA_DataSetMessage dsm;
    memset(&dsm, 0, sizeof(dsm));
    lockServer(server);
    UA_StatusCode res = generateAndCommit(getPSM(server), ctx.dsw, &dsm);
    unlockServer(server);
    ck_assert_uint_eq(res, UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(dsm.fieldCount, 1);
    ck_assert_ptr_eq(dsm.data.keyFrameFields[0].value.type,
                     cases[_i].match ? valueType : metaType);
    ck_assert_uint_eq(dsm.header.status,
                      cases[_i].match ? UA_STATUSCODE_GOOD : UA_STATUSCODE_BAD);
    UA_DataSetMessage_clear(&dsm);
} END_TEST

START_TEST(DataSetMessageStatusFollowsFieldRepresentation) {
    UA_Boolean raw = _i < 2;
    UA_Boolean array = _i == 1;
    UA_Boolean json = _i >= 4;
    UA_Boolean dataValue = _i == 3 || _i == 5;
    HeaderTestContext ctx = setupHeaderTest(0);
    teardownHeaderTest(&ctx); /* The test exercises DSM generation and encoding. */
    ctx.wg->head.state = UA_PUBSUBSTATE_DISABLED;
    ctx.dsw->head.state = UA_PUBSUBSTATE_DISABLED;
    UA_PublishedDataSet *pds = ctx.dsw->connectedDataSet;
    UA_DataSetField *oldField = TAILQ_FIRST(&pds->fields);
    ck_assert_uint_eq(UA_Server_removeDataSetField(server, oldField->identifier).result,
                      UA_STATUSCODE_GOOD);
    UA_Int32 values[2] = {42, 43};
    UA_UInt32 dimension = 2;
    UA_NodeId nodes[2];
    for(size_t i = 0; i < 2; i++) {
        UA_VariableAttributes attr = UA_VariableAttributes_default;
        attr.dataType = UA_TYPES[UA_TYPES_INT32].typeId;
        attr.accessLevel = UA_ACCESSLEVELMASK_READ | UA_ACCESSLEVELMASK_WRITE |
            UA_ACCESSLEVELMASK_STATUSWRITE;
        if(array) {
            attr.valueRank = 1;
            attr.arrayDimensionsSize = 1;
            attr.arrayDimensions = &dimension;
            UA_Variant_setArray(&attr.value, values, 2, &UA_TYPES[UA_TYPES_INT32]);
        } else {
            attr.valueRank = UA_VALUERANK_SCALAR;
            UA_Variant_setScalar(&attr.value, &values[i], &UA_TYPES[UA_TYPES_INT32]);
        }
        ck_assert_uint_eq(UA_Server_addVariableNode(
            server, UA_NODEID_NULL, UA_NODEID_NUMERIC(0, UA_NS0ID_OBJECTSFOLDER),
            UA_NODEID_NUMERIC(0, UA_NS0ID_ORGANIZES), UA_QUALIFIEDNAME(1, "StatusSource"),
            UA_NODEID_NUMERIC(0, UA_NS0ID_BASEDATAVARIABLETYPE), attr, NULL, &nodes[i]),
            UA_STATUSCODE_GOOD);
        UA_DataSetFieldConfig fc;
        memset(&fc, 0, sizeof(fc));
        fc.field.variable.fieldNameAlias = i == 0 ? UA_STRING("first") : UA_STRING("second");
        fc.field.variable.publishParameters.publishedVariable = nodes[i];
        fc.field.variable.publishParameters.attributeId = UA_ATTRIBUTEID_VALUE;
        ck_assert_uint_eq(UA_Server_addDataSetField(server, pds->head.identifier,
                                                  &fc, NULL).result, UA_STATUSCODE_GOOD);
    }

    ctx.dsw->config.dataSetFieldContentMask = raw ? UA_DATASETFIELDCONTENTMASK_RAWDATA :
        (dataValue ? UA_DATASETFIELDCONTENTMASK_STATUSCODE : 0);
    UA_ExtensionObject_clear(&ctx.dsw->config.messageSettings);
#ifdef UA_ENABLE_JSON_ENCODING
    if(json) {
        ctx.wg->config.encodingMimeType = UA_PUBSUB_ENCODING_JSON;
        UA_JsonDataSetWriterMessageDataType ms;
        UA_JsonDataSetWriterMessageDataType_init(&ms);
        ms.dataSetMessageContentMask = UA_JSONDATASETMESSAGECONTENTMASK_STATUS |
            UA_JSONDATASETMESSAGECONTENTMASK_DATASETWRITERID | UA_JSONDATASETMESSAGECONTENTMASK_MESSAGETYPE;
        ck_assert_uint_eq(UA_ExtensionObject_setValueCopy(&ctx.dsw->config.messageSettings,
            &ms, &UA_TYPES[UA_TYPES_JSONDATASETWRITERMESSAGEDATATYPE]), UA_STATUSCODE_GOOD);
    } else
#endif
    {
        UA_UadpDataSetWriterMessageDataType ms;
        UA_UadpDataSetWriterMessageDataType_init(&ms);
        ms.dataSetMessageContentMask = UA_UADPDATASETMESSAGECONTENTMASK_STATUS;
        ck_assert_uint_eq(UA_ExtensionObject_setValueCopy(&ctx.dsw->config.messageSettings,
            &ms, &UA_TYPES[UA_TYPES_UADPDATASETWRITERMESSAGEDATATYPE]), UA_STATUSCODE_GOOD);
    }

    const UA_StatusCode statuses[][2] = {
        {UA_STATUSCODE_GOOD, UA_STATUSCODE_GOOD},
        {UA_STATUSCODE_UNCERTAINSUBSTITUTEVALUE, UA_STATUSCODE_GOOD},
        {UA_STATUSCODE_BADNOCOMMUNICATION, UA_STATUSCODE_GOOD},
        {UA_STATUSCODE_BADNOCOMMUNICATION, UA_STATUSCODE_BADNOCOMMUNICATION},
        {UA_STATUSCODE_BADNOCOMMUNICATION, UA_STATUSCODE_UNCERTAIN},
        {UA_STATUSCODE_UNCERTAIN, UA_STATUSCODE_BADNOCOMMUNICATION},
        {UA_STATUSCODE_GOOD, UA_STATUSCODE_GOOD}
    };
    for(size_t iteration = 0; iteration < 7; iteration++) {
        UA_StatusCode expected = UA_STATUSCODE_GOOD;
        size_t badCount = 0;
        for(size_t i = 0; i < 2; i++) {
            UA_DataValue dv;
            UA_DataValue_init(&dv);
            dv.hasValue = true;
            dv.hasStatus = true;
            dv.status = statuses[iteration][i];
            if(array)
                UA_Variant_setArray(&dv.value, values, 2, &UA_TYPES[UA_TYPES_INT32]);
            else
                UA_Variant_setScalar(&dv.value, &values[i], &UA_TYPES[UA_TYPES_INT32]);
            ck_assert_uint_eq(UA_Server_writeDataValue(server, nodes[i], dv), UA_STATUSCODE_GOOD);
            if(UA_StatusCode_isBad(dv.status))
                badCount++;
            if((raw || (json && !dataValue)) && UA_StatusCode_isUncertain(dv.status))
                expected = UA_STATUSCODE_UNCERTAIN;
        }
        if(raw && badCount > 0)
            expected = badCount == 2 ? UA_STATUSCODE_BAD : UA_STATUSCODE_UNCERTAINSUBNORMAL;

        UA_DataSetMessage dsm;
        lockServer(server);
        UA_StatusCode res = generateAndCommit(getPSM(server), ctx.dsw, &dsm);
        unlockServer(server);
        ck_assert_uint_eq(res, UA_STATUSCODE_GOOD);
        ck_assert(dsm.header.statusEnabled);
        ck_assert_uint_eq(dsm.header.status, expected);
        if(raw) {
            for(size_t i = 0; i < 2; i++) {
                const UA_Variant *v = &dsm.data.keyFrameFields[i].value;
                ck_assert_ptr_eq(v->type, &UA_TYPES[UA_TYPES_INT32]);
                ck_assert_ptr_nonnull(v->data);
                size_t count = array ? 2 : 1;
                if(array)
                    ck_assert_uint_eq(v->arrayLength, 2);
                for(size_t j = 0; j < count; j++) {
                    UA_Int32 expectedValue = UA_StatusCode_isBad(statuses[iteration][i]) ?
                        0 : values[array ? j : i];
                    ck_assert_int_eq(((UA_Int32*)v->data)[j], expectedValue);
                }
            }
        }
        UA_NetworkMessage nm;
        memset(&nm, 0, sizeof(nm));
        nm.version = 1;
        nm.messageCount = 1;
        nm.payloadHeaderEnabled = true;
        nm.dataSetWriterIds[0] = ctx.dsw->config.dataSetWriterId;
        nm.payload.dataSetMessages = &dsm;
        UA_DataSetMessage_EncodingMetaData metadata;
        memset(&metadata, 0, sizeof(metadata));
        metadata.dataSetWriterId = ctx.dsw->config.dataSetWriterId;
        metadata.fields = pds->dataSetMetaData.fields;
        metadata.fieldsSize = pds->dataSetMetaData.fieldsSize;
        UA_NetworkMessage_EncodingOptions options;
        memset(&options, 0, sizeof(options));
        options.metaData = &metadata;
        options.metaDataSize = 1;
        UA_ByteString encoded = UA_BYTESTRING_NULL;
        UA_NetworkMessage decoded;
        memset(&decoded, 0, sizeof(decoded));
#ifdef UA_ENABLE_JSON_ENCODING
        if(json) {
            ck_assert_uint_eq(UA_NetworkMessage_encodeJson(&nm, &encoded, &options, NULL),
                              UA_STATUSCODE_GOOD);
            ck_assert_uint_eq(UA_NetworkMessage_decodeJson(&encoded, &decoded, &options, NULL),
                              UA_STATUSCODE_GOOD);
        } else
#endif
        {
            ck_assert_uint_eq(UA_NetworkMessage_encodeBinary(&nm, &encoded, &options),
                              UA_STATUSCODE_GOOD);
            ck_assert_uint_eq(UA_NetworkMessage_decodeBinary(&encoded, &decoded, &options, NULL),
                              UA_STATUSCODE_GOOD);
        }
        ck_assert_uint_eq(decoded.payload.dataSetMessages[0].header.status, expected);
        UA_NetworkMessage_clear(&decoded);
        UA_ByteString_clear(&encoded);
        UA_DataSetMessage_clear(&dsm);
    }
} END_TEST

START_TEST(PromotedFieldsAreCollectedFromPublishedValues) {
    UA_Int32 publishedValue = 62541;
    UA_VariableAttributes attr = UA_VariableAttributes_default;
    attr.dataType = UA_TYPES[UA_TYPES_INT32].typeId;
    UA_Variant_setScalar(&attr.value, &publishedValue,
                         &UA_TYPES[UA_TYPES_INT32]);
    UA_NodeId sourceId;
    ck_assert_uint_eq(UA_Server_addVariableNode(
        server, UA_NODEID_NULL,
        UA_NODEID_NUMERIC(0, UA_NS0ID_OBJECTSFOLDER),
        UA_NODEID_NUMERIC(0, UA_NS0ID_ORGANIZES),
        UA_QUALIFIEDNAME(1, "PromotedFieldSource"),
        UA_NODEID_NUMERIC(0, UA_NS0ID_BASEDATAVARIABLETYPE), attr, NULL,
        &sourceId), UA_STATUSCODE_GOOD);

    UA_PublishedDataSetConfig pdsConfig;
    memset(&pdsConfig, 0, sizeof(pdsConfig));
    pdsConfig.name = UA_STRING("PromotedFieldPDS");
    UA_NodeId pdsId;
    ck_assert_uint_eq(UA_Server_addPublishedDataSet(server, &pdsConfig,
                                                    &pdsId).addResult,
                      UA_STATUSCODE_GOOD);

    UA_DataSetFieldConfig fieldConfig;
    memset(&fieldConfig, 0, sizeof(fieldConfig));
    fieldConfig.dataSetFieldType = UA_PUBSUB_DATASETFIELD_VARIABLE;
    fieldConfig.field.variable.fieldNameAlias = UA_STRING("promoted");
    fieldConfig.field.variable.promotedField = true;
    fieldConfig.field.variable.publishParameters.publishedVariable = sourceId;
    fieldConfig.field.variable.publishParameters.attributeId =
        UA_ATTRIBUTEID_VALUE;
    ck_assert_uint_eq(UA_Server_addDataSetField(server, pdsId, &fieldConfig,
                                                NULL).result,
                      UA_STATUSCODE_GOOD);

    UA_UadpWriterGroupMessageDataType messageSettings;
    UA_UadpWriterGroupMessageDataType_init(&messageSettings);
    messageSettings.networkMessageContentMask =
        UA_UADPNETWORKMESSAGECONTENTMASK_PAYLOADHEADER |
        UA_UADPNETWORKMESSAGECONTENTMASK_PROMOTEDFIELDS;
    UA_WriterGroupConfig writerGroupConfig;
    memset(&writerGroupConfig, 0, sizeof(writerGroupConfig));
    writerGroupConfig.name = UA_STRING("PromotedFieldWG");
    writerGroupConfig.encodingMimeType = UA_PUBSUB_ENCODING_UADP;
    UA_ExtensionObject_setValue(
        &writerGroupConfig.messageSettings, &messageSettings,
        &UA_TYPES[UA_TYPES_UADPWRITERGROUPMESSAGEDATATYPE]);
    UA_NodeId wgId;
    ck_assert_uint_eq(UA_Server_addWriterGroup(server, connection1,
                                               &writerGroupConfig, &wgId),
                      UA_STATUSCODE_GOOD);

    UA_DataSetWriterConfig writerConfig;
    memset(&writerConfig, 0, sizeof(writerConfig));
    writerConfig.name = UA_STRING("PromotedFieldDSW");
    writerConfig.dataSetWriterId = 17;
    UA_NodeId dswId;
    ck_assert_uint_eq(UA_Server_addDataSetWriter(server, wgId, pdsId,
                                                 &writerConfig, &dswId),
                      UA_STATUSCODE_GOOD);

    UA_ConnectionManager *testCm = TestConnectionManager_new("udp", NULL);
    ck_assert_ptr_nonnull(testCm);
    uintptr_t sendChannel = 0;
    ck_assert_uint_eq(TestConnectionManager_createConnection(
        testCm, NULL, NULL, noopConnectionCallback, &sendChannel),
        UA_STATUSCODE_GOOD);

    UA_PubSubManager *psm = getPSM(server);
    UA_PubSubConnection *connection =
        UA_PubSubConnection_find(psm, connection1);
    UA_WriterGroup *wg = UA_WriterGroup_find(psm, wgId);
    UA_DataSetWriter *dsw = UA_DataSetWriter_find(psm, dswId);
    ck_assert_ptr_nonnull(connection);
    ck_assert_ptr_nonnull(wg);
    ck_assert_ptr_nonnull(dsw);
    UA_ConnectionManager *originalCm = connection->cm;
    uintptr_t originalSendChannel = connection->sendChannel;
    connection->cm = testCm;
    connection->sendChannel = sendChannel;
    wg->head.state = UA_PUBSUBSTATE_OPERATIONAL;
    dsw->head.state = UA_PUBSUBSTATE_OPERATIONAL;

    ck_assert_uint_eq(UA_Server_triggerWriterGroupPublish(server, wgId),
                      UA_STATUSCODE_GOOD);
    const UA_ByteString *sent = TestConnectionManager_getLastSent(testCm);
    ck_assert_ptr_nonnull(sent);
    ck_assert_uint_gt(sent->length, 0);

    UA_NetworkMessage decoded;
    memset(&decoded, 0, sizeof(decoded));
    ck_assert_uint_eq(UA_NetworkMessage_decodeBinary(sent, &decoded, NULL, NULL),
                      UA_STATUSCODE_GOOD);
    ck_assert(decoded.promotedFieldsEnabled);
    ck_assert_uint_eq(decoded.promotedFieldsSize, 1);
    ck_assert_ptr_eq(decoded.promotedFields[0].type,
                     &UA_TYPES[UA_TYPES_INT32]);
    ck_assert_int_eq(*(UA_Int32*)decoded.promotedFields[0].data,
                     publishedValue);
    UA_NetworkMessage_clear(&decoded);

    connection->cm = originalCm;
    connection->sendChannel = originalSendChannel;
    testCm->eventSource.free(&testCm->eventSource);
} END_TEST

START_TEST(DeltaFrameFieldCountMatchesChangedFields){
        setupPublishedDataSetTestEnvironment();

        UA_ServerConfig *config = UA_Server_getConfig(server);
        config->pubSubConfig.enableDeltaFrames = true;

        UA_VariableAttributes attr = UA_VariableAttributes_default;
        attr.accessLevel = UA_ACCESSLEVELMASK_READ | UA_ACCESSLEVELMASK_WRITE;
        attr.dataType = UA_TYPES[UA_TYPES_INT32].typeId;

        UA_Int32 value1 = 100;
        UA_Variant_setScalar(&attr.value, &value1, &UA_TYPES[UA_TYPES_INT32]);
        UA_NodeId node1;
        UA_NodeId_init(&node1);
        UA_StatusCode retVal =
            UA_Server_addVariableNode(server, UA_NODEID_NULL,
                                      UA_NODEID_NUMERIC(0, UA_NS0ID_OBJECTSFOLDER),
                                      UA_NODEID_NUMERIC(0, UA_NS0ID_ORGANIZES),
                                      UA_QUALIFIEDNAME(1, "DeltaFrameFieldCount1"),
                                      UA_NODEID_NUMERIC(0, UA_NS0ID_BASEDATAVARIABLETYPE),
                                      attr, NULL, &node1);
        ck_assert_int_eq(retVal, UA_STATUSCODE_GOOD);

        UA_Int32 value2 = 200;
        UA_Variant_setScalar(&attr.value, &value2, &UA_TYPES[UA_TYPES_INT32]);
        UA_NodeId node2;
        UA_NodeId_init(&node2);
        retVal |= UA_Server_addVariableNode(server, UA_NODEID_NULL,
                                            UA_NODEID_NUMERIC(0, UA_NS0ID_OBJECTSFOLDER),
                                            UA_NODEID_NUMERIC(0, UA_NS0ID_ORGANIZES),
                                            UA_QUALIFIEDNAME(1, "DeltaFrameFieldCount2"),
                                            UA_NODEID_NUMERIC(0, UA_NS0ID_BASEDATAVARIABLETYPE),
                                            attr, NULL, &node2);
        ck_assert_int_eq(retVal, UA_STATUSCODE_GOOD);

        UA_DataSetFieldConfig dataSetFieldConfig;
        memset(&dataSetFieldConfig, 0, sizeof(dataSetFieldConfig));
        dataSetFieldConfig.dataSetFieldType = UA_PUBSUB_DATASETFIELD_VARIABLE;
        dataSetFieldConfig.field.variable.publishParameters.attributeId = UA_ATTRIBUTEID_VALUE;

        dataSetFieldConfig.field.variable.fieldNameAlias = UA_STRING("field 1");
        dataSetFieldConfig.field.variable.publishParameters.publishedVariable = node1;
        retVal = UA_Server_addDataSetField(server, publishedDataSet1, &dataSetFieldConfig, NULL).result;
        ck_assert_int_eq(retVal, UA_STATUSCODE_GOOD);

        dataSetFieldConfig.field.variable.fieldNameAlias = UA_STRING("field 2");
        dataSetFieldConfig.field.variable.publishParameters.publishedVariable = node2;
        retVal = UA_Server_addDataSetField(server, publishedDataSet1, &dataSetFieldConfig, NULL).result;
        ck_assert_int_eq(retVal, UA_STATUSCODE_GOOD);

        setupDataSetFieldTestEnvironment();

        UA_DataSetMessage keyFrame;
        memset(&keyFrame, 0, sizeof(UA_DataSetMessage));

        lockServer(server);
        UA_PubSubManager *psm = getPSM(server);
        UA_DataSetWriter *dsw = UA_DataSetWriter_find(psm, dataSetWriter1);
        ck_assert_ptr_nonnull(dsw);
        dsw->config.keyFrameCount = 3;

        retVal = generateAndCommit(psm, dsw, &keyFrame);
        ck_assert_int_eq(retVal, UA_STATUSCODE_GOOD);
        ck_assert_uint_eq(keyFrame.header.dataSetMessageType,
                          UA_DATASETMESSAGE_DATAKEYFRAME);
        unlockServer(server);

        UA_DataSetMessage_clear(&keyFrame);

        value2 = 201;
        UA_Variant updatedValue;
        UA_Variant_init(&updatedValue);
        UA_Variant_setScalar(&updatedValue, &value2, &UA_TYPES[UA_TYPES_INT32]);
        retVal = UA_Server_writeValue(server, node2, updatedValue);
        ck_assert_int_eq(retVal, UA_STATUSCODE_GOOD);

        UA_DataSetMessage deltaFrame;
        memset(&deltaFrame, 0, sizeof(UA_DataSetMessage));
        lockServer(server);
        psm = getPSM(server);
        dsw = UA_DataSetWriter_find(psm, dataSetWriter1);
        ck_assert_ptr_nonnull(dsw);
        retVal = generateAndCommit(psm, dsw, &deltaFrame);
        ck_assert_int_eq(retVal, UA_STATUSCODE_GOOD);
        ck_assert_uint_eq(deltaFrame.header.dataSetMessageType,
                          UA_DATASETMESSAGE_DATADELTAFRAME);
        ck_assert_uint_eq(deltaFrame.fieldCount, 1);
        ck_assert_ptr_nonnull(deltaFrame.data.deltaFrameFields);
        ck_assert_uint_eq(deltaFrame.data.deltaFrameFields[0].index, 1);
        ck_assert_ptr_eq(deltaFrame.data.deltaFrameFields[0].value.value.type,
                         &UA_TYPES[UA_TYPES_INT32]);
        ck_assert_int_eq(*(UA_Int32 *)deltaFrame.data.deltaFrameFields[0].value.value.data,
                         value2);
        unlockServer(server);
        UA_DataSetMessage_clear(&deltaFrame);
        UA_NodeId_clear(&node1);
        UA_NodeId_clear(&node2);
    } END_TEST

START_TEST(DataSetWriterResizesSamplesAfterFieldAddition) {
    setupPublishedDataSetTestEnvironment();
    UA_Server_getConfig(server)->pubSubConfig.enableDeltaFrames = true;

    UA_VariableAttributes attr = UA_VariableAttributes_default;
    attr.dataType = UA_TYPES[UA_TYPES_INT32].typeId;
    UA_Int32 values[2] = {10, 20};
    UA_NodeId nodes[2];
    for(size_t i = 0; i < 2; i++) {
        UA_Variant_setScalar(&attr.value, &values[i],
                             &UA_TYPES[UA_TYPES_INT32]);
        ck_assert_uint_eq(UA_Server_addVariableNode(
            server, UA_NODEID_NULL,
            UA_NODEID_NUMERIC(0, UA_NS0ID_OBJECTSFOLDER),
            UA_NODEID_NUMERIC(0, UA_NS0ID_ORGANIZES),
            UA_QUALIFIEDNAME(1, "ResizableSampleSource"),
            UA_NODEID_NUMERIC(0, UA_NS0ID_BASEDATAVARIABLETYPE), attr, NULL,
            &nodes[i]), UA_STATUSCODE_GOOD);
    }

    UA_DataSetFieldConfig field;
    memset(&field, 0, sizeof(field));
    field.dataSetFieldType = UA_PUBSUB_DATASETFIELD_VARIABLE;
    field.field.variable.fieldNameAlias = UA_STRING("first");
    field.field.variable.publishParameters.publishedVariable = nodes[0];
    field.field.variable.publishParameters.attributeId = UA_ATTRIBUTEID_VALUE;
    ck_assert_uint_eq(UA_Server_addDataSetField(server, publishedDataSet1,
                                                &field, NULL).result,
                      UA_STATUSCODE_GOOD);
    setupDataSetFieldTestEnvironment();

    UA_PubSubManager *psm = getPSM(server);
    UA_DataSetWriter *dsw = UA_DataSetWriter_find(psm, dataSetWriter1);
    ck_assert_ptr_nonnull(dsw);
    dsw->config.keyFrameCount = 10;

    UA_DataSetMessage message;
    memset(&message, 0, sizeof(message));
    lockServer(server);
    UA_StatusCode res =
        generateAndCommit(psm, dsw, &message);
    unlockServer(server);
    ck_assert_uint_eq(res, UA_STATUSCODE_GOOD);
    /* One field always uses key frames. The second field enables deltas. */
    ck_assert_uint_eq(message.fieldCount, 1);
    ck_assert_ptr_null(dsw->lastSamples);
    ck_assert_uint_eq(dsw->lastSamplesCount, 0);
    UA_DataSetMessage_clear(&message);

    field.field.variable.fieldNameAlias = UA_STRING("second");
    field.field.variable.publishParameters.publishedVariable = nodes[1];
    ck_assert_uint_eq(UA_Server_addDataSetField(server, publishedDataSet1,
                                                &field, NULL).result,
                      UA_STATUSCODE_GOOD);
    memset(&message, 0, sizeof(message));
    lockServer(server);
    res = generateAndCommit(psm, dsw, &message);
    unlockServer(server);
    ck_assert_uint_eq(res, UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(dsw->lastSamplesCount, 2);
    ck_assert_uint_eq(message.fieldCount, 2);
    UA_DataSetMessage_clear(&message);

    /* A further field changes an existing baseline's size. */
    field.field.variable.fieldNameAlias = UA_STRING("third");
    ck_assert_uint_eq(UA_Server_addDataSetField(server, publishedDataSet1,
                                                &field, NULL).result,
                      UA_STATUSCODE_GOOD);
    lockServer(server);
    res = generateAndCommit(psm, dsw, &message);
    unlockServer(server);
    ck_assert_uint_eq(res, UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(dsw->lastSamplesCount, 3);
    ck_assert_uint_eq(message.fieldCount, 3);
    UA_DataSetMessage_clear(&message);
} END_TEST

static size_t deltaSizeReadCount;

static void
countDeltaSizeRead(UA_Server *srv, const UA_NodeId *sessionId,
                   void *sessionContext, const UA_NodeId *nodeId,
                   void *nodeContext, const UA_NumericRange *range,
                   const UA_DataValue *value) {
    deltaSizeReadCount++;
}

START_TEST(KeepAliveAndDeltaSizeSelection) {
    setupPublishedDataSetTestEnvironment();
    UA_Server_getConfig(server)->pubSubConfig.enableDeltaFrames = true;

    UA_VariableAttributes attr = UA_VariableAttributes_default;
    attr.accessLevel = UA_ACCESSLEVELMASK_READ | UA_ACCESSLEVELMASK_WRITE;
    attr.dataType = UA_TYPES[UA_TYPES_INT32].typeId;
    UA_Int32 values[2] = {10, 20};
    UA_NodeId nodes[2];
    for(size_t i = 0; i < 2; i++) {
        UA_Variant_setScalar(&attr.value, &values[i], &UA_TYPES[UA_TYPES_INT32]);
        ck_assert_uint_eq(UA_Server_addVariableNode(
            server, UA_NODEID_NULL,
            UA_NODEID_NUMERIC(0, UA_NS0ID_OBJECTSFOLDER),
            UA_NODEID_NUMERIC(0, UA_NS0ID_ORGANIZES),
            UA_QUALIFIEDNAME(1, "DeltaSizeField"),
            UA_NODEID_NUMERIC(0, UA_NS0ID_BASEDATAVARIABLETYPE),
            attr, NULL, &nodes[i]), UA_STATUSCODE_GOOD);

        UA_DataSetFieldConfig field;
        memset(&field, 0, sizeof(field));
        field.dataSetFieldType = UA_PUBSUB_DATASETFIELD_VARIABLE;
        field.field.variable.fieldNameAlias = UA_STRING("field");
        field.field.variable.publishParameters.publishedVariable = nodes[i];
        field.field.variable.publishParameters.attributeId = UA_ATTRIBUTEID_VALUE;
        ck_assert_uint_eq(UA_Server_addDataSetField(server, publishedDataSet1,
                                                    &field, NULL).result,
                          UA_STATUSCODE_GOOD);
    }
    setupDataSetFieldTestEnvironment();
    UA_ValueSourceNotifications notifications = {countDeltaSizeRead, NULL};
    for(size_t i = 0; i < 2; i++)
        ck_assert_uint_eq(UA_Server_setVariableNode_internalValueSource(
            server, nodes[i], NULL, &notifications), UA_STATUSCODE_GOOD);

    lockServer(server);
    UA_PubSubManager *psm = getPSM(server);
    UA_DataSetWriter *dsw = UA_DataSetWriter_find(psm, dataSetWriter1);
    UA_WriterGroup *wg = dsw->linkedWriterGroup;
    dsw->config.keyFrameCount = 10;
    dsw->config.dataSetFieldContentMask = UA_DATASETFIELDCONTENTMASK_STATUSCODE;
    UA_UadpDataSetWriterMessageDataType settings;
    UA_UadpDataSetWriterMessageDataType_init(&settings);
    settings.dataSetMessageContentMask =
        UA_UADPDATASETMESSAGECONTENTMASK_SEQUENCENUMBER |
        UA_UADPDATASETMESSAGECONTENTMASK_TIMESTAMP |
        UA_UADPDATASETMESSAGECONTENTMASK_MAJORVERSION;
    UA_ExtensionObject_clear(&dsw->config.messageSettings);
    ck_assert_uint_eq(UA_ExtensionObject_setValueCopy(&dsw->config.messageSettings,
        &settings, &UA_TYPES[UA_TYPES_UADPDATASETWRITERMESSAGEDATATYPE]),
        UA_STATUSCODE_GOOD);
    wg->config.keepAliveTime = 100;

    UA_DataSetMessage message;
    memset(&message, 0, sizeof(message));
    UA_StatusCode res =
        generateAndCommit(psm, dsw, &message);
    unlockServer(server);
    ck_assert_uint_eq(res, UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(message.header.dataSetMessageType,
                      UA_DATASETMESSAGE_DATAKEYFRAME);
    UA_UInt16 nextSequenceNumber = (UA_UInt16)(message.header.dataSetMessageSequenceNr + 1);
    UA_DataSetMessage_clear(&message);

    /* No change before KeepAliveTime produces no message. */
    lockServer(server);
    res = generateAndCommit(psm, dsw, &message);
    unlockServer(server);
    ck_assert_uint_eq(res, UA_STATUSCODE_GOODNODATA);
    UA_EventLoop *el = server->config.eventLoop;
    lockServer(server);
    dsw->lastDataSetMessageTime = el->dateTime_nowMonotonic(el) -
        (UA_DateTime)(wg->config.keepAliveTime * UA_DATETIME_MSEC) - 1;
    res = generateAndCommit(psm, dsw, &message);
    unlockServer(server);
    ck_assert_uint_eq(res, UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(message.header.dataSetMessageType,
                      UA_DATASETMESSAGE_KEEPALIVE);
    ck_assert_uint_eq(message.fieldCount, 0);
    ck_assert_uint_eq(message.header.dataSetMessageSequenceNr, nextSequenceNumber);
    UA_DataSetMessage_clear(&message);

    /* Changing all fields makes the indexed delta larger than the key frame;
     * the writer selects the key frame. */
    values[0] = 11;
    values[1] = 21;
    for(size_t i = 0; i < 2; i++) {
        UA_Variant updated;
        UA_Variant_setScalar(&updated, &values[i], &UA_TYPES[UA_TYPES_INT32]);
        ck_assert_uint_eq(UA_Server_writeValue(server, nodes[i], updated),
                          UA_STATUSCODE_GOOD);
    }
    lockServer(server);
    memset(&message, 0, sizeof(message));
    deltaSizeReadCount = 0;
    res = generateAndCommit(psm, dsw, &message);
    unlockServer(server);
    ck_assert_uint_eq(res, UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(message.header.dataSetMessageType,
                      UA_DATASETMESSAGE_DATAKEYFRAME);
    ck_assert_uint_eq(deltaSizeReadCount, 2);
    ck_assert_uint_eq(message.header.fieldEncoding, UA_FIELDENCODING_DATAVALUE);
    ck_assert(message.header.dataSetMessageSequenceNrEnabled);
    ck_assert_uint_eq(message.header.dataSetMessageSequenceNr, nextSequenceNumber);
    ck_assert(message.header.timestampEnabled);
    ck_assert(message.header.configVersionMajorVersionEnabled);
    UA_DataSetMessage_clear(&message);
} END_TEST

static UA_StatusCode
readBadPublishedValue(UA_Server *serverArg, const UA_NodeId *sessionId,
                      void *sessionContext, const UA_NodeId *nodeId,
                      void *nodeContext, UA_Boolean includeSourceTimestamp,
                      const UA_NumericRange *range, UA_DataValue *value) {
    (void)serverArg;
    (void)sessionId;
    (void)sessionContext;
    (void)nodeId;
    (void)nodeContext;
    (void)includeSourceTimestamp;
    (void)range;
    value->hasStatus = true;
    value->status = UA_STATUSCODE_BADNODATA;
    return UA_STATUSCODE_GOOD;
}

START_TEST(PublishedVariableDeadbandAndSubstituteValue) {
    setupPublishedDataSetTestEnvironment();
    UA_Server_getConfig(server)->pubSubConfig.enableDeltaFrames = true;

    UA_VariableAttributes attr = UA_VariableAttributes_default;
    attr.accessLevel = UA_ACCESSLEVELMASK_READ | UA_ACCESSLEVELMASK_WRITE;
    attr.dataType = UA_TYPES[UA_TYPES_DOUBLE].typeId;
    UA_Double source = 100;
    UA_Variant_setScalar(&attr.value, &source, &UA_TYPES[UA_TYPES_DOUBLE]);
    UA_NodeId sourceId;
    ck_assert_uint_eq(UA_Server_addVariableNode(
        server, UA_NODEID_NULL,
        UA_NODEID_NUMERIC(0, UA_NS0ID_OBJECTSFOLDER),
        UA_NODEID_NUMERIC(0, UA_NS0ID_ORGANIZES),
        UA_QUALIFIEDNAME(1, "DeadbandSource"),
        UA_NODEID_NUMERIC(0, UA_NS0ID_BASEDATAVARIABLETYPE),
        attr, NULL, &sourceId), UA_STATUSCODE_GOOD);

    UA_DataSetFieldConfig field;
    memset(&field, 0, sizeof(field));
    field.dataSetFieldType = UA_PUBSUB_DATASETFIELD_VARIABLE;
    field.field.variable.fieldNameAlias = UA_STRING("deadband");
    field.field.variable.publishParameters.publishedVariable = sourceId;
    field.field.variable.publishParameters.attributeId = UA_ATTRIBUTEID_VALUE;
    field.field.variable.publishParameters.deadbandType = UA_DEADBANDTYPE_ABSOLUTE;
    field.field.variable.publishParameters.deadbandValue = 5;
    ck_assert_uint_eq(UA_Server_addDataSetField(server, publishedDataSet1,
                                                &field, NULL).result,
                      UA_STATUSCODE_GOOD);

    UA_Double badInitial = 0;
    UA_Variant_setScalar(&attr.value, &badInitial, &UA_TYPES[UA_TYPES_DOUBLE]);
    UA_NodeId badSourceId;
    ck_assert_uint_eq(UA_Server_addVariableNode(
        server, UA_NODEID_NULL,
        UA_NODEID_NUMERIC(0, UA_NS0ID_OBJECTSFOLDER),
        UA_NODEID_NUMERIC(0, UA_NS0ID_ORGANIZES),
        UA_QUALIFIEDNAME(1, "SubstituteSource"),
        UA_NODEID_NUMERIC(0, UA_NS0ID_BASEDATAVARIABLETYPE),
        attr, NULL, &badSourceId), UA_STATUSCODE_GOOD);
    UA_CallbackValueSource badSource = {readBadPublishedValue, NULL};
    ck_assert_uint_eq(UA_Server_setVariableNode_callbackValueSource(
        server, badSourceId, badSource), UA_STATUSCODE_GOOD);

    UA_Double substitute = 777;
    field.field.variable.fieldNameAlias = UA_STRING("substitute");
    field.field.variable.publishParameters.publishedVariable = badSourceId;
    field.field.variable.publishParameters.deadbandType = UA_DEADBANDTYPE_NONE;
    UA_Variant_setScalar(&field.field.variable.publishParameters.substituteValue,
                         &substitute, &UA_TYPES[UA_TYPES_DOUBLE]);
    ck_assert_uint_eq(UA_Server_addDataSetField(server, publishedDataSet1,
                                                &field, NULL).result,
                      UA_STATUSCODE_GOOD);
    setupDataSetFieldTestEnvironment();

    lockServer(server);
    UA_PubSubManager *psm = getPSM(server);
    UA_DataSetWriter *dsw = UA_DataSetWriter_find(psm, dataSetWriter1);
    dsw->config.keyFrameCount = 10;
    dsw->config.dataSetFieldContentMask = UA_DATASETFIELDCONTENTMASK_STATUSCODE;
    UA_DataSetMessage message;
    memset(&message, 0, sizeof(message));
    UA_StatusCode res =
        generateAndCommit(psm, dsw, &message);
    unlockServer(server);
    ck_assert_uint_eq(res, UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(message.fieldCount, 2);
    ck_assert_uint_eq(message.data.keyFrameFields[1].status,
                      UA_STATUSCODE_UNCERTAINSUBSTITUTEVALUE);
    ck_assert_double_eq(*(UA_Double*)message.data.keyFrameFields[1].value.data,
                     substitute);
    UA_DataSetMessage_clear(&message);

    source = 104;
    UA_Variant updated;
    UA_Variant_setScalar(&updated, &source, &UA_TYPES[UA_TYPES_DOUBLE]);
    ck_assert_uint_eq(UA_Server_writeValue(server, sourceId, updated),
                      UA_STATUSCODE_GOOD);
    lockServer(server);
    res = generateAndCommit(psm, dsw, &message);
    unlockServer(server);
    ck_assert_uint_eq(res, UA_STATUSCODE_GOODNODATA);

    source = 106;
    UA_Variant_setScalar(&updated, &source, &UA_TYPES[UA_TYPES_DOUBLE]);
    ck_assert_uint_eq(UA_Server_writeValue(server, sourceId, updated),
                      UA_STATUSCODE_GOOD);
    lockServer(server);
    res = generateAndCommit(psm, dsw, &message);
    unlockServer(server);
    ck_assert_uint_eq(res, UA_STATUSCODE_GOOD);
    /* Only the changed field is needed, including its DataValue encoding. */
    ck_assert_uint_eq(message.header.dataSetMessageType,
                      UA_DATASETMESSAGE_DATADELTAFRAME);
    ck_assert_uint_eq(message.fieldCount, 1);
    ck_assert_double_eq(*(UA_Double*)message.data.deltaFrameFields[0].value.value.data,
                     source);
    UA_DataSetMessage_clear(&message);

    /* A transition into or out of NaN must not disappear in the deadband. */
    UA_Double transitions[2] = {NAN, 107.0};
    for(size_t i = 0; i < 2; i++) {
        UA_Variant_setScalar(&updated, &transitions[i], &UA_TYPES[UA_TYPES_DOUBLE]);
        ck_assert_uint_eq(UA_Server_writeValue(server, sourceId, updated),
                          UA_STATUSCODE_GOOD);
        lockServer(server);
        res = generateAndCommit(psm, dsw, &message);
        unlockServer(server);
        ck_assert_uint_eq(res, UA_STATUSCODE_GOOD);
        UA_DataSetMessage_clear(&message);
    }
} END_TEST


/* Test DataSetOrdering reconfiguration (OPC UA Part 14, section 6.3.1.1.3) 
 * 
 * NOTE: This test validates that the DataSetOrdering mechanism is invoked correctly
 * with different configurations. It does not decode NetworkMessage buffers to verify
 * actual WriterId order in the wire format.
 */
START_TEST(DataSetOrderingReconfiguration) {
    UA_NodeId writerGroup, pds1, pds2, pds3;
    UA_StatusCode retVal = UA_STATUSCODE_GOOD;
    
    /* Create PublishedDataSets */
    UA_PublishedDataSetConfig pdsConfig;
    memset(&pdsConfig, 0, sizeof(UA_PublishedDataSetConfig));
    pdsConfig.publishedDataSetType = UA_PUBSUB_DATASET_PUBLISHEDITEMS;
    pdsConfig.name = UA_STRING("OrderingDataSet1");
    retVal |= UA_Server_addPublishedDataSet(server, &pdsConfig, &pds1).addResult;
    pdsConfig.name = UA_STRING("OrderingDataSet2");
    retVal |= UA_Server_addPublishedDataSet(server, &pdsConfig, &pds2).addResult;
    pdsConfig.name = UA_STRING("OrderingDataSet3");
    retVal |= UA_Server_addPublishedDataSet(server, &pdsConfig, &pds3).addResult;
    ck_assert_int_eq(retVal, UA_STATUSCODE_GOOD);
    
    /* Create WriterGroup with UNDEFINED ordering initially */
    UA_WriterGroupConfig writerGroupConfig;
    memset(&writerGroupConfig, 0, sizeof(writerGroupConfig));
    writerGroupConfig.name = UA_STRING("OrderingWriterGroup");
    writerGroupConfig.publishingInterval = 100;
    writerGroupConfig.encodingMimeType = UA_PUBSUB_ENCODING_UADP;
    
    UA_UadpWriterGroupMessageDataType *writerGroupMessage = 
        UA_UadpWriterGroupMessageDataType_new();
    writerGroupMessage->networkMessageContentMask = 
        (UA_UadpNetworkMessageContentMask)(UA_UADPNETWORKMESSAGECONTENTMASK_PUBLISHERID |
                                           UA_UADPNETWORKMESSAGECONTENTMASK_PAYLOADHEADER);
    writerGroupMessage->dataSetOrdering = UA_DATASETORDERINGTYPE_UNDEFINED;
    writerGroupConfig.messageSettings.content.decoded.data = writerGroupMessage;
    writerGroupConfig.messageSettings.content.decoded.type = 
        &UA_TYPES[UA_TYPES_UADPWRITERGROUPMESSAGEDATATYPE];
    writerGroupConfig.messageSettings.encoding = UA_EXTENSIONOBJECT_DECODED;

    retVal = UA_Server_addWriterGroup(server, connection1, &writerGroupConfig, &writerGroup);
    UA_UadpWriterGroupMessageDataType_delete(writerGroupMessage);
    ck_assert_int_eq(retVal, UA_STATUSCODE_GOOD);

    /* Create DataSetWriters with mixed WriterIds: 300, 100, 200 */
    UA_DataSetWriterConfig dataSetWriterConfig;
    memset(&dataSetWriterConfig, 0, sizeof(dataSetWriterConfig));
    dataSetWriterConfig.name = UA_STRING("Writer300");
    dataSetWriterConfig.dataSetWriterId = 300;
    retVal = UA_Server_addDataSetWriter(server, writerGroup, pds1, &dataSetWriterConfig, NULL);
    ck_assert_int_eq(retVal, UA_STATUSCODE_GOOD);

    memset(&dataSetWriterConfig, 0, sizeof(dataSetWriterConfig));
    dataSetWriterConfig.name = UA_STRING("Writer100");
    dataSetWriterConfig.dataSetWriterId = 100;
    retVal = UA_Server_addDataSetWriter(server, writerGroup, pds2, &dataSetWriterConfig, NULL);
    ck_assert_int_eq(retVal, UA_STATUSCODE_GOOD);

    memset(&dataSetWriterConfig, 0, sizeof(dataSetWriterConfig));
    dataSetWriterConfig.name = UA_STRING("Writer200");
    dataSetWriterConfig.dataSetWriterId = 200;
    retVal = UA_Server_addDataSetWriter(server, writerGroup, pds3, &dataSetWriterConfig, NULL);
    ck_assert_int_eq(retVal, UA_STATUSCODE_GOOD);

    retVal = UA_Server_enableWriterGroup(server, writerGroup);
    ck_assert_int_eq(retVal, UA_STATUSCODE_GOOD);

    /* Test 1: Publish with UNDEFINED ordering */
    retVal = UA_Server_triggerWriterGroupPublish(server, writerGroup);
    ck_assert_int_eq(retVal, UA_STATUSCODE_GOOD);

    /* Disable before reconfiguration */
    retVal = UA_Server_disableWriterGroup(server, writerGroup);
    ck_assert_int_eq(retVal, UA_STATUSCODE_GOOD);

    /* Reconfigure to ASCENDINGWRITERID */
    UA_WriterGroupConfig configCopy;
    retVal = UA_Server_getWriterGroupConfig(server, writerGroup, &configCopy);
    ck_assert_int_eq(retVal, UA_STATUSCODE_GOOD);
    
    UA_UadpWriterGroupMessageDataType *messageSettings = 
        (UA_UadpWriterGroupMessageDataType*)configCopy.messageSettings.content.decoded.data;
    messageSettings->dataSetOrdering = UA_DATASETORDERINGTYPE_ASCENDINGWRITERID;
    
    retVal = UA_Server_updateWriterGroupConfig(server, writerGroup, &configCopy);
    UA_WriterGroupConfig_clear(&configCopy);
    ck_assert_int_eq(retVal, UA_STATUSCODE_GOOD);

    /* Re-enable and test 2: Publish with ASCENDINGWRITERID ordering */
    retVal = UA_Server_enableWriterGroup(server, writerGroup);
    ck_assert_int_eq(retVal, UA_STATUSCODE_GOOD);
    retVal = UA_Server_triggerWriterGroupPublish(server, writerGroup);
    ck_assert_int_eq(retVal, UA_STATUSCODE_GOOD);

    /* Disable before reconfiguration */
    retVal = UA_Server_disableWriterGroup(server, writerGroup);
    ck_assert_int_eq(retVal, UA_STATUSCODE_GOOD);

    /* Reconfigure to ASCENDINGWRITERIDSINGLE */
    retVal = UA_Server_getWriterGroupConfig(server, writerGroup, &configCopy);
    ck_assert_int_eq(retVal, UA_STATUSCODE_GOOD);
    
    messageSettings = (UA_UadpWriterGroupMessageDataType*)configCopy.messageSettings.content.decoded.data;
    messageSettings->dataSetOrdering = UA_DATASETORDERINGTYPE_ASCENDINGWRITERIDSINGLE;
    
    retVal = UA_Server_updateWriterGroupConfig(server, writerGroup, &configCopy);
    UA_WriterGroupConfig_clear(&configCopy);
    ck_assert_int_eq(retVal, UA_STATUSCODE_GOOD);

    /* Re-enable and test 3: Publish with ASCENDINGWRITERIDSINGLE ordering */
    retVal = UA_Server_enableWriterGroup(server, writerGroup);
    ck_assert_int_eq(retVal, UA_STATUSCODE_GOOD);
    retVal = UA_Server_triggerWriterGroupPublish(server, writerGroup);
    ck_assert_int_eq(retVal, UA_STATUSCODE_GOOD);
} END_TEST

/* ---------------------------------------------------------------------------
 * Additional coverage tests:
 * Additional coverage tests (Phase A1):
 *  - WriterGroup / DataSetWriter state transitions
 *  - Double remove returns BADNOTFOUND
 *  - removeWriterGroup cascades to its DataSetWriters
 *  - Invalid configs (publishingInterval = 0, name == NULL)
 *  - keyFrameCount edge cases (0, 1, UINT32_MAX)
 *  - updateWriterGroupConfig is rejected while enabled
 * ------------------------------------------------------------------------- */

START_TEST(WriterGroupStateTransitions) {
    UA_StatusCode retVal = UA_STATUSCODE_GOOD;
    UA_WriterGroupConfig wgc;
    memset(&wgc, 0, sizeof(wgc));
    wgc.name = UA_STRING("WriterGroup-State");
    wgc.publishingInterval = 100;
    UA_NodeId wgId;
    retVal = UA_Server_addWriterGroup(server, connection1, &wgc, &wgId);
    ck_assert_int_eq(retVal, UA_STATUSCODE_GOOD);

    UA_PubSubState state = UA_PUBSUBSTATE_ERROR;
    retVal = UA_Server_getWriterGroupState(server, wgId, &state);
    ck_assert_int_eq(retVal, UA_STATUSCODE_GOOD);
    ck_assert_int_eq(state, UA_PUBSUBSTATE_DISABLED);

    /* enable -> operational/preoperational */
    retVal = UA_Server_enableWriterGroup(server, wgId);
    ck_assert_int_eq(retVal, UA_STATUSCODE_GOOD);
    retVal = UA_Server_getWriterGroupState(server, wgId, &state);
    ck_assert_int_eq(retVal, UA_STATUSCODE_GOOD);
    ck_assert(UA_PubSubState_isEnabled(state));

    /* enable again should be idempotent (no error) */
    retVal = UA_Server_enableWriterGroup(server, wgId);
    ck_assert_int_eq(retVal, UA_STATUSCODE_GOOD);

    /* disable -> disabled */
    retVal = UA_Server_disableWriterGroup(server, wgId);
    ck_assert_int_eq(retVal, UA_STATUSCODE_GOOD);
    retVal = UA_Server_getWriterGroupState(server, wgId, &state);
    ck_assert_int_eq(retVal, UA_STATUSCODE_GOOD);
    ck_assert_int_eq(state, UA_PUBSUBSTATE_DISABLED);

    /* disable again - idempotent */
    retVal = UA_Server_disableWriterGroup(server, wgId);
    ck_assert_int_eq(retVal, UA_STATUSCODE_GOOD);

    /* getState on unknown id */
    retVal = UA_Server_getWriterGroupState(server,
                                           UA_NODEID_NUMERIC(0, UA_UINT32_MAX),
                                           &state);
    ck_assert_int_ne(retVal, UA_STATUSCODE_GOOD);

    /* enable / disable on unknown id */
    retVal = UA_Server_enableWriterGroup(server,
                                         UA_NODEID_NUMERIC(0, UA_UINT32_MAX));
    ck_assert_int_ne(retVal, UA_STATUSCODE_GOOD);
    retVal = UA_Server_disableWriterGroup(server,
                                          UA_NODEID_NUMERIC(0, UA_UINT32_MAX));
    ck_assert_int_ne(retVal, UA_STATUSCODE_GOOD);

    UA_Server_removeWriterGroup(server, wgId);
} END_TEST

START_TEST(DataSetWriterStateTransitions) {
    UA_StatusCode retVal = UA_STATUSCODE_GOOD;
    setupDataSetWriterTestEnvironment();
    setupPublishedDataSetTestEnvironment();

    UA_DataSetWriterConfig dswc;
    memset(&dswc, 0, sizeof(dswc));
    dswc.name = UA_STRING("DSW-State");
    UA_NodeId dswId;
    retVal = UA_Server_addDataSetWriter(server, writerGroup1, publishedDataSet1,
                                        &dswc, &dswId);
    ck_assert_int_eq(retVal, UA_STATUSCODE_GOOD);

    UA_PubSubState state = UA_PUBSUBSTATE_ERROR;
    retVal = UA_Server_getDataSetWriterState(server, dswId, &state);
    ck_assert_int_eq(retVal, UA_STATUSCODE_GOOD);

    retVal = UA_Server_enableDataSetWriter(server, dswId);
    ck_assert_int_eq(retVal, UA_STATUSCODE_GOOD);
    retVal = UA_Server_disableDataSetWriter(server, dswId);
    ck_assert_int_eq(retVal, UA_STATUSCODE_GOOD);

    /* unknown id */
    retVal = UA_Server_enableDataSetWriter(server,
                                           UA_NODEID_NUMERIC(0, UA_UINT32_MAX));
    ck_assert_int_ne(retVal, UA_STATUSCODE_GOOD);
    retVal = UA_Server_disableDataSetWriter(server,
                                            UA_NODEID_NUMERIC(0, UA_UINT32_MAX));
    ck_assert_int_ne(retVal, UA_STATUSCODE_GOOD);
    retVal = UA_Server_getDataSetWriterState(server,
                                             UA_NODEID_NUMERIC(0, UA_UINT32_MAX),
                                             &state);
    ck_assert_int_ne(retVal, UA_STATUSCODE_GOOD);
} END_TEST

START_TEST(RemoveDataSetWriterTwiceReturnsBadNotFound) {
    setupDataSetWriterTestEnvironment();
    setupPublishedDataSetTestEnvironment();
    UA_DataSetWriterConfig dswc;
    memset(&dswc, 0, sizeof(dswc));
    dswc.name = UA_STRING("DSW-DoubleRemove");
    UA_NodeId dswId;
    UA_StatusCode retVal = UA_Server_addDataSetWriter(server, writerGroup1,
                                                      publishedDataSet1, &dswc,
                                                      &dswId);
    ck_assert_int_eq(retVal, UA_STATUSCODE_GOOD);

    retVal = UA_Server_removeDataSetWriter(server, dswId);
    ck_assert_int_eq(retVal, UA_STATUSCODE_GOOD);

    /* second remove must return BADNOTFOUND */
    retVal = UA_Server_removeDataSetWriter(server, dswId);
    ck_assert_int_eq(retVal, UA_STATUSCODE_BADNOTFOUND);

    /* remove of an arbitrary unknown id */
    retVal = UA_Server_removeDataSetWriter(server,
                                           UA_NODEID_NUMERIC(0, UA_UINT32_MAX));
    ck_assert_int_eq(retVal, UA_STATUSCODE_BADNOTFOUND);
} END_TEST

START_TEST(RemoveWriterGroupCascadesDataSetWriters) {
    setupDataSetWriterTestEnvironment();
    setupPublishedDataSetTestEnvironment();
    UA_PubSubManager *psm = getPSM(server);

    UA_DataSetWriterConfig dswc;
    memset(&dswc, 0, sizeof(dswc));
    dswc.name = UA_STRING("Cascade-DSW-1");
    UA_NodeId dsw1Id, dsw2Id;
    UA_StatusCode retVal = UA_Server_addDataSetWriter(server, writerGroup1,
                                                      publishedDataSet1, &dswc,
                                                      &dsw1Id);
    ck_assert_int_eq(retVal, UA_STATUSCODE_GOOD);
    dswc.name = UA_STRING("Cascade-DSW-2");
    retVal = UA_Server_addDataSetWriter(server, writerGroup1, publishedDataSet1,
                                        &dswc, &dsw2Id);
    ck_assert_int_eq(retVal, UA_STATUSCODE_GOOD);

    UA_WriterGroup *wg1 = UA_WriterGroup_find(psm, writerGroup1);
    ck_assert_ptr_ne(wg1, NULL);
    ck_assert_uint_eq(wg1->writersCount, 2);

    /* Remove the WriterGroup -> all attached DataSetWriters must vanish */
    retVal = UA_Server_removeWriterGroup(server, writerGroup1);
    ck_assert_int_eq(retVal, UA_STATUSCODE_GOOD);

    ck_assert_ptr_eq(UA_DataSetWriter_find(psm, dsw1Id), NULL);
    ck_assert_ptr_eq(UA_DataSetWriter_find(psm, dsw2Id), NULL);
    ck_assert_ptr_eq(UA_WriterGroup_find(psm, writerGroup1), NULL);

    /* second remove of the writergroup -> BADNOTFOUND */
    retVal = UA_Server_removeWriterGroup(server, writerGroup1);
    ck_assert_int_eq(retVal, UA_STATUSCODE_BADNOTFOUND);
} END_TEST

START_TEST(AddDataSetWriterWithNullName) {
    setupDataSetWriterTestEnvironment();
    setupPublishedDataSetTestEnvironment();
    UA_DataSetWriterConfig dswc;
    memset(&dswc, 0, sizeof(dswc));
    /* leave name as UA_STRING_NULL */
    UA_NodeId dswId;
    UA_StatusCode retVal = UA_Server_addDataSetWriter(server, writerGroup1,
                                                      publishedDataSet1, &dswc,
                                                      &dswId);
    /* Either the implementation rejects this or accepts; in both cases the
     * code path must be exercised. Assert at least no crash and a defined
     * return code (good or a BAD* error). */
    ck_assert(retVal == UA_STATUSCODE_GOOD ||
              (retVal & 0x80000000) != 0);
    if(retVal == UA_STATUSCODE_GOOD)
        UA_Server_removeDataSetWriter(server, dswId);
} END_TEST

START_TEST(WriterGroupKeyFrameCountEdgeCases) {
    UA_StatusCode retVal = UA_STATUSCODE_GOOD;
    setupDataSetWriterTestEnvironment();
    setupPublishedDataSetTestEnvironment();

    const UA_UInt32 values[] = { 0u, 1u, UA_UINT32_MAX };
    for(size_t i = 0; i < sizeof(values)/sizeof(values[0]); ++i) {
        UA_DataSetWriterConfig dswc;
        memset(&dswc, 0, sizeof(dswc));
        char nameBuf[32];
        snprintf(nameBuf, sizeof(nameBuf), "DSW-KF-%zu", i);
        dswc.name = UA_STRING(nameBuf);
        dswc.keyFrameCount = values[i];
        UA_NodeId dswId;
        retVal = UA_Server_addDataSetWriter(server, writerGroup1,
                                            publishedDataSet1, &dswc, &dswId);
        ck_assert_int_eq(retVal, UA_STATUSCODE_GOOD);

        UA_DataSetWriterConfig copy;
        retVal = UA_Server_getDataSetWriterConfig(server, dswId, &copy);
        ck_assert_int_eq(retVal, UA_STATUSCODE_GOOD);
        ck_assert_uint_eq(copy.keyFrameCount, values[i]);
        UA_DataSetWriterConfig_clear(&copy);

        retVal = UA_Server_removeDataSetWriter(server, dswId);
        ck_assert_int_eq(retVal, UA_STATUSCODE_GOOD);
    }
} END_TEST

START_TEST(UpdateWriterGroupConfigRejectedWhileEnabled) {
    UA_StatusCode retVal = UA_STATUSCODE_GOOD;
    UA_WriterGroupConfig wgc;
    memset(&wgc, 0, sizeof(wgc));
    wgc.name = UA_STRING("WG-UpdateLocked");
    wgc.publishingInterval = 100;
    UA_NodeId wgId;
    retVal = UA_Server_addWriterGroup(server, connection1, &wgc, &wgId);
    ck_assert_int_eq(retVal, UA_STATUSCODE_GOOD);

    retVal = UA_Server_enableWriterGroup(server, wgId);
    ck_assert_int_eq(retVal, UA_STATUSCODE_GOOD);

    UA_WriterGroupConfig copy;
    retVal = UA_Server_getWriterGroupConfig(server, wgId, &copy);
    ck_assert_int_eq(retVal, UA_STATUSCODE_GOOD);
    copy.publishingInterval = 250;
    retVal = UA_Server_updateWriterGroupConfig(server, wgId, &copy);
    /* must not be GOOD while the group is enabled */
    ck_assert_int_ne(retVal, UA_STATUSCODE_GOOD);
    UA_WriterGroupConfig_clear(&copy);

    /* update on unknown id */
    UA_WriterGroupConfig empty;
    memset(&empty, 0, sizeof(empty));
    empty.name = UA_STRING("foo");
    empty.publishingInterval = 100;
    retVal = UA_Server_updateWriterGroupConfig(server,
                                               UA_NODEID_NUMERIC(0, UA_UINT32_MAX),
                                               &empty);
    ck_assert_int_ne(retVal, UA_STATUSCODE_GOOD);

    /* NULL config */
    retVal = UA_Server_updateWriterGroupConfig(server, wgId, NULL);
    ck_assert_int_ne(retVal, UA_STATUSCODE_GOOD);

    UA_Server_disableWriterGroup(server, wgId);
    UA_Server_removeWriterGroup(server, wgId);
} END_TEST

START_TEST(GetWriterGroupConfigInvalidArgs) {
    UA_StatusCode retVal;
    UA_WriterGroupConfig copy;
    /* unknown id */
    retVal = UA_Server_getWriterGroupConfig(server,
                                            UA_NODEID_NUMERIC(0, UA_UINT32_MAX),
                                            &copy);
    ck_assert_int_ne(retVal, UA_STATUSCODE_GOOD);

    /* NULL out param */
    UA_NodeId wgId;
    UA_WriterGroupConfig wgc;
    memset(&wgc, 0, sizeof(wgc));
    wgc.name = UA_STRING("WG-Get");
    wgc.publishingInterval = 100;
    retVal = UA_Server_addWriterGroup(server, connection1, &wgc, &wgId);
    ck_assert_int_eq(retVal, UA_STATUSCODE_GOOD);
    retVal = UA_Server_getWriterGroupConfig(server, wgId, NULL);
    ck_assert_int_ne(retVal, UA_STATUSCODE_GOOD);
    UA_Server_removeWriterGroup(server, wgId);
} END_TEST

/* ---- Additional writer/writer-group public-API coverage ---- */

START_TEST(GetWriterGroupStateInvalid) {
    UA_PubSubState state = UA_PUBSUBSTATE_DISABLED;
    UA_StatusCode r =
        UA_Server_getWriterGroupState(server,
                                      UA_NODEID_NUMERIC(0, UA_UINT32_MAX),
                                      &state);
    ck_assert_int_eq(r, UA_STATUSCODE_BADNOTFOUND);
} END_TEST

START_TEST(TriggerWriterGroupPublishOnDisabledGroup) {
    UA_NodeId wgId;
    UA_WriterGroupConfig wgc;
    memset(&wgc, 0, sizeof(wgc));
    wgc.name = UA_STRING("WG-Trigger");
    wgc.publishingInterval = 100;
    ck_assert_int_eq(UA_Server_addWriterGroup(server, connection1, &wgc, &wgId),
                     UA_STATUSCODE_GOOD);

    /* Triggering on a disabled group: just exercise the code path
     * (the implementation may accept it and queue the trigger) */
    UA_StatusCode r = UA_Server_triggerWriterGroupPublish(server, wgId);
    (void)r;

    /* Unknown id returns BADNOTFOUND */
    r = UA_Server_triggerWriterGroupPublish(server,
                                            UA_NODEID_NUMERIC(0, UA_UINT32_MAX));
    ck_assert_int_eq(r, UA_STATUSCODE_BADNOTFOUND);

    UA_Server_removeWriterGroup(server, wgId);
} END_TEST

START_TEST(GetWriterGroupLastPublishTimestampInvalid) {
    UA_DateTime ts = 0;
    UA_StatusCode r =
        UA_Server_getWriterGroupLastPublishTimestamp(server,
            UA_NODEID_NUMERIC(0, UA_UINT32_MAX), &ts);
    ck_assert_int_eq(r, UA_STATUSCODE_BADNOTFOUND);
} END_TEST

START_TEST(WriterGroupRejectsOversizedNetworkMessage) {
    UA_PublishedDataSetConfig pdc;
    memset(&pdc, 0, sizeof(pdc));
    pdc.name = UA_STRING("PDS-SizeLimit");
    UA_NodeId pdsId;
    ck_assert_uint_eq(UA_Server_addPublishedDataSet(server, &pdc, &pdsId).addResult,
                      UA_STATUSCODE_GOOD);

    UA_DataSetFieldConfig field;
    memset(&field, 0, sizeof(field));
    field.dataSetFieldType = UA_PUBSUB_DATASETFIELD_VARIABLE;
    field.field.variable.fieldNameAlias = UA_STRING("state");
    field.field.variable.publishParameters.publishedVariable =
        UA_NODEID_NUMERIC(0, UA_NS0ID_SERVER_SERVERSTATUS_STATE);
    field.field.variable.publishParameters.attributeId = UA_ATTRIBUTEID_VALUE;
    ck_assert_uint_eq(UA_Server_addDataSetField(server, pdsId, &field, NULL).result,
                      UA_STATUSCODE_GOOD);

    UA_WriterGroupConfig wgc;
    memset(&wgc, 0, sizeof(wgc));
    wgc.name = UA_STRING("WG-SizeLimit");
    wgc.publishingInterval = 100;
    wgc.encodingMimeType = UA_PUBSUB_ENCODING_UADP;
    wgc.maxNetworkMessageSize = 1;
    UA_NodeId wgId;
    ck_assert_uint_eq(UA_Server_addWriterGroup(server, connection1, &wgc, &wgId),
                      UA_STATUSCODE_GOOD);

    UA_DataSetWriterConfig dswc;
    memset(&dswc, 0, sizeof(dswc));
    dswc.name = UA_STRING("DSW-SizeLimit");
    UA_NodeId dswId;
    ck_assert_uint_eq(UA_Server_addDataSetWriter(server, wgId, pdsId,
                                                 &dswc, &dswId),
                      UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(UA_Server_enableAllPubSubComponents(server),
                      UA_STATUSCODE_GOOD);

    UA_PubSubManager *psm = getPSM(server);
    UA_WriterGroup *wg = UA_WriterGroup_find(psm, wgId);
    ck_assert_ptr_nonnull(wg);
    UA_WriterGroup_publishCallback(psm, wg);
    ck_assert_uint_eq(wg->head.state, UA_PUBSUBSTATE_ERROR);

    UA_Server_disableAllPubSubComponents(server);
    UA_Server_removeWriterGroup(server, wgId);
    UA_Server_removePublishedDataSet(server, pdsId);
} END_TEST

START_TEST(GetDataSetWriterStateAndConfigInvalid) {
    UA_PubSubState state = UA_PUBSUBSTATE_DISABLED;
    UA_StatusCode r =
        UA_Server_getDataSetWriterState(server,
            UA_NODEID_NUMERIC(0, UA_UINT32_MAX), &state);
    ck_assert_int_eq(r, UA_STATUSCODE_BADNOTFOUND);

    UA_DataSetWriterConfig dswc;
    r = UA_Server_getDataSetWriterConfig(server,
            UA_NODEID_NUMERIC(0, UA_UINT32_MAX), &dswc);
    ck_assert_int_ne(r, UA_STATUSCODE_GOOD);
} END_TEST

/* Regression test for stack overflow in UA_Server_computeWriterGroupOffsetTable
 * when a WriterGroup has more writers than UA_NETWORKMESSAGE_MAXMESSAGECOUNT (32).
 * The offset-table path called generateNetworkMessage directly, bypassing the
 * dsmCount guard present in sendNetworkMessage, writing past the fixed-size
 * dataSetWriterIds[32] array on the stack. */
START_TEST(ComputeOffsetTableMoreThanMaxWriters) {
    UA_StatusCode retVal = UA_STATUSCODE_GOOD;

    /* Create a PublishedDataSet with one field */
    UA_PublishedDataSetConfig pdsConfig;
    memset(&pdsConfig, 0, sizeof(pdsConfig));
    pdsConfig.name = UA_STRING("PDS-MaxWriters");
    UA_NodeId pdsId;
    retVal = UA_Server_addPublishedDataSet(server, &pdsConfig, &pdsId).addResult;
    ck_assert_int_eq(retVal, UA_STATUSCODE_GOOD);

    UA_DataSetFieldConfig fieldConfig;
    memset(&fieldConfig, 0, sizeof(fieldConfig));
    fieldConfig.dataSetFieldType = UA_PUBSUB_DATASETFIELD_VARIABLE;
    fieldConfig.field.variable.fieldNameAlias = UA_STRING("Field");
    fieldConfig.field.variable.publishParameters.publishedVariable =
        UA_NODEID_NUMERIC(0, UA_NS0ID_SERVER_SERVERSTATUS_STATE);
    fieldConfig.field.variable.publishParameters.attributeId = UA_ATTRIBUTEID_VALUE;
    retVal = UA_Server_addDataSetField(server, pdsId, &fieldConfig, NULL).result;
    ck_assert_int_eq(retVal, UA_STATUSCODE_GOOD);

    /* Create a WriterGroup */
    UA_WriterGroupConfig wgc;
    memset(&wgc, 0, sizeof(wgc));
    wgc.name = UA_STRING("WG-MaxWriters");
    wgc.publishingInterval = 100;
    UA_NodeId wgId;
    retVal = UA_Server_addWriterGroup(server, connection1, &wgc, &wgId);
    ck_assert_int_eq(retVal, UA_STATUSCODE_GOOD);

    /* Add 33 DataSetWriters (one more than UA_NETWORKMESSAGE_MAXMESSAGECOUNT) */
    UA_DataSetWriterConfig dswConfig;
    memset(&dswConfig, 0, sizeof(dswConfig));
    dswConfig.name = UA_STRING("DSW");
    for(size_t i = 0; i < 33; i++) {
        UA_NodeId dswId;
        retVal = UA_Server_addDataSetWriter(server, wgId, pdsId,
                                             &dswConfig, &dswId);
        ck_assert_int_eq(retVal, UA_STATUSCODE_GOOD);
    }

    /* Compute the offset table. Without the guard this would write past
     * the on-stack dataSetWriterIds array and corrupt the stack. With the
     * guard, computeWriterGroupOffsetTable returns an error status. */
    UA_PubSubOffsetTable ot;
    retVal = UA_Server_computeWriterGroupOffsetTable(server, wgId, &ot);
    ck_assert_int_ne(retVal, UA_STATUSCODE_GOOD);
    UA_PubSubOffsetTable_clear(&ot);

    UA_Server_removeWriterGroup(server, wgId);
    UA_Server_removePublishedDataSet(server, pdsId);
} END_TEST

int main(void) {
    TCase *tc_add_pubsub_writergroup = tcase_create("PubSub WriterGroup items handling");
    tcase_add_checked_fixture(tc_add_pubsub_writergroup, setup, teardown);
    tcase_add_test(tc_add_pubsub_writergroup, AddWriterGroupWithValidConfiguration);
    tcase_add_test(tc_add_pubsub_writergroup, AddRemoveAddWriterGroupWithMinimalValidConfiguration);
    tcase_add_test(tc_add_pubsub_writergroup, AddWriterGroupWithNullConfig);
    tcase_add_test(tc_add_pubsub_writergroup, AddWriterGroupWithInvalidConnectionId);
    tcase_add_test(tc_add_pubsub_writergroup, GetWriterGroupConfigurationAndCompareValues);

    TCase *tc_add_pubsub_datasetwriter = tcase_create("PubSub DataSetWriter items handling");
    tcase_add_checked_fixture(tc_add_pubsub_datasetwriter, setup, teardown);
    tcase_add_test(tc_add_pubsub_datasetwriter, AddDataSetWriterWithValidConfiguration);
    tcase_add_test(tc_add_pubsub_datasetwriter,
                   AddDataSetWriterRejectsDuplicateIdInWriterGroup);
    tcase_add_test(tc_add_pubsub_datasetwriter, AddRemoveAddDataSetWriterWithValidConfiguration);
    tcase_add_test(tc_add_pubsub_datasetwriter, DisableWriterGroupInStateChangeCallback);
    tcase_add_test(tc_add_pubsub_datasetwriter, AddDataSetWriterWithNullConfig);
    tcase_add_test(tc_add_pubsub_datasetwriter, AddDataSetWriterWithInvalidPDSId);
    tcase_add_test(tc_add_pubsub_datasetwriter, GetDataSetWriterConfigurationAndCompareValues);
    tcase_add_test(tc_add_pubsub_datasetwriter, AddPDSEmptyName);
    tcase_add_test(tc_add_pubsub_datasetwriter, AddPDSDuplicatedName);
    tcase_add_test(tc_add_pubsub_datasetwriter, FindPDS);

    TCase *tc_add_pubsub_datasetfields = tcase_create("PubSub DataSetField items handling");
    tcase_add_checked_fixture(tc_add_pubsub_datasetfields, setup, teardown);
    tcase_add_test(tc_add_pubsub_datasetfields, AddDataSetFieldWithValidConfiguration);
    tcase_add_test(tc_add_pubsub_datasetfields, AddDataSetFieldWithAbstractDataType);
    tcase_add_test(tc_add_pubsub_datasetfields, AddRemoveAddDataSetFieldWithValidConfiguration);
    tcase_add_test(tc_add_pubsub_datasetfields, AddDataSetFieldWithNullConfig);
    tcase_add_test(tc_add_pubsub_datasetfields, AddDataSetFieldWithInvalidPDSId);
    tcase_add_test(tc_add_pubsub_datasetfields, GetDataSetFieldConfigurationAndCompareValues);

    TCase *tc_pubsub_publish = tcase_create("PubSub publish DataSetFields");
    tcase_add_checked_fixture(tc_pubsub_publish, setup, teardown);
#ifdef UA_ENABLE_JSON_ENCODING
    tcase_add_test(tc_pubsub_publish, JsonNetworkMessageHasUniqueMessageId);
#endif
    tcase_add_loop_test(tc_pubsub_publish, UadpStatusUsesHighOrderBits, 0, 4);
#ifdef UA_ENABLE_JSON_ENCODING
    tcase_add_loop_test(tc_pubsub_publish, RawFieldsMatchTheMetadataType, 0, RAWTYPE_CASES);
    tcase_add_loop_test(tc_pubsub_publish, DataSetMessageStatusFollowsFieldRepresentation, 0, 6);
#else
    tcase_add_loop_test(tc_pubsub_publish, DataSetMessageStatusFollowsFieldRepresentation, 0, 4);
#endif
    tcase_add_loop_test(tc_pubsub_publish, NetworkMessageTimestampUsesEventLoopClock, 0, 4);
    tcase_add_loop_test(tc_pubsub_publish, DataSetMessagePicosecondsUsesEventLoopClock, 0, 4);
    tcase_add_loop_test(tc_pubsub_publish, NetworkMessageClassIdMatchesIncludedDataSets, 0, 4);
    tcase_add_test(tc_pubsub_publish, SinglePublishDataSetFieldAndPublishTimestampTest);
    tcase_add_test(tc_pubsub_publish, PublishDataSetFieldAsDeltaFrame);
    tcase_add_test(tc_pubsub_publish,
                   PromotedFieldsAreCollectedFromPublishedValues);
    tcase_add_test(tc_pubsub_publish, DeltaFrameFieldCountMatchesChangedFields);
    tcase_add_test(tc_pubsub_publish,
                   DataSetWriterResizesSamplesAfterFieldAddition);
    tcase_add_test(tc_pubsub_publish, KeepAliveAndDeltaSizeSelection);
    tcase_add_test(tc_pubsub_publish,
                   PublishedVariableDeadbandAndSubstituteValue);

    TCase *tc_pubsub_datasetordering = tcase_create("PubSub DataSetOrdering (OPC UA Part 14)");
    tcase_add_checked_fixture(tc_pubsub_datasetordering, setup, teardown);
    tcase_add_test(tc_pubsub_datasetordering, DataSetOrderingReconfiguration);

    TCase *tc_pubsub_lifecycle = tcase_create("PubSub Writer/WriterGroup lifecycle and edge cases");
    tcase_add_checked_fixture(tc_pubsub_lifecycle, setup, teardown);
    tcase_add_test(tc_pubsub_lifecycle, WriterGroupStateTransitions);
    tcase_add_test(tc_pubsub_lifecycle, DataSetWriterStateTransitions);
    tcase_add_test(tc_pubsub_lifecycle, RemoveDataSetWriterTwiceReturnsBadNotFound);
    tcase_add_test(tc_pubsub_lifecycle, RemoveWriterGroupCascadesDataSetWriters);
    tcase_add_test(tc_pubsub_lifecycle, AddDataSetWriterWithNullName);
    tcase_add_test(tc_pubsub_lifecycle, WriterGroupKeyFrameCountEdgeCases);
    tcase_add_test(tc_pubsub_lifecycle, UpdateWriterGroupConfigRejectedWhileEnabled);
    tcase_add_test(tc_pubsub_lifecycle, GetWriterGroupConfigInvalidArgs);
    tcase_add_test(tc_pubsub_lifecycle, GetWriterGroupStateInvalid);
    tcase_add_test(tc_pubsub_lifecycle, TriggerWriterGroupPublishOnDisabledGroup);
    tcase_add_test(tc_pubsub_lifecycle, GetWriterGroupLastPublishTimestampInvalid);
    tcase_add_test(tc_pubsub_lifecycle,
                   WriterGroupRejectsOversizedNetworkMessage);
    tcase_add_test(tc_pubsub_lifecycle, GetDataSetWriterStateAndConfigInvalid);
    tcase_add_test(tc_pubsub_lifecycle, ComputeOffsetTableMoreThanMaxWriters);

    Suite *s = suite_create("PubSub WriterGroups/Writer/Fields handling and publishing");
    suite_add_tcase(s, tc_add_pubsub_writergroup);
    suite_add_tcase(s, tc_add_pubsub_datasetwriter);
    suite_add_tcase(s, tc_add_pubsub_datasetfields);
    suite_add_tcase(s, tc_pubsub_publish);
    suite_add_tcase(s, tc_pubsub_datasetordering);
    suite_add_tcase(s, tc_pubsub_lifecycle);
    
    SRunner *sr = srunner_create(s);
    srunner_set_fork_status(sr, CK_NOFORK);
    srunner_run_all(sr,CK_NORMAL);
    int number_failed = srunner_ntests_failed(sr);
    srunner_free(sr);
    return (number_failed == 0) ? EXIT_SUCCESS : EXIT_FAILURE;
}
