/* This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/.
 *
 * Copyright (c) 2017 - 2018 Fraunhofer IOSB (Author: Andreas Ebner)
 * Copyright (c) 2019 Kalycito Infotech Private Limited
 */

#include <open62541/server_config_default.h>
#include <open62541/server_pubsub.h>

#include "pubsub_test_helpers.h"
#include <open62541/types.h>
#include <open62541/types_generated.h>

#include "ua_server_internal.h"
#include "ua_pubsub_internal.h"
#include "test_helpers.h"

#include <math.h>
#include <string.h>
#include <stdlib.h>

#include "check.h"

UA_Server *server = NULL;

UA_NodeId connection1, connection2, writerGroup1, writerGroup2, writerGroup3,
        publishedDataSet1, publishedDataSet2, dataSetWriter1, dataSetWriter2, dataSetWriter3,
        dataSetWriter4, readerGroup1, dataSetReader1;

static void setup(void) {
    server = UA_Server_newForUnitTest();
    ck_assert(server != NULL);
    UA_StatusCode retVal = UA_Server_run_startup(server);
    ck_assert_int_eq(retVal, UA_STATUSCODE_GOOD);
}

static void teardown(void) {
    UA_Server_run_shutdown(server);
    UA_Server_delete(server);
}

static void addPublishedDataSet(UA_String pdsName, UA_NodeId *assignedId){
    UA_PublishedDataSetConfig pdsConfig;
    memset(&pdsConfig, 0, sizeof(UA_PublishedDataSetConfig));
    pdsConfig.publishedDataSetType = UA_PUBSUB_DATASET_PUBLISHEDITEMS;
    pdsConfig.name = pdsName;
    ck_assert_int_eq(UA_Server_addPublishedDataSet(server, &pdsConfig, assignedId).addResult, UA_STATUSCODE_GOOD);
}

static void addDataSetField(UA_NodeId publishedDataSetIdent) {
    /* Add a field to the previous created PublishedDataSet */
    UA_NodeId dataSetFieldIdent;
    UA_DataSetFieldConfig dataSetFieldConfig;
    memset(&dataSetFieldConfig, 0, sizeof(UA_DataSetFieldConfig));
    dataSetFieldConfig.dataSetFieldType = UA_PUBSUB_DATASETFIELD_VARIABLE;
    dataSetFieldConfig.field.variable.fieldNameAlias = UA_STRING("Server localtime");
    dataSetFieldConfig.field.variable.promotedField = UA_FALSE;
    dataSetFieldConfig.field.variable.publishParameters.publishedVariable =
    UA_NODEID_NUMERIC(0, UA_NS0ID_SERVER_SERVERSTATUS_CURRENTTIME);
    dataSetFieldConfig.field.variable.publishParameters.attributeId = UA_ATTRIBUTEID_VALUE;
    ck_assert_int_eq(UA_Server_addDataSetField(server, publishedDataSetIdent,
                              &dataSetFieldConfig, &dataSetFieldIdent).result, UA_STATUSCODE_GOOD);
}

static void addPubSubConnection(UA_String connectionName, UA_String addressUrl, UA_NodeId *assignedId){
    UA_PubSubConnectionConfig connectionConfig;
    memset(&connectionConfig, 0, sizeof(UA_PubSubConnectionConfig));
    connectionConfig.name = connectionName;
    UA_NetworkAddressUrlDataType networkAddressUrl =
        {UA_PubSubTest_getMulticastInterface(), addressUrl};
    UA_Variant_setScalar(&connectionConfig.address, &networkAddressUrl,
                         &UA_TYPES[UA_TYPES_NETWORKADDRESSURLDATATYPE]);
    connectionConfig.transportProfileUri = UA_STRING("http://opcfoundation.org/UA-Profile/Transport/pubsub-udp-uadp");
    ck_assert_int_eq(UA_Server_addPubSubConnection(server, &connectionConfig, assignedId), UA_STATUSCODE_GOOD);
}

static void addWriterGroup(UA_NodeId parentConnection, UA_String name, UA_Duration interval, UA_NodeId *assignedId){
    UA_WriterGroupConfig writerGroupConfig;
    memset(&writerGroupConfig, 0, sizeof(writerGroupConfig));
    writerGroupConfig.name = name;
    writerGroupConfig.publishingInterval = interval;
    writerGroupConfig.encodingMimeType = UA_PUBSUB_ENCODING_UADP;
    ck_assert_int_eq(UA_Server_addWriterGroup(server, parentConnection, &writerGroupConfig, assignedId), UA_STATUSCODE_GOOD);
}

static void addDataSetWriter(UA_NodeId parentWriterGroup, UA_NodeId connectedPDS, UA_String name, UA_NodeId *assignedId){
    UA_DataSetWriterConfig dataSetWriterConfig;
    memset(&dataSetWriterConfig, 0, sizeof(dataSetWriterConfig));
    dataSetWriterConfig.name = name;
    ck_assert_int_eq(UA_Server_addDataSetWriter(server, parentWriterGroup, connectedPDS, &dataSetWriterConfig, assignedId), UA_STATUSCODE_GOOD);
}

static void addReaderGroup(UA_NodeId parentConnection, UA_String name, UA_NodeId *assignedId){
    UA_ReaderGroupConfig readerGroupConfig;
    memset(&readerGroupConfig, 0, sizeof(readerGroupConfig));
    readerGroupConfig.name = name;
    ck_assert_int_eq(UA_Server_addReaderGroup(server, parentConnection, &readerGroupConfig, assignedId), UA_STATUSCODE_GOOD);
}

static void addDataSetReader(UA_NodeId parentReaderGroup, UA_String name, UA_NodeId *assignedId){
    UA_DataSetReaderConfig readerConfig;
    memset(&readerConfig, 0, sizeof(readerConfig));
    readerConfig.name = name;
    ck_assert_int_eq(UA_Server_addDataSetReader(server, parentReaderGroup, &readerConfig, assignedId), UA_STATUSCODE_GOOD);
}

static UA_Boolean doubleEqual(UA_Double a, UA_Double b, UA_Double maxAbsDelta){
    return fabs(a-b) < maxAbsDelta;
}

static UA_NodeId
findSingleChildNode(UA_Server *server_, UA_QualifiedName targetName, UA_NodeId referenceTypeId, UA_NodeId startingNode){
    UA_NodeId resultNodeId;
    UA_RelativePathElement rpe;
    UA_RelativePathElement_init(&rpe);
    rpe.referenceTypeId = referenceTypeId;
    rpe.isInverse = false;
    rpe.includeSubtypes = false;
    rpe.targetName = targetName;
    UA_BrowsePath bp;
    UA_BrowsePath_init(&bp);
    bp.startingNode = startingNode;
    bp.relativePath.elementsSize = 1;
    bp.relativePath.elements = &rpe;
    UA_BrowsePathResult bpr =
            UA_Server_translateBrowsePathToNodeIds(server_, &bp);
    if(bpr.statusCode != UA_STATUSCODE_GOOD ||
       bpr.targetsSize < 1)
        return UA_NODEID_NULL;
    UA_NodeId_copy(&bpr.targets[0].targetId.nodeId, &resultNodeId);
    UA_BrowsePathResult_clear(&bpr);
    return resultNodeId;
}

static void setupBasicPubSubConfiguration(void){
    addPubSubConnection(UA_STRING("Connection 1"), UA_STRING(UA_PUBSUB_TEST_UDP_MULTICAST_URL_4840), &connection1);
    addPubSubConnection(UA_STRING("Connection 2"), UA_STRING(UA_PUBSUB_TEST_UDP_MULTICAST_URL_4840), &connection2);
    addPublishedDataSet(UA_STRING("PublishedDataSet 1"), &publishedDataSet1);
    addPublishedDataSet(UA_STRING("PublishedDataSet 2"), &publishedDataSet2);
    addWriterGroup(connection1, UA_STRING("WriterGroup 1"), 10, &writerGroup1);
    addWriterGroup(connection1, UA_STRING("WriterGroup 2"), 100, &writerGroup2);
    addWriterGroup(connection2, UA_STRING("WriterGroup 3"), 1000, &writerGroup3);
    addDataSetWriter(writerGroup1, publishedDataSet1, UA_STRING("DataSetWriter 1"), &dataSetWriter1);
    addDataSetWriter(writerGroup1, publishedDataSet2, UA_STRING("DataSetWriter 2"), &dataSetWriter2);
    addDataSetWriter(writerGroup2, publishedDataSet2, UA_STRING("DataSetWriter 3"), &dataSetWriter3);
    UA_DataSetWriterConfig dataSetWriterConfig;
    memset(&dataSetWriterConfig, 0, sizeof(UA_DataSetWriterConfig));
    dataSetWriterConfig.name = UA_STRING("Demo DataSetWriter");
    dataSetWriterConfig.dataSetWriterId = 62541;
    ck_assert_int_eq(UA_Server_addDataSetWriter(server, writerGroup1, publishedDataSet2,
                               &dataSetWriterConfig, &dataSetWriter4), UA_STATUSCODE_GOOD);
    addReaderGroup(connection1, UA_STRING("ReaderGroup 1"), &readerGroup1);
    addDataSetReader(readerGroup1, UA_STRING("DataSetReader 1"), &dataSetReader1);
}

