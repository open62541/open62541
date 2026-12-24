/* This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/. */

#include "pubsub_publisher_fixture.h"

static unsigned promotedReads;

static void
countPromotedRead(UA_Server *s, const UA_NodeId *sessionId, void *sessionContext,
                  const UA_NodeId *nodeId, void *nodeContext,
                  const UA_NumericRange *range, const UA_DataValue *value) {
    promotedReads++;
    /* On the shared key frame source each read yields a different value. */
    if(UA_NodeId_equal(nodeId, &targetId)) {
        UA_Int32 next = (UA_Int32)promotedReads;
        UA_Variant update;
        UA_Variant_setScalar(&update, &next, &UA_TYPES[UA_TYPES_INT32]);
        ck_assert_uint_eq(UA_Server_writeValue(s, *nodeId, update), UA_STATUSCODE_GOOD);
    }
}

static void
observePromotedReads(UA_NodeId source) {
    UA_ValueSourceNotifications n = {countPromotedRead, NULL};
    ck_assert_uint_eq(UA_Server_setVariableNode_internalValueSource(server, source, NULL, &n),
                      UA_STATUSCODE_GOOD);
    promotedReads = 0;
}

START_TEST(PromotedKeyFrameSample) {
    server->config.pubSubConfig.enableDeltaFrames = false;
    UA_WriterGroup *wg = createPublisherWithIds(2, 0, _i ? 17 : 0);
    promoteFirstField(wg);
    observePromotedReads(targetId);

    PublishCapture capture = capturePublishes(wg, 1);
    ck_assert_uint_eq(capture.count, 2);
    ck_assert_uint_eq(promotedReads, 2);
    for(size_t i = 0; i < capture.count; i++) {
        UA_NetworkMessage nm = {0};
        ck_assert_uint_eq(UA_NetworkMessage_decodeBinary(&capture.messages[i], &nm, NULL, NULL),
                          UA_STATUSCODE_GOOD);
        ck_assert_uint_eq(nm.promotedFieldsSize, 1);
        ck_assert_uint_eq(nm.messageCount, 1);
        const UA_DataSetMessage *dsm = nm.payload.dataSetMessages;
        ck_assert_uint_eq(dsm->header.dataSetMessageType, UA_DATASETMESSAGE_DATAKEYFRAME);
        ck_assert_uint_eq(dsm->fieldCount, 1);
        ck_assert(UA_Variant_hasScalarType(&nm.promotedFields[0], &UA_TYPES[UA_TYPES_INT32]));
        ck_assert_int_eq(*(UA_Int32*)nm.promotedFields[0].data, (UA_Int32)i + 1);
        ck_assert(UA_Variant_equal(&nm.promotedFields[0], &dsm->data.keyFrameFields[0].value));
        UA_NetworkMessage_clear(&nm);
    }
    clearCapture(&capture);
} END_TEST

