/* This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/. */

/* Combine every callback into the application with every action that the
 * application can take there. The EventLoop additionally runs from within the
 * callback. With the AddressSanitizer this finds data that is used after a
 * callback, but was released in it. */

#include "pubsub_publisher_fixture.h"

typedef enum {
    IN_PUBLISH_READ,
    IN_WRITER_OFFSET_READ,
    IN_READER_OFFSET_READ,
    IN_RECEIVE_WRITE,
    IN_FALLBACK_WRITE,
    IN_BEFORE_STATE_CHANGE,
    IN_STATE_CHANGE,
    IN_STATE_MACHINE,
    IN_ENABLE_ALL,
    IN_CREATION,
    IN_REMOVAL,
    IN_REMOVE_CONFIGURATION,
    PLACES
} Place;

static UA_NodeId connectionId, groupId, writerId, dataSetId, fieldId, readerGroupId, readerId;
static UA_NodeId writerIds[3];
static UA_ByteString packet;
static unsigned entered;   /* Nesting depth of the hook */
static unsigned calls;
static unsigned maxCalls;  /* How often the action runs */
static size_t action;

/* The DataSet can only change when all of its writers are disabled */
static UA_StatusCode
disableAll(void) {
    for(size_t i = 0; i < 3; i++)
        UA_Server_disableDataSetWriter(server, writerIds[i]);
    UA_Server_disableDataSetReader(server, readerId);
    UA_Server_disableWriterGroup(server, groupId);
    UA_Server_disableReaderGroup(server, readerGroupId);
    return UA_Server_disablePubSubConnection(server, connectionId);
}

static UA_StatusCode disableAndEnable(void) { disableAll(); return UA_Server_enableAllPubSubComponents(server); }
static UA_StatusCode removeWriter(void) { disableAll(); return UA_Server_removeDataSetWriter(server, writerId); }
static UA_StatusCode removeWriterGroup(void) { return UA_Server_removeWriterGroup(server, groupId); }
static UA_StatusCode removeReader(void) { disableAll(); return UA_Server_removeDataSetReader(server, readerId); }
static UA_StatusCode removeReaderGroup(void) { return UA_Server_removeReaderGroup(server, readerGroupId); }
static UA_StatusCode removeConnection(void) { return UA_Server_removePubSubConnection(server, connectionId); }
static UA_StatusCode removeDataSet(void) { disableAll(); return UA_Server_removePublishedDataSet(server, dataSetId); }
static UA_StatusCode removeField(void) { disableAll(); return UA_Server_removeDataSetField(server, fieldId).result; }

static UA_StatusCode
removeEverything(void) {
    lockServer(server);
    UA_StatusCode res = UA_PubSubManager_removeConfiguration(getPSM(server));
    unlockServer(server);
    return res;
}

static UA_StatusCode
addField(void) {
    disableAll();
    UA_DataSetFieldConfig fc;
    memset(&fc, 0, sizeof(fc));
    fc.field.variable.fieldNameAlias = UA_STRING("added");
    fc.field.variable.publishParameters.publishedVariable = targetId;
    fc.field.variable.publishParameters.attributeId = UA_ATTRIBUTEID_VALUE;
    return UA_Server_addDataSetField(server, dataSetId, &fc, NULL).result;
}

/* Then the replaced fields have to survive as well */
static UA_StatusCode
replaceFields(void) {
    UA_StatusCode res = addField();
    UA_StatusCode res2 = removeField();
    return res != UA_STATUSCODE_GOOD ? res : res2;
}

/* Exchange the entire content of the DataSet */
static UA_StatusCode
replaceDataSet(void) {
    disableAll();
    UA_PublishedDataSetConfig pc;
    memset(&pc, 0, sizeof(pc));
    pc.name = UA_STRING("source");
    pc.publishedDataSetType = UA_PUBSUB_DATASET_PUBLISHEDITEMS_TEMPLATE;
    return UA_Server_updatePublishedDataSetConfig(server, dataSetId, &pc);
}

