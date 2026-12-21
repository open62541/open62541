/* This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/. */

#include "pubsub_runtime_fixture.h"

START_TEST(FallbackQualityAndInitialDefault) {
    setMode((unsigned)_i);
    processValue(20, UA_STATUSCODE_BADNOCOMMUNICATION);
    assertTarget(_i != 0, _i == 1 ? 0 : 99, _i == 0 ? UA_STATUSCODE_BADNOCOMMUNICATION :
        (_i == 1 ? UA_STATUSCODE_UNCERTAINLASTUSABLEVALUE : UA_STATUSCODE_GOODLOCALOVERRIDE));
    processValue(30, UA_STATUSCODE_UNCERTAIN);
    assertTarget(true, 30, UA_STATUSCODE_UNCERTAIN);
    processValue(40, UA_STATUSCODE_BADNOCOMMUNICATION);
    assertTarget(_i != 0, _i == 1 ? 30 : 99, _i == 0 ? UA_STATUSCODE_BADNOCOMMUNICATION :
        (_i == 1 ? UA_STATUSCODE_UNCERTAINLASTUSABLEVALUE : UA_STATUSCODE_GOODLOCALOVERRIDE));
    processValue(50, UA_STATUSCODE_GOOD);
    assertTarget(true, 50, UA_STATUSCODE_GOOD);
} END_TEST

static unsigned readerNotifications;

static void
countReaderChanges(UA_Server *s, UA_NodeId id, UA_PubSubState state, UA_StatusCode reason) {
    ck_assert(UA_NodeId_equal(&id, &reader->head.identifier));
    readerNotifications++;
}

