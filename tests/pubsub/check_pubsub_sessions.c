/* This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/. */

#include "pubsub_publisher_fixture.h"

static UA_NodeId
pushTargetSession(UA_Byte access) {
    ck_assert_uint_eq(UA_Server_writeAccessLevel(server, targetId, access), UA_STATUSCODE_GOOD);
    UA_NodeId session = newSession();
    ck_assert_uint_eq(UA_Server_pushSession(server, &session), UA_STATUSCODE_GOOD);
    return session;
}

START_TEST(ReaderStatusInUserSession) {
    /* A method caller can write values but cannot set their status directly. */
    UA_NodeId session = pushTargetSession(UA_ACCESSLEVELMASK_READ | UA_ACCESSLEVELMASK_WRITE);
    UA_DataValue dv;
    UA_DataValue_init(&dv);
    dv.hasStatus = true;
    dv.status = _i == 0 ? UA_STATUSCODE_BADOUTOFSERVICE : UA_STATUSCODE_BADNOCOMMUNICATION;
    ck_assert_uint_eq(UA_Server_writeDataValue(server, targetId, dv),
                      UA_STATUSCODE_BADWRITENOTSUPPORTED);
    assertTarget(true, 123, UA_STATUSCODE_GOOD);

    /* Assign the same restricted identity to the reader. */
    reader->config.sessionId = session;
    UA_PubSubState state = _i == 0 ? UA_PUBSUBSTATE_DISABLED : UA_PUBSUBSTATE_ERROR;
    lockServer(server);
    UA_StatusCode res = UA_DataSetReader_setPubSubState(getPSM(server), reader, state,
                                                       UA_STATUSCODE_GOOD);
    unlockServer(server);
    ck_assert_uint_eq(res, UA_STATUSCODE_GOOD);
    assertTarget(false, 0, dv.status);
    ck_assert_uint_eq(UA_Server_popSession(server), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(UA_Server_closeSession(server, &session), UA_STATUSCODE_GOOD);
} END_TEST

static UA_Byte
readOnlyAccess(UA_Server *s, UA_AccessControl *ac, const UA_NodeId *sessionId,
               void *sessionContext, const UA_NodeId *nodeId, void *nodeContext) {
    return UA_ACCESSLEVELMASK_READ;
}

static unsigned sessionAccesses;
static UA_NodeId expectedSession;
static UA_Byte sessionRights;

static UA_Byte
checkExecutionSession(UA_Server *s, UA_AccessControl *ac, const UA_NodeId *sessionId,
                      void *context, const UA_NodeId *nodeId, void *nodeContext) {
    if(!UA_NodeId_equal(nodeId, &targetId))
        return 0xff;
    ck_assert(UA_NodeId_equal(sessionId, &expectedSession));
    ck_assert_ptr_eq(context, &sessionRights);
    sessionAccesses++;
    return sessionRights;
}

static void
createExecutionSession(void) {
    sessionAccesses = 0;
    sessionRights = 0xff;
    ck_assert_uint_eq(UA_Server_createSession(server, &sessionRights, NULL, &expectedSession),
                      UA_STATUSCODE_GOOD);
    UA_Server_getConfig(server)->accessControl.getUserAccessLevel = checkExecutionSession;
}

static void
checkAdminRestored(void) {
    ck_assert_uint_eq(server->sessionStackDepth, 0);
    UA_NodeId current;
    ck_assert_uint_eq(UA_Server_getCurrentSessionId(server, &current), UA_STATUSCODE_GOOD);
    ck_assert(UA_NodeId_equal(&current, &server->adminSession.sessionId));
    UA_NodeId_clear(&current);
}

/************************************/
/* Standalone DataSet configuration */
/************************************/

/* A new session on the DataSet changes the identity of the next write.
 * The reader's own fallback policy and sample must survive the update. */
START_TEST(StandaloneSessionUpdate) {
    linkSubscribedDataSet(newSession());
    UA_NodeId id = reader->head.identifier;
    ck_assert_uint_eq(UA_Server_disableDataSetReader(server, id), UA_STATUSCODE_GOOD);
    UA_FieldTargetDataType tv = reader->config.subscribedDataSet.target.targetVariables[0];
    tv.overrideValueHandling = UA_OVERRIDEVALUEHANDLING_LASTUSABLEVALUE;
    ck_assert_uint_eq(UA_Server_setDataSetReaderTargetVariables(server, id, 1, &tv),
                      UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(UA_Server_enableDataSetReader(server, id), UA_STATUSCODE_GOOD);
    processValue(37, UA_STATUSCODE_GOOD);
    assertTarget(true, 37, UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(UA_Server_disableDataSetReader(server, id), UA_STATUSCODE_GOOD);

    createExecutionSession();
    UA_NodeId sdsId = reader->connectedDataSet->head.identifier;
    UA_SubscribedDataSetConfig update;
    ck_assert_uint_eq(UA_Server_getSubscribedDataSetConfig(server, sdsId, &update),
                      UA_STATUSCODE_GOOD);
    update.sessionId = _i ? UA_NODEID_NULL : expectedSession;
    if(_i)
        readerGroup->config.sessionId = expectedSession;
    ck_assert_uint_eq(UA_Server_updateSubscribedDataSetConfig(server, sdsId, &update),
                      UA_STATUSCODE_GOOD);
    UA_SubscribedDataSetConfig_clear(&update);

    ck_assert_uint_eq(UA_Server_enableDataSetReader(server, id), UA_STATUSCODE_GOOD);
    sessionAccesses = 0;
    processValue(48, UA_STATUSCODE_BADNOCOMMUNICATION);
    ck_assert_uint_gt(sessionAccesses, 0);
    assertTarget(true, 37, UA_STATUSCODE_UNCERTAINLASTUSABLEVALUE);
    checkAdminRestored();
} END_TEST

START_TEST(ReaderExecutionSession) {
    createExecutionSession();
    readerGroup->linkedConnection->config.sessionId = expectedSession;
    processValue(1, UA_STATUSCODE_GOOD);
    ck_assert_uint_gt(sessionAccesses, 0);
    assertTarget(true, 1, UA_STATUSCODE_GOOD);

    /* Skip an unknown group id and use the connection. */
    readerGroup->config.sessionId = UA_NODEID_NUMERIC(1, 123);
    sessionAccesses = 0;
    processValue(2, UA_STATUSCODE_GOOD);
    ck_assert_uint_gt(sessionAccesses, 0);
    assertTarget(true, 2, UA_STATUSCODE_GOOD);

    linkSubscribedDataSet(expectedSession);
    sessionAccesses = 0;
    processValue(3, UA_STATUSCODE_GOOD);
    ck_assert_uint_gt(sessionAccesses, 0);
    assertTarget(true, 3, UA_STATUSCODE_GOOD);

    /* Skip an unknown reader id and use the linked DataSet. */
    reader->config.sessionId = UA_NODEID_NUMERIC(1, 124);
    readerGroup->linkedConnection->config.sessionId = UA_NODEID_NULL;
    sessionAccesses = 0;
    processValue(4, UA_STATUSCODE_GOOD);
    ck_assert_uint_gt(sessionAccesses, 0);
    assertTarget(true, 4, UA_STATUSCODE_GOOD);

    /* A live identity denied access must never fall back to admin. */
    reader->config.sessionId = expectedSession;
    sessionRights = UA_ACCESSLEVELMASK_READ;
    processValue(5, UA_STATUSCODE_GOOD);
    assertTarget(true, 4, UA_STATUSCODE_GOOD);
    checkAdminRestored();

    /* The same restriction applies when a reader publishes its own status. */
    lockServer(server);
    UA_PubSubManager *psm = getPSM(server);
    UA_StatusCode res =
        UA_DataSetReader_setPubSubState(psm, reader, UA_PUBSUBSTATE_ERROR,
                                        UA_STATUSCODE_BADTIMEOUT);
    unlockServer(server);
    ck_assert_uint_eq(res, UA_STATUSCODE_BADUSERACCESSDENIED);
    assertTarget(true, 4, UA_STATUSCODE_GOOD);
    checkAdminRestored();
} END_TEST

START_TEST(ReaderClosedSessionAndCaller) {
    createExecutionSession();
    readerGroup->config.sessionId = expectedSession;
    processValue(7, UA_STATUSCODE_GOOD);
    ck_assert_uint_gt(sessionAccesses, 0);
    assertTarget(true, 7, UA_STATUSCODE_GOOD);

    /* A denial is final. After the assignment closes, the same write
     * inherits the background caller's admin permissions. */
    sessionRights = UA_ACCESSLEVELMASK_READ;
    sessionAccesses = 0;
    processValue(8, UA_STATUSCODE_GOOD);
    ck_assert_uint_gt(sessionAccesses, 0);
    assertTarget(true, 7, UA_STATUSCODE_GOOD);
    checkAdminRestored();

    ck_assert_uint_eq(UA_Server_closeSession(server, &expectedSession), UA_STATUSCODE_GOOD);
    sessionAccesses = 0;
    processValue(8, UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(sessionAccesses, 0);
    assertTarget(true, 8, UA_STATUSCODE_GOOD);
    checkAdminRestored();

    /* With the group session closed, the incoming reader uses the caller's
     * permissions. A denied write must leave the target unchanged. */
    createExecutionSession();
    sessionRights = UA_ACCESSLEVELMASK_READ;
    ck_assert_uint_eq(UA_Server_pushSession(server, &expectedSession), UA_STATUSCODE_GOOD);
    processValue(9, UA_STATUSCODE_GOOD);
    ck_assert_uint_gt(sessionAccesses, 0);
    checkCurrentSession(expectedSession);
    ck_assert_uint_eq(UA_Server_popSession(server), UA_STATUSCODE_GOOD);
    assertTarget(true, 8, UA_STATUSCODE_GOOD);
    checkAdminRestored();
} END_TEST

START_TEST(ReaderFallbackRequiresWriteAccess) {
    UA_Byte access = UA_ACCESSLEVELMASK_READ | UA_ACCESSLEVELMASK_WRITE;
    UA_StatusCode expected = UA_STATUSCODE_BADUSERACCESSDENIED;
    if(_i == 0) {
        access = UA_ACCESSLEVELMASK_READ;
    } else if(_i == 1) {
        UA_Server_getConfig(server)->accessControl.getUserAccessLevel = readOnlyAccess;
    } else {
        /* An override carrying a value and status still requires StatusWrite. */
        setMode(2);
        expected = UA_STATUSCODE_BADWRITENOTSUPPORTED;
    }
    UA_NodeId session = pushTargetSession(access);
    reader->config.sessionId = session;
    lockServer(server);
    UA_PubSubManager *psm = getPSM(server);
    UA_StatusCode res =
        UA_DataSetReader_setPubSubState(psm, reader, UA_PUBSUBSTATE_ERROR,
                                        UA_STATUSCODE_BADTIMEOUT);
    unlockServer(server);
    ck_assert_uint_eq(res, expected);
    assertTarget(true, 123, UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(UA_Server_popSession(server), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(UA_Server_closeSession(server, &session), UA_STATUSCODE_GOOD);
} END_TEST

START_TEST(PublishedDataSetSessionUpdate) {
    UA_WriterGroup *wg = createPublisher(1, 0);
    UA_DataSetWriter *dsw = LIST_FIRST(&wg->writers);
    UA_PublishedDataSet *pds = dsw->connectedDataSet;
    dsw->head.state = UA_PUBSUBSTATE_DISABLED;
    UA_NodeId id = pds->head.identifier;
    UA_PublishedDataSetConfig config;
    ck_assert_uint_eq(UA_Server_getPublishedDataSetConfig(server, id, &config),
                      UA_STATUSCODE_GOOD);
    ck_assert(UA_NodeId_isNull(&config.sessionId));

    UA_NodeId fieldId = TAILQ_FIRST(&pds->fields)->identifier;
    int context = 42;
    config.context = &context;
    /* The config retains an unresolved id for later lookups. */
    config.sessionId = UA_NODEID_STRING_ALLOC(1, "unknown");
    ck_assert_uint_eq(UA_Server_updatePublishedDataSetConfig(server, id, &config),
                      UA_STATUSCODE_GOOD);
    UA_PublishedDataSetConfig_clear(&config);
    ck_assert_uint_eq(UA_Server_getPublishedDataSetConfig(server, id, &config),
                      UA_STATUSCODE_GOOD);
    ck_assert_ptr_eq(config.context, &context);
    ck_assert(UA_NodeId_equal(&TAILQ_FIRST(&pds->fields)->identifier, &fieldId));
    UA_NodeId unknown = UA_NODEID_STRING(1, "unknown");
    ck_assert(UA_NodeId_equal(&config.sessionId, &unknown));
    ck_assert_uint_eq(pds->dataSetMetaData.fieldsSize, 1);
    UA_NodeId_clear(&config.sessionId);
    createExecutionSession();
    config.sessionId = expectedSession;
    ck_assert_uint_eq(UA_Server_updatePublishedDataSetConfig(server, id, &config),
                      UA_STATUSCODE_GOOD);
    UA_PublishedDataSetConfig_clear(&config);
    dsw->head.state = UA_PUBSUBSTATE_OPERATIONAL;
    PublishCapture capture = capturePublishes(wg, 1);
    ck_assert_uint_eq(capture.count, 1);
    clearCapture(&capture);
    ck_assert_uint_gt(sessionAccesses, 0);
    checkAdminRestored();
} END_TEST

/* Direct generation must select the writer just like a publishing cycle. */
START_TEST(DirectWriterSampling) {
    UA_WriterGroup *wg = createPublisher(1, 0);
    UA_DataSetWriter *writer = LIST_FIRST(&wg->writers);
    UA_NodeId caller = newSession();
    createExecutionSession();
    writer->config.sessionId = expectedSession;
    ck_assert_uint_eq(UA_Server_pushSession(server, &caller), UA_STATUSCODE_GOOD);

    UA_DataSetMessage msg;
    lockServer(server);
    ck_assert_uint_eq(UA_DataSetWriter_generateDataSetMessage(getPSM(server), writer, &msg),
                      UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(writer->nextSequenceNumber, 0);
    ck_assert_int_eq(writer->lastDataSetMessageTime, 0);
    ck_assert_uint_gt(sessionAccesses, 0);
    ck_assert_uint_eq(msg.fieldCount, 1);
    UA_DataSetMessage_clear(&msg);
    checkCurrentSession(caller);

    /* A failed sample must unwind the same frame. RawData cannot replace the
     * missing value without a known type. */
    UA_DataSetField *field = TAILQ_FIRST(&writer->connectedDataSet->fields);
    UA_NodeId *variable = &field->config.field.variable.publishParameters.publishedVariable;
    UA_NodeId_clear(variable);
    *variable = UA_NODEID_NUMERIC(1, 999999);
    writer->connectedDataSet->dataSetMetaData.fields[0].dataType =
        UA_NODEID_NUMERIC(1, 999999);
    writer->config.dataSetFieldContentMask = UA_DATASETFIELDCONTENTMASK_RAWDATA;
    ck_assert_uint_eq(UA_DataSetWriter_generateDataSetMessage(getPSM(server), writer, &msg),
                      UA_STATUSCODE_BADTYPEMISMATCH);
    checkCurrentSession(caller);
    unlockServer(server);
    ck_assert_uint_eq(UA_Server_popSession(server), UA_STATUSCODE_GOOD);
    checkAdminRestored();
} END_TEST

START_TEST(WriterExecutionSession) {
    UA_WriterGroup *wg = createPublisher(1, 0);
    UA_DataSetWriter *dsw = LIST_FIRST(&wg->writers);
    UA_PublishedDataSet *pds = dsw->connectedDataSet;
    createExecutionSession();
    UA_NodeId *ids[] = {&wg->linkedConnection->config.sessionId,
                        &wg->config.sessionId, &pds->config.sessionId,
                        &dsw->config.sessionId};
    for(size_t i = 0; i < 4; i++) {
        if(i > 0)
            *ids[i-1] = UA_NODEID_NUMERIC(1, 123);
        *ids[i] = expectedSession;
        sessionAccesses = 0;
        PublishCapture capture = capturePublishes(wg, 1);
        ck_assert_uint_eq(capture.count, 1);
        clearCapture(&capture);
        ck_assert_uint_gt(sessionAccesses, 0);
        checkAdminRestored();
    }

    /* Promoting a field must not require another access check. */
    promoteFirstField(wg);
    unsigned ordinary = sessionAccesses;
    sessionAccesses = 0;
    PublishCapture capture = capturePublishes(wg, 1);
    ck_assert_uint_eq(capture.count, 1);
    clearCapture(&capture);
    ck_assert_uint_eq(sessionAccesses, ordinary);
    checkAdminRestored();

    ck_assert_uint_eq(UA_Server_closeSession(server, &expectedSession), UA_STATUSCODE_GOOD);
    sessionAccesses = 0;
    capture = capturePublishes(wg, 1);
    ck_assert_uint_eq(capture.count, 1);
    clearCapture(&capture);
    ck_assert_uint_eq(sessionAccesses, 0);
    ck_assert_uint_eq(dsw->head.state, UA_PUBSUBSTATE_OPERATIONAL);
    checkAdminRestored();
} END_TEST

static UA_NodeId sessionA, sessionB;
static unsigned readsA, readsB, readsAdmin;

static void
traceRead(UA_Server *s, const UA_NodeId *id, void *sc, const UA_NodeId *node,
          void *nc, const UA_NumericRange *range, const UA_DataValue *value) {
    if(UA_NodeId_equal(id, &sessionA)) {
        /* The first writer samples before the second. */
        ck_assert_uint_eq(readsB, 0);
        readsA++;
    } else if(UA_NodeId_equal(id, &sessionB)) {
        readsB++;
    } else {
        ck_assert(UA_NodeId_equal(id, &s->adminSession.sessionId));
        readsAdmin++;
    }
}

static void
prepareTrace(void) {
    sessionA = newSession();
    sessionB = newSession();
    UA_ValueSourceNotifications n = {0};
    n.onRead = traceRead;
    ck_assert_uint_eq(UA_Server_setVariableNode_internalValueSource(server, targetId, NULL, &n),
                      UA_STATUSCODE_GOOD);
    readsA = readsB = readsAdmin = 0;
}

START_TEST(ManualPacketSession) {
    UA_WriterGroup *wg = createPublisher(1, 0);
    UA_NodeId connectionId = wg->linkedConnection->head.identifier;
    PublishCapture capture = capturePublishes(wg, 1);
    ck_assert_uint_eq(capture.count, 1);
    processValue(8, UA_STATUSCODE_GOOD);
    assertTarget(true, 8, UA_STATUSCODE_GOOD);

    /* A read-only caller can trigger the assigned reader. Once the assignment
     * is gone, the same packet cannot be written with the caller's rights. */
    createExecutionSession();
    sessionRights = UA_ACCESSLEVELMASK_READ;
    reader->config.sessionId = server->adminSession.sessionId;
    ck_assert_uint_eq(UA_Server_pushSession(server, &expectedSession), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(UA_Server_processPubSubConnectionReceive(server, connectionId,
        capture.messages[0]), UA_STATUSCODE_GOOD);
    checkCurrentSession(expectedSession);
    ck_assert_uint_eq(sessionAccesses, 0);
    ck_assert_uint_eq(UA_Server_popSession(server), UA_STATUSCODE_GOOD);
    assertTarget(true, 123, UA_STATUSCODE_GOOD);

    reader->config.sessionId = UA_NODEID_NULL;
    processValue(8, UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(UA_Server_pushSession(server, &expectedSession), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(UA_Server_processPubSubConnectionReceive(server, connectionId,
        capture.messages[0]), UA_STATUSCODE_GOOD);
    checkCurrentSession(expectedSession);
    ck_assert_uint_gt(sessionAccesses, 0);
    ck_assert_uint_eq(UA_Server_popSession(server), UA_STATUSCODE_GOOD);
    assertTarget(true, 8, UA_STATUSCODE_GOOD);
    clearCapture(&capture);
    checkAdminRestored();
} END_TEST

START_TEST(NestedDataSessions) {
    UA_WriterGroup *wg = createPublisher(1, 0);
    UA_DataSetWriter *dsw = LIST_FIRST(&wg->writers);
    prepareTrace();
    dsw->config.sessionId = sessionA;
    ck_assert_uint_eq(UA_Server_pushSession(server, &sessionB), UA_STATUSCODE_GOOD);

    /* Manual and timer-driven publishing both use A until it closes. */
    UA_Boolean timer = (_i != 0);
    PublishCapture capture = capturePublications(wg, 1, timer, UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(capture.count, 1);
    clearCapture(&capture);
    ck_assert_uint_eq(readsA, 1);
    ck_assert_uint_eq(readsB, 0);
    checkCurrentSession(sessionB);

    ck_assert_uint_eq(UA_Server_closeSession(server, &sessionA), UA_STATUSCODE_GOOD);
    capture = capturePublications(wg, 1, timer, UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(capture.count, 1);
    clearCapture(&capture);
    ck_assert_uint_eq(readsA, 1);
    ck_assert_uint_eq(readsB, 1);
    ck_assert_uint_eq(readsAdmin, 0);
    checkCurrentSession(sessionB);
    ck_assert_uint_eq(UA_Server_popSession(server), UA_STATUSCODE_GOOD);
    checkAdminRestored();
} END_TEST

START_TEST(PromotedFieldsKeepWriterIdentity) {
    /* Both writers read the same source once under their own session,
     * including when both use the unassigned writer id zero. */
    UA_WriterGroup *wg = createPublisherWithIds(2, 0, _i ? 17 : 0);
    UA_DataSetWriter *first = LIST_FIRST(&wg->writers);
    UA_DataSetWriter *second = LIST_NEXT(first, listEntry);
    promoteFirstField(wg);
    prepareTrace();
    first->config.sessionId = sessionA;
    second->config.sessionId = sessionB;
    PublishCapture capture = capturePublishes(wg, 1);
    ck_assert_uint_eq(capture.count, 2);
    clearCapture(&capture);
    ck_assert_uint_eq(readsA, 1);
    ck_assert_uint_eq(readsB, 1);
    ck_assert_uint_eq(readsAdmin, 0);
    checkAdminRestored();
} END_TEST

static UA_StatusCode
computeOffsets(UA_WriterGroup *wg) {
    UA_PubSubOffsetTable ot = {0};
    UA_StatusCode res = wg ?
        UA_Server_computeWriterGroupOffsetTable(server, wg->head.identifier, &ot) :
        UA_Server_computeDataSetReaderOffsetTable(server, reader->head.identifier, &ot);
    UA_PubSubOffsetTable_clear(&ot);
    return res;
}

enum {
    OFFSET_CALLER, OFFSET_CONNECTION, OFFSET_GROUP, OFFSET_DATASET,
    OFFSET_READER_OR_WRITER, OFFSET_LEVELS
};

/* Exercise every assignment level first on a reader, then on a writer. */
START_TEST(OffsetSessionHierarchy) {
    UA_WriterGroup *wg = NULL;
    UA_NodeId *ids[OFFSET_LEVELS] = {NULL};
    ids[OFFSET_CONNECTION] = &readerGroup->linkedConnection->config.sessionId;
    if(_i >= OFFSET_LEVELS) {
        wg = createPublisher(1, 0);
        UA_DataSetWriter *dsw = LIST_FIRST(&wg->writers);
        ids[OFFSET_GROUP] = &wg->config.sessionId;
        ids[OFFSET_DATASET] = &dsw->connectedDataSet->config.sessionId;
        ids[OFFSET_READER_OR_WRITER] = &dsw->config.sessionId;
    } else {
        linkSubscribedDataSet(UA_NODEID_NULL);
        UA_UadpDataSetReaderMessageDataType rm;
        UA_UadpDataSetReaderMessageDataType_init(&rm);
        ck_assert_uint_eq(UA_ExtensionObject_setValueCopy(&reader->config.messageSettings, &rm,
            &UA_TYPES[UA_TYPES_UADPDATASETREADERMESSAGEDATATYPE]), UA_STATUSCODE_GOOD);
        /* Force a target read to determine the actual rank. */
        reader->config.dataSetMetaData.fields[0].valueRank = UA_VALUERANK_ANY;
        ids[OFFSET_GROUP] = &readerGroup->config.sessionId;
        ids[OFFSET_DATASET] = &reader->connectedDataSet->config.sessionId;
        ids[OFFSET_READER_OR_WRITER] = &reader->config.sessionId;
    }
    prepareTrace();
    int level = _i % OFFSET_LEVELS;
    for(int i = OFFSET_CONNECTION; i <= level; i++)
        *ids[i] = (i == level) ? sessionA : sessionB;
    ck_assert_uint_eq(computeOffsets(wg), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(readsAdmin, level == OFFSET_CALLER);
    ck_assert_uint_eq(readsA, level != OFFSET_CALLER);
    ck_assert_uint_eq(readsB, 0);
    checkAdminRestored();

    /* A live assignment takes precedence over a non-admin caller. Without
     * one, offset computation uses the caller for both readers and writers. */
    readsA = readsB = readsAdmin = 0;
    ck_assert_uint_eq(UA_Server_pushSession(server, &sessionB), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(computeOffsets(wg), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(readsA, level != OFFSET_CALLER);
    ck_assert_uint_eq(readsB, level == OFFSET_CALLER);
    ck_assert_uint_eq(readsAdmin, 0);
    checkCurrentSession(sessionB);
    ck_assert_uint_eq(UA_Server_popSession(server), UA_STATUSCODE_GOOD);
    checkAdminRestored();

    if(level != OFFSET_CALLER) {
        readsA = readsB = readsAdmin = 0;
        ck_assert_uint_eq(UA_Server_closeSession(server, &sessionA), UA_STATUSCODE_GOOD);
        ck_assert_uint_eq(computeOffsets(wg), UA_STATUSCODE_GOOD);
        ck_assert_uint_eq(readsA, 0);
        ck_assert_uint_eq(readsB, level > OFFSET_CONNECTION);
        ck_assert_uint_eq(readsAdmin, level == OFFSET_CONNECTION);
        ck_assert(UA_NodeId_equal(ids[level], &sessionA));
        checkAdminRestored();
    }
} END_TEST

/* Record all three callback phases independently for every component. */
enum {
    BEFORE_CHANGE = 1,
    CUSTOM_MACHINE = 2,
    AFTER_CHANGE = 4,
    ALL_PHASES = BEFORE_CHANGE | CUSTOM_MACHINE | AFTER_CHANGE
};

typedef struct {
    UA_PubSubComponentHead *head;
    UA_NodeId expected;
    unsigned phases;
} StateTrace;

static StateTrace traces[5];

static void
recordPhase(UA_Server *s, UA_NodeId id, unsigned phase) {
    for(size_t i = 0; i < 5; i++) {
        StateTrace *trace = &traces[i];
        if(!trace->head || !UA_NodeId_equal(&trace->head->identifier, &id))
            continue;
        ck_assert(UA_NodeId_equal(&currentSession(s)->sessionId, &trace->expected));
        ck_assert_uint_eq(trace->phases & phase, 0);
        trace->phases |= phase;
        return;
    }
    ck_abort_msg("Unexpected component callback");
}

static void
beforeChange(UA_Server *s, UA_NodeId id, UA_PubSubState *target) {
    recordPhase(s, id, BEFORE_CHANGE);
}

static UA_StatusCode
customChange(UA_Server *s, UA_NodeId id, void *ctx, UA_PubSubState *state,
             UA_PubSubState target) {
    recordPhase(s, id, CUSTOM_MACHINE);
    *state = UA_PUBSUBSTATE_DISABLED;
    return UA_STATUSCODE_GOOD;
}

static void
afterChange(UA_Server *s, UA_NodeId id, UA_PubSubState state, UA_StatusCode status) {
    recordPhase(s, id, AFTER_CHANGE);
}

static void
traceReaderChanges(void) {
    memset(traces, 0, sizeof(traces));
    traces[0].head = &reader->head;
    traces[0].expected = expectedSession;
    server->config.pubSubConfig.beforeStateChangeCallback = beforeChange;
    server->config.pubSubConfig.stateChangeCallback = afterChange;
}

static void
traceGroupAndReader(void) {
    readerGroup->config.sessionId = newSession();
    memset(traces, 0, sizeof(traces));
    traces[0].head = &readerGroup->head;
    traces[0].expected = readerGroup->config.sessionId;
    traces[1].head = &reader->head;
    traces[1].expected = expectedSession;
}

static void
stopTracing(void) {
    server->config.pubSubConfig.beforeStateChangeCallback = NULL;
    server->config.pubSubConfig.stateChangeCallback = NULL;
}

START_TEST(ManualPublishFailureSessions) {
    UA_WriterGroup *wg = createPublisher(1, 0);
    UA_DataSetWriter *dsw = LIST_FIRST(&wg->writers);
    UA_PubSubConnection *c = wg->linkedConnection;
    c->head.state = UA_PUBSUBSTATE_OPERATIONAL;
    /* Keep the fixture's subscriber from writing back to the source. */
    readerGroup->head.state = UA_PUBSUBSTATE_DISABLED;
    reader->head.state = UA_PUBSUBSTATE_DISABLED;

    UA_PubSubComponentHead *heads[] = {&c->head, &wg->head, &dsw->head};
    UA_NodeId *ids[] = {&c->config.sessionId, &wg->config.sessionId, &dsw->config.sessionId};
    createExecutionSession();
    sessionRights = UA_ACCESSLEVELMASK_READ;
    memset(traces, 0, sizeof(traces));
    for(size_t i = 0; i < 3; i++) {
        *ids[i] = (i == 2) ? expectedSession : newSession();
        traces[i].head = heads[i];
        traces[i].expected = *ids[i];
    }

    /* The writer samples under its own session. On send failure each
     * component reports the transition under its own session as well. */
    UA_NodeId caller = newSession();
    ck_assert_uint_eq(UA_Server_pushSession(server, &caller), UA_STATUSCODE_GOOD);
    server->config.pubSubConfig.stateChangeCallback = afterChange;
    PublishCapture capture = capturePublications(wg, 1, false, UA_STATUSCODE_BADCOMMUNICATIONERROR);
    server->config.pubSubConfig.stateChangeCallback = NULL;
    ck_assert_uint_gt(sessionAccesses, 0);
    ck_assert_uint_eq(capture.count, 1);
    /* The transport received the packet. Its error cannot undo handoff. */
    ck_assert_uint_eq(dsw->nextSequenceNumber, 1);
    ck_assert_int_gt(dsw->lastDataSetMessageTime, 0);
    ck_assert_int_eq(wg->lastPublishTimeStamp, dsw->lastDataSetMessageTime);
    ck_assert_uint_eq(wg->sequenceNumber, 1);
    clearCapture(&capture);
    ck_assert_uint_eq(c->head.state, UA_PUBSUBSTATE_ERROR);
    ck_assert_uint_eq(wg->head.state, UA_PUBSUBSTATE_ERROR);
    ck_assert_uint_eq(dsw->head.state, UA_PUBSUBSTATE_PAUSED);
    for(size_t i = 0; i < 3; i++)
        ck_assert_uint_eq(traces[i].phases, AFTER_CHANGE);
    checkCurrentSession(caller);
    ck_assert_uint_eq(UA_Server_popSession(server), UA_STATUSCODE_GOOD);
    checkAdminRestored();
} END_TEST

START_TEST(ConnectionStatePropagates) {
    UA_WriterGroup *wg = createPublisher(1, 0);
    UA_DataSetWriter *writer = LIST_FIRST(&wg->writers);
    UA_PubSubConnection *c = wg->linkedConnection;
    c->head.state = UA_PUBSUBSTATE_OPERATIONAL;
    createExecutionSession();
    reader->config.sessionId = expectedSession;
    if(_i == 0) {
        ck_assert_uint_eq(UA_Server_disablePubSubConnection(server, c->head.identifier),
                          UA_STATUSCODE_GOOD);
        ck_assert_uint_eq(c->head.state, UA_PUBSUBSTATE_DISABLED);
    } else {
        lockServer(server);
        UA_PubSubManager *psm = getPSM(server);
        UA_StatusCode res =
            UA_PubSubConnection_setPubSubState(psm, c, UA_PUBSUBSTATE_ERROR);
        ck_assert_uint_eq(res, UA_STATUSCODE_GOOD);
        unlockServer(server);
        ck_assert_uint_eq(c->head.state, UA_PUBSUBSTATE_ERROR);
    }
    ck_assert_uint_gt(sessionAccesses, 0);
    ck_assert_uint_eq(readerGroup->head.state, UA_PUBSUBSTATE_PAUSED);
    ck_assert_uint_eq(reader->head.state, UA_PUBSUBSTATE_PAUSED);
    ck_assert_uint_eq(wg->head.state, UA_PUBSUBSTATE_PAUSED);
    ck_assert_uint_eq(writer->head.state, UA_PUBSUBSTATE_PAUSED);
    checkAdminRestored();
} END_TEST

static void
checkReaderSession(UA_Session *expected) {
    UA_Byte depth = server->sessionStackDepth;
    UA_Session *caller = currentSession(server);
    ck_assert_uint_eq(UA_PubSubComponent_pushSession(server, &reader->head),
                      UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(server->sessionStackDepth, depth + 1);
    ck_assert_ptr_eq(currentSession(server), expected);
    popSession(server);
    ck_assert_uint_eq(server->sessionStackDepth, depth);
    ck_assert_ptr_eq(currentSession(server), caller);
}

/* Only an activated assignment may replace the null caller. An unavailable
 * assignment still pushes a protected frame and leaves the configured id alone. */
START_TEST(ComponentSessionLiveness) {
    UA_NodeId id = newSession();
    reader->config.sessionId = id;
    lockServer(server);
    UA_Session *session = getSessionById(server, &id);
    ck_assert_ptr_nonnull(session);
    ck_assert_uint_eq(pushSession(server, NULL), UA_STATUSCODE_GOOD);
    switch(_i) {
    case 1:
        session->state = UA_SESSIONSTATE_CREATED;
        break;
    case 2:
        session->validTill = UA_INT64_MIN;
        break;
    case 3:
        ck_assert_uint_eq(UA_Server_closeSession(server, &id), UA_STATUSCODE_GOOD);
        break;
    }
    checkReaderSession(_i ? &server->nullSession : session);
    ck_assert(UA_NodeId_equal(&reader->config.sessionId, &id));
    ck_assert_uint_eq(server->sessionStackDepth, 1);
    ck_assert_ptr_eq(currentSession(server), &server->nullSession);
    popSession(server);
    unlockServer(server);
    checkAdminRestored();
} END_TEST

START_TEST(DynamicSessionInheritance) {
    createExecutionSession();
    UA_NodeId parent = newSession();
    UA_PubSubConnection *c = readerGroup->linkedConnection;
    c->config.sessionId = parent;
    lockServer(server);
    /* A null assignment follows the live hierarchy. Changing the parent
     * does not materialize an id in the reader configuration. */
    checkReaderSession(getSessionById(server, &parent));
    readerGroup->config.sessionId = expectedSession;
    checkReaderSession(getSessionById(server, &expectedSession));
    ck_assert(UA_NodeId_isNull(&reader->config.sessionId));

    /* The reader must override even a non-admin parent and restore it. */
    readerGroup->config.sessionId = parent;
    reader->config.sessionId = expectedSession;
    ck_assert_uint_eq(UA_PubSubComponent_pushSession(server, &readerGroup->head),
                      UA_STATUSCODE_GOOD);
    checkCurrentSession(parent);
    processValue(42, UA_STATUSCODE_GOOD);
    ck_assert_uint_gt(sessionAccesses, 0);
    checkCurrentSession(parent);
    ck_assert_uint_eq(server->sessionStackDepth, 1);
    popSession(server);
    unlockServer(server);
    assertTarget(true, 42, UA_STATUSCODE_GOOD);
    checkAdminRestored();

    /* Inactive and unknown assignments inherit without changing the config.
     * Reactivation must take effect on the next operation. */
    readerGroup->config.sessionId = UA_NODEID_NUMERIC(1, 123);
    c->config.sessionId = expectedSession;
    reader->config.sessionId = parent;
    lockServer(server);
    UA_Session *session = getSessionById(server, &parent);
    ck_assert_ptr_nonnull(session);
    session->state = UA_SESSIONSTATE_CREATED;
    sessionAccesses = 0;
    processValue(43, UA_STATUSCODE_GOOD);
    ck_assert_uint_gt(sessionAccesses, 0);
    ck_assert(UA_NodeId_equal(&reader->config.sessionId, &parent));
    session->state = UA_SESSIONSTATE_ACTIVATED;
    checkReaderSession(session);
    unlockServer(server);
    assertTarget(true, 43, UA_STATUSCODE_GOOD);

    reader->config.sessionId = UA_NODEID_NULL;
    readerGroup->config.sessionId = expectedSession;
    processValue(44, UA_STATUSCODE_GOOD);
    assertTarget(true, 44, UA_STATUSCODE_GOOD);

    /* A fully unassigned hierarchy keeps the top session, even on a nested stack. */
    c->config.sessionId = UA_NODEID_NULL;
    readerGroup->config.sessionId = UA_NODEID_NULL;
    ck_assert_uint_eq(UA_Server_pushSession(server, &expectedSession), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(UA_Server_pushSession(server, &parent), UA_STATUSCODE_GOOD);
    checkReaderSession(getSessionById(server, &parent));
    checkCurrentSession(parent);
    ck_assert_uint_eq(UA_Server_popSession(server), UA_STATUSCODE_GOOD);
    checkCurrentSession(expectedSession);
    ck_assert_uint_eq(UA_Server_popSession(server), UA_STATUSCODE_GOOD);
    checkAdminRestored();
} END_TEST

START_TEST(WriterSessionFailureReleasesResources) {
    UA_WriterGroup *wg = createPublisher(1, 0);
    UA_DataSetWriter *dsw = LIST_FIRST(&wg->writers);
    UA_PublishedDataSet *pds = dsw->connectedDataSet;
    UA_PubSubManager *psm = getPSM(server);
    wg->config.publishingInterval = 100;
    UA_EventLoop *el = server->config.eventLoop;
    if(el->state != UA_EVENTLOOPSTATE_STARTED)
        ck_assert_uint_eq(el->start(el), UA_STATUSCODE_GOOD);
    lockServer(server);
    ck_assert_uint_eq(UA_WriterGroup_addPublishCallback(psm, wg), UA_STATUSCODE_GOOD);
    ck_assert_uint_ne(wg->publishCallbackId, 0);
    ck_assert_uint_eq(UA_DataSetWriter_setPubSubState(psm, dsw, UA_PUBSUBSTATE_OPERATIONAL),
                      UA_STATUSCODE_GOOD);
    ck_assert(dsw->configurationFrozen);
    ck_assert_uint_eq(pds->configurationFreezeCounter, 1);

    /* Stack exhaustion must not bypass the push. Repeated errors must
     * release the timer and the writer's freeze exactly once. */
    for(size_t i = 0; i < UA_SESSIONSTACK_MAX; i++)
        ck_assert_uint_eq(pushSession(server, &server->adminSession), UA_STATUSCODE_GOOD);
    for(size_t i = 0; i < 2; i++) {
        ck_assert_uint_eq(UA_WriterGroup_setPubSubState(psm, wg, UA_PUBSUBSTATE_OPERATIONAL),
                          UA_STATUSCODE_BADTOOMANYOPERATIONS);
        ck_assert_uint_eq(wg->head.state, UA_PUBSUBSTATE_ERROR);
        ck_assert_uint_eq(wg->publishCallbackId, 0);
        ck_assert_uint_eq(dsw->head.state, UA_PUBSUBSTATE_ERROR);
        ck_assert(!dsw->configurationFrozen);
        ck_assert_uint_eq(pds->configurationFreezeCounter, 0);
    }
    ck_assert_uint_eq(server->sessionStackDepth, UA_SESSIONSTACK_MAX);
    while(server->sessionStackDepth)
        popSession(server);
    unlockServer(server);
    checkAdminRestored();
} END_TEST

START_TEST(ComponentSessionPushFailure) {
    createExecutionSession();
    reader->config.sessionId = expectedSession;
    reader->config.keyFrameCount = 6;
    ck_assert(processSequence(1, 42, false, 17, 1, false));
    ck_assert_ptr_nonnull(reader->streams);
    ck_assert_uint_eq(reader->streams->remainingDeltas, 5);
    lockServer(server);
    UA_PubSubManager *psm = getPSM(server);
    UA_StatusCode expected = UA_STATUSCODE_BADTOOMANYOPERATIONS;
    if(_i)
        reader->config.sessionId = UA_NODEID_NUMERIC(1, 123);
    for(size_t i = 0; i < UA_SESSIONSTACK_MAX; i++)
        ck_assert_uint_eq(pushSession(server, &server->adminSession), UA_STATUSCODE_GOOD);

    UA_Byte depth = server->sessionStackDepth;
    /* Data operations fail without changing state. A transition selects
     * cleanup only for an active component, even if the stack is full. */
    ck_assert_uint_eq(UA_PubSubComponent_pushSession(server, &reader->head), expected);
    ck_assert_uint_eq(reader->head.state, UA_PUBSUBSTATE_OPERATIONAL);
    ck_assert_uint_eq(UA_DataSetReader_setPubSubState(psm, reader, UA_PUBSUBSTATE_PAUSED,
                                                      UA_STATUSCODE_GOOD), expected);
    ck_assert_uint_eq(reader->head.state, UA_PUBSUBSTATE_ERROR);
    ck_assert_uint_eq(server->sessionStackDepth, depth);

    ck_assert_ptr_null(reader->streams);
    ck_assert(!reader->hasReceived);
    reader->head.state = UA_PUBSUBSTATE_DISABLED;
    ck_assert_uint_eq(UA_DataSetReader_setPubSubState(psm, reader, UA_PUBSUBSTATE_OPERATIONAL,
                                                      UA_STATUSCODE_GOOD), expected);
    ck_assert_uint_eq(reader->head.state, UA_PUBSUBSTATE_DISABLED);
    ck_assert_uint_eq(server->sessionStackDepth, depth);
    while(server->sessionStackDepth)
        popSession(server);

    /* A subsequent no-op must select and restore the session without
     * notifying the application of a state change. */
    reader->config.sessionId = expectedSession;
    traceReaderChanges();
    ck_assert_uint_eq(UA_DataSetReader_setPubSubState(psm, reader, UA_PUBSUBSTATE_DISABLED,
                                                      UA_STATUSCODE_GOOD), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(traces[0].phases, BEFORE_CHANGE);
    stopTracing();
    unlockServer(server);
    checkAdminRestored();
} END_TEST

static UA_StatusCode
disableReaderFromGroup(UA_Server *s, UA_NodeId id, void *ctx, UA_PubSubState *state,
                       UA_PubSubState target) {
    UA_Session *outer = currentSession(s);
    ck_assert(!UA_NodeId_equal(&outer->sessionId, &expectedSession));
    ck_assert_uint_eq(UA_Server_disableDataSetReader(s, reader->head.identifier),
                      UA_STATUSCODE_GOOD);
    ck_assert_ptr_eq(currentSession(s), outer);
    return UA_STATUSCODE_GOOD; /* No group transition, hence no child cascade. */
}

static UA_StatusCode
timeoutFromGroup(UA_Server *s, UA_NodeId id, void *ctx, UA_PubSubState *state,
                 UA_PubSubState target) {
    UA_Session *outer = currentSession(s);
    if(UA_NodeId_isNull(&readerGroup->config.sessionId))
        ck_assert_ptr_eq(outer, &s->adminSession);
    else
        ck_assert(UA_NodeId_equal(&outer->sessionId, &readerGroup->config.sessionId));
    UA_StatusCode res =
        UA_DataSetReader_setPubSubState(getPSM(s), reader, UA_PUBSUBSTATE_ERROR,
                                        UA_STATUSCODE_BADTIMEOUT);
    ck_assert_uint_eq(res, UA_STATUSCODE_GOOD);
    ck_assert_ptr_eq(currentSession(s), outer);
    return UA_Server_pushNullSession(s); /* Unwound by UA_SESSION_CALLBACK */
}

/* Both nested management calls and timeouts must switch to the reader
 * and restore the outer callback, with or without a group assignment. */
START_TEST(NestedReaderSession) {
    UA_Boolean timeout = _i < 2;
    createExecutionSession();
    if(_i % 2)
        readerGroup->config.sessionId = newSession();
    reader->config.sessionId = expectedSession;
    readerGroup->config.customStateMachine = timeout ? timeoutFromGroup : disableReaderFromGroup;
    lockServer(server);
    UA_StatusCode res =
        UA_ReaderGroup_setPubSubState(getPSM(server), readerGroup, readerGroup->head.state);
    unlockServer(server);
    readerGroup->config.customStateMachine = NULL;
    ck_assert_uint_eq(res, UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(reader->head.state, timeout ? UA_PUBSUBSTATE_ERROR :
                                                   UA_PUBSUBSTATE_DISABLED);
    ck_assert_uint_gt(sessionAccesses, 0);
    assertTarget(false, 0, timeout ? UA_STATUSCODE_BADNOCOMMUNICATION :
                                     UA_STATUSCODE_BADOUTOFSERVICE);
    checkAdminRestored();
} END_TEST

static unsigned leafNotifications;

/* The before callback runs before the state snapshot. Its own requests
 * complete independently, unlike re-entry from the state machine below. */
static void
disableBeforeEnable(UA_Server *s, UA_NodeId id, UA_PubSubState *target) {
    if(*target == UA_PUBSUBSTATE_OPERATIONAL) {
        ck_assert_uint_eq(UA_Server_disableDataSetWriter(s, id), UA_STATUSCODE_GOOD);
        ck_assert_uint_eq(leafNotifications, 1);
    }
}

static void
recordWriterChange(UA_Server *s, UA_NodeId id, UA_PubSubState state, UA_StatusCode status) {
    ck_assert_uint_eq(status, UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(state, leafNotifications ? UA_PUBSUBSTATE_OPERATIONAL :
                                               UA_PUBSUBSTATE_DISABLED);
    leafNotifications++;
}

START_TEST(RecursiveBeforeStateChange) {
    UA_DataSetWriter *dsw = LIST_FIRST(&createPublisher(1, 0)->writers);
    leafNotifications = 0;
    server->config.pubSubConfig.beforeStateChangeCallback = disableBeforeEnable;
    server->config.pubSubConfig.stateChangeCallback = recordWriterChange;
    ck_assert_uint_eq(UA_Server_enableDataSetWriter(server, dsw->head.identifier),
                      UA_STATUSCODE_GOOD);
    server->config.pubSubConfig.beforeStateChangeCallback = NULL;
    server->config.pubSubConfig.stateChangeCallback = NULL;
    ck_assert_uint_eq(leafNotifications, 2);
    ck_assert_uint_eq(dsw->head.state, UA_PUBSUBSTATE_OPERATIONAL);
    checkAdminRestored();
} END_TEST

static void
countLeafChange(UA_Server *s, UA_NodeId id, UA_PubSubState state, UA_StatusCode status) {
    ck_assert_uint_eq(state, UA_PUBSUBSTATE_DISABLED);
    ck_assert_uint_eq(status, UA_STATUSCODE_GOOD);
    leafNotifications++;
}

/* Re-enter through the public API. The outer call can still change its
 * mind after the nested disable, so no notification is due yet. */
static UA_StatusCode
disableSameLeaf(UA_Server *s, UA_NodeId id, void *ctx, UA_PubSubState *state,
                UA_PubSubState target) {
    if(target == UA_PUBSUBSTATE_DISABLED) {
        *state = target;
        return UA_STATUSCODE_GOOD;
    }
    UA_StatusCode res = UA_NodeId_equal(&reader->head.identifier, &id) ?
        UA_Server_disableDataSetReader(s, id) : UA_Server_disableDataSetWriter(s, id);
    ck_assert_uint_eq(res, UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(*state, UA_PUBSUBSTATE_DISABLED);
    ck_assert_uint_eq(leafNotifications, 0);
    if(ctx)
        *state = UA_PUBSUBSTATE_OPERATIONAL;
    return UA_STATUSCODE_GOOD;
}

START_TEST(RecursiveLeafStateChange) {
    UA_Boolean restore = (_i >= 2);
    UA_Boolean writer = (_i % 2 != 0);
    UA_DataSetWriter *dsw = LIST_FIRST(&createPublisher(1, 0)->writers);
    UA_PubSubComponentHead *head = writer ? &dsw->head : &reader->head;
    ck_assert_uint_eq(head->state, UA_PUBSUBSTATE_OPERATIONAL);
    if(writer) {
        dsw->config.customStateMachine = disableSameLeaf;
        dsw->config.context = restore ? dsw : NULL;
    } else {
        reader->config.customStateMachine = disableSameLeaf;
        reader->config.context = restore ? reader : NULL;
    }
    leafNotifications = 0;
    server->config.pubSubConfig.stateChangeCallback = countLeafChange;
    UA_StatusCode res = writer ? UA_Server_enableDataSetWriter(server, head->identifier) :
        UA_Server_enableDataSetReader(server, head->identifier);
    server->config.pubSubConfig.stateChangeCallback = NULL;
    ck_assert_uint_eq(res, UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(leafNotifications, restore ? 0 : 1);
    ck_assert_uint_eq(head->state, restore ? UA_PUBSUBSTATE_OPERATIONAL : UA_PUBSUBSTATE_DISABLED);
    checkAdminRestored();
} END_TEST

static UA_StatusCode
disableSameGroup(UA_Server *s, UA_NodeId id, void *ctx, UA_PubSubState *state,
                 UA_PubSubState target) {
    ck_assert(UA_NodeId_equal(&currentSession(s)->sessionId, &traces[0].expected));
    if(target == UA_PUBSUBSTATE_DISABLED) {
        *state = target;
        return UA_STATUSCODE_GOOD;
    }
    ck_assert_uint_eq(UA_Server_disableReaderGroup(s, id), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(*state, UA_PUBSUBSTATE_DISABLED);
    ck_assert_uint_eq(traces[0].phases, 0);
    ck_assert_uint_eq(reader->head.state, UA_PUBSUBSTATE_OPERATIONAL);
    return UA_STATUSCODE_GOOD;
}

START_TEST(RecursiveGroupStateChange) {
    createExecutionSession();
    reader->config.sessionId = expectedSession;
    traceGroupAndReader();
    readerGroup->config.customStateMachine = disableSameGroup;
    server->config.pubSubConfig.stateChangeCallback = afterChange;

    lockServer(server);
    UA_PubSubManager *psm = getPSM(server);
    UA_StatusCode res =
        UA_ReaderGroup_setPubSubState(psm, readerGroup, UA_PUBSUBSTATE_ERROR);
    ck_assert_uint_eq(res, UA_STATUSCODE_GOOD);
    unlockServer(server);
    ck_assert_uint_eq(traces[0].phases, AFTER_CHANGE);
    ck_assert_uint_eq(traces[1].phases, AFTER_CHANGE);
    ck_assert_uint_eq(reader->head.state, UA_PUBSUBSTATE_PAUSED);
    ck_assert_uint_gt(sessionAccesses, 0);
    checkAdminRestored();
    readerGroup->config.customStateMachine = NULL;
    server->config.pubSubConfig.stateChangeCallback = NULL;
} END_TEST

static void
closeConnectionSession(UA_Server *s, UA_NodeId id, UA_PubSubState state,
                       UA_StatusCode status) {
    afterChange(s, id, state, status);
    if(UA_NodeId_equal(&id, &traces[0].head->identifier))
        ck_assert_uint_eq(UA_Server_closeSession(s, &traces[0].expected), UA_STATUSCODE_GOOD);
}

enum {
    DISABLE_AS_ADMIN, DISABLE_AS_CALLER, CONNECTION_ERROR,
    /* Keep these in the same order as the component array below. */
    CLOSE_CONNECTION, CLOSE_READER_GROUP, CLOSE_READER, CLOSE_WRITER_GROUP,
    CLOSE_PUBLISHED_DATASET, CLOSE_DISABLED_READER,
    INHERIT_CALLER, CLOSE_DURING_NOTIFICATION, STATE_CHANGE_CASES
};

static UA_StatusCode
rejectReaderChange(UA_Server *s, UA_NodeId id, void *context,
                   UA_PubSubState *state, UA_PubSubState target) {
    *state = UA_PUBSUBSTATE_ERROR;
    return UA_STATUSCODE_BADNOTSUPPORTED;
}

START_TEST(ReaderPublicTransitionErrors) {
    UA_NodeId id = reader->head.identifier;
    UA_NodeId session = pushTargetSession(UA_ACCESSLEVELMASK_READ);
    reader->config.sessionId = session;
    ck_assert_uint_eq(UA_Server_disableDataSetReader(server, id),
                      UA_STATUSCODE_BADUSERACCESSDENIED);
    ck_assert_uint_eq(reader->head.state, UA_PUBSUBSTATE_DISABLED);
    assertTarget(true, 123, UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(UA_Server_popSession(server), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(UA_Server_closeSession(server, &session), UA_STATUSCODE_GOOD);

    for(size_t i = 0; i < UA_SESSIONSTACK_MAX; i++)
        ck_assert_uint_eq(UA_Server_pushSession(server, NULL), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(UA_Server_enableDataSetReader(server, id),
                      UA_STATUSCODE_BADTOOMANYOPERATIONS);
    ck_assert_uint_eq(reader->head.state, UA_PUBSUBSTATE_DISABLED);
    for(size_t i = 0; i < UA_SESSIONSTACK_MAX; i++)
        ck_assert_uint_eq(UA_Server_popSession(server), UA_STATUSCODE_GOOD);
    checkAdminRestored();
} END_TEST

START_TEST(ReaderTransitionResult) {
    UA_NodeId id = reader->head.identifier;
    reader->head.state = _i ? UA_PUBSUBSTATE_OPERATIONAL : UA_PUBSUBSTATE_DISABLED;
    reader->config.customStateMachine = rejectReaderChange;
    UA_StatusCode res = _i ? UA_Server_disableDataSetReader(server, id) :
        UA_Server_enableDataSetReader(server, id);
    ck_assert_uint_eq(res, UA_STATUSCODE_BADNOTSUPPORTED);
    ck_assert_uint_eq(reader->head.state, UA_PUBSUBSTATE_ERROR);
    reader->config.customStateMachine = NULL;
    checkAdminRestored();
} END_TEST

START_TEST(StateChangeSessions) {
    UA_WriterGroup *wg = createPublisher(1, 0);
    UA_DataSetWriter *dsw = LIST_FIRST(&wg->writers);
    UA_PubSubConnection *c = wg->linkedConnection;
    c->head.state = UA_PUBSUBSTATE_OPERATIONAL;
    UA_NodeId caller = newSession();
    UA_PubSubComponentHead *heads[] =
        {&c->head, &readerGroup->head, &reader->head, &wg->head, &dsw->head};
    UA_NodeId *ids[] = {&c->config.sessionId, &readerGroup->config.sessionId,
                        &reader->config.sessionId, &wg->config.sessionId,
                        &dsw->connectedDataSet->config.sessionId};
    UA_Boolean unassigned = _i >= INHERIT_CALLER;
    for(size_t i = 0; i < 5; i++) {
        if(!unassigned)
            *ids[i] = newSession();
        traces[i].head = heads[i];
        traces[i].phases = 0;
        traces[i].expected = unassigned ? caller : *ids[i];
    }
    /* If the connection closes its own session during notification, all
     * children must see the original caller when propagation starts. */
    if(_i == CLOSE_DURING_NOTIFICATION) {
        *ids[0] = newSession();
        traces[0].expected = *ids[0];
    }

    /* Close one assignment. Groups inherit the connection, endpoints
     * inherit their group, and the connection uses the caller (here admin). */
    if(_i >= CLOSE_CONNECTION && _i <= CLOSE_DISABLED_READER) {
        size_t index = _i == CLOSE_DISABLED_READER ? 2 : (size_t)(_i - CLOSE_CONNECTION);
        if(_i == CLOSE_DISABLED_READER)
            reader->head.state = UA_PUBSUBSTATE_DISABLED;
        ck_assert_uint_eq(UA_Server_closeSession(server, ids[index]), UA_STATUSCODE_GOOD);
        const size_t parent[] = {0, 0, 1, 0, 3};
        traces[index].expected = index ? *ids[parent[index]] : server->adminSession.sessionId;
    }

    c->config.customStateMachine = customChange;
    readerGroup->config.customStateMachine = customChange;
    reader->config.customStateMachine = customChange;
    wg->config.customStateMachine = customChange;
    dsw->config.customStateMachine = customChange;
    server->config.pubSubConfig.beforeStateChangeCallback = beforeChange;
    server->config.pubSubConfig.stateChangeCallback =
        (_i == CLOSE_DURING_NOTIFICATION) ? closeConnectionSession : afterChange;
    if(_i <= DISABLE_AS_CALLER || unassigned) {
        if(_i != DISABLE_AS_ADMIN)
            ck_assert_uint_eq(UA_Server_pushSession(server, &caller), UA_STATUSCODE_GOOD);
        ck_assert_uint_eq(UA_Server_disablePubSubConnection(server, c->head.identifier),
                          UA_STATUSCODE_GOOD);
        if(_i != DISABLE_AS_ADMIN) {
            checkCurrentSession(caller);
            ck_assert_uint_eq(UA_Server_popSession(server), UA_STATUSCODE_GOOD);
        }
    } else {
        lockServer(server);
        UA_PubSubManager *psm = getPSM(server);
        UA_StatusCode res =
            UA_PubSubConnection_setPubSubState(psm, c, UA_PUBSUBSTATE_ERROR);
        ck_assert_uint_eq(res, UA_STATUSCODE_GOOD);
        unlockServer(server);
    }
    checkAdminRestored();
    for(size_t i = 0; i < 5; i++) {
        /* An already disabled reader gets no change notification. */
        unsigned expected = (_i == CLOSE_DISABLED_READER && heads[i] == &reader->head) ?
            (BEFORE_CHANGE | CUSTOM_MACHINE) : ALL_PHASES;
        ck_assert_uint_eq(traces[i].phases, expected);
        ck_assert_uint_eq(heads[i]->state, UA_PUBSUBSTATE_DISABLED);
    }
    stopTracing();
    c->config.customStateMachine = NULL;
    readerGroup->config.customStateMachine = NULL;
    reader->config.customStateMachine = NULL;
    wg->config.customStateMachine = NULL;
    dsw->config.customStateMachine = NULL;
} END_TEST

START_TEST(FirstMessageSessions) {
    /* The first message starts only the reader, in its own session */
    createExecutionSession();
    reader->config.sessionId = expectedSession;
    reader->hasReceived = false;
    reader->head.state = UA_PUBSUBSTATE_PREOPERATIONAL;
    traceReaderChanges();
    ck_assert(processSequence(1, 42, false, 17, 1, false));
    ck_assert_uint_eq(traces[0].phases, BEFORE_CHANGE | AFTER_CHANGE);
    ck_assert_uint_gt(sessionAccesses, 0);
    checkAdminRestored();
    assertTarget(true, 42, UA_STATUSCODE_GOOD);
    stopTracing();
} END_TEST

static void
disableOnFirstMessage(UA_Server *s, UA_NodeId id, UA_PubSubState *target) {
    ck_assert(UA_NodeId_equal(&id, &reader->head.identifier));
    *target = UA_PUBSUBSTATE_DISABLED;
}

START_TEST(FirstMessageWithOneSessionSlot) {
    reader->hasReceived = false;
    reader->head.state = UA_PUBSUBSTATE_PREOPERATIONAL;
    for(size_t i = 1; i < UA_SESSIONSTACK_MAX; i++)
        ck_assert_uint_eq(UA_Server_pushSession(server, NULL), UA_STATUSCODE_GOOD);

    /* A running group only needs to activate this reader. The write
     * reuses the stack slot released by the transition. */
    ck_assert(processSequence(1, 42, false, 17, 1, false));
    ck_assert_uint_eq(reader->head.state, UA_PUBSUBSTATE_OPERATIONAL);
    for(size_t i = 1; i < UA_SESSIONSTACK_MAX; i++)
        ck_assert_uint_eq(UA_Server_popSession(server), UA_STATUSCODE_GOOD);
    checkAdminRestored();
    assertTarget(true, 42, UA_STATUSCODE_GOOD);
} END_TEST

START_TEST(RejectedFirstMessage) {
    reader->hasReceived = false;
    reader->head.state = UA_PUBSUBSTATE_PREOPERATIONAL;
    reader->config.messageReceiveTimeout = 100;
    UA_Boolean redirect = (_i != 0);
    if(redirect) {
        server->config.pubSubConfig.beforeStateChangeCallback = disableOnFirstMessage;
    } else {
        /* No session slot remains for the state transition. */
        for(size_t i = 0; i < UA_SESSIONSTACK_MAX; i++)
            ck_assert_uint_eq(UA_Server_pushSession(server, NULL), UA_STATUSCODE_GOOD);
    }

    ck_assert(!processSequence(1, 42, false, 17, 1, false));
    if(redirect) {
        server->config.pubSubConfig.beforeStateChangeCallback = NULL;
        ck_assert_uint_eq(reader->head.state, UA_PUBSUBSTATE_DISABLED);
        assertTarget(false, 0, UA_STATUSCODE_BADOUTOFSERVICE);
    } else {
        for(size_t i = 0; i < UA_SESSIONSTACK_MAX; i++)
            ck_assert_uint_eq(UA_Server_popSession(server), UA_STATUSCODE_GOOD);
        ck_assert_uint_eq(reader->head.state, UA_PUBSUBSTATE_ERROR);
        assertTarget(true, 123, UA_STATUSCODE_GOOD);
    }
    ck_assert_uint_eq(reader->msgRcvTimeoutTimerId, 0);
    ck_assert_ptr_null(reader->streams);
    checkAdminRestored();

    /* The rejected message did not consume its sequence number. */
    ck_assert_uint_eq(UA_Server_enableDataSetReader(server, reader->head.identifier),
                      UA_STATUSCODE_GOOD);
    ck_assert(processSequence(1, 42, false, 17, 1, false));
    assertTarget(true, 42, UA_STATUSCODE_GOOD);
} END_TEST

static unsigned lifecycleCalls;

static UA_StatusCode
checkLifecycle(UA_Server *s, UA_NodeId id, UA_PubSubComponentType type,
               UA_Boolean removing) {
    ck_assert_uint_eq(type, UA_PUBSUBCOMPONENT_READERGROUP);
    ck_assert_uint_eq(removing, lifecycleCalls != 0);
    ck_assert(UA_NodeId_equal(&currentSession(s)->sessionId, &expectedSession));
    lifecycleCalls++;
    return UA_STATUSCODE_GOOD;
}

START_TEST(ManagementSession) {
    /* Lifecycle callbacks and a reader without a live assignment use the caller. */
    UA_ReaderGroupConfig config = {0};
    config.name = UA_STRING("managed");
    config.sessionId = UA_NODEID_NUMERIC(1, 123);
    reader->config.sessionId = config.sessionId;
    if(_i) {
        createExecutionSession();
        ck_assert_uint_eq(UA_Server_pushSession(server, &expectedSession), UA_STATUSCODE_GOOD);
    } else {
        expectedSession = server->adminSession.sessionId;
    }
    lifecycleCalls = 0;
    server->config.pubSubConfig.componentLifecycleCallback = checkLifecycle;
    UA_NodeId id;
    ck_assert_uint_eq(UA_Server_addReaderGroup(server, readerGroup->linkedConnection->head.identifier,
                                              &config, &id), UA_STATUSCODE_GOOD);
    config.sessionId = UA_NODEID_NULL;
    ck_assert_uint_eq(UA_Server_updateReaderGroupConfig(server, id, &config), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(UA_Server_removeReaderGroup(server, id), UA_STATUSCODE_GOOD);
    server->config.pubSubConfig.componentLifecycleCallback = NULL;
    ck_assert_uint_eq(lifecycleCalls, 2);
    sessionAccesses = 0;
    traceReaderChanges();
    ck_assert_uint_eq(UA_Server_disableDataSetReader(server, reader->head.identifier),
                      UA_STATUSCODE_GOOD);
    stopTracing();
    ck_assert_uint_eq(traces[0].phases, BEFORE_CHANGE | AFTER_CHANGE);
    ck_assert_uint_eq(reader->head.state, UA_PUBSUBSTATE_DISABLED);
    if(_i) {
        ck_assert_uint_gt(sessionAccesses, 0);
        checkCurrentSession(expectedSession);
        ck_assert_uint_eq(UA_Server_popSession(server), UA_STATUSCODE_GOOD);
    }
    assertTarget(false, 0, UA_STATUSCODE_BADOUTOFSERVICE);
    checkAdminRestored();
} END_TEST

START_TEST(ReceiveTimeoutSession) {
    UA_EventLoop *el = server->config.eventLoop;
    if(el->state != UA_EVENTLOOPSTATE_STARTED)
        ck_assert_uint_eq(el->start(el), UA_STATUSCODE_GOOD);
    createExecutionSession();
    readerGroup->config.sessionId = expectedSession;
    reader->config.messageReceiveTimeout = 10;
    processValue(42, UA_STATUSCODE_GOOD);
    ck_assert_uint_ne(reader->msgRcvTimeoutTimerId, 0);
    sessionAccesses = 0;
    traceReaderChanges();
    if(_i == 1) {
        ck_assert_uint_eq(UA_Server_closeSession(server, &expectedSession), UA_STATUSCODE_GOOD);
    } else if(_i == 2) {
        lockServer(server);
        UA_Session *s = getSessionById(server, &expectedSession);
        ck_assert_ptr_nonnull(s);
        s->validTill = UA_INT64_MIN;
        unlockServer(server);
    }
    if(_i)
        traces[0].expected = server->adminSession.sessionId;
    UA_fakeSleep(11);
    ck_assert_uint_eq(el->run(el, 0), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(reader->head.state, UA_PUBSUBSTATE_PREOPERATIONAL);
    ck_assert_uint_eq(reader->msgRcvTimeoutTimerId, 0);
    ck_assert_uint_eq(traces[0].phases, BEFORE_CHANGE | AFTER_CHANGE);
    ck_assert_uint_eq(sessionAccesses > 0, _i == 0);
    assertTarget(false, 0, UA_STATUSCODE_BADNOCOMMUNICATION);
    checkAdminRestored();
    stopTracing();
} END_TEST

int main(void) {
    Suite *suite = suite_create("PubSub sessions");
    TCase *tc = tcase_create("Standalone DataSet configuration");
    tcase_add_checked_fixture(tc, setup, teardown);
    tcase_add_loop_test(tc, StandaloneSessionUpdate, 0, 2);
    suite_add_tcase(suite, tc);

    tc = tcase_create("Sessions");
    tcase_add_checked_fixture(tc, setup, teardown);
    tcase_add_loop_test(tc, ReaderStatusInUserSession, 0, 2);
    tcase_add_loop_test(tc, ReaderFallbackRequiresWriteAccess, 0, 3);
    tcase_add_test(tc, ReaderExecutionSession);
    tcase_add_test(tc, ReaderClosedSessionAndCaller);
    tcase_add_test(tc, PublishedDataSetSessionUpdate);
    tcase_add_test(tc, DirectWriterSampling);
    tcase_add_test(tc, WriterExecutionSession);
    tcase_add_test(tc, ManualPacketSession);
    tcase_add_loop_test(tc, NestedDataSessions, 0, 2);
    tcase_add_test(tc, ManualPublishFailureSessions);
    tcase_add_loop_test(tc, PromotedFieldsKeepWriterIdentity, 0, 2);
    tcase_add_loop_test(tc, OffsetSessionHierarchy, 0, 2 * OFFSET_LEVELS);
    tcase_add_loop_test(tc, ConnectionStatePropagates, 0, 2);
    tcase_add_loop_test(tc, ComponentSessionLiveness, 0, 4);
    tcase_add_test(tc, DynamicSessionInheritance);
    tcase_add_test(tc, WriterSessionFailureReleasesResources);
    tcase_add_loop_test(tc, ComponentSessionPushFailure, 0, 2);
    tcase_add_loop_test(tc, NestedReaderSession, 0, 4);
    tcase_add_test(tc, RecursiveGroupStateChange);
    tcase_add_test(tc, RecursiveBeforeStateChange);
    tcase_add_loop_test(tc, RecursiveLeafStateChange, 0, 4);
    tcase_add_test(tc, ReaderPublicTransitionErrors);
    tcase_add_loop_test(tc, ReaderTransitionResult, 0, 2);
    tcase_add_loop_test(tc, StateChangeSessions, 0, STATE_CHANGE_CASES);
    tcase_add_test(tc, FirstMessageSessions);
    tcase_add_test(tc, FirstMessageWithOneSessionSlot);
    tcase_add_loop_test(tc, RejectedFirstMessage, 0, 2);
    tcase_add_loop_test(tc, ReceiveTimeoutSession, 0, 3);
    tcase_add_loop_test(tc, ManagementSession, 0, 2);
    suite_add_tcase(suite, tc);
    SRunner *runner = srunner_create(suite);
    srunner_set_fork_status(runner, CK_NOFORK);
    srunner_run_all(runner, CK_NORMAL);
    int failed = srunner_ntests_failed(runner);
    srunner_free(runner);
    return failed ? EXIT_FAILURE : EXIT_SUCCESS;
}