static UA_StatusCode
addComponents(void) {
    disableAll();
    UA_WriterGroupConfig wc;
    UA_StatusCode res = UA_Server_getWriterGroupConfig(server, groupId, &wc);
    UA_NodeId id = UA_NODEID_NULL;
    if(res == UA_STATUSCODE_GOOD) {
        wc.writerGroupId = 77;
        res = UA_Server_addWriterGroup(server, connectionId, &wc, &id);
        UA_WriterGroupConfig_clear(&wc);
    }
    UA_DataSetWriterConfig dc;
    memset(&dc, 0, sizeof(dc));
    dc.name = UA_STRING("added");
    dc.dataSetWriterId = 99;
    UA_Server_addDataSetWriter(server, groupId, dataSetId, &dc, NULL);
    UA_ReaderGroupConfig rc;
    memset(&rc, 0, sizeof(rc));
    rc.name = UA_STRING("added");
    UA_Server_addReaderGroup(server, connectionId, &rc, NULL);
    return res;
}

#define UPDATE(TYPE, ID) do {                                                       \
    UA_##TYPE##Config config;                                                       \
    if(UA_Server_get##TYPE##Config(server, ID, &config) == UA_STATUSCODE_GOOD) {    \
        UA_StatusCode res2 = UA_Server_update##TYPE##Config(server, ID, &config);   \
        if(res == UA_STATUSCODE_GOOD)                                               \
            res = res2;                                                             \
        UA_##TYPE##Config_clear(&config);                                           \
    }                                                                               \
} while(0)

static UA_StatusCode
updateConfigs(void) {
    disableAll();
    UA_StatusCode res = UA_STATUSCODE_GOOD;
    UPDATE(DataSetWriter, writerId);
    UPDATE(DataSetReader, readerId);
    UPDATE(WriterGroup, groupId);
    UPDATE(ReaderGroup, readerGroupId);
    UPDATE(PubSubConnection, connectionId);
    return res;
}

static UA_StatusCode updateAndEnable(void) { updateConfigs(); return UA_Server_enableAllPubSubComponents(server); }

static UA_StatusCode
clearTargets(void) {
    disableAll();
    return UA_Server_setDataSetReaderTargetVariables(server, readerId, 0, NULL);
}

static UA_StatusCode publish(void) { return UA_Server_triggerWriterGroupPublish(server, groupId); }

static UA_StatusCode
receive(void) {
    lockServer(server);
    UA_PubSubConnection *c = UA_PubSubConnection_find(getPSM(server), connectionId);
    if(c)
        UA_PubSubConnection_process(getPSM(server), c, NULL, packet);
    unlockServer(server);
    return UA_STATUSCODE_GOOD;
}

static UA_StatusCode
computeOffsets(void) {
    UA_PubSubOffsetTable ot = {0};
    UA_StatusCode res = UA_Server_computeWriterGroupOffsetTable(server, groupId, &ot);
    if(res == UA_STATUSCODE_GOOD)
        UA_PubSubOffsetTable_clear(&ot);
    if(UA_Server_computeDataSetReaderOffsetTable(server, readerId, &ot) == UA_STATUSCODE_GOOD)
        UA_PubSubOffsetTable_clear(&ot);
    return res;
}

static UA_StatusCode publishAndRemove(void) { publish(); return removeConnection(); }

/* From this index on, the actions run again in their own callbacks */
#define RECURSIVE_ACTIONS 20
static UA_StatusCode (*const actions[])(void) = {
    disableAll, disableAndEnable, removeWriter, removeWriterGroup, removeReader,
    removeReaderGroup, removeConnection, removeDataSet, removeField, removeEverything,
    addField, replaceFields, replaceDataSet, addComponents, updateConfigs,
    updateAndEnable, clearTargets,
    publish, computeOffsets, publishAndRemove,
    publish, computeOffsets, receive, disableAndEnable, replaceFields, updateAndEnable
};
#define ACTIONS (sizeof(actions) / sizeof(actions[0]))

static void
hook(void) {
    if(calls >= maxCalls || (entered && action < RECURSIVE_ACTIONS))
        return;
    calls++;
    entered++;
    actions[action]();
    /* Release what can be released */
    UA_Server_run_iterate(server, false);
    UA_Server_run_iterate(server, false);
    entered--;
}

static void
onRead(UA_Server *s, const UA_NodeId *sessionId, void *sessionContext,
       const UA_NodeId *nodeId, void *nodeContext,
       const UA_NumericRange *range, const UA_DataValue *value) { hook(); }

static void
beforeStateChange(UA_Server *s, UA_NodeId id, UA_PubSubState *target) { hook(); }