START_TEST(StateChangesUpdateTargetsOnce) {
    unsigned mode = (unsigned)_i % 3;
    static const UA_PubSubState states[] = {UA_PUBSUBSTATE_DISABLED, UA_PUBSUBSTATE_PAUSED,
                                         UA_PUBSUBSTATE_ERROR};
    UA_PubSubState state = states[_i / 3];
    setMode(mode);
    processValue(30, UA_STATUSCODE_GOOD);
    readerNotifications = 0;
    server->config.pubSubConfig.stateChangeCallback = countReaderChanges;
    if(state == UA_PUBSUBSTATE_PAUSED)
        readerGroup->head.state = UA_PUBSUBSTATE_PAUSED;
    lockServer(server);
    UA_StatusCode res = UA_DataSetReader_setPubSubState(getPSM(server), reader, state,
                                                       UA_STATUSCODE_GOOD);
    unlockServer(server);
    ck_assert_uint_eq(res, UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(readerNotifications, 1);
    UA_StatusCode status = mode == 1 ? UA_STATUSCODE_UNCERTAINLASTUSABLEVALUE :
        (mode == 2 ? UA_STATUSCODE_GOODLOCALOVERRIDE : (state == UA_PUBSUBSTATE_ERROR ?
        UA_STATUSCODE_BADNOCOMMUNICATION : UA_STATUSCODE_BADOUTOFSERVICE));
    assertTarget(mode != 0, mode == 1 ? 30 : 99, status);
    UA_Int32 changed = 77;
    UA_Variant v;
    UA_Variant_setScalar(&v, &changed, &UA_TYPES[UA_TYPES_INT32]);
    ck_assert_uint_eq(UA_Server_writeValue(server, targetId, v), UA_STATUSCODE_GOOD);
    lockServer(server);
    res = UA_DataSetReader_setPubSubState(getPSM(server), reader, state,
                                         UA_STATUSCODE_GOOD);
    unlockServer(server);
    ck_assert_uint_eq(res, UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(readerNotifications, 1);
    server->config.pubSubConfig.stateChangeCallback = NULL;
    assertTarget(true, 77, UA_STATUSCODE_GOOD);
} END_TEST

START_TEST(UadpReaderFiltersAreEnforced) {
    UA_UadpDataSetReaderMessageDataType settings;
    UA_UadpDataSetReaderMessageDataType_init(&settings);
    UA_Guid classId = UA_GUID("01234567-89ab-cdef-0123-456789abcdef");
    if(_i == 0) settings.groupVersion = 42;
    if(_i == 1) settings.networkMessageNumber = 2;
    if(_i == 2) settings.dataSetClassId = classId;
    ck_assert_uint_eq(UA_ExtensionObject_setValueCopy(&reader->config.messageSettings,
        &settings, &UA_TYPES[UA_TYPES_UADPDATASETREADERMESSAGEDATATYPE]), UA_STATUSCODE_GOOD);
    UA_NetworkMessage nm;
    memset(&nm, 0, sizeof(nm));
    nm.groupHeaderEnabled = true;
    nm.groupHeader.groupVersionEnabled = true;
    nm.groupHeader.groupVersion = 42;
    nm.groupHeader.networkMessageNumberEnabled = true;
    nm.groupHeader.networkMessageNumber = 2;
    nm.dataSetClassIdEnabled = true;
    nm.dataSetClassId = classId;
    nm.payloadHeaderEnabled = true;
    nm.messageCount = 1;
    nm.dataSetWriterIds[0] = 17;
    UA_Int32 value = 31;
    UA_DataValue field;
    UA_DataValue_init(&field);
    UA_Variant_setScalar(&field.value, &value, &UA_TYPES[UA_TYPES_INT32]);
    field.hasValue = true;
    UA_DataSetMessage dsm;
    memset(&dsm, 0, sizeof(dsm));
    dsm.header.dataSetMessageValid = true;
    dsm.fieldCount = 1;
    dsm.data.keyFrameFields = &field;
    nm.payload.dataSetMessages = &dsm;
    lockServer(server);
    UA_Boolean processed = UA_ReaderGroup_process(getPSM(server), readerGroup, &nm);
    unlockServer(server);
    ck_assert(processed);
    assertTarget(true, 31, UA_STATUSCODE_GOOD);
    value = 88;
    if(_i == 0) nm.groupHeader.groupVersion++;
    if(_i == 1) nm.groupHeader.networkMessageNumber++;
    if(_i == 2) nm.dataSetClassId.data1++;
    lockServer(server);
    processed = UA_ReaderGroup_process(getPSM(server), readerGroup, &nm);
    unlockServer(server);
    ck_assert(!processed);
    assertTarget(true, 31, UA_STATUSCODE_GOOD);
    if(_i == 0) nm.groupHeader.groupVersionEnabled = false;
    if(_i == 1) nm.groupHeader.networkMessageNumberEnabled = false;
    if(_i == 2) nm.dataSetClassIdEnabled = false;
    ck_assert_uint_eq(UA_DataSetReader_checkIdentifier(getPSM(server), reader, &nm),
                      UA_STATUSCODE_BADNOTFOUND);
    /* Null settings disable the filters. */
    UA_UadpDataSetReaderMessageDataType *stored =
        (UA_UadpDataSetReaderMessageDataType*)reader->config.messageSettings.content.decoded.data;
    stored->groupVersion = 0;
    stored->networkMessageNumber = 0;
    stored->dataSetClassId = UA_GUID_NULL;
    ck_assert_uint_eq(UA_DataSetReader_checkIdentifier(getPSM(server), reader, &nm),
                      UA_STATUSCODE_GOOD);
} END_TEST

START_TEST(SequenceOrderingAndRollover) {
    UA_Boolean network = _i == 0;
    if(_i == 2)
        readerGroup->config.encodingMimeType = UA_PUBSUB_ENCODING_JSON;
    UA_UInt32 max = _i == 2 ? UA_UINT32_MAX : UA_UINT16_MAX;
    ck_assert(processSequence(max - 1, 10, network, 17, 1, false));
    ck_assert(!processSequence(max - 1, 99, network, 17, 1, false));
    ck_assert(!processSequence(max - 2, 99, network, 17, 1, false));
    assertTarget(true, 10, UA_STATUSCODE_GOOD);
    ck_assert(processSequence(max, 20, network, 17, 1, false));
    ck_assert(processSequence(0, 30, network, 17, 1, false));
    ck_assert(!processSequence(max, 99, network, 17, 1, false));
    ck_assert(!processSequence((max >> 2) + 2, 99, network, 17, 1, false));
    assertTarget(true, 30, UA_STATUSCODE_GOOD);
    ck_assert(processSequence(1, 40, network, 17, 1, false));
    assertTarget(true, 40, UA_STATUSCODE_GOOD);
} END_TEST

START_TEST(SequenceHistoriesArePerStream) {
    reader->config.dataSetWriterId = 0;
    ck_assert(processSequence(100, 10, false, 17, 1, false));
    ck_assert(processSequence(0, 20, false, 18, 1, false));
    ck_assert(processSequence(0, 30, false, 17, 2, false));
    ck_assert(!processSequence(99, 99, false, 17, 1, false));
    ck_assert(!processSequence(0, 99, false, 18, 1, false));
    assertTarget(true, 30, UA_STATUSCODE_GOOD);
    ck_assert(processSequence(101, 40, false, 17, 1, false));
    assertTarget(true, 40, UA_STATUSCODE_GOOD);
} END_TEST

static UA_DateTime sequenceTime;
static UA_DateTime sequenceNow(UA_EventLoop *el) { return sequenceTime; }

START_TEST(SequenceHistoryExpiresAfterTwoTimeouts) {
    UA_EventLoop *el = UA_Server_getConfig(server)->eventLoop;
    UA_DateTime (*originalNow)(UA_EventLoop*) = el->dateTime_nowMonotonic;
    el->dateTime_nowMonotonic = sequenceNow;
    sequenceTime = UA_DATETIME_SEC;
    reader->config.messageReceiveTimeout = 100;
    UA_Boolean first = processSequence(100, 10, false, 17, 1, false);
    sequenceTime += 150 * UA_DATETIME_MSEC;
    UA_Boolean premature = processSequence(0, 20, false, 17, 1, false);
    sequenceTime += 201 * UA_DATETIME_MSEC;
    UA_Boolean recovered = processSequence(0, 30, false, 17, 1, false);
    el->dateTime_nowMonotonic = originalNow;
    ck_assert(first);
    ck_assert(!premature);
    ck_assert(recovered);
    assertTarget(true, 30, UA_STATUSCODE_GOOD);
} END_TEST

START_TEST(DeltaGapRequiresNewKeyFrame) {
    reader->config.keyFrameCount = 10;
    ck_assert(processSequence(1, 10, false, 17, 1, false));
    ck_assert(processSequence(2, 20, false, 17, 1, true));
    assertTarget(true, 20, UA_STATUSCODE_GOOD);
    processSequence(4, 40, false, 17, 1, true);
    assertTarget(true, 20, UA_STATUSCODE_GOOD);
    processSequence(5, 50, false, 17, 1, true);
    assertTarget(true, 20, UA_STATUSCODE_GOOD);
    ck_assert(processSequence(6, 60, false, 17, 1, false));
    ck_assert(processSequence(7, 70, false, 17, 1, true));
    assertTarget(true, 70, UA_STATUSCODE_GOOD);
} END_TEST

START_TEST(FixedReaderOffsetRequiresCustomStateMachine) {
    readerGroup->head.state = UA_PUBSUBSTATE_DISABLED;
    UA_UadpDataSetReaderMessageDataType rm;
    UA_UadpDataSetReaderMessageDataType_init(&rm);
    rm.dataSetOffset = 40;
    UA_DataSetReaderConfig rc;
    memset(&rc, 0, sizeof(rc));
    rc.name = UA_STRING("fixed reader");
    UA_ExtensionObject_setValue(&rc.messageSettings, &rm,
                               &UA_TYPES[UA_TYPES_UADPDATASETREADERMESSAGEDATATYPE]);
    /* Store fixed offsets before a custom state machine is attached. */
    UA_NodeId readerId;
    ck_assert_uint_eq(UA_Server_addDataSetReader(server, readerGroup->head.identifier,
                                                &rc, &readerId), UA_STATUSCODE_GOOD);
    UA_PubSubManager *psm = getPSM(server);
    UA_DataSetReader *reader = UA_DataSetReader_find(psm, readerId);
    readerGroup->head.state = UA_PUBSUBSTATE_OPERATIONAL;
    lockServer(server);
    UA_StatusCode res = UA_DataSetReader_setPubSubState(psm, reader,
        UA_PUBSUBSTATE_PREOPERATIONAL, UA_STATUSCODE_GOOD);
    unlockServer(server);
    ck_assert_uint_eq(res, UA_STATUSCODE_BADNOTSUPPORTED);
    ck_assert_uint_eq(reader->head.state, UA_PUBSUBSTATE_ERROR);
    readerGroup->config.customStateMachine = acceptState;
    lockServer(server);
    res = UA_DataSetReader_setPubSubState(psm, reader,
        UA_PUBSUBSTATE_PREOPERATIONAL, UA_STATUSCODE_GOOD);
    unlockServer(server);
    ck_assert_uint_eq(res, UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(reader->head.state, UA_PUBSUBSTATE_OPERATIONAL);
} END_TEST

int main(void) {
    Suite *suite = suite_create("PubSub reader runtime");
    TCase *tc = tcase_create("Reader");
    tcase_add_checked_fixture(tc, setup, teardown);
    tcase_add_loop_test(tc, FallbackQualityAndInitialDefault, 0, 3);
    tcase_add_loop_test(tc, StateChangesUpdateTargetsOnce, 0, 9);
    tcase_add_loop_test(tc, UadpReaderFiltersAreEnforced, 0, 3);
    tcase_add_loop_test(tc, SequenceOrderingAndRollover, 0, 3);
    tcase_add_test(tc, SequenceHistoriesArePerStream);
    tcase_add_test(tc, SequenceHistoryExpiresAfterTwoTimeouts);
    tcase_add_test(tc, DeltaGapRequiresNewKeyFrame);
    tcase_add_test(tc, FixedReaderOffsetRequiresCustomStateMachine);
    suite_add_tcase(suite, tc);
    SRunner *runner = srunner_create(suite);
    srunner_set_fork_status(runner, CK_NOFORK);
    srunner_run_all(runner, CK_NORMAL);
    int failed = srunner_ntests_failed(runner);
    srunner_free(runner);
    return failed ? EXIT_FAILURE : EXIT_SUCCESS;
}