START_TEST(removeConnectionWithSharedGroup) {
    UA_NodeId connection, other, group;
    addPubSubConnection(UA_STRING("Connection"), UA_STRING(UA_PUBSUB_TEST_UDP_MULTICAST_URL_4840),
                        &connection);
    addPubSubConnection(UA_STRING("Other"), UA_STRING(UA_PUBSUB_TEST_UDP_MULTICAST_URL_4840),
                        &other);
    addWriterGroup(connection, UA_STRING("WriterGroup"), 10, &group);
    ck_assert_uint_eq(UA_Server_addReference(server, other, UA_NS0ID(ORGANIZES),
                                             UA_EXPANDEDNODEID_NODEID(group), true),
                      UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(UA_Server_pushNodeOwner(server, server->pubSubDriver), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(UA_Server_setNodeLocks(server, group, UA_NODELOCK_DELETE),
                      UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(UA_Server_popNodeOwner(server), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(UA_Server_removePubSubConnection(server, connection),
                      UA_STATUSCODE_BADNODELETERIGHTS);
    ck_assert_ptr_nonnull(UA_WriterGroup_find(getPSM(server), group));
    ck_assert_uint_eq(UA_Server_pushNodeOwner(server, server->pubSubDriver), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(UA_Server_setNodeLocks(server, group, 0), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(UA_Server_popNodeOwner(server), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(UA_Server_removePubSubConnection(server, connection), UA_STATUSCODE_GOOD);
    UA_NodeClass cls;
    ck_assert_uint_eq(UA_Server_readNodeClass(server, group, &cls), UA_STATUSCODE_BADNODEIDUNKNOWN);
    ck_assert_uint_eq(UA_Server_readNodeClass(server, other, &cls), UA_STATUSCODE_GOOD);
    UA_NodeId_clear(&group);
    UA_NodeId_clear(&other);
    UA_NodeId_clear(&connection);
} END_TEST

static UA_NodeId
writerSettings(UA_NodeId group) {
    return findSingleChildNode(server, UA_QUALIFIEDNAME(0, "MessageSettings"),
                               UA_NS0ID(HASCOMPONENT), group);
}

static void
checkWriterSettings(UA_NodeId group, UA_Boolean json, UA_UInt32 mask, UA_UInt32 version) {
    UA_NodeId settings = writerSettings(group);
    UA_QualifiedName name = json ? UA_QUALIFIEDNAME(0, "JsonWriterGroupMessageType") :
        UA_QUALIFIEDNAME(0, "UadpWriterGroupMessageType");
    UA_NodeId type = findSingleChildNode(server, name, UA_NS0ID(HASTYPEDEFINITION), settings);
    ck_assert_uint_eq(type.identifier.numeric, json ? UA_NS0ID_JSONWRITERGROUPMESSAGETYPE :
                      UA_NS0ID_UADPWRITERGROUPMESSAGETYPE);
#ifdef UA_GENERATED_NAMESPACE_ZERO_FULL
    UA_NodeId id = findSingleChildNode(server, UA_QUALIFIEDNAME(0, "NetworkMessageContentMask"),
                                       UA_NS0ID(HASPROPERTY), settings);
    UA_Variant value = {0};
    ck_assert_uint_eq(UA_Server_readValue(server, id, &value), UA_STATUSCODE_GOOD);
    ck_assert(UA_Variant_hasScalarType(&value, &UA_TYPES[json ?
        UA_TYPES_JSONNETWORKMESSAGECONTENTMASK : UA_TYPES_UADPNETWORKMESSAGECONTENTMASK]));
    ck_assert_uint_eq(*(UA_UInt32*)value.data, mask);
    UA_Variant_clear(&value);
    UA_NodeId_clear(&id);
    id = findSingleChildNode(server, UA_QUALIFIEDNAME(0, "GroupVersion"),
                             UA_NS0ID(HASPROPERTY), settings);
    if(json) {
        ck_assert(UA_NodeId_isNull(&id));
    } else {
        ck_assert_uint_eq(UA_Server_readValue(server, id, &value), UA_STATUSCODE_GOOD);
        ck_assert_uint_eq(*(UA_UInt32*)value.data, version);
        UA_Variant_clear(&value);
    }
    UA_NodeId_clear(&id);
#endif
    UA_NodeId_clear(&type);
    UA_NodeId_clear(&settings);
}

START_TEST(WriterGroupEffectiveSettings) {
    UA_NodeId connection, group;
    addPubSubConnection(UA_STRING("Connection"), UA_STRING(UA_PUBSUB_TEST_UDP_MULTICAST_URL_4840),
                        &connection);
    UA_WriterGroupConfig config = {0};
    config.name = UA_STRING("Group");
    config.publishingInterval = 10;
    config.encodingMimeType = _i ? UA_PUBSUB_ENCODING_JSON : UA_PUBSUB_ENCODING_UADP;
    ck_assert_uint_eq(UA_Server_addWriterGroup(server, connection, &config, &group),
                      UA_STATUSCODE_GOOD);
    UA_UInt32 headers = UA_JSONNETWORKMESSAGECONTENTMASK_NETWORKMESSAGEHEADER |
        UA_JSONNETWORKMESSAGECONTENTMASK_DATASETMESSAGEHEADER;
    UA_UInt32 defaultJson = headers | UA_JSONNETWORKMESSAGECONTENTMASK_PUBLISHERID;
    checkWriterSettings(group, _i != 0, _i ? defaultJson : 0, 0);

    UA_JsonWriterGroupMessageDataType json = {0};
    UA_UadpWriterGroupMessageDataType uadp = {0};
    if(_i) {
        json.networkMessageContentMask = headers;
        UA_ExtensionObject_setValueNoDelete(&config.messageSettings, &json,
            &UA_TYPES[UA_TYPES_JSONWRITERGROUPMESSAGEDATATYPE]);
    } else {
        uadp.groupVersion = 42;
        uadp.networkMessageContentMask = UA_UADPNETWORKMESSAGECONTENTMASK_GROUPHEADER;
        UA_ExtensionObject_setValueNoDelete(&config.messageSettings, &uadp,
            &UA_TYPES[UA_TYPES_UADPWRITERGROUPMESSAGEDATATYPE]);
    }
    UA_NodeId original = writerSettings(group);
    ck_assert_uint_eq(UA_Server_updateWriterGroupConfig(server, group, &config), UA_STATUSCODE_GOOD);
    UA_NodeId updated = writerSettings(group);
    ck_assert(UA_NodeId_equal(&updated, &original));
    checkWriterSettings(group, _i != 0, _i ? headers : uadp.networkMessageContentMask, 42);
    UA_NodeId_clear(&updated);

#ifdef UA_ENABLE_JSON_ENCODING
    /* Replacing the settings type requires permission to remove the old object. */
    config.encodingMimeType = _i ? UA_PUBSUB_ENCODING_UADP : UA_PUBSUB_ENCODING_JSON;
    UA_ExtensionObject_init(&config.messageSettings);
    ck_assert_uint_eq(UA_Server_pushNodeOwner(server, server->pubSubDriver), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(UA_Server_setNodeLocks(server, original, UA_NODELOCK_DELETE),
                      UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(UA_Server_popNodeOwner(server), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(UA_Server_updateWriterGroupConfig(server, group, &config),
                      UA_STATUSCODE_BADNODELETERIGHTS);
    checkWriterSettings(group, _i != 0, _i ? headers : uadp.networkMessageContentMask, 42);
    ck_assert_uint_eq(UA_Server_pushNodeOwner(server, server->pubSubDriver), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(UA_Server_setNodeLocks(server, original, 0), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(UA_Server_popNodeOwner(server), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(UA_Server_updateWriterGroupConfig(server, group, &config), UA_STATUSCODE_GOOD);
    checkWriterSettings(group, !_i, _i ? 0 : defaultJson, 0);
    UA_NodeClass cls;
    ck_assert_uint_eq(UA_Server_readNodeClass(server, original, &cls), UA_STATUSCODE_BADNODEIDUNKNOWN);
#endif
    UA_NodeId_clear(&original);
    UA_NodeId_clear(&group);
    UA_NodeId_clear(&connection);
} END_TEST

#ifdef UA_ENABLE_JSON_ENCODING
static UA_NodeId nestedGroup;
static int nestedAction;
static UA_StatusCode nestedResult;

/* Runs when the settings object with the new encoding is created */
static UA_StatusCode
changeGroupDuringUpdate(UA_Server *s, const UA_NodeId *sessionId, void *sessionContext,
                        const UA_NodeId *nodeId, void **nodeContext) {
    int action = nestedAction;
    nestedAction = -1;
    if(action == 0 || action == 2) {
        nestedResult = UA_Server_removeWriterGroup(s, nestedGroup);
    } else if(action == 1 || action == 3) {
        UA_WriterGroupConfig config;
        ck_assert_uint_eq(UA_Server_getWriterGroupConfig(s, nestedGroup, &config),
                          UA_STATUSCODE_GOOD);
        ck_assert_int_eq(config.encodingMimeType, UA_PUBSUB_ENCODING_JSON);
        config.publishingInterval = 77;
        nestedResult = UA_Server_updateWriterGroupConfig(s, nestedGroup, &config);
        UA_WriterGroupConfig_clear(&config);
    }
    return (action > 1) ? UA_STATUSCODE_BADINTERNALERROR : UA_STATUSCODE_GOOD;
}

static size_t liveContexts;

static UA_StatusCode
newKeyContext(UA_PubSubSecurityPolicy *policy, const UA_ByteString *signingKey,
              const UA_ByteString *encryptingKey, const UA_ByteString *keyNonce,
              void **context) {
    *context = policy;
    liveContexts++;
    return UA_STATUSCODE_GOOD;
}

static void
deleteKeyContext(UA_PubSubSecurityPolicy *policy, void *context) {
    ck_assert_ptr_eq(policy, context);
    liveContexts--;
}

/* Remove or update the group (0, 1) and also reject the new node (2, 3). The
 * update also replaces the SecurityPolicy. The old keys only survive if the
 * update is rolled back. */
START_TEST(ChangeWriterGroupDuringUpdate) {
    UA_NodeId connection;
    addPubSubConnection(UA_STRING("Connection"), UA_STRING(UA_PUBSUB_TEST_UDP_MULTICAST_URL_4840),
                        &connection);
    UA_WriterGroupConfig config = {0};
    config.name = UA_STRING("Group");
    config.publishingInterval = 10;
    config.encodingMimeType = UA_PUBSUB_ENCODING_UADP;
    UA_PubSubSecurityPolicy policies[2];
    memset(policies, 0, sizeof(policies));
    policies[0].newGroupContext = policies[1].newGroupContext = newKeyContext;
    policies[0].deleteGroupContext = policies[1].deleteGroupContext = deleteKeyContext;
    config.securityPolicy = &policies[0];
    liveContexts = 0;
    ck_assert_uint_eq(UA_Server_addWriterGroup(server, connection, &config, &nestedGroup),
                      UA_STATUSCODE_GOOD);
    UA_ByteString key = UA_BYTESTRING_NULL;
    ck_assert_uint_eq(UA_Server_setWriterGroupEncryptionKeys(server, nestedGroup, 1,
                                                             key, key, key),
                      UA_STATUSCODE_GOOD);
    UA_GlobalNodeLifecycle lifecycle = {0};
    if(server->config.nodeLifecycle)
        lifecycle = *server->config.nodeLifecycle;
    lifecycle.constructor = changeGroupDuringUpdate;
    UA_GlobalNodeLifecycle *previous = server->config.nodeLifecycle;
    server->config.nodeLifecycle = &lifecycle;
    nestedAction = _i;
    nestedResult = UA_STATUSCODE_BADUNEXPECTEDERROR;
    config.encodingMimeType = UA_PUBSUB_ENCODING_JSON;
    config.securityPolicy = &policies[1];
    UA_StatusCode res = UA_Server_updateWriterGroupConfig(server, nestedGroup, &config);
    server->config.nodeLifecycle = previous;
    ck_assert_int_eq(nestedAction, -1);
    ck_assert_uint_eq(nestedResult, UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(liveContexts, _i == 3 ? 1 : 0);

    UA_WriterGroupConfig current;
    UA_StatusCode found = UA_Server_getWriterGroupConfig(server, nestedGroup, &current);
    if(_i == 0 || _i == 2) {
        ck_assert_uint_eq(res, UA_STATUSCODE_BADNOTFOUND);
        ck_assert_uint_eq(found, UA_STATUSCODE_BADNOTFOUND);
    } else {
        ck_assert_uint_eq(found, UA_STATUSCODE_GOOD);
        if(_i == 1) {
            ck_assert_uint_eq(res, UA_STATUSCODE_GOOD);
            ck_assert_int_eq(current.encodingMimeType, UA_PUBSUB_ENCODING_JSON);
            ck_assert(current.publishingInterval == 77);
        } else {
            ck_assert_uint_ne(res, UA_STATUSCODE_GOOD);
            ck_assert_int_eq(current.encodingMimeType, UA_PUBSUB_ENCODING_UADP);
        }
        ck_assert_ptr_eq(current.securityPolicy, &policies[_i == 1 ? 1 : 0]);
        UA_WriterGroupConfig_clear(&current);
        ck_assert_uint_eq(UA_Server_removeWriterGroup(server, nestedGroup),
                          UA_STATUSCODE_GOOD);
        ck_assert_uint_eq(liveContexts, 0);
    }
    UA_NodeId_clear(&nestedGroup);
    UA_NodeId_clear(&connection);
} END_TEST
#endif

#ifdef UA_GENERATED_NAMESPACE_ZERO_FULL
START_TEST(WriteWriterGroupMask) {
    UA_NodeId connection, group;
    addPubSubConnection(UA_STRING("Connection"), UA_STRING(UA_PUBSUB_TEST_UDP_MULTICAST_URL_4840),
                        &connection);
    UA_Boolean json = (_i == 2);
    UA_WriterGroupConfig config = {0};
    config.name = UA_STRING("Group");
    config.publishingInterval = 10;
    config.encodingMimeType = json ? UA_PUBSUB_ENCODING_JSON : UA_PUBSUB_ENCODING_UADP;
    UA_UadpWriterGroupMessageDataType uadp = {0};
    if(_i == 1) {
        uadp.groupVersion = 73;
        uadp.networkMessageContentMask = UA_UADPNETWORKMESSAGECONTENTMASK_GROUPHEADER;
        UA_ExtensionObject_setValueNoDelete(&config.messageSettings, &uadp,
            &UA_TYPES[UA_TYPES_UADPWRITERGROUPMESSAGEDATATYPE]);
    }
    ck_assert_uint_eq(UA_Server_addWriterGroup(server, connection, &config, &group),
                      UA_STATUSCODE_GOOD);
    UA_NodeId settings = writerSettings(group);
    UA_NodeId id = findSingleChildNode(server, UA_QUALIFIEDNAME(0, "NetworkMessageContentMask"),
                                       UA_NS0ID(HASPROPERTY), settings);
    /* Both the native mask and its wire representation must round-trip. */
    UA_Variant value = {0};
    ck_assert_uint_eq(UA_Server_readValue(server, id, &value), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(UA_Server_writeValue(server, id, value), UA_STATUSCODE_GOOD);
    UA_Variant_clear(&value);
    UA_UInt32 mask = json ? UA_JSONNETWORKMESSAGECONTENTMASK_NETWORKMESSAGEHEADER |
        UA_JSONNETWORKMESSAGECONTENTMASK_DATASETMESSAGEHEADER :
        UA_UADPNETWORKMESSAGECONTENTMASK_PUBLISHERID;
    UA_Variant_setScalar(&value, &mask, &UA_TYPES[UA_TYPES_UINT32]);
    ck_assert_uint_eq(UA_Server_writeValue(server, id, value), UA_STATUSCODE_GOOD);
    if(json) {
        UA_UInt32 invalid = 0;
        UA_Variant_setScalar(&value, &invalid, &UA_TYPES[UA_TYPES_UINT32]);
        ck_assert_uint_eq(UA_Server_writeValue(server, id, value), UA_STATUSCODE_BADNOTSUPPORTED);
    }
    UA_Variant_setArray(&value, &mask, 1, &UA_TYPES[UA_TYPES_UINT32]);
    ck_assert_uint_eq(UA_Server_writeValue(server, id, value), UA_STATUSCODE_BADTYPEMISMATCH);
    checkWriterSettings(group, json, mask, uadp.groupVersion);
    UA_NodeId_clear(&id);
    UA_NodeId_clear(&settings);
    UA_NodeId_clear(&group);
    UA_NodeId_clear(&connection);
} END_TEST
#endif

START_TEST(removeWriterGroupReleasesSettings) {
    UA_NodeId connection, group;
    addPubSubConnection(UA_STRING("Connection"), UA_STRING(UA_PUBSUB_TEST_UDP_MULTICAST_URL_4840),
                        &connection);
    addWriterGroup(connection, UA_STRING("WriterGroup"), 10, &group);
    UA_NodeId ids[3];
    ids[0] = findSingleChildNode(server, UA_QUALIFIEDNAME(0, "MessageSettings"),
                                 UA_NS0ID(HASCOMPONENT), group);
    size_t count = 1;
#ifdef UA_GENERATED_NAMESPACE_ZERO_FULL
    /* The reduced UadpWriterGroupMessageType has no Property declarations. */
    ids[count++] = findSingleChildNode(server, UA_QUALIFIEDNAME(0, "NetworkMessageContentMask"),
                                       UA_NS0ID(HASPROPERTY), ids[0]);
    ids[count++] = findSingleChildNode(server, UA_QUALIFIEDNAME(0, "GroupVersion"),
                                       UA_NS0ID(HASPROPERTY), ids[0]);
#endif
    for(size_t i = 0; i < count; i++) {
        ck_assert(!UA_NodeId_isNull(&ids[i]));
        ck_assert_uint_eq(UA_Server_addReference(server, UA_NS0ID(OBJECTSFOLDER), UA_NS0ID(ORGANIZES),
                                                 UA_EXPANDEDNODEID_NODEID(ids[i]), true),
                          UA_STATUSCODE_GOOD);
    }
    ck_assert_uint_eq(UA_Server_removeWriterGroup(server, group), UA_STATUSCODE_GOOD);
    for(size_t i = 0; i < count; i++) {
        UA_NodeClass cls;
        ck_assert_uint_eq(UA_Server_readNodeClass(server, ids[i], &cls), UA_STATUSCODE_BADNODEIDUNKNOWN);
        UA_NodeId_clear(&ids[i]);
    }
    UA_NodeId_clear(&group);
    UA_NodeId_clear(&connection);
} END_TEST

START_TEST(replacePubSubPropertySourceBeforeRemoval) {
    UA_NodeId connection;
    addPubSubConnection(UA_STRING("Connection"), UA_STRING(UA_PUBSUB_TEST_UDP_MULTICAST_URL_4840),
                        &connection);
    UA_NodeId id = findSingleChildNode(server, UA_QUALIFIEDNAME(0, "PublisherId"),
                                       UA_NS0ID(HASPROPERTY), connection);
    UA_NodeLockMask mask;
    ck_assert_uint_eq(UA_Server_getNodeLocks(server, id, &mask), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(mask, UA_NODELOCK_CONTEXT | UA_NODELOCK_CALLBACKS);
    ck_assert_uint_eq(UA_Server_pushNodeOwner(server, server->pubSubDriver), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(UA_Server_setNodeLocks(server, id, 0), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(UA_Server_popNodeOwner(server), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(UA_Server_setVariableNode_internalValueSource(server, id, NULL, NULL),
                      UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(UA_Server_setNodeContext(server, id, &mask), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(UA_Server_removePubSubConnection(server, connection), UA_STATUSCODE_GOOD);
    UA_NodeId_clear(&id);
    UA_NodeId_clear(&connection);
} END_TEST

START_TEST(freePubSubManagerRemovesOwnedNodes) {
    UA_NodeId connection, app;
    addPubSubConnection(UA_STRING("Connection"), UA_STRING(UA_PUBSUB_TEST_UDP_MULTICAST_URL_4840),
                        &connection);
    UA_NodeId publisher = findSingleChildNode(server, UA_QUALIFIEDNAME(0, "PublisherId"),
                                               UA_NS0ID(HASPROPERTY), connection);
    ck_assert_uint_eq(UA_Server_addReference(server, UA_NS0ID(OBJECTSFOLDER), UA_NS0ID(ORGANIZES),
        UA_EXPANDEDNODEID_NODEID(publisher), true), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(UA_Server_addObjectNode(server, UA_NODEID_NULL, connection, UA_NS0ID(HASCOMPONENT),
        UA_QUALIFIEDNAME(1, "Application child"), UA_NS0ID(FOLDERTYPE), UA_ObjectAttributes_default,
        NULL, &app), UA_STATUSCODE_GOOD);
    UA_NodeId method = UA_NS0ID(PUBLISHSUBSCRIBE_ADDCONNECTION);
    UA_NodeLockMask locks;
    ck_assert_uint_eq(UA_Server_getNodeLocks(server, method, &locks), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(UA_Server_pushNodeOwner(server, server), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(UA_Server_setNodeLocks(server, method, locks | UA_NODELOCK_CONTEXT),
                      UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(UA_Server_popNodeOwner(server), UA_STATUSCODE_GOOD);
    UA_Driver *drv = server->pubSubDriver;
    const void *owner;
    ck_assert_uint_eq(UA_Server_getNodeOwner(server, publisher, &owner), UA_STATUSCODE_GOOD);
    ck_assert_ptr_eq(owner, drv);
    ck_assert_uint_eq(UA_Server_getNodeOwner(server, method, &owner), UA_STATUSCODE_GOOD);
    ck_assert_ptr_eq(owner, server);
    lockServer(server);
    drv->stop(drv);
    unlockServer(server);
    ck_assert_uint_eq(UA_Server_removeDriver(server, drv), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(UA_Server_getNodeLocks(server, publisher, &locks), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(UA_Server_pushNodeOwner(server, drv), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(UA_Server_setNodeLocks(server, publisher, locks | UA_NODELOCK_DELETE),
                      UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(UA_Server_popNodeOwner(server), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(drv->free(drv), UA_STATUSCODE_BADNODELETERIGHTS);
    ck_assert_uint_eq(UA_Server_pushNodeOwner(server, drv), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(UA_Server_setNodeLocks(server, publisher, locks), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(UA_Server_popNodeOwner(server), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(drv->free(drv), UA_STATUSCODE_GOOD);
    UA_NodeClass cls;
    ck_assert_uint_eq(UA_Server_readNodeClass(server, publisher, &cls), UA_STATUSCODE_BADNODEIDUNKNOWN);
    ck_assert_uint_eq(UA_Server_readNodeClass(server, connection, &cls), UA_STATUSCODE_BADNODEIDUNKNOWN);
    ck_assert_uint_eq(UA_Server_readNodeClass(server, app, &cls), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(UA_Server_getNodeLocks(server, method, &locks), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(locks, UA_NODELOCK_CONTEXT);
    UA_NodeId_clear(&publisher);
    UA_NodeId_clear(&connection);
    UA_NodeId_clear(&app);
} END_TEST

START_TEST(AddSignlePubSubConnectionAndCheckInformationModelRepresentation){
    UA_String connectionName = UA_STRING("Connection 1");
    addPubSubConnection(connectionName, UA_STRING(UA_PUBSUB_TEST_UDP_MULTICAST_URL_4840), &connection1);
    UA_QualifiedName browseName;
    UA_StatusCode retVal = UA_STATUSCODE_GOOD;
    retVal |= UA_Server_readBrowseName(server, connection1, &browseName);
    ck_assert_int_eq(retVal, UA_STATUSCODE_GOOD);
    ck_assert_int_eq(UA_String_equal(&browseName.name, &connectionName), UA_TRUE);
    UA_QualifiedName_clear(&browseName);
    } END_TEST

START_TEST(AddRemoveAddSignlePubSubConnectionAndCheckInformationModelRepresentation){
    UA_String connectionName = UA_STRING("Connection 1");
    addPubSubConnection(connectionName, UA_STRING(UA_PUBSUB_TEST_UDP_MULTICAST_URL_4840), &connection1);
    UA_QualifiedName browseName;
    UA_StatusCode retVal;
    ck_assert_int_eq(UA_Server_removePubSubConnection(server, connection1), UA_STATUSCODE_GOOD);
    retVal = UA_Server_readBrowseName(server, connection1, &browseName);
    ck_assert_int_eq(retVal, UA_STATUSCODE_BADNODEIDUNKNOWN);
    addPubSubConnection(connectionName, UA_STRING(UA_PUBSUB_TEST_UDP_MULTICAST_URL_4840), &connection1);
    retVal = UA_Server_readBrowseName(server, connection1, &browseName);
    ck_assert_int_eq(retVal, UA_STATUSCODE_GOOD);
    ck_assert_int_eq(UA_String_equal(&browseName.name, &connectionName), UA_TRUE);
    UA_QualifiedName_clear(&browseName);
    } END_TEST

START_TEST(AddSinglePublishedDataSetAndCheckInformationModelRepresentation){
    UA_String pdsName = UA_STRING("PDS 1");
    addPublishedDataSet(pdsName, &publishedDataSet1);
    addDataSetField(publishedDataSet1);
    UA_QualifiedName browseName;
    UA_NodeId publishedDataNodeId = findSingleChildNode(server, UA_QUALIFIEDNAME(0, "PublishedData"),
                                                       UA_NODEID_NUMERIC(0, UA_NS0ID_HASPROPERTY), publishedDataSet1);
    UA_NodeId dataSetMetaDataNodeId = findSingleChildNode(server, UA_QUALIFIEDNAME(0, "DataSetMetaData"),
                                                       UA_NODEID_NUMERIC(0, UA_NS0ID_HASPROPERTY), publishedDataSet1);
    UA_NodeId configurationVersionNodeId = findSingleChildNode(server, UA_QUALIFIEDNAME(0, "ConfigurationVersion"),
                                                       UA_NODEID_NUMERIC(0, UA_NS0ID_HASPROPERTY), publishedDataSet1);
    UA_Variant value;
    UA_Variant_init(&value);
    ck_assert_int_eq(UA_Server_readValue(server, publishedDataNodeId, &value), UA_STATUSCODE_GOOD);
    ck_assert(UA_Variant_hasArrayType(&value, &UA_TYPES[UA_TYPES_PUBLISHEDVARIABLEDATATYPE]));
    UA_NodeId dsf1 = ((UA_PublishedVariableDataType *)value.data)[0].publishedVariable;
    UA_NodeId serverCurrentTimeId = UA_NODEID_NUMERIC(0, UA_NS0ID_SERVER_SERVERSTATUS_CURRENTTIME);
    ck_assert(UA_NodeId_equal(&dsf1, &serverCurrentTimeId));
    ck_assert_uint_eq(value.arrayLength, 1);
    UA_Variant_clear(&value);
    UA_Variant_init(&value);
    ck_assert_int_eq(UA_Server_readValue(server, dataSetMetaDataNodeId, &value), UA_STATUSCODE_GOOD);
    ck_assert(UA_Variant_hasScalarType(&value, &UA_TYPES[UA_TYPES_DATASETMETADATATYPE]));
    ck_assert_uint_eq(((UA_DataSetMetaDataType *)value.data)->fieldsSize, 1);
    UA_Variant_clear(&value);
    UA_Variant_init(&value);
    ck_assert_int_eq(UA_Server_readValue(server, configurationVersionNodeId, &value), UA_STATUSCODE_GOOD);
    ck_assert(UA_Variant_hasScalarType(&value, &UA_TYPES[UA_TYPES_CONFIGURATIONVERSIONDATATYPE]));
    UA_Variant_clear(&value);
    ck_assert_int_eq(UA_Server_readBrowseName(server, publishedDataSet1, &browseName), UA_STATUSCODE_GOOD);
    ck_assert_int_eq(UA_String_equal(&browseName.name, &pdsName), UA_TRUE);
    UA_QualifiedName_clear(&browseName);
    } END_TEST

/* Read the value attribute with an IndexRange */
static UA_StatusCode
readRange(const UA_NodeId id, char *range, UA_Variant *out) {
    UA_ReadValueId rvi;
    UA_ReadValueId_init(&rvi);
    rvi.nodeId = id;
    rvi.attributeId = UA_ATTRIBUTEID_VALUE;
    rvi.indexRange = UA_STRING(range);
    UA_DataValue dv = UA_Server_read(server, &rvi, UA_TIMESTAMPSTORETURN_NEITHER);
    UA_StatusCode res = dv.hasStatus ? dv.status : UA_STATUSCODE_GOOD;
    ck_assert(dv.hasValue == (res == UA_STATUSCODE_GOOD));
    *out = dv.value;
    return res;
}

/* The IndexRange is applied to the values generated from the configuration */
START_TEST(ReadPublishedDataWithIndexRange) {
    addPublishedDataSet(UA_STRING("PDS 1"), &publishedDataSet1);
    addDataSetField(publishedDataSet1);
    addDataSetField(publishedDataSet1);
    UA_NodeId publishedData =
        findSingleChildNode(server, UA_QUALIFIEDNAME(0, "PublishedData"),
                            UA_NS0ID(HASPROPERTY), publishedDataSet1);

    UA_Variant value;
    ck_assert_uint_eq(UA_Server_readValue(server, publishedData, &value),
                      UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(value.arrayLength, 2);
    UA_Variant_clear(&value);

    ck_assert_uint_eq(readRange(publishedData, "1", &value), UA_STATUSCODE_GOOD);
    ck_assert(UA_Variant_hasArrayType(&value, &UA_TYPES[UA_TYPES_PUBLISHEDVARIABLEDATATYPE]));
    ck_assert_uint_eq(value.arrayLength, 1);
    UA_Variant_clear(&value);

    ck_assert_uint_eq(readRange(publishedData, "2", &value),
                      UA_STATUSCODE_BADINDEXRANGENODATA);

    /* No IndexRange for scalar values */
    UA_NodeId state = UA_NS0ID(PUBLISHSUBSCRIBE_STATUS_STATE);
    ck_assert_uint_eq(readRange(state, "0", &value),
                      UA_STATUSCODE_BADINDEXRANGENODATA);
} END_TEST

START_TEST(AddRemoveAddSinglePublishedDataSetAndCheckInformationModelRepresentation){
    UA_String pdsName = UA_STRING("PDS 1");
    addPublishedDataSet(pdsName, &publishedDataSet1);
    UA_QualifiedName browseName;
    UA_StatusCode retVal;
    ck_assert_int_eq(UA_Server_removePublishedDataSet(server, publishedDataSet1), UA_STATUSCODE_GOOD);
    retVal = UA_Server_readBrowseName(server, publishedDataSet1, &browseName);
    ck_assert_int_eq(retVal, UA_STATUSCODE_BADNODEIDUNKNOWN);
    addPublishedDataSet(pdsName, &publishedDataSet1);
    retVal = UA_Server_readBrowseName(server, publishedDataSet1, &browseName);
    ck_assert_int_eq(retVal, UA_STATUSCODE_GOOD);
    ck_assert_int_eq(UA_String_equal(&browseName.name, &pdsName), UA_TRUE);
    UA_QualifiedName_clear(&browseName);
    } END_TEST

START_TEST(AddSingleWriterGroupAndCheckInformationModelRepresentation){
    UA_String connectionName = UA_STRING("Connection 1");
    addPubSubConnection(connectionName, UA_STRING(UA_PUBSUB_TEST_UDP_MULTICAST_URL_4840), &connection1);
    UA_String pdsName = UA_STRING("PDS 1");
    addPublishedDataSet(pdsName, &publishedDataSet1);
    UA_String wgName = UA_STRING("WriterGroup 1");
    addWriterGroup(connection1, wgName, 10, &writerGroup1);
    UA_QualifiedName browseName;
    ck_assert_int_eq(UA_Server_readBrowseName(server, writerGroup1, &browseName), UA_STATUSCODE_GOOD);
    ck_assert_int_eq(UA_String_equal(&browseName.name, &wgName), UA_TRUE);
    UA_QualifiedName_clear(&browseName);

    UA_Variant value;
    UA_Variant_init(&value);
    UA_NodeId  statusIdNode = findSingleChildNode(server, UA_QUALIFIEDNAME(0, "Status"),
                                              UA_NODEID_NUMERIC(0, UA_NS0ID_HASCOMPONENT),
                                              writerGroup1);

    UA_NodeId stateIdNode = findSingleChildNode(server, UA_QUALIFIEDNAME(0, "State"),
                                              UA_NODEID_NUMERIC(0, UA_NS0ID_HASCOMPONENT),
                                              statusIdNode);

    ck_assert_int_eq(UA_Server_readValue(server, stateIdNode, &value), UA_STATUSCODE_GOOD);
    UA_Variant_clear(&value);

    } END_TEST

START_TEST(AddRemoveAddSingleWriterGroupAndCheckInformationModelRepresentation){
    UA_String connectionName = UA_STRING("Connection 1");
    addPubSubConnection(connectionName, UA_STRING(UA_PUBSUB_TEST_UDP_MULTICAST_URL_4840), &connection1);
    UA_String pdsName = UA_STRING("PDS 1");
    addPublishedDataSet(pdsName, &publishedDataSet1);
    UA_String wgName = UA_STRING("WriterGroup 1");
    addWriterGroup(connection1, wgName, 10, &writerGroup1);
    UA_QualifiedName browseName;
    UA_StatusCode retVal;
    ck_assert_int_eq(UA_Server_removeWriterGroup(server, writerGroup1), UA_STATUSCODE_GOOD);
    retVal = UA_Server_readBrowseName(server, writerGroup1, &browseName);
    ck_assert_int_eq(retVal, UA_STATUSCODE_BADNODEIDUNKNOWN);
    addWriterGroup(connection1, wgName, 10, &writerGroup1);
    retVal = UA_Server_readBrowseName(server, writerGroup1, &browseName);
    ck_assert_int_eq(retVal, UA_STATUSCODE_GOOD);
    ck_assert_int_eq(UA_String_equal(&browseName.name, &wgName), UA_TRUE);
    UA_QualifiedName_clear(&browseName);
    } END_TEST

START_TEST(AddSingleDataSetWriterAndCheckInformationModelRepresentation){
    UA_String connectionName = UA_STRING("Connection 1");
    addPubSubConnection(connectionName, UA_STRING(UA_PUBSUB_TEST_UDP_MULTICAST_URL_4840), &connection1);
    UA_String pdsName = UA_STRING("PDS 1");
    addPublishedDataSet(pdsName, &publishedDataSet1);
    UA_String wgName = UA_STRING("WriterGroup 1");
    addWriterGroup(connection1, wgName, 10, &writerGroup1);
    UA_String dswName = UA_STRING("DataSetWriter 1");
    addDataSetWriter(writerGroup1, publishedDataSet1, dswName, &dataSetWriter1);
    UA_QualifiedName browseName;
    ck_assert_int_eq(UA_Server_readBrowseName(server, dataSetWriter1, &browseName), UA_STATUSCODE_GOOD);
    ck_assert_int_eq(UA_String_equal(&browseName.name, &dswName), UA_TRUE);
    UA_QualifiedName_clear(&browseName);
    UA_Variant value;
    UA_Variant_init(&value);
    UA_NodeId  statusIdNode = findSingleChildNode(server, UA_QUALIFIEDNAME(0, "Status"),
                                              UA_NODEID_NUMERIC(0, UA_NS0ID_HASCOMPONENT),
                                              dataSetWriter1);

    UA_NodeId stateIdNode = findSingleChildNode(server, UA_QUALIFIEDNAME(0, "State"),
                                              UA_NODEID_NUMERIC(0, UA_NS0ID_HASCOMPONENT),
                                              statusIdNode);

    ck_assert_int_eq(UA_Server_readValue(server, stateIdNode, &value), UA_STATUSCODE_GOOD);
    UA_Variant_clear(&value);

    } END_TEST

START_TEST(AddRemoveAddSingleDataSetWriterAndCheckInformationModelRepresentation){
    UA_String connectionName = UA_STRING("Connection 1");
    addPubSubConnection(connectionName, UA_STRING(UA_PUBSUB_TEST_UDP_MULTICAST_URL_4840), &connection1);
    UA_String pdsName = UA_STRING("PDS 1");
    addPublishedDataSet(pdsName, &publishedDataSet1);
    UA_String wgName = UA_STRING("WriterGroup 1");
    addWriterGroup(connection1, wgName, 10, &writerGroup1);
    UA_String dswName = UA_STRING("DataSetWriter 1");
    addDataSetWriter(writerGroup1, publishedDataSet1, dswName, &dataSetWriter1);
    UA_QualifiedName browseName;
    UA_StatusCode retVal;
    ck_assert_int_eq(UA_Server_removeDataSetWriter(server, dataSetWriter1), UA_STATUSCODE_GOOD);
    retVal = UA_Server_readBrowseName(server, dataSetWriter1, &browseName);
    ck_assert_int_eq(retVal, UA_STATUSCODE_BADNODEIDUNKNOWN);
    addDataSetWriter(writerGroup1, publishedDataSet1, dswName, &dataSetWriter1);
    retVal = UA_Server_readBrowseName(server, dataSetWriter1, &browseName);
    ck_assert_int_eq(retVal, UA_STATUSCODE_GOOD);
    ck_assert_int_eq(UA_String_equal(&browseName.name, &dswName), UA_TRUE);
    UA_QualifiedName_clear(&browseName);
    } END_TEST

START_TEST(ReadPublishIntervalAndCompareWithInternalValue){
    setupBasicPubSubConfiguration();
    UA_NodeId publishIntervalId = findSingleChildNode(server, UA_QUALIFIEDNAME(0, "PublishingInterval"),
                                                      UA_NODEID_NUMERIC(0, UA_NS0ID_HASPROPERTY), writerGroup1);
    UA_Variant value;
    UA_Variant_init(&value);
    ck_assert_int_eq(UA_Server_readValue(server, publishIntervalId, &value), UA_STATUSCODE_GOOD);
    ck_assert(UA_Variant_hasScalarType(&value, &UA_TYPES[UA_TYPES_DURATION]));
    ck_assert(doubleEqual((UA_Double) *((UA_Duration *) value.data), 10, 0.05));
    UA_Variant_clear(&value);
    } END_TEST

START_TEST(WritePublishIntervalAndCompareWithInternalValue){
        setupBasicPubSubConfiguration();
        UA_NodeId publishIntervalId = findSingleChildNode(server, UA_QUALIFIEDNAME(0, "PublishingInterval"),
                                                          UA_NODEID_NUMERIC(0, UA_NS0ID_HASPROPERTY), writerGroup1);
        UA_Variant value;
        UA_Variant_init(&value);
        UA_Duration interval = 100;
        UA_Variant_setScalar(&value, &interval, &UA_TYPES[UA_TYPES_DURATION]);
        ck_assert_int_eq(UA_Server_writeValue(server, publishIntervalId, value), UA_STATUSCODE_GOOD);

        ck_assert_int_eq(UA_Server_readValue(server, publishIntervalId, &value), UA_STATUSCODE_GOOD);
        ck_assert(UA_Variant_hasScalarType(&value, &UA_TYPES[UA_TYPES_DURATION]));
        ck_assert(doubleEqual((UA_Double) *((UA_Duration *) value.data), 100, 0.05));
        UA_Variant_clear(&value);
    } END_TEST

static UA_StatusCode
externalSchedule(UA_Server *s, UA_NodeId id, void *ctx,
                 UA_PubSubState *state, UA_PubSubState target) {
    *state = target;
    return UA_STATUSCODE_GOOD;
}

static UA_StatusCode
writeInterval(UA_NodeId property, UA_Duration interval) {
    UA_Variant value;
    UA_Variant_setScalar(&value, &interval, &UA_TYPES[UA_TYPES_DURATION]);
    return UA_Server_writeValue(server, property, value);
}

/* Zero, negative, shorter than a timer tick, not a number and beyond the
 * range of the clock. */
static void
checkIntervalLimits(UA_NodeId property, const UA_WriterGroup *wg) {
    const UA_Duration rejected[] = {0, -1, 0.00001, NAN, INFINITY, 1e15, 9e14};
    UA_Duration before = wg->config.publishingInterval;
    for(size_t i = 0; i < sizeof(rejected) / sizeof(rejected[0]); i++) {
        ck_assert_uint_eq(writeInterval(property, rejected[i]), UA_STATUSCODE_BADOUTOFRANGE);
        ck_assert(wg->config.publishingInterval == before);
    }
}

static UA_StatusCode
failModifyTimer(UA_EventLoop *el, UA_UInt64 timerId, UA_Double interval_ms,
                const UA_DateTime *baseTime, UA_TimerPolicy timerPolicy) {
    return UA_STATUSCODE_BADOUTOFMEMORY;
}

START_TEST(WriteLivePublishingInterval) {
    UA_NodeId connection, group;
    addPubSubConnection(UA_STRING("Connection"), UA_STRING(UA_PUBSUB_TEST_UDP_MULTICAST_URL_4840),
                        &connection);
    UA_EventLoop *el = server->config.eventLoop;
    UA_WriterGroupConfig config = {0};
    config.name = UA_STRING("Group");
    config.publishingInterval = 10;
    UA_DateTime now = el->dateTime_nowMonotonic(el);
    UA_DateTime base = now - 7 * UA_DATETIME_MSEC;
    if(_i == 1)
        ck_assert_uint_eq(UA_KeyValueMap_setScalar(&config.groupProperties,
            UA_QUALIFIEDNAME(0, "__publish-basetime"), &base, &UA_TYPES[UA_TYPES_DATETIME]),
            UA_STATUSCODE_GOOD);
    if(_i == 2)
        config.customStateMachine = externalSchedule;
    ck_assert_uint_eq(UA_Server_addWriterGroup(server, connection, &config, &group),
                      UA_STATUSCODE_GOOD);
    UA_KeyValueMap_clear(&config.groupProperties);
    ck_assert_uint_eq(UA_Server_enablePubSubConnection(server, connection), UA_STATUSCODE_GOOD);
    UA_NodeId interval = findSingleChildNode(server, UA_QUALIFIEDNAME(0, "PublishingInterval"),
                                             UA_NS0ID(HASPROPERTY), group);
    UA_WriterGroup *wg = UA_WriterGroup_find(getPSM(server), group);
    checkIntervalLimits(interval, wg);
    ck_assert_uint_eq(UA_Server_enableWriterGroup(server, group), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(wg->head.state, UA_PUBSUBSTATE_OPERATIONAL);
    UA_UInt64 timer = wg->publishCallbackId;
    if(_i != 2) {
        /* Rejected values and scheduling failures must preserve the old
         * deadline as well as the configured interval. */
        ck_assert_uint_ne(timer, 0);
        UA_DateTime deadline = el->nextTimer(el);
        checkIntervalLimits(interval, wg);
        UA_StatusCode (*modifyTimer)(UA_EventLoop*, UA_UInt64, UA_Double,
                                     const UA_DateTime*, UA_TimerPolicy) = el->modifyTimer;
        el->modifyTimer = failModifyTimer;
        ck_assert_uint_eq(writeInterval(interval, 20), UA_STATUSCODE_BADOUTOFMEMORY);
        el->modifyTimer = modifyTimer;
        ck_assert_uint_eq(wg->publishCallbackId, timer);
        ck_assert(wg->config.publishingInterval == 10);
        ck_assert(el->nextTimer(el) == deadline);
    } else {
        /* A realtime application supplies its own scheduler. */
        ck_assert_uint_eq(timer, 0);
        checkIntervalLimits(interval, wg);
    }
    ck_assert_uint_eq(writeInterval(interval, 20), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(wg->publishCallbackId, timer);
    ck_assert(wg->config.publishingInterval == 20);
    if(_i != 2) {
        UA_DateTime deadline = now + (_i ? 13 : 20) * UA_DATETIME_MSEC;
        ck_assert(el->nextTimer(el) == deadline);
        /* Writing the same value again keeps the deadline */
        UA_fakeSleep(5);
        ck_assert_uint_eq(writeInterval(interval, 20), UA_STATUSCODE_GOOD);
        ck_assert(el->nextTimer(el) == deadline);
    }
    UA_NodeId_clear(&interval);
    UA_NodeId_clear(&group);
    UA_NodeId_clear(&connection);
} END_TEST

/* Native configurations and files can carry any interval. The built-in state
 * machine rejects it on activation. A corrected value permits a retry. */
START_TEST(EnableInvalidPublishingInterval) {
    const UA_Duration invalid[] = {0, 0.00001, NAN, 9e14};
    UA_NodeId connection, group;
    addPubSubConnection(UA_STRING("Connection"), UA_STRING(UA_PUBSUB_TEST_UDP_MULTICAST_URL_4840),
                        &connection);
    UA_WriterGroupConfig config = {0};
    config.name = UA_STRING("Group");
    config.publishingInterval = invalid[_i];
    ck_assert_uint_eq(UA_Server_addWriterGroup(server, connection, &config, &group),
                      UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(UA_Server_enablePubSubConnection(server, connection), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(UA_Server_enableWriterGroup(server, group), UA_STATUSCODE_BADOUTOFRANGE);
    UA_WriterGroup *wg = UA_WriterGroup_find(getPSM(server), group);
    ck_assert_uint_eq(wg->head.state, UA_PUBSUBSTATE_ERROR);
    ck_assert_uint_eq(wg->publishCallbackId, 0);

    UA_NodeId interval = findSingleChildNode(server, UA_QUALIFIEDNAME(0, "PublishingInterval"),
                                             UA_NS0ID(HASPROPERTY), group);
    ck_assert_uint_eq(writeInterval(interval, 20), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(UA_Server_enableWriterGroup(server, group), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(wg->head.state, UA_PUBSUBSTATE_OPERATIONAL);
    UA_NodeId_clear(&interval);
    UA_NodeId_clear(&group);
    UA_NodeId_clear(&connection);
} END_TEST

START_TEST(ReadAddressAndCompareWithInternalValue){
        setupBasicPubSubConfiguration();
        UA_NodeId address = findSingleChildNode(server, UA_QUALIFIEDNAME(0, "Address"),
                                                          UA_NODEID_NUMERIC(0, UA_NS0ID_HASCOMPONENT), connection1);
        UA_NodeId url = findSingleChildNode(server, UA_QUALIFIEDNAME(0, "Url"),
                                            UA_NODEID_NUMERIC(0, UA_NS0ID_HASCOMPONENT), address);
        UA_NodeId networkInterface = findSingleChildNode(server, UA_QUALIFIEDNAME(0, "NetworkInterface"),
                                            UA_NODEID_NUMERIC(0, UA_NS0ID_HASCOMPONENT), address);
        UA_PubSubConnectionConfig connectionConfig;
        memset(&connectionConfig, 0, sizeof(connectionConfig));
        UA_Server_getPubSubConnectionConfig(server, connection1, &connectionConfig);
        UA_Variant value;
        UA_Variant_init(&value);
        ck_assert_int_eq(UA_Server_readValue(server, url, &value), UA_STATUSCODE_GOOD);
        UA_NetworkAddressUrlDataType *networkAddressUrlDataType = (UA_NetworkAddressUrlDataType *)connectionConfig.address.data;
        ck_assert(UA_Variant_hasScalarType(&value, &UA_TYPES[UA_TYPES_STRING]));
        ck_assert(UA_String_equal(((UA_String *) value.data), &networkAddressUrlDataType->url));
        UA_Variant_clear(&value);
        ck_assert_int_eq(UA_Server_readValue(server, networkInterface, &value), UA_STATUSCODE_GOOD);
        ck_assert(UA_String_equal(((UA_String *) value.data), &networkAddressUrlDataType->networkInterface));
        UA_PubSubConnectionConfig_clear(&connectionConfig);
        UA_Variant_clear(&value);
    } END_TEST

START_TEST(AddSingleDataSetReaderAndCheckInformationModelRepresentation){
    UA_String connectionName = UA_STRING("Connection 1");
    addPubSubConnection(connectionName, UA_STRING(UA_PUBSUB_TEST_UDP_MULTICAST_URL_4840), &connection1);
    UA_String rgName = UA_STRING("ReaderGroup 1");
    addReaderGroup(connection1, rgName, &readerGroup1);
    UA_String dsrName = UA_STRING("DataSetReader 1");
    addDataSetReader(readerGroup1, dsrName, &dataSetReader1);
    UA_QualifiedName browseName;
    ck_assert_int_eq(UA_Server_readBrowseName(server, dataSetReader1, &browseName), UA_STATUSCODE_GOOD);

    ck_assert_int_eq(UA_String_equal(&browseName.name, &dsrName), UA_TRUE);
    
    UA_QualifiedName_clear(&browseName);

    UA_Variant value;
    UA_Variant_init(&value);
    UA_NodeId  statusIdNode = findSingleChildNode(server, UA_QUALIFIEDNAME(0, "Status"),
                                              UA_NODEID_NUMERIC(0, UA_NS0ID_HASCOMPONENT),
                                              dataSetReader1);

    UA_NodeId stateIdNode = findSingleChildNode(server, UA_QUALIFIEDNAME(0, "State"),
                                              UA_NODEID_NUMERIC(0, UA_NS0ID_HASCOMPONENT),
                                              statusIdNode);

    ck_assert_int_eq(UA_Server_readValue(server, stateIdNode, &value), UA_STATUSCODE_GOOD);
    UA_Variant_clear(&value);

    } END_TEST

START_TEST(AddRemoveAddSingleDataSetReaderAndCheckInformationModelRepresentation){
    UA_StatusCode retVal;
    UA_String connectionName = UA_STRING("Connection 1");
    addPubSubConnection(connectionName, UA_STRING(UA_PUBSUB_TEST_UDP_MULTICAST_URL_4840), &connection1);
    UA_String rgName = UA_STRING("ReaderGroup 1");
    addReaderGroup(connection1,  rgName, &readerGroup1);
    UA_String dsrName = UA_STRING("DataSetReader 1");
    addDataSetReader(readerGroup1, dsrName, &dataSetReader1);
    UA_QualifiedName browseName;
    ck_assert_int_eq(UA_Server_removeDataSetReader(server, dataSetReader1), UA_STATUSCODE_GOOD);
    retVal = UA_Server_readBrowseName(server, dataSetReader1, &browseName);
    ck_assert_int_eq(retVal, UA_STATUSCODE_BADNODEIDUNKNOWN);
    addDataSetReader(readerGroup1, dsrName, &dataSetReader1);
    retVal = UA_Server_readBrowseName(server, dataSetReader1, &browseName);
    ck_assert_int_eq(retVal, UA_STATUSCODE_GOOD);
    ck_assert_int_eq(UA_String_equal(&browseName.name, &dsrName), UA_TRUE);
    UA_QualifiedName_clear(&browseName);
    } END_TEST

START_TEST(AddSingleReaderGroupAndCheckInformationModelRepresentation){
    UA_String connectionName = UA_STRING("Connection 1");
    addPubSubConnection(connectionName, UA_STRING(UA_PUBSUB_TEST_UDP_MULTICAST_URL_4840), &connection1);
    UA_String rgName = UA_STRING("ReaderGroup 1");
    addReaderGroup(connection1, rgName, &readerGroup1);
    UA_QualifiedName browseName;
    ck_assert_int_eq(UA_Server_readBrowseName(server, readerGroup1, &browseName), UA_STATUSCODE_GOOD);
    ck_assert_int_eq(UA_String_equal(&browseName.name, &rgName), UA_TRUE);
    UA_QualifiedName_clear(&browseName);

    UA_Variant value;
    UA_Variant_init(&value);
    UA_NodeId  statusIdNode = findSingleChildNode(server, UA_QUALIFIEDNAME(0, "Status"),
                                              UA_NODEID_NUMERIC(0, UA_NS0ID_HASCOMPONENT),
                                              readerGroup1);

    UA_NodeId stateIdNode = findSingleChildNode(server, UA_QUALIFIEDNAME(0, "State"),
                                              UA_NODEID_NUMERIC(0, UA_NS0ID_HASCOMPONENT),
                                              statusIdNode);

    ck_assert_int_eq(UA_Server_readValue(server, stateIdNode, &value), UA_STATUSCODE_GOOD);
    UA_Variant_clear(&value);

    } END_TEST

START_TEST(AddRemoveAddSingleReaderGroupAndCheckInformationModelRepresentation){
    UA_String connectionName = UA_STRING("Connection 1");
    addPubSubConnection(connectionName, UA_STRING(UA_PUBSUB_TEST_UDP_MULTICAST_URL_4840), &connection1);
    UA_String rgName = UA_STRING("ReaderGroup 1");
    addReaderGroup(connection1, rgName, &readerGroup1);
    UA_QualifiedName browseName;
    UA_StatusCode retVal;
    ck_assert_int_eq(UA_Server_removeReaderGroup(server, readerGroup1), UA_STATUSCODE_GOOD);
    retVal = UA_Server_readBrowseName(server, readerGroup1, &browseName);
    ck_assert_int_eq(retVal, UA_STATUSCODE_BADNODEIDUNKNOWN);
    addReaderGroup(connection1, rgName, &readerGroup1);
    retVal = UA_Server_readBrowseName(server, readerGroup1, &browseName);
    ck_assert_int_eq(retVal, UA_STATUSCODE_GOOD);
    ck_assert_int_eq(UA_String_equal(&browseName.name, &rgName), UA_TRUE);
    UA_QualifiedName_clear(&browseName);
    } END_TEST

START_TEST(ReadWriterGroupIdAndCompareWithInternalValue){
    setupBasicPubSubConfiguration();
    UA_NodeId writerGroupIdNode = findSingleChildNode(server, UA_QUALIFIEDNAME(0, "WriterGroupId"),
                                                       UA_NODEID_NUMERIC(0, UA_NS0ID_HASPROPERTY), dataSetReader1);
    UA_Variant value;
    UA_Variant_init(&value);
    UA_UInt16 writerGroupId = 100;
    UA_Variant_setScalar(&value, &writerGroupId, &UA_TYPES[UA_TYPES_UINT16]);
    ck_assert_int_eq(UA_Server_writeValue(server, writerGroupIdNode, value), UA_STATUSCODE_GOOD);
    ck_assert_int_eq(UA_Server_readValue(server, writerGroupIdNode, &value), UA_STATUSCODE_GOOD);
    ck_assert(UA_Variant_hasScalarType(&value, &UA_TYPES[UA_TYPES_UINT16]));
    ck_assert(doubleEqual((UA_Double) *((UA_UInt16 *) value.data), 100, 0.05));
    UA_Variant_clear(&value);
    } END_TEST

START_TEST(ReadDataSetWriterIdAndCompareWithInternalValue){
    setupBasicPubSubConfiguration();
    UA_NodeId dataSetwriterIdNode = findSingleChildNode(server, UA_QUALIFIEDNAME(0, "DataSetWriterId"),
                                                         UA_NODEID_NUMERIC(0, UA_NS0ID_HASPROPERTY), dataSetReader1);
    UA_Variant value;
    UA_Variant_init(&value);
    UA_UInt16 dataSetwriterId = 62541;
    UA_Variant_setScalar(&value, &dataSetwriterId, &UA_TYPES[UA_TYPES_UINT16]);
    ck_assert_int_eq(UA_Server_writeValue(server, dataSetwriterIdNode, value), UA_STATUSCODE_GOOD);
    ck_assert_int_eq(UA_Server_readValue(server, dataSetwriterIdNode, &value), UA_STATUSCODE_GOOD);
    ck_assert(UA_Variant_hasScalarType(&value, &UA_TYPES[UA_TYPES_UINT16]));
    ck_assert(doubleEqual((UA_Double) *((UA_UInt16 *) value.data), 62541, 0.05));
    UA_Variant_clear(&value);
    } END_TEST

START_TEST(ReadDataSetWriterIdWGAndCompareWithInternalValue){
    setupBasicPubSubConfiguration();
    UA_NodeId dataSetWriterIdNode = findSingleChildNode(server, UA_QUALIFIEDNAME(0, "DataSetWriterId"),
                                                        UA_NODEID_NUMERIC(0, UA_NS0ID_HASPROPERTY), dataSetWriter4);
    UA_Variant value;
    UA_Variant_init(&value);
    ck_assert_int_eq(UA_Server_readValue(server, dataSetWriterIdNode, &value), UA_STATUSCODE_GOOD);
    ck_assert(UA_Variant_hasScalarType(&value, &UA_TYPES[UA_TYPES_UINT16]));
    ck_assert_int_eq(*((UA_UInt16 *) value.data), 62541);
    UA_Variant_clear(&value);
    } END_TEST

/* Read a child of the component. A dot separates the browse path. */
static UA_Variant
readPath(UA_NodeId start, const char *path, UA_NodeId *found) {
    UA_NodeId current;
    ck_assert_uint_eq(UA_NodeId_copy(&start, &current), UA_STATUSCODE_GOOD);
    while(*path) {
        size_t len = strcspn(path, ".");
        char name[64];
        ck_assert_uint_lt(len, sizeof(name));
        memcpy(name, path, len);
        name[len] = 0;
        UA_NodeId next = findSingleChildNode(server, UA_QUALIFIEDNAME(0, name),
                                             UA_NS0ID(HASPROPERTY), current);
        if(UA_NodeId_isNull(&next))
            next = findSingleChildNode(server, UA_QUALIFIEDNAME(0, name),
                                       UA_NS0ID(HASCOMPONENT), current);
        ck_assert_msg(!UA_NodeId_isNull(&next), "%s is missing", name);
        UA_NodeId_clear(&current);
        current = next;
        path += len + (path[len] == '.');
    }
    UA_Variant value;
    UA_Variant_init(&value);
    ck_assert_uint_eq(UA_Server_readValue(server, current, &value), UA_STATUSCODE_GOOD);
    if(found)
        *found = current;
    else
        UA_NodeId_clear(&current);
    return value;
}

static void
checkPath(UA_NodeId start, const char *path, const void *expected, const UA_DataType *type) {
    UA_Variant value = readPath(start, path, NULL);
    ck_assert_msg(UA_Variant_hasScalarType(&value, type), "%s has the wrong type", path);
    ck_assert_msg(UA_equal(value.data, expected, type), "%s has the wrong value", path);
    UA_Variant_clear(&value);
}

static void
checkMethods(UA_NodeId component, UA_Boolean enabled, size_t count, const UA_UInt32 *methods) {
    UA_NodeId status = findSingleChildNode(server, UA_QUALIFIEDNAME(0, "Status"),
                                           UA_NS0ID(HASCOMPONENT), component);
    for(size_t i = 0; i < count + 2; i++) {
        /* All components with a state can be enabled and disabled */
        UA_Boolean isStatus = i >= count;
        if(isStatus && UA_NodeId_isNull(&status))
            break;
        UA_NodeId method = UA_NODEID_NUMERIC(0, !isStatus ? methods[i] : i == count ?
            UA_NS0ID_PUBSUBSTATUSTYPE_ENABLE : UA_NS0ID_PUBSUBSTATUSTYPE_DISABLE);
        UA_BrowseDescription bd;
        UA_BrowseDescription_init(&bd);
        bd.nodeId = isStatus ? status : component;
        bd.referenceTypeId = UA_NS0ID(HASCOMPONENT);
        UA_BrowseResult br = UA_Server_browse(server, 0, &bd);
        UA_Boolean found = false;
        for(size_t j = 0; j < br.referencesSize; j++)
            found |= UA_NodeId_equal(&br.references[j].nodeId.nodeId, &method);
        UA_BrowseResult_clear(&br);
        ck_assert_msg(found == enabled, "method i=%u", method.identifier.numeric);
    }
    UA_NodeId_clear(&status);
}

/* Every component exposes its configuration, state and methods. The server
 * does not have to run. */
START_TEST(ComponentNodesExposeConfiguration) {
    UA_Boolean methods = _i != 0;
    server = UA_Server_newForUnitTest();
    ck_assert_ptr_nonnull(server);
    UA_Server_getConfig(server)->pubSubConfig.enableInformationModelMethods = methods;
    const UA_DataType *u16 = &UA_TYPES[UA_TYPES_UINT16];
    const UA_DataType *string = &UA_TYPES[UA_TYPES_STRING];
    const UA_DataType *stateType = &UA_TYPES[UA_TYPES_PUBSUBSTATE];
    const UA_DataType *metaType = &UA_TYPES[UA_TYPES_DATASETMETADATATYPE];
    UA_PubSubState disabled = UA_PUBSUBSTATE_DISABLED;

    UA_PubSubConnectionConfig cc = {0};
    cc.name = UA_STRING("Connection");
    UA_NetworkAddressUrlDataType url = {UA_PubSubTest_getMulticastInterface(),
                                        UA_STRING(UA_PUBSUB_TEST_UDP_MULTICAST_URL_4840)};
    UA_Variant_setScalar(&cc.address, &url, &UA_TYPES[UA_TYPES_NETWORKADDRESSURLDATATYPE]);
    cc.transportProfileUri =
        UA_STRING("http://opcfoundation.org/UA-Profile/Transport/pubsub-udp-uadp");
    cc.publisherId.idType = UA_PUBLISHERIDTYPE_UINT16;
    cc.publisherId.id.uint16 = 2234;
    UA_KeyValuePair property;
    UA_UInt32 ttl = 3;
    property.key = UA_QUALIFIEDNAME(0, "ttl");
    UA_Variant_setScalar(&property.value, &ttl, &UA_TYPES[UA_TYPES_UINT32]);
    cc.connectionProperties.map = &property;
    cc.connectionProperties.mapSize = 1;
    UA_NodeId c;
    ck_assert_uint_eq(UA_Server_addPubSubConnection(server, &cc, &c), UA_STATUSCODE_GOOD);
    checkPath(c, "PublisherId", &cc.publisherId.id.uint16, u16);
    checkPath(c, "TransportProfileUri", &cc.transportProfileUri, string);
    checkPath(c, "Address.Url", &url.url, string);
    checkPath(c, "Address.NetworkInterface", &url.networkInterface, string);
    checkPath(c, "Status.State", &disabled, stateType);
    UA_Variant properties = readPath(c, "ConnectionProperties", NULL);
    ck_assert(UA_Variant_hasArrayType(&properties, &UA_TYPES[UA_TYPES_KEYVALUEPAIR]));
    ck_assert_uint_eq(properties.arrayLength, 1);
    ck_assert(UA_equal(properties.data, &property, &UA_TYPES[UA_TYPES_KEYVALUEPAIR]));
    UA_Variant_clear(&properties);
    UA_UInt32 connectionMethods[] = {UA_NS0ID_PUBSUBCONNECTIONTYPE_ADDWRITERGROUP,
                                     UA_NS0ID_PUBSUBCONNECTIONTYPE_ADDREADERGROUP,
                                     UA_NS0ID_PUBSUBCONNECTIONTYPE_REMOVEGROUP};
    checkMethods(c, methods, 3, connectionMethods);

    UA_NodeId pds;
    addPublishedDataSet(UA_STRING("Published"), &pds);
    addDataSetField(pds);
    UA_DataSetMetaDataType metaData;
    ck_assert_uint_eq(UA_Server_getPublishedDataSetMetaData(server, pds, &metaData),
                      UA_STATUSCODE_GOOD);
    checkPath(pds, "DataSetMetaData", &metaData, metaType);
    checkPath(pds, "ConfigurationVersion", &metaData.configurationVersion,
              &UA_TYPES[UA_TYPES_CONFIGURATIONVERSIONDATATYPE]);
    UA_Variant published = readPath(pds, "PublishedData", NULL);
    ck_assert(UA_Variant_hasArrayType(&published, &UA_TYPES[UA_TYPES_PUBLISHEDVARIABLEDATATYPE]));
    ck_assert_uint_eq(published.arrayLength, 1);
    UA_Variant_clear(&published);
    UA_UInt32 pdsMethods[] = {UA_NS0ID_PUBLISHEDDATAITEMSTYPE_ADDVARIABLES,
                              UA_NS0ID_PUBLISHEDDATAITEMSTYPE_REMOVEVARIABLES};
    checkMethods(pds, methods, 2, pdsMethods);

    UA_WriterGroupConfig wc = {0};
    wc.name = UA_STRING("Writers");
    wc.publishingInterval = 125.5;
    wc.keepAliveTime = 7;
    wc.encodingMimeType = UA_PUBSUB_ENCODING_UADP;
    UA_NodeId wg;
    ck_assert_uint_eq(UA_Server_addWriterGroup(server, c, &wc, &wg), UA_STATUSCODE_GOOD);
    checkPath(wg, "PublishingInterval", &wc.publishingInterval, &UA_TYPES[UA_TYPES_DURATION]);
    checkPath(wg, "KeepAliveTime", &wc.keepAliveTime, &UA_TYPES[UA_TYPES_DURATION]);
    checkPath(wg, "Status.State", &disabled, stateType);
    UA_UInt32 wgMethods[] = {UA_NS0ID_WRITERGROUPTYPE_ADDDATASETWRITER,
                             UA_NS0ID_WRITERGROUPTYPE_REMOVEDATASETWRITER};
    checkMethods(wg, methods, 2, wgMethods);

    UA_DataSetWriterConfig dc = {0};
    dc.name = UA_STRING("Writer");
    dc.dataSetWriterId = 62541;
    UA_NodeId dsw;
    ck_assert_uint_eq(UA_Server_addDataSetWriter(server, wg, pds, &dc, &dsw), UA_STATUSCODE_GOOD);
    checkPath(dsw, "DataSetWriterId", &dc.dataSetWriterId, u16);
    checkPath(dsw, "Status.State", &disabled, stateType);
    checkMethods(dsw, methods, 0, NULL);

    UA_NodeId rg;
    addReaderGroup(c, UA_STRING("Readers"), &rg);
    checkPath(rg, "Status.State", &disabled, stateType);
    UA_UInt32 rgMethods[] = {UA_NS0ID_READERGROUPTYPE_ADDDATASETREADER,
                             UA_NS0ID_READERGROUPTYPE_REMOVEDATASETREADER};
    checkMethods(rg, methods, 2, rgMethods);

    UA_DataSetReaderConfig rc = {0};
    rc.name = UA_STRING("Reader");
    rc.publisherId = cc.publisherId;
    rc.writerGroupId = 100;
    rc.dataSetWriterId = 5;
    rc.dataSetMetaData = metaData;
    UA_NodeId dsr;
    ck_assert_uint_eq(UA_Server_addDataSetReader(server, rg, &rc, &dsr), UA_STATUSCODE_GOOD);
    checkPath(dsr, "PublisherId", &rc.publisherId.id.uint16, u16);
    checkPath(dsr, "WriterGroupId", &rc.writerGroupId, u16);
    checkPath(dsr, "DataSetWriterId", &rc.dataSetWriterId, u16);
    checkPath(dsr, "DataSetMetaData", &metaData, metaType);
    checkPath(dsr, "Status.State", &disabled, stateType);
    checkMethods(dsr, methods, 0, NULL);

    UA_SubscribedDataSetConfig sc;
    memset(&sc, 0, sizeof(sc));
    sc.name = UA_STRING("Subscribed");
    sc.subscribedDataSetType = UA_PUBSUB_SDS_TARGET;
    UA_DataSetMetaDataType noFields; /* Every field would need a target */
    UA_DataSetMetaDataType_init(&noFields);
    noFields.name = UA_STRING("Subscribed");
    sc.dataSetMetaData = noFields;
    UA_NodeId sds;
    ck_assert_uint_eq(UA_Server_addSubscribedDataSet(server, &sc, &sds), UA_STATUSCODE_GOOD);
    checkPath(sds, "DataSetMetaData", &noFields, metaType);
    UA_Boolean connected = false;
    checkPath(sds, "IsConnected", &connected, &UA_TYPES[UA_TYPES_BOOLEAN]);

    UA_DataSetMetaDataType_clear(&metaData);
    UA_NodeId *ids[] = {&c, &pds, &wg, &dsw, &rg, &dsr, &sds};
    for(size_t i = 0; i < sizeof(ids) / sizeof(ids[0]); i++)
        UA_NodeId_clear(ids[i]);
    UA_Server_delete(server);
} END_TEST

/* A BrowseName has at most 512 characters */
START_TEST(ComponentNameLimit) {
    UA_Byte text[513];
    memset(text, 'a', sizeof(text));
    UA_String name = {(size_t)_i, text};
    UA_StatusCode expected = _i <= 512 ? UA_STATUSCODE_GOOD : UA_STATUSCODE_BADBROWSENAMEINVALID;

    UA_NodeId c, pds, wg, rg, id;
    addPubSubConnection(UA_STRING("Connection"),
                        UA_STRING(UA_PUBSUB_TEST_UDP_MULTICAST_URL_4840), &c);
    addPublishedDataSet(UA_STRING("Published"), &pds);
    addWriterGroup(c, UA_STRING("Writers"), 10, &wg);
    addReaderGroup(c, UA_STRING("Readers"), &rg);

    UA_PubSubConnectionConfig cc;
    ck_assert_uint_eq(UA_Server_getPubSubConnectionConfig(server, c, &cc), UA_STATUSCODE_GOOD);
    UA_String oldName = cc.name;
    cc.name = name;
    ck_assert_uint_eq(UA_Server_addPubSubConnection(server, &cc, &id), expected);
    cc.name = oldName;
    UA_PubSubConnectionConfig_clear(&cc);

    UA_PublishedDataSetConfig pc = {0};
    pc.name = name;
    pc.publishedDataSetType = UA_PUBSUB_DATASET_PUBLISHEDITEMS;
    ck_assert_uint_eq(UA_Server_addPublishedDataSet(server, &pc, &id).addResult, expected);

    UA_WriterGroupConfig wc = {0};
    wc.name = name;
    wc.publishingInterval = 10;
    wc.encodingMimeType = UA_PUBSUB_ENCODING_UADP;
    ck_assert_uint_eq(UA_Server_addWriterGroup(server, c, &wc, &id), expected);

    UA_DataSetWriterConfig dc = {0};
    dc.name = name;
    dc.dataSetWriterId = 1;
    ck_assert_uint_eq(UA_Server_addDataSetWriter(server, wg, pds, &dc, &id), expected);

    UA_ReaderGroupConfig gc = {0};
    gc.name = name;
    ck_assert_uint_eq(UA_Server_addReaderGroup(server, c, &gc, &id), expected);

    UA_DataSetReaderConfig rc = {0};
    rc.name = name;
    rc.writerGroupId = 1;
    rc.dataSetWriterId = 1;
    ck_assert_uint_eq(UA_Server_addDataSetReader(server, rg, &rc, &id), expected);

    UA_SubscribedDataSetConfig sc;
    memset(&sc, 0, sizeof(sc));
    sc.name = name;
    sc.subscribedDataSetType = UA_PUBSUB_SDS_TARGET;
    ck_assert_uint_eq(UA_Server_addSubscribedDataSet(server, &sc, &id), expected);
} END_TEST

int main(void) {
    TCase *tc_add_pubsub_informationmodel = tcase_create("PubSub add single elements and check information model representation");
    tcase_add_checked_fixture(tc_add_pubsub_informationmodel, setup, teardown);
    tcase_add_test(tc_add_pubsub_informationmodel, removeConnectionWithSharedGroup);
    tcase_add_test(tc_add_pubsub_informationmodel, removeWriterGroupReleasesSettings);
    tcase_add_test(tc_add_pubsub_informationmodel, replacePubSubPropertySourceBeforeRemoval);
    tcase_add_test(tc_add_pubsub_informationmodel, freePubSubManagerRemovesOwnedNodes);
    tcase_add_test(tc_add_pubsub_informationmodel, AddSignlePubSubConnectionAndCheckInformationModelRepresentation);
    tcase_add_test(tc_add_pubsub_informationmodel, AddRemoveAddSignlePubSubConnectionAndCheckInformationModelRepresentation);
    tcase_add_test(tc_add_pubsub_informationmodel, AddSinglePublishedDataSetAndCheckInformationModelRepresentation);
    tcase_add_test(tc_add_pubsub_informationmodel, ReadPublishedDataWithIndexRange);
    tcase_add_test(tc_add_pubsub_informationmodel, AddRemoveAddSinglePublishedDataSetAndCheckInformationModelRepresentation);
    tcase_add_test(tc_add_pubsub_informationmodel, AddSingleWriterGroupAndCheckInformationModelRepresentation);
    tcase_add_test(tc_add_pubsub_informationmodel, AddRemoveAddSingleWriterGroupAndCheckInformationModelRepresentation);
    tcase_add_test(tc_add_pubsub_informationmodel, AddSingleDataSetWriterAndCheckInformationModelRepresentation);
    tcase_add_test(tc_add_pubsub_informationmodel, AddRemoveAddSingleDataSetWriterAndCheckInformationModelRepresentation);
    tcase_add_test(tc_add_pubsub_informationmodel, AddSingleReaderGroupAndCheckInformationModelRepresentation);
    tcase_add_test(tc_add_pubsub_informationmodel, AddSingleDataSetReaderAndCheckInformationModelRepresentation);
    tcase_add_test(tc_add_pubsub_informationmodel, AddRemoveAddSingleDataSetReaderAndCheckInformationModelRepresentation);
    tcase_add_test(tc_add_pubsub_informationmodel, AddRemoveAddSingleReaderGroupAndCheckInformationModelRepresentation);

    TCase *tc_add_pubsub_writergroupelements = tcase_create("PubSub WriterGroup check properties");
    tcase_add_checked_fixture(tc_add_pubsub_writergroupelements, setup, teardown);
#ifdef UA_ENABLE_JSON_ENCODING
    tcase_add_loop_test(tc_add_pubsub_writergroupelements, WriterGroupEffectiveSettings, 0, 2);
    tcase_add_loop_test(tc_add_pubsub_writergroupelements, ChangeWriterGroupDuringUpdate, 0, 4);
#else
    tcase_add_test(tc_add_pubsub_writergroupelements, WriterGroupEffectiveSettings);
#endif
#ifdef UA_GENERATED_NAMESPACE_ZERO_FULL
# ifdef UA_ENABLE_JSON_ENCODING
    tcase_add_loop_test(tc_add_pubsub_writergroupelements, WriteWriterGroupMask, 0, 3);
# else
    tcase_add_loop_test(tc_add_pubsub_writergroupelements, WriteWriterGroupMask, 0, 2);
# endif
#endif
    tcase_add_test(tc_add_pubsub_writergroupelements, ReadPublishIntervalAndCompareWithInternalValue);
    tcase_add_test(tc_add_pubsub_writergroupelements, WritePublishIntervalAndCompareWithInternalValue);
    tcase_add_loop_test(tc_add_pubsub_writergroupelements, WriteLivePublishingInterval, 0, 3);
    tcase_add_loop_test(tc_add_pubsub_writergroupelements, EnableInvalidPublishingInterval, 0, 4);

    TCase *tc_add_pubsub_pubsubconnectionelements = tcase_create("PubSub Connection check properties");
    tcase_add_checked_fixture(tc_add_pubsub_pubsubconnectionelements, setup, teardown);
    tcase_add_test(tc_add_pubsub_pubsubconnectionelements, ReadAddressAndCompareWithInternalValue);

    TCase *tc_add_pubsub_dataSetReaderElements = tcase_create("PubSub DataSetReader check properties");
    tcase_add_checked_fixture(tc_add_pubsub_dataSetReaderElements, setup, teardown);
    tcase_add_test(tc_add_pubsub_dataSetReaderElements, ReadWriterGroupIdAndCompareWithInternalValue);
    tcase_add_test(tc_add_pubsub_dataSetReaderElements, ReadDataSetWriterIdAndCompareWithInternalValue);

    TCase *tc_add_pubsub_dataSetWriterElements = tcase_create("PubSub DataSetWriter check properties");
    tcase_add_checked_fixture(tc_add_pubsub_dataSetWriterElements, setup, teardown);
    tcase_add_test(tc_add_pubsub_dataSetWriterElements, ReadDataSetWriterIdWGAndCompareWithInternalValue);

    TCase *tc_nodes = tcase_create("component nodes");
    tcase_add_loop_test(tc_nodes, ComponentNodesExposeConfiguration, 0, 2);

    TCase *tc_names = tcase_create("component names");
    tcase_add_checked_fixture(tc_names, setup, teardown);
    tcase_add_loop_test(tc_names, ComponentNameLimit, 512, 514);

    Suite *s = suite_create("PubSub WriterGroups/DataSetReader/Fields handling and publishing");
    suite_add_tcase(s, tc_add_pubsub_informationmodel);
    suite_add_tcase(s, tc_nodes);
    suite_add_tcase(s, tc_names);
    suite_add_tcase(s, tc_add_pubsub_writergroupelements);
    suite_add_tcase(s, tc_add_pubsub_pubsubconnectionelements);
    suite_add_tcase(s, tc_add_pubsub_dataSetReaderElements);
    suite_add_tcase(s, tc_add_pubsub_dataSetWriterElements);

    SRunner *sr = srunner_create(s);
    srunner_set_fork_status(sr, CK_NOFORK);
    srunner_run_all(sr,CK_NORMAL);
    int number_failed = srunner_ntests_failed(sr);
    srunner_free(sr);
    return (number_failed == 0) ? EXIT_SUCCESS : EXIT_FAILURE;
}
