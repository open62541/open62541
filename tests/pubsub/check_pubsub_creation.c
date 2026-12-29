/* This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/. */

#include "pubsub_publisher_fixture.h"

static UA_Boolean
denyAnyRemoval(UA_Server *s, UA_AccessControl *ac, const UA_NodeId *sessionId, void *context,
               const UA_DeleteNodesItem *item) {
    return false;
}

static UA_Boolean activateBeforeVeto;

static UA_StatusCode
vetoCreation(UA_Server *s, const UA_NodeId id, const UA_PubSubComponentType component,
             UA_Boolean removing) {
    if(!removing && activateBeforeVeto && component == UA_PUBSUBCOMPONENT_DATASETWRITER)
        ck_assert_uint_eq(UA_Server_enableDataSetWriter(s, id), UA_STATUSCODE_BADINVALIDSTATE);
    return removing ? UA_STATUSCODE_GOOD : UA_STATUSCODE_BADINVALIDSTATE;
}

#ifdef UA_ENABLE_PUBSUB_INFORMATIONMODEL
/* A denied initial link and a lifecycle veto must both unregister the
 * newly created reader, even without permission to delete its nodes. */
START_TEST(ReaderCreationRollback) {
    UA_NodeId group = readerGroup->head.identifier;
    ck_assert_uint_eq(UA_Server_disableReaderGroup(server, group), UA_STATUSCODE_GOOD);
    addStandalone("standalone", UA_NODEID_NULL);
    UA_NodeId id = UA_NODEID_NULL;
    UA_NodeId caller = newSession();
    size_t before = readerGroup->readersCount;
    UA_DataSetReaderConfig config = {0};
    config.name = UA_STRING("late");
    if(_i != 1)
        config.linkedStandaloneSubscribedDataSetName = UA_STRING("standalone");
    else {
        config = reader->config;
        config.name = UA_STRING("late");
        server->config.pubSubConfig.componentLifecycleCallback = vetoCreation;
    }
    if(_i != 2)
        server->config.accessControl.allowDeleteNode = denyAnyRemoval;
    ck_assert_uint_eq(UA_Server_pushSession(server, &caller), UA_STATUSCODE_GOOD);
    UA_StatusCode res = UA_Server_addDataSetReader(server, group, &config, &id);
    ck_assert_uint_eq(UA_Server_popSession(server), UA_STATUSCODE_GOOD);
    server->config.pubSubConfig.componentLifecycleCallback = NULL;
    UA_RelativePathElement e = {UA_NS0ID(HASDATASETREADER), false, false,
                                UA_QUALIFIEDNAME(0, "late")};
    UA_BrowsePath path = {group, {1, &e}};
    UA_BrowsePathResult browse = UA_Server_translateBrowsePathToNodeIds(server, &path);
    UA_NodeId child = browse.targetsSize ? browse.targets[0].targetId.nodeId : UA_NODEID_NULL;
    UA_DataSetReaderConfig found;
    UA_StatusCode lookup = UA_Server_getDataSetReaderConfig(server, child, &found);
    if(lookup == UA_STATUSCODE_GOOD)
        UA_DataSetReaderConfig_clear(&found);
    ck_assert_uint_eq(lookup, _i == 2 ? UA_STATUSCODE_GOOD : UA_STATUSCODE_BADNOTFOUND);
    ck_assert_uint_eq(res, _i == 0   ? UA_STATUSCODE_BADUSERACCESSDENIED
                           : _i == 1 ? UA_STATUSCODE_BADINVALIDSTATE
                                     : UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(readerGroup->readersCount, before + (_i == 2));
    ck_assert_uint_eq(browse.targetsSize, _i == 2 ? 1 : 0);
    ck_assert_uint_eq(UA_NodeId_isNull(&id), _i != 2);
    UA_BrowsePathResult_clear(&browse);
} END_TEST
#endif

static UA_StatusCode
addReaderGroup(UA_Server *s, UA_PubSubConnection *c, UA_NodeId *id) {
    UA_ReaderGroupConfig gc = {0};
    gc.name = UA_STRING("lateGroup");
    return UA_Server_addReaderGroup(s, c->head.identifier, &gc, id);
}

/* Validation must not establish a channel. Only the operational connection
 * may open one, after its first group in that direction is attached. */
static UA_StatusCode
validateOnly(UA_ConnectionManager *cm, const UA_KeyValueMap *params, void *application,
             void *context, UA_ConnectionManager_connectionCallback callback) {
    const UA_Boolean *validate = (const UA_Boolean*)UA_KeyValueMap_getScalar(
        params, UA_QUALIFIEDNAME(0, "validate"), &UA_TYPES[UA_TYPES_BOOLEAN]);
    return validate && *validate ? UA_STATUSCODE_GOOD : UA_STATUSCODE_BADCOMMUNICATIONERROR;
}

static UA_PubSubConnection *
emptyOperationalConnection(UA_Boolean failOpen) {
    UA_ConnectionManager *cm = TestConnectionManager_new("udp", NULL);
    ck_assert_ptr_nonnull(cm);
    UA_EventLoop *el = server->config.eventLoop;
    ck_assert_uint_eq(el->registerEventSource(el, &cm->eventSource), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(el->start(el), UA_STATUSCODE_GOOD);
    UA_PubSubManager *psm = getPSM(server);
    lockServer(server);
    UA_StatusCode res = psm->drv.start(&psm->drv);
    unlockServer(server);
    ck_assert_uint_eq(res, UA_STATUSCODE_GOOD);
    TestConnectionManager_CallbackOverloads saved = {0};
    saved.openConnection = cm->openConnection;
    cm->openConnection = validateOnly;
    UA_PubSubConnectionConfig cc = readerGroup->linkedConnection->config;
    cc.name = UA_STRING("Late groups");
    cc.enabled = true;
    UA_NodeId id;
    ck_assert_uint_eq(UA_Server_addPubSubConnection(server, &cc, &id), UA_STATUSCODE_GOOD);
    if(!failOpen)
        cm->openConnection = saved.openConnection;
    UA_PubSubConnection *c = UA_PubSubConnection_find(getPSM(server), id);
    ck_assert_ptr_nonnull(c);
    ck_assert_ptr_eq(c->cm, cm);
    ck_assert_uint_eq(c->head.state, UA_PUBSUBSTATE_OPERATIONAL);
    ck_assert_uint_eq(c->sendChannel, 0);
    ck_assert_uint_eq(c->recvChannels.size, 0);
    return c;
}

static UA_NodeId observedConnection;
static unsigned connectionRefreshes;

static void
countConnectionRefresh(UA_Server *s, const UA_NodeId id, UA_PubSubState *target) {
    if(UA_NodeId_equal(&id, &observedConnection))
        connectionRefreshes++;
}

START_TEST(EnableGroupsAfterAttachment) {
    UA_PubSubConnection *c = emptyOperationalConnection(false);
    observedConnection = c->head.identifier;
    connectionRefreshes = 0;
    server->config.pubSubConfig.beforeStateChangeCallback = countConnectionRefresh;
    UA_NodeId w, r;
    UA_WriterGroupConfig wg = {0};
    wg.name = UA_STRING("Late writer group");
    wg.publishingInterval = 100;
    UA_UadpWriterGroupMessageDataType settings = {0};
    settings.networkMessageContentMask = UA_UADPNETWORKMESSAGECONTENTMASK_PAYLOADHEADER;
    UA_ExtensionObject_setValueNoDelete(&wg.messageSettings, &settings,
        &UA_TYPES[UA_TYPES_UADPWRITERGROUPMESSAGEDATATYPE]);
    ck_assert_uint_eq(UA_Server_addWriterGroup(server, c->head.identifier, &wg, &w),
                      UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(connectionRefreshes, 1);
    ck_assert_uint_ne(c->sendChannel, 0);
    ck_assert_uint_eq(c->recvChannels.size, 0);
    ck_assert_uint_eq(addReaderGroup(server, c, &r), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(connectionRefreshes, 2);
    ck_assert_uint_eq(c->recvChannels.size, 1);
    ck_assert_uint_eq(LIST_FIRST(&c->writerGroups)->head.state, UA_PUBSUBSTATE_DISABLED);
    ck_assert_uint_eq(LIST_FIRST(&c->readerGroups)->head.state, UA_PUBSUBSTATE_DISABLED);

    /* Enable the groups later and deliver an encoded heartbeat over the
     * two shared channels, without another connection enable. */
    UA_DataSetWriterConfig writer = {0};
    writer.name = UA_STRING("Heartbeat");
    writer.dataSetWriterId = 17;
    writer.keyFrameCount = 1;
    writer.enabled = true;
    ck_assert_uint_eq(UA_Server_addDataSetWriter(server, w, UA_NODEID_NULL, &writer, NULL),
                      UA_STATUSCODE_GOOD);
    UA_DataSetReaderConfig rc = {0};
    rc.name = UA_STRING("Heartbeat reader");
    rc.dataSetWriterId = writer.dataSetWriterId;
    rc.enabled = true;
    UA_NodeId id;
    ck_assert_uint_eq(UA_Server_addDataSetReader(server, r, &rc, &id), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(UA_Server_enableReaderGroup(server, r), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(UA_Server_enableWriterGroup(server, w), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(UA_Server_triggerWriterGroupPublish(server, w), UA_STATUSCODE_GOOD);
    const UA_ByteString *packet = TestConnectionManager_getLastSent(c->cm);
    ck_assert_ptr_nonnull(packet);
    ck_assert_uint_gt(packet->length, 0);
    ck_assert_uint_eq(TestConnectionManager_inject(c->cm, c->recvChannels.ids[0],
                      UA_CONNECTIONSTATE_ESTABLISHED, NULL, packet), UA_STATUSCODE_GOOD);
    UA_PubSubState state;
    ck_assert_uint_eq(UA_Server_getDataSetReaderState(server, id, &state), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(state, UA_PUBSUBSTATE_OPERATIONAL);
    ck_assert_uint_eq(connectionRefreshes, 2);

    ck_assert_uint_eq(UA_Server_removeWriterGroup(server, w), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(UA_Server_removeReaderGroup(server, r), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(connectionRefreshes, 2);
    server->config.pubSubConfig.beforeStateChangeCallback = NULL;
    UA_Server_disableAllPubSubComponents(server);
} END_TEST

START_TEST(KeepGroupOnSharedChannelFailure) {
    UA_PubSubConnection *c = emptyOperationalConnection(true);
    UA_NodeId id = UA_NODEID_NULL;
    UA_WriterGroupConfig wg = {0};
    wg.name = UA_STRING("Registered group");
    wg.publishingInterval = 100;
    UA_StatusCode res = _i ? addReaderGroup(server, c, &id) :
        UA_Server_addWriterGroup(server, c->head.identifier, &wg, &id);
    ck_assert_uint_eq(res, UA_STATUSCODE_GOOD);
    ck_assert(!UA_NodeId_isNull(&id));
    ck_assert_uint_eq(c->head.state, UA_PUBSUBSTATE_ERROR);
    ck_assert_uint_eq(c->writerGroupsSize, _i ? 0 : 1);
    ck_assert_uint_eq(c->readerGroupsSize, _i ? 1 : 0);
    UA_PubSubComponentHead *group = UA_PubSubComponent_find(getPSM(server), &id);
    ck_assert_ptr_nonnull(group);
    ck_assert_uint_eq(group->state, UA_PUBSUBSTATE_DISABLED);
    ck_assert_uint_eq(UA_Server_enablePubSubConnection(server, c->head.identifier),
                      UA_STATUSCODE_BADCOMMUNICATIONERROR);
    UA_Server_disableAllPubSubComponents(server);
} END_TEST

#ifdef UA_ENABLE_PUBSUB_INFORMATIONMODEL
/* The group alone is valid. Only the nested writer or reader fails.
 * The existing connection must not attempt to open a shared channel. */
START_TEST(RejectedSubtreeLeavesTransportAlone) {
    UA_Boolean reader = (_i % 2 != 0);
    UA_Boolean failOpen = (_i >= 2);
    UA_PubSubConnection *c = emptyOperationalConnection(failOpen);
    observedConnection = c->head.identifier;
    connectionRefreshes = 0;
    server->config.pubSubConfig.beforeStateChangeCallback = countConnectionRefresh;
    UA_Variant input;
    UA_CallMethodRequest request = {0};
    request.objectId = c->head.identifier;
    request.inputArgumentsSize = 1;
    request.inputArguments = &input;
    UA_WriterGroupDataType wg = {0};
    UA_ReaderGroupDataType rg = {0};
    UA_DataSetWriterDataType writer = {0};
    UA_DataSetReaderDataType child = {0};
    UA_StandaloneSubscribedDataSetRefDataType ref = {0};
    if(!reader) {
        writer.name = UA_STRING("Writer");
        writer.dataSetName = UA_STRING("Missing source");
        writer.keyFrameCount = 1;
        wg.name = UA_STRING("Writers");
        wg.publishingInterval = 100;
        wg.dataSetWriters = &writer;
        wg.dataSetWritersSize = 1;
        UA_Variant_setScalar(&input, &wg, &UA_TYPES[UA_TYPES_WRITERGROUPDATATYPE]);
        request.methodId = UA_NS0ID(PUBSUBCONNECTIONTYPE_ADDWRITERGROUP);
    } else {
        child.name = UA_STRING("Reader");
        ref.dataSetName = UA_STRING("Missing target");
        UA_ExtensionObject_setValueNoDelete(&child.subscribedDataSet, &ref,
            &UA_TYPES[UA_TYPES_STANDALONESUBSCRIBEDDATASETREFDATATYPE]);
        rg.name = UA_STRING("Readers");
        rg.dataSetReaders = &child;
        rg.dataSetReadersSize = 1;
        UA_Variant_setScalar(&input, &rg, &UA_TYPES[UA_TYPES_READERGROUPDATATYPE]);
        request.methodId = UA_NS0ID(PUBSUBCONNECTIONTYPE_ADDREADERGROUP);
    }
    UA_CallMethodResult result = UA_Server_call(server, &request);
    UA_StatusCode status = result.statusCode;
    UA_CallMethodResult_clear(&result);
    server->config.pubSubConfig.beforeStateChangeCallback = NULL;
    ck_assert_uint_eq(status, UA_STATUSCODE_BADNOTFOUND);
    ck_assert_uint_eq(connectionRefreshes, 0);
    ck_assert_uint_eq(c->head.state, UA_PUBSUBSTATE_OPERATIONAL);
    ck_assert_uint_eq(c->writerGroupsSize + c->readerGroupsSize, 0);
    ck_assert_uint_eq(c->sendChannel, 0);
    ck_assert_uint_eq(c->recvChannels.size, 0);
    UA_Server_disableAllPubSubComponents(server);
} END_TEST
#endif

static UA_StatusCode
rejectActivation(UA_Server *s, UA_NodeId id, void *context,
                 UA_PubSubState *state, UA_PubSubState target) {
    if(target != UA_PUBSUBSTATE_OPERATIONAL) {
        *state = target;
        return UA_STATUSCODE_GOOD;
    }
    *state = UA_PUBSUBSTATE_ERROR;
    return UA_STATUSCODE_BADRESOURCEUNAVAILABLE;
}

/* The shared channel outlives the last group, even after a failed
 * activation. The next group reuses it without opening a new one. */
START_TEST(SharedChannelLifetime) {
    UA_PubSubConnection *c = emptyOperationalConnection(false);
    UA_Boolean send = (_i < 2);
    UA_Boolean reject = (_i % 2 != 0);
    UA_NodeId id = UA_NODEID_NULL;
    uintptr_t channel = 0;
    for(unsigned i = 0; i < 2; i++) {
        UA_StatusCode res;
        if(send) {
            UA_WriterGroupConfig wg = {0};
            wg.name = UA_STRING("Shared sender");
            wg.publishingInterval = 100;
            wg.enabled = reject;
            wg.customStateMachine = reject ? rejectActivation : NULL;
            res = UA_Server_addWriterGroup(server, c->head.identifier, &wg, &id);
        } else {
            UA_ReaderGroupConfig rg = {0};
            rg.name = UA_STRING("Shared receiver");
            rg.enabled = reject;
            rg.customStateMachine = reject ? rejectActivation : NULL;
            res = UA_Server_addReaderGroup(server, c->head.identifier, &rg, &id);
        }
        ck_assert_uint_eq(res, UA_STATUSCODE_GOOD);
        UA_PubSubComponentHead *group = UA_PubSubComponent_find(getPSM(server), &id);
        ck_assert_ptr_nonnull(group);
        ck_assert_uint_eq(group->state, reject ? UA_PUBSUBSTATE_ERROR : UA_PUBSUBSTATE_DISABLED);
        reject = false;
        res = send ? UA_Server_removeWriterGroup(server, id) :
            UA_Server_removeReaderGroup(server, id);
        ck_assert_uint_eq(res, UA_STATUSCODE_GOOD);
        ck_assert_uint_eq(c->writerGroupsSize + c->readerGroupsSize, 0);
        ck_assert_uint_eq(c->recvChannels.size, send ? 0 : 1);
        uintptr_t current = send ? c->sendChannel : c->recvChannels.ids[0];
        ck_assert_uint_ne(current, 0);
        if(i > 0)
            ck_assert_uint_eq(current, channel);
        channel = current;
        c->cm->openConnection = validateOnly; /* No further opens can succeed. */
    }
    ck_assert_uint_eq(UA_Server_disablePubSubConnection(server, c->head.identifier),
                      UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(c->sendChannel, 0);
    ck_assert_uint_eq(c->recvChannels.size, 0);
    UA_Server_disableAllPubSubComponents(server);
} END_TEST

/* Every native add returns a usable id even when automatic activation
 * fails. Explicit enable still returns the state machine's error. */
START_TEST(NativeActivationFailure) {
    UA_PubSubManager *psm = getPSM(server);
    UA_PubSubConnection *c = readerGroup->linkedConnection;
    UA_WriterGroup *wg = createPublisher(0, 0);
    wg->head.state = UA_PUBSUBSTATE_DISABLED;
    readerGroup->head.state = UA_PUBSUBSTATE_DISABLED;
    UA_NodeId id = UA_NODEID_NULL;
    UA_NodeId caller = newSession();
    ck_assert_uint_eq(UA_Server_pushSession(server, &caller), UA_STATUSCODE_GOOD);
    UA_StatusCode res;
    switch((UA_PubSubComponentType)_i) {
    case UA_PUBSUBCOMPONENT_CONNECTION: {
        UA_PubSubConnectionConfig config = c->config;
        config.name = UA_STRING("Rejected connection");
        config.enabled = true;
        config.customStateMachine = rejectActivation;
        res = UA_Server_addPubSubConnection(server, &config, &id);
        break;
    }
    case UA_PUBSUBCOMPONENT_WRITERGROUP: {
        UA_WriterGroupConfig config = wg->config;
        config.name = UA_STRING("Rejected writers");
        config.enabled = true;
        config.customStateMachine = rejectActivation;
        res = UA_Server_addWriterGroup(server, c->head.identifier, &config, &id);
        break;
    }
    case UA_PUBSUBCOMPONENT_DATASETWRITER: {
        UA_DataSetWriterConfig config = {0};
        config.name = UA_STRING("Rejected writer");
        config.keyFrameCount = 1;
        config.enabled = true;
        config.customStateMachine = rejectActivation;
        res = UA_Server_addDataSetWriter(server, wg->head.identifier, UA_NODEID_NULL,
                                         &config, &id);
        break;
    }
    case UA_PUBSUBCOMPONENT_READERGROUP: {
        UA_ReaderGroupConfig config = {0};
        config.name = UA_STRING("Rejected readers");
        config.enabled = true;
        config.customStateMachine = rejectActivation;
        res = UA_Server_addReaderGroup(server, c->head.identifier, &config, &id);
        break;
    }
    case UA_PUBSUBCOMPONENT_DATASETREADER: {
        UA_DataSetReaderConfig config = {0};
        config.name = UA_STRING("Rejected reader");
        config.enabled = true;
        config.customStateMachine = rejectActivation;
        res = UA_Server_addDataSetReader(server, readerGroup->head.identifier, &config, &id);
        break;
    }
    default:
        ck_abort_msg("Unexpected component type %d", _i);
        return;
    }
    checkCurrentSession(caller);
    ck_assert_uint_eq(UA_Server_popSession(server), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(res, UA_STATUSCODE_GOOD);
    ck_assert(!UA_NodeId_isNull(&id));
    UA_PubSubComponentHead *head = UA_PubSubComponent_find(psm, &id);
    ck_assert_ptr_nonnull(head);
    ck_assert_uint_eq(head->state, UA_PUBSUBSTATE_ERROR);
    ck_assert_uint_eq(head->componentType, _i);
    lockServer(server);
    res = UA_PubSubComponent_setEnabled(psm, head, true);
    UA_StatusCode removed = UA_PubSubComponent_requestRemove(psm, head);
    unlockServer(server);
    ck_assert_uint_eq(res, UA_STATUSCODE_BADRESOURCEUNAVAILABLE);
    ck_assert_uint_eq(removed, UA_STATUSCODE_GOOD);
    ck_assert_ptr_null(UA_PubSubComponent_find(psm, &id));
    ck_assert_uint_eq(psm->connectionsSize, 1);
    ck_assert_uint_eq(c->readerGroupsSize, 1);
    ck_assert_uint_eq(c->writerGroupsSize, 1);
    ck_assert_uint_eq(wg->writersCount, 0);
    ck_assert_uint_eq(readerGroup->readersCount, 1);
} END_TEST

static UA_Boolean redirectRemovalDisable;

static UA_StatusCode
rejectDisable(UA_Server *s, UA_NodeId id, void *context,
              UA_PubSubState *state, UA_PubSubState target) {
    if(target == UA_PUBSUBSTATE_DISABLED) {
        if(redirectRemovalDisable) {
            *state = UA_PUBSUBSTATE_OPERATIONAL;
            return UA_STATUSCODE_GOOD;
        }
        *state = UA_PUBSUBSTATE_ERROR;
        return UA_STATUSCODE_BADRESOURCEUNAVAILABLE;
    }
    *state = target;
    return UA_STATUSCODE_GOOD;
}

/* A custom state machine may still own resources after a failed disable.
 * Every public removal must preserve the component for an explicit retry. */
START_TEST(RemovalRequiresDisable) {
    redirectRemovalDisable = (_i >= 5);
    unsigned type = (unsigned)_i % 5;
    UA_PubSubManager *psm = getPSM(server);
    UA_PubSubConnection *c = readerGroup->linkedConnection;
    UA_WriterGroup *wg = createPublisher(1, 0);
    UA_DataSetWriter *writer = LIST_FIRST(&wg->writers);
    if(type == UA_PUBSUBCOMPONENT_DATASETWRITER)
        ck_assert_uint_eq(UA_Server_disableWriterGroup(server, wg->head.identifier),
                          UA_STATUSCODE_GOOD);
    if(type == UA_PUBSUBCOMPONENT_DATASETREADER)
        ck_assert_uint_eq(UA_Server_disableReaderGroup(server, readerGroup->head.identifier),
                          UA_STATUSCODE_GOOD);

    struct {
        UA_PubSubComponentHead *head;
        UA_PubSubStateMachine *machine;
        UA_StatusCode (*remove)(UA_Server*, UA_NodeId);
    } cases[] = {
        {&c->head, &c->config.customStateMachine, UA_Server_removePubSubConnection},
        {&wg->head, &wg->config.customStateMachine, UA_Server_removeWriterGroup},
        {&writer->head, &writer->config.customStateMachine, UA_Server_removeDataSetWriter},
        {&readerGroup->head, &readerGroup->config.customStateMachine, UA_Server_removeReaderGroup},
        {&reader->head, &reader->config.customStateMachine, UA_Server_removeDataSetReader}
    };
    cases[type].head->state = UA_PUBSUBSTATE_OPERATIONAL;
    UA_NodeId id = cases[type].head->identifier;
    *cases[type].machine = rejectDisable;
    ck_assert_uint_eq(cases[type].remove(server, id), redirectRemovalDisable ?
                      UA_STATUSCODE_BADINVALIDSTATE : UA_STATUSCODE_BADRESOURCEUNAVAILABLE);
    ck_assert_ptr_eq(UA_PubSubComponent_find(psm, &id), cases[type].head);
    ck_assert_uint_eq(cases[type].head->state, redirectRemovalDisable ?
                      UA_PUBSUBSTATE_OPERATIONAL : UA_PUBSUBSTATE_ERROR);
    *cases[type].machine = NULL;
    ck_assert_uint_eq(cases[type].remove(server, id), UA_STATUSCODE_GOOD);
    ck_assert_ptr_null(UA_PubSubComponent_find(psm, &id));
} END_TEST

/* Disabling the reader fails to write the fallback value */
START_TEST(RemoveReaderWithoutTarget) {
    UA_PubSubManager *psm = getPSM(server);
    UA_NodeId id = readerGroup->linkedConnection->head.identifier;
    UA_StatusCode (*removeFn)(UA_Server*, UA_NodeId) = UA_Server_removePubSubConnection;
    if(_i == 1) {
        id = reader->head.identifier;
        removeFn = UA_Server_removeDataSetReader;
        ck_assert_uint_eq(UA_Server_disableReaderGroup(server, readerGroup->head.identifier),
                          UA_STATUSCODE_GOOD);
        reader->head.state = UA_PUBSUBSTATE_OPERATIONAL;
    }
    ck_assert_uint_eq(UA_Server_deleteNode(server, targetId, true), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(removeFn(server, id), UA_STATUSCODE_GOOD);
    ck_assert_ptr_null(UA_PubSubComponent_find(psm, &id));
} END_TEST

START_TEST(MissingDataSetIsNotAHeartbeat) {
    UA_WriterGroup *wg = createPublisher(0, 0);
    wg->head.state = UA_PUBSUBSTATE_DISABLED;
    UA_DataSetWriterConfig config = {0};
    config.name = UA_STRING("Heartbeat");
    config.keyFrameCount = 1;
    UA_NodeId id = wg->head.identifier;
    ck_assert_uint_eq(UA_Server_addDataSetWriter(server, id, UA_NODEID_NUMERIC(1, 999999),
                                                &config, NULL), UA_STATUSCODE_BADNOTFOUND);
    ck_assert_uint_eq(wg->writersCount, 0);
    ck_assert_uint_eq(UA_Server_addDataSetWriter(server, id, UA_NODEID_NULL, &config, NULL),
                      UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(wg->writersCount, 1);
    ck_assert_ptr_null(LIST_FIRST(&wg->writers)->connectedDataSet);
} END_TEST

/* Native add calls apply enabled immediately, even before startup.
 * Enabled leaves wait for their still-disabled parent groups. */
START_TEST(NativeAddAppliesEnabled) {
    UA_PubSubManager *psm = getPSM(server);
    UA_PubSubConnectionConfig cc = readerGroup->linkedConnection->config;
    cc.name = UA_STRING("Native");
    cc.enabled = true;
    UA_NodeId id;
    ck_assert_uint_eq(UA_Server_addPubSubConnection(server, &cc, &id), UA_STATUSCODE_GOOD);
    UA_PubSubConnection *c = UA_PubSubConnection_find(psm, id);
    ck_assert_ptr_nonnull(c);
    ck_assert_uint_eq(c->head.state, UA_PUBSUBSTATE_PAUSED);

    UA_WriterGroupConfig wg = {0};
    wg.name = UA_STRING("Writers");
    wg.publishingInterval = 100;
    wg.enabled = (_i == 0);
    UA_ReaderGroupConfig rg = {0};
    rg.name = UA_STRING("Readers");
    rg.enabled = wg.enabled;
    UA_NodeId w, r;
    ck_assert_uint_eq(UA_Server_addWriterGroup(server, id, &wg, &w), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(UA_Server_addReaderGroup(server, id, &rg, &r), UA_STATUSCODE_GOOD);
    UA_WriterGroup *writers = UA_WriterGroup_find(psm, w);
    UA_ReaderGroup *readers = UA_ReaderGroup_find(psm, r);
    ck_assert_ptr_nonnull(writers);
    ck_assert_ptr_nonnull(readers);
    UA_PubSubState expected = wg.enabled ? UA_PUBSUBSTATE_PAUSED : UA_PUBSUBSTATE_DISABLED;
    ck_assert_uint_eq(writers->head.state, expected);
    ck_assert_uint_eq(readers->head.state, expected);
    if(wg.enabled)
        return;

    UA_DataSetWriterConfig writer = {0};
    writer.name = UA_STRING("Writer");
    writer.enabled = true;
    writer.keyFrameCount = 1;
    UA_DataSetReaderConfig rc = {0};
    rc.name = UA_STRING("Reader");
    rc.enabled = true;
    ck_assert_uint_eq(UA_Server_addDataSetWriter(server, w, UA_NODEID_NULL, &writer, NULL),
                      UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(UA_Server_addDataSetReader(server, r, &rc, NULL), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(LIST_FIRST(&writers->writers)->head.state, UA_PUBSUBSTATE_PAUSED);
    ck_assert_uint_eq(LIST_FIRST(&readers->readers)->head.state, UA_PUBSUBSTATE_PAUSED);
} END_TEST

/* Use the public configuration APIs just as an application would. */
static UA_StatusCode
toggleEnabled(UA_Server *s, UA_NodeId id, UA_PubSubComponentType component,
              UA_Boolean removing) {
    if(removing)
        return UA_STATUSCODE_GOOD;
    UA_StatusCode res;
    switch(component) {
    case UA_PUBSUBCOMPONENT_CONNECTION: {
        UA_PubSubConnectionConfig config;
        ck_assert_uint_eq(UA_Server_getPubSubConnectionConfig(s, id, &config), UA_STATUSCODE_GOOD);
        config.enabled = !config.enabled;
        res = UA_Server_updatePubSubConnectionConfig(s, id, &config);
        UA_PubSubConnectionConfig_clear(&config);
        break;
    }
    case UA_PUBSUBCOMPONENT_WRITERGROUP: {
        UA_WriterGroupConfig config;
        ck_assert_uint_eq(UA_Server_getWriterGroupConfig(s, id, &config), UA_STATUSCODE_GOOD);
        config.enabled = !config.enabled;
        res = UA_Server_updateWriterGroupConfig(s, id, &config);
        UA_WriterGroupConfig_clear(&config);
        break;
    }
    case UA_PUBSUBCOMPONENT_READERGROUP: {
        UA_ReaderGroupConfig config;
        ck_assert_uint_eq(UA_Server_getReaderGroupConfig(s, id, &config), UA_STATUSCODE_GOOD);
        config.enabled = !config.enabled;
        res = UA_Server_updateReaderGroupConfig(s, id, &config);
        UA_ReaderGroupConfig_clear(&config);
        break;
    }
    case UA_PUBSUBCOMPONENT_DATASETWRITER: {
        UA_DataSetWriterConfig config;
        ck_assert_uint_eq(UA_Server_getDataSetWriterConfig(s, id, &config), UA_STATUSCODE_GOOD);
        config.enabled = !config.enabled;
        res = UA_Server_updateDataSetWriterConfig(s, id, &config);
        UA_DataSetWriterConfig_clear(&config);
        break;
    }
    case UA_PUBSUBCOMPONENT_DATASETREADER: {
        UA_DataSetReaderConfig config;
        ck_assert_uint_eq(UA_Server_getDataSetReaderConfig(s, id, &config), UA_STATUSCODE_GOOD);
        config.enabled = !config.enabled;
        res = UA_Server_updateDataSetReaderConfig(s, id, &config);
        UA_DataSetReaderConfig_clear(&config);
        break;
    }
    default:
        return UA_STATUSCODE_BADUNEXPECTEDERROR;
    }
    return res;
}

static UA_StatusCode
unexpectedLifecycle(UA_Server *s, UA_NodeId id, UA_PubSubComponentType component,
                    UA_Boolean removing) {
    ck_abort_msg("Unexpected lifecycle callback for DataSet type %u", (unsigned)component);
    return UA_STATUSCODE_BADUNEXPECTEDERROR;
}

START_TEST(DataSetsHaveNoLifecycleCallback) {
    server->config.pubSubConfig.componentLifecycleCallback = unexpectedLifecycle;
    UA_PublishedDataSetConfig data = {0};
    data.name = UA_STRING("Source");
    UA_NodeId source;
    ck_assert_uint_eq(UA_Server_addPublishedDataSet(server, &data, &source).addResult,
                      UA_STATUSCODE_GOOD);
    UA_NodeId target = addStandalone("Target", UA_NODEID_NULL);
    ck_assert_uint_eq(UA_Server_removeSubscribedDataSet(server, target), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(UA_Server_removePublishedDataSet(server, source), UA_STATUSCODE_GOOD);
    server->config.pubSubConfig.componentLifecycleCallback = NULL;
} END_TEST

START_TEST(NativeLifecycleUpdatesEnabled) {
    /* With the server stopped, enabled components wait in Paused. */
    UA_PubSubManager *psm = getPSM(server);
    UA_Boolean input = (_i != 0);
    UA_PubSubState expected = input ? UA_PUBSUBSTATE_DISABLED : UA_PUBSUBSTATE_PAUSED;
    server->config.pubSubConfig.componentLifecycleCallback = toggleEnabled;
    UA_PubSubConnectionConfig cc = readerGroup->linkedConnection->config;
    cc.name = UA_STRING("Native");
    cc.enabled = input;
    UA_NodeId c, w, r, writerId, readerId;
    ck_assert_uint_eq(UA_Server_addPubSubConnection(server, &cc, &c), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(UA_PubSubConnection_find(psm, c)->head.state, expected);

    UA_WriterGroupConfig wg = {0};
    wg.name = UA_STRING("Writers");
    wg.publishingInterval = 100;
    wg.enabled = input;
    UA_ReaderGroupConfig rg = {0};
    rg.name = UA_STRING("Readers");
    rg.enabled = input;
    ck_assert_uint_eq(UA_Server_addWriterGroup(server, c, &wg, &w), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(UA_Server_addReaderGroup(server, c, &rg, &r), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(UA_WriterGroup_find(psm, w)->head.state, expected);
    ck_assert_uint_eq(UA_ReaderGroup_find(psm, r)->head.state, expected);

    ck_assert_uint_eq(UA_Server_disableWriterGroup(server, w), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(UA_Server_disableReaderGroup(server, r), UA_STATUSCODE_GOOD);
    UA_DataSetWriterConfig writer = {0};
    writer.name = UA_STRING("Writer");
    writer.enabled = input;
    writer.keyFrameCount = 1;
    UA_DataSetReaderConfig rc = {0};
    rc.name = UA_STRING("Reader");
    rc.enabled = input;
    ck_assert_uint_eq(UA_Server_addDataSetWriter(server, w, UA_NODEID_NULL, &writer, &writerId),
                      UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(UA_Server_addDataSetReader(server, r, &rc, &readerId), UA_STATUSCODE_GOOD);
    server->config.pubSubConfig.componentLifecycleCallback = NULL;
    ck_assert_uint_eq(UA_DataSetWriter_find(psm, writerId)->head.state, expected);
    ck_assert_uint_eq(UA_DataSetReader_find(psm, readerId)->head.state, expected);
} END_TEST

/* The same cleanup contract applies to connections, groups and writers. */
START_TEST(ComponentLifecycleVeto) {
    UA_PubSubConnection *c = readerGroup->linkedConnection;
    UA_NodeId id = UA_NODEID_NULL;
    UA_NodeId caller = newSession();
    UA_WriterGroup *wg = createPublisher(0, 0);
    wg->head.state = UA_PUBSUBSTATE_DISABLED;
    UA_PubSubManager *psm = getPSM(server);
    unsigned long before =
        c->readerGroupsSize + c->writerGroupsSize + wg->writersCount + psm->connectionsSize;
    server->config.accessControl.allowDeleteNode = denyAnyRemoval;
    server->config.pubSubConfig.componentLifecycleCallback = vetoCreation;
    ck_assert_uint_eq(UA_Server_pushSession(server, &caller), UA_STATUSCODE_GOOD);
    UA_StatusCode res;
    if(_i == 0)
        res = addReaderGroup(server, c, &id);
    else if(_i == 1) {
        UA_WriterGroupConfig gc = wg->config;
        gc.name = UA_STRING("lateGroup");
        res = UA_Server_addWriterGroup(server, c->head.identifier, &gc, &id);
    } else if(_i == 2) {
        UA_DataSetWriterConfig dc = {0};
        dc.name = UA_STRING("lateWriter");
        dc.keyFrameCount = 1;
        dc.dataSetWriterId = 18;
        res = UA_Server_addDataSetWriter(server, wg->head.identifier, UA_NODEID_NULL, &dc, &id);
    } else {
        UA_PubSubConnectionConfig cc = c->config;
        cc.name = UA_STRING("lateConnection");
        res = UA_Server_addPubSubConnection(server, &cc, &id);
    }
    ck_assert_uint_eq(UA_Server_popSession(server), UA_STATUSCODE_GOOD);
    server->config.pubSubConfig.componentLifecycleCallback = NULL;
    unsigned long after =
        c->readerGroupsSize + c->writerGroupsSize + wg->writersCount + psm->connectionsSize;
    ck_assert_uint_eq(res, UA_STATUSCODE_BADINVALIDSTATE);
    ck_assert_uint_eq(after, before);
    ck_assert(UA_NodeId_isNull(&id));
} END_TEST

/* A writer cannot freeze its PublishedDataSet before registration succeeds. */
START_TEST(VetoBeforeWriterActivation) {
    UA_WriterGroup *wg = createPublisher(1, 0);
    UA_PublishedDataSet *pds = LIST_FIRST(&wg->writers)->connectedDataSet;
    wg->head.state = UA_PUBSUBSTATE_DISABLED;
    UA_UInt32 before = pds->configurationFreezeCounter;
    UA_DataSetWriterConfig config = {0};
    config.name = UA_STRING("rejected enabled writer");
    config.dataSetWriterId = 18;
    config.keyFrameCount = 1;
    activateBeforeVeto = true;
    server->config.pubSubConfig.componentLifecycleCallback = vetoCreation;
    UA_StatusCode res = UA_Server_addDataSetWriter(server, wg->head.identifier,
                                                  pds->head.identifier, &config, NULL);
    server->config.pubSubConfig.componentLifecycleCallback = NULL;
    activateBeforeVeto = false;
    ck_assert_uint_eq(res, UA_STATUSCODE_BADINVALIDSTATE);
    ck_assert_uint_eq(wg->writersCount, 1);
    ck_assert_uint_eq(pds->configurationFreezeCounter, before);
} END_TEST

static UA_NodeId startedGroup;
static UA_NodeId removedDataSet;
static UA_StatusCode removalAnswer;

/* Start the group and add another writer while the removal is approved */
static UA_StatusCode
startDuringRemoval(UA_Server *s, UA_NodeId id, UA_PubSubComponentType type,
                   UA_Boolean removing) {
    if(!removing)
        return UA_STATUSCODE_GOOD;
    if(type == UA_PUBSUBCOMPONENT_DATASETREADER) {
        ck_assert_uint_eq(UA_Server_enableReaderGroup(s, startedGroup), UA_STATUSCODE_GOOD);
        return removalAnswer;
    }
    ck_assert_uint_eq(type, UA_PUBSUBCOMPONENT_DATASETWRITER);
    UA_DataSetWriterConfig dc = {0};
    dc.name = UA_STRING("late");
    dc.dataSetWriterId = 99;
    dc.keyFrameCount = 1;
    ck_assert_uint_eq(UA_Server_addDataSetWriter(s, startedGroup, removedDataSet, &dc, NULL),
                      UA_STATUSCODE_BADINVALIDSTATE);
    ck_assert_uint_eq(UA_Server_enableWriterGroup(s, startedGroup), UA_STATUSCODE_GOOD);
    return removalAnswer;
}

/* A DataSet is removed with its writers and reader. Their group can start in the
 * meantime. The removal either completes or can be repeated after a veto. */
START_TEST(GroupStartsDuringDataSetRemoval) {
    UA_Boolean published = _i < 2;
    removalAnswer = (_i % 2 == 0) ? UA_STATUSCODE_GOOD : UA_STATUSCODE_BADUSERACCESSDENIED;
    UA_NodeId user;
    UA_StatusCode (*removeDataSet)(UA_Server*, UA_NodeId);
    UA_StatusCode (*disableGroup)(UA_Server*, UA_NodeId);
    if(published) {
        UA_WriterGroup *wg = createPublisher(1, 0);
        UA_DataSetWriter *dsw = LIST_FIRST(&wg->writers);
        user = dsw->head.identifier;
        startedGroup = wg->head.identifier;
        removedDataSet = dsw->connectedDataSet->head.identifier;
        removeDataSet = UA_Server_removePublishedDataSet;
        disableGroup = UA_Server_disableWriterGroup;
        ck_assert_uint_eq(UA_Server_disableDataSetWriter(server, user), UA_STATUSCODE_GOOD);
    } else {
        linkSubscribedDataSet(UA_NODEID_NULL);
        user = reader->head.identifier;
        startedGroup = readerGroup->head.identifier;
        removedDataSet = reader->connectedDataSet->head.identifier;
        removeDataSet = UA_Server_removeSubscribedDataSet;
        disableGroup = UA_Server_disableReaderGroup;
        ck_assert_uint_eq(UA_Server_disableDataSetReader(server, user), UA_STATUSCODE_GOOD);
    }

    /* The group is still enabled */
    ck_assert_uint_eq(removeDataSet(server, removedDataSet), UA_STATUSCODE_BADINVALIDSTATE);
    ck_assert_uint_eq(disableGroup(server, startedGroup), UA_STATUSCODE_GOOD);

    server->config.pubSubConfig.componentLifecycleCallback = startDuringRemoval;
    UA_StatusCode res = removeDataSet(server, removedDataSet);
    server->config.pubSubConfig.componentLifecycleCallback = NULL;
    ck_assert_uint_eq(res, removalAnswer);
    UA_PubSubManager *psm = getPSM(server);
    ck_assert(UA_PubSubState_isEnabled(UA_PubSubComponent_find(psm, &startedGroup)->state));
    if(res != UA_STATUSCODE_GOOD) {
        ck_assert_ptr_nonnull(UA_PubSubComponent_find(psm, &user));
        ck_assert_uint_eq(disableGroup(server, startedGroup), UA_STATUSCODE_GOOD);
        ck_assert_uint_eq(removeDataSet(server, removedDataSet), UA_STATUSCODE_GOOD);
    }
    ck_assert_ptr_null(UA_PubSubComponent_find(psm, &user));
    ck_assert_uint_eq(removeDataSet(server, removedDataSet), UA_STATUSCODE_BADNOTFOUND);
} END_TEST

static UA_NodeId dispatchGroup;
static unsigned received;

static void
duringDispatch(UA_Server *s, const UA_NodeId *sessionId, void *sessionContext,
               const UA_NodeId *nodeId, void *nodeContext, const UA_NumericRange *range,
               const UA_DataValue *value) {
    if(!value->hasValue || received++)
        return;
    UA_PubSubConnection *c = readerGroup->linkedConnection;
    size_t before = c->readerGroupsSize;
    UA_NodeId id = UA_NODEID_NULL;
    ck_assert_uint_eq(addReaderGroup(s, c, &id), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(c->readerGroupsSize, before + 1);

    UA_ReaderGroup *rg = UA_ReaderGroup_find(getPSM(s), dispatchGroup);
    ck_assert_ptr_nonnull(rg);
    ck_assert_uint_eq(UA_Server_addDataSetReader(s, dispatchGroup, &reader->config, &id),
                      UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(rg->readersCount, 1);
    UA_ReaderGroupConfig config;
    ck_assert_uint_eq(UA_Server_getReaderGroupConfig(s, dispatchGroup, &config),
                      UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(UA_Server_updateReaderGroupConfig(s, dispatchGroup, &config),
                      UA_STATUSCODE_GOOD);
    UA_ReaderGroupConfig_clear(&config);
}

/* The added components are disabled and do not take part in the delivery. */
START_TEST(CreationDuringDispatch) {
    received = 0;
    ck_assert_uint_eq(addReaderGroup(server, readerGroup->linkedConnection, &dispatchGroup),
                      UA_STATUSCODE_GOOD);
    UA_WriterGroup *wg = createPublisher(1, 0);
    PublishCapture c = capturePublishes(wg, 1);
    ck_assert_uint_eq(c.count, 1);
    UA_ValueSourceNotifications n = {NULL, duringDispatch};
    ck_assert_uint_eq(UA_Server_setVariableNode_internalValueSource(server, targetId, NULL, &n),
                      UA_STATUSCODE_GOOD);
    injectPacket(c.messages[0]);
    clearCapture(&c);
    ck_assert_uint_eq(received, 1);
    ck_assert_uint_eq(UA_Server_removeReaderGroup(server, dispatchGroup), UA_STATUSCODE_GOOD);
} END_TEST

/* Each registration protects the list it joined, leaving the new
 * component free to build its own children in the same callback. */
static UA_NodeId addedGroup, addedWriter;

static UA_StatusCode
populateChildren(UA_Server *s, UA_NodeId id, UA_PubSubComponentType type,
                 UA_Boolean removing) {
    ck_assert(!removing);
    if(type == UA_PUBSUBCOMPONENT_CONNECTION) {
        UA_WriterGroupConfig group = {0};
        group.name = UA_STRING("Nested group");
        group.publishingInterval = 100;
        ck_assert_uint_eq(UA_Server_addWriterGroup(s, id, &group, &addedGroup),
                          UA_STATUSCODE_GOOD);
        ck_assert_uint_eq(UA_Server_removePubSubConnection(s, id), UA_STATUSCODE_BADINVALIDSTATE);
    } else if(type == UA_PUBSUBCOMPONENT_WRITERGROUP) {
        UA_DataSetWriterConfig writer = {0};
        writer.name = UA_STRING("Nested writer");
        writer.keyFrameCount = 1;
        ck_assert_uint_eq(UA_Server_addDataSetWriter(s, id, UA_NODEID_NULL, &writer, &addedWriter),
                          UA_STATUSCODE_GOOD);
        ck_assert_uint_eq(UA_Server_removeWriterGroup(s, id), UA_STATUSCODE_BADINVALIDSTATE);
    } else {
        ck_assert_uint_eq(type, UA_PUBSUBCOMPONENT_DATASETWRITER);
        ck_assert_uint_eq(UA_Server_removeDataSetWriter(s, id), UA_STATUSCODE_BADINVALIDSTATE);
    }
    return UA_STATUSCODE_GOOD;
}

START_TEST(RegistrationCanPopulateChildren) {
    UA_PubSubConnectionConfig config = readerGroup->linkedConnection->config;
    config.name = UA_STRING("Nested connection");
    UA_NodeId id;
    server->config.pubSubConfig.componentLifecycleCallback = populateChildren;
    ck_assert_uint_eq(UA_Server_addPubSubConnection(server, &config, &id), UA_STATUSCODE_GOOD);
    server->config.pubSubConfig.componentLifecycleCallback = NULL;
    UA_WriterGroup *wg = UA_WriterGroup_find(getPSM(server), addedGroup);
    ck_assert_ptr_nonnull(wg);
    ck_assert(UA_NodeId_equal(&wg->linkedConnection->head.identifier, &id));
    ck_assert_uint_eq(wg->writersCount, 1);
    ck_assert(UA_NodeId_equal(&LIST_FIRST(&wg->writers)->head.identifier, &addedWriter));
    ck_assert_uint_eq(UA_Server_removePubSubConnection(server, id), UA_STATUSCODE_GOOD);
} END_TEST

/* Nested adds stay disabled until the outermost registration succeeds. */
static unsigned groupRequests, writerRequests;
static UA_Boolean customMachine, stopWriter;

static UA_StatusCode
countRequests(UA_Server *s, UA_NodeId id, void *context,
              UA_PubSubState *state, UA_PubSubState target) {
    if(target == UA_PUBSUBSTATE_OPERATIONAL) {
        ++*(unsigned*)context;
        *state = UA_PUBSUBSTATE_PAUSED;
    } else {
        *state = target;
    }
    return UA_STATUSCODE_GOOD;
}

static UA_StatusCode
addEnabledChildren(UA_Server *s, UA_NodeId id, UA_PubSubComponentType type,
                   UA_Boolean removing) {
    if(type == UA_PUBSUBCOMPONENT_CONNECTION) {
        UA_WriterGroupConfig group = {0};
        group.name = UA_STRING("Nested group");
        group.enabled = true;
        group.publishingInterval = 100;
        group.context = &groupRequests;
        if(customMachine)
            group.customStateMachine = countRequests;
        ck_assert_uint_eq(UA_Server_addWriterGroup(s, id, &group, &addedGroup),
                          UA_STATUSCODE_GOOD);
        ck_assert_uint_eq(groupRequests, 0);
        ck_assert_uint_eq(writerRequests, 0);
        ck_assert_uint_eq(UA_Server_enableWriterGroup(s, addedGroup),
                          UA_STATUSCODE_BADINVALIDSTATE);
        ck_assert_uint_eq(UA_Server_removeWriterGroup(s, addedGroup),
                          UA_STATUSCODE_BADINVALIDSTATE);
    }
    if(type == UA_PUBSUBCOMPONENT_WRITERGROUP) {
        UA_DataSetWriterConfig writer = {0};
        writer.name = UA_STRING("Nested writer");
        writer.keyFrameCount = 1;
        writer.enabled = true;
        writer.context = &writerRequests;
        if(customMachine)
            writer.customStateMachine = countRequests;
        ck_assert_uint_eq(UA_Server_addDataSetWriter(s, id, UA_NODEID_NULL, &writer, &addedWriter),
                          UA_STATUSCODE_GOOD);
        if(stopWriter) {
            ck_assert_uint_eq(UA_Server_disableDataSetWriter(s, addedWriter),
                              UA_STATUSCODE_BADINVALIDSTATE);
            writer.enabled = false;
            return UA_Server_updateDataSetWriterConfig(s, addedWriter, &writer);
        }
    }
    return UA_STATUSCODE_GOOD;
}

START_TEST(NestedActivationOnce) {
    groupRequests = writerRequests = 0;
    stopWriter = (_i != 0);
    customMachine = (_i != 2);
    UA_PubSubConnectionConfig config = readerGroup->linkedConnection->config;
    config.name = UA_STRING("Nested activation");
    config.enabled = false;
    UA_NodeId id;
    server->config.pubSubConfig.componentLifecycleCallback = addEnabledChildren;
    ck_assert_uint_eq(UA_Server_addPubSubConnection(server, &config, &id), UA_STATUSCODE_GOOD);
    server->config.pubSubConfig.componentLifecycleCallback = NULL;
    if(customMachine) {
        ck_assert_uint_eq(groupRequests, 1);
        ck_assert_uint_eq(writerRequests, stopWriter ? 0 : 1);
    }
    UA_PubSubState state;
    ck_assert_uint_eq(UA_Server_getDataSetWriterState(server, addedWriter, &state),
                      UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(state, stopWriter ? UA_PUBSUBSTATE_DISABLED : UA_PUBSUBSTATE_PAUSED);
    ck_assert_uint_eq(UA_Server_enablePubSubConnection(server, id), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(UA_Server_getDataSetWriterState(server, addedWriter, &state),
                      UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(state, stopWriter ? UA_PUBSUBSTATE_DISABLED : UA_PUBSUBSTATE_PAUSED);
} END_TEST

/* The parent can adjust a pending child's configuration. It cannot run
 * the child early or cause its enabled flag to be applied twice. */
static void
configurePendingWriter(UA_Server *s, UA_NodeId id, UA_PubSubState state,
                       UA_StatusCode status) {
    if(!UA_NodeId_equal(&id, &addedGroup))
        return;
    UA_DataSetWriterConfig writer;
    ck_assert_uint_eq(UA_Server_getDataSetWriterConfig(s, addedWriter, &writer),
                      UA_STATUSCODE_GOOD);
    writer.enabled = false;
    UA_StatusCode res = UA_Server_updateDataSetWriterConfig(s, addedWriter, &writer);
    UA_DataSetWriterConfig_clear(&writer);
    ck_assert_uint_eq(res, UA_STATUSCODE_GOOD);
}

/* A callback of the connection runs before the group is activated */
static int stopRequest;

static void
stopActivation(UA_Server *s, UA_NodeId id, UA_PubSubState state, UA_StatusCode status) {
    if(!UA_NodeId_equal(&id, &observedConnection) || !UA_PubSubState_isEnabled(state))
        return;
    if(stopRequest == 0)
        UA_Server_disableAllPubSubComponents(s);
    else if(stopRequest == 1)
        ck_assert_uint_eq(UA_Server_disableWriterGroup(s, addedGroup), UA_STATUSCODE_GOOD);
    else if(stopRequest == 2)
        ck_assert_uint_eq(UA_Server_removeWriterGroup(s, addedGroup), UA_STATUSCODE_GOOD);
    else
        ck_assert_uint_eq(UA_Server_removePubSubConnection(s, id), UA_STATUSCODE_GOOD);
}

static UA_StatusCode
addObservedConnection(UA_Server *s, UA_NodeId id, UA_PubSubComponentType type,
                      UA_Boolean removing) {
    if(removing)
        return UA_STATUSCODE_GOOD;
    if(type == UA_PUBSUBCOMPONENT_CONNECTION)
        observedConnection = id;
    return addEnabledChildren(s, id, type, removing);
}

START_TEST(StopDuringActivation) {
    UA_PubSubManager *psm = getPSM(server);
    groupRequests = writerRequests = 0;
    customMachine = true;
    stopWriter = false;
    stopRequest = _i;
    UA_PubSubConnectionConfig config = readerGroup->linkedConnection->config;
    config.name = UA_STRING("Stopped activation");
    config.enabled = true;
    server->config.pubSubConfig.componentLifecycleCallback = addObservedConnection;
    server->config.pubSubConfig.stateChangeCallback = stopActivation;
    UA_NodeId id;
    ck_assert_uint_eq(UA_Server_addPubSubConnection(server, &config, &id), UA_STATUSCODE_GOOD);
    server->config.pubSubConfig.componentLifecycleCallback = NULL;
    server->config.pubSubConfig.stateChangeCallback = NULL;
    ck_assert_uint_eq(groupRequests, 0);
    UA_PubSubComponentHead *c = UA_PubSubComponent_find(psm, &id);
    UA_PubSubComponentHead *group = UA_PubSubComponent_find(psm, &addedGroup);
    ck_assert((c != NULL) == (_i < 3));
    ck_assert((group != NULL) == (_i < 2));
    if(group)
        ck_assert_uint_eq(group->state, UA_PUBSUBSTATE_DISABLED);
    if(c)
        ck_assert_uint_eq(c->state, _i == 0 ? UA_PUBSUBSTATE_DISABLED : UA_PUBSUBSTATE_PAUSED);
    /* Only the group was stopped explicitly. The writer follows its group. */
    ck_assert_uint_eq(writerRequests, _i == 1 ? 1 : 0);
    if(c)
        ck_assert_uint_eq(UA_Server_removePubSubConnection(server, id), UA_STATUSCODE_GOOD);
} END_TEST

START_TEST(ParentConfiguresPendingWriter) {
    groupRequests = writerRequests = 0;
    customMachine = true;
    stopWriter = false;
    UA_PubSubConnectionConfig config = readerGroup->linkedConnection->config;
    config.name = UA_STRING("Parent activation");
    config.enabled = true;
    server->config.pubSubConfig.componentLifecycleCallback = addEnabledChildren;
    server->config.pubSubConfig.stateChangeCallback = configurePendingWriter;
    UA_NodeId id;
    ck_assert_uint_eq(UA_Server_addPubSubConnection(server, &config, &id), UA_STATUSCODE_GOOD);
    server->config.pubSubConfig.componentLifecycleCallback = NULL;
    server->config.pubSubConfig.stateChangeCallback = NULL;
    ck_assert_uint_eq(groupRequests, 1);
    ck_assert_uint_eq(writerRequests, 0);
    ck_assert_uint_eq(UA_Server_enableDataSetWriter(server, addedWriter), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(writerRequests, 1);
    ck_assert_uint_eq(UA_Server_removePubSubConnection(server, id), UA_STATUSCODE_GOOD);
} END_TEST

static unsigned stateEntries;

static void
countStateEntries(UA_Server *s, UA_NodeId id, UA_PubSubState *target) {
    stateEntries++;
}

static UA_StatusCode
rejectParent(UA_Server *s, UA_NodeId id, UA_PubSubComponentType type,
             UA_Boolean removing) {
    if(removing || type != UA_PUBSUBCOMPONENT_CONNECTION)
        return UA_STATUSCODE_GOOD;
    UA_ReaderGroupConfig rg = {0};
    rg.name = UA_STRING("child reader group");
    rg.enabled = true;
    ck_assert_uint_eq(UA_Server_addReaderGroup(s, id, &rg, NULL), UA_STATUSCODE_GOOD);
    UA_WriterGroupConfig wg = {0};
    wg.name = UA_STRING("child writer group");
    wg.enabled = true;
    wg.encodingMimeType = UA_PUBSUB_ENCODING_UADP;
    wg.publishingInterval = 100;
    ck_assert_uint_eq(UA_Server_addWriterGroup(s, id, &wg, NULL), UA_STATUSCODE_GOOD);
    return UA_STATUSCODE_BADINVALIDSTATE;
}

/* Neither disabling a child nor refreshing its parent should enter the
 * application's state machines while unwinding a rejected hierarchy. */
START_TEST(ConnectionRollbackSkipsStateMachines) {
    UA_PubSubConnectionConfig cc = readerGroup->linkedConnection->config;
    cc.name = UA_STRING("rejected hierarchy");
    size_t before = getPSM(server)->connectionsSize;
    stateEntries = 0;
    server->config.pubSubConfig.beforeStateChangeCallback = countStateEntries;
    server->config.pubSubConfig.componentLifecycleCallback = rejectParent;
    UA_StatusCode res = UA_Server_addPubSubConnection(server, &cc, NULL);
    server->config.pubSubConfig.componentLifecycleCallback = NULL;
    server->config.pubSubConfig.beforeStateChangeCallback = NULL;
    ck_assert_uint_eq(res, UA_STATUSCODE_BADINVALIDSTATE);
    ck_assert_uint_eq(getPSM(server)->connectionsSize, before);
    ck_assert_uint_eq(stateEntries, 0);
} END_TEST

#ifdef UA_ENABLE_PUBSUB_INFORMATIONMODEL
static UA_NodeId transferred;

static UA_StatusCode
transferAndReject(UA_Server *s, UA_NodeId id, UA_PubSubComponentType type,
                  UA_Boolean removing) {
    ck_assert(!removing);
    ck_assert_uint_eq(type, UA_PUBSUBCOMPONENT_READERGROUP);
    transferred = id;
    ck_assert_uint_eq(UA_Server_transferNodeOwnership(s, id, &getPSM(s)->drv),
                      UA_STATUSCODE_GOOD);
    return UA_STATUSCODE_BADINVALIDSTATE;
}

START_TEST(TransferredNodeSurvivesVeto) {
    UA_PubSubConnection *c = readerGroup->linkedConnection;
    size_t before = c->readerGroupsSize;
    server->config.pubSubConfig.componentLifecycleCallback = transferAndReject;
    UA_StatusCode res = addReaderGroup(server, c, NULL);
    server->config.pubSubConfig.componentLifecycleCallback = NULL;
    ck_assert_uint_eq(res, UA_STATUSCODE_BADINVALIDSTATE);
    ck_assert_uint_eq(c->readerGroupsSize, before);
    const void *owner = NULL;
    ck_assert_uint_eq(UA_Server_getNodeOwner(server, transferred, &owner),
                      UA_STATUSCODE_GOOD);
    ck_assert_ptr_null(owner);
    ck_assert_uint_eq(UA_Server_deleteNode(server, transferred, true), UA_STATUSCODE_GOOD);
} END_TEST

/* Reject a method reference after the connection root has been constructed. */
static UA_NodeId partialConnection;

static UA_StatusCode
failMethodLink(UA_Nodestore *ns, const UA_NodeId *id, UA_Byte type, UA_Boolean forward,
               const UA_ExpandedNodeId *target, UA_UInt32 hash, UA_Boolean add) {
    UA_NodeId method = UA_NS0ID(PUBSUBCONNECTIONTYPE_ADDWRITERGROUP);
    if(forward && add && UA_NodeId_equal(&target->nodeId, &method)) {
        partialConnection = *id;
        return UA_STATUSCODE_BADOUTOFMEMORY;
    }
    return UA_STATUSCODE_BADNOTSUPPORTED;
}

static UA_NodeId unfinished;
static int rejectChild;

/* The first child node asks for permission after the root was added */
static UA_Boolean
removeUnfinished(UA_Server *s, UA_AccessControl *ac, const UA_NodeId *sessionId,
                 void *context, const UA_AddNodesItem *item) {
    if(!UA_NodeId_isNull(&unfinished) ||
       !UA_PubSubConnection_find(getPSM(server), item->parentNodeId.nodeId))
        return true;
    unfinished = item->parentNodeId.nodeId;
    ck_assert_uint_eq(UA_Server_removePubSubConnection(server, unfinished),
                      UA_STATUSCODE_BADINVALIDSTATE);
    return rejectChild == 0;
}

/* A connection cannot be removed while its nodes are created. A rejected
 * child node removes the connection, even without permission to delete it. */
START_TEST(UnfinishedConnection) {
    UA_PubSubConnectionConfig cc = readerGroup->linkedConnection->config;
    cc.name = UA_STRING("unfinished connection");
    size_t before = getPSM(server)->connectionsSize;
    rejectChild = _i;
    unfinished = UA_NODEID_NULL;
    UA_NodeId id = UA_NODEID_NULL;
    UA_NodeId caller = newSession();
    server->config.accessControl.allowAddNode = removeUnfinished;
    server->config.accessControl.allowDeleteNode = denyAnyRemoval;
    ck_assert_uint_eq(UA_Server_pushSession(server, &caller), UA_STATUSCODE_GOOD);
    UA_StatusCode res = UA_Server_addPubSubConnection(server, &cc, &id);
    ck_assert_uint_eq(UA_Server_popSession(server), UA_STATUSCODE_GOOD);
    ck_assert(!UA_NodeId_isNull(&unfinished));
    ck_assert_uint_eq(res, _i == 0 ? UA_STATUSCODE_GOOD : UA_STATUSCODE_BADUSERACCESSDENIED);
    ck_assert_uint_eq(getPSM(server)->connectionsSize, before + (_i == 0));
    ck_assert_uint_eq(UA_NodeId_equal(&id, &unfinished), _i == 0);
    const void *owner = NULL;
    ck_assert_uint_eq(UA_Server_getNodeOwner(server, unfinished, &owner),
                      _i == 0 ? UA_STATUSCODE_GOOD : UA_STATUSCODE_BADNODEIDUNKNOWN);
} END_TEST

START_TEST(ConnectionRepresentationFailure) {
    UA_PubSubConnectionConfig cc = readerGroup->linkedConnection->config;
    cc.name = UA_STRING("partial connection");
    UA_NodeId id = UA_NODEID_NULL;
    size_t before = getPSM(server)->connectionsSize;
    UA_Nodestore ns = *server->config.nodestore;
    server->config.pubSubConfig.enableInformationModelMethods = true;
    server->config.nodestore->editReference = failMethodLink;
    UA_StatusCode res = UA_Server_addPubSubConnection(server, &cc, &id);
    server->config.nodestore->editReference = ns.editReference;
    ck_assert(!UA_NodeId_isNull(&partialConnection));
    ck_assert_uint_eq(res, UA_STATUSCODE_BADOUTOFMEMORY);
    ck_assert_uint_eq(getPSM(server)->connectionsSize, before);
    ck_assert(UA_NodeId_isNull(&id));
    const void *owner = NULL;
    ck_assert_uint_eq(UA_Server_getNodeOwner(server, partialConnection, &owner),
                      UA_STATUSCODE_BADNODEIDUNKNOWN);
} END_TEST
#endif

static UA_NodeId linkedComponents[3];
static unsigned linkRemoval;
static unsigned linkChecks;

static UA_Byte
removeDuringLink(UA_Server *s, UA_AccessControl *ac, const UA_NodeId *sessionId,
                 void *sessionContext, const UA_NodeId *nodeId, void *nodeContext) {
    if(UA_NodeId_equal(nodeId, &targetId) && linkChecks++ == 0) {
        UA_StatusCode res = linkRemoval == 3 ?
            UA_Server_enableDataSetReader(s, linkedComponents[1]) : linkRemoval == 0 ?
            UA_Server_removeSubscribedDataSet(s, linkedComponents[0]) : linkRemoval == 1 ?
            UA_Server_removeDataSetReader(s, linkedComponents[1]) :
            UA_Server_removeReaderGroup(s, linkedComponents[2]);
        ck_assert_uint_eq(res, UA_STATUSCODE_GOOD);
    }
    return 0xff;
}

/* Linking a standalone DataSet checks its targets with the application. The
 * application can remove the components in the check. Then linking fails. */
START_TEST(RemoveDuringLink) {
    UA_Boolean create = _i == 3 || _i == 4;
    linkRemoval = create ? (_i == 3 ? 0 : 2) : _i == 5 ? 3 : (unsigned)_i;
    UA_PubSubManager *psm = getPSM(server);
    UA_NodeId group = readerGroup->head.identifier;
    size_t readers = readerGroup->readersCount;
    ck_assert_uint_eq(UA_Server_disableReaderGroup(server, group), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(UA_Server_disableDataSetReader(server, reader->head.identifier),
                      UA_STATUSCODE_GOOD);
    linkedComponents[0] = addStandalone("standalone", UA_NODEID_NULL);
    linkedComponents[1] = reader->head.identifier;
    linkedComponents[2] = group;

    UA_DataSetReaderConfig config = {0};
    config.name = UA_STRING("late");
    config.linkedStandaloneSubscribedDataSetName = UA_STRING("standalone");
    UA_NodeId caller = newSession();
    ck_assert_uint_eq(UA_Server_pushSession(server, &caller), UA_STATUSCODE_GOOD);
    server->config.accessControl.getUserAccessLevel = removeDuringLink;
    linkChecks = 0;
    UA_NodeId id = linkedComponents[1];
    UA_NodeId created = UA_NODEID_NULL;
    UA_StatusCode res = create ? UA_Server_addDataSetReader(server, group, &config, &created) :
        UA_Server_updateDataSetReaderConfig(server, id, &config);
    ck_assert_uint_eq(UA_Server_popSession(server), UA_STATUSCODE_GOOD);
    ck_assert(UA_StatusCode_isBad(res));
    ck_assert_uint_gt(linkChecks, 0);
    ck_assert(UA_NodeId_isNull(&created));

    UA_DataSetReader *dsr = UA_DataSetReader_find(psm, id);
    ck_assert((dsr != NULL) == (linkRemoval == 0 || linkRemoval == 3));
    if(dsr) {
        ck_assert_ptr_null(dsr->connectedDataSet);
        ck_assert_uint_eq(readerGroup->readersCount, readers);
    }
    ck_assert((UA_ReaderGroup_find(psm, group) != NULL) == (linkRemoval != 2));
} END_TEST

#define ASSERT_REJECTED(CALL) ck_assert(UA_StatusCode_isBad(CALL))
#define ASSERT_COMPONENT_REJECTED(NAME)                         \
    ASSERT_REJECTED(UA_Server_enable##NAME(s, id));             \
    ASSERT_REJECTED(UA_Server_disable##NAME(s, id));            \
    ASSERT_REJECTED(UA_Server_remove##NAME(s, id))

/* The server can be configured without PubSub. Every function then finds
 * no component and must not touch the missing manager. */
START_TEST(FunctionsWithoutPubSub) {
    UA_ServerConfig sc;
    memset(&sc, 0, sizeof(sc));
    ck_assert_uint_eq(UA_ServerConfig_setDefault(&sc), UA_STATUSCODE_GOOD);
    sc.pubsubEnabled = false;
    UA_Server *s = UA_Server_newWithConfig(&sc);
    ck_assert_ptr_nonnull(s);
    ck_assert_ptr_null(getPSM(s));

    UA_NodeId out = UA_NODEID_NULL;
    UA_NodeId id = UA_NODEID_NUMERIC(1, 4711);
    UA_PubSubState state;
    UA_ByteString buf = UA_BYTESTRING_NULL;
    ASSERT_REJECTED(UA_Server_enableAllPubSubComponents(s));
    UA_Server_disableAllPubSubComponents(s);
    UA_PubSubComponentType type;
    ASSERT_REJECTED(UA_Server_getPubSubComponentType(s, id, &type));
    ASSERT_REJECTED(UA_Server_getPubSubComponentParent(s, id, &out));
    size_t childrenSize = 0;
    UA_NodeId *children = NULL;
    ASSERT_REJECTED(UA_Server_getPubSubComponentChildren(s, id, &childrenSize, &children));
#ifdef UA_ENABLE_PUBSUB_FILE_CONFIG
    ASSERT_REJECTED(UA_Server_loadPubSubConfigFromByteString(s, buf));
    ASSERT_REJECTED(UA_Server_writePubSubConfigurationToByteString(s, &buf));
#endif

    UA_PubSubConnectionConfig cc = {0};
    cc.name = UA_STRING("connection");
    ASSERT_REJECTED(UA_Server_addPubSubConnection(s, &cc, &out));
    ASSERT_REJECTED(UA_Server_getPubSubConnectionConfig(s, id, &cc));
    ASSERT_REJECTED(UA_Server_updatePubSubConnectionConfig(s, id, &cc));
    ASSERT_REJECTED(UA_Server_processPubSubConnectionReceive(s, id, buf));
    ASSERT_COMPONENT_REJECTED(PubSubConnection);

    UA_PublishedDataSetConfig pc = {0};
    pc.name = UA_STRING("published");
    ASSERT_REJECTED(UA_Server_addPublishedDataSet(s, &pc, &out).addResult);
    ASSERT_REJECTED(UA_Server_getPublishedDataSetConfig(s, id, &pc));
    ASSERT_REJECTED(UA_Server_updatePublishedDataSetConfig(s, id, &pc));
    UA_DataSetMetaDataType metaData;
    ASSERT_REJECTED(UA_Server_getPublishedDataSetMetaData(s, id, &metaData));
    ASSERT_REJECTED(UA_Server_removePublishedDataSet(s, id));
    UA_DataSetFieldConfig fc;
    memset(&fc, 0, sizeof(fc));
    ASSERT_REJECTED(UA_Server_addDataSetField(s, id, &fc, &out).result);
    ASSERT_REJECTED(UA_Server_getDataSetFieldConfig(s, id, &fc));
    ASSERT_REJECTED(UA_Server_removeDataSetField(s, id).result);

    UA_WriterGroupConfig wc = {0};
    wc.name = UA_STRING("writers");
    ASSERT_REJECTED(UA_Server_addWriterGroup(s, id, &wc, &out));
    ASSERT_REJECTED(UA_Server_getWriterGroupConfig(s, id, &wc));
    ASSERT_REJECTED(UA_Server_updateWriterGroupConfig(s, id, &wc));
    ASSERT_REJECTED(UA_Server_getWriterGroupState(s, id, &state));
    ASSERT_REJECTED(UA_Server_triggerWriterGroupPublish(s, id));
    UA_DateTime timestamp;
    ASSERT_REJECTED(UA_Server_getWriterGroupLastPublishTimestamp(s, id, &timestamp));
    ASSERT_REJECTED(UA_Server_setWriterGroupEncryptionKeys(s, id, 1, buf, buf, buf));
    UA_PubSubOffsetTable table;
    ASSERT_REJECTED(UA_Server_computeWriterGroupOffsetTable(s, id, &table));
    ASSERT_COMPONENT_REJECTED(WriterGroup);

    UA_DataSetWriterConfig dc = {0};
    dc.name = UA_STRING("writer");
    ASSERT_REJECTED(UA_Server_addDataSetWriter(s, id, id, &dc, &out));
    ASSERT_REJECTED(UA_Server_getDataSetWriterConfig(s, id, &dc));
    ASSERT_REJECTED(UA_Server_updateDataSetWriterConfig(s, id, &dc));
    ASSERT_REJECTED(UA_Server_getDataSetWriterState(s, id, &state));
    ASSERT_COMPONENT_REJECTED(DataSetWriter);

    UA_ReaderGroupConfig gc = {0};
    gc.name = UA_STRING("readers");
    ASSERT_REJECTED(UA_Server_addReaderGroup(s, id, &gc, &out));
    ASSERT_REJECTED(UA_Server_getReaderGroupConfig(s, id, &gc));
    ASSERT_REJECTED(UA_Server_updateReaderGroupConfig(s, id, &gc));
    ASSERT_REJECTED(UA_Server_getReaderGroupState(s, id, &state));
    ASSERT_REJECTED(UA_Server_setReaderGroupEncryptionKeys(s, id, 1, buf, buf, buf));
    ASSERT_COMPONENT_REJECTED(ReaderGroup);

    UA_DataSetReaderConfig rc = {0};
    rc.name = UA_STRING("reader");
    ASSERT_REJECTED(UA_Server_addDataSetReader(s, id, &rc, &out));
    ASSERT_REJECTED(UA_Server_getDataSetReaderConfig(s, id, &rc));
    ASSERT_REJECTED(UA_Server_updateDataSetReaderConfig(s, id, &rc));
    ASSERT_REJECTED(UA_Server_getDataSetReaderState(s, id, &state));
    UA_FieldTargetDataType target = {0};
    ASSERT_REJECTED(UA_Server_setDataSetReaderTargetVariables(s, id, 1, &target));
    ASSERT_REJECTED(UA_Server_computeDataSetReaderOffsetTable(s, id, &table));
    ASSERT_COMPONENT_REJECTED(DataSetReader);

    UA_SubscribedDataSetConfig sd = {0};
    sd.name = UA_STRING("subscribed");
    ASSERT_REJECTED(UA_Server_addSubscribedDataSet(s, &sd, &out));
    ASSERT_REJECTED(UA_Server_getSubscribedDataSetConfig(s, id, &sd));
    ASSERT_REJECTED(UA_Server_updateSubscribedDataSetConfig(s, id, &sd));
    ASSERT_REJECTED(UA_Server_removeSubscribedDataSet(s, id));

#ifdef UA_ENABLE_PUBSUB_SKS
    UA_SecurityGroupConfig sg = {0};
    sg.securityGroupName = UA_STRING("security");
    ASSERT_REJECTED(UA_Server_addSecurityGroup(s, UA_NS0ID(PUBLISHSUBSCRIBE_SECURITYGROUPS),
                                               &sg, &out));
    ASSERT_REJECTED(UA_Server_removeSecurityGroup(s, id));
    UA_ClientConfig client = {0};
    ASSERT_REJECTED(UA_Server_setSksClient(s, UA_STRING("security"), &client,
                                           "opc.tcp://localhost:4840", NULL, NULL));
    ASSERT_REJECTED(UA_Server_setWriterGroupActivateKey(s, id));
    ASSERT_REJECTED(UA_Server_setReaderGroupActivateKey(s, id));
#endif
    ck_assert_uint_eq(UA_Server_delete(s), UA_STATUSCODE_GOOD);
} END_TEST

int
main(void) {
    Suite *suite = suite_create("PubSub creation rollback");
    TCase *tc = tcase_create("Registration");
    tcase_add_checked_fixture(tc, setup, teardown);
    tcase_add_test(tc, FunctionsWithoutPubSub);
    tcase_add_loop_test(tc, RemoveDuringLink, 0, 6);
#ifdef UA_ENABLE_PUBSUB_INFORMATIONMODEL
    tcase_add_loop_test(tc, ReaderCreationRollback, 0, 3);
    tcase_add_test(tc, TransferredNodeSurvivesVeto);
    tcase_add_test(tc, ConnectionRepresentationFailure);
    tcase_add_loop_test(tc, UnfinishedConnection, 0, 2);
    tcase_add_loop_test(tc, RejectedSubtreeLeavesTransportAlone, 0, 4);
#endif
    tcase_add_test(tc, RegistrationCanPopulateChildren);
    tcase_add_loop_test(tc, NestedActivationOnce, 0, 3);
    tcase_add_test(tc, ConnectionRollbackSkipsStateMachines);
    tcase_add_test(tc, EnableGroupsAfterAttachment);
    tcase_add_loop_test(tc, StopDuringActivation, 0, 4);
    tcase_add_test(tc, ParentConfiguresPendingWriter);
    tcase_add_loop_test(tc, SharedChannelLifetime, 0, 4);
    tcase_add_loop_test(tc, KeepGroupOnSharedChannelFailure, 0, 2);
    tcase_add_loop_test(tc, NativeActivationFailure, UA_PUBSUBCOMPONENT_CONNECTION,
                        UA_PUBSUBCOMPONENT_DATASETREADER + 1);
    tcase_add_loop_test(tc, RemovalRequiresDisable, 0, 10);
    tcase_add_loop_test(tc, RemoveReaderWithoutTarget, 0, 2);
    tcase_add_loop_test(tc, GroupStartsDuringDataSetRemoval, 0, 4);
    tcase_add_test(tc, MissingDataSetIsNotAHeartbeat);
    tcase_add_loop_test(tc, NativeAddAppliesEnabled, 0, 2);
    tcase_add_test(tc, DataSetsHaveNoLifecycleCallback);
    tcase_add_loop_test(tc, NativeLifecycleUpdatesEnabled, 0, 2);
    tcase_add_loop_test(tc, ComponentLifecycleVeto, 0, 4);
    tcase_add_test(tc, CreationDuringDispatch);
    tcase_add_test(tc, VetoBeforeWriterActivation);
    suite_add_tcase(suite, tc);
    SRunner *runner = srunner_create(suite);
    srunner_set_fork_status(runner, CK_NOFORK);
    srunner_run_all(runner, CK_NORMAL);
    int failed = srunner_ntests_failed(runner);
    srunner_free(runner);
    return failed ? EXIT_FAILURE : EXIT_SUCCESS;
}
