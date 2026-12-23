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
    UA_LifecycleState state = psm->drv.state;
    /* Removal is complete on return. A repeated request is harmless. */
    ck_assert_uint_eq(callConfigurationMethod(remove, NULL), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(callConfigurationMethod(remove, NULL), UA_STATUSCODE_GOOD);
    assertEmptyFileConfig();
    /* Only the components are removed, not the global setting */
    ck_assert_uint_eq(psm->enabled, enabled);
    ck_assert_uint_eq(psm->drv.state, state);
    if(populated) {
        UA_NodeClass nodeClass;
        ck_assert_uint_eq(UA_Server_readNodeClass(server, connectionId, &nodeClass),
                          UA_STATUSCODE_BADNODEIDUNKNOWN);
        ck_assert_uint_eq(UA_Server_readNodeClass(server, dataSetId, &nodeClass),
                          UA_STATUSCODE_BADNODEIDUNKNOWN);
    }

    /* Reload immediately, before the next EventLoop iteration. */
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
    UA_EventLoop *el = server->config.eventLoop;
    ck_assert_uint_eq(el->run(el, 0), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(psm->connectionsSize, populated ? 1 : 0);
    UA_ByteString_clear(&saved);
    UA_NodeId_clear(&connectionId);
    UA_NodeId_clear(&dataSetId);
    UA_NodeId_clear(&remove);
    UA_NodeId_clear(&load);
} END_TEST

/* Exercise the mutation guards from a real callback, while the
 * configuration is still registered in the initiating session. */
static void (*duringDelete)(UA_PubSubManager*);
static int deleteCase;

static UA_StatusCode
checkRecursiveEdit(UA_Server *s, UA_NodeId id, UA_PubSubComponentType type,
                   UA_Boolean removing) {
    if(removing && type == UA_PUBSUBCOMPONENT_CONNECTION && duringDelete) {
        void (*check)(UA_PubSubManager*) = duringDelete;
        duringDelete = NULL; /* The check can remove other connections */
        check(getPSM(s));
    }
    return UA_STATUSCODE_GOOD;
}

static void
deleteWithCheck(void (*check)(UA_PubSubManager*), int index) {
    duringDelete = check;
    deleteCase = index;
    server->config.pubSubConfig.componentLifecycleCallback = checkRecursiveEdit;
    ck_assert_uint_eq(callConfigurationMethod(getPSM(server)->deleteConfigMethod, NULL),
                      UA_STATUSCODE_GOOD);
    server->config.pubSubConfig.componentLifecycleCallback = NULL;
    ck_assert(duringDelete == NULL);
    assertEmptyFileConfig();
}

static void
checkBlockedEnable(UA_PubSubManager *psm) {
    UA_StatusCode res = (deleteCase == 0) ?
        callConfigurationMethod(UA_NS0ID(PUBSUBSTATUSTYPE_ENABLE), NULL) :
        UA_Server_enableAllPubSubComponents(server);
    /* PubSub is still enabled. The Enable method rejects this, the repeated
     * native request does not. Neither prevents the removal. */
    ck_assert_uint_eq(res, deleteCase == 0 ? UA_STATUSCODE_BADINVALIDSTATE : UA_STATUSCODE_GOOD);

    UA_ByteString saved = UA_BYTESTRING_NULL;
    ck_assert_uint_eq(UA_Server_writePubSubConfigurationToByteString(server, &saved),
                      UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(callConfigurationMethod(psm->loadConfigMethod, &saved),
                      UA_STATUSCODE_BADINVALIDSTATE);
    ck_assert_uint_eq(UA_Server_loadPubSubConfigFromByteString(server, saved),
                      UA_STATUSCODE_BADINVALIDSTATE);
    UA_ByteString_clear(&saved);
}

START_TEST(ConfigurationDeleteBlocksEnable) {
    createMethodConfiguration(true);
    deleteWithCheck(checkBlockedEnable, _i);
    assertRootState(UA_PUBSUBSTATE_OPERATIONAL);
} END_TEST

static void
checkBlockedComponentChanges(UA_PubSubManager *psm) {
    UA_PubSubConnection *c = TAILQ_FIRST(&psm->connections);
    UA_NodeId id = c->head.identifier;
    UA_WriterGroupConfig wg = {0};
    wg.name = UA_STRING("Writers");
    wg.publishingInterval = 100;
    UA_ReaderGroupConfig rg = {0};
    rg.name = UA_STRING("Readers");
    UA_DataSetWriterConfig writer = {0};
    writer.name = UA_STRING("Writer");
    writer.keyFrameCount = 1;
    UA_DataSetReaderConfig reader = {0};
    reader.name = UA_STRING("Reader");
    UA_WriterGroup *writers = LIST_FIRST(&c->writerGroups);
    UA_ReaderGroup *readers = LIST_FIRST(&c->readerGroups);
    UA_NodeId w = writers->head.identifier, r = readers->head.identifier;
    UA_NodeId writerId = LIST_FIRST(&writers->writers)->head.identifier;
    UA_NodeId readerId = LIST_FIRST(&readers->readers)->head.identifier;

    /* Components that are being removed can be read, but not changed */
    UA_PubSubConnectionConfig config;
    ck_assert_uint_eq(UA_Server_getPubSubConnectionConfig(server, id, &config),
                      UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(UA_Server_removePubSubConnection(server, id), UA_STATUSCODE_BADINVALIDSTATE);
    ck_assert_uint_eq(UA_Server_disablePubSubConnection(server, id), UA_STATUSCODE_GOOD);
    UA_StatusCode denied = UA_STATUSCODE_BADINVALIDSTATE;
    /* Even in-place updates to a disabled component must wait for removal. */
    ck_assert_uint_eq(UA_Server_updatePubSubConnectionConfig(server, id, &config), denied);
    ck_assert_uint_eq(UA_Server_updateWriterGroupConfig(server, w, &wg), denied);
    ck_assert_uint_eq(UA_Server_updateReaderGroupConfig(server, r, &rg), denied);
    ck_assert_uint_eq(UA_Server_updateDataSetWriterConfig(server, writerId, &writer), denied);
    ck_assert_uint_eq(UA_Server_updateDataSetReaderConfig(server, readerId, &reader), denied);
    ck_assert_uint_eq(UA_Server_setDataSetReaderTargetVariables(server, readerId, 0, NULL),
                      denied);
    if(deleteCase == 0) {
        ck_assert_uint_eq(UA_Server_enablePubSubConnection(server, id), denied);
        ck_assert_uint_eq(UA_Server_enableWriterGroup(server, w), denied);
        ck_assert_uint_eq(UA_Server_enableReaderGroup(server, r), denied);
        ck_assert_uint_eq(UA_Server_enableDataSetWriter(server, writerId), denied);
        ck_assert_uint_eq(UA_Server_enableDataSetReader(server, readerId), denied);
    } else {
        UA_NodeId added;
        ck_assert_uint_eq(UA_Server_addPubSubConnection(server, &config, &added),
                          UA_STATUSCODE_GOOD);
        ck_assert_uint_eq(UA_Server_removePubSubConnection(server, added), UA_STATUSCODE_GOOD);
        ck_assert_uint_eq(UA_Server_addWriterGroup(server, id, &wg, NULL), denied);
        ck_assert_uint_eq(UA_Server_addReaderGroup(server, id, &rg, NULL), denied);
        ck_assert_uint_eq(UA_Server_addDataSetWriter(server, w, UA_NODEID_NULL, &writer, NULL),
                          denied);
        ck_assert_uint_eq(UA_Server_addDataSetReader(server, r, &reader, NULL), denied);
    }
    ck_assert_uint_eq(psm->connectionsSize, 1);
    UA_PubSubConnectionConfig_clear(&config);
}

START_TEST(ConfigurationDeleteBlocksComponentChanges) {
    createMethodConfiguration(false);
    UA_PubSubManager *psm = getPSM(server);
    UA_PubSubConnection *c = TAILQ_FIRST(&psm->connections);
    UA_NodeId id = c->head.identifier;
    UA_WriterGroupConfig wg = {0};
    wg.name = UA_STRING("Writers");
    wg.publishingInterval = 100;
    UA_ReaderGroupConfig rg = {0};
    rg.name = UA_STRING("Readers");
    UA_DataSetWriterConfig writer = {0};
    writer.name = UA_STRING("Writer");
    writer.keyFrameCount = 1;
    UA_DataSetReaderConfig reader = {0};
    reader.name = UA_STRING("Reader");
    UA_NodeId w, r, writerId, readerId;
    ck_assert_uint_eq(UA_Server_addWriterGroup(server, id, &wg, &w), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(UA_Server_addReaderGroup(server, id, &rg, &r), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(UA_Server_addDataSetWriter(server, w, UA_NODEID_NULL, &writer, &writerId),
                      UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(UA_Server_addDataSetReader(server, r, &reader, &readerId),
                      UA_STATUSCODE_GOOD);
    UA_PubSubConnectionConfig config;
    ck_assert_uint_eq(UA_Server_getPubSubConnectionConfig(server, id, &config),
                      UA_STATUSCODE_GOOD);
    deleteWithCheck(checkBlockedComponentChanges, _i);
    ck_assert_uint_eq(UA_Server_addPubSubConnection(server, &config, NULL), UA_STATUSCODE_GOOD);
    UA_PubSubConnectionConfig_clear(&config);
} END_TEST

static void
checkDataSets(UA_PubSubManager *psm) {
    UA_PublishedDataSet *pds = TAILQ_FIRST(&psm->publishedDataSets);

    UA_PublishedDataSetConfig published = {0};
    published.name = UA_STRING("New dataset");
    UA_SubscribedDataSetConfig subscribed = {0};
    subscribed.name = UA_STRING("New standalone dataset");
    UA_DataSetFieldConfig field;
    memset(&field, 0, sizeof(field));
    field.field.variable.publishParameters.publishedVariable = UA_NS0ID(SERVER_SERVERSTATUS);
    field.field.variable.publishParameters.attributeId = UA_ATTRIBUTEID_VALUE;
    UA_NodeId added;
    ck_assert_uint_eq(UA_Server_addPublishedDataSet(server, &published, &added).addResult,
                      UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(UA_Server_removePublishedDataSet(server, added), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(UA_Server_addSubscribedDataSet(server, &subscribed, &added),
                      UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(UA_Server_removeSubscribedDataSet(server, added), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(UA_Server_addDataSetField(server, pds->head.identifier, &field, NULL).result,
                      UA_STATUSCODE_BADINVALIDSTATE);
}

START_TEST(ConfigurationDeleteWithDataSetChanges) {
    createMethodConfiguration(false);
    deleteWithCheck(checkDataSets, _i);
} END_TEST

static UA_StatusCode
addDataSetDuringRemoval(UA_Server *s, UA_NodeId id, UA_PubSubComponentType type,
                        UA_Boolean removing) {
    if(!removing || type != UA_PUBSUBCOMPONENT_CONNECTION)
        return UA_STATUSCODE_GOOD;
    UA_PublishedDataSetConfig config = {0};
    config.name = UA_STRING("Late dataset");
    return UA_Server_addPublishedDataSet(s, &config, NULL).addResult;
}

/* The removal has not been approved for components that are added meanwhile */
START_TEST(ConfigurationDeleteKeepsAddedComponents) {
    createMethodConfiguration(false);
    UA_PubSubManager *psm = getPSM(server);
    server->config.pubSubConfig.componentLifecycleCallback = addDataSetDuringRemoval;
    ck_assert_uint_eq(callConfigurationMethod(psm->deleteConfigMethod, NULL),
                      UA_STATUSCODE_BADINVALIDSTATE);
    server->config.pubSubConfig.componentLifecycleCallback = NULL;
    ck_assert(TAILQ_EMPTY(&psm->connections));
    UA_PublishedDataSet *added = TAILQ_FIRST(&psm->publishedDataSets);
    UA_String name = UA_STRING("Late dataset");
    ck_assert_ptr_nonnull(added);
    ck_assert(UA_String_equal(&added->config.name, &name));
    ck_assert_ptr_null(TAILQ_NEXT(added, listEntry));
    ck_assert_uint_eq(callConfigurationMethod(psm->deleteConfigMethod, NULL),
                      UA_STATUSCODE_GOOD);
    assertEmptyFileConfig();
} END_TEST

static void
callDuringDelete(UA_NodeId object, UA_NodeId method, size_t inputSize, UA_Variant *input,
                 UA_StatusCode expected) {
    UA_CallMethodRequest request = {0};
    request.objectId = object;
    request.methodId = method;
    request.inputArgumentsSize = inputSize;
    request.inputArguments = input;
    UA_CallMethodResult result = UA_Server_call(server, &request);
    ck_assert_uint_eq(result.statusCode, expected);
    UA_CallMethodResult_clear(&result);
}

static void
checkMethods(UA_PubSubManager *psm) {
    UA_PubSubConnection *c = TAILQ_FIRST(&psm->connections);

    UA_QualifiedName status = UA_QUALIFIEDNAME(0, "Status");
    UA_BrowsePathResult path =
        UA_Server_browseSimplifiedBrowsePath(server, c->head.identifier, 1, &status);
    ck_assert_uint_eq(path.targetsSize, 1);
    callDuringDelete(path.targets[0].targetId.nodeId, UA_NS0ID(PUBSUBSTATUSTYPE_ENABLE), 0, NULL,
                     UA_STATUSCODE_BADINVALIDSTATE);
    UA_BrowsePathResult_clear(&path);

    UA_Variant input[3];
    UA_UInt32 publisher = 42;
    UA_NetworkAddressUrlDataType address = {
        UA_STRING_NULL, UA_STRING("opc.udp://127.0.0.1:4840/")};
    UA_PubSubConnectionDataType connection;
    initFileConnection(&connection, &address, &publisher);
    UA_Variant_setScalar(input, &connection, &UA_TYPES[UA_TYPES_PUBSUBCONNECTIONDATATYPE]);
    callDuringDelete(UA_NS0ID(PUBLISHSUBSCRIBE), UA_NS0ID(PUBLISHSUBSCRIBE_ADDCONNECTION), 1, input,
                     UA_STATUSCODE_GOOD);
    UA_PubSubConnection *added = TAILQ_FIRST(&psm->connections);
    if(added == c)
        added = TAILQ_NEXT(c, listEntry);
    ck_assert_ptr_nonnull(added);
    ck_assert_uint_eq(UA_Server_removePubSubConnection(server, added->head.identifier),
                      UA_STATUSCODE_GOOD);

    UA_String folder = UA_STRING("New folder");
    UA_Variant_setScalar(input, &folder, &UA_TYPES[UA_TYPES_STRING]);
    callDuringDelete(UA_NS0ID(PUBLISHSUBSCRIBE_PUBLISHEDDATASETS),
                     UA_NS0ID(DATASETFOLDERTYPE_ADDDATASETFOLDER), 1, input, UA_STATUSCODE_GOOD);

    UA_UInt16 count = 1;
    UA_Variant_setScalar(input, &connection.transportProfileUri, &UA_TYPES[UA_TYPES_STRING]);
    UA_Variant_setScalar(&input[1], &count, &UA_TYPES[UA_TYPES_UINT16]);
    UA_Variant_setScalar(&input[2], &count, &UA_TYPES[UA_TYPES_UINT16]);
    callDuringDelete(UA_NS0ID(PUBLISHSUBSCRIBE_PUBSUBCONFIGURATION),
                     UA_NS0ID(PUBLISHSUBSCRIBE_PUBSUBCONFIGURATION_RESERVEIDS), 3, input,
                     UA_STATUSCODE_GOOD);
    ck_assert_ptr_nonnull(psm->reserveIds.root);
}

START_TEST(ConfigurationDeleteWithMethodCalls) {
    createMethodConfiguration(false);
    deleteWithCheck(checkMethods, _i);
    ck_assert_ptr_null(getPSM(server)->reserveIds.root);
} END_TEST

/* Neither a direct removal nor a template replacement may change fields
 * or their configuration version from inside a removal callback. */
static void
checkBlockedFieldRemoval(UA_PubSubManager *psm) {
    UA_PublishedDataSet *pds = TAILQ_FIRST(&psm->publishedDataSets);
    UA_NodeId field = TAILQ_FIRST(&pds->fields)->identifier;
    UA_ConfigurationVersionDataType version = pds->dataSetMetaData.configurationVersion;
    if(deleteCase == 0) {
        ck_assert_uint_eq(UA_Server_removeDataSetField(server, field).result,
                          UA_STATUSCODE_BADINVALIDSTATE);
    } else if(deleteCase == 1) {
        UA_UInt32 index = 0;
        UA_Variant input[2];
        UA_Variant_setScalar(&input[0], &version, &UA_TYPES[UA_TYPES_CONFIGURATIONVERSIONDATATYPE]);
        UA_Variant_setArray(&input[1], &index, 1, &UA_TYPES[UA_TYPES_UINT32]);
        callDuringDelete(pds->head.identifier, UA_NS0ID(PUBLISHEDDATAITEMSTYPE_REMOVEVARIABLES),
                         2, input, UA_STATUSCODE_BADINVALIDSTATE);
    } else {
        UA_PublishedDataSetConfig replacement = {0};
        replacement.name = pds->config.name;
        replacement.publishedDataSetType = UA_PUBSUB_DATASET_PUBLISHEDITEMS_TEMPLATE;
        ck_assert_uint_eq(UA_Server_updatePublishedDataSetConfig(server, pds->head.identifier,
                                                                &replacement),
                          UA_STATUSCODE_BADINVALIDSTATE);
    }
    ck_assert_uint_eq(pds->dataSetMetaData.fieldsSize, 1);
    ck_assert_ptr_nonnull(UA_DataSetField_find(psm, field));
    ck_assert(UA_ConfigurationVersionDataType_equal(&version,
                                                    &pds->dataSetMetaData.configurationVersion));
}

START_TEST(ConfigurationDeleteBlocksFieldRemoval) {
    createMethodConfiguration(false);
    UA_PublishedDataSet *pds = TAILQ_FIRST(&getPSM(server)->publishedDataSets);
    UA_DataSetFieldConfig field;
    memset(&field, 0, sizeof(field));
    field.field.variable.fieldNameAlias = UA_STRING("Current time");
    field.field.variable.publishParameters.publishedVariable =
        UA_NS0ID(SERVER_SERVERSTATUS_CURRENTTIME);
    field.field.variable.publishParameters.attributeId = UA_ATTRIBUTEID_VALUE;
    ck_assert_uint_eq(UA_Server_addDataSetField(server, pds->head.identifier, &field, NULL).result,
                      UA_STATUSCODE_GOOD);
    deleteWithCheck(checkBlockedFieldRemoval, _i);
} END_TEST

static UA_NodeId folderId;

static void
removeFolder(UA_PubSubManager *psm) {
    UA_Variant input;
    UA_Variant_setScalar(&input, &folderId, &UA_TYPES[UA_TYPES_NODEID]);
    callDuringDelete(UA_NS0ID(PUBLISHSUBSCRIBE_PUBLISHEDDATASETS),
                     UA_NS0ID(DATASETFOLDERTYPE_REMOVEDATASETFOLDER), 1, &input,
                     UA_STATUSCODE_GOOD);
    UA_NodeClass cls;
    ck_assert_uint_eq(UA_Server_readNodeClass(server, folderId, &cls),
                      UA_STATUSCODE_BADNODEIDUNKNOWN);
}

START_TEST(ConfigurationDeleteWithFolderRemoval) {
    createMethodConfiguration(false);
    UA_CallMethodRequest request = {0};
    request.objectId = UA_NS0ID(PUBLISHSUBSCRIBE_PUBLISHEDDATASETS);
    request.methodId = UA_NS0ID(DATASETFOLDERTYPE_ADDDATASETFOLDER);
    UA_String name = UA_STRING("Folder");
    UA_Variant input;
    UA_Variant_setScalar(&input, &name, &UA_TYPES[UA_TYPES_STRING]);
    request.inputArgumentsSize = 1;
    request.inputArguments = &input;
    UA_CallMethodResult added = UA_Server_call(server, &request);
    ck_assert_uint_eq(added.statusCode, UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(added.outputArgumentsSize, 1);
    folderId = *(UA_NodeId*)added.outputArguments[0].data;
    deleteWithCheck(removeFolder, _i);
    UA_CallMethodResult_clear(&added);
} END_TEST

static unsigned blockedRemovals;

static void
tryRemovingActiveConnection(UA_Server *s, UA_NodeId id) {
    UA_PubSubManager *psm = getPSM(s);
    ck_assert_uint_eq(UA_Server_removePubSubConnection(s, id), UA_STATUSCODE_BADINVALIDSTATE);
    ck_assert_uint_eq(callConfigurationMethod(psm->deleteConfigMethod, NULL),
                      UA_STATUSCODE_BADINVALIDSTATE);
    ck_assert_ptr_nonnull(UA_PubSubConnection_find(psm, id));
    blockedRemovals++;
}

static UA_StatusCode
removeDuringRegistration(UA_Server *s, UA_NodeId id, UA_PubSubComponentType type,
                         UA_Boolean removing) {
    if(!removing && type == UA_PUBSUBCOMPONENT_CONNECTION)
        tryRemovingActiveConnection(s, id);
    return UA_STATUSCODE_GOOD;
}

static void
tryDeletingConfiguration(UA_Server *s, UA_NodeId id) {
    UA_PubSubManager *psm = getPSM(s);
    s->config.pubSubConfig.beforeStateChangeCallback = NULL;
    s->config.pubSubConfig.stateChangeCallback = NULL;
    ck_assert_uint_eq(callConfigurationMethod(psm->deleteConfigMethod, NULL), UA_STATUSCODE_GOOD);
    ck_assert_ptr_null(UA_PubSubConnection_find(psm, id));
}

static void
deleteBeforeTransition(UA_Server *s, UA_NodeId id, UA_PubSubState *target) {
    tryDeletingConfiguration(s, id);
}

static void
deleteAfterTransition(UA_Server *s, UA_NodeId id, UA_PubSubState state, UA_StatusCode reason) {
    tryDeletingConfiguration(s, id);
}

/* A component cannot be removed until it is registered. Afterwards the
 * state callbacks can delete the entire configuration. */
START_TEST(RemovalDuringComponentCallbacks) {
    UA_PubSubConfiguration *config = &server->config.pubSubConfig;
    blockedRemovals = 0;
    config->componentLifecycleCallback = removeDuringRegistration;
    createMethodConfiguration(true);
    config->componentLifecycleCallback = NULL;
    ck_assert_uint_eq(blockedRemovals, 1);
    UA_PubSubManager *psm = getPSM(server);
    UA_NodeId id = TAILQ_FIRST(&psm->connections)->head.identifier;
    if(_i == 0)
        config->beforeStateChangeCallback = deleteBeforeTransition;
    else
        config->stateChangeCallback = deleteAfterTransition;
    UA_Server_enablePubSubConnection(server, id);
    assertEmptyFileConfig();
    ck_assert(psm->enabled);
} END_TEST

static unsigned nestedDeletes;

static void
deleteAgainOnDisable(UA_Server *s, UA_NodeId id, UA_PubSubState state,
                     UA_StatusCode reason) {
    if(state != UA_PUBSUBSTATE_DISABLED)
        return;
    UA_PubSubManager *psm = getPSM(s);
    nestedDeletes++;
    ck_assert_uint_eq(UA_Server_enableAllPubSubComponents(s), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(callConfigurationMethod(psm->deleteConfigMethod, NULL),
                      UA_STATUSCODE_BADINVALIDSTATE);
}

START_TEST(ConfigurationDeleteDuringDisable) {
    createMethodConfiguration(true);
    UA_PubSubManager *psm = getPSM(server);
    UA_PubSubConnection *c = TAILQ_FIRST(&psm->connections);
    ck_assert_uint_eq(UA_Server_enablePubSubConnection(server, c->head.identifier),
                      UA_STATUSCODE_GOOD);
    nestedDeletes = 0;
    server->config.pubSubConfig.stateChangeCallback = deleteAgainOnDisable;
    ck_assert_uint_eq(callConfigurationMethod(psm->deleteConfigMethod, NULL),
                      UA_STATUSCODE_GOOD);
    server->config.pubSubConfig.stateChangeCallback = NULL;
    ck_assert_uint_eq(nestedDeletes, 1);
    UA_EventLoop *el = server->config.eventLoop;
    ck_assert_uint_eq(el->run(el, 0), UA_STATUSCODE_GOOD);
    assertEmptyFileConfig();
    ck_assert(psm->enabled);
} END_TEST

static void
freePubSubDriver(void *application, void *context) {
    UA_Server *s = (UA_Server*)application;
    UA_Driver *drv = s->pubSubDriver;
    ck_assert_uint_eq(UA_Server_removeDriver(s, drv), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(drv->free(drv), UA_STATUSCODE_GOOD);
}

/* No management callback can outlive the driver. */
START_TEST(ConfigurationDeleteAfterDriverRemoval) {
    UA_EventLoop *el = server->config.eventLoop;
    UA_DelayedCallback dc = {0};
    dc.application = server;
    dc.callback = freePubSubDriver;
    el->addDelayedCallback(el, &dc);
    ck_assert_uint_eq(callConfigurationMethod(getPSM(server)->deleteConfigMethod, NULL),
                      UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(el->run(el, 0), UA_STATUSCODE_GOOD);
    ck_assert_ptr_null(server->pubSubDriver);
} END_TEST

static UA_StatusCode (*openTestConnection)(UA_ConnectionManager *cm,
                                           const UA_KeyValueMap *params,
                                           void *application, void *context,
                                           UA_ConnectionManager_connectionCallback callback);

/* The test transport opens a channel even if only the parameters are checked */
static UA_StatusCode
skipValidation(UA_ConnectionManager *cm, const UA_KeyValueMap *params,
               void *application, void *context,
               UA_ConnectionManager_connectionCallback callback) {
    const UA_Boolean *validate = (const UA_Boolean*)
        UA_KeyValueMap_getScalar(params, UA_QUALIFIEDNAME(0, "validate"),
                                 &UA_TYPES[UA_TYPES_BOOLEAN]);
    if(validate && *validate)
        return UA_STATUSCODE_GOOD;
    return openTestConnection(cm, params, application, context, callback);
}

/* The channels of the removed connection can still be closing. This does not
 * delay loading a new configuration. */
START_TEST(ConfigurationDeletePermitsReloadBeforeClose) {
    uintptr_t pending = 0;
    UA_ConnectionManager *cm = testTransport("udp", &pending);
    openTestConnection = cm->openConnection;
    cm->openConnection = skipValidation;
    ck_assert_uint_eq(loadReader(NULL, true, 0), UA_STATUSCODE_GOOD);
    UA_PubSubManager *psm = getPSM(server);
    ck_assert_uint_eq(callConfigurationMethod(psm->deleteConfigMethod, NULL), UA_STATUSCODE_GOOD);
    uintptr_t closing = pending;
    ck_assert_uint_ne(closing, 0);
    pending = 0;
    assertEmptyFileConfig();
    ck_assert_ptr_nonnull(psm->deleteList);
    ck_assert_uint_eq(psm->drv.state, UA_LIFECYCLESTATE_STARTED);

    ck_assert_uint_eq(loadReader(NULL, true, 0), UA_STATUSCODE_GOOD);
    UA_PubSubConnection *c = TAILQ_FIRST(&psm->connections);
    ck_assert_ptr_nonnull(c);
    ck_assert_uint_eq(c->head.state, UA_PUBSUBSTATE_OPERATIONAL);

    /* Closing the old channel only frees the removed connection */
    UA_EventLoop *el = server->config.eventLoop;
    ck_assert_uint_eq(TestConnectionManager_inject(cm, closing, UA_CONNECTIONSTATE_CLOSING,
                                                   NULL, NULL), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(el->run(el, 0), UA_STATUSCODE_GOOD);
    ck_assert_ptr_null(psm->deleteList);
    ck_assert_uint_eq(c->head.state, UA_PUBSUBSTATE_OPERATIONAL);
    ck_assert_uint_eq(c->recvChannels.size, 1);

    ck_assert_uint_eq(callConfigurationMethod(psm->deleteConfigMethod, NULL), UA_STATUSCODE_GOOD);
    ck_assert_uint_ne(pending, 0);
    ck_assert_uint_eq(TestConnectionManager_inject(cm, pending, UA_CONNECTIONSTATE_CLOSING,
                                                   NULL, NULL), UA_STATUSCODE_GOOD);
    TestConnectionManager_setContext(cm, NULL);
} END_TEST

static UA_NodeId removalCaller;
static unsigned removalCount, disableCount;
static UA_StatusCode removalResult;

static UA_StatusCode
recordRemoval(UA_Server *s, UA_NodeId id, UA_PubSubComponentType type, UA_Boolean removing) {
    ck_assert(removing);
    ck_assert(UA_NodeId_equal(&currentSession(s)->sessionId, &removalCaller));
    removalCount++;
    if(type == UA_PUBSUBCOMPONENT_DATASETREADER)
        return removalResult;
    return UA_STATUSCODE_GOOD;
}

static void
recordDisable(UA_Server *s, UA_NodeId id, UA_PubSubState *target) {
    ck_assert_uint_eq(*target, UA_PUBSUBSTATE_DISABLED);
    disableCount++;
}

static void
countErrors(void *context, UA_LogLevel level, UA_LogCategory category,
            const char *msg, va_list args) {
    if(level == UA_LOGLEVEL_ERROR && category == UA_LOGCATEGORY_PUBSUB)
        (*(size_t*)context)++;
}

/* No management callbacks may run after the initiating session is gone. */
START_TEST(DeleteInCallerSession) {
    uintptr_t pending = 0;
    UA_ConnectionManager *cm = testTransport("udp", &pending);
    ck_assert_uint_eq(loadReader(NULL, true, 0), UA_STATUSCODE_GOOD);
    UA_PubSubManager *psm = getPSM(server);
    ck_assert_uint_eq(UA_Server_createSession(server, NULL, NULL, &removalCaller),
                      UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(UA_Server_pushSession(server, &removalCaller), UA_STATUSCODE_GOOD);
    server->config.pubSubConfig.componentLifecycleCallback = recordRemoval;
    server->config.pubSubConfig.beforeStateChangeCallback = recordDisable;
    removalCount = disableCount = 0;
    removalResult = _i ? UA_STATUSCODE_BADWOULDBLOCK : UA_STATUSCODE_BADUSERACCESSDENIED;
    size_t errors = 0;
    UA_Logger logger = {countErrors, &errors, NULL};
    UA_Logger *original = psm->logging;
    psm->logging = &logger;
    UA_StatusCode res = callConfigurationMethod(psm->deleteConfigMethod, NULL);
    psm->logging = original;
    ck_assert_uint_eq(res, removalResult);
    ck_assert_uint_eq(errors, 1); /* The refusing component */
    ck_assert(psm->enabled);
    ck_assert_uint_eq(removalCount, 3);
    ck_assert_uint_eq(disableCount, 0);
    ck_assert_uint_eq(pending, 0);
    ck_assert_uint_eq(psm->connectionsSize, 1);
    removalResult = UA_STATUSCODE_GOOD;
    ck_assert_uint_eq(callConfigurationMethod(psm->deleteConfigMethod, NULL), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(removalCount, 6);
    ck_assert_uint_eq(disableCount, 3);
    ck_assert_uint_ne(pending, 0);
    assertEmptyFileConfig();
    ck_assert_uint_eq(UA_Server_popSession(server), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(UA_Server_closeSession(server, &removalCaller), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(TestConnectionManager_inject(cm, pending, UA_CONNECTIONSTATE_CLOSING,
                                                   NULL, NULL), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(removalCount, 6);
    ck_assert_uint_eq(disableCount, 3);
    server->config.pubSubConfig.componentLifecycleCallback = NULL;
    server->config.pubSubConfig.beforeStateChangeCallback = NULL;
    TestConnectionManager_setContext(cm, NULL);
} END_TEST

static UA_NodeId redirectId;
static void
redirectConnectionDisable(UA_Server *s, UA_NodeId id, UA_PubSubState *target) {
    if(UA_NodeId_equal(&id, &redirectId))
        *target = UA_PUBSUBSTATE_OPERATIONAL;
}

START_TEST(ConfigurationDeleteRejectsRedirect) {
    testTransport("udp", NULL);
    ck_assert_uint_eq(loadReader(NULL, true, 0), UA_STATUSCODE_GOOD);
    UA_PubSubManager *psm = getPSM(server);
    UA_PubSubConnection *c = TAILQ_FIRST(&psm->connections);
    redirectId = c->head.identifier;
    server->config.pubSubConfig.beforeStateChangeCallback = redirectConnectionDisable;
    ck_assert_uint_eq(callConfigurationMethod(psm->deleteConfigMethod, NULL),
                      UA_STATUSCODE_BADINVALIDSTATE);
    server->config.pubSubConfig.beforeStateChangeCallback = NULL;
    ck_assert_uint_eq(psm->drv.state, UA_LIFECYCLESTATE_STARTED);
    ck_assert_uint_eq(c->recvChannels.size, 1);
    ck_assert_uint_eq(c->readerGroupsSize, 1);
    ck_assert_uint_eq(callConfigurationMethod(psm->deleteConfigMethod, NULL), UA_STATUSCODE_GOOD);
    assertEmptyFileConfig();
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
    tcase_add_loop_test(tc_methods, ConfigurationDeleteBlocksEnable, 0, 2);
    tcase_add_loop_test(tc_methods, ConfigurationDeleteBlocksComponentChanges, 0, 2);
    tcase_add_test(tc_methods, ConfigurationDeleteWithDataSetChanges);
    tcase_add_test(tc_methods, ConfigurationDeleteKeepsAddedComponents);
    tcase_add_test(tc_methods, ConfigurationDeleteWithMethodCalls);
    tcase_add_loop_test(tc_methods, ConfigurationDeleteBlocksFieldRemoval, 0, 3);
    tcase_add_test(tc_methods, ConfigurationDeleteWithFolderRemoval);
    tcase_add_loop_test(tc_methods, RemovalDuringComponentCallbacks, 0, 2);
    tcase_add_test(tc_methods, ConfigurationDeleteDuringDisable);
    tcase_add_loop_test(tc_methods, DeleteInCallerSession, 0, 2);
    tcase_add_test(tc_methods, ConfigurationDeleteRejectsRedirect);
    tcase_add_test(tc_methods, ConfigurationDeleteAfterDriverRemoval);
    tcase_add_test(tc_methods, ConfigurationDeletePermitsReloadBeforeClose);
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
