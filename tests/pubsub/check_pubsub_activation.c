/* This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/.
 *
 * Copyright (c) 2020 Siemens AG (Author: Thomas Fischer)
 * Copyright 2025 (c) o6 Automation GmbH (Author: Julius Pfrommer)
 */

#include "pubsub_configuration_fixture.h"

static void
loadStartupConfig(UA_Boolean enabled, UA_Boolean connectionEnabled, UA_Boolean groupEnabled) {
    UA_NetworkAddressUrlDataType address = {
        UA_STRING_NULL, UA_STRING("opc.udp://127.0.0.1:4840/")};
    UA_UInt32 publisherId = 23;
    UA_PubSubConnectionDataType connection;
    initFileConnection(&connection, &address, &publisherId);
    connection.enabled = connectionEnabled;
    UA_UadpWriterGroupMessageDataType message = {0};
    UA_WriterGroupDataType group = {0};
    group.name = UA_STRING("Writers");
    group.enabled = groupEnabled;
    group.publishingInterval = 100;
    UA_ExtensionObject_setValueNoDelete(&group.messageSettings, &message,
                                       &UA_TYPES[UA_TYPES_UADPWRITERGROUPMESSAGEDATATYPE]);
    connection.writerGroups = &group;
    connection.writerGroupsSize = 1;

    UA_PubSubConfigurationDataType config = {0};
    config.enabled = enabled;
    config.connections = &connection;
    config.connectionsSize = 1;
    ck_assert_uint_eq(loadFileConfig(&config), UA_STATUSCODE_GOOD);
}

/* A file loaded on a fresh server must survive a save and reload before
 * startup. Only startup may open the shared channel or schedule publishing. */
