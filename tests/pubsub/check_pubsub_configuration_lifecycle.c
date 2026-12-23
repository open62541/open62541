/* This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/.
 *
 * Copyright (c) 2020 Siemens AG (Author: Thomas Fischer)
 * Copyright 2025 (c) o6 Automation GmbH (Author: Julius Pfrommer)
 */

#include "pubsub_configuration_fixture.h"
#include "testing_clock.h"

START_TEST(FileConfigurationRollsBackPublishedDataSets) {
    UA_PublishedDataSetDataType published[2];
    memset(published, 0, sizeof(published));
    UA_PublishedDataItemsDataType items = {0};
    published[0].name = UA_STRING("First dataset");
    UA_ExtensionObject_setValueNoDelete(&published[0].dataSetSource, &items,
                                       &UA_TYPES[UA_TYPES_PUBLISHEDDATAITEMSDATATYPE]);
    published[1].name = UA_STRING("Invalid dataset");
    UA_PublishedEventsDataType events = {0};
    UA_ApplicationDescription wrongSource = {0};
    UA_FieldMetaData field = {0};
    UA_PublishedVariableDataType variable = {0};
    UA_PublishedDataItemsDataType invalidItems = {0};
    UA_StatusCode expected = UA_STATUSCODE_BADINTERNALERROR;
    switch(_i) {
    case 0:
        break; /* Missing data source */
    case 1:
        UA_ExtensionObject_setValueNoDelete(&published[1].dataSetSource, &events,
                                           &UA_TYPES[UA_TYPES_PUBLISHEDEVENTSDATATYPE]);
        expected = UA_STATUSCODE_BADNOTIMPLEMENTED;
        break;
    case 2:
        UA_ExtensionObject_setValueNoDelete(&published[1].dataSetSource, &wrongSource,
                                           &UA_TYPES[UA_TYPES_APPLICATIONDESCRIPTION]);
        break;
    case 3:
        published[1] = published[0];
        expected = UA_STATUSCODE_BADBROWSENAMEDUPLICATED;
        break;
    default:
        published[1].dataSetMetaData.fieldsSize = 1;
        published[1].dataSetMetaData.fields = &field;
        UA_ExtensionObject_setValueNoDelete(&published[1].dataSetSource, &invalidItems,
                                           &UA_TYPES[UA_TYPES_PUBLISHEDDATAITEMSDATATYPE]);
        if(_i == 5) {
            variable.publishedVariable = UA_NODEID_NUMERIC(1, 999999);
            variable.attributeId = UA_ATTRIBUTEID_VALUE;
            invalidItems.publishedDataSize = 1;
            invalidItems.publishedData = &variable;
            expected = UA_STATUSCODE_BADNODEIDUNKNOWN;
        }
        break;
    }
    UA_PubSubConfigurationDataType config = {0};
    config.publishedDataSetsSize = 2;
    config.publishedDataSets = published;
    ck_assert_uint_eq(loadFileConfig(&config), expected);
    assertEmptyFileConfig();
} END_TEST

START_TEST(FileConfigurationRollsBackWriterGroups) {
    UA_NetworkAddressUrlDataType address = {
        UA_STRING_NULL, UA_STRING("opc.udp://224.0.0.22:4840/")};
    UA_UInt32 publisherId = 23;
    UA_PubSubConnectionDataType connection;
    initFileConnection(&connection, &address, &publisherId);
    UA_WriterGroupDataType groups[2];
    memset(groups, 0, sizeof(groups));
    UA_UadpWriterGroupMessageDataType message = {0};
    groups[0].name = UA_STRING("First writer group");
    groups[0].publishingInterval = 100;
    UA_ExtensionObject_setValueNoDelete(&groups[0].messageSettings, &message,
                                       &UA_TYPES[UA_TYPES_UADPWRITERGROUPMESSAGEDATATYPE]);
    groups[1] = groups[0];
    groups[1].name = UA_STRING("Invalid writer group");
    groups[1].writerGroupId = 1;
    UA_ApplicationDescription wrongSettings = {0};
    UA_DataSetWriterDataType writer = {0};
    UA_JsonDataSetWriterMessageDataType json = {0};
    UA_StatusCode expected = UA_STATUSCODE_BADINVALIDARGUMENT;
    if(_i == 0) {
        UA_ExtensionObject_init(&groups[1].messageSettings);
    } else if(_i == 1) {
        UA_ExtensionObject_setValueNoDelete(&groups[1].messageSettings, &wrongSettings,
                                           &UA_TYPES[UA_TYPES_APPLICATIONDESCRIPTION]);
    } else {
        writer.name = UA_STRING("Invalid writer");
        writer.keyFrameCount = 1;
        groups[1].dataSetWritersSize = 1;
        groups[1].dataSetWriters = &writer;
        if(_i == 2) {
            writer.dataSetName = UA_STRING("Missing dataset");
            expected = UA_STATUSCODE_BADNOTFOUND;
        } else {
            json.dataSetMessageContentMask = UA_JSONDATASETMESSAGECONTENTMASK_DATASETWRITERID |
                UA_JSONDATASETMESSAGECONTENTMASK_MESSAGETYPE;
            UA_ExtensionObject_setValueNoDelete(&writer.messageSettings, &json,
                &UA_TYPES[UA_TYPES_JSONDATASETWRITERMESSAGEDATATYPE]);
            expected = UA_STATUSCODE_BADCONFIGURATIONERROR;
        }
    }
    connection.writerGroupsSize = 2;
    connection.writerGroups = groups;
    UA_PublishedDataItemsDataType items = {0};
    UA_PublishedDataSetDataType published = {0};
    published.name = UA_STRING("Existing dataset");
    UA_ExtensionObject_setValueNoDelete(&published.dataSetSource, &items,
                                       &UA_TYPES[UA_TYPES_PUBLISHEDDATAITEMSDATATYPE]);
    UA_PubSubConfigurationDataType config = {0};
    config.publishedDataSetsSize = 1;
    config.publishedDataSets = &published;
    config.connectionsSize = 1;
    config.connections = &connection;
    ck_assert_uint_eq(loadFileConfig(&config), expected);
    assertEmptyFileConfig();
} END_TEST

