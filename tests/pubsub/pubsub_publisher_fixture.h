/* This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/. */

#ifndef PUBSUB_PUBLISHER_FIXTURE_H
#define PUBSUB_PUBLISHER_FIXTURE_H

#include "pubsub_runtime_fixture.h"

typedef struct {
    UA_ByteString messages[16];
    size_t count;
    UA_StatusCode sendResult;
} PublishCapture;

static void connectionCallback(UA_ConnectionManager *cm, uintptr_t id,
    void *app, void **context, UA_ConnectionState state,
    const UA_KeyValueMap *params, UA_ByteString msg) { }

static void (*afterFirstSend)(void);

static UA_StatusCode captureMessage(UA_ConnectionManager *cm, uintptr_t id,
    const UA_KeyValueMap *params, UA_ByteString *msg) {
    PublishCapture *capture = (PublishCapture*)TestConnectionManager_getContext(cm);
    ck_assert_uint_lt(capture->count, 16);
    UA_StatusCode res = UA_ByteString_copy(msg, &capture->messages[capture->count++]);
    cm->freeNetworkBuffer(cm, id, msg);
    if(capture->count == 1 && afterFirstSend)
        afterFirstSend();
    return res == UA_STATUSCODE_GOOD ? capture->sendResult : res;
}

static UA_WriterGroup *
createPublisherWithIds(UA_UInt16 writers, UA_UInt16 configuredSize, UA_UInt16 firstId) {
    UA_PublishedDataSetConfig pc;
    memset(&pc, 0, sizeof(pc));
    pc.name = UA_STRING("source");
    UA_NodeId pdsId, wgId;
    ck_assert_uint_eq(UA_Server_addPublishedDataSet(server, &pc, &pdsId).addResult,
                      UA_STATUSCODE_GOOD);
    UA_DataSetFieldConfig fc;
    memset(&fc, 0, sizeof(fc));
    fc.field.variable.fieldNameAlias = UA_STRING("value");
    fc.field.variable.publishParameters.publishedVariable = targetId;
    fc.field.variable.publishParameters.attributeId = UA_ATTRIBUTEID_VALUE;
    ck_assert_uint_eq(UA_Server_addDataSetField(server, pdsId, &fc, NULL).result, UA_STATUSCODE_GOOD);
    UA_UadpWriterGroupMessageDataType ms;
    UA_UadpWriterGroupMessageDataType_init(&ms);
    ms.networkMessageContentMask = UA_UADPNETWORKMESSAGECONTENTMASK_PAYLOADHEADER |
        UA_UADPNETWORKMESSAGECONTENTMASK_GROUPHEADER | UA_UADPNETWORKMESSAGECONTENTMASK_NETWORKMESSAGENUMBER;
    UA_WriterGroupConfig wc;
    memset(&wc, 0, sizeof(wc));
    wc.name = UA_STRING("publisher");
    wc.encodingMimeType = UA_PUBSUB_ENCODING_UADP;
    wc.maxEncapsulatedDataSetMessageCount = 1;
    UA_ExtensionObject_setValue(&wc.messageSettings, &ms,
                               &UA_TYPES[UA_TYPES_UADPWRITERGROUPMESSAGEDATATYPE]);
    ck_assert_uint_eq(UA_Server_addWriterGroup(server, readerGroup->linkedConnection->head.identifier,
                                              &wc, &wgId), UA_STATUSCODE_GOOD);
    UA_UadpDataSetWriterMessageDataType ds;
    UA_UadpDataSetWriterMessageDataType_init(&ds);
    ds.configuredSize = configuredSize;
    for(UA_UInt16 i = 0; i < writers; i++) {
        UA_DataSetWriterConfig dc;
        memset(&dc, 0, sizeof(dc));
        dc.name = UA_STRING("writer");
        dc.dataSetWriterId = firstId ? (UA_UInt16)(firstId + i) : 0;
        UA_ExtensionObject_setValue(&dc.messageSettings, &ds,
                                   &UA_TYPES[UA_TYPES_UADPDATASETWRITERMESSAGEDATATYPE]);
        ck_assert_uint_eq(UA_Server_addDataSetWriter(server, wgId, pdsId, &dc, NULL), UA_STATUSCODE_GOOD);
    }
    UA_WriterGroup *wg = UA_WriterGroup_find(getPSM(server), wgId);
    UA_DataSetWriter *dsw;
    LIST_FOREACH(dsw, &wg->writers, listEntry)
        dsw->head.state = UA_PUBSUBSTATE_OPERATIONAL;
    wg->head.state = UA_PUBSUBSTATE_OPERATIONAL;
    return wg;
}

static UA_WriterGroup *createPublisher(UA_UInt16 writers, UA_UInt16 configuredSize) {
    return createPublisherWithIds(writers, configuredSize, 17);
}

static PublishCapture
capturePublications(UA_WriterGroup *wg, size_t cycles, UA_Boolean timer,
                    UA_StatusCode sendResult) {
    PublishCapture capture;
    memset(&capture, 0, sizeof(capture));
    capture.sendResult = sendResult;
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
    for(size_t i = 0; i < cycles; i++) {
        if(timer)
            UA_WriterGroup_publishCallback(getPSM(server), wg);
        else
            UA_Server_triggerWriterGroupPublish(server, wg->head.identifier);
    }
    connection->cm = originalCm;
    connection->sendChannel = originalChannel;
    cm->eventSource.free(&cm->eventSource);
    return capture;
}