START_TEST(FileConfigurationBeforeStartup) {
    server = UA_Server_newForUnitTest();
    ck_assert_ptr_nonnull(server);
    UA_EventLoop *el = server->config.eventLoop;
    UA_Boolean enabled = (_i < 3);
    UA_Boolean connectionEnabled = (_i != 1);
    UA_Boolean groupEnabled = (_i != 2);
    loadStartupConfig(enabled, connectionEnabled, groupEnabled);
    if(_i == 4) {
        ck_assert_uint_eq(UA_Server_enableAllPubSubComponents(server), UA_STATUSCODE_GOOD);
        enabled = true;
    }
    UA_PubSubConnection *c = reloadFileConnection();
    UA_WriterGroup *wg = LIST_FIRST(&c->writerGroups);
    ck_assert_ptr_nonnull(wg);
    UA_Boolean enableConnection = enabled && connectionEnabled;
    UA_Boolean enableGroup = enabled && groupEnabled;
    ck_assert_uint_eq(el->state, UA_EVENTLOOPSTATE_FRESH);
    ck_assert_uint_eq(c->sendChannel, 0);
    ck_assert_uint_eq(c->head.state, enableConnection ? UA_PUBSUBSTATE_PAUSED :
                      UA_PUBSUBSTATE_DISABLED);
    ck_assert_uint_eq(wg->head.state, enableGroup ? UA_PUBSUBSTATE_PAUSED :
                      UA_PUBSUBSTATE_DISABLED);
    ck_assert_uint_eq(wg->publishCallbackId, 0);

    ck_assert_uint_eq(UA_Server_run_startup(server), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(c->head.state, enableConnection ? UA_PUBSUBSTATE_OPERATIONAL :
                      UA_PUBSUBSTATE_DISABLED);
    ck_assert_uint_eq(c->sendChannel != 0, enableConnection);
    if(enabled && !connectionEnabled)
        ck_assert_uint_eq(UA_Server_enablePubSubConnection(server, c->head.identifier),
                          UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(wg->head.state, enableGroup ? UA_PUBSUBSTATE_OPERATIONAL :
                      UA_PUBSUBSTATE_DISABLED);
    ck_assert_uint_eq(wg->publishCallbackId != 0, enableGroup);
    if(!enabled) {
        /* Startup must not turn a globally disabled file into an enabled
         * one. Its children still carry their original enable flags. */
        c = reloadFileConnection();
        ck_assert(c->config.enabled);
        ck_assert_uint_eq(c->head.state, UA_PUBSUBSTATE_DISABLED);
        ck_assert_uint_eq(c->sendChannel, 0);
        ck_assert_uint_eq(UA_Server_enableAllPubSubComponents(server), UA_STATUSCODE_GOOD);
        ck_assert_uint_ne(c->sendChannel, 0);
    }
    teardown();
} END_TEST

/* Stopping a driver must not change the setting exported by the server.
 * A disabled file may still contain enabled connections and groups. */
START_TEST(GlobalEnableSurvivesRestart) {
    server = UA_Server_newForUnitTest();
    ck_assert_ptr_nonnull(server);
    server->config.tcpEnabled = false;
    loadStartupConfig(false, true, true);
    if(_i)
        UA_Server_disableAllPubSubComponents(server);

    UA_PubSubManager *psm = getPSM(server);
    for(unsigned i = 0; i < 2; i++) {
        ck_assert_uint_eq(UA_Server_run_startup(server), UA_STATUSCODE_GOOD);
        ck_assert_uint_eq(psm->drv.state, UA_LIFECYCLESTATE_STOPPED);
        ck_assert_uint_eq(UA_Server_run_shutdown(server), UA_STATUSCODE_GOOD);
    }
    UA_PubSubConnection *c = reloadFileConnection();
    ck_assert_uint_eq(c->head.state, UA_PUBSUBSTATE_DISABLED);
    ck_assert_uint_eq(UA_Server_enableAllPubSubComponents(server), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(UA_Server_run_startup(server), UA_STATUSCODE_GOOD);
    ck_assert_uint_ne(c->sendChannel, 0);

    /* A restart only restores the global setting. The components stay
     * disabled until they are enabled again. */
    ck_assert_uint_eq(UA_Server_run_shutdown(server), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(UA_Server_run_startup(server), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(psm->drv.state, UA_LIFECYCLESTATE_STARTED);
    ck_assert_uint_eq(c->head.state, UA_PUBSUBSTATE_DISABLED);
    ck_assert_uint_eq(UA_Server_enableAllPubSubComponents(server), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(c->head.state, UA_PUBSUBSTATE_OPERATIONAL);

    ck_assert_uint_eq(UA_Server_run_shutdown(server), UA_STATUSCODE_GOOD);
    c = reloadFileConnection();
    ck_assert_uint_eq(c->head.state, UA_PUBSUBSTATE_PAUSED);
    ck_assert_uint_eq(UA_Server_delete(server), UA_STATUSCODE_GOOD);
} END_TEST

/* With no connections the file itself is the only source of the global
 * enable flag. Replacing or disabling it must discard the previous value. */
START_TEST(EmptyFileBeforeStartup) {
    server = UA_Server_newForUnitTest();
    ck_assert_ptr_nonnull(server);
    UA_PubSubConfigurationDataType config = {0};
    config.enabled = true;
    if(_i != 3) /* A fresh native configuration defaults to enabled. */
        ck_assert_uint_eq(loadFileConfig(&config), UA_STATUSCODE_GOOD);
    if(_i == 1) {
        config.enabled = false;
        ck_assert_uint_eq(loadFileConfig(&config), UA_STATUSCODE_GOOD);
    } else if(_i == 2) {
        UA_Server_disableAllPubSubComponents(server);
    }

    UA_ByteString saved = UA_BYTESTRING_NULL;
    ck_assert_uint_eq(UA_Server_writePubSubConfigurationToByteString(server, &saved),
                      UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(UA_Server_delete(server), UA_STATUSCODE_GOOD);
    setupFileValidation();
    ck_assert_uint_eq(UA_Server_loadPubSubConfigFromByteString(server, saved), UA_STATUSCODE_GOOD);
    UA_ByteString_clear(&saved);
    ck_assert_uint_eq(getPSM(server)->drv.state == UA_LIFECYCLESTATE_STARTED,
                      _i == 0 || _i == 3);
    UA_Server_disableAllPubSubComponents(server);
    teardown();
} END_TEST

static UA_Boolean disableAllDuringRegistration;

static UA_StatusCode
disablePendingGroup(UA_Server *s, UA_NodeId id, UA_PubSubComponentType type,
                    UA_Boolean removing) {
    if(removing || type != UA_PUBSUBCOMPONENT_WRITERGROUP)
        return UA_STATUSCODE_GOOD;
    if(disableAllDuringRegistration) {
        UA_Server_disableAllPubSubComponents(s);
        return UA_STATUSCODE_GOOD;
    }
    ck_assert_uint_eq(UA_Server_disableWriterGroup(s, id), UA_STATUSCODE_BADINVALIDSTATE);
    UA_WriterGroupConfig group;
    ck_assert_uint_eq(UA_Server_getWriterGroupConfig(s, id, &group), UA_STATUSCODE_GOOD);
    group.enabled = false;
    UA_StatusCode res = UA_Server_updateWriterGroupConfig(s, id, &group);
    UA_WriterGroupConfig_clear(&group);
    return res;
}

/* The file installs its final configuration after registration. A bulk
 * shutdown cannot consume initial requests on the incoming components. */
START_TEST(OverrideFileActivation) {
    countUdpOpenRequests();
    disableAllDuringRegistration = (_i != 0);
    server->config.pubSubConfig.componentLifecycleCallback = disablePendingGroup;
    loadStartupConfig(true, true, true);
    server->config.pubSubConfig.componentLifecycleCallback = NULL;
    UA_PubSubConnection *c = TAILQ_FIRST(&getPSM(server)->connections);
    UA_WriterGroup *wg = LIST_FIRST(&c->writerGroups);
    ck_assert_uint_eq(wg->config.enabled, disableAllDuringRegistration);
    ck_assert_uint_eq(c->head.state, UA_PUBSUBSTATE_OPERATIONAL);
    ck_assert_uint_eq(wg->head.state, wg->config.enabled ?
                      UA_PUBSUBSTATE_OPERATIONAL : UA_PUBSUBSTATE_DISABLED);
    UA_Server_disableAllPubSubComponents(server);
    c = reloadFileConnection();
    ck_assert_uint_eq(LIST_FIRST(&c->writerGroups)->config.enabled, disableAllDuringRegistration);
} END_TEST

/* Record completed transitions. Reevaluating an unchanged child is valid. */
static UA_PubSubComponentType changedTypes[5];
static UA_PubSubState changedStates[5];
static size_t stateChanges;

static void
recordStateChange(UA_Server *s, const UA_NodeId id, UA_PubSubState state,
                  UA_StatusCode status) {
    UA_PubSubComponentHead *head = UA_PubSubComponent_find(getPSM(s), &id);
    ck_assert_ptr_nonnull(head);
    ck_assert_uint_lt(stateChanges, 5);
    changedTypes[stateChanges] = head->componentType;
    changedStates[stateChanges++] = state;
}

/* Disable one level at a time. Enabled descendants wait for their parent
 * and resume without having to reload the configuration. */
START_TEST(FileConfigurationActivation) {
    countUdpOpenRequests();

    UA_NetworkAddressUrlDataType address = {
        UA_STRING_NULL, UA_STRING("opc.udp://127.0.0.1:4840/")};
    UA_UInt32 publisherId = 23;
    UA_PubSubConnectionDataType connection;
    initFileConnection(&connection, &address, &publisherId);
    connection.enabled = (_i != 1);

    UA_PublishedDataItemsDataType items = {0};
    UA_PublishedDataSetDataType published = {0};
    published.name = UA_STRING("DataSet");
    UA_ExtensionObject_setValueNoDelete(&published.dataSetSource, &items,
                                       &UA_TYPES[UA_TYPES_PUBLISHEDDATAITEMSDATATYPE]);
    UA_DataSetWriterDataType writer = {0};
    writer.name = UA_STRING("Writer");
    writer.dataSetName = published.name;
    writer.keyFrameCount = 1;
    writer.enabled = (_i != 3);
    UA_UadpWriterGroupMessageDataType message = {0};
    UA_WriterGroupDataType wg = {0};
    wg.name = UA_STRING("WriterGroup");
    wg.publishingInterval = 100;
    wg.enabled = (_i != 2);
    UA_ExtensionObject_setValueNoDelete(&wg.messageSettings, &message,
                                       &UA_TYPES[UA_TYPES_UADPWRITERGROUPMESSAGEDATATYPE]);
    wg.dataSetWritersSize = 1;
    wg.dataSetWriters = &writer;
    connection.writerGroupsSize = 1;
    connection.writerGroups = &wg;

    UA_TargetVariablesDataType targets = {0};
    UA_DataSetReaderDataType reader = {0};
    reader.name = UA_STRING("Reader");
    reader.enabled = (_i != 3);
    UA_ExtensionObject_setValueNoDelete(&reader.subscribedDataSet, &targets,
                                       &UA_TYPES[UA_TYPES_TARGETVARIABLESDATATYPE]);
    UA_ReaderGroupDataType rg = {0};
    rg.name = UA_STRING("ReaderGroup");
    rg.enabled = (_i != 2);
    rg.dataSetReadersSize = 1;
    rg.dataSetReaders = &reader;
    connection.readerGroupsSize = 1;
    connection.readerGroups = &rg;

    UA_PubSubConfigurationDataType config = {0};
    config.enabled = (_i != 0);
    /* Resolve the writer by name even when its DataSet is not first. */
    UA_PublishedDataSetDataType datasets[] = {published, published};
    datasets[0].name = UA_STRING("Unrelated");
    config.publishedDataSetsSize = 2;
    config.publishedDataSets = datasets;
    config.connectionsSize = 1;
    config.connections = &connection;
    stateChanges = 0;
    server->config.pubSubConfig.stateChangeCallback = recordStateChange;
    ck_assert_uint_eq(loadFileConfig(&config), UA_STATUSCODE_GOOD);
    server->config.pubSubConfig.stateChangeCallback = NULL;

    /* Only enabled components leave DISABLED, parents before children. */
    UA_PubSubComponentType expected[5];
    size_t count = 0;
    if(config.enabled) {
        if(connection.enabled)
            expected[count++] = UA_PUBSUBCOMPONENT_CONNECTION;
        if(rg.enabled)
            expected[count++] = UA_PUBSUBCOMPONENT_READERGROUP;
        if(reader.enabled)
            expected[count++] = UA_PUBSUBCOMPONENT_DATASETREADER;
        if(wg.enabled)
            expected[count++] = UA_PUBSUBCOMPONENT_WRITERGROUP;
        if(writer.enabled)
            expected[count++] = UA_PUBSUBCOMPONENT_DATASETWRITER;
    }
    ck_assert_uint_eq(stateChanges, count);
    for(size_t i = 0; i < count; i++)
        ck_assert_uint_eq(changedTypes[i], expected[i]);

    UA_PubSubManager *psm = getPSM(server);
    UA_PubSubConnection *c = TAILQ_FIRST(&psm->connections);
    ck_assert_ptr_nonnull(c);
    UA_WriterGroup *w = LIST_FIRST(&c->writerGroups);
    UA_ReaderGroup *r = LIST_FIRST(&c->readerGroups);
    ck_assert_ptr_nonnull(w);
    ck_assert_ptr_nonnull(r);
    UA_DataSetWriter *dsw = LIST_FIRST(&w->writers);
    UA_DataSetReader *dsr = LIST_FIRST(&r->readers);
    ck_assert_ptr_nonnull(dsw);
    ck_assert_ptr_nonnull(dsw->connectedDataSet);
    ck_assert(UA_String_equal(&dsw->connectedDataSet->config.name, &published.name));
    ck_assert_ptr_nonnull(dsr);

    ck_assert(c->head.registered && r->head.registered &&
              w->head.registered && dsw->head.registered &&
              dsr->head.registered);
    if(!config.enabled) {
        ck_assert_uint_eq(openRequests, 0);
        ck_assert_uint_eq(psm->drv.state, UA_LIFECYCLESTATE_STOPPED);
        ck_assert_uint_eq(c->head.state, UA_PUBSUBSTATE_DISABLED);
        ck_assert_uint_eq(w->head.state, UA_PUBSUBSTATE_DISABLED);
        ck_assert_uint_eq(r->head.state, UA_PUBSUBSTATE_DISABLED);
        ck_assert_uint_eq(dsw->head.state, UA_PUBSUBSTATE_DISABLED);
        ck_assert_uint_eq(dsr->head.state, UA_PUBSUBSTATE_DISABLED);
        return;
    }

    ck_assert_uint_eq(psm->drv.state, UA_LIFECYCLESTATE_STARTED);
    if(!connection.enabled) {
        ck_assert_uint_eq(c->head.state, UA_PUBSUBSTATE_DISABLED);
        ck_assert_uint_eq(openRequests, 0);
        ck_assert_uint_eq(w->head.state, UA_PUBSUBSTATE_PAUSED);
        ck_assert_uint_eq(r->head.state, UA_PUBSUBSTATE_PAUSED);
        ck_assert_uint_eq(w->publishCallbackId, 0);
        ck_assert_uint_eq(dsw->head.state, UA_PUBSUBSTATE_PAUSED);
        ck_assert_uint_eq(dsr->head.state, UA_PUBSUBSTATE_PAUSED);
        ck_assert_uint_eq(UA_Server_enablePubSubConnection(server, c->head.identifier),
                          UA_STATUSCODE_GOOD);
    }
    ck_assert_uint_eq(c->head.state, UA_PUBSUBSTATE_OPERATIONAL);
    ck_assert_uint_gt(openRequests, 0);
    if(!wg.enabled) {
        ck_assert_uint_eq(w->head.state, UA_PUBSUBSTATE_DISABLED);
        ck_assert_uint_eq(r->head.state, UA_PUBSUBSTATE_DISABLED);
        ck_assert_uint_eq(dsw->head.state, UA_PUBSUBSTATE_PAUSED);
        ck_assert_uint_eq(dsr->head.state, UA_PUBSUBSTATE_PAUSED);
        ck_assert_uint_eq(UA_Server_enableWriterGroup(server, w->head.identifier),
                          UA_STATUSCODE_GOOD);
        ck_assert_uint_eq(UA_Server_enableReaderGroup(server, r->head.identifier),
                          UA_STATUSCODE_GOOD);
    }
    ck_assert_uint_eq(w->head.state, UA_PUBSUBSTATE_OPERATIONAL);
    ck_assert_uint_eq(r->head.state, UA_PUBSUBSTATE_OPERATIONAL);
    ck_assert_uint_eq(dsw->head.state, writer.enabled ? UA_PUBSUBSTATE_OPERATIONAL :
                      UA_PUBSUBSTATE_DISABLED);
    ck_assert_uint_eq(dsr->head.state, reader.enabled ? UA_PUBSUBSTATE_PREOPERATIONAL :
                      UA_PUBSUBSTATE_DISABLED);

    if(!writer.enabled) {
        /* Only the connection and groups change when the leaves are disabled. */
        stateChanges = 0;
        server->config.pubSubConfig.stateChangeCallback = recordStateChange;
        ck_assert_uint_eq(UA_Server_disablePubSubConnection(server, c->head.identifier),
                          UA_STATUSCODE_GOOD);
        ck_assert_uint_eq(stateChanges, 3);
        ck_assert_uint_eq(r->head.state, UA_PUBSUBSTATE_PAUSED);
        ck_assert_uint_eq(w->head.state, UA_PUBSUBSTATE_PAUSED);
        ck_assert_uint_eq(dsr->head.state, UA_PUBSUBSTATE_DISABLED);
        ck_assert_uint_eq(dsw->head.state, UA_PUBSUBSTATE_DISABLED);

        stateChanges = 0;
        ck_assert_uint_eq(UA_Server_enablePubSubConnection(server, c->head.identifier),
                          UA_STATUSCODE_GOOD);
        ck_assert_uint_eq(stateChanges, 3);
        ck_assert_uint_eq(dsr->head.state, UA_PUBSUBSTATE_DISABLED);
        ck_assert_uint_eq(dsw->head.state, UA_PUBSUBSTATE_DISABLED);

        /* Explicit enable-all changes the two leaves only, and only once.
         * Readers come first, as in the propagation from the connection. */
        stateChanges = 0;
        ck_assert_uint_eq(UA_Server_enableAllPubSubComponents(server), UA_STATUSCODE_GOOD);
        ck_assert_uint_eq(stateChanges, 2);
        ck_assert_uint_eq(changedTypes[0], UA_PUBSUBCOMPONENT_DATASETREADER);
        ck_assert_uint_eq(changedTypes[1], UA_PUBSUBCOMPONENT_DATASETWRITER);
        stateChanges = 0;
        ck_assert_uint_eq(UA_Server_enableAllPubSubComponents(server), UA_STATUSCODE_GOOD);
        ck_assert_uint_eq(stateChanges, 0);
        server->config.pubSubConfig.stateChangeCallback = NULL;
        ck_assert_uint_eq(dsw->head.state, UA_PUBSUBSTATE_OPERATIONAL);
        ck_assert_uint_eq(dsr->head.state, UA_PUBSUBSTATE_PREOPERATIONAL);
    }
    UA_Server_disableAllPubSubComponents(server);
} END_TEST

static size_t targetWrites;

static void
countTargetWrites(UA_Server *s, const UA_NodeId *sessionId, void *sessionContext,
                  const UA_NodeId *nodeId, void *nodeContext,
                  const UA_NumericRange *range, const UA_DataValue *value) {
    targetWrites++;
}

static UA_FieldTargetDataType savedTarget, replacementTarget;
static UA_NodeId registeredReader;

static UA_StatusCode
replaceFileTarget(UA_Server *s, UA_NodeId id, UA_PubSubComponentType type,
                  UA_Boolean removing) {
    if(removing || type != UA_PUBSUBCOMPONENT_DATASETREADER)
        return UA_STATUSCODE_GOOD;
    UA_DataSetReaderConfig config;
    ck_assert_uint_eq(UA_Server_getDataSetReaderConfig(s, id, &config), UA_STATUSCODE_GOOD);
    UA_TargetVariablesDataType *mapping = &config.subscribedDataSet.target;
    ck_assert_uint_eq(mapping->targetVariablesSize, 1);
    ck_assert(UA_FieldTargetDataType_equal(&mapping->targetVariables[0], &savedTarget));
    mapping->targetVariables[0].targetNodeId = replacementTarget.targetNodeId;
    UA_StatusCode res = UA_Server_updateDataSetReaderConfig(s, id, &config);
    UA_DataSetReaderConfig_clear(&config);
    registeredReader = id;
    return res;
}

START_TEST(FileReaderLifecycleMapping) {
    countUdpOpenRequests();
    savedTarget = addInt32Target("Original", 1);
    replacementTarget = addInt32Target("Replacement", 2);
    registeredReader = UA_NODEID_NULL;
    server->config.pubSubConfig.componentLifecycleCallback = replaceFileTarget;
    UA_StatusCode res = loadReader(&savedTarget, false, false);
    server->config.pubSubConfig.componentLifecycleCallback = NULL;
    ck_assert_uint_eq(res, UA_STATUSCODE_GOOD);
    UA_DataSetReaderConfig config;
    ck_assert_uint_eq(UA_Server_getDataSetReaderConfig(server, registeredReader, &config),
                      UA_STATUSCODE_GOOD);
    UA_TargetVariablesDataType *mapping = &config.subscribedDataSet.target;
    ck_assert_uint_eq(mapping->targetVariablesSize, 1);
    ck_assert(UA_FieldTargetDataType_equal(&mapping->targetVariables[0], &replacementTarget));
    UA_DataSetReaderConfig_clear(&config);
} END_TEST

START_TEST(ReaderActivationPreservesTarget) {
    countUdpOpenRequests();
    UA_Int32 initial = 123;
    UA_FieldTargetDataType target = addInt32Target("Target", initial);
    UA_Int32 fallback = 99;
    if(_i == 1) {
        target.overrideValueHandling = UA_OVERRIDEVALUEHANDLING_OVERRIDEVALUE;
        UA_Variant_setScalar(&target.overrideValue, &fallback, &UA_TYPES[UA_TYPES_INT32]);
    }

    UA_ValueSourceNotifications notifications = {0};
    notifications.onWrite = countTargetWrites;
    ck_assert_uint_eq(UA_Server_setVariableNode_internalValueSource(
        server, target.targetNodeId, NULL, &notifications), UA_STATUSCODE_GOOD);
    targetWrites = stateChanges = 0;
    server->config.pubSubConfig.stateChangeCallback = recordStateChange;
    ck_assert_uint_eq(loadReader(&target, true, false), UA_STATUSCODE_GOOD);
    server->config.pubSubConfig.stateChangeCallback = NULL;

    /* Only the connection, group and reader entering their initial states. */
    ck_assert_uint_eq(stateChanges, 3);
    ck_assert_uint_eq(changedStates[0], UA_PUBSUBSTATE_OPERATIONAL);
    ck_assert_uint_eq(changedStates[1], UA_PUBSUBSTATE_OPERATIONAL);
    ck_assert_uint_eq(changedStates[2], UA_PUBSUBSTATE_PREOPERATIONAL);
    ck_assert_uint_eq(targetWrites, 0);
    UA_ReadValueId rv = {0};
    rv.nodeId = target.targetNodeId;
    rv.attributeId = UA_ATTRIBUTEID_VALUE;
    UA_DataValue dv = UA_Server_read(server, &rv, UA_TIMESTAMPSTORETURN_NEITHER);
    ck_assert_uint_eq(dv.status, UA_STATUSCODE_GOOD);
    ck_assert(UA_Variant_hasScalarType(&dv.value, &UA_TYPES[UA_TYPES_INT32]));
    ck_assert_int_eq(*(UA_Int32*)dv.value.data, initial);
    UA_DataValue_clear(&dv);

    /* Only the first disable changes the state and writes the fallback. */
    stateChanges = 0;
    server->config.pubSubConfig.stateChangeCallback = recordStateChange;
    UA_Server_disableAllPubSubComponents(server);
    ck_assert_uint_eq(stateChanges, 3);
    ck_assert_uint_eq(targetWrites, 1);
    stateChanges = 0;
    UA_Server_disableAllPubSubComponents(server);
    ck_assert_uint_eq(stateChanges, 0);
    ck_assert_uint_eq(targetWrites, 1);
    server->config.pubSubConfig.stateChangeCallback = NULL;
    dv = UA_Server_read(server, &rv, UA_TIMESTAMPSTORETURN_NEITHER);
    ck_assert_uint_eq(dv.status, _i == 1 ? UA_STATUSCODE_GOODLOCALOVERRIDE :
                      UA_STATUSCODE_BADOUTOFSERVICE);
    if(_i == 1) {
        ck_assert(UA_Variant_hasScalarType(&dv.value, &UA_TYPES[UA_TYPES_INT32]));
        ck_assert_int_eq(*(UA_Int32*)dv.value.data, fallback);
    }
    UA_DataValue_clear(&dv);
} END_TEST

static UA_StatusCode readerError;

static void
observeReaderError(UA_Server *s, UA_NodeId id, UA_PubSubState state, UA_StatusCode reason) {
    if(state == UA_PUBSUBSTATE_ERROR && UA_DataSetReader_find(getPSM(s), id))
        readerError = reason;
}

/* The state machine of the reader fails. Loading succeeds, and both
 * automatic activation and explicit retries report the same diagnostic. */
START_TEST(ReaderActivationReportsFailure) {
    countUdpOpenRequests();
    UA_Server_disableAllPubSubComponents(server);
    readerError = UA_STATUSCODE_GOOD;
    server->config.pubSubConfig.stateChangeCallback = observeReaderError;
    ck_assert_uint_eq(loadReader(NULL, _i == 0, true), UA_STATUSCODE_GOOD);
    UA_PubSubManager *psm = getPSM(server);
    ck_assert(psm->enabled);
    ck_assert_uint_eq(psm->drv.state, UA_LIFECYCLESTATE_STARTED);
    UA_PubSubConnection *c = TAILQ_FIRST(&psm->connections);
    UA_ReaderGroup *rg = LIST_FIRST(&c->readerGroups);
    UA_DataSetReader *reader = LIST_FIRST(&rg->readers);
    ck_assert_uint_eq(reader->head.state, _i == 0 ?
                      UA_PUBSUBSTATE_ERROR : UA_PUBSUBSTATE_DISABLED);
    ck_assert_uint_eq(readerError, _i == 0 ? UA_STATUSCODE_BADNOTSUPPORTED : UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(UA_Server_enableAllPubSubComponents(server), UA_STATUSCODE_BADNOTSUPPORTED);
    ck_assert_uint_eq(readerError, UA_STATUSCODE_BADNOTSUPPORTED);
    ck_assert_uint_eq(reader->head.state, UA_PUBSUBSTATE_ERROR);
    server->config.pubSubConfig.stateChangeCallback = NULL;
    UA_Server_disableAllPubSubComponents(server);
} END_TEST

static UA_NodeId observedConnection, expectedConnectionSession;
static unsigned beforeCount, afterCount;
static UA_StatusCode transitionStatus;

static void
beforeConnectionTransition(UA_Server *s, UA_NodeId id, UA_PubSubState *target) {
    if(!UA_NodeId_equal(&id, &observedConnection))
        return;
    ck_assert(UA_NodeId_equal(&currentSession(s)->sessionId, &expectedConnectionSession));
    beforeCount++;
}

static void
afterConnectionTransition(UA_Server *s, UA_NodeId id, UA_PubSubState state,
                    UA_StatusCode status) {
    if(!UA_NodeId_equal(&id, &observedConnection))
        return;
    ck_assert(UA_NodeId_equal(&currentSession(s)->sessionId, &expectedConnectionSession));
    afterCount++;
    transitionStatus = status;
}

static UA_StatusCode
rejectOpen(UA_ConnectionManager *cm, const UA_KeyValueMap *params,
           void *application, void *context,
           UA_ConnectionManager_connectionCallback callback) {
    return UA_STATUSCODE_BADCOMMUNICATIONERROR;
}

START_TEST(SynchronousTransportTransition) {
    /* The test transport reports ESTABLISHED and CLOSING inline. */
    UA_ConnectionManager *cm = testTransport("udp", NULL);
    ck_assert_uint_eq(loadReader(NULL, true, false), UA_STATUSCODE_GOOD);
    UA_PubSubManager *psm = getPSM(server);
    UA_PubSubConnection *c = TAILQ_FIRST(&psm->connections);
    ck_assert_ptr_nonnull(c);
    ck_assert_ptr_eq(c->cm, cm);
    observedConnection = c->head.identifier;
    ck_assert_uint_eq(UA_Server_disablePubSubConnection(server, observedConnection),
                      UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(c->recvChannels.size, 0);

    UA_NodeId caller;
    ck_assert_uint_eq(UA_Server_createSession(server, NULL, NULL, &caller), UA_STATUSCODE_GOOD);
    UA_NodeId *assigned = &c->config.sessionId;
    ck_assert_uint_eq(UA_Server_createSession(server, NULL, NULL, assigned),
                      UA_STATUSCODE_GOOD);
    if(_i == 3)
        ck_assert_uint_eq(UA_Server_closeSession(server, assigned), UA_STATUSCODE_GOOD);
    if(_i == 1)
        cm->openConnection = rejectOpen;
    expectedConnectionSession = _i == 3 ? caller : *assigned;
    beforeCount = afterCount = 0;
    transitionStatus = UA_STATUSCODE_BADINTERNALERROR;
    server->config.pubSubConfig.beforeStateChangeCallback = beforeConnectionTransition;
    server->config.pubSubConfig.stateChangeCallback = afterConnectionTransition;
    ck_assert_uint_eq(UA_Server_pushSession(server, &caller), UA_STATUSCODE_GOOD);

    UA_StatusCode res = UA_Server_enablePubSubConnection(server, observedConnection);
    ck_assert_uint_eq(c->head.stateChangeDepth, 0);
    ck_assert(UA_NodeId_equal(&currentSession(server)->sessionId, &caller));
    ck_assert_uint_eq(res, _i == 1 ? UA_STATUSCODE_BADCOMMUNICATIONERROR : UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(transitionStatus, res);
    ck_assert_uint_eq(beforeCount, 1);
    ck_assert_uint_eq(afterCount, 1);
    ck_assert_uint_eq(c->head.state, _i == 1 ? UA_PUBSUBSTATE_ERROR : UA_PUBSUBSTATE_OPERATIONAL);
    ck_assert_uint_eq(c->recvChannels.size, _i == 1 ? 0 : 1);

    /* A later event resolves the assignment again even under a non-admin caller. */
    if(_i != 1) {
        if(_i == 2) {
            ck_assert_uint_eq(UA_Server_closeSession(server, assigned), UA_STATUSCODE_GOOD);
            expectedConnectionSession = caller;
        }
        ck_assert_uint_eq(TestConnectionManager_inject(cm, c->recvChannels.ids[0],
                                                       UA_CONNECTIONSTATE_ESTABLISHED,
                                                       NULL, NULL), UA_STATUSCODE_GOOD);
        ck_assert_uint_eq(beforeCount, 2);
        ck_assert_uint_eq(afterCount, 1);
        ck_assert_uint_eq(c->head.state, UA_PUBSUBSTATE_OPERATIONAL);
        ck_assert_uint_eq(c->recvChannels.size, 1);
        ck_assert(UA_NodeId_equal(&currentSession(server)->sessionId, &caller));
    }
    if(_i == 0) {
        /* Repeated heartbeats still reach the group, without re-entering
         * the connection state machine for each packet. */
        UA_DataSetMessage dsm = {0};
        dsm.header.dataSetMessageValid = true;
        UA_NetworkMessage nm = {0};
        nm.version = 1;
        nm.messageCount = 1;
        nm.payloadHeaderEnabled = true;
        nm.dataSetWriterIds[0] = 17;
        nm.payload.dataSetMessages = &dsm;
        UA_ByteString packet = UA_BYTESTRING_NULL;
        ck_assert_uint_eq(UA_NetworkMessage_encodeBinary(&nm, &packet, NULL), UA_STATUSCODE_GOOD);
        for(unsigned i = 0; i < 5; i++)
            ck_assert_uint_eq(TestConnectionManager_inject(cm, c->recvChannels.ids[0],
                                UA_CONNECTIONSTATE_ESTABLISHED, NULL, &packet),
                              UA_STATUSCODE_GOOD);
        UA_ByteString_clear(&packet);
        ck_assert(LIST_FIRST(&LIST_FIRST(&c->readerGroups)->readers)->hasReceived);
        ck_assert_uint_eq(beforeCount, 2);
        ck_assert_uint_eq(afterCount, 1);
        ck_assert_uint_eq(c->recvChannels.size, 1);
        ck_assert(UA_NodeId_equal(&currentSession(server)->sessionId, &caller));
    }
    server->config.pubSubConfig.beforeStateChangeCallback = NULL;
    server->config.pubSubConfig.stateChangeCallback = NULL;
    ck_assert_uint_eq(UA_Server_popSession(server), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(server->sessionStackDepth, 0);
    UA_Server_disableAllPubSubComponents(server);
} END_TEST

/* Exercise a separate unicast send channel as well as a shared receive
 * channel. The test transport can close either one without a disable. */
static UA_WriterGroup *
addUnicastGroup(UA_PubSubConnection *c) {
    UA_NetworkAddressUrlDataType address = {
        UA_STRING_NULL, UA_STRING("opc.udp://127.0.0.1:4841/")};
    UA_DatagramWriterGroupTransport2DataType transport;
    UA_DatagramWriterGroupTransport2DataType_init(&transport);
    UA_ExtensionObject_setValue(&transport.address, &address,
                                &UA_TYPES[UA_TYPES_NETWORKADDRESSURLDATATYPE]);
    UA_WriterGroupConfig config = {0};
    config.name = UA_STRING("Unicast");
    config.publishingInterval = 100;
    config.encodingMimeType = UA_PUBSUB_ENCODING_UADP;
    UA_ExtensionObject_setValue(&config.transportSettings, &transport,
                                &UA_TYPES[UA_TYPES_DATAGRAMWRITERGROUPTRANSPORT2DATATYPE]);
    UA_NodeId id;
    ck_assert_uint_eq(UA_Server_addWriterGroup(server, c->head.identifier, &config, &id),
                      UA_STATUSCODE_GOOD);
    return UA_WriterGroup_find(getPSM(server), id);
}

enum { REOPEN_CONNECTION, FAIL_CONNECTION, REOPEN_GROUP, FAIL_GROUP };

START_TEST(UnexpectedChannelClose) {
    UA_ConnectionManager *cm = testTransport("udp", NULL);
    ck_assert_uint_eq(loadReader(NULL, true, false), UA_STATUSCODE_GOOD);
    UA_PubSubConnection *c = TAILQ_FIRST(&getPSM(server)->connections);
    UA_WriterGroup *wg = _i >= REOPEN_GROUP ? addUnicastGroup(c) : NULL;
    if(wg)
        ck_assert_uint_eq(UA_Server_enableWriterGroup(server, wg->head.identifier), UA_STATUSCODE_GOOD);
    UA_PubSubComponentHead *head = wg ? &wg->head : &c->head;
    uintptr_t channel = wg ? wg->sendChannel : c->recvChannels.ids[0];
    ck_assert_uint_ne(channel, 0);
    ck_assert_uint_eq(head->state, UA_PUBSUBSTATE_OPERATIONAL);
    UA_Boolean fail = (_i == FAIL_CONNECTION || _i == FAIL_GROUP);
    if(fail)
        cm->openConnection = rejectOpen;

    observedConnection = head->identifier;
    UA_NodeId *assigned = wg ? &wg->config.sessionId : &c->config.sessionId;
    ck_assert_uint_eq(UA_Server_createSession(server, NULL, NULL, assigned),
                      UA_STATUSCODE_GOOD);
    expectedConnectionSession = *assigned;
    beforeCount = afterCount = 0;
    transitionStatus = UA_STATUSCODE_GOOD;
    server->config.pubSubConfig.beforeStateChangeCallback = beforeConnectionTransition;
    server->config.pubSubConfig.stateChangeCallback = afterConnectionTransition;
    ck_assert_uint_eq(TestConnectionManager_inject(cm, channel, UA_CONNECTIONSTATE_CLOSING,
                                                   NULL, NULL), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(beforeCount, 1);
    ck_assert_uint_eq(afterCount, fail);
    ck_assert_uint_eq(head->state, fail ? UA_PUBSUBSTATE_ERROR : UA_PUBSUBSTATE_OPERATIONAL);
    ck_assert_uint_eq(transitionStatus, fail ? UA_STATUSCODE_BADCOMMUNICATIONERROR :
                                             UA_STATUSCODE_GOOD);
    if(wg) {
        ck_assert_uint_eq(wg->sendChannel == 0, fail);
        ck_assert_uint_eq(wg->publishCallbackId == 0, fail);
    } else {
        ck_assert_uint_eq(c->recvChannels.size, fail ? 0 : 1);
        if(fail)
            ck_assert_uint_eq(LIST_FIRST(&c->readerGroups)->head.state, UA_PUBSUBSTATE_PAUSED);
    }
    ck_assert_uint_eq(server->sessionStackDepth, 0);
    server->config.pubSubConfig.beforeStateChangeCallback = NULL;
    server->config.pubSubConfig.stateChangeCallback = NULL;
    UA_Server_disableAllPubSubComponents(server);
    ck_assert_uint_eq(c->recvChannels.size, 0);
    if(wg)
        ck_assert_uint_eq(wg->sendChannel, 0);
} END_TEST

/* Direct removal can close the transport before the state machine returns.
 * The outer call still owns the children, representation and final unlink. */
static size_t groupRemovals, writerRemovals;

static UA_StatusCode
vetoFirstWriter(UA_Server *s, UA_NodeId id, UA_PubSubComponentType type,
                UA_Boolean removing) {
    if(removing && type == UA_PUBSUBCOMPONENT_WRITERGROUP)
        groupRemovals++;
    if(removing && type == UA_PUBSUBCOMPONENT_DATASETWRITER && ++writerRemovals == 1)
        return UA_STATUSCODE_BADUSERACCESSDENIED;
    return UA_STATUSCODE_GOOD;
}

static UA_NodeId keepOperational;

static void
redirectDisable(UA_Server *s, UA_NodeId id, UA_PubSubState *target) {
    if(*target == UA_PUBSUBSTATE_DISABLED && UA_NodeId_equal(&id, &keepOperational))
        *target = UA_PUBSUBSTATE_OPERATIONAL;
}

/* A redirected disable never requested a close. Keep the whole subtree
 * available for a retry instead of waiting for a callback that cannot come. */
START_TEST(RemoveLiveConnectionRedirected) {
    testTransport("udp", NULL);
    ck_assert_uint_eq(loadReader(NULL, true, 0), UA_STATUSCODE_GOOD);
    UA_PubSubManager *psm = getPSM(server);
    UA_PubSubConnection *c = TAILQ_FIRST(&psm->connections);
    keepOperational = c->head.identifier;
    server->config.pubSubConfig.beforeStateChangeCallback = redirectDisable;
    UA_StatusCode res = UA_Server_removePubSubConnection(server, keepOperational);
    server->config.pubSubConfig.beforeStateChangeCallback = NULL;
    ck_assert_uint_eq(res, UA_STATUSCODE_BADINVALIDSTATE);
    ck_assert_ptr_eq(UA_PubSubConnection_find(psm, keepOperational), c);
    ck_assert_uint_eq(c->head.state, UA_PUBSUBSTATE_OPERATIONAL);
    ck_assert_uint_eq(c->recvChannels.size, 1);
    ck_assert_uint_eq(c->readerGroupsSize, 1);
    ck_assert_uint_eq(LIST_FIRST(&c->readerGroups)->readersCount, 1);
    ck_assert_uint_eq(UA_Server_removePubSubConnection(server, keepOperational),
                      UA_STATUSCODE_GOOD);
    assertEmptyFileConfig();
} END_TEST

/* Removed components that wait for the transport to close */
static size_t
openRemoved(const UA_PubSubManager *psm) {
    size_t count = 0;
    for(UA_PubSubComponentHead *h = psm->deleteList; h; h = h->nextDeleted) {
        if(h->componentType == UA_PUBSUBCOMPONENT_CONNECTION)
            count += ((UA_PubSubConnection*)h)->sendChannel != 0 ||
                ((UA_PubSubConnection*)h)->recvChannels.size > 0;
        else if(h->componentType == UA_PUBSUBCOMPONENT_WRITERGROUP)
            count += ((UA_WriterGroup*)h)->sendChannel != 0;
        else if(h->componentType == UA_PUBSUBCOMPONENT_READERGROUP)
            count += ((UA_ReaderGroup*)h)->recvChannels.size > 0;
    }
    return count;
}

START_TEST(RemoveLiveConnection) {
    uintptr_t pending = 0;
    UA_ConnectionManager *cm = testTransport("udp", _i ? &pending : NULL);
    ck_assert_uint_eq(loadReader(NULL, true, 0), UA_STATUSCODE_GOOD);
    UA_PubSubManager *psm = getPSM(server);
    UA_PubSubConnection *c = TAILQ_FIRST(&psm->connections);
    UA_NodeId id = c->head.identifier;
    ck_assert_uint_eq(c->recvChannels.size, 1);
    ck_assert_uint_eq(UA_Server_removePubSubConnection(server, id), UA_STATUSCODE_GOOD);
    if(_i == 1) {
        ck_assert_ptr_null(UA_PubSubConnection_find(psm, id));
        ck_assert_uint_eq(openRemoved(psm), 1);
        ck_assert_uint_ne(pending, 0);
        ck_assert_uint_eq(TestConnectionManager_inject(cm, pending, UA_CONNECTIONSTATE_CLOSING,
                                                       NULL, NULL), UA_STATUSCODE_GOOD);
    }
    assertEmptyFileConfig();
    UA_EventLoop *el = server->config.eventLoop;
    ck_assert_uint_eq(el->run(el, 0), UA_STATUSCODE_GOOD);
} END_TEST

static UA_StatusCode
countClose(UA_ConnectionManager *cm, uintptr_t channel) {
    unsigned *count = (unsigned*)TestConnectionManager_getContext(cm);
    (*count)++;
    return UA_STATUSCODE_GOOD;
}

/* The detached group and connection may finish in either order. Neither
 * callback may consult the other component, even to determine stop readiness. */
START_TEST(DetachedChannelsCloseIndependently) {
    UA_ConnectionManager *cm = testTransport("udp", NULL);
    ck_assert_uint_eq(loadReader(NULL, true, 0), UA_STATUSCODE_GOOD);
    UA_PubSubManager *psm = getPSM(server);
    UA_PubSubConnection *c = TAILQ_FIRST(&psm->connections);
    UA_WriterGroup *wg = addUnicastGroup(c);
    ck_assert_uint_eq(UA_Server_enableWriterGroup(server, wg->head.identifier), UA_STATUSCODE_GOOD);
    uintptr_t sharedSend = c->sendChannel;
    uintptr_t channels[] = {c->recvChannels.ids[0], wg->sendChannel};
    ck_assert_uint_ne(sharedSend, 0);
    ck_assert_uint_ne(channels[0], 0);
    ck_assert_uint_ne(channels[1], 0);
    unsigned closes = 0;
    TestConnectionManager_setContext(cm, &closes);
    cm->closeConnection = countClose;
    ck_assert_uint_eq(UA_Server_removePubSubConnection(server, c->head.identifier),
                      UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(psm->connectionsSize, 0);
    ck_assert_uint_eq(closes, 3);
    UA_Server_disableAllPubSubComponents(server);
    /* Both shared channels belong to one context. */
    ck_assert_uint_eq(openRemoved(psm), 2);
    ck_assert_uint_eq(TestConnectionManager_inject(cm, sharedSend, UA_CONNECTIONSTATE_CLOSING,
                                                   NULL, NULL), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(openRemoved(psm), 2);
    ck_assert_uint_eq(TestConnectionManager_inject(cm, channels[_i], UA_CONNECTIONSTATE_CLOSING,
                                                   NULL, NULL), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(openRemoved(psm), 1);
    ck_assert_uint_eq(psm->drv.state, UA_LIFECYCLESTATE_STOPPING);
    ck_assert_uint_eq(TestConnectionManager_inject(cm, channels[1 - _i], UA_CONNECTIONSTATE_CLOSING,
                                                   NULL, NULL), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(openRemoved(psm), 0);
    ck_assert_uint_eq(psm->drv.state, UA_LIFECYCLESTATE_STOPPED);
    TestConnectionManager_setContext(cm, NULL);
} END_TEST

START_TEST(RemoveLiveWriterGroup) {
    uintptr_t pending = 0;
    UA_ConnectionManager *cm = testTransport("udp", NULL);
    ck_assert_uint_eq(loadReader(NULL, true, 0), UA_STATUSCODE_GOOD);
    UA_PubSubManager *psm = getPSM(server);
    UA_PubSubConnection *c = TAILQ_FIRST(&psm->connections);
    UA_WriterGroup *wg = addUnicastGroup(c);
    UA_NodeId id = wg->head.identifier;
    UA_DataSetWriterConfig writer = {0};
    writer.name = UA_STRING("Heartbeat");
    writer.keyFrameCount = 1;
    UA_NodeId child;
    ck_assert_uint_eq(UA_Server_addDataSetWriter(server, id, UA_NODEID_NULL, &writer, &child),
                      UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(UA_Server_enableWriterGroup(server, id), UA_STATUSCODE_GOOD);
    ck_assert_uint_ne(wg->sendChannel, 0);
    /* Defer just the group's close, not validation or shared channels. */
    UA_StatusCode (*closeChannel)(UA_ConnectionManager*, uintptr_t) = cm->closeConnection;
    if(_i != 0) {
        TestConnectionManager_setContext(cm, &pending);
        cm->closeConnection = deferClose;
    }
    UA_NodeId caller;
    if(_i == 2) {
        ck_assert_uint_eq(UA_Server_createSession(server, &id, NULL, &caller), UA_STATUSCODE_GOOD);
        ck_assert_uint_eq(UA_Server_pushSession(server, &caller), UA_STATUSCODE_GOOD);
    }
    groupRemovals = writerRemovals = 0;
    server->config.pubSubConfig.componentLifecycleCallback = vetoFirstWriter;
    ck_assert_uint_eq(UA_Server_removeWriterGroup(server, id), UA_STATUSCODE_BADUSERACCESSDENIED);
    if(_i == 2) {
        ck_assert_uint_eq(UA_Server_popSession(server), UA_STATUSCODE_GOOD);
        ck_assert_uint_eq(UA_Server_closeSession(server, &caller), UA_STATUSCODE_GOOD);
    }
    /* A veto precedes shutdown for every caller. Only a fresh request
     * may retry it, even when the channel closes on a later iteration. */
    ck_assert_uint_eq(pending, 0);
    ck_assert_uint_ne(wg->sendChannel, 0);
    ck_assert_uint_eq(writerRemovals, 1);
    ck_assert_ptr_nonnull(UA_DataSetWriter_find(psm, child));
    if(_i == 2) {
        ck_assert_uint_eq(UA_Server_disableWriterGroup(server, id), UA_STATUSCODE_GOOD);
        ck_assert_uint_ne(pending, 0);
        ck_assert_uint_eq(TestConnectionManager_inject(cm, pending, UA_CONNECTIONSTATE_CLOSING,
                                                       NULL, NULL), UA_STATUSCODE_GOOD);
        pending = 0;
        ck_assert_uint_eq(writerRemovals, 1);
        writer.name = UA_STRING("Second");
        writer.dataSetWriterId = 2;
        ck_assert_uint_eq(UA_Server_addDataSetWriter(server, id, UA_NODEID_NULL, &writer, NULL),
                          UA_STATUSCODE_GOOD);
    }
    ck_assert_uint_eq(UA_Server_removeWriterGroup(server, id), UA_STATUSCODE_GOOD);
    cm->closeConnection = closeChannel;
    ck_assert_ptr_null(UA_WriterGroup_find(psm, id));
    ck_assert_ptr_null(UA_DataSetWriter_find(psm, child));
    if(_i == 1) {
        ck_assert_uint_ne(pending, 0);
        ck_assert_uint_eq(TestConnectionManager_inject(cm, pending, UA_CONNECTIONSTATE_CLOSING,
                                                       NULL, NULL), UA_STATUSCODE_GOOD);
    }
    ck_assert_uint_eq(groupRemovals, 2);
    ck_assert_uint_eq(writerRemovals, _i == 2 ? 3 : 2);
    ck_assert_uint_eq(openRemoved(psm), 0);
    server->config.pubSubConfig.componentLifecycleCallback = NULL;
    UA_Server_disableAllPubSubComponents(server);
} END_TEST

static void
addMqttReader(UA_NodeId *parent, UA_NodeId *id, UA_NodeId *child) {
    UA_NetworkAddressUrlDataType address = {
        UA_STRING_NULL, UA_STRING("opc.mqtt://localhost:1883")};
    UA_PubSubConnectionConfig connection = {0};
    connection.name = UA_STRING("Broker");
    connection.transportProfileUri = UA_STRING(
        "http://opcfoundation.org/UA-Profile/Transport/pubsub-mqtt-uadp");
    UA_Variant_setScalar(&connection.address, &address, &UA_TYPES[UA_TYPES_NETWORKADDRESSURLDATATYPE]);
    ck_assert_uint_eq(UA_Server_addPubSubConnection(server, &connection, parent),
                      UA_STATUSCODE_GOOD);
    UA_ReaderGroupConfig group = {0};
    group.name = UA_STRING("Topic");
    UA_BrokerDataSetReaderTransportDataType topic = {0};
    topic.queueName = UA_STRING("samples");
    UA_ExtensionObject_setValueNoDelete(&group.transportSettings, &topic,
        &UA_TYPES[UA_TYPES_BROKERDATASETREADERTRANSPORTDATATYPE]);
    ck_assert_uint_eq(UA_Server_addReaderGroup(server, *parent, &group, id), UA_STATUSCODE_GOOD);
    UA_DataSetReaderConfig reader = {0};
    reader.name = UA_STRING("Heartbeat");
    ck_assert_uint_eq(UA_Server_addDataSetReader(server, *id, &reader, child), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(UA_Server_enableAllPubSubComponents(server), UA_STATUSCODE_GOOD);
}

START_TEST(RemoveLiveReaderGroup) {
    uintptr_t pending = 0;
    UA_ConnectionManager *cm = testTransport("mqtt", _i ? &pending : NULL);
    UA_NodeId parent, id, child;
    addMqttReader(&parent, &id, &child);
    UA_PubSubManager *psm = getPSM(server);
    UA_ReaderGroup *rg = UA_ReaderGroup_find(psm, id);
    ck_assert_uint_eq(rg->recvChannels.size, 1);
    ck_assert_uint_eq(UA_Server_removeReaderGroup(server, id), UA_STATUSCODE_GOOD);
    ck_assert_ptr_null(UA_DataSetReader_find(psm, child));
    if(_i == 1) {
        ck_assert_ptr_null(UA_ReaderGroup_find(psm, id));
        ck_assert_uint_eq(UA_PubSubConnection_find(psm, parent)->readerGroupsSize, 0);
        UA_ByteString packet = UA_BYTESTRING("late");
        ck_assert_uint_eq(TestConnectionManager_inject(cm, pending, UA_CONNECTIONSTATE_ESTABLISHED,
                                                       NULL, &packet), UA_STATUSCODE_GOOD);
        ck_assert_uint_ne(pending, 0);
        ck_assert_uint_eq(TestConnectionManager_inject(cm, pending, UA_CONNECTIONSTATE_CLOSING,
                                                       NULL, NULL), UA_STATUSCODE_GOOD);
    }
    ck_assert_ptr_null(UA_ReaderGroup_find(psm, id));
    ck_assert_uint_eq(UA_PubSubConnection_find(psm, parent)->readerGroupsSize, 0);
} END_TEST

/* One open request can yield several channels. Fill all available slots,
 * then deliver one more. Only this last close may be deferred. */
static uintptr_t
exceedChannelLimit(UA_ConnectionManager *cm, uintptr_t first, size_t limit,
                   UA_Boolean deferred) {
    ck_assert_uint_ne(first, 0);
    UA_StatusCode (*closeChannel)(UA_ConnectionManager*, uintptr_t) = cm->closeConnection;
    uintptr_t pending = 0;
    for(size_t i = 1; i <= limit; i++) {
        uintptr_t id;
        ck_assert_uint_eq(TestConnectionManager_createSibling(cm, first, &id), UA_STATUSCODE_GOOD);
        if(i == limit && deferred) {
            TestConnectionManager_setContext(cm, &pending);
            cm->closeConnection = deferClose;
        }
        ck_assert_uint_eq(TestConnectionManager_inject(cm, id, UA_CONNECTIONSTATE_ESTABLISHED,
                                                       NULL, NULL), UA_STATUSCODE_GOOD);
        if(i == limit && deferred)
            ck_assert_uint_eq(pending, id);
        else
            ck_assert_uint_eq(TestConnectionManager_getCounters(cm, id, NULL, NULL),
                              i == limit ? UA_STATUSCODE_BADNOTFOUND : UA_STATUSCODE_GOOD);
    }
    cm->closeConnection = closeChannel;
    TestConnectionManager_setContext(cm, NULL);
    return pending;
}

/* Once the accepted channels have closed, the rejected ones must have
 * no access to the former component, even for their final notification. */
static void
finishRejectedChannel(UA_ConnectionManager *cm, uintptr_t pending) {
    if(!pending)
        return;
    UA_ByteString packet = UA_BYTESTRING("late");
    ck_assert_uint_eq(TestConnectionManager_inject(cm, pending, UA_CONNECTIONSTATE_ESTABLISHED,
                                                   NULL, &packet), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(TestConnectionManager_inject(cm, pending, UA_CONNECTIONSTATE_CLOSING,
                                                   NULL, NULL), UA_STATUSCODE_GOOD);
}

START_TEST(RejectExcessUdpChannels) {
    UA_ConnectionManager *cm = testTransport("udp", NULL);
    ck_assert_uint_eq(loadReader(NULL, true, 0), UA_STATUSCODE_GOOD);
    UA_PubSubManager *psm = getPSM(server);
    UA_PubSubConnection *c = TAILQ_FIRST(&psm->connections);
    UA_WriterGroup *wg = addUnicastGroup(c);
    ck_assert_uint_eq(UA_Server_enableWriterGroup(server, wg->head.identifier), UA_STATUSCODE_GOOD);
    uintptr_t sharedSend = c->sendChannel, groupSend = wg->sendChannel;
    uintptr_t recv = exceedChannelLimit(cm, c->recvChannels.ids[0], UA_PUBSUB_MAXCHANNELS, _i != 0);
    uintptr_t send = exceedChannelLimit(cm, sharedSend, 1, _i != 0);
    uintptr_t group = exceedChannelLimit(cm, groupSend, 1, _i != 0);
    ck_assert_uint_eq(c->recvChannels.size, UA_PUBSUB_MAXCHANNELS);
    ck_assert_uint_eq(c->sendChannel, sharedSend);
    ck_assert_uint_eq(wg->sendChannel, groupSend);
    ck_assert_uint_eq(UA_Server_removePubSubConnection(server, c->head.identifier),
                      UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(openRemoved(psm), 0);
    ck_assert_uint_eq(psm->connectionsSize, 0);
    finishRejectedChannel(cm, recv);
    finishRejectedChannel(cm, send);
    finishRejectedChannel(cm, group);
} END_TEST

START_TEST(RejectExcessReaderGroupChannels) {
    UA_ConnectionManager *cm = testTransport("mqtt", NULL);
    UA_NodeId parent, id, child;
    addMqttReader(&parent, &id, &child);
    UA_PubSubManager *psm = getPSM(server);
    UA_ReaderGroup *rg = UA_ReaderGroup_find(psm, id);
    uintptr_t pending = exceedChannelLimit(cm, rg->recvChannels.ids[0],
                                            UA_PUBSUB_MAXCHANNELS, _i != 0);
    ck_assert_uint_eq(rg->recvChannels.size, UA_PUBSUB_MAXCHANNELS);
    ck_assert_uint_eq(UA_Server_removeReaderGroup(server, id), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(openRemoved(psm), 0);
    ck_assert_ptr_null(UA_ReaderGroup_find(psm, id));
    finishRejectedChannel(cm, pending);
} END_TEST

START_TEST(ReaderActivationWaitsForTransportClose) {
    uintptr_t pending = 0;
    UA_ConnectionManager *cm = testTransport("udp", &pending);
    /* A failed reader leaves the connection running until explicit removal. */
    UA_PubSubManager *psm = getPSM(server);
    ck_assert_uint_eq(loadReader(NULL, true, true), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(psm->drv.state, UA_LIFECYCLESTATE_STARTED);
    ck_assert_uint_eq(pending, 0);
    UA_PubSubConnection *original = TAILQ_FIRST(&psm->connections);
    ck_assert_uint_eq(original->recvChannels.size, 1);
    UA_ReaderGroup *group = LIST_FIRST(&original->readerGroups);
    ck_assert_uint_eq(LIST_FIRST(&group->readers)->head.state, UA_PUBSUBSTATE_ERROR);
    ck_assert_uint_eq(UA_Server_removePubSubConnection(server, original->head.identifier),
                      UA_STATUSCODE_GOOD);
    UA_Server_disableAllPubSubComponents(server);
    ck_assert_uint_eq(psm->drv.state, UA_LIFECYCLESTATE_STOPPING);
    ck_assert_uint_ne(pending, 0);
    assertEmptyFileConfig();
    ck_assert_uint_eq(openRemoved(psm), 1);
    ck_assert_uint_eq(loadReader(NULL, true, false), UA_STATUSCODE_BADINVALIDSTATE);
    ck_assert_uint_eq(psm->drv.state, UA_LIFECYCLESTATE_STOPPING);
    ck_assert_uint_eq(TestConnectionManager_inject(cm, pending, UA_CONNECTIONSTATE_CLOSING,
                                                   NULL, NULL), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(psm->drv.state, UA_LIFECYCLESTATE_STOPPED);

    assertEmptyFileConfig();

    /* Loading is possible again once the channel has closed. */
    pending = 0;
    ck_assert_uint_eq(loadReader(NULL, true, false), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(psm->drv.state, UA_LIFECYCLESTATE_STARTED);
    ck_assert_uint_eq(psm->connectionsSize, 1);
    UA_PubSubConnection *c = TAILQ_FIRST(&psm->connections);
    ck_assert_ptr_nonnull(c);
    ck_assert_uint_eq(c->recvChannels.size, 1);
    UA_ReaderGroup *rg = LIST_FIRST(&c->readerGroups);
    ck_assert_ptr_nonnull(rg);
    UA_DataSetReader *dsr = LIST_FIRST(&rg->readers);
    ck_assert_ptr_nonnull(dsr);
    ck_assert_uint_eq(dsr->head.state, UA_PUBSUBSTATE_PREOPERATIONAL);

    UA_Server_disableAllPubSubComponents(server);
    ck_assert_uint_eq(TestConnectionManager_inject(cm, pending, UA_CONNECTIONSTATE_CLOSING,
                                                   NULL, NULL), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(psm->drv.state, UA_LIFECYCLESTATE_STOPPED);
    TestConnectionManager_setContext(cm, NULL);
} END_TEST

static void
shutdownOnReaderError(UA_Server *s, UA_NodeId id, UA_PubSubState state,
                      UA_StatusCode reason) {
    if(state != UA_PUBSUBSTATE_ERROR)
        return;
    UA_Session *session = currentSession(s);
    ck_assert_ptr_ne(session, &s->adminSession);
    ck_assert_uint_eq(UA_Server_run_shutdown_async(s), UA_LIFECYCLESTATE_STOPPING);
    /* Shutdown closed the session but the active stack still pins it. */
    ck_assert_ptr_eq(currentSession(s), session);
    ck_assert_uint_eq(session->state, UA_SESSIONSTATE_CLOSED);
}

START_TEST(ShutdownWithComponentSession) {
    uintptr_t pending = 0;
    UA_ConnectionManager *cm = testTransport("udp", &pending);
    ck_assert_uint_eq(loadReader(NULL, true, false), UA_STATUSCODE_GOOD);
    UA_PubSubManager *psm = getPSM(server);
    UA_PubSubConnection *c = TAILQ_FIRST(&psm->connections);
    UA_ReaderGroup *rg = LIST_FIRST(&c->readerGroups);
    UA_DataSetReader *dsr = LIST_FIRST(&rg->readers);
    UA_NodeId *id = &c->config.sessionId;
    ck_assert_uint_eq(UA_Server_createSession(server, NULL, NULL, id), UA_STATUSCODE_GOOD);

    if(_i == 0) {
        ck_assert_uint_eq(UA_Server_closeSession(server, id), UA_STATUSCODE_GOOD);
    } else if(_i == 1) {
        lockServer(server);
        UA_Session *s = getSessionById(server, id);
        ck_assert_ptr_nonnull(s);
        s->validTill = UA_INT64_MIN;
        unlockServer(server);
    } else {
        server->config.pubSubConfig.stateChangeCallback = shutdownOnReaderError;
        lockServer(server);
        ck_assert_uint_eq(UA_DataSetReader_setPubSubState(psm, dsr, UA_PUBSUBSTATE_ERROR,
                                                      UA_STATUSCODE_BADTIMEOUT), UA_STATUSCODE_GOOD);
        unlockServer(server);
        server->config.pubSubConfig.stateChangeCallback = NULL;
        ck_assert_uint_eq(UA_Server_getLifecycleState(server), UA_LIFECYCLESTATE_STOPPING);
    }

    if(_i < 2) {
        observedConnection = c->head.identifier;
        expectedConnectionSession = server->adminSession.sessionId;
        beforeCount = afterCount = 0;
        server->config.pubSubConfig.beforeStateChangeCallback = beforeConnectionTransition;
        server->config.pubSubConfig.stateChangeCallback = afterConnectionTransition;
    }
    ck_assert_uint_eq(UA_Server_run_shutdown_async(server), UA_LIFECYCLESTATE_STOPPING);
    if(_i < 2) {
        server->config.pubSubConfig.beforeStateChangeCallback = NULL;
        server->config.pubSubConfig.stateChangeCallback = NULL;
        ck_assert_uint_eq(beforeCount, 1);
        ck_assert_uint_eq(afterCount, 1);
    }
    ck_assert_uint_eq(server->sessionStackDepth, 0);
    ck_assert_uint_eq(server->sessionCount, 0);
    ck_assert_uint_eq(psm->drv.state, UA_LIFECYCLESTATE_STOPPING);
    ck_assert_uint_eq(dsr->head.state, UA_PUBSUBSTATE_DISABLED);
    ck_assert_uint_eq(rg->head.state, UA_PUBSUBSTATE_DISABLED);
    ck_assert_uint_eq(c->head.state, UA_PUBSUBSTATE_DISABLED);
    ck_assert_uint_ne(pending, 0);

    /* Deliver the last close after the assigned session is gone. */
    ck_assert_uint_eq(TestConnectionManager_inject(cm, pending, UA_CONNECTIONSTATE_CLOSING,
                                                   NULL, NULL), UA_STATUSCODE_GOOD);
    TestConnectionManager_setContext(cm, NULL);
    ck_assert_uint_eq(psm->drv.state, UA_LIFECYCLESTATE_STOPPED);
    ck_assert_uint_eq(UA_Server_run_shutdown(server), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(server->sessionCleanupPending, 0);
} END_TEST

#ifdef UA_ENABLE_PUBSUB_INFORMATIONMODEL
START_TEST(RootEnableBeforeStartup) {
    server = UA_Server_newForUnitTest();
    ck_assert_ptr_nonnull(server);
    server->config.tcpEnabled = false;
    UA_EventLoop *el = server->config.eventLoop;
    UA_PubSubManager *psm = getPSM(server);
    UA_NodeId enable = UA_NS0ID(PUBSUBSTATUSTYPE_ENABLE);
    if(_i == 0) {
        /* An already enabled file waits for a fresh EventLoop. */
        loadStartupConfig(true, true, true);
        assertRootState(UA_PUBSUBSTATE_PAUSED);
        ck_assert_uint_eq(callConfigurationMethod(enable, NULL), UA_STATUSCODE_BADINVALIDSTATE);
        UA_PubSubConnection *c = TAILQ_FIRST(&psm->connections);
        ck_assert_uint_eq(c->head.state, UA_PUBSUBSTATE_PAUSED);
        ck_assert_uint_eq(c->sendChannel, 0);
        ck_assert_uint_eq(UA_Server_run_startup(server), UA_STATUSCODE_GOOD);
        ck_assert_uint_eq(c->head.state, UA_PUBSUBSTATE_OPERATIONAL);
        ck_assert_uint_ne(c->sendChannel, 0);
    } else {
        /* One explicit enable starts the manager once transports are ready.
         * Unlike enable-all, it leaves disabled components alone. */
        if(_i == 1)
            ck_assert_uint_eq(el->start(el), UA_STATUSCODE_GOOD);
        loadStartupConfig(false, true, true);
        assertRootState(UA_PUBSUBSTATE_DISABLED);
        ck_assert_uint_eq(callConfigurationMethod(enable, NULL), UA_STATUSCODE_GOOD);
        assertRootState(_i == 1 ? UA_PUBSUBSTATE_OPERATIONAL : UA_PUBSUBSTATE_PAUSED);
        ck_assert_uint_eq(callConfigurationMethod(enable, NULL), UA_STATUSCODE_BADINVALIDSTATE);
        ck_assert_uint_eq(UA_Server_run_startup(server), UA_STATUSCODE_GOOD);
        ck_assert_uint_eq(psm->drv.state, UA_LIFECYCLESTATE_STARTED);
        ck_assert_uint_eq(TAILQ_FIRST(&psm->connections)->head.state, UA_PUBSUBSTATE_DISABLED);
    }
    assertRootState(UA_PUBSUBSTATE_OPERATIONAL);
    teardown();
} END_TEST
#endif

int main(void) {
    Suite *s = suite_create("PubSub activation");

    TCase *tc_startup = tcase_create("Before startup");
    tcase_add_loop_test(tc_startup, FileConfigurationBeforeStartup, 0, 5);
    tcase_add_loop_test(tc_startup, EmptyFileBeforeStartup, 0, 4);
    tcase_add_loop_test(tc_startup, GlobalEnableSurvivesRestart, 0, 2);
#ifdef UA_ENABLE_PUBSUB_INFORMATIONMODEL
    tcase_add_loop_test(tc_startup, RootEnableBeforeStartup, 0, 3);
#endif
    suite_add_tcase(s, tc_startup);

    TCase *tc_validation = tcase_create("Activation and transport");
    tcase_add_checked_fixture(tc_validation, setupFileValidation, teardown);
    tcase_add_loop_test(tc_validation, FileConfigurationActivation, 0, 5);
    tcase_add_loop_test(tc_validation, OverrideFileActivation, 0, 2);
    tcase_add_test(tc_validation, FileReaderLifecycleMapping);
    tcase_add_loop_test(tc_validation, ReaderActivationPreservesTarget, 0, 2);
    tcase_add_loop_test(tc_validation, ReaderActivationReportsFailure, 0, 2);
    tcase_add_loop_test(tc_validation, SynchronousTransportTransition, 0, 4);
    tcase_add_loop_test(tc_validation, UnexpectedChannelClose, 0, 4);
    tcase_add_test(tc_validation, RemoveLiveConnectionRedirected);
    tcase_add_loop_test(tc_validation, RemoveLiveConnection, 0, 2);
    tcase_add_loop_test(tc_validation, RemoveLiveReaderGroup, 0, 2);
    tcase_add_loop_test(tc_validation, RejectExcessUdpChannels, 0, 2);
    tcase_add_loop_test(tc_validation, RejectExcessReaderGroupChannels, 0, 2);
    tcase_add_loop_test(tc_validation, DetachedChannelsCloseIndependently, 0, 2);
    tcase_add_loop_test(tc_validation, RemoveLiveWriterGroup, 0, 3);
    tcase_add_test(tc_validation, ReaderActivationWaitsForTransportClose);
    tcase_add_loop_test(tc_validation, ShutdownWithComponentSession, 0, 3);
    suite_add_tcase(s, tc_validation);

    SRunner *sr = srunner_create(s);
    srunner_set_fork_status(sr, CK_NOFORK);
    srunner_run_all(sr, CK_NORMAL);
    int number_failed = srunner_ntests_failed(sr);
    srunner_free(sr);
    return (number_failed == 0) ? EXIT_SUCCESS : EXIT_FAILURE;
}