START_TEST(PromotedDeltaSample) {
    server->config.pubSubConfig.enableDeltaFrames = true;
    UA_WriterGroup *wg = createPublisher(1, 0);
    UA_DataSetWriter *dsw = LIST_FIRST(&wg->writers);
    dsw->config.keyFrameCount = 10;

    /* Only the second field is promoted. Its position in a delta can differ
     * from its DataSet index, or it can be absent altogether. */
    UA_NodeId source = addPromotedField(dsw);
    enablePromotedFields(wg);
    observePromotedReads(source);

    /* The metadata change starts a new period with a single key frame.
     * The next interval samples the field but emits nothing. */
    PublishCapture capture = capturePublishes(wg, 2);
    ck_assert_uint_eq(capture.count, 1);
    clearCapture(&capture);
    ck_assert_uint_eq(promotedReads, 2);
    if(_i == 2) {
        wg->config.keepAliveTime = 100;
        UA_fakeSleep(101);
    } else {
        UA_Int32 changed = 77;
        UA_Variant update;
        UA_Variant_setScalar(&update, &changed, &UA_TYPES[UA_TYPES_INT32]);
        ck_assert_uint_eq(UA_Server_writeValue(server, _i ? source : targetId, update),
                          UA_STATUSCODE_GOOD);
    }

    capture = capturePublishes(wg, 1);
    ck_assert_uint_eq(promotedReads, 3);
    ck_assert_uint_eq(capture.count, 1);
    UA_NetworkMessage nm = {0};
    ck_assert_uint_eq(UA_NetworkMessage_decodeBinary(&capture.messages[0], &nm, NULL, NULL),
                      UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(nm.messageCount, 1);
    ck_assert_uint_eq(nm.promotedFieldsSize, 1);
    ck_assert(UA_Variant_hasScalarType(&nm.promotedFields[0], &UA_TYPES[UA_TYPES_INT32]));
    ck_assert_int_eq(*(UA_Int32*)nm.promotedFields[0].data, _i == 1 ? 77 : 42);
    const UA_DataSetMessage *dsm = nm.payload.dataSetMessages;
    if(_i == 2) {
        ck_assert_uint_eq(dsm->header.dataSetMessageType, UA_DATASETMESSAGE_KEEPALIVE);
    } else {
        ck_assert_uint_eq(dsm->header.dataSetMessageType, UA_DATASETMESSAGE_DATADELTAFRAME);
        ck_assert_uint_eq(dsm->fieldCount, 1);
        ck_assert_uint_eq(dsm->data.deltaFrameFields[0].index, _i);
    }
    UA_NetworkMessage_clear(&nm);
    clearCapture(&capture);
} END_TEST

/* Changing the ids in a callback must not skip or repeat a writer */
static UA_NodeId firstWriter, secondWriter;
static unsigned writerVisits;

static UA_StatusCode
changeWriterId(UA_Server *s, UA_NodeId id, UA_UInt16 newId) {
    UA_DataSetWriterConfig config;
    ck_assert_uint_eq(UA_Server_getDataSetWriterConfig(s, id, &config), UA_STATUSCODE_GOOD);
    config.dataSetWriterId = newId;
    UA_StatusCode res = UA_Server_updateDataSetWriterConfig(s, id, &config);
    UA_DataSetWriterConfig_clear(&config);
    return res;
}

static UA_StatusCode
checkRemovalOrder(UA_Server *s, UA_NodeId id, UA_PubSubComponentType type,
                  UA_Boolean removing) {
    if(!removing || type != UA_PUBSUBCOMPONENT_DATASETWRITER)
        return UA_STATUSCODE_GOOD;
    if(++writerVisits == 1) {
        ck_assert(UA_NodeId_equal(&id, &firstWriter));
        ck_assert_uint_eq(changeWriterId(s, id, 19), UA_STATUSCODE_BADINVALIDSTATE);
        ck_assert_uint_eq(changeWriterId(s, secondWriter, 16), UA_STATUSCODE_BADINVALIDSTATE);
        return UA_STATUSCODE_GOOD;
    }
    ck_assert(UA_NodeId_equal(&id, &secondWriter));
    return UA_STATUSCODE_BADNOTSUPPORTED; /* The second writer can still veto. */
}

static void
checkEnableOrder(UA_Server *s, UA_NodeId id, UA_PubSubState *target) {
    if(*target != UA_PUBSUBSTATE_OPERATIONAL)
        return;
    if(UA_NodeId_equal(&id, &firstWriter)) {
        writerVisits++;
        ck_assert_uint_eq(UA_Server_disableDataSetWriter(s, secondWriter), UA_STATUSCODE_GOOD);
        ck_assert_uint_eq(changeWriterId(s, id, 19), UA_STATUSCODE_GOOD);
        ck_assert_uint_eq(changeWriterId(s, secondWriter, 16), UA_STATUSCODE_GOOD);
    } else if(UA_NodeId_equal(&id, &secondWriter)) {
        writerVisits++;
    }
}

START_TEST(StableWriterTraversal) {
    UA_WriterGroup *wg = createPublisher(2, 0);
    UA_Server_disableAllPubSubComponents(server);
    UA_DataSetWriter *first = LIST_FIRST(&wg->writers);
    UA_DataSetWriter *second = LIST_NEXT(first, listEntry);
    firstWriter = first->head.identifier;
    secondWriter = second->head.identifier;
    writerVisits = 0;
    UA_PubSubConfiguration *config = &server->config.pubSubConfig;
    if(_i == 0) {
        config->componentLifecycleCallback = checkRemovalOrder;
        ck_assert_uint_eq(UA_Server_removeWriterGroup(server, wg->head.identifier),
                          UA_STATUSCODE_BADNOTSUPPORTED);
        config->componentLifecycleCallback = NULL;
    } else {
        config->beforeStateChangeCallback = checkEnableOrder;
        ck_assert_uint_eq(UA_Server_enableAllPubSubComponents(server), UA_STATUSCODE_GOOD);
        config->beforeStateChangeCallback = NULL;
        ck_assert_uint_eq(first->head.state, UA_PUBSUBSTATE_PAUSED);
        ck_assert_uint_eq(second->head.state, UA_PUBSUBSTATE_PAUSED);
        UA_Server_disableAllPubSubComponents(server);
    }
    ck_assert_uint_eq(writerVisits, 2);
    ck_assert_ptr_eq(LIST_FIRST(&wg->writers), first);
    ck_assert_ptr_eq(LIST_NEXT(first, listEntry), second);
} END_TEST

START_TEST(UpdateWriterOrder) {
    UA_WriterGroup *wg = createPublisher(2, 0);
    UA_UadpWriterGroupMessageDataType *settings = uadpSettings(wg);
    settings->dataSetOrdering = UA_DATASETORDERINGTYPE_ASCENDINGWRITERID;
    wg->config.maxEncapsulatedDataSetMessageCount = 2;

    UA_NodeId id = LIST_FIRST(&wg->writers)->head.identifier;
    ck_assert_uint_eq(UA_Server_disableDataSetWriter(server, id), UA_STATUSCODE_GOOD);
    UA_DataSetWriterConfig config;
    ck_assert_uint_eq(UA_Server_getDataSetWriterConfig(server, id, &config), UA_STATUSCODE_GOOD);
    config.dataSetWriterId = _i == 0 ? 18 : 19;
    if(_i == 1) {
        /* JSON settings in an UADP group */
        UA_JsonDataSetWriterMessageDataType ms = {0};
        UA_ExtensionObject_clear(&config.messageSettings);
        ck_assert_uint_eq(UA_ExtensionObject_setValueCopy(&config.messageSettings, &ms,
            &UA_TYPES[UA_TYPES_JSONDATASETWRITERMESSAGEDATATYPE]), UA_STATUSCODE_GOOD);
    }
    ck_assert_uint_eq(UA_Server_updateDataSetWriterConfig(server, id, &config),
                      _i == 2 ? UA_STATUSCODE_GOOD : UA_STATUSCODE_BADCONFIGURATIONERROR);
    UA_DataSetWriterConfig_clear(&config);
    ck_assert_uint_eq(UA_Server_enableDataSetWriter(server, id), UA_STATUSCODE_GOOD);

    /* A rejected update must leave the previous writer usable and in order. */
    PublishCapture c = capturePublishes(wg, 1);
    ck_assert_uint_eq(c.count, 1);
    UA_NetworkMessage nm = {0};
    ck_assert_uint_eq(UA_NetworkMessage_decodeBinary(&c.messages[0], &nm, NULL, NULL),
                      UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(nm.messageCount, 2);
    ck_assert_uint_eq(nm.dataSetWriterIds[0], _i == 2 ? 18 : 17);
    ck_assert_uint_eq(nm.dataSetWriterIds[1], _i == 2 ? 19 : 18);
    UA_NetworkMessage_clear(&nm);
    UA_PubSubOffsetTable ot;
    ck_assert_uint_eq(UA_Server_computeWriterGroupOffsetTable(server, wg->head.identifier, &ot),
                      UA_STATUSCODE_GOOD);
    ck_assert(UA_ByteString_equal(&ot.networkMessage, &c.messages[0]));
    UA_PubSubOffsetTable_clear(&ot);
    clearCapture(&c);
} END_TEST

START_TEST(OffsetPacketLayout) {
    UA_WriterGroup *wg = createPublisher(2, 0);
    UA_UadpWriterGroupMessageDataType *settings = uadpSettings(wg);
    wg->config.maxEncapsulatedDataSetMessageCount = _i == 0 ? 1 : 2;
    UA_DataSetWriter *first = LIST_FIRST(&wg->writers);
    UA_DataSetWriter *second = LIST_NEXT(first, listEntry);
    switch(_i) {
    case 1:
        promoteFirstField(wg);
        break;
    case 2:
        settings->dataSetOrdering = UA_DATASETORDERINGTYPE_ASCENDINGWRITERIDSINGLE;
        break;
    case 3:
        /* A heartbeat has the null class id. */
        settings->networkMessageContentMask |= UA_UADPNETWORKMESSAGECONTENTMASK_DATASETCLASSID;
        first->connectedDataSet->dataSetMetaData.dataSetClassId.data1 = 1;
        second->connectedDataSet = NULL;
        second->config.keyFrameCount = 1;
        break;
    case 4:
        ck_assert_uint_eq(UA_Server_disableDataSetWriter(server, first->head.identifier),
                          UA_STATUSCODE_GOOD);
        break;
    default:
        break;
    }

    /* Inspect before transmitting. Unsupported layouts must not sample. */
    observePromotedReads(targetId);
    UA_PubSubOffsetTable ot;
    UA_StatusCode result =
        UA_Server_computeWriterGroupOffsetTable(server, wg->head.identifier, &ot);
    if(_i < 4) {
        ck_assert_uint_eq(result, UA_STATUSCODE_BADCONFIGURATIONERROR);
        ck_assert_uint_eq(ot.offsetsSize, 0);
        ck_assert_uint_eq(ot.networkMessage.length, 0);
        ck_assert_uint_eq(promotedReads, 0);
    } else {
        ck_assert_uint_eq(result, UA_STATUSCODE_GOOD);
        ck_assert_uint_eq(promotedReads, 1);
        size_t messages = 0;
        for(size_t i = 0; i < ot.offsetsSize; i++) {
            if(ot.offsets[i].offsetType == UA_PUBSUBOFFSETTYPE_DATASETMESSAGE) {
                ck_assert(UA_NodeId_equal(&ot.offsets[i].component, &second->head.identifier));
                messages++;
            }
        }
        ck_assert_uint_eq(messages, 1);
    }
    PublishCapture c = capturePublishes(wg, 1);
    ck_assert_uint_eq(c.count, _i < 4 ? 2 : 1);
    if(_i == 4) {
        UA_NetworkMessage nm = {0};
        ck_assert_uint_eq(UA_NetworkMessage_decodeBinary(&ot.networkMessage, &nm, NULL, NULL),
                          UA_STATUSCODE_GOOD);
        ck_assert_uint_eq(nm.messageCount, 1);
        ck_assert_uint_eq(nm.dataSetWriterIds[0], 18);
        UA_NetworkMessage_clear(&nm);
    }
    clearCapture(&c);
    UA_PubSubOffsetTable_clear(&ot);
} END_TEST

static UA_NodeId cancelWriterId;
static unsigned readsBeforeCancel;
static UA_Boolean restartInCallback;

static void
disableDuringRead(UA_Server *s, const UA_NodeId *sessionId, void *sessionContext,
                  const UA_NodeId *nodeId, void *nodeContext,
                  const UA_NumericRange *range, const UA_DataValue *value) {
    if(!readsBeforeCancel || --readsBeforeCancel)
        return;
    ck_assert_uint_eq(UA_Server_disableDataSetWriter(s, cancelWriterId), UA_STATUSCODE_GOOD);
    if(restartInCallback)
        ck_assert_uint_eq(UA_Server_enableDataSetWriter(s, cancelWriterId), UA_STATUSCODE_GOOD);
}

START_TEST(MixedWriterOrder) {
    UA_WriterGroup *wg = createPublisherWithIds(1, 0, 18);
    promoteFirstField(wg);
    wg->head.state = UA_PUBSUBSTATE_DISABLED;
    UA_DataSetWriterConfig heartbeat = {0};
    heartbeat.name = UA_STRING("heartbeat");
    heartbeat.dataSetWriterId = 17;
    heartbeat.keyFrameCount = 1;
    ck_assert_uint_eq(UA_Server_addDataSetWriter(server, wg->head.identifier, UA_NODEID_NULL,
                                                &heartbeat, NULL), UA_STATUSCODE_GOOD);
    LIST_NEXT(LIST_FIRST(&wg->writers), listEntry)->head.state = UA_PUBSUBSTATE_OPERATIONAL;
    wg->head.state = UA_PUBSUBSTATE_OPERATIONAL;
    wg->config.maxEncapsulatedDataSetMessageCount = 2;
    UA_UadpWriterGroupMessageDataType *settings = uadpSettings(wg);
    settings->dataSetOrdering = _i ? UA_DATASETORDERINGTYPE_ASCENDINGWRITERIDSINGLE :
        UA_DATASETORDERINGTYPE_ASCENDINGWRITERID;

    PublishCapture c = capturePublishes(wg, 1);
    ck_assert_uint_eq(c.count, 2);
    for(size_t i = 0; i < c.count; i++) {
        UA_NetworkMessage nm = {0};
        ck_assert_uint_eq(UA_NetworkMessage_decodeBinary(&c.messages[i], &nm, NULL, NULL),
                          UA_STATUSCODE_GOOD);
        ck_assert_uint_eq(nm.messageCount, 1);
        ck_assert_uint_eq(nm.dataSetWriterIds[0], 17 + i);
        ck_assert_uint_eq(nm.groupHeader.networkMessageNumber, i + 1);
        ck_assert_uint_eq(nm.promotedFieldsSize, i);
        UA_NetworkMessage_clear(&nm);
    }
    clearCapture(&c);
} END_TEST

static void
cancelBetweenBatches(void) {
    ck_assert_uint_eq(UA_Server_disableDataSetWriter(server, cancelWriterId), UA_STATUSCODE_GOOD);
}

START_TEST(CompactCancelledBatch) {
    /* Cancel the middle writer either while sampling the last writer or
     * from the transport callback of the preceding three-writer packet. */
    UA_WriterGroup *wg = createPublisher(_i ? 6 : 3, 0);
    wg->config.maxEncapsulatedDataSetMessageCount = 3;
    UA_DataSetWriter *writer = LIST_FIRST(&wg->writers);
    for(size_t i = 0; i < (_i ? 4u : 1u); i++)
        writer = LIST_NEXT(writer, listEntry);
    cancelWriterId = writer->head.identifier;
    if(_i) {
        afterFirstSend = cancelBetweenBatches;
    } else {
        readsBeforeCancel = 3;
        restartInCallback = false;
        UA_ValueSourceNotifications n = {disableDuringRead, NULL};
        ck_assert_uint_eq(UA_Server_setVariableNode_internalValueSource(server, targetId, NULL, &n),
                          UA_STATUSCODE_GOOD);
    }

    PublishCapture c = capturePublishes(wg, 1);
    afterFirstSend = NULL;
    ck_assert_uint_eq(c.count, _i ? 2 : 1);
    ck_assert_uint_eq(writer->nextSequenceNumber, 0);
    UA_NetworkMessage nm = {0};
    ck_assert_uint_eq(UA_NetworkMessage_decodeBinary(&c.messages[_i], &nm, NULL, NULL),
                      UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(nm.messageCount, 2);
    ck_assert_uint_eq(nm.dataSetWriterIds[0], _i ? 20 : 17);
    ck_assert_uint_eq(nm.dataSetWriterIds[1], _i ? 22 : 19);
    UA_NetworkMessage_clear(&nm);
    clearCapture(&c);
} END_TEST

/* A cancelled message leaves an invalid message at its offset, unless no other
 * writer has something to send. */
START_TEST(CancelledOffset) {
    UA_WriterGroup *wg = createPublisher(_i == 2 ? 1 : 2, 0);
    uadpSettings(wg)->networkMessageContentMask &=
        ~UA_UADPNETWORKMESSAGECONTENTMASK_PAYLOADHEADER;
    UA_DataSetWriter *first = LIST_FIRST(&wg->writers);
    UA_DataSetWriter *second = LIST_NEXT(first, listEntry);
    setWriterPlacement(first, 1, 10);
    if(second)
        setWriterPlacement(second, _i == 1 ? 2 : 1, _i == 1 ? 10 : 30);

    UA_DataSetWriter *cancelled = _i == 1 ? second : first;
    cancelWriterId = cancelled->head.identifier;
    if(_i == 1) {
        afterFirstSend = cancelBetweenBatches;
    } else {
        readsBeforeCancel = _i == 0 ? 2 : 1;
        restartInCallback = false;
        UA_ValueSourceNotifications n = {disableDuringRead, NULL};
        ck_assert_uint_eq(UA_Server_setVariableNode_internalValueSource(server, targetId, NULL, &n),
                          UA_STATUSCODE_GOOD);
    }
    PublishCapture c = capturePublishes(wg, 1);
    afterFirstSend = NULL;
    ck_assert_uint_eq(cancelled->head.state, UA_PUBSUBSTATE_DISABLED);
    ck_assert_uint_eq(cancelled->nextSequenceNumber, 0);
    ck_assert_int_eq(cancelled->lastDataSetMessageTime, 0);
    const size_t messages[3] = {1, 2, 0};
    ck_assert_uint_eq(c.count, messages[_i]);
    if(_i < 2)
        ck_assert_uint_eq(c.messages[_i].data[10], 0);
    if(_i == 0)
        ck_assert_uint_eq(c.messages[0].data[30] & 1, 1);
    clearCapture(&c);
} END_TEST

START_TEST(CancelPendingWriter) {
    server->config.pubSubConfig.enableDeltaFrames = true;
    UA_WriterGroup *wg = createPublisher(2, 0);
    wg->config.maxEncapsulatedDataSetMessageCount = 2;
    UA_DataSetWriter *first = LIST_FIRST(&wg->writers);
    UA_DataSetWriter *second = LIST_NEXT(first, listEntry);
    first->config.keyFrameCount = second->config.keyFrameCount = 10;
    /* A later read can cancel either an ordinary or a promoted message. */
    addSecondField(first, _i < 2 || _i == 6);

    UA_DataSetWriter *cancel = (_i == 1 || _i == 3) ? second : first;
    cancelWriterId = cancel->head.identifier;
    readsBeforeCancel = (_i == 4 || _i == 6) ? 2 : 1;
    restartInCallback = _i == 5;
    UA_ValueSourceNotifications n = {disableDuringRead, NULL};
    ck_assert_uint_eq(UA_Server_setVariableNode_internalValueSource(server, targetId, NULL, &n),
                      UA_STATUSCODE_GOOD);

    PublishCapture c = capturePublishes(wg, 1);
    ck_assert_uint_eq(readsBeforeCancel, 0);
    ck_assert_uint_eq(c.count, 1);
    UA_NetworkMessage nm = {0};
    ck_assert_uint_eq(UA_NetworkMessage_decodeBinary(&c.messages[0], &nm, NULL, NULL),
                      UA_STATUSCODE_GOOD);
    if(restartInCallback) {
        /* The writer runs again. Its values are still current. */
        ck_assert_uint_eq(nm.messageCount, 2);
        ck_assert_uint_eq(cancel->nextSequenceNumber, 1);
        UA_NetworkMessage_clear(&nm);
        clearCapture(&c);
        return;
    }
    ck_assert_uint_eq(nm.messageCount, 1);
    ck_assert_uint_eq(nm.dataSetWriterIds[0], cancel == first ? 18 : 17);
    ck_assert_uint_eq(cancel->nextSequenceNumber, 0);
    ck_assert_int_eq(cancel->lastDataSetMessageTime, 0);
    ck_assert_uint_eq(cancel->intervalsUntilKeyFrame, 0);
    UA_NetworkMessage_clear(&nm);
    clearCapture(&c);

    /* With unchanged values only the restarted writer needs to send. */
    if(!restartInCallback)
        ck_assert_uint_eq(UA_Server_enableDataSetWriter(server, cancelWriterId), UA_STATUSCODE_GOOD);
    c = capturePublishes(wg, 1);
    ck_assert_uint_eq(c.count, 1);
    ck_assert_uint_eq(UA_NetworkMessage_decodeBinary(&c.messages[0], &nm, NULL, NULL),
                      UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(nm.messageCount, 1);
    ck_assert_uint_eq(nm.dataSetWriterIds[0], cancel->config.dataSetWriterId);
    ck_assert_uint_eq(nm.payload.dataSetMessages->header.dataSetMessageType,
                      UA_DATASETMESSAGE_DATAKEYFRAME);
    UA_NetworkMessage_clear(&nm);
    clearCapture(&c);
} END_TEST

static UA_NodeId nestedGroup;
static UA_StatusCode nestedResult;

static void
publishNested(void) {
    nestedResult = UA_Server_triggerWriterGroupPublish(server, nestedGroup);
}

static void
publishDuringSecondRead(UA_Server *s, const UA_NodeId *sessionId, void *sessionContext,
                        const UA_NodeId *nodeId, void *nodeContext,
                        const UA_NumericRange *range, const UA_DataValue *value) {
    if(readsBeforeCancel && --readsBeforeCancel == 0)
        publishNested();
}

/* A callback cannot publish the WriterGroup that is publishing. Every writer
 * still sends its first key frame. Another WriterGroup can be published. */
START_TEST(NestedPublication) {
    server->config.pubSubConfig.enableDeltaFrames = true;
    UA_WriterGroup *wg = createPublisher(2, 0);
    UA_DataSetWriter *first = LIST_FIRST(&wg->writers);
    UA_DataSetWriter *second = LIST_NEXT(first, listEntry);
    first->config.keyFrameCount = second->config.keyFrameCount = 10;
    addSecondField(first, false); /* Enables delta frames */
    nestedGroup = wg->head.identifier;
    if(_i == 2) {
        UA_WriterGroupConfig wc = wg->config;
        wc.name = UA_STRING("other");
        ck_assert_uint_eq(UA_Server_addWriterGroup(server, wg->linkedConnection->head.identifier,
                                                   &wc, &nestedGroup), UA_STATUSCODE_GOOD);
        UA_DataSetWriterConfig dc = first->config;
        dc.dataSetWriterId = 19;
        UA_NodeId id;
        ck_assert_uint_eq(UA_Server_addDataSetWriter(server, nestedGroup,
            first->connectedDataSet->head.identifier, &dc, &id), UA_STATUSCODE_GOOD);
        UA_WriterGroup_find(getPSM(server), nestedGroup)->head.state = UA_PUBSUBSTATE_OPERATIONAL;
        UA_DataSetWriter_find(getPSM(server), id)->head.state = UA_PUBSUBSTATE_OPERATIONAL;
        UA_NodeId_clear(&id);
    }
    if(_i == 1) {
        afterFirstSend = publishNested;
    } else {
        readsBeforeCancel = 2;
        UA_ValueSourceNotifications n = {publishDuringSecondRead, NULL};
        ck_assert_uint_eq(UA_Server_setVariableNode_internalValueSource(server, targetId, NULL, &n),
                          UA_STATUSCODE_GOOD);
    }
    nestedResult = UA_STATUSCODE_BADUNEXPECTEDERROR;
    PublishCapture c = capturePublishes(wg, 1);
    afterFirstSend = NULL;
    ck_assert_uint_eq(nestedResult, _i == 2 ? UA_STATUSCODE_GOOD : UA_STATUSCODE_BADINVALIDSTATE);
    ck_assert_uint_eq(c.count, _i == 2 ? 3 : 2);
    size_t keyFrames[3] = {0, 0, 0};
    for(size_t i = 0; i < c.count; i++) {
        UA_NetworkMessage nm = {0};
        ck_assert_uint_eq(UA_NetworkMessage_decodeBinary(&c.messages[i], &nm, NULL, NULL),
                          UA_STATUSCODE_GOOD);
        ck_assert_uint_eq(nm.messageCount, 1);
        ck_assert_uint_eq(nm.payload.dataSetMessages->header.dataSetMessageType,
                          UA_DATASETMESSAGE_DATAKEYFRAME);
        ck_assert_uint_ge(nm.dataSetWriterIds[0], 17);
        ck_assert_uint_le(nm.dataSetWriterIds[0], 19);
        keyFrames[nm.dataSetWriterIds[0] - 17]++;
        UA_NetworkMessage_clear(&nm);
    }
    ck_assert_uint_eq(keyFrames[0], 1);
    ck_assert_uint_eq(keyFrames[1], 1);
    ck_assert_uint_eq(keyFrames[2], _i == 2 ? 1 : 0);
    clearCapture(&c);
    if(_i == 2)
        UA_NodeId_clear(&nestedGroup);
} END_TEST

START_TEST(CancelDeltaDuringRead) {
    server->config.pubSubConfig.enableDeltaFrames = true;
    UA_WriterGroup *wg = createPublisher(1, 0);
    UA_DataSetWriter *dsw = LIST_FIRST(&wg->writers);
    UA_NodeId second = addSecondField(dsw, false);
    dsw->config.keyFrameCount = 4;
    wg->config.keepAliveTime = 100;
    PublishCapture c = capturePublishes(wg, 1);
    ck_assert_uint_eq(c.count, 1);
    clearCapture(&c);
    UA_DateTime published = dsw->lastDataSetMessageTime;
    ck_assert_uint_eq(dsw->intervalsUntilKeyFrame, 3);

    /* A keep-alive is due. Cancellation on the first or second field is
     * not a quiet interval and must leave the new key frame pending. */
    UA_fakeSleep(101);
    cancelWriterId = dsw->head.identifier;
    readsBeforeCancel = 1;
    restartInCallback = false;
    UA_ValueSourceNotifications n = {disableDuringRead, NULL};
    UA_NodeId source = _i ? second : targetId;
    ck_assert_uint_eq(UA_Server_setVariableNode_internalValueSource(server, source, NULL, &n),
                      UA_STATUSCODE_GOOD);
    c = capturePublishes(wg, 1);
    ck_assert_uint_eq(readsBeforeCancel, 0);
    ck_assert_uint_eq(c.count, 0);
    ck_assert_int_eq(dsw->lastDataSetMessageTime, published);
    ck_assert_uint_eq(dsw->nextSequenceNumber, 1);
    ck_assert_uint_eq(dsw->intervalsUntilKeyFrame, 0);
    clearCapture(&c);

    ck_assert_uint_eq(UA_Server_enableDataSetWriter(server, cancelWriterId), UA_STATUSCODE_GOOD);
    c = capturePublishes(wg, 1);
    ck_assert_uint_eq(c.count, 1);
    UA_NetworkMessage nm = {0};
    ck_assert_uint_eq(UA_NetworkMessage_decodeBinary(&c.messages[0], &nm, NULL, NULL),
                      UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(nm.messageCount, 1);
    ck_assert_uint_eq(nm.payload.dataSetMessages->header.dataSetMessageType,
                      UA_DATASETMESSAGE_DATAKEYFRAME);
    ck_assert_uint_eq(nm.payload.dataSetMessages->fieldCount, 2);
    UA_NetworkMessage_clear(&nm);
    clearCapture(&c);
} END_TEST

START_TEST(WriterRestartAfterStackFailure) {
    server->config.pubSubConfig.enableDeltaFrames = true;
    UA_WriterGroup *wg = createPublisher(1, 0);
    UA_DataSetWriter *dsw = LIST_FIRST(&wg->writers);
    addPromotedField(dsw);
    dsw->config.keyFrameCount = 10;
    UA_UadpDataSetWriterMessageDataType *settings =
        (UA_UadpDataSetWriterMessageDataType*)dsw->config.messageSettings.content.decoded.data;
    settings->dataSetMessageContentMask = UA_UADPDATASETMESSAGECONTENTMASK_SEQUENCENUMBER;
    PublishCapture first = capturePublishes(wg, 1);
    ck_assert_uint_eq(first.count, 1);
    clearCapture(&first);
    for(size_t i = 0; i < UA_SESSIONSTACK_MAX; i++)
        ck_assert_uint_eq(UA_Server_pushSession(server, NULL), UA_STATUSCODE_GOOD);
    UA_NodeId id = dsw->head.identifier;
    ck_assert_uint_eq(UA_Server_disableDataSetWriter(server, id),
                      UA_STATUSCODE_BADTOOMANYOPERATIONS);
    for(size_t i = 0; i < UA_SESSIONSTACK_MAX; i++)
        ck_assert_uint_eq(UA_Server_popSession(server), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(dsw->head.state, UA_PUBSUBSTATE_ERROR);
    ck_assert_uint_eq(UA_Server_enableDataSetWriter(server, id), UA_STATUSCODE_GOOD);

    /* No fields changed. A delta based on the old period would be silent. */
    PublishCapture restart = capturePublishes(wg, 1);
    ck_assert_uint_eq(restart.count, 1);
    UA_NetworkMessage nm = {0};
    ck_assert_uint_eq(UA_NetworkMessage_decodeBinary(&restart.messages[0], &nm, NULL, NULL),
                      UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(nm.messageCount, 1);
    const UA_DataSetMessage *msg = nm.payload.dataSetMessages;
    ck_assert_uint_eq(msg->header.dataSetMessageType, UA_DATASETMESSAGE_DATAKEYFRAME);
    ck_assert_uint_eq(msg->header.dataSetMessageSequenceNr, 1);
    ck_assert_uint_eq(msg->fieldCount, 2);
    UA_NetworkMessage_clear(&nm);
    clearCapture(&restart);
} END_TEST

/* A bad RawData read must use the declared type at the field's current
 * position, even after removing a preceding field of a different type. */
START_TEST(RawDataFallbackAfterFieldRemoval) {
    UA_WriterGroup *wg = createPublisher(1, 0);
    UA_DataSetWriter *writer = LIST_FIRST(&wg->writers);
    writer->config.dataSetFieldContentMask = UA_DATASETFIELDCONTENTMASK_RAWDATA;
    UA_PublishedDataSet *pds = writer->connectedDataSet;
    UA_NodeId first = TAILQ_FIRST(&pds->fields)->identifier;
    UA_DataSetFieldConfig field;
    memset(&field, 0, sizeof(field));
    field.field.variable.publishParameters.publishedVariable =
        UA_NODEID_NUMERIC(0, UA_NS0ID_SERVER_SERVERSTATUS_SECONDSTILLSHUTDOWN);
    /* Executable is unavailable on a Variable. */
    field.field.variable.publishParameters.attributeId = UA_ATTRIBUTEID_EXECUTABLE;
    ck_assert_uint_eq(UA_Server_addDataSetField(server, pds->head.identifier, &field, NULL).result,
                      UA_STATUSCODE_GOOD);
    for(size_t count = 2; count > 0; count--) {
        UA_DataSetMessage msg;
        lockServer(server);
        UA_StatusCode res = UA_DataSetWriter_sampleKeyFrame(getPSM(server), writer, &msg);
        unlockServer(server);
        ck_assert_uint_eq(res, UA_STATUSCODE_GOOD);
        ck_assert_uint_eq(msg.fieldCount, count);
        UA_Variant *value = &msg.data.keyFrameFields[count - 1].value;
        ck_assert(UA_Variant_hasScalarType(value, &UA_TYPES[UA_TYPES_UINT32]));
        ck_assert_uint_eq(*(UA_UInt32*)value->data, 0);
        UA_DataSetMessage_clear(&msg);
        if(count == 2)
            ck_assert_uint_eq(UA_Server_removeDataSetField(server, first).result,
                              UA_STATUSCODE_GOOD);
    }
} END_TEST

START_TEST(DeltaHistoryLifetime) {
    server->config.pubSubConfig.enableDeltaFrames = true;
    UA_WriterGroup *wg = createPublisher(1, 0);
    UA_DataSetWriter *writer = LIST_FIRST(&wg->writers);
    writer->config.keyFrameCount = 10;
    addSecondField(writer, false);
    ck_assert_ptr_null(writer->lastSamples);
    PublishCapture c = capturePublishes(wg, 2);
    ck_assert_uint_eq(c.count, 1);
    ck_assert_uint_eq(writer->lastSamplesCount, 2);
    clearCapture(&c);

    /* Each of these changes makes the existing baseline unnecessary. */
    switch(_i) {
    case 0:
        writer->config.keyFrameCount = 1;
        break;
    case 1:
        writer->config.dataSetFieldContentMask = UA_DATASETFIELDCONTENTMASK_RAWDATA;
        break;
    default:
        server->config.pubSubConfig.enableDeltaFrames = false;
        break;
    }
    c = capturePublishes(wg, 2);
    ck_assert_uint_eq(c.count, 2);
    ck_assert_ptr_null(writer->lastSamples);
    ck_assert_uint_eq(writer->lastSamplesCount, 0);
    ck_assert_uint_eq(writer->intervalsUntilKeyFrame, 0);
    clearCapture(&c);

    /* Resuming delta publication must start with a fresh key frame. */
    writer->config.keyFrameCount = 10;
    writer->config.dataSetFieldContentMask = UA_DATASETFIELDCONTENTMASK_NONE;
    server->config.pubSubConfig.enableDeltaFrames = true;
    c = capturePublishes(wg, 2);
    ck_assert_uint_eq(c.count, 1);
    ck_assert_uint_eq(writer->lastSamplesCount, 2);
    UA_NetworkMessage nm = {0};
    ck_assert_uint_eq(UA_NetworkMessage_decodeBinary(&c.messages[0], &nm, NULL, NULL),
                      UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(nm.payload.dataSetMessages->header.dataSetMessageType,
                      UA_DATASETMESSAGE_DATAKEYFRAME);
    UA_NetworkMessage_clear(&nm);
    clearCapture(&c);
    /* Teardown must release the cache even when deltas are now disabled. */
    server->config.pubSubConfig.enableDeltaFrames = false;
} END_TEST

/* A Byte Variant costs two bytes, exactly one delta index. Without a
 * timestamp the delta needs an extra flags byte. With it the sizes tie. */
START_TEST(DeltaFrameSizeBoundary) {
    server->config.pubSubConfig.enableDeltaFrames = true;
    UA_WriterGroup *wg = createPublisher(1, 0);
    UA_DataSetWriter *dsw = LIST_FIRST(&wg->writers);
    dsw->config.keyFrameCount = 4;
    UA_UadpDataSetWriterMessageDataType *settings =
        (UA_UadpDataSetWriterMessageDataType*)dsw->config.messageSettings.content.decoded.data;
    settings->dataSetMessageContentMask = _i ? UA_UADPDATASETMESSAGECONTENTMASK_TIMESTAMP : 0;

    UA_NodeId id;
    UA_Byte byte = 42;
    UA_VariableAttributes attr = UA_VariableAttributes_default;
    attr.dataType = UA_TYPES[UA_TYPES_BYTE].typeId;
    attr.valueRank = UA_VALUERANK_SCALAR;
    UA_Variant_setScalar(&attr.value, &byte, &UA_TYPES[UA_TYPES_BYTE]);
    ck_assert_uint_eq(UA_Server_addVariableNode(server, UA_NODEID_NULL,
        UA_NS0ID(OBJECTSFOLDER), UA_NS0ID(ORGANIZES), UA_QUALIFIEDNAME(1, "byte"),
        UA_NS0ID(BASEDATAVARIABLETYPE), attr, NULL, &id), UA_STATUSCODE_GOOD);
    UA_DataSetFieldConfig field;
    memset(&field, 0, sizeof(field));
    field.field.variable.fieldNameAlias = UA_STRING("byte");
    field.field.variable.publishParameters.publishedVariable = id;
    field.field.variable.publishParameters.attributeId = UA_ATTRIBUTEID_VALUE;
    ck_assert_uint_eq(UA_Server_addDataSetField(server, dsw->connectedDataSet->head.identifier,
                                               &field, NULL).result, UA_STATUSCODE_GOOD);

    PublishCapture first = capturePublishes(wg, 1);
    ck_assert_uint_eq(first.count, 1);
    UA_Int32 value = 456;
    UA_Variant update;
    UA_Variant_setScalar(&update, &value, &UA_TYPES[UA_TYPES_INT32]);
    ck_assert_uint_eq(UA_Server_writeValue(server, targetId, update), UA_STATUSCODE_GOOD);
    PublishCapture next = capturePublishes(wg, 1);
    ck_assert_uint_eq(next.count, 1);
    ck_assert_uint_eq(next.messages[0].length, first.messages[0].length);
    UA_NetworkMessage nm = {0};
    ck_assert_uint_eq(UA_NetworkMessage_decodeBinary(&next.messages[0], &nm, NULL, NULL),
                      UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(nm.payload.dataSetMessages->header.dataSetMessageType,
                      _i ? UA_DATASETMESSAGE_DATADELTAFRAME : UA_DATASETMESSAGE_DATAKEYFRAME);
    UA_NetworkMessage_clear(&nm);
    clearCapture(&first);
    clearCapture(&next);
} END_TEST

START_TEST(UnassignedWriterSizes) {
    UA_WriterGroup *wg = createPublisherWithIds(2, 32, 0);
    UA_DataSetWriter *second = LIST_NEXT(LIST_FIRST(&wg->writers), listEntry);
    UA_UadpDataSetWriterMessageDataType *settings = (UA_UadpDataSetWriterMessageDataType*)
        second->config.messageSettings.content.decoded.data;
    settings->configuredSize = 48;
    wg->config.maxEncapsulatedDataSetMessageCount = _i ? 2 : 1;

    PublishCapture capture = capturePublishes(wg, 1);
    if(_i) {
        ck_assert_uint_eq(capture.count, 1);
        /* Nine bytes of headers followed by two UInt16 payload sizes. */
        const UA_ByteString *msg = &capture.messages[0];
        ck_assert_uint_eq(msg->length, 13 + 32 + 48);
        ck_assert_uint_eq(msg->data[9], 32);
        ck_assert_uint_eq(msg->data[11], 48);
    } else {
        ck_assert_uint_eq(capture.count, 2);
        ck_assert_uint_eq(capture.messages[1].length, capture.messages[0].length + 16);
    }
    clearCapture(&capture);
} END_TEST

/* The DataSetMessage counter rolls over at the width of the message encoding:
 * UInt16 for UADP and UInt32 for JSON (Part 14, 7.2.3). */
START_TEST(WriterSequenceRollover) {
    UA_Boolean json = (_i % 2) != 0;
    UA_Boolean last = _i >= 2;
    UA_WriterGroup wg;
    memset(&wg, 0, sizeof(wg));
    wg.config.encodingMimeType = json ? UA_PUBSUB_ENCODING_JSON : UA_PUBSUB_ENCODING_UADP;
    UA_UadpDataSetWriterMessageDataType uadpSettings;
    UA_UadpDataSetWriterMessageDataType_init(&uadpSettings);
    uadpSettings.dataSetMessageContentMask = UA_UADPDATASETMESSAGECONTENTMASK_SEQUENCENUMBER;
    UA_JsonDataSetWriterMessageDataType jsonSettings;
    UA_JsonDataSetWriterMessageDataType_init(&jsonSettings);
    jsonSettings.dataSetMessageContentMask = UA_JSONDATASETMESSAGECONTENTMASK_SEQUENCENUMBER;
    UA_DataSetWriter dsw;
    memset(&dsw, 0, sizeof(dsw));
    dsw.linkedWriterGroup = &wg;
    if(json)
        UA_ExtensionObject_setValue(&dsw.config.messageSettings, &jsonSettings,
                                    &UA_TYPES[UA_TYPES_JSONDATASETWRITERMESSAGEDATATYPE]);
    else
        UA_ExtensionObject_setValue(&dsw.config.messageSettings, &uadpSettings,
                                    &UA_TYPES[UA_TYPES_UADPDATASETWRITERMESSAGEDATATYPE]);

    /* A subscriber has to accept the messages before and after the rollover */
    if(json)
        readerGroup->config.encodingMimeType = UA_PUBSUB_ENCODING_JSON;
    UA_UInt32 number = last ? UA_UINT32_MAX - 1 : UA_UINT16_MAX - 1;
    dsw.nextSequenceNumber = number;
    for(UA_Int32 i = 0; i < 4; i++, number++) {
        UA_DataSetMessage dsm;
        lockServer(server);
        UA_StatusCode res = UA_DataSetWriter_generateDataSetMessage(getPSM(server), &dsw, &dsm);
        unlockServer(server);
        ck_assert_uint_eq(res, UA_STATUSCODE_GOOD);
        UA_DataSetWriter_commitPublication(&dsw, &dsm, 0);
        ck_assert(dsm.header.dataSetMessageSequenceNrEnabled);
        ck_assert_uint_eq(dsm.header.dataSetMessageSequenceNr, json ? number : (UA_UInt16)number);
        ck_assert(processSequence(dsm.header.dataSetMessageSequenceNr, i, false, 17, 1, false));
        assertTarget(true, i, UA_STATUSCODE_GOOD);
    }
} END_TEST

static UA_NodeId sampledWriter;
static UA_NodeId sampledField;
static size_t sourceReads;

static UA_StatusCode
removeSampledField(UA_Server *s, const UA_NodeId *sessionId, void *sessionContext,
                   const UA_NodeId *nodeId, void *nodeContext, UA_Boolean sourceTimeStamp,
                   const UA_NumericRange *range, UA_DataValue *value) {
    sourceReads++;
    ck_assert_uint_eq(UA_Server_disableDataSetWriter(s, sampledWriter), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(UA_Server_removeDataSetField(s, sampledField).result, UA_STATUSCODE_GOOD);
    value->hasStatus = true;
    value->status = UA_STATUSCODE_BADNOCOMMUNICATION;
    return UA_STATUSCODE_GOOD;
}

/* The substitute value of the removed field is used after the read. The message
 * is cancelled. */
START_TEST(RemoveSampledField) {
    UA_WriterGroup *wg = createPublisher(1, 0);
    UA_DataSetWriter *dsw = LIST_FIRST(&wg->writers);
    UA_PublishedDataSet *pds = dsw->connectedDataSet;
    UA_DataSetField *field = TAILQ_FIRST(&pds->fields);
    sampledWriter = dsw->head.identifier;
    sampledField = field->identifier;
    UA_Int32 substitute = 7;
    ck_assert_uint_eq(UA_Variant_setScalarCopy(
        &field->config.field.variable.publishParameters.substituteValue,
        &substitute, &UA_TYPES[UA_TYPES_INT32]), UA_STATUSCODE_GOOD);

    /* The fixture sets the state directly. Take the regular transition. */
    dsw->head.state = UA_PUBSUBSTATE_DISABLED;
    ck_assert_uint_eq(UA_Server_enableDataSetWriter(server, sampledWriter), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(pds->configurationFreezeCounter, 1);

    UA_CallbackValueSource source = {removeSampledField, NULL};
    ck_assert_uint_eq(UA_Server_setVariableNode_callbackValueSource(server, targetId, source),
                      UA_STATUSCODE_GOOD);
    sourceReads = 0;
    PublishCapture capture = capturePublishes(wg, 1);
    ck_assert_uint_eq(capture.count, 0);
    ck_assert_uint_eq(sourceReads, 1);
    ck_assert_uint_eq(pds->configurationFreezeCounter, 0);
    ck_assert_uint_eq(pds->dataSetMetaData.fieldsSize, 0);
    ck_assert_uint_eq(UA_Server_removeDataSetField(server, sampledField).result,
                      UA_STATUSCODE_BADNOTFOUND);
} END_TEST

START_TEST(PublishBaseTimeControlsSchedule) {
    /* Missing/wrongly typed properties retain the default policy. Both past
     * and future basetimes align publications to the configured phase. */
    UA_Boolean aligned = (_i == 1 || _i == 3);
    UA_WriterGroup *wg = createPublisher(1, 0);
    UA_EventLoop *el = UA_Server_getConfig(server)->eventLoop;
    UA_DateTime now = el->dateTime_nowMonotonic(el);
    const UA_DateTime baseTime = now + (_i == 3 ? -75 : 25) * UA_DATETIME_MSEC;
    wg->head.state = UA_PUBSUBSTATE_DISABLED;
    UA_WriterGroupConfig config;
    ck_assert_uint_eq(UA_Server_getWriterGroupConfig(server, wg->head.identifier, &config),
                      UA_STATUSCODE_GOOD);
    config.publishingInterval = 100;
    if(_i != 0) {
        const UA_DataType *type = &UA_TYPES[_i == 2 ? UA_TYPES_INT64 : UA_TYPES_DATETIME];
        ck_assert_uint_eq(UA_KeyValueMap_setScalar(&config.groupProperties,
            UA_QUALIFIEDNAME(0, "__publish-basetime"), &baseTime, type), UA_STATUSCODE_GOOD);
    }
    ck_assert_uint_eq(UA_Server_updateWriterGroupConfig(server, wg->head.identifier, &config),
                      UA_STATUSCODE_GOOD);
    UA_WriterGroupConfig_clear(&config);
    wg->head.state = UA_PUBSUBSTATE_OPERATIONAL;

    PublishCapture capture;
    memset(&capture, 0, sizeof(capture));
    UA_PubSubConnection *connection = wg->linkedConnection;
    UA_ConnectionManager *originalCm = connection->cm;
    uintptr_t originalChannel = connection->sendChannel;
    UA_ConnectionManager *cm = TestConnectionManager_new("udp", NULL);
    ck_assert_ptr_nonnull(cm);
    uintptr_t channel;
    ck_assert_uint_eq(TestConnectionManager_createConnection(cm, NULL, NULL,
        connectionCallback, &channel), UA_STATUSCODE_GOOD);
    TestConnectionManager_setContext(cm, &capture);
    cm->sendWithConnection = captureMessage;
    connection->cm = cm;
    connection->sendChannel = channel;
    if(el->state != UA_EVENTLOOPSTATE_STARTED)
        ck_assert_uint_eq(el->start(el), UA_STATUSCODE_GOOD);

    lockServer(server);
    ck_assert_uint_eq(UA_WriterGroup_addPublishCallback(getPSM(server), wg), UA_STATUSCODE_GOOD);
    UA_UInt64 timerId = wg->publishCallbackId;
    ck_assert_uint_ne(timerId, 0);
    /* Registering twice must not create duplicate publications. */
    ck_assert_uint_eq(UA_WriterGroup_addPublishCallback(getPSM(server), wg), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(wg->publishCallbackId, timerId);
    unlockServer(server);

    UA_UInt32 firstDelay = aligned ? 25 : 100;
    UA_fakeSleep(firstDelay - 1);
    ck_assert_uint_eq(el->run(el, 0), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(capture.count, 0);
    UA_fakeSleep(1);
    ck_assert_uint_eq(el->run(el, 0), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(capture.count, 1);

    /* Miss two cycles: basetime resumes at the original phase, while the
     * default policy waits a full interval from the delayed execution. */
    UA_fakeSleep(260);
    ck_assert_uint_eq(el->run(el, 0), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(capture.count, 2);
    UA_UInt32 nextDelay = aligned ? 40 : 100;
    UA_fakeSleep(nextDelay - 1);
    ck_assert_uint_eq(el->run(el, 0), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(capture.count, 2);
    UA_fakeSleep(1);
    ck_assert_uint_eq(el->run(el, 0), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(capture.count, 3);

    lockServer(server);
    UA_WriterGroup_removePublishCallback(getPSM(server), wg);
    ck_assert_uint_eq(wg->publishCallbackId, 0);
    unlockServer(server);
    UA_fakeSleep(130);
    ck_assert_uint_eq(el->run(el, 0), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(capture.count, 3);

    /* Restarting uses the original basetime, not the time of registration. */
    lockServer(server);
    ck_assert_uint_eq(UA_WriterGroup_addPublishCallback(getPSM(server), wg), UA_STATUSCODE_GOOD);
    unlockServer(server);
    UA_fakeSleep(aligned ? 69 : 99);
    ck_assert_uint_eq(el->run(el, 0), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(capture.count, 3);
    UA_fakeSleep(1);
    ck_assert_uint_eq(el->run(el, 0), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(capture.count, 4);
    lockServer(server);
    UA_WriterGroup_removePublishCallback(getPSM(server), wg);
    unlockServer(server);
    connection->cm = originalCm;
    connection->sendChannel = originalChannel;
    cm->eventSource.free(&cm->eventSource);
    clearCapture(&capture);
} END_TEST

START_TEST(NetworkMessageNumbersRestartEachCycle) {
    UA_WriterGroup *wg = createPublisher(3, 0);
    PublishCapture capture = capturePublishes(wg, 2);
    ck_assert_uint_eq(capture.count, 6);
    for(size_t i = 0; i < capture.count; i++) {
        UA_NetworkMessage nm;
        memset(&nm, 0, sizeof(nm));
        ck_assert_uint_eq(UA_NetworkMessage_decodeBinary(&capture.messages[i], &nm, NULL, NULL),
                          UA_STATUSCODE_GOOD);
        ck_assert(nm.groupHeader.networkMessageNumberEnabled);
        ck_assert_uint_eq(nm.groupHeader.networkMessageNumber, i % 3 + 1);
        UA_NetworkMessage_clear(&nm);
    }
    clearCapture(&capture);
} END_TEST

START_TEST(ConfiguredSizeReachesRuntimeEncoder) {
    UA_UInt16 size = _i == 0 ? 32 : 1;
    UA_WriterGroup *wg = createPublisher(2, size);
    wg->config.maxEncapsulatedDataSetMessageCount = 2;
    PublishCapture capture = capturePublishes(wg, 1);
    ck_assert_uint_eq(capture.count, 1);
    const UA_ByteString *buf = &capture.messages[0];
    /* UADP flags, GroupFlags/NetworkMessageNumber, payload count/writer ids,
     * then two UInt16 DataSetMessage sizes. */
    size_t sizesOffset = 9;
    ck_assert_uint_gt(buf->length, sizesOffset + 4);
    UA_UInt16 firstSize = (UA_UInt16)(buf->data[sizesOffset] | buf->data[sizesOffset + 1] << 8);
    UA_UInt16 secondSize = (UA_UInt16)(buf->data[sizesOffset + 2] | buf->data[sizesOffset + 3] << 8);
    ck_assert_uint_eq(firstSize, size); /* Fixed, even if the message does not fit */
    ck_assert_uint_eq(secondSize, firstSize);
    size_t payload = sizesOffset + 4;
    ck_assert_uint_eq(buf->length, payload + 2 * (size_t)size);
    ck_assert_int_eq((buf->data[payload] & 1) != 0, _i == 0);
    ck_assert_int_eq((buf->data[payload + firstSize] & 1) != 0, _i == 0);
    if(_i == 0) {
        for(size_t i = 8; i < 32; i++) {
            ck_assert_uint_eq(buf->data[payload + i], 0);
            ck_assert_uint_eq(buf->data[payload + 32 + i], 0);
        }
    }
    clearCapture(&capture);
} END_TEST

/* The headers take 4 bytes and each DataSetMessage 8 bytes. An invalid message
 * without content takes 3 bytes. */
START_TEST(FixedPlacement) {
    enum {OFFSETS, SECOND_DISABLED, LAST_DISABLED, ALL_DISABLED, NUMBERS, EMPTY_NUMBER,
          UNSORTED_NUMBERS, UNSORTED_OFFSETS, SINGLE, PAYLOAD_HEADER, PARTIAL_DATA,
          NO_DATA, TOO_LARGE, OVERLAP, INSIDE_HEADERS, REUSED_NUMBER};
    UA_WriterGroup *wg = createPublisher(3, 0); /* Batch size of one */
    if(_i != PAYLOAD_HEADER)
        uadpSettings(wg)->networkMessageContentMask &=
            ~UA_UADPNETWORKMESSAGECONTENTMASK_PAYLOADHEADER;
    UA_DataSetWriter *w[3];
    w[0] = LIST_FIRST(&wg->writers);
    w[1] = LIST_NEXT(w[0], listEntry);
    w[2] = LIST_NEXT(w[1], listEntry);
    size_t offsets[3] = {10, 30, 50};
    for(size_t i = 0; i < 3; i++)
        setWriterPlacement(w[i], 1, offsets[i]);

    size_t cycles = 1, messages = 1, length = 58;
    UA_Byte numbers[3] = {1, 0, 0};
    UA_Boolean valid[3] = {true, true, true};
    UA_PubSubState state = UA_PUBSUBSTATE_OPERATIONAL;
    switch(_i) {
    case SECOND_DISABLED:
        w[1]->head.state = UA_PUBSUBSTATE_DISABLED;
        valid[1] = false;
        break;
    case LAST_DISABLED:
        w[2]->head.state = UA_PUBSUBSTATE_ERROR;
        valid[2] = false;
        length = 53;
        break;
    case ALL_DISABLED:
        for(size_t i = 0; i < 3; i++)
            w[i]->head.state = UA_PUBSUBSTATE_DISABLED;
        messages = 0;
        break;
    case NUMBERS:
        setWriterPlacement(w[2], 3, 10);
        messages = 2;
        numbers[1] = 3;
        break;
    case EMPTY_NUMBER:
        /* The second NetworkMessage has only an invalid message */
        setWriterPlacement(w[1], 2, 10);
        setWriterPlacement(w[2], 3, 10);
        w[1]->head.state = UA_PUBSUBSTATE_DISABLED;
        messages = 3;
        numbers[1] = 2;
        numbers[2] = 3;
        break;
    case UNSORTED_NUMBERS:
        setWriterPlacement(w[0], 2, 10);
        setWriterPlacement(w[2], 0, 0); /* Not fixed. Needs its own message. */
        messages = 3;
        numbers[1] = 2;
        numbers[2] = 3;
        break;
    case UNSORTED_OFFSETS:
        setWriterPlacement(w[0], 1, 50);
        setWriterPlacement(w[2], 1, 10);
        break;
    case SINGLE:
        uadpSettings(wg)->dataSetOrdering = UA_DATASETORDERINGTYPE_ASCENDINGWRITERIDSINGLE;
        state = UA_PUBSUBSTATE_ERROR; /* Three writers need number one */
        break;
    case PAYLOAD_HEADER:
        /* Count, three ids and three sizes. The offsets are not used. */
        length = 4 + 1 + 3 * 2 + 3 * 2 + 3 * 8;
        break;
    case NO_DATA:
        /* An interval without data has no NetworkMessage */
        server->config.pubSubConfig.enableDeltaFrames = true;
        addSecondField(w[0], false);
        for(size_t i = 0; i < 3; i++)
            w[i]->config.keyFrameCount = 10;
        cycles = 3;
        break;
    case TOO_LARGE:
        /* Only 7 bytes are left until the second message */
        offsets[1] = 17;
        setWriterPlacement(w[1], 1, offsets[1]);
        valid[0] = false;
        break;
    case PARTIAL_DATA:
        /* After the first key frames, only the second writer has data. */
        server->config.pubSubConfig.enableDeltaFrames = true;
        addSecondField(w[0], false);
        w[0]->config.keyFrameCount = w[2]->config.keyFrameCount = 10;
        cycles = messages = 3;
        numbers[1] = numbers[2] = 1;
        break;
    case OVERLAP:
        ((UA_UadpDataSetWriterMessageDataType*)
         w[0]->config.messageSettings.content.decoded.data)->configuredSize = 21;
        messages = 0;
        state = UA_PUBSUBSTATE_ERROR;
        break;
    case INSIDE_HEADERS:
        setWriterPlacement(w[0], 1, 3);
        messages = 0;
        state = UA_PUBSUBSTATE_ERROR;
        break;
    case REUSED_NUMBER:
        uadpSettings(wg)->dataSetOrdering = UA_DATASETORDERINGTYPE_ASCENDINGWRITERID;
        setWriterPlacement(w[0], 2, 10);
        numbers[0] = 2;
        state = UA_PUBSUBSTATE_ERROR;
        break;
    default:
        break;
    }

    PublishCapture c = capturePublishes(wg, cycles);
    ck_assert_uint_eq(c.count, messages);
    ck_assert_uint_eq(wg->head.state, state);
    for(size_t i = 0; i < messages; i++)
        ck_assert_uint_eq(c.messages[i].data[2], numbers[i]);
    if(_i == PARTIAL_DATA) {
        for(size_t i = 0; i < 3; i++) {
            ck_assert_uint_eq(c.messages[0].data[offsets[i]] & 1, 1);
            ck_assert_uint_eq(c.messages[2].data[offsets[i]] & 1, i == 1);
        }
    } else if(_i == OFFSETS || _i == SECOND_DISABLED || _i == LAST_DISABLED ||
              _i == UNSORTED_OFFSETS || _i == TOO_LARGE || _i == PAYLOAD_HEADER) {
        const UA_ByteString *msg = &c.messages[0];
        ck_assert_uint_eq(msg->length, length);
        size_t pos = 4;
        for(size_t i = 0; _i != PAYLOAD_HEADER && i < 3; i++) {
            for(; pos < offsets[i]; pos++)
                ck_assert_uint_eq(msg->data[pos], 0);
            ck_assert_uint_eq(msg->data[pos], valid[i] ? 1 : 0);
            if(valid[i])
                pos += 8;
        }
    }
    clearCapture(&c);
} END_TEST

static unsigned warnings;

static void
countWarnings(void *context, UA_LogLevel level, UA_LogCategory category,
              const char *msg, va_list args) {
    if(level == UA_LOGLEVEL_WARNING)
        warnings++;
}

/* A growing value must neither move the other messages nor stop the group */
START_TEST(FixedPlacementGrowingValue) {
    UA_WriterGroup *wg = createPublisher(3, 0);
    uadpSettings(wg)->networkMessageContentMask &=
        ~UA_UADPNETWORKMESSAGECONTENTMASK_PAYLOADHEADER;
    size_t offset = 10;
    UA_DataSetWriter *dsw;
    LIST_FOREACH(dsw, &wg->writers, listEntry) {
        setWriterPlacement(dsw, 1, offset);
        offset += 20;
    }
    UA_VariableAttributes attr = UA_VariableAttributes_default;
    attr.dataType = UA_TYPES[UA_TYPES_STRING].typeId;
    attr.accessLevel = UA_ACCESSLEVELMASK_READ | UA_ACCESSLEVELMASK_WRITE;
    UA_String values[3] = {UA_STRING("short"), UA_STRING("longer than the free space"),
                           UA_STRING("short")};
    UA_Variant_setScalar(&attr.value, &values[0], &UA_TYPES[UA_TYPES_STRING]);
    UA_NodeId source;
    ck_assert_uint_eq(UA_Server_addVariableNode(server, UA_NODEID_NULL,
        UA_NODEID_NUMERIC(0, UA_NS0ID_OBJECTSFOLDER), UA_NODEID_NUMERIC(0, UA_NS0ID_ORGANIZES),
        UA_QUALIFIEDNAME(1, "text"), UA_NODEID_NUMERIC(0, UA_NS0ID_BASEDATAVARIABLETYPE),
        attr, NULL, &source), UA_STATUSCODE_GOOD);
    UA_DataSetField *field = TAILQ_FIRST(&LIST_FIRST(&wg->writers)->connectedDataSet->fields);
    UA_NodeId *variable = &field->config.field.variable.publishParameters.publishedVariable;
    UA_NodeId_clear(variable);
    *variable = source;

    static UA_Logger logger = {countWarnings, NULL, NULL};
    UA_PubSubManager *psm = getPSM(server);
    UA_Logger *original = psm->logging;
    psm->logging = &logger;
    warnings = 0;
    for(size_t i = 0; i < 3; i++) {
        UA_Variant_setScalar(&attr.value, &values[i], &UA_TYPES[UA_TYPES_STRING]);
        ck_assert_uint_eq(UA_Server_writeValue(server, source, attr.value), UA_STATUSCODE_GOOD);
        PublishCapture c = capturePublishes(wg, 2);
        ck_assert_uint_eq(c.count, 2);
        ck_assert_uint_eq(wg->head.state, UA_PUBSUBSTATE_OPERATIONAL);
        ck_assert_uint_eq(c.messages[0].data[10] & 1, i != 1);
        ck_assert_uint_eq(c.messages[0].data[30] & 1, i != 1);
        ck_assert_uint_eq(c.messages[0].data[50] & 1, 1); /* The last can grow */
        ck_assert_uint_eq(warnings, i == 0 ? 0 : 1); /* Do not flood the log */
        clearCapture(&c);
    }
    psm->logging = original;
} END_TEST

/* Only the first number is fixed. The second message moves on to the next
 * NetworkMessage if its offset is already used. */
START_TEST(PartlyFixedPlacement) {
    UA_WriterGroup *wg = createPublisher(3, 0);
    uadpSettings(wg)->networkMessageContentMask &=
        ~UA_UADPNETWORKMESSAGECONTENTMASK_PAYLOADHEADER;
    wg->config.maxEncapsulatedDataSetMessageCount = 3;
    UA_DataSetWriter *dsw = LIST_FIRST(&wg->writers);
    setWriterPlacement(dsw, 1, 10);
    dsw = LIST_NEXT(dsw, listEntry);
    setWriterPlacement(dsw, 0, 10);
    setWriterPlacement(LIST_NEXT(dsw, listEntry), 0, 30);
    PublishCapture c = capturePublishes(wg, 1);
    ck_assert_uint_eq(wg->head.state, UA_PUBSUBSTATE_OPERATIONAL);
    ck_assert_uint_eq(c.count, 2);
    ck_assert_uint_eq(c.messages[0].data[2], 1);
    ck_assert_uint_eq(c.messages[1].data[2], 2);
    ck_assert_uint_eq(c.messages[0].length, 18);
    ck_assert_uint_eq(c.messages[1].length, 38);
    clearCapture(&c);
} END_TEST

static UA_NodeId removalGroup;
static UA_NodeId removalSibling;
static UA_Boolean removeGroup;
static size_t removals;

static void
removeOnError(UA_Server *s, const UA_NodeId id, UA_PubSubState state, UA_StatusCode reason) {
    if(state != UA_PUBSUBSTATE_ERROR)
        return;
    ck_assert_uint_eq(UA_Server_disableWriterGroup(s, removalGroup), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(removeGroup ? UA_Server_removeWriterGroup(s, removalGroup) :
                      UA_Server_removeDataSetWriter(s, id), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(UA_Server_removeDataSetWriter(s, id), UA_STATUSCODE_BADNOTFOUND);
    if(!UA_NodeId_isNull(&removalSibling))
        ck_assert_uint_eq(UA_Server_removeDataSetWriter(s, removalSibling), UA_STATUSCODE_GOOD);
    removals++;
}

/* The application can disable the group of a failed writer in the callback and
 * remove either of them. In the last two cases, both writers fail. The first
 * notification removes one or both. A remaining writer is only paused. */
START_TEST(RemoveFailedWriter) {
    UA_WriterGroup *wg = createPublisher(2, 0);
    removalGroup = wg->head.identifier;
    removeGroup = (_i == 2);
    removals = 0;
    UA_DataSetWriter *failing = LIST_FIRST(&wg->writers);
    UA_DataSetWriter *sibling = LIST_NEXT(failing, listEntry);
    removalSibling = (_i == 4) ? sibling->head.identifier : UA_NODEID_NULL;
    if(_i == 1 || _i == 2) {
        /* The failed writer leaves an invalid message */
        uadpSettings(wg)->networkMessageContentMask &=
            ~UA_UADPNETWORKMESSAGECONTENTMASK_PAYLOADHEADER;
        setWriterPlacement(failing, 1, 10);
        setWriterPlacement(sibling, 1, 30);
    }

    /* RawData cannot replace a missing value without a known type. */
    UA_DataSetField *field = TAILQ_FIRST(&failing->connectedDataSet->fields);
    UA_NodeId *variable = &field->config.field.variable.publishParameters.publishedVariable;
    UA_NodeId_clear(variable);
    *variable = UA_NODEID_NUMERIC(1, 999999);
    failing->connectedDataSet->dataSetMetaData.fields[0].dataType =
        UA_NODEID_NUMERIC(1, 999999);
    failing->config.dataSetFieldContentMask = UA_DATASETFIELDCONTENTMASK_RAWDATA;
    if(_i > 2)
        sibling->config.dataSetFieldContentMask = UA_DATASETFIELDCONTENTMASK_RAWDATA;

    server->config.pubSubConfig.stateChangeCallback = removeOnError;
    PublishCapture c = capturePublishes(wg, 1);
    server->config.pubSubConfig.stateChangeCallback = NULL;
    ck_assert_uint_eq(removals, 1);
    if(_i == 3)
        ck_assert_uint_eq(sibling->head.state, UA_PUBSUBSTATE_PAUSED);
    ck_assert_uint_eq(c.count, _i > 2 ? 0 : 1);
    if(c.count > 0 && _i > 0) {
        ck_assert_uint_eq(c.messages[0].data[10], 0);
        ck_assert_uint_eq(c.messages[0].data[30] & 1, 1);
    }
    clearCapture(&c);
    wg = UA_WriterGroup_find(getPSM(server), removalGroup);
    ck_assert((wg == NULL) == (_i == 2));
    if(wg)
        ck_assert_uint_eq(wg->writersCount, _i == 4 ? 0 : 1);
} END_TEST

/* Remove components from the callbacks of a state cascade. The cascade continues
 * with the remaining components. */
typedef enum {
    REMOVE_SELF, REMOVE_NEXT, REMOVE_PREVIOUS, REMOVE_WRITERS, REMOVE_GROUP,
    REMOVE_CONNECTION, REMOVE_ALL, REMOVE_KINDS
} RemovalKind;

static struct {
    RemovalKind kind;
    UA_NodeId trigger;
    UA_NodeId connections[2];
    UA_NodeId group;
    UA_NodeId writers[3];
    size_t calls;
} cascade;

static void
removeInCascade(UA_Server *s, const UA_NodeId *id) {
    if(cascade.calls || !UA_NodeId_equal(id, &cascade.trigger))
        return;
    cascade.calls++;
    if(cascade.kind < REMOVE_GROUP) {
        ck_assert_uint_eq(UA_Server_disableWriterGroup(s, cascade.group), UA_STATUSCODE_GOOD);
        for(size_t i = 0; i < 3; i++) {
            if((cascade.kind == REMOVE_SELF && i != 1) ||
               (cascade.kind == REMOVE_NEXT && i != 2) ||
               (cascade.kind == REMOVE_PREVIOUS && i != 0))
                continue;
            ck_assert_uint_eq(UA_Server_removeDataSetWriter(s, cascade.writers[i]),
                              UA_STATUSCODE_GOOD);
            ck_assert_uint_eq(UA_Server_removeDataSetWriter(s, cascade.writers[i]),
                              UA_STATUSCODE_BADNOTFOUND);
        }
    } else if(cascade.kind == REMOVE_GROUP) {
        ck_assert_uint_eq(UA_Server_removeWriterGroup(s, cascade.group), UA_STATUSCODE_GOOD);
    } else {
        ck_assert_uint_eq(UA_Server_removePubSubConnection(s, cascade.connections[0]),
                          UA_STATUSCODE_GOOD);
        if(cascade.kind == REMOVE_ALL)
            ck_assert_uint_eq(UA_Server_removePubSubConnection(s, cascade.connections[1]),
                              UA_STATUSCODE_GOOD);
    }
    /* The id passed to the callback remains valid */
    ck_assert(UA_NodeId_equal(id, &cascade.trigger));
}

static void
removeBeforeChange(UA_Server *s, UA_NodeId id, UA_PubSubState *target) {
    removeInCascade(s, &id);
}

static void
removeAfterChange(UA_Server *s, UA_NodeId id, UA_PubSubState state, UA_StatusCode reason) {
    removeInCascade(s, &id);
}

START_TEST(RemoveInStateCallback) {
    UA_Boolean before = _i % 2;
    memset(&cascade, 0, sizeof(cascade));
    cascade.kind = (RemovalKind)((_i / 2) % REMOVE_KINDS);
    size_t level = (size_t)_i / (2 * REMOVE_KINDS);

    UA_WriterGroup *wg = createPublisher(3, 0);
    UA_PubSubConnection *c = wg->linkedConnection;
    UA_PubSubConnectionConfig cc = c->config;
    cc.name = UA_STRING("Other connection");
    ck_assert_uint_eq(UA_Server_addPubSubConnection(server, &cc, &cascade.connections[1]),
                      UA_STATUSCODE_GOOD);
    UA_Server_disableAllPubSubComponents(server);
    cascade.connections[0] = c->head.identifier;
    cascade.group = wg->head.identifier;
    size_t i = 0;
    UA_DataSetWriter *dsw;
    LIST_FOREACH(dsw, &wg->writers, listEntry)
        cascade.writers[i++] = dsw->head.identifier;
    cascade.trigger = level == 0 ? cascade.writers[1] :
        level == 1 ? cascade.group : cascade.connections[0];

    UA_PubSubConfiguration *config = &server->config.pubSubConfig;
    if(before)
        config->beforeStateChangeCallback = removeBeforeChange;
    else
        config->stateChangeCallback = removeAfterChange;
    UA_StatusCode res = UA_Server_enableAllPubSubComponents(server);
    config->beforeStateChangeCallback = NULL;
    config->stateChangeCallback = NULL;
    ck_assert_uint_eq(cascade.calls, 1);

    /* Only the component that was to be enabled can be missing */
    if(!before)
        ck_assert_uint_eq(res, UA_STATUSCODE_GOOD);
    else
        ck_assert(res == UA_STATUSCODE_GOOD || res == UA_STATUSCODE_BADNOTFOUND);

    UA_PubSubManager *psm = getPSM(server);
    c = UA_PubSubConnection_find(psm, cascade.connections[0]);
    ck_assert((c == NULL) == (cascade.kind >= REMOVE_CONNECTION));
    ck_assert_uint_eq(psm->connectionsSize, cascade.kind == REMOVE_ALL ? 0 :
                      cascade.kind == REMOVE_CONNECTION ? 1 : 2);
    UA_PubSubConnection *other = UA_PubSubConnection_find(psm, cascade.connections[1]);
    if(other)
        ck_assert_uint_eq(other->head.state, UA_PUBSUBSTATE_PAUSED);
    if(c) {
        ck_assert_uint_eq(c->head.state, UA_PUBSUBSTATE_PAUSED);
        ck_assert_uint_eq(reader->head.state, UA_PUBSUBSTATE_PAUSED);
    }
    wg = UA_WriterGroup_find(psm, cascade.group);
    ck_assert((wg == NULL) == (cascade.kind >= REMOVE_GROUP));
    if(wg) {
        ck_assert_uint_eq(wg->writersCount, cascade.kind == REMOVE_WRITERS ? 0 : 2);
    }

    /* The memory is released by the EventLoop or together with the server */
    ck_assert_ptr_nonnull(psm->deleteList);
    if(before == (level % 2)) {
        UA_EventLoop *el = server->config.eventLoop;
        ck_assert_uint_eq(el->start(el), UA_STATUSCODE_GOOD);
        el->run(el, 0);
        ck_assert_ptr_null(psm->deleteList);
    }
} END_TEST

/* A state machine has to finish before its component can be removed */
static UA_StatusCode
removeInStateMachine(UA_Server *s, UA_NodeId id, void *context, UA_PubSubState *state,
                     UA_PubSubState target) {
    if(target == UA_PUBSUBSTATE_OPERATIONAL) {
        ck_assert_uint_eq(UA_Server_removeWriterGroup(s, id), UA_STATUSCODE_BADINVALIDSTATE);
        ck_assert_uint_eq(UA_Server_removePubSubConnection(s, cascade.connections[0]),
                          UA_STATUSCODE_BADINVALIDSTATE);
        cascade.calls++;
    }
    *state = target;
    return UA_STATUSCODE_GOOD;
}

START_TEST(RemoveInStateMachine) {
    memset(&cascade, 0, sizeof(cascade));
    UA_WriterGroup *wg = createPublisher(1, 0);
    cascade.connections[0] = wg->linkedConnection->head.identifier;
    wg->head.state = UA_PUBSUBSTATE_DISABLED;
    wg->config.customStateMachine = removeInStateMachine;
    UA_NodeId id = wg->head.identifier;
    ck_assert_uint_eq(UA_Server_enableWriterGroup(server, id), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(cascade.calls, 1);
    ck_assert_ptr_eq(UA_WriterGroup_find(getPSM(server), id), wg);
    ck_assert_uint_eq(UA_Server_removeWriterGroup(server, id), UA_STATUSCODE_GOOD);
} END_TEST

/* Promoted fields need their own NetworkMessage, but no special order */
START_TEST(FixedNumberWithPromotedFields) {
    UA_WriterGroup *wg = createPublisher(1, 0);
    UA_DataSetWriter *promoted = LIST_FIRST(&wg->writers);
    promoteFirstField(wg);
    setWriterPlacement(promoted, 2, 0);

    wg->head.state = UA_PUBSUBSTATE_DISABLED;
    UA_PublishedDataSetConfig pc;
    memset(&pc, 0, sizeof(pc));
    pc.name = UA_STRING("other source");
    UA_NodeId pdsId;
    ck_assert_uint_eq(UA_Server_addPublishedDataSet(server, &pc, &pdsId).addResult,
                      UA_STATUSCODE_GOOD);
    UA_UadpDataSetWriterMessageDataType settings;
    UA_UadpDataSetWriterMessageDataType_init(&settings);
    settings.networkMessageNumber = 1;
    UA_DataSetWriterConfig dc;
    memset(&dc, 0, sizeof(dc));
    dc.name = UA_STRING("other writer");
    dc.dataSetWriterId = 42;
    UA_ExtensionObject_setValue(&dc.messageSettings, &settings,
                               &UA_TYPES[UA_TYPES_UADPDATASETWRITERMESSAGEDATATYPE]);
    ck_assert_uint_eq(UA_Server_addDataSetWriter(server, wg->head.identifier, pdsId, &dc, NULL),
                      UA_STATUSCODE_GOOD);
    LIST_NEXT(promoted, listEntry)->head.state = UA_PUBSUBSTATE_OPERATIONAL;
    wg->head.state = UA_PUBSUBSTATE_OPERATIONAL;

    PublishCapture c = capturePublishes(wg, 1);
    ck_assert_uint_eq(c.count, 2);
    ck_assert_uint_eq(wg->head.state, UA_PUBSUBSTATE_OPERATIONAL);
    const UA_UInt16 ids[2] = {42, 17};
    for(UA_UInt16 i = 0; i < 2; i++) {
        UA_NetworkMessage nm;
        ck_assert_uint_eq(UA_NetworkMessage_decodeBinary(&c.messages[i], &nm, NULL, NULL),
                          UA_STATUSCODE_GOOD);
        ck_assert_uint_eq(nm.groupHeader.networkMessageNumber, i + 1);
        ck_assert_uint_eq(nm.dataSetWriterIds[0], ids[i]);
        ck_assert_uint_eq(nm.promotedFieldsSize, i);
        UA_NetworkMessage_clear(&nm);
    }
    clearCapture(&c);
} END_TEST

/* The offset table describes a single NetworkMessage */
START_TEST(FixedPlacementOffsetTable) {
    UA_WriterGroup *wg = createPublisher(2, 0);
    uadpSettings(wg)->networkMessageContentMask &=
        ~UA_UADPNETWORKMESSAGECONTENTMASK_PAYLOADHEADER;
    UA_DataSetWriter *first = LIST_FIRST(&wg->writers);
    UA_DataSetWriter *second = LIST_NEXT(first, listEntry);
    setWriterPlacement(first, 2, _i == 2 ? 30 : 10);
    setWriterPlacement(second, 2, _i == 2 ? 10 : 30);
    if(_i == 1)
        setWriterPlacement(first, 1, 10);
    if(_i == 3)
        setWriterPlacement(second, 2, 17); /* The first message does not fit */
    UA_PubSubOffsetTable ot;
    UA_StatusCode res =
        UA_Server_computeWriterGroupOffsetTable(server, wg->head.identifier, &ot);
    if(_i == 1 || _i == 3) {
        ck_assert_uint_eq(res, UA_STATUSCODE_BADCONFIGURATIONERROR);
        return;
    }
    ck_assert_uint_eq(res, UA_STATUSCODE_GOOD);
    size_t found = 0;
    for(size_t i = 0; i < ot.offsetsSize; i++) {
        if(ot.offsets[i].offsetType != UA_PUBSUBOFFSETTYPE_DATASETMESSAGE)
            continue;
        const UA_DataSetWriter *dsw = (found == 0) == (_i == 0) ? first : second;
        ck_assert(UA_NodeId_equal(&ot.offsets[i].component, &dsw->head.identifier));
        ck_assert_uint_eq(ot.offsets[i].offset, found++ == 0 ? 10 : 30);
    }
    ck_assert_uint_eq(found, 2);
    ck_assert_uint_eq(ot.networkMessage.length, 38);
    ck_assert_uint_eq(ot.networkMessage.data[2], 2);
    UA_PubSubOffsetTable_clear(&ot);
} END_TEST

START_TEST(ConfiguredSizePadsEmptyMessages) {
    UA_DataSetMessage dsm;
    memset(&dsm, 0, sizeof(dsm));
    dsm.header.dataSetMessageValid = true;
    if(_i % 3 == 1) dsm.header.fieldEncoding = UA_FIELDENCODING_RAWDATA;
    if(_i % 3 == 2) dsm.header.dataSetMessageType = UA_DATASETMESSAGE_KEEPALIVE;
    UA_DataSetMessage_EncodingMetaData emd;
    memset(&emd, 0, sizeof(emd));
    emd.dataSetWriterId = 17;
    emd.configuredSize = _i < 3 ? 32 : 0;
    UA_NetworkMessage_EncodingOptions eo;
    memset(&eo, 0, sizeof(eo));
    eo.metaDataSize = 1;
    eo.metaData = &emd;
    UA_NetworkMessage nm;
    memset(&nm, 0, sizeof(nm));
    nm.version = 1;
    nm.payloadHeaderEnabled = true;
    nm.messageCount = 1;
    nm.dataSetWriterIds[0] = 17;
    nm.payload.dataSetMessages = &dsm;
    size_t payloadSize = _i < 3 ? 32 : (_i % 3 == 0 ? 3 : (_i % 3 == 1 ? 1 : 2));
    ck_assert_uint_eq(UA_NetworkMessage_calcSizeBinary(&nm, &eo), 4 + payloadSize);
    UA_ByteString buf = UA_BYTESTRING_NULL;
    ck_assert_uint_eq(UA_NetworkMessage_encodeBinary(&nm, &buf, &eo), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(buf.length, 4 + payloadSize);
    if(_i < 3) {
        for(size_t i = 7; i < buf.length; i++)
            ck_assert_uint_eq(buf.data[i], 0);
    }
    UA_ByteString_clear(&buf);
} END_TEST

#ifdef UA_ENABLE_JSON_ENCODING
START_TEST(JsonKeyFramesNeedNoHistory) {
    server->config.pubSubConfig.enableDeltaFrames = true;
    UA_WriterGroup *wg = createPublisher(1, 0);
    UA_DataSetWriter *writer = LIST_FIRST(&wg->writers);
    writer->config.keyFrameCount = 10;
    addSecondField(writer, false);
    configureJsonPublisher(wg, jsonHeaders);
    PublishCapture c = capturePublishes(wg, 2);
    ck_assert_uint_eq(c.count, 2);
    ck_assert_ptr_null(writer->lastSamples);
    clearCapture(&c);
} END_TEST

START_TEST(RejectKeepAlivePayload) {
    UA_ByteString encoded = UA_BYTESTRING(
        "{\"MessageType\":\"ua-data\",\"Messages\":[{\"DataSetWriterId\":17,"
        "\"Payload\":{\"value\":42},\"MessageType\":\"ua-keepalive\"}]}");
    UA_NetworkMessage nm = {0};
    ck_assert_uint_eq(UA_NetworkMessage_decodeJson(&encoded, &nm, NULL, NULL),
                      UA_STATUSCODE_BADDECODINGERROR);
    UA_NetworkMessage_clear(&nm);
} END_TEST

START_TEST(JsonNetworkContentMaskControlsOutput) {
    UA_WriterGroup *wg = createPublisher(2, 0);
    UA_UInt32 mask = jsonHeaders;
    if(_i & 1) mask |= UA_JSONNETWORKMESSAGECONTENTMASK_PUBLISHERID;
    if(_i & 2) mask |= UA_JSONNETWORKMESSAGECONTENTMASK_DATASETCLASSID;
    if(_i & 4) mask |= UA_JSONNETWORKMESSAGECONTENTMASK_SINGLEDATASETMESSAGE;
    configureJsonPublisher(wg, mask);
    UA_Guid classId = {0x12345678, 0x1234, 0x5678, {1, 2, 3, 4, 5, 6, 7, 8}};
    LIST_FIRST(&wg->writers)->connectedDataSet->dataSetMetaData.dataSetClassId = classId;
    PublishCapture capture = capturePublishes(wg, 1);
    ck_assert_uint_eq(capture.count, (_i & 4) ? 2 : 1);
    for(size_t i = 0; i < capture.count; i++) {
        char json[4096];
        ck_assert_uint_lt(capture.messages[i].length, sizeof(json));
        memcpy(json, capture.messages[i].data, capture.messages[i].length);
        json[capture.messages[i].length] = 0;
        ck_assert_int_eq(strstr(json, "\"PublisherId\":") != NULL, (_i & 1) != 0);
        ck_assert_int_eq(strstr(json, "\"DataSetClassId\":") != NULL, (_i & 2) != 0);
        if(_i & 2)
            ck_assert_ptr_nonnull(strstr(json, "12345678-1234-5678-0102-030405060708"));
        ck_assert_ptr_nonnull(strstr(json, (_i & 4) ? "\"Messages\":{" : "\"Messages\":[{"));
        ck_assert_ptr_nonnull(strstr(json, "\"DataSetWriterId\":"));
        ck_assert_ptr_nonnull(strstr(json, "ua-keyframe"));
        ck_assert_ptr_nonnull(strstr(json, "\"value\":"));
        ck_assert_ptr_null(strstr(json, "\"SequenceNumber\":"));
        ck_assert_ptr_null(strstr(json, "\"Timestamp\":"));
        UA_NetworkMessage decoded;
        memset(&decoded, 0, sizeof(decoded));
        ck_assert_uint_eq(UA_NetworkMessage_decodeJson(&capture.messages[i], &decoded, NULL, NULL),
                          UA_STATUSCODE_GOOD);
        ck_assert_uint_eq(decoded.messageCount, (_i & 4) ? 1 : 2);
        ck_assert_int_eq(decoded.jsonSingleDataSetMessage, (_i & 4) != 0);
        ck_assert_uint_eq(decoded.payload.dataSetMessages[0].fieldCount, 1);
        ck_assert_int_eq(*(UA_Int32*)decoded.payload.dataSetMessages[0].data.keyFrameFields[0].value.data, 123);
        UA_NetworkMessage_clear(&decoded);
    }
    clearCapture(&capture);
} END_TEST

START_TEST(JsonClassIdsControlBatching) {
    UA_WriterGroup *wg = createPublisher(2, 0);
    UA_PublishedDataSetConfig pc;
    memset(&pc, 0, sizeof(pc));
    pc.name = UA_STRING("other source");
    UA_NodeId otherId;
    ck_assert_uint_eq(UA_Server_addPublishedDataSet(server, &pc, &otherId).addResult, UA_STATUSCODE_GOOD);
    UA_DataSetFieldConfig fc;
    memset(&fc, 0, sizeof(fc));
    fc.field.variable.fieldNameAlias = UA_STRING("value");
    fc.field.variable.publishParameters.publishedVariable = targetId;
    fc.field.variable.publishParameters.attributeId = UA_ATTRIBUTEID_VALUE;
    ck_assert_uint_eq(UA_Server_addDataSetField(server, otherId, &fc, NULL).result, UA_STATUSCODE_GOOD);
    UA_PublishedDataSet *otherPds = UA_PublishedDataSet_find(getPSM(server), otherId);
    otherPds->dataSetMetaData.dataSetClassId.data1 = 1234;
    wg->head.state = UA_PUBSUBSTATE_DISABLED;
    UA_DataSetWriterConfig dc;
    memset(&dc, 0, sizeof(dc));
    dc.name = UA_STRING("other class");
    dc.dataSetWriterId = 42;
    ck_assert_uint_eq(UA_Server_addDataSetWriter(server, wg->head.identifier,
        otherPds->head.identifier, &dc, NULL), UA_STATUSCODE_GOOD);
    configureJsonPublisher(wg, jsonHeaders | (_i ? UA_JSONNETWORKMESSAGECONTENTMASK_DATASETCLASSID : 0));
    PublishCapture capture = capturePublishes(wg, 1);
    ck_assert_uint_eq(capture.count, _i ? 2 : 1);
    for(size_t i = 0; i < capture.count; i++) {
        UA_NetworkMessage nm;
        memset(&nm, 0, sizeof(nm));
        ck_assert_uint_eq(UA_NetworkMessage_decodeJson(&capture.messages[i], &nm, NULL, NULL),
                          UA_STATUSCODE_GOOD);
        ck_assert_uint_eq(nm.messageCount, _i ? (i == 0 ? 2 : 1) : 3);
        ck_assert_int_eq(nm.dataSetClassIdEnabled, _i != 0);
        if(_i)
            ck_assert_uint_eq(nm.dataSetClassId.data1, i == 0 ? 0 : 1234);
        UA_NetworkMessage_clear(&nm);
    }
    clearCapture(&capture);
} END_TEST

START_TEST(UnsupportedJsonLayoutsAreRejected) {
    UA_JsonWriterGroupMessageDataType ms;
    UA_JsonWriterGroupMessageDataType_init(&ms);
    UA_UInt32 masks[] = {0, UA_JSONNETWORKMESSAGECONTENTMASK_NETWORKMESSAGEHEADER,
        UA_JSONNETWORKMESSAGECONTENTMASK_DATASETMESSAGEHEADER,
        jsonHeaders | UA_JSONNETWORKMESSAGECONTENTMASK_REPLYTO, jsonHeaders | 0x40};
    ms.networkMessageContentMask = (UA_JsonNetworkMessageContentMask)masks[_i];
    UA_WriterGroupConfig wc;
    memset(&wc, 0, sizeof(wc));
    wc.name = UA_STRING("unsupported json layout");
    wc.encodingMimeType = UA_PUBSUB_ENCODING_JSON;
    UA_ExtensionObject_setValue(&wc.messageSettings, &ms,
                               &UA_TYPES[UA_TYPES_JSONWRITERGROUPMESSAGEDATATYPE]);
    ck_assert_uint_eq(UA_Server_addWriterGroup(server, readerGroup->linkedConnection->head.identifier,
                                              &wc, NULL), UA_STATUSCODE_BADNOTSUPPORTED);
    UA_WriterGroup *wg = createPublisher(1, 0);
    wg->head.state = UA_PUBSUBSTATE_DISABLED;
    ck_assert_uint_eq(UA_Server_updateWriterGroupConfig(server, wg->head.identifier, &wc),
                      UA_STATUSCODE_BADNOTSUPPORTED);
    ck_assert_uint_eq(wg->config.encodingMimeType, UA_PUBSUB_ENCODING_UADP);
} END_TEST

START_TEST(UnsupportedJsonDataSetHeadersAreRejected) {
    UA_WriterGroup *wg = createPublisher(1, 0);
    configureJsonPublisher(wg, jsonHeaders);
    wg->head.state = UA_PUBSUBSTATE_DISABLED;
    UA_JsonDataSetWriterMessageDataType ms;
    UA_JsonDataSetWriterMessageDataType_init(&ms);
    UA_UInt32 required = UA_JSONDATASETMESSAGECONTENTMASK_DATASETWRITERID |
        UA_JSONDATASETMESSAGECONTENTMASK_MESSAGETYPE;
    UA_UInt32 masks[] = {0, UA_JSONDATASETMESSAGECONTENTMASK_DATASETWRITERID,
        UA_JSONDATASETMESSAGECONTENTMASK_MESSAGETYPE,
        required | UA_JSONDATASETMESSAGECONTENTMASK_DATASETWRITERNAME, required | 0x100};
    ms.dataSetMessageContentMask = (UA_JsonDataSetMessageContentMask)masks[_i];
    UA_DataSetWriterConfig dc;
    memset(&dc, 0, sizeof(dc));
    dc.name = UA_STRING("json writer");
    dc.dataSetWriterId = 42;
    UA_ExtensionObject_setValue(&dc.messageSettings, &ms,
                               &UA_TYPES[UA_TYPES_JSONDATASETWRITERMESSAGEDATATYPE]);
    ck_assert_uint_eq(UA_Server_addDataSetWriter(server, wg->head.identifier,
        LIST_FIRST(&wg->writers)->connectedDataSet->head.identifier, &dc, NULL),
        UA_STATUSCODE_BADNOTSUPPORTED);
    ms.dataSetMessageContentMask = (UA_JsonDataSetMessageContentMask)required;
    ck_assert_uint_eq(UA_Server_addDataSetWriter(server, wg->head.identifier,
        LIST_FIRST(&wg->writers)->connectedDataSet->head.identifier, &dc, NULL), UA_STATUSCODE_GOOD);
    /* Bit 7 is ReversibleFieldEncoding in the bundled schema and FieldEncoding1
     * in newer schemas. Both names must remain accepted. */
    ms.dataSetMessageContentMask = (UA_JsonDataSetMessageContentMask)(required | 0x80);
    dc.dataSetWriterId++;
    ck_assert_uint_eq(UA_Server_addDataSetWriter(server, wg->head.identifier,
        LIST_FIRST(&wg->writers)->connectedDataSet->head.identifier, &dc, NULL), UA_STATUSCODE_GOOD);
} END_TEST
#endif

/* A rejected packet never reaches the transport. Its samples cannot serve
 * as a delta baseline, even if the group is re-enabled immediately. */
START_TEST(RejectedPacketRecovery) {
    server->config.pubSubConfig.enableDeltaFrames = true;
    UA_WriterGroup *wg = createPublisher(1, 0);
    UA_DataSetWriter *writer = LIST_FIRST(&wg->writers);
    writer->config.keyFrameCount = 4;
    addSecondField(writer, false);
#ifdef UA_ENABLE_JSON_ENCODING
    if(_i == 1) {
        configureJsonPublisher(wg, jsonHeaders);
        UA_JsonDataSetWriterMessageDataType *ms =
            (UA_JsonDataSetWriterMessageDataType*)writer->config.messageSettings.content.decoded.data;
        ms->dataSetMessageContentMask |= UA_JSONDATASETMESSAGECONTENTMASK_SEQUENCENUMBER;
    } else
#endif
    {
        UA_UadpDataSetWriterMessageDataType *ms =
            (UA_UadpDataSetWriterMessageDataType*)writer->config.messageSettings.content.decoded.data;
        ms->dataSetMessageContentMask = UA_UADPDATASETMESSAGECONTENTMASK_SEQUENCENUMBER;
    }
    wg->config.maxNetworkMessageSize = 1;
    wg->config.publishingInterval = 100;
    wg->linkedConnection->head.state = UA_PUBSUBSTATE_OPERATIONAL;
    getPSM(server)->drv.state = UA_LIFECYCLESTATE_STARTED;
    PublishCapture c = capturePublishes(wg, 1);
    ck_assert_uint_eq(c.count, 0);
    ck_assert_uint_eq(wg->head.state, UA_PUBSUBSTATE_ERROR);
    ck_assert_uint_eq(wg->sequenceNumber, 0);
    ck_assert_int_eq(wg->lastPublishTimeStamp, 0);
    ck_assert_uint_eq(writer->nextSequenceNumber, 0);
    ck_assert_int_eq(writer->lastDataSetMessageTime, 0);
    ck_assert_uint_eq(writer->intervalsUntilKeyFrame, 0);
    clearCapture(&c);

    UA_WriterGroupConfig config;
    UA_NodeId id = wg->head.identifier;
    ck_assert_uint_eq(UA_Server_getWriterGroupConfig(server, id, &config), UA_STATUSCODE_GOOD);
    config.maxNetworkMessageSize = 0;
    ck_assert_uint_eq(UA_Server_updateWriterGroupConfig(server, id, &config), UA_STATUSCODE_GOOD);
    UA_WriterGroupConfig_clear(&config);
    ck_assert_uint_eq(UA_Server_enableWriterGroup(server, id), UA_STATUSCODE_GOOD);
    c = capturePublishes(wg, 1);
    ck_assert_uint_eq(c.count, 1);
    UA_NetworkMessage nm = {0};
    UA_StatusCode res;
#ifdef UA_ENABLE_JSON_ENCODING
    if(_i == 1)
        res = UA_NetworkMessage_decodeJson(&c.messages[0], &nm, NULL, NULL);
    else
#endif
        res = UA_NetworkMessage_decodeBinary(&c.messages[0], &nm, NULL, NULL);
    ck_assert_uint_eq(res, UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(nm.messageCount, 1);
    const UA_DataSetMessage *dsm = nm.payload.dataSetMessages;
    ck_assert_uint_eq(dsm->header.dataSetMessageType, UA_DATASETMESSAGE_DATAKEYFRAME);
    ck_assert(dsm->header.dataSetMessageSequenceNrEnabled);
    ck_assert_uint_eq(dsm->header.dataSetMessageSequenceNr, 0);
    ck_assert_uint_eq(dsm->fieldCount, 2);
    ck_assert_uint_eq(writer->nextSequenceNumber, 1);
    ck_assert_int_eq(writer->lastDataSetMessageTime, wg->lastPublishTimeStamp);
    UA_NetworkMessage_clear(&nm);
    clearCapture(&c);
    UA_PubSubManager_asyncStop(getPSM(server));
} END_TEST

static UA_NodeId sendingGroup, sendingConnection;

static void
disableGroupDuringSend(void) {
    ck_assert_uint_eq(UA_Server_disableWriterGroup(server, sendingGroup), UA_STATUSCODE_GOOD);
}

static void
disableConnectionDuringSend(void) {
    ck_assert_uint_eq(UA_Server_disablePubSubConnection(server, sendingConnection),
                      UA_STATUSCODE_GOOD);
}

static void
disableConnectionOnError(UA_Server *s, const UA_NodeId id, UA_PubSubState state,
                         UA_StatusCode status) {
    if(state == UA_PUBSUBSTATE_ERROR && UA_NodeId_equal(&id, &sendingGroup))
        disableConnectionDuringSend();
}

/* A failed send must not override a disable from a callback */
START_TEST(DisableDuringFailedSend) {
    UA_WriterGroup *wg = createPublisher(1, 0);
    UA_PubSubConnection *connection = wg->linkedConnection;
    connection->head.state = UA_PUBSUBSTATE_OPERATIONAL;
    sendingGroup = wg->head.identifier;
    sendingConnection = connection->head.identifier;
    if(_i == 1)
        afterFirstSend = disableGroupDuringSend;
    else if(_i == 2)
        afterFirstSend = disableConnectionDuringSend;
    else if(_i == 3)
        server->config.pubSubConfig.stateChangeCallback = disableConnectionOnError;
    PublishCapture capture =
        capturePublications(wg, 1, false, UA_STATUSCODE_BADCONNECTIONCLOSED);
    afterFirstSend = NULL;
    server->config.pubSubConfig.stateChangeCallback = NULL;
    ck_assert_uint_eq(capture.count, 1);
    clearCapture(&capture);

    static const UA_PubSubState groupStates[4] = {
        UA_PUBSUBSTATE_ERROR, UA_PUBSUBSTATE_DISABLED,
        UA_PUBSUBSTATE_PAUSED, UA_PUBSUBSTATE_ERROR};
    static const UA_PubSubState connectionStates[4] = {
        UA_PUBSUBSTATE_ERROR, UA_PUBSUBSTATE_ERROR,
        UA_PUBSUBSTATE_DISABLED, UA_PUBSUBSTATE_DISABLED};
    ck_assert_uint_eq(wg->head.state, groupStates[_i]);
    ck_assert_uint_eq(connection->head.state, connectionStates[_i]);
} END_TEST

static void
disableConnectionDuringSecondRead(UA_Server *s, const UA_NodeId *sessionId, void *sessionContext,
                                  const UA_NodeId *nodeId, void *nodeContext,
                                  const UA_NumericRange *range, const UA_DataValue *value) {
    if(readsBeforeCancel && --readsBeforeCancel == 0)
        disableConnectionDuringSend();
}

/* The first writer cannot encode its value as RawData. If a callback pauses the
 * writer before the failure is reported, it resumes with its connection. */
START_TEST(PauseAfterFailedSample) {
    UA_WriterGroup *wg = createPublisher(2, 0);
    UA_DataSetWriter *writer = LIST_FIRST(&wg->writers);
    UA_FieldMetaData *field = &writer->connectedDataSet->dataSetMetaData.fields[0];
    field->builtInType = 0;
    field->dataType = UA_NODEID_NUMERIC(1, 999999);
    writer->config.dataSetFieldContentMask = UA_DATASETFIELDCONTENTMASK_RAWDATA;
    wg->linkedConnection->head.state = UA_PUBSUBSTATE_OPERATIONAL;
    sendingConnection = wg->linkedConnection->head.identifier;
    readsBeforeCancel = _i == 0 ? 0 : 2;
    UA_ValueSourceNotifications n = {disableConnectionDuringSecondRead, NULL};
    ck_assert_uint_eq(UA_Server_setVariableNode_internalValueSource(server, targetId, NULL, &n),
                      UA_STATUSCODE_GOOD);
    PublishCapture c = capturePublishes(wg, 1);
    ck_assert_uint_eq(readsBeforeCancel, 0);
    ck_assert_uint_eq(c.count, _i == 0 ? 1 : 0);
    ck_assert_uint_eq(writer->head.state, _i == 0 ? UA_PUBSUBSTATE_ERROR : UA_PUBSUBSTATE_PAUSED);
    clearCapture(&c);
} END_TEST

static UA_DataSetWriter *guardedWriter;
static unsigned guardedReads;

static void
nestDuringRead(UA_Server *s, const UA_NodeId *sessionId, void *sessionContext,
               const UA_NodeId *nodeId, void *nodeContext,
               const UA_NumericRange *range, const UA_DataValue *value) {
    if(++guardedReads > 1)
        return;
    UA_WriterGroup *wg = guardedWriter->linkedWriterGroup;
    UA_NodeId id = wg->head.identifier;
    UA_PubSubOffsetTable nested = {0};
    ck_assert_uint_eq(UA_Server_computeWriterGroupOffsetTable(s, id, &nested),
                      UA_STATUSCODE_GOOD);
    ck_assert_uint_gt(nested.offsetsSize, 0);
    UA_PubSubOffsetTable_clear(&nested);
    ck_assert_uint_eq(guardedReads, 2);
    if(wg->linkedConnection->sendChannel != 0)
        ck_assert_uint_eq(UA_Server_triggerWriterGroupPublish(s, id), UA_STATUSCODE_BADINVALIDSTATE);
}

/* Computing the offsets in a callback does not disturb the publication or the
 * computation of the offsets that it interrupts. */
START_TEST(NestedOffsets) {
    UA_WriterGroup *wg = createPublisher(1, 0);
    guardedWriter = LIST_FIRST(&wg->writers);
    guardedReads = 0;
    UA_PubSubConnection *connection = wg->linkedConnection;
    connection->head.state = UA_PUBSUBSTATE_OPERATIONAL;
    if(_i == 2)
        wg->head.state = guardedWriter->head.state = UA_PUBSUBSTATE_DISABLED;
    UA_ValueSourceNotifications n = {nestDuringRead, NULL};
    ck_assert_uint_eq(UA_Server_setVariableNode_internalValueSource(server, targetId, NULL, &n),
                      UA_STATUSCODE_GOOD);
    if(_i == 0) {
        PublishCapture c = capturePublishes(wg, 1);
        ck_assert_uint_eq(c.count, 1);
        ck_assert_uint_eq(guardedWriter->nextSequenceNumber, 1);
        clearCapture(&c);
    } else {
        UA_PubSubOffsetTable ot;
        ck_assert_uint_eq(UA_Server_computeWriterGroupOffsetTable(server, wg->head.identifier,
                                                                  &ot), UA_STATUSCODE_GOOD);
        ck_assert_uint_gt(ot.offsetsSize, 0);
        UA_PubSubOffsetTable_clear(&ot);
        ck_assert_uint_eq(guardedWriter->connectedDataSet->configurationFreezeCounter, 0);
    }
    ck_assert_uint_eq(guardedReads, 2);
    ck_assert_uint_eq(connection->head.state, UA_PUBSUBSTATE_OPERATIONAL);
    ck_assert_uint_eq(connection->readerGroupsSize, 1);
    ck_assert_ptr_eq(LIST_FIRST(&connection->readerGroups), readerGroup);
    ck_assert_uint_eq(readerGroup->head.state, UA_PUBSUBSTATE_OPERATIONAL);
    ck_assert_uint_eq(reader->head.state, UA_PUBSUBSTATE_OPERATIONAL);
    ck_assert_uint_eq(wg->head.state, _i == 2 ? UA_PUBSUBSTATE_DISABLED :
                                              UA_PUBSUBSTATE_OPERATIONAL);
} END_TEST

static RemovalKind sampleRemoval;

static void
removeDuringRead(UA_Server *s, const UA_NodeId *sessionId, void *sessionContext,
                 const UA_NodeId *nodeId, void *nodeContext,
                 const UA_NumericRange *range, const UA_DataValue *value) {
    if(guardedReads++)
        return;
    UA_WriterGroup *wg = guardedWriter->linkedWriterGroup;
    UA_StatusCode res;
    if(sampleRemoval == REMOVE_WRITERS) {
        UA_NodeId pds = guardedWriter->connectedDataSet->head.identifier;
        ck_assert_uint_eq(UA_Server_disableWriterGroup(s, wg->head.identifier),
                          UA_STATUSCODE_GOOD);
        UA_DataSetWriter *dsw;
        LIST_FOREACH(dsw, &wg->writers, listEntry)
            ck_assert_uint_eq(UA_Server_disableDataSetWriter(s, dsw->head.identifier),
                              UA_STATUSCODE_GOOD);
        /* Also removes the writers */
        res = UA_Server_removePublishedDataSet(s, pds);
        ck_assert_ptr_null(UA_PublishedDataSet_find(getPSM(s), pds));
    } else if(sampleRemoval == REMOVE_GROUP) {
        res = UA_Server_removeWriterGroup(s, wg->head.identifier);
    } else {
        res = UA_Server_removePubSubConnection(s, wg->linkedConnection->head.identifier);
    }
    ck_assert_uint_eq(res, UA_STATUSCODE_GOOD);
}

/* Publishing ends without touching freed memory. Nothing is sent. */
START_TEST(RemoveDuringSampling) {
    UA_WriterGroup *wg = createPublisher(3, 0);
    wg->config.maxEncapsulatedDataSetMessageCount = 3;
    UA_PubSubManager *psm = getPSM(server);
    guardedWriter = LIST_NEXT(LIST_FIRST(&wg->writers), listEntry);
    UA_NodeId id = guardedWriter->head.identifier;
    guardedReads = 0;
    sampleRemoval = (RemovalKind)(REMOVE_WRITERS + _i / 2);
    UA_ValueSourceNotifications n = {removeDuringRead, NULL};
    ck_assert_uint_eq(UA_Server_setVariableNode_internalValueSource(server, targetId, NULL, &n),
                      UA_STATUSCODE_GOOD);
    if(_i % 2 == 0) {
        PublishCapture c = capturePublishes(wg, 1);
        ck_assert_uint_eq(c.count, 0);
        clearCapture(&c);
    } else {
        UA_PubSubOffsetTable ot;
        ck_assert_uint_eq(UA_Server_computeWriterGroupOffsetTable(server, wg->head.identifier, &ot),
                          sampleRemoval == REMOVE_WRITERS ?
                          UA_STATUSCODE_BADINVALIDSTATE : UA_STATUSCODE_BADNOTFOUND);
        ck_assert_uint_eq(ot.offsetsSize, 0);
    }
    ck_assert_uint_ge(guardedReads, 1);
    ck_assert_ptr_null(UA_DataSetWriter_find(psm, id));
    ck_assert_ptr_nonnull(psm->deleteList);
} END_TEST

static UA_DataSetWriter *reorderedWriter;
static unsigned layoutReads;

static void
tryLayoutUpdate(UA_Server *s, const UA_NodeId *sessionId, void *sessionContext,
                const UA_NodeId *nodeId, void *nodeContext,
                const UA_NumericRange *range, const UA_DataValue *value) {
    if(++layoutReads > 1)
        return;
    if(reorderedWriter) {
        UA_WriterGroup *wg = reorderedWriter->linkedWriterGroup;
        UA_DataSetWriterConfig next = reorderedWriter->config;
        next.dataSetWriterId = 25;
        ck_assert_uint_eq(UA_Server_updateDataSetWriterConfig(s, reorderedWriter->head.identifier,
                                                             &next), UA_STATUSCODE_GOOD);
        UA_WriterGroupConfig group;
        ck_assert_uint_eq(UA_Server_getWriterGroupConfig(s, wg->head.identifier, &group),
                          UA_STATUSCODE_GOOD);
        ck_assert_uint_eq(UA_Server_updateWriterGroupConfig(s, wg->head.identifier, &group),
                          UA_STATUSCODE_GOOD);
        UA_WriterGroupConfig_clear(&group);
        next = reorderedWriter->config;
        next.dataSetWriterId = 26;
        ck_assert_uint_eq(UA_Server_addDataSetWriter(s, wg->head.identifier,
            reorderedWriter->connectedDataSet->head.identifier, &next, NULL),
            UA_STATUSCODE_GOOD);
        return;
    }

    UA_NodeId id = reader->head.identifier;
    UA_PubSubOffsetTable nested = {0};
    ck_assert_uint_eq(UA_Server_computeDataSetReaderOffsetTable(s, id, &nested),
                      UA_STATUSCODE_GOOD);
    UA_PubSubOffsetTable_clear(&nested);
    ck_assert_uint_eq(UA_Server_updateDataSetReaderConfig(s, id, &reader->config),
                      UA_STATUSCODE_GOOD);
}

/* Both APIs can read application variables before startup. A configuration
 * change in the callback never leads to a table for a mix of two layouts. */
START_TEST(OffsetConfigurationSnapshot) {
    layoutReads = 0;
    reorderedWriter = NULL;
    UA_WriterGroup *wg = NULL;
    if(_i == 0) {
        wg = createPublisher(2, 0);
        wg->config.maxEncapsulatedDataSetMessageCount = 3;
        reorderedWriter = LIST_FIRST(&wg->writers);
        wg->head.state = UA_PUBSUBSTATE_DISABLED;
        reorderedWriter->head.state = UA_PUBSUBSTATE_DISABLED;
        LIST_NEXT(reorderedWriter, listEntry)->head.state = UA_PUBSUBSTATE_DISABLED;
    } else {
        UA_UadpDataSetReaderMessageDataType rm = {0};
        ck_assert_uint_eq(UA_ExtensionObject_setValueCopy(&reader->config.messageSettings, &rm,
            &UA_TYPES[UA_TYPES_UADPDATASETREADERMESSAGEDATATYPE]), UA_STATUSCODE_GOOD);
        reader->config.dataSetMetaData.fields[0].valueRank = UA_VALUERANK_ANY;
        reader->head.state = readerGroup->head.state = UA_PUBSUBSTATE_DISABLED;
    }

    UA_ValueSourceNotifications n = {tryLayoutUpdate, NULL};
    ck_assert_uint_eq(UA_Server_setVariableNode_internalValueSource(server, targetId, NULL, &n),
                      UA_STATUSCODE_GOOD);
    UA_PubSubOffsetTable ot = {0};
    if(wg) {
        ck_assert_uint_eq(UA_Server_computeWriterGroupOffsetTable(server, wg->head.identifier, &ot),
                          UA_STATUSCODE_BADINVALIDSTATE);
        ck_assert_uint_eq(layoutReads, 1);
        ck_assert_uint_eq(ot.offsetsSize, 0);
        ck_assert_uint_eq(UA_Server_computeWriterGroupOffsetTable(server, wg->head.identifier, &ot),
                          UA_STATUSCODE_GOOD);
        ck_assert_uint_eq(layoutReads, 4);
        UA_NetworkMessage nm = {0};
        ck_assert_uint_eq(UA_NetworkMessage_decodeBinary(&ot.networkMessage, &nm, NULL, NULL),
                          UA_STATUSCODE_GOOD);
        ck_assert_uint_eq(nm.messageCount, 3);
        ck_assert_uint_eq(nm.dataSetWriterIds[0], 18);
        ck_assert_uint_eq(nm.dataSetWriterIds[1], 25);
        ck_assert_uint_eq(nm.dataSetWriterIds[2], 26);
        UA_NetworkMessage_clear(&nm);
    } else {
        /* Not affected by the update of the reader */
        ck_assert_uint_eq(UA_Server_computeDataSetReaderOffsetTable(server, reader->head.identifier,
                                                                   &ot), UA_STATUSCODE_GOOD);
        ck_assert_uint_eq(layoutReads, 2);
        ck_assert_uint_gt(ot.offsetsSize, 0);
        UA_PubSubOffsetTable_clear(&ot);
        ck_assert_uint_eq(UA_Server_computeDataSetReaderOffsetTable(server, reader->head.identifier,
                                                                   &ot), UA_STATUSCODE_GOOD);
        ck_assert_uint_gt(ot.offsetsSize, 0);
        ck_assert_uint_eq(UA_Server_removeDataSetReader(server, reader->head.identifier),
                          UA_STATUSCODE_GOOD);
    }
    UA_PubSubOffsetTable_clear(&ot);
} END_TEST

static UA_NodeId siblingId;
static UA_WriterGroup *independent;
static unsigned sampleCalls;

static void
sampleSibling(UA_Server *s, const UA_NodeId *sessionId, void *sessionContext,
              const UA_NodeId *nodeId, void *nodeContext,
              const UA_NumericRange *range, const UA_DataValue *value) {
    ck_assert_uint_eq(++sampleCalls, 1);
    UA_WriterGroupConfig config = {0};
    ck_assert_uint_eq(UA_Server_getWriterGroupConfig(s, siblingId, &config), UA_STATUSCODE_GOOD);
    config.publishingInterval = 200;
    ck_assert_uint_eq(UA_Server_updateWriterGroupConfig(s, siblingId, &config),
                      UA_STATUSCODE_GOOD);
    UA_WriterGroupConfig_clear(&config);
#ifdef UA_ENABLE_PUBSUB_INFORMATIONMODEL
    /* The interval property has a separate write path from updateConfig. */
    UA_QualifiedName name = UA_QUALIFIEDNAME(0, "PublishingInterval");
    UA_BrowsePathResult path = UA_Server_browseSimplifiedBrowsePath(s, siblingId, 1, &name);
    ck_assert_uint_eq(path.targetsSize, 1);
    UA_Duration interval = 300;
    UA_Variant valueToWrite;
    UA_Variant_setScalar(&valueToWrite, &interval, &UA_TYPES[UA_TYPES_DURATION]);
    ck_assert_uint_eq(UA_Server_writeValue(s, path.targets[0].targetId.nodeId, valueToWrite),
                      UA_STATUSCODE_GOOD);
    UA_BrowsePathResult_clear(&path);
#ifdef UA_GENERATED_NAMESPACE_ZERO_FULL
    UA_QualifiedName names[2] = {UA_QUALIFIEDNAME(0, "MessageSettings"),
                                 UA_QUALIFIEDNAME(0, "NetworkMessageContentMask")};
    path = UA_Server_browseSimplifiedBrowsePath(s, siblingId, 2, names);
    ck_assert_uint_eq(path.targetsSize, 1);
    UA_UInt32 mask = UA_UADPNETWORKMESSAGECONTENTMASK_PUBLISHERID;
    UA_Variant_setScalar(&valueToWrite, &mask, &UA_TYPES[UA_TYPES_UINT32]);
    ck_assert_uint_eq(UA_Server_writeValue(s, path.targets[0].targetId.nodeId, valueToWrite),
                      UA_STATUSCODE_GOOD);
    UA_BrowsePathResult_clear(&path);
#endif
#endif

    /* The group of another connection has its own packets */
    PublishCapture nested = capturePublishes(independent, 1);
    ck_assert_uint_eq(nested.count, 1);
    clearCapture(&nested);
}

/* Enter the application through a writer source read or a reader target read. */
START_TEST(ConnectionSampling) {
    UA_WriterGroup *wg = createPublisher(1, 0);
    UA_PubSubConnection *c = wg->linkedConnection;
    UA_WriterGroupConfig group = {0};
    group.name = UA_STRING("Sibling");
    group.publishingInterval = 100;
    group.writerGroupId = 2;
    ck_assert_uint_eq(UA_Server_addWriterGroup(server, c->head.identifier, &group, &siblingId),
                      UA_STATUSCODE_GOOD);

    UA_NodeId other, id;
    UA_PubSubConnectionConfig cc = c->config;
    cc.name = UA_STRING("Other connection");
    ck_assert_uint_eq(UA_Server_addPubSubConnection(server, &cc, &other), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(UA_Server_addWriterGroup(server, other, &group, &id), UA_STATUSCODE_GOOD);
    UA_DataSetWriterConfig heartbeat = {0};
    heartbeat.name = UA_STRING("Heartbeat");
    heartbeat.keyFrameCount = 1;
    heartbeat.dataSetWriterId = 42;
    ck_assert_uint_eq(UA_Server_addDataSetWriter(server, id, UA_NODEID_NULL, &heartbeat, NULL),
                      UA_STATUSCODE_GOOD);
    independent = UA_WriterGroup_find(getPSM(server), id);
    independent->head.state = UA_PUBSUBSTATE_OPERATIONAL;
    LIST_FIRST(&independent->writers)->head.state = UA_PUBSUBSTATE_OPERATIONAL;

    sampleCalls = 0;
    UA_ValueSourceNotifications n = {sampleSibling, NULL};
    ck_assert_uint_eq(UA_Server_setVariableNode_internalValueSource(server, targetId, NULL, &n),
                      UA_STATUSCODE_GOOD);
    if(_i == 0) {
        PublishCapture outer = capturePublishes(wg, 1);
        ck_assert_uint_eq(outer.count, 1);
        clearCapture(&outer);
    } else {
        UA_UadpDataSetReaderMessageDataType rm = {0};
        ck_assert_uint_eq(UA_ExtensionObject_setValueCopy(&reader->config.messageSettings, &rm,
            &UA_TYPES[UA_TYPES_UADPDATASETREADERMESSAGEDATATYPE]), UA_STATUSCODE_GOOD);
        reader->config.dataSetMetaData.fields[0].valueRank = UA_VALUERANK_ANY;
        /* The changed WriterGroup does not matter for the reader */
        UA_PubSubOffsetTable ot = {0};
        ck_assert_uint_eq(UA_Server_computeDataSetReaderOffsetTable(server, reader->head.identifier,
                                                                   &ot), UA_STATUSCODE_GOOD);
        ck_assert_uint_gt(ot.offsetsSize, 0);
        UA_PubSubOffsetTable_clear(&ot);
    }
    ck_assert_uint_eq(sampleCalls, 1);
    ck_assert_uint_eq(UA_Server_updateWriterGroupConfig(server, siblingId, &group),
                      UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(UA_Server_removeWriterGroup(server, siblingId), UA_STATUSCODE_GOOD);
} END_TEST

START_TEST(EnableAllWriterPropagation) {
    UA_WriterGroup *wg = createPublisher(2, 0);
    UA_DataSetWriter *first = LIST_FIRST(&wg->writers);
    UA_DataSetWriter *second = LIST_NEXT(first, listEntry);
    wg->head.state = first->head.state = second->head.state = UA_PUBSUBSTATE_DISABLED;
    WaitingChild child = {&wg->head, 0};
    wg->config.customStateMachine = acceptState;
    first->config.customStateMachine = failOnResume;
    first->config.context = &child;
    ck_assert_uint_eq(UA_Server_enableAllPubSubComponents(server),
                      UA_STATUSCODE_BADRESOURCEUNAVAILABLE);
    ck_assert_uint_eq(wg->head.state, UA_PUBSUBSTATE_OPERATIONAL);
    ck_assert_uint_eq(first->head.state, UA_PUBSUBSTATE_ERROR);
    ck_assert_uint_eq(second->head.state, UA_PUBSUBSTATE_OPERATIONAL);
    ck_assert_uint_eq(child.calls, 2);
    first->config.customStateMachine = NULL;
    first->config.context = NULL;
} END_TEST

int main(void) {
    Suite *suite = suite_create("PubSub writer runtime");
    TCase *tc = tcase_create("Writer");
    tcase_add_checked_fixture(tc, setup, teardown);
    tcase_add_test(tc, RemoveSampledField);
    tcase_add_test(tc, EnableAllWriterPropagation);
    tcase_add_loop_test(tc, ConnectionSampling, 0, 2);
    tcase_add_loop_test(tc, OffsetConfigurationSnapshot, 0, 2);
    tcase_add_loop_test(tc, PromotedKeyFrameSample, 0, 2);
    tcase_add_loop_test(tc, PromotedDeltaSample, 0, 3);
    tcase_add_loop_test(tc, StableWriterTraversal, 0, 2);
    tcase_add_loop_test(tc, UpdateWriterOrder, 0, 3);
    tcase_add_loop_test(tc, OffsetPacketLayout, 0, 5);
    tcase_add_loop_test(tc, MixedWriterOrder, 0, 2);
    tcase_add_loop_test(tc, CompactCancelledBatch, 0, 2);
    tcase_add_loop_test(tc, CancelPendingWriter, 0, 7);
    tcase_add_loop_test(tc, CancelledOffset, 0, 3);
    tcase_add_loop_test(tc, NestedPublication, 0, 3);
    tcase_add_loop_test(tc, CancelDeltaDuringRead, 0, 2);
    tcase_add_loop_test(tc, NestedOffsets, 0, 3);
    tcase_add_loop_test(tc, RemoveDuringSampling, 0, 6);
#ifdef UA_ENABLE_JSON_ENCODING
    tcase_add_loop_test(tc, RejectedPacketRecovery, 0, 2);
#else
    tcase_add_test(tc, RejectedPacketRecovery);
#endif
    tcase_add_loop_test(tc, DisableDuringFailedSend, 0, 4);
    tcase_add_loop_test(tc, PauseAfterFailedSample, 0, 2);
    tcase_add_test(tc, WriterRestartAfterStackFailure);
    tcase_add_test(tc, RawDataFallbackAfterFieldRemoval);
    tcase_add_loop_test(tc, DeltaHistoryLifetime, 0, 3);
    tcase_add_loop_test(tc, DeltaFrameSizeBoundary, 0, 2);
    tcase_add_loop_test(tc, UnassignedWriterSizes, 0, 2);
    tcase_add_loop_test(tc, WriterSequenceRollover, 0, 4);
    tcase_add_loop_test(tc, PublishBaseTimeControlsSchedule, 0, 4);
    tcase_add_test(tc, NetworkMessageNumbersRestartEachCycle);
    tcase_add_loop_test(tc, ConfiguredSizeReachesRuntimeEncoder, 0, 2);
    tcase_add_loop_test(tc, FixedPlacement, 0, 16);
    tcase_add_test(tc, FixedPlacementGrowingValue);
    tcase_add_test(tc, PartlyFixedPlacement);
    tcase_add_loop_test(tc, RemoveFailedWriter, 0, 5);
    tcase_add_loop_test(tc, RemoveInStateCallback, 0, 3 * 2 * REMOVE_KINDS);
    tcase_add_test(tc, RemoveInStateMachine);
    tcase_add_test(tc, FixedNumberWithPromotedFields);
    tcase_add_loop_test(tc, FixedPlacementOffsetTable, 0, 4);
    tcase_add_loop_test(tc, ConfiguredSizePadsEmptyMessages, 0, 6);
#ifdef UA_ENABLE_JSON_ENCODING
    tcase_add_test(tc, JsonKeyFramesNeedNoHistory);
    tcase_add_test(tc, RejectKeepAlivePayload);
    tcase_add_loop_test(tc, JsonNetworkContentMaskControlsOutput, 0, 8);
    tcase_add_loop_test(tc, JsonClassIdsControlBatching, 0, 2);
    tcase_add_loop_test(tc, UnsupportedJsonLayoutsAreRejected, 0, 5);
    tcase_add_loop_test(tc, UnsupportedJsonDataSetHeadersAreRejected, 0, 5);
#endif
    suite_add_tcase(suite, tc);
    SRunner *runner = srunner_create(suite);
    srunner_set_fork_status(runner, CK_NOFORK);
    srunner_run_all(runner, CK_NORMAL);
    int failed = srunner_ntests_failed(runner);
    srunner_free(runner);
    return failed ? EXIT_FAILURE : EXIT_SUCCESS;
}
