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

static UA_WriterGroupConfig childGroupConfig;
static unsigned childAttempts;

static void
addChildren(UA_Server *s, UA_NodeId id, UA_PubSubComponentType type, UA_StatusCode expected) {
    UA_ReaderGroupConfig rgc = {0};
    rgc.name = UA_STRING("child");
    UA_DataSetWriterConfig dwc = {0};
    dwc.name = UA_STRING("child");
    dwc.dataSetWriterId = 5;
    dwc.keyFrameCount = 1;
    UA_DataSetReaderConfig drc = {0};
    drc.name = UA_STRING("child");
    childAttempts++;
    if(type == UA_PUBSUBCOMPONENT_CONNECTION) {
        ck_assert_uint_eq(UA_Server_addWriterGroup(s, id, &childGroupConfig, NULL), expected);
        ck_assert_uint_eq(UA_Server_addReaderGroup(s, id, &rgc, NULL), expected);
    } else if(type == UA_PUBSUBCOMPONENT_WRITERGROUP) {
        ck_assert_uint_eq(UA_Server_addDataSetWriter(s, id, UA_NODEID_NULL, &dwc, NULL), expected);
    } else {
        ck_assert_uint_eq(UA_Server_addDataSetReader(s, id, &drc, NULL), expected);
    }
}

static UA_StatusCode
addChildrenDuringCreation(UA_Server *s, UA_NodeId id, UA_PubSubComponentType type,
                          UA_Boolean removing) {
    if(!removing)
        addChildren(s, id, type, UA_STATUSCODE_BADINVALIDSTATE);
    return UA_STATUSCODE_GOOD;
}

/* A veto of the creation must not drop registered children */
START_TEST(ChildrenNeedApprovedParent) {
    static const UA_PubSubComponentType types[] = {
        UA_PUBSUBCOMPONENT_CONNECTION, UA_PUBSUBCOMPONENT_WRITERGROUP,
        UA_PUBSUBCOMPONENT_READERGROUP
    };
    UA_WriterGroup *wg = createPublisher(0, 0);
    ck_assert_uint_eq(UA_Server_getWriterGroupConfig(server, wg->head.identifier,
                                                     &childGroupConfig), UA_STATUSCODE_GOOD);
    UA_PubSubConnection *c = readerGroup->linkedConnection;
    childAttempts = 0;
    server->config.pubSubConfig.componentLifecycleCallback = addChildrenDuringCreation;
    UA_NodeId id = UA_NODEID_NULL;
    UA_StatusCode res;
    if(_i == 0) {
        UA_PubSubConnectionConfig cc = c->config;
        cc.name = UA_STRING("parent");
        res = UA_Server_addPubSubConnection(server, &cc, &id);
    } else if(_i == 1) {
        res = UA_Server_addWriterGroup(server, c->head.identifier, &childGroupConfig, &id);
    } else {
        res = addReaderGroup(server, c, &id);
    }
    server->config.pubSubConfig.componentLifecycleCallback = NULL;
    ck_assert_uint_eq(res, UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(childAttempts, 1);
    addChildren(server, id, types[_i], UA_STATUSCODE_GOOD);
    UA_WriterGroupConfig_clear(&childGroupConfig);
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
#endif
    tcase_add_loop_test(tc, RemovalRequiresDisable, 0, 10);
    tcase_add_loop_test(tc, RemoveReaderWithoutTarget, 0, 2);
    tcase_add_loop_test(tc, GroupStartsDuringDataSetRemoval, 0, 4);
    tcase_add_loop_test(tc, ChildrenNeedApprovedParent, 0, 3);
    tcase_add_test(tc, DataSetsHaveNoLifecycleCallback);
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