static void
stateChange(UA_Server *s, UA_NodeId id, UA_PubSubState state, UA_StatusCode reason) { hook(); }

static UA_StatusCode
stateMachine(UA_Server *s, const UA_NodeId componentId, void *componentContext,
             UA_PubSubState *state, UA_PubSubState targetState) {
    hook();
    *state = targetState;
    return UA_STATUSCODE_GOOD;
}

static UA_StatusCode
lifecycle(UA_Server *s, const UA_NodeId id, UA_PubSubComponentType type, UA_Boolean removing) {
    hook();
    return UA_STATUSCODE_GOOD;
}

/* With a second field and target there is something left to do after the first
 * callback */
static void
addSecondMapping(UA_DataSetWriter *dsw) {
    UA_DataSetFieldConfig fc;
    memset(&fc, 0, sizeof(fc));
    fc.field.variable.fieldNameAlias = UA_STRING("second");
    fc.field.variable.publishParameters.publishedVariable = targetId;
    fc.field.variable.publishParameters.attributeId = UA_ATTRIBUTEID_VALUE;
    ck_assert_uint_eq(UA_Server_addDataSetField(server, dsw->connectedDataSet->head.identifier,
                                                &fc, NULL).result, UA_STATUSCODE_GOOD);

    UA_UadpDataSetReaderMessageDataType rm = {0};
    ck_assert_uint_eq(UA_ExtensionObject_setValueCopy(&reader->config.messageSettings, &rm,
        &UA_TYPES[UA_TYPES_UADPDATASETREADERMESSAGEDATATYPE]), UA_STATUSCODE_GOOD);
    UA_FieldMetaData fields[2];
    UA_FieldTargetDataType targets[2];
    fields[0] = reader->config.dataSetMetaData.fields[0];
    fields[0].valueRank = UA_VALUERANK_ANY; /* Offsets need to read the target */
    fields[1] = fields[0];
    targets[0] = reader->config.subscribedDataSet.target.targetVariables[0];
    targets[1] = targets[0];
    UA_DataSetReaderConfig next = reader->config;
    next.dataSetMetaData.fields = fields;
    next.dataSetMetaData.fieldsSize = 2;
    next.subscribedDataSet.target.targetVariables = targets;
    next.subscribedDataSet.target.targetVariablesSize = 2;
    reader->head.state = UA_PUBSUBSTATE_DISABLED;
    ck_assert_uint_eq(UA_Server_updateDataSetReaderConfig(server, reader->head.identifier, &next),
                      UA_STATUSCODE_GOOD);
    reader->hasReceived = true;
    reader->head.state = UA_PUBSUBSTATE_OPERATIONAL;
}

static unsigned skipReads;
static UA_StatusCode (*const rebuilds[])(void) = {
    addField, removeField, replaceFields, replaceDataSet, updateConfigs
};

/* Rebuild the DataSet and let everything run again */
static void
onRebuild(UA_Server *s, const UA_NodeId *sessionId, void *sessionContext,
          const UA_NodeId *nodeId, void *nodeContext,
          const UA_NumericRange *range, const UA_DataValue *value) {
    if(calls++ != skipReads)
        return;
    rebuilds[action]();
    UA_Server_run_iterate(server, false);
    UA_PubSubManager *psm = getPSM(server);
    UA_WriterGroup *wg = UA_WriterGroup_find(psm, groupId);
    wg->linkedConnection->head.state = UA_PUBSUBSTATE_OPERATIONAL;
    wg->head.state = UA_PUBSUBSTATE_OPERATIONAL;
    for(size_t i = 0; i < 3; i++)
        UA_DataSetWriter_find(psm, writerIds[i])->head.state = UA_PUBSUBSTATE_OPERATIONAL;
}

/* Removed components are freed once their channels have closed. How many
 * iterations that takes depends on the EventLoop. */
static void
waitForDelete(UA_PubSubManager *psm) {
    for(size_t i = 0; i < 100 && (i == 0 || psm->deleteList); i++)
        UA_Server_run_iterate(server, false);
    ck_assert_ptr_null(psm->deleteList);
    ck_assert(TAILQ_EMPTY(&psm->deletedFields));
}