static PublishCapture capturePublishes(UA_WriterGroup *wg, size_t cycles) {
    return capturePublications(wg, cycles, false, UA_STATUSCODE_GOOD);
}

static void clearCapture(PublishCapture *capture) {
    for(size_t i = 0; i < capture->count; i++)
        UA_ByteString_clear(&capture->messages[i]);
}

#ifdef UA_ENABLE_JSON_ENCODING
static const UA_UInt32 jsonHeaders = UA_JSONNETWORKMESSAGECONTENTMASK_NETWORKMESSAGEHEADER |
    UA_JSONNETWORKMESSAGECONTENTMASK_DATASETMESSAGEHEADER;

static void configureJsonPublisher(UA_WriterGroup *wg, UA_UInt32 mask) {
    wg->head.state = UA_PUBSUBSTATE_DISABLED;
    UA_WriterGroupConfig wc;
    ck_assert_uint_eq(UA_Server_getWriterGroupConfig(server, wg->head.identifier, &wc),
                      UA_STATUSCODE_GOOD);
    UA_ExtensionObject_clear(&wc.messageSettings);
    UA_JsonWriterGroupMessageDataType ms;
    UA_JsonWriterGroupMessageDataType_init(&ms);
    ms.networkMessageContentMask = (UA_JsonNetworkMessageContentMask)mask;
    ck_assert_uint_eq(UA_ExtensionObject_setValueCopy(&wc.messageSettings, &ms,
        &UA_TYPES[UA_TYPES_JSONWRITERGROUPMESSAGEDATATYPE]), UA_STATUSCODE_GOOD);
    UA_DataSetWriter *dsw;
    LIST_FOREACH(dsw, &wg->writers, listEntry)
        UA_ExtensionObject_clear(&dsw->config.messageSettings);
    wc.encodingMimeType = UA_PUBSUB_ENCODING_JSON;
    wc.maxEncapsulatedDataSetMessageCount = 10;
    ck_assert_uint_eq(UA_Server_updateWriterGroupConfig(server, wg->head.identifier, &wc),
                      UA_STATUSCODE_GOOD);
    UA_WriterGroupConfig_clear(&wc);
    LIST_FOREACH(dsw, &wg->writers, listEntry) {
        UA_JsonDataSetWriterMessageDataType ds;
        UA_JsonDataSetWriterMessageDataType_init(&ds);
        ds.dataSetMessageContentMask = UA_JSONDATASETMESSAGECONTENTMASK_DATASETWRITERID |
            UA_JSONDATASETMESSAGECONTENTMASK_MESSAGETYPE;
        ck_assert_uint_eq(UA_ExtensionObject_setValueCopy(&dsw->config.messageSettings, &ds,
            &UA_TYPES[UA_TYPES_JSONDATASETWRITERMESSAGEDATATYPE]), UA_STATUSCODE_GOOD);
        dsw->head.state = UA_PUBSUBSTATE_OPERATIONAL;
    }
    wg->head.state = UA_PUBSUBSTATE_OPERATIONAL;
}
#endif

static UA_NodeId
addSecondField(UA_DataSetWriter *dsw, UA_Boolean promoted) {
    UA_NodeId source = addInteger("promoted", 42);
    UA_DataSetFieldConfig field;
    memset(&field, 0, sizeof(field));
    field.dataSetFieldType = UA_PUBSUB_DATASETFIELD_VARIABLE;
    field.field.variable.fieldNameAlias = UA_STRING("promoted");
    field.field.variable.promotedField = promoted;
    field.field.variable.publishParameters.publishedVariable = source;
    field.field.variable.publishParameters.attributeId = UA_ATTRIBUTEID_VALUE;
    ck_assert_uint_eq(UA_Server_addDataSetField(server, dsw->connectedDataSet->head.identifier,
                                               &field, NULL).result, UA_STATUSCODE_GOOD);
    return source;
}

static UA_NodeId
addPromotedField(UA_DataSetWriter *dsw) {
    return addSecondField(dsw, true);
}

static UA_UadpWriterGroupMessageDataType *
uadpSettings(UA_WriterGroup *wg) {
    return (UA_UadpWriterGroupMessageDataType*)wg->config.messageSettings.content.decoded.data;
}

static void
setWriterPlacement(UA_DataSetWriter *dsw, UA_UInt16 number, size_t offset) {
    UA_UadpDataSetWriterMessageDataType *settings = (UA_UadpDataSetWriterMessageDataType*)
        dsw->config.messageSettings.content.decoded.data;
    settings->networkMessageNumber = number;
    settings->dataSetOffset = (UA_UInt16)offset;
}

static void
enablePromotedFields(UA_WriterGroup *wg) {
    UA_UadpWriterGroupMessageDataType *settings = uadpSettings(wg);
    settings->networkMessageContentMask |= UA_UADPNETWORKMESSAGECONTENTMASK_PROMOTEDFIELDS;
}

static void
promoteFirstField(UA_WriterGroup *wg) {
    enablePromotedFields(wg);
    UA_PublishedDataSet *pds = LIST_FIRST(&wg->writers)->connectedDataSet;
    TAILQ_FIRST(&pds->fields)->config.field.variable.promotedField = true;
    pds->promotedFieldsCount = 1;
}

#endif /* PUBSUB_PUBLISHER_FIXTURE_H */
