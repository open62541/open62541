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

    /* The reader generates its own quality in the same session. */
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
    lockServer(server);
    UA_StatusCode res = UA_DataSetReader_setPubSubState(getPSM(server), reader,
        UA_PUBSUBSTATE_DISABLED, UA_STATUSCODE_GOOD);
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

    /* The config retains an unresolved id for later lookups. */
    config.sessionId = UA_NODEID_STRING_ALLOC(1, "unknown");
    ck_assert_uint_eq(UA_Server_updatePublishedDataSetConfig(server, id, &config),
                      UA_STATUSCODE_GOOD);
    UA_PublishedDataSetConfig_clear(&config);
    ck_assert_uint_eq(UA_Server_getPublishedDataSetConfig(server, id, &config),
                      UA_STATUSCODE_GOOD);
    UA_NodeId unknown = UA_NODEID_STRING(1, "unknown");
    ck_assert(UA_NodeId_equal(&config.sessionId, &unknown));
    ck_assert_uint_eq(pds->fieldSize, 1);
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
    ck_assert_uint_gt(sessionAccesses, 0);
    ck_assert_uint_eq(msg.fieldCount, 1);
    UA_DataSetMessage_clear(&msg);
    checkCurrentSession(caller);

    /* A rejected placement must unwind the same frame. */
    UA_UadpDataSetWriterMessageDataType *settings = (UA_UadpDataSetWriterMessageDataType*)
        writer->config.messageSettings.content.decoded.data;
    settings->dataSetOffset = 1;
    ck_assert_uint_eq(UA_DataSetWriter_generateDataSetMessage(getPSM(server), writer, &msg),
                      UA_STATUSCODE_BADNOTSUPPORTED);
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
    tcase_add_loop_test(tc, PromotedFieldsKeepWriterIdentity, 0, 2);
    tcase_add_loop_test(tc, OffsetSessionHierarchy, 0, 2 * OFFSET_LEVELS);
    tcase_add_loop_test(tc, ComponentSessionLiveness, 0, 4);
    tcase_add_test(tc, DynamicSessionInheritance);
    suite_add_tcase(suite, tc);
    SRunner *runner = srunner_create(suite);
    srunner_set_fork_status(runner, CK_NOFORK);
    srunner_run_all(runner, CK_NORMAL);
    int failed = srunner_ntests_failed(runner);
    srunner_free(runner);
    return failed ? EXIT_FAILURE : EXIT_SUCCESS;
}