static unsigned removalCalls;

static UA_StatusCode
vetoFileRemoval(UA_Server *s, UA_NodeId id, UA_PubSubComponentType component,
                UA_Boolean removing) {
    if(!removing)
        return UA_STATUSCODE_GOOD;
    removalCalls++;
    return UA_STATUSCODE_BADINVALIDSTATE;
}

/* A rejected second connection must also undo the first. Replacing an
 * existing configuration still requires a normal removal request. */
START_TEST(FileConfigurationRollbackSkipsRemoval) {
    UA_NetworkAddressUrlDataType address = {
        UA_STRING_NULL, UA_STRING("opc.udp://224.0.0.22:4840/")};
    UA_UInt32 publisherId = 23;
    UA_PubSubConnectionDataType connections[2];
    initFileConnection(&connections[0], &address, &publisherId);
    connections[1] = connections[0];
    connections[1].name = UA_STRING("Invalid");
    UA_SubscribedDataSetMirrorDataType mirror = {0};
    UA_DataSetReaderDataType reader = {0};
    reader.name = UA_STRING("Mirror reader");
    UA_ExtensionObject_setValueNoDelete(&reader.subscribedDataSet, &mirror,
                                       &UA_TYPES[UA_TYPES_SUBSCRIBEDDATASETMIRRORDATATYPE]);
    UA_ReaderGroupDataType group = {0};
    group.name = UA_STRING("Group");
    group.dataSetReaders = &reader;
    group.dataSetReadersSize = 1;
    connections[1].readerGroups = &group;
    connections[1].readerGroupsSize = 1;
    UA_PubSubConfigurationDataType config = {0};
    config.connections = connections;
    config.connectionsSize = 2;
    removalCalls = 0;
    server->config.pubSubConfig.componentLifecycleCallback = vetoFileRemoval;
    ck_assert_uint_eq(loadFileConfig(&config), UA_STATUSCODE_BADINVALIDARGUMENT);
    assertEmptyFileConfig();
    ck_assert_uint_eq(removalCalls, 0);
    config.connectionsSize = 1;
    ck_assert_uint_eq(loadFileConfig(&config), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(loadFileConfig(&config), UA_STATUSCODE_BADINVALIDSTATE);
    ck_assert_uint_eq(removalCalls, 1);
    ck_assert_uint_eq(getPSM(server)->connectionsSize, 1);
    server->config.pubSubConfig.componentLifecycleCallback = NULL;
} END_TEST

static UA_NodeId independentDataSet;

static UA_StatusCode
addIndependentDataSet(UA_Server *s, UA_NodeId id, UA_PubSubComponentType type,
                      UA_Boolean removing) {
    if(removing)
        return UA_STATUSCODE_GOOD;
    UA_PublishedDataSetConfig dataSet = {0};
    dataSet.name = UA_STRING("Independent DataSet");
    UA_AddPublishedDataSetResult result =
        UA_Server_addPublishedDataSet(s, &dataSet, &independentDataSet);
    ck_assert_uint_eq(result.addResult, UA_STATUSCODE_GOOD);
    return UA_STATUSCODE_BADUSERACCESSDENIED;
}

/* Replacing a disabled configuration removes it before the new hierarchy
 * is installed. A rejected file owns neither the old configuration nor an
 * independent DataSet added by the application during registration. */
START_TEST(FileRollbackOnlyDiscardsPendingComponents) {
    UA_NetworkAddressUrlDataType address = {
        UA_STRING_NULL, UA_STRING("opc.udp://127.0.0.1:4840/")};
    UA_UInt32 publisher = 23;
    UA_PubSubConnectionDataType connection;
    initFileConnection(&connection, &address, &publisher);
    UA_PubSubConfigurationDataType config = {0};
    config.connections = &connection;
    config.connectionsSize = 1;
    ck_assert_uint_eq(loadFileConfig(&config), UA_STATUSCODE_GOOD);
    UA_PubSubManager *psm = getPSM(server);
    ck_assert_uint_eq(psm->connectionsSize, 1);
    server->config.pubSubConfig.componentLifecycleCallback = addIndependentDataSet;
    ck_assert_uint_eq(loadFileConfig(&config), UA_STATUSCODE_BADUSERACCESSDENIED);
    server->config.pubSubConfig.componentLifecycleCallback = NULL;
    ck_assert_uint_eq(psm->connectionsSize, 0);
    ck_assert_ptr_nonnull(UA_PublishedDataSet_find(psm, independentDataSet));
    ck_assert_uint_eq(UA_Server_removePublishedDataSet(server, independentDataSet),
                      UA_STATUSCODE_GOOD);
    UA_NodeId_clear(&independentDataSet);
    assertEmptyFileConfig();
} END_TEST

static unsigned readerGroupRegistrations;

static UA_StatusCode
countReaderGroups(UA_Server *s, UA_NodeId id, UA_PubSubComponentType component,
                  UA_Boolean removing) {
    if(!removing && component == UA_PUBSUBCOMPONENT_READERGROUP)
        readerGroupRegistrations++;
    return UA_STATUSCODE_GOOD;
}

START_TEST(FileConfigurationConflictingReaderMappings) {
    UA_NetworkAddressUrlDataType address = {
        UA_STRING_NULL, UA_STRING("opc.udp://224.0.0.22:4840/")};
    UA_UInt32 publisher = 23;
    UA_PubSubConnectionDataType connection;
    initFileConnection(&connection, &address, &publisher);
    UA_ReaderGroupDataType group = {0};
    group.name = UA_STRING("Group");
    connection.readerGroups = &group;
    connection.readerGroupsSize = 1;
    UA_DataSetReaderDataType readers[2];
    memset(readers, 0, sizeof(readers));
    UA_TargetVariablesDataType targets = {0};
    UA_ExtensionObject_setValueNoDelete(&readers[0].subscribedDataSet, &targets,
        &UA_TYPES[UA_TYPES_TARGETVARIABLESDATATYPE]);
    readers[1] = readers[0];
    readers[0].name = UA_STRING("First");
    readers[1].name = UA_STRING("Second");
    group.dataSetReaders = readers;
    group.dataSetReadersSize = 2;

    /* Mixed readers in both orders, a contradictory hint, an invalid hint. */
    UA_UadpDataSetReaderMessageDataType uadp = {0};
    UA_JsonDataSetReaderMessageDataType json = {0};
    size_t uadpIndex = (_i == 1) ? 1 : 0;
    UA_ExtensionObject_setValueNoDelete(&readers[uadpIndex].messageSettings, &uadp,
        &UA_TYPES[UA_TYPES_UADPDATASETREADERMESSAGEDATATYPE]);
    UA_KeyValuePair hint = {0};
    UA_UInt16 value = _i == 2 ? UA_PUBSUB_ENCODING_JSON : UA_UINT16_MAX;
    if(_i < 2) {
        UA_ExtensionObject_setValueNoDelete(&readers[1 - uadpIndex].messageSettings, &json,
            &UA_TYPES[UA_TYPES_JSONDATASETREADERMESSAGEDATATYPE]);
    } else {
        hint.key = UA_PUBSUB_READER_ENCODING;
        UA_Variant_setScalar(&hint.value, &value, &UA_TYPES[UA_TYPES_UINT16]);
        group.groupProperties = &hint;
        group.groupPropertiesSize = 1;
    }
    readerGroupRegistrations = 0;
    server->config.pubSubConfig.componentLifecycleCallback = countReaderGroups;
    UA_PubSubConfigurationDataType config = {0};
    config.connections = &connection;
    config.connectionsSize = 1;
    ck_assert_uint_eq(loadFileConfig(&config), UA_STATUSCODE_BADCONFIGURATIONERROR);
    ck_assert_uint_eq(readerGroupRegistrations, 0);
    assertEmptyFileConfig();
} END_TEST

START_TEST(FileConfigurationRollsBackReaders) {
    UA_NetworkAddressUrlDataType address = {
        UA_STRING_NULL, UA_STRING("opc.udp://224.0.0.22:4840/")};
    UA_UInt32 publisherId = 23;
    UA_PubSubConnectionDataType connection;
    initFileConnection(&connection, &address, &publisherId);
    UA_TargetVariablesDataType targets = {0};
    UA_DataSetReaderDataType readers[2];
    memset(readers, 0, sizeof(readers));
    readers[0].name = UA_STRING("First reader");
    UA_ExtensionObject_setValueNoDelete(&readers[0].subscribedDataSet, &targets,
                                       &UA_TYPES[UA_TYPES_TARGETVARIABLESDATATYPE]);
    readers[1].name = UA_STRING("Invalid reader");
    UA_SubscribedDataSetMirrorDataType mirror = {0};
    UA_ApplicationDescription wrongSource = {0};
    UA_Int32 invalidPublisherId = -1;
    UA_StatusCode expected = UA_STATUSCODE_BADINVALIDARGUMENT;
    switch(_i) {
    case 0:
        break; /* Missing subscribed dataset */
    case 1:
        UA_ExtensionObject_setValueNoDelete(&readers[1].subscribedDataSet, &mirror,
                                           &UA_TYPES[UA_TYPES_SUBSCRIBEDDATASETMIRRORDATATYPE]);
        break;
    case 2:
        UA_ExtensionObject_setValueNoDelete(&readers[1].subscribedDataSet, &wrongSource,
                                           &UA_TYPES[UA_TYPES_APPLICATIONDESCRIPTION]);
        expected = UA_STATUSCODE_BADINTERNALERROR;
        break;
    default:
        UA_Variant_setScalar(&readers[1].publisherId, &invalidPublisherId,
                             &UA_TYPES[UA_TYPES_INT32]);
        expected = UA_STATUSCODE_BADINTERNALERROR;
        break;
    }
    UA_ReaderGroupDataType group = {0};
    group.name = UA_STRING("Reader group");
    group.dataSetReadersSize = 2;
    group.dataSetReaders = readers;
    connection.readerGroupsSize = 1;
    connection.readerGroups = &group;
    UA_PubSubConfigurationDataType config = {0};
    config.connectionsSize = 1;
    config.connections = &connection;
    ck_assert_uint_eq(loadFileConfig(&config), expected);
    assertEmptyFileConfig();
} END_TEST

static UA_StatusCode
closeNow(UA_ConnectionManager *cm, uintptr_t connectionId) {
    return TestConnectionManager_inject(cm, connectionId, UA_CONNECTIONSTATE_CLOSING,
                                        NULL, NULL);
}

static UA_PubSubComponentType vetoedType;
static size_t vetoedTypeCount;

static UA_StatusCode
enableAndVetoSecond(UA_Server *s, const UA_NodeId id,
                    const UA_PubSubComponentType type, UA_Boolean removing) {
    if(removing || type != vetoedType || ++vetoedTypeCount < 2)
        return UA_STATUSCODE_GOOD;
    /* Fails, as the configuration is not complete yet */
    ck_assert_uint_eq(UA_Server_enableAllPubSubComponents(s), UA_STATUSCODE_BADINVALIDSTATE);
    UA_PubSubConnection *c = TAILQ_FIRST(&getPSM(s)->connections);
    ck_assert_uint_eq(c->head.state, UA_PUBSUBSTATE_DISABLED);
    return UA_STATUSCODE_BADUSERACCESSDENIED;
}

/* Nothing can be enabled before the complete configuration is approved. So the
 * rollback leaves no timers and channels behind. */
START_TEST(FileConfigurationRollsBackDespiteEnableRequest) {
    testTransport("udp", NULL);
    UA_NetworkAddressUrlDataType address = {
        UA_STRING_NULL, UA_STRING("opc.udp://224.0.0.22:4840/")};
    UA_UInt32 publisherId = 23;
    UA_PubSubConnectionDataType connection;
    initFileConnection(&connection, &address, &publisherId);
    UA_WriterGroupDataType writerGroups[2];
    memset(writerGroups, 0, sizeof(writerGroups));
    UA_UadpWriterGroupMessageDataType message = {0};
    writerGroups[0].name = UA_STRING("First writer group");
    writerGroups[0].publishingInterval = 10;
    UA_ExtensionObject_setValueNoDelete(&writerGroups[0].messageSettings, &message,
                                       &UA_TYPES[UA_TYPES_UADPWRITERGROUPMESSAGEDATATYPE]);
    writerGroups[1] = writerGroups[0];
    writerGroups[1].name = UA_STRING("Second writer group");
    writerGroups[1].writerGroupId = 1;
    UA_ReaderGroupDataType readerGroups[2];
    memset(readerGroups, 0, sizeof(readerGroups));
    readerGroups[0].name = UA_STRING("First reader group");
    readerGroups[1].name = UA_STRING("Second reader group");
    if(_i == 0) {
        vetoedType = UA_PUBSUBCOMPONENT_WRITERGROUP;
        connection.writerGroupsSize = 2;
        connection.writerGroups = writerGroups;
    } else {
        vetoedType = UA_PUBSUBCOMPONENT_READERGROUP;
        connection.readerGroupsSize = 2;
        connection.readerGroups = readerGroups;
    }
    UA_PubSubConfigurationDataType config = {0};
    config.connectionsSize = 1;
    config.connections = &connection;

    vetoedTypeCount = 0;
    UA_ServerConfig *sc = UA_Server_getConfig(server);
    sc->pubSubConfig.componentLifecycleCallback = enableAndVetoSecond;
    ck_assert_uint_eq(loadFileConfig(&config), UA_STATUSCODE_BADUSERACCESSDENIED);
    sc->pubSubConfig.componentLifecycleCallback = NULL;
    ck_assert_uint_eq(vetoedTypeCount, 2);
    assertEmptyFileConfig();
    UA_Server_disableAllPubSubComponents(server);

    for(size_t i = 0; i < 5; i++) {
        UA_fakeSleep(20);
        sc->eventLoop->run(sc->eventLoop, 0);
    }
    ck_assert_ptr_null(getPSM(server)->deleteList);
} END_TEST

/* All connections of a file are registered before the first is activated */
static UA_Boolean disabledAll;

static void
disableOnFirstState(UA_Server *s, UA_NodeId id, UA_PubSubState state, UA_StatusCode reason) {
    if(disabledAll || !UA_PubSubState_isEnabled(state))
        return;
    disabledAll = true;
    UA_Server_disableAllPubSubComponents(s);
}

START_TEST(FileConfigurationStopsDuringActivation) {
    UA_NetworkAddressUrlDataType address = {UA_STRING_NULL, UA_STRING("opc.udp://127.0.0.1:4840/")};
    UA_PubSubConnectionDataType connections[2];
    for(size_t i = 0; i < 2; i++) {
        UA_PubSubConnectionDataType_init(&connections[i]);
        connections[i].name = i == 0 ? UA_STRING("First") : UA_STRING("Second");
        connections[i].enabled = true;
        connections[i].transportProfileUri =
            UA_STRING("http://opcfoundation.org/UA-Profile/Transport/pubsub-udp-uadp");
        UA_UInt16 publisherId = (UA_UInt16)(i + 1);
        ck_assert_uint_eq(UA_Variant_setScalarCopy(&connections[i].publisherId, &publisherId,
                                                   &UA_TYPES[UA_TYPES_UINT16]), UA_STATUSCODE_GOOD);
        UA_ExtensionObject_setValueNoDelete(&connections[i].address, &address,
                                            &UA_TYPES[UA_TYPES_NETWORKADDRESSURLDATATYPE]);
    }
    UA_PubSubConfigurationDataType config = {0};
    config.enabled = true;
    config.connectionsSize = 2;
    config.connections = connections;

    UA_ServerConfig *sc = UA_Server_getConfig(server);
    disabledAll = false;
    sc->pubSubConfig.stateChangeCallback = disableOnFirstState;
    ck_assert_uint_eq(loadFileConfig(&config), UA_STATUSCODE_GOOD);
    sc->pubSubConfig.stateChangeCallback = NULL;
    ck_assert(disabledAll);
    UA_PubSubManager *psm = getPSM(server);
    ck_assert_uint_eq(psm->connectionsSize, 2);
    UA_PubSubConnection *c;
    TAILQ_FOREACH(c, &psm->connections, listEntry)
        ck_assert_uint_eq(c->head.state, UA_PUBSUBSTATE_DISABLED);
    for(size_t i = 0; i < 2; i++)
        UA_Variant_clear(&connections[i].publisherId);
} END_TEST

/* Loading must not leave the manager stopped because a removed connection
 * is still closing its channel. */
START_TEST(FileConfigurationLoadWhileChannelCloses) {
    uintptr_t closing = 0;
    UA_ConnectionManager *cm = testTransport("udp", &closing);
    UA_PubSubManager *psm = getPSM(server);
    ck_assert_uint_eq(loadReader(NULL, true, false), UA_STATUSCODE_GOOD);
    UA_PubSubConnection *c = TAILQ_FIRST(&psm->connections);
    ck_assert_uint_eq(c->recvChannels.size, 1);
    ck_assert_uint_eq(UA_Server_removePubSubConnection(server, c->head.identifier),
                      UA_STATUSCODE_GOOD);
    ck_assert_uint_ne(closing, 0);
    ck_assert_ptr_nonnull(psm->deleteList);

    ck_assert_uint_eq(loadReader(NULL, true, false), UA_STATUSCODE_GOOD);
    c = TAILQ_FIRST(&psm->connections);
    ck_assert_uint_eq(psm->drv.state, UA_LIFECYCLESTATE_STARTED);
    ck_assert_ptr_nonnull(psm->deleteList);

    /* The late callback only completes the removed connection. */
    ck_assert_uint_eq(TestConnectionManager_inject(cm, closing, UA_CONNECTIONSTATE_CLOSING,
                                                   NULL, NULL), UA_STATUSCODE_GOOD);
    closing = 0;
    ck_assert_uint_eq(psm->drv.state, UA_LIFECYCLESTATE_STARTED);
    ck_assert_uint_eq(c->head.state, UA_PUBSUBSTATE_OPERATIONAL);
    ck_assert_uint_eq(c->recvChannels.size, 1);

    /* The test transport also opens a send channel to validate the address.
     * Close both without deferring the callbacks. */
    cm->closeConnection = closeNow;
    UA_Server_disableAllPubSubComponents(server);
    ck_assert_uint_eq(c->recvChannels.size, 0);
} END_TEST

/* A running manager without connections accepts a replacement. A failure
 * during registration or activation must leave it ready for native adds. */
START_TEST(FileConfigurationRestoresRunningManager) {
    UA_PubSubManager *psm = getPSM(server);
    ck_assert_uint_eq(psm->drv.state, UA_LIFECYCLESTATE_STARTED);
    countUdpOpenRequests();
    if(_i == 0) {
        UA_PubSubConnectionDataType invalid = {0};
        UA_PubSubConfigurationDataType config = {0};
        config.connections = &invalid;
        config.connectionsSize = 1;
        ck_assert_uint_eq(loadFileConfig(&config), UA_STATUSCODE_BADINTERNALERROR);
    } else {
        ck_assert_uint_eq(loadReader(NULL, true, 1), UA_STATUSCODE_GOOD);
        ck_assert_uint_eq(psm->connectionsSize, 1);
    }
    if(_i == 0)
        assertEmptyFileConfig();

    UA_NetworkAddressUrlDataType address = {
        UA_STRING_NULL, UA_STRING("opc.udp://127.0.0.1:4840/")};
    UA_PubSubConnectionConfig connection = {0};
    connection.name = UA_STRING("Independent connection");
    connection.enabled = true;
    connection.transportProfileUri = UA_STRING(
        "http://opcfoundation.org/UA-Profile/Transport/pubsub-udp-uadp");
    UA_Variant_setScalar(&connection.address, &address,
                         &UA_TYPES[UA_TYPES_NETWORKADDRESSURLDATATYPE]);
    ck_assert_uint_eq(UA_Server_addPubSubConnection(server, &connection, NULL),
                      UA_STATUSCODE_GOOD);
    UA_PubSubConnection *c = TAILQ_FIRST(&psm->connections);
    ck_assert_ptr_nonnull(c);
    ck_assert_uint_eq(c->head.state, UA_PUBSUBSTATE_OPERATIONAL);
    ck_assert_uint_eq(UA_PubSubManager_getPubSubState(psm), UA_PUBSUBSTATE_OPERATIONAL);
    ck_assert(psm->enabled);
} END_TEST

START_TEST(FileConfigurationKeepsActiveConfiguration) {
    UA_NetworkAddressUrlDataType address = {
        UA_STRING_NULL, UA_STRING("opc.udp://224.0.0.22:4840/")};
    UA_UInt32 publisherId = 23;
    UA_PubSubConnectionDataType connection;
    initFileConnection(&connection, &address, &publisherId);
    UA_PubSubConfigurationDataType config = {0};
    config.enabled = true;
    config.connectionsSize = 1;
    config.connections = &connection;
    ck_assert_uint_eq(loadFileConfig(&config), UA_STATUSCODE_GOOD);
    UA_PubSubManager *psm = getPSM(server);
    ck_assert_uint_eq(psm->drv.state, UA_LIFECYCLESTATE_STARTED);
    UA_PubSubConnection *original = TAILQ_FIRST(&psm->connections);
    ck_assert_ptr_nonnull(original);

    UA_ByteString saved = UA_BYTESTRING_NULL;
    ck_assert_uint_eq(UA_Server_writePubSubConfigurationToByteString(server, &saved),
                      UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(UA_Server_loadPubSubConfigFromByteString(server, saved),
                      UA_STATUSCODE_BADINVALIDSTATE);
    ck_assert_uint_eq(psm->connectionsSize, 1);
    ck_assert_ptr_eq(TAILQ_FIRST(&psm->connections), original);
    ck_assert_uint_eq(original->config.publisherId.idType, UA_PUBLISHERIDTYPE_UINT32);
    ck_assert_uint_eq(original->config.publisherId.id.uint32, publisherId);
    ck_assert_uint_eq(psm->drv.state, UA_LIFECYCLESTATE_STARTED);

    UA_Server_disableAllPubSubComponents(server);
    ck_assert_uint_eq(psm->drv.state, UA_LIFECYCLESTATE_STOPPED);
    ck_assert_uint_eq(UA_Server_loadPubSubConfigFromByteString(server, saved),
                      UA_STATUSCODE_GOOD);
    UA_ByteString_clear(&saved);
    ck_assert_uint_eq(psm->connectionsSize, 1);
    ck_assert_uint_eq(psm->drv.state, UA_LIFECYCLESTATE_STARTED);
    UA_Server_disableAllPubSubComponents(server);
} END_TEST

#ifdef UA_ENABLE_PUBSUB_INFORMATIONMODEL
static UA_NodeId
configurationMethod(const char *name) {
    UA_QualifiedName browseName = UA_QUALIFIEDNAME(1, (char *)(uintptr_t)name);
    UA_BrowsePathResult result = UA_Server_browseSimplifiedBrowsePath(server,
        UA_NODEID_NUMERIC(0, UA_NS0ID_PUBLISHSUBSCRIBE), 1, &browseName);
    ck_assert_uint_eq(result.statusCode, UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(result.targetsSize, 1);
    UA_NodeId method = UA_NODEID_NULL;
    ck_assert_uint_eq(UA_NodeId_copy(&result.targets[0].targetId.nodeId, &method),
                      UA_STATUSCODE_GOOD);
    UA_BrowsePathResult_clear(&result);
    return method;
}

static void
createMethodConfiguration(UA_Boolean enabled) {
    UA_NetworkAddressUrlDataType address = {
        UA_STRING_NULL, UA_STRING("opc.udp://224.0.0.22:4840/")};
    UA_UInt32 publisherId = 73;
    UA_PubSubConnectionDataType connection;
    initFileConnection(&connection, &address, &publisherId);
    UA_PublishedDataItemsDataType items = {0};
    UA_PublishedDataSetDataType dataSet = {0};
    dataSet.name = UA_STRING("Method dataset");
    UA_ExtensionObject_setValueNoDelete(&dataSet.dataSetSource, &items,
                                       &UA_TYPES[UA_TYPES_PUBLISHEDDATAITEMSDATATYPE]);
    UA_PubSubConfigurationDataType config = {0};
    config.enabled = enabled;
    config.connectionsSize = 1;
    config.connections = &connection;
    config.publishedDataSetsSize = 1;
    config.publishedDataSets = &dataSet;
    ck_assert_uint_eq(loadFileConfig(&config), UA_STATUSCODE_GOOD);
}

START_TEST(ConfigurationDeleteMethodClearsAndPermitsReload) {
    UA_Boolean populated = (_i == 1 || _i == 2);
    UA_Boolean enabled = (_i >= 2);
    if(populated)
        createMethodConfiguration(enabled);
    else if(!enabled)
        UA_Server_disableAllPubSubComponents(server);
    UA_PubSubManager *psm = getPSM(server);
    UA_NodeId remove = configurationMethod("Delete PubSub config");
    UA_NodeId load = configurationMethod("PubSub configuration");
    UA_ByteString saved = UA_BYTESTRING_NULL;
    ck_assert_uint_eq(UA_Server_writePubSubConfigurationToByteString(server, &saved),
                      UA_STATUSCODE_GOOD);
    UA_NodeId connectionId = UA_NODEID_NULL;
    UA_NodeId dataSetId = UA_NODEID_NULL;
    if(populated) {
        ck_assert_uint_eq(UA_NodeId_copy(&TAILQ_FIRST(&psm->connections)->head.identifier,
                                        &connectionId), UA_STATUSCODE_GOOD);
        ck_assert_uint_eq(UA_NodeId_copy(&TAILQ_FIRST(&psm->publishedDataSets)->head.identifier,
                                        &dataSetId), UA_STATUSCODE_GOOD);
    }
    /* Two accepted deletes must remain safe while their callbacks are queued. */
    ck_assert_uint_eq(callConfigurationMethod(remove, NULL), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(callConfigurationMethod(remove, NULL), UA_STATUSCODE_GOOD);
    if(populated) {
        ck_assert_uint_eq(psm->connectionsSize, 1);
        ck_assert_uint_eq(psm->publishedDataSetsSize, 1);
    }
    UA_EventLoop *el = UA_Server_getConfig(server)->eventLoop;
    ck_assert_uint_eq(el->run(el, 0), UA_STATUSCODE_GOOD);
    assertEmptyFileConfig();
    ck_assert_uint_eq(psm->drv.state, UA_LIFECYCLESTATE_STOPPED);
    if(populated) {
        UA_NodeClass nodeClass;
        ck_assert_uint_eq(UA_Server_readNodeClass(server, connectionId, &nodeClass),
                          UA_STATUSCODE_BADNODEIDUNKNOWN);
        ck_assert_uint_eq(UA_Server_readNodeClass(server, dataSetId, &nodeClass),
                          UA_STATUSCODE_BADNODEIDUNKNOWN);
    }

    /* The configuration methods survive deletion and can restore the saved file. */
    ck_assert_uint_eq(callConfigurationMethod(load, &saved), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(psm->connectionsSize, populated ? 1 : 0);
    ck_assert_uint_eq(psm->publishedDataSetsSize, populated ? 1 : 0);
    if(populated) {
        UA_PubSubConnection *connection = TAILQ_FIRST(&psm->connections);
        ck_assert_uint_eq(connection->config.publisherId.idType, UA_PUBLISHERIDTYPE_UINT32);
        ck_assert_uint_eq(connection->config.publisherId.id.uint32, 73);
        UA_String expected = UA_STRING("Method dataset");
        ck_assert(UA_String_equal(&TAILQ_FIRST(&psm->publishedDataSets)->config.name, &expected));
    }
    ck_assert_uint_eq(psm->drv.state,
                      enabled ? UA_LIFECYCLESTATE_STARTED : UA_LIFECYCLESTATE_STOPPED);
    UA_Server_disableAllPubSubComponents(server);
    UA_ByteString_clear(&saved);
    UA_NodeId_clear(&connectionId);
    UA_NodeId_clear(&dataSetId);
    UA_NodeId_clear(&remove);
    UA_NodeId_clear(&load);
} END_TEST

START_TEST(ConfigurationLoadMethodRejectsMalformedFileWithoutMutation) {
    createMethodConfiguration(false);
    UA_PubSubManager *psm = getPSM(server);
    UA_PubSubConnection *connection = TAILQ_FIRST(&psm->connections);
    UA_PublishedDataSet *dataSet = TAILQ_FIRST(&psm->publishedDataSets);
    UA_NodeId load = configurationMethod("PubSub configuration");
    UA_ByteString malformed = UA_BYTESTRING("invalid binary configuration");
    ck_assert_uint_eq(callConfigurationMethod(load, &malformed), UA_STATUSCODE_BADINTERNALERROR);
    ck_assert_uint_eq(psm->connectionsSize, 1);
    ck_assert_uint_eq(psm->publishedDataSetsSize, 1);
    ck_assert_ptr_eq(TAILQ_FIRST(&psm->connections), connection);
    ck_assert_ptr_eq(TAILQ_FIRST(&psm->publishedDataSets), dataSet);
    ck_assert_uint_eq(psm->drv.state, UA_LIFECYCLESTATE_STOPPED);
    UA_NodeId_clear(&load);
} END_TEST
#endif

int main(void) {
    Suite *s = suite_create("PubSub configuration lifecycle");
    TCase *running = tcase_create("Running manager");
    tcase_add_checked_fixture(running, setup, teardown);
    tcase_add_loop_test(running, FileConfigurationRestoresRunningManager, 0, 2);
    suite_add_tcase(s, running);

    TCase *tc_validation = tcase_create("Rollback");
    tcase_add_checked_fixture(tc_validation, setupFileValidation, teardown);
    tcase_add_loop_test(tc_validation, FileConfigurationRollsBackPublishedDataSets, 0, 6);
    tcase_add_loop_test(tc_validation, FileConfigurationRollsBackWriterGroups, 0, 4);
    tcase_add_loop_test(tc_validation, FileConfigurationConflictingReaderMappings, 0, 4);
    tcase_add_test(tc_validation, FileConfigurationRollbackSkipsRemoval);
    tcase_add_test(tc_validation, FileRollbackOnlyDiscardsPendingComponents);
    tcase_add_loop_test(tc_validation, FileConfigurationRollsBackReaders, 0, 4);
    tcase_add_loop_test(tc_validation, FileConfigurationRollsBackDespiteEnableRequest, 0, 2);
    tcase_add_test(tc_validation, FileConfigurationStopsDuringActivation);
    tcase_add_test(tc_validation, FileConfigurationLoadWhileChannelCloses);
    tcase_add_test(tc_validation, FileConfigurationKeepsActiveConfiguration);
    suite_add_tcase(s, tc_validation);

#ifdef UA_ENABLE_PUBSUB_INFORMATIONMODEL
    TCase *tc_methods = tcase_create("Configuration methods");
    tcase_add_checked_fixture(tc_methods, setupFileValidation, teardown);
    tcase_add_loop_test(tc_methods, ConfigurationDeleteMethodClearsAndPermitsReload, 0, 4);
    tcase_add_test(tc_methods, ConfigurationLoadMethodRejectsMalformedFileWithoutMutation);
    suite_add_tcase(s, tc_methods);
#endif

    SRunner *sr = srunner_create(s);
    srunner_set_fork_status(sr, CK_NOFORK);
    srunner_run_all(sr, CK_NORMAL);
    int number_failed = srunner_ntests_failed(sr);
    srunner_free(sr);
    return (number_failed == 0) ? EXIT_SUCCESS : EXIT_FAILURE;
}