/* The next run starts without components */
static void
removeComponents(void) {
    UA_Server_disableAllPubSubComponents(server);
    ck_assert_uint_eq(removeEverything(), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(UA_Server_deleteNode(server, targetId, true), UA_STATUSCODE_GOOD);
    waitForDelete(getPSM(server));
}

static void
stopEventLoop(void) {
    UA_EventLoop *el = server->config.eventLoop;
    el->stop(el);
    while(el->state != UA_EVENTLOOPSTATE_STOPPED)
        UA_Server_run_iterate(server, false);
}

static void
rebuildWhilePublishing(int encoding) {
    server->config.pubSubConfig.enableDeltaFrames = encoding == 2;
    UA_WriterGroup *wg = createPublisher(3, 0);
    wg->config.maxEncapsulatedDataSetMessageCount = 3;
    wg->linkedConnection->head.state = UA_PUBSUBSTATE_OPERATIONAL;
    connectionId = wg->linkedConnection->head.identifier;
    groupId = wg->head.identifier;
    readerGroupId = readerGroup->head.identifier;
    readerId = reader->head.identifier;
    size_t writers = 0;
    UA_DataSetWriter *w;
    LIST_FOREACH(w, &wg->writers, listEntry)
        writerIds[writers++] = w->head.identifier;
    w = LIST_FIRST(&wg->writers);
    writerId = w->head.identifier;
    dataSetId = w->connectedDataSet->head.identifier;
    fieldId = TAILQ_FIRST(&w->connectedDataSet->fields)->identifier;
    addSecondMapping(w);
    LIST_FOREACH(w, &wg->writers, listEntry) {
        w->config.keyFrameCount = 10;
        if(encoding == 1)
            w->config.dataSetFieldContentMask = UA_DATASETFIELDCONTENTMASK_RAWDATA;
    }
    if(encoding == 2) {
        PublishCapture first = capturePublishes(wg, 1);
        clearCapture(&first);
    }
    UA_ValueSourceNotifications n = {onRebuild, NULL};
    ck_assert_uint_eq(UA_Server_setVariableNode_internalValueSource(server, targetId, NULL, &n),
                      UA_STATUSCODE_GOOD);
    calls = 0;
    PublishCapture c = capturePublishes(wg, 1);
    clearCapture(&c);
    c = capturePublishes(wg, 2);
    clearCapture(&c);
}

/* Every rebuild at every read with Variant, RawData and delta frames. The
 * message can have old values or fail. It must not use released data. */
START_TEST(RebuildWhilePublishing) {
    action = (size_t)_i % 5;
    UA_EventLoop *el = server->config.eventLoop;
    ck_assert_uint_eq(el->start(el), UA_STATUSCODE_GOOD);
    for(skipReads = 0; skipReads < 6; skipReads++) {
        if(skipReads > 0)
            addReaderComponents();
        rebuildWhilePublishing(_i / 5);
        removeComponents();
    }
    stopEventLoop();
} END_TEST

static void
testPlace(Place place) {
    UA_WriterGroup *wg = createPublisher(3, 0);
    UA_PubSubManager *psm = getPSM(server);
    /* Two packets for publishing. The offsets describe a single one. */
    wg->config.maxEncapsulatedDataSetMessageCount = place == IN_WRITER_OFFSET_READ ? 3 : 2;
    UA_PubSubConnection *connection = wg->linkedConnection;
    connection->head.state = UA_PUBSUBSTATE_OPERATIONAL;
    UA_DataSetWriter *dsw = LIST_NEXT(LIST_FIRST(&wg->writers), listEntry);
    connectionId = connection->head.identifier;
    groupId = wg->head.identifier;
    writerId = dsw->head.identifier;
    size_t writers = 0;
    UA_DataSetWriter *w;
    LIST_FOREACH(w, &wg->writers, listEntry)
        writerIds[writers++] = w->head.identifier;
    ck_assert_uint_eq(writers, 3);
    dataSetId = dsw->connectedDataSet->head.identifier;
    fieldId = TAILQ_FIRST(&dsw->connectedDataSet->fields)->identifier;
    readerGroupId = readerGroup->head.identifier;
    readerId = reader->head.identifier;

    addSecondMapping(dsw);

    /* A received packet for the reader */
    PublishCapture sent = capturePublishes(wg, 1);
    ck_assert_uint_ge(sent.count, 1);
    packet = sent.messages[0];

    UA_ValueSourceNotifications n = {NULL, NULL};
    if(place <= IN_READER_OFFSET_READ)
        n.onRead = onRead;
    else if(place <= IN_FALLBACK_WRITE)
        n.onWrite = onRead;
    ck_assert_uint_eq(UA_Server_setVariableNode_internalValueSource(server, targetId, NULL, &n),
                      UA_STATUSCODE_GOOD);

    entered = calls = 0;
    maxCalls = action < RECURSIVE_ACTIONS ? 1 : 40;
    UA_PubSubConfiguration *config = &server->config.pubSubConfig;
    PublishCapture capture;
    memset(&capture, 0, sizeof(capture));
    switch(place) {
    case IN_PUBLISH_READ:
        capture = capturePublishes(wg, 1);
        break;
    case IN_WRITER_OFFSET_READ:
    case IN_READER_OFFSET_READ: {
        UA_PubSubOffsetTable ot = {0};
        UA_StatusCode res = place == IN_WRITER_OFFSET_READ ?
            UA_Server_computeWriterGroupOffsetTable(server, groupId, &ot) :
            UA_Server_computeDataSetReaderOffsetTable(server, readerId, &ot);
        ck_assert(res == UA_STATUSCODE_GOOD || ot.offsetsSize == 0);
        UA_PubSubOffsetTable_clear(&ot);
        break;
    }
    case IN_RECEIVE_WRITE:
        receive();
        break;
    case IN_FALLBACK_WRITE:
        UA_Server_disableDataSetReader(server, readerId);
        break;
    case IN_BEFORE_STATE_CHANGE:
        config->beforeStateChangeCallback = beforeStateChange;
        UA_Server_disablePubSubConnection(server, connectionId);
        break;
    case IN_STATE_CHANGE:
        config->stateChangeCallback = stateChange;
        UA_Server_disablePubSubConnection(server, connectionId);
        break;
    case IN_STATE_MACHINE:
        wg->config.customStateMachine = stateMachine;
        UA_Server_disableWriterGroup(server, groupId);
        break;
    case IN_ENABLE_ALL:
        disableAll();
        config->stateChangeCallback = stateChange;
        UA_Server_enableAllPubSubComponents(server);
        break;
    case IN_CREATION:
        config->componentLifecycleCallback = lifecycle;
        addComponents();
        break;
    case IN_REMOVAL:
        config->componentLifecycleCallback = lifecycle;
        removeConnection();
        break;
    default:
        config->stateChangeCallback = stateChange;
        removeEverything();
        break;
    }
    ck_assert_msg(calls >= 1 && entered == 0, "No callback in place %d", (int)place);

    /* Nothing is left behind once no callback is active */
    maxCalls = 0;
    waitForDelete(psm);
    ck_assert_uint_eq(server->sessionPopLimit, 0);
    config->beforeStateChangeCallback = NULL;
    config->stateChangeCallback = NULL;
    config->componentLifecycleCallback = NULL;
    clearCapture(&capture);
    clearCapture(&sent);

    removeComponents();
}

/* A server for each action. Its creation takes most of the time. */
START_TEST(ActionInCallback) {
    action = (size_t)_i;
    UA_EventLoop *el = server->config.eventLoop;
    ck_assert_uint_eq(el->start(el), UA_STATUSCODE_GOOD);
    for(int place = 0; place < PLACES; place++) {
        if(place > 0)
            addReaderComponents();
        testPlace((Place)place);
    }
    stopEventLoop();
} END_TEST

int main(void) {
    Suite *suite = suite_create("PubSub callbacks");
    TCase *tc = tcase_create("Callbacks");
    tcase_add_checked_fixture(tc, setup, teardown);
    tcase_add_loop_test(tc, RebuildWhilePublishing, 0, 15);
    tcase_add_loop_test(tc, ActionInCallback, 0, (int)ACTIONS);
    suite_add_tcase(suite, tc);
    SRunner *runner = srunner_create(suite);
    srunner_set_fork_status(runner, CK_NOFORK);
    srunner_run_all(runner, CK_NORMAL);
    int failures = srunner_ntests_failed(runner);
    srunner_free(runner);
    return failures == 0 ? EXIT_SUCCESS : EXIT_FAILURE;
}
