/* This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/.
 *
 * Copyright (c) 2024 open62541 contributors.
 * Copyright 2026 (c) o6 Automation GmbH (Author: Andreas Ebner)
 *
 * Unit tests that exercise code paths in the PubSub state machines that are
 * not covered by the existing test suite. The targeted branches are the ones
 * reported as missing by gcov after running the full pubsub test set.
 *
 * In particular this covers:
 *   - The "server is not started" branch in UA_WriterGroup_setPubSubState
 *     and UA_ReaderGroup_setPubSubState (the component ends up in the
 *     PAUSED state with a warning).
 *   - The pubSubConfig.beforeStateChangeCallback invocation path.
 *   - The "component marked for deletion" branch where enabling a group
 *     that has its deleteFlag set must fail with BADINTERNALERROR.
 *   - The pubSubConfig.componentLifecycleCallback early-exit path for
 *     addPubSubConnection (callback that refuses the new component).
 *   - The pubSubConfig.componentLifecycleCallback early-exit path for
 *     addReaderGroup/addWriterGroup.
 *   - Some null-argument and unknown-connection paths in the public
 *     addReaderGroup / addWriterGroup wrappers.
 *   - A deferred connection delete asks the componentLifecycleCallback once.
 */

#include <open62541/server.h>
#include <open62541/server_config_default.h>
#include <open62541/server_pubsub.h>

#include "ua_pubsub_internal.h"
#include "ua_server_internal.h"

#include "test_helpers.h"
#include "testing_clock.h"
#include "testing_networklayers.h"

#include <check.h>
#include <stdlib.h>
#include <string.h>

static UA_Server *server = NULL;
static UA_NodeId connectionIdent;
static UA_NodeId writerGroupIdent;
static UA_NodeId readerGroupIdent;
static UA_UInt32 valueStore;

/* Counter used to assert the beforeStateChangeCallback fires. */
static size_t beforeStateChangeCallbackCount = 0;
static UA_PubSubState beforeStateChangeCallbackLastTarget = (UA_PubSubState)0;
static UA_Boolean beforeStateChangeCallbackLastIdValid = false;
static UA_NodeId beforeStateChangeCallbackLastId;

static void
setup(void) {
    server = UA_Server_newForUnitTest();
    ck_assert(server != NULL);
    /* Note: UA_Server_run_startup is intentionally NOT called here for the
     * "server not started" tests. The tests that need a running server
     * call UA_Server_run_startup themselves. */
    beforeStateChangeCallbackCount = 0;
    beforeStateChangeCallbackLastTarget = (UA_PubSubState)0;
    beforeStateChangeCallbackLastIdValid = false;
    UA_NodeId_init(&beforeStateChangeCallbackLastId);
    valueStore = 0;
}

static void
teardown(void) {
    if(server == NULL)
        return;
    ck_assert_uint_eq(UA_Server_run_shutdown(server), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(UA_Server_delete(server), UA_STATUSCODE_GOOD);
    server = NULL;
    UA_NodeId_init(&connectionIdent);
    UA_NodeId_init(&writerGroupIdent);
    UA_NodeId_init(&readerGroupIdent);
    if(beforeStateChangeCallbackLastIdValid) {
        UA_NodeId_clear(&beforeStateChangeCallbackLastId);
        beforeStateChangeCallbackLastIdValid = false;
    }
}

static void
addMinimalPubSubConnection(void) {
    UA_PubSubConnectionConfig cfg;
    memset(&cfg, 0, sizeof(UA_PubSubConnectionConfig));
    cfg.name = UA_STRING("State-Machine Test Connection");
    cfg.transportProfileUri =
        UA_STRING("http://opcfoundation.org/UA-Profile/Transport/pubsub-udp-uadp");
    UA_NetworkAddressUrlDataType addressUrl =
        {UA_STRING_NULL, UA_STRING("opc.udp://224.0.0.22:4840/")};
    UA_Variant_setScalar(&cfg.address, &addressUrl,
                         &UA_TYPES[UA_TYPES_NETWORKADDRESSURLDATATYPE]);
    cfg.publisherId.idType = UA_PUBLISHERIDTYPE_UINT16;
    cfg.publisherId.id.uint16 = 2234;
    UA_StatusCode res =
        UA_Server_addPubSubConnection(server, &cfg, &connectionIdent);
    ck_assert_int_eq(res, UA_STATUSCODE_GOOD);
    ck_assert(UA_NodeId_isNull(&connectionIdent) == false);
}

static UA_WriterGroup *currentMessageSettings = NULL;

static void
addMinimalWriterGroup(void) {
    UA_WriterGroupConfig cfg;
    memset(&cfg, 0, sizeof(UA_WriterGroupConfig));
    cfg.name = UA_STRING("State-Machine Test WG");
    cfg.publishingInterval = 100.0;
    cfg.writerGroupId = 1;
    cfg.encodingMimeType = UA_PUBSUB_ENCODING_UADP;
    /* The messageSettings must be a decoded ExtensionObject with both
     * type and data set. Use a static UADP message-settings struct. */
    static UA_UadpWriterGroupMessageDataType wgms;
    UA_UadpWriterGroupMessageDataType_init(&wgms);
    currentMessageSettings = NULL; /* unused placeholder */
    UA_ExtensionObject_setValue(&cfg.messageSettings, &wgms,
                                &UA_TYPES[UA_TYPES_UADPWRITERGROUPMESSAGEDATATYPE]);
    UA_StatusCode res =
        UA_Server_addWriterGroup(server, connectionIdent, &cfg, &writerGroupIdent);
    ck_assert_int_eq(res, UA_STATUSCODE_GOOD);
}

static void
addMinimalReaderGroup(void) {
    UA_ReaderGroupConfig cfg;
    memset(&cfg, 0, sizeof(UA_ReaderGroupConfig));
    cfg.name = UA_STRING("State-Machine Test RG");
    cfg.encodingMimeType = UA_PUBSUB_ENCODING_UADP;
    UA_StatusCode res =
        UA_Server_addReaderGroup(server, connectionIdent, &cfg, &readerGroupIdent);
    ck_assert_int_eq(res, UA_STATUSCODE_GOOD);
}

/* The beforeStateChangeCallback. Stores the target it was called with and
 * counts invocations. */
static void
testBeforeStateChangeCallback(UA_Server *s, const UA_NodeId id,
                              UA_PubSubState *targetState) {
    beforeStateChangeCallbackCount++;
    beforeStateChangeCallbackLastTarget = *targetState;
    if(beforeStateChangeCallbackLastIdValid)
        UA_NodeId_clear(&beforeStateChangeCallbackLastId);
    UA_NodeId_copy(&id, &beforeStateChangeCallbackLastId);
    beforeStateChangeCallbackLastIdValid = true;
}

/* An enabled connection can be configured before the server and its
 * ConnectionManagers are started. It remains PAUSED until startup and then
 * advances automatically to OPERATIONAL. */
START_TEST(Connection_EnableBeforeStartup_PausesAndRecovers) {
    UA_PubSubConnectionConfig cfg;
    memset(&cfg, 0, sizeof(UA_PubSubConnectionConfig));
    cfg.name = UA_STRING("Pre-start Connection");
    cfg.transportProfileUri =
        UA_STRING("http://opcfoundation.org/UA-Profile/Transport/pubsub-udp-uadp");
    UA_NetworkAddressUrlDataType addressUrl =
        {UA_STRING_NULL, UA_STRING("opc.udp://224.0.0.22:4840/")};
    UA_Variant_setScalar(&cfg.address, &addressUrl,
                         &UA_TYPES[UA_TYPES_NETWORKADDRESSURLDATATYPE]);
    cfg.enabled = true;

    UA_StatusCode res =
        UA_Server_addPubSubConnection(server, &cfg, &connectionIdent);
    ck_assert_int_eq(res, UA_STATUSCODE_GOOD);

    UA_PubSubManager *psm = getPSM(server);
    UA_PubSubConnection *connection =
        UA_PubSubConnection_find(psm, connectionIdent);
    ck_assert_ptr_ne(connection, NULL);
    ck_assert_int_eq(connection->head.state, UA_PUBSUBSTATE_PAUSED);

    res = UA_Server_run_startup(server);
    ck_assert_int_eq(res, UA_STATUSCODE_GOOD);
    ck_assert_int_eq(connection->head.state, UA_PUBSUBSTATE_OPERATIONAL);
} END_TEST

/* UA_Server_enableAllPubSubComponents before startup must not start the
 * PubSubManager. Otherwise the connection opens its transport on a
 * ConnectionManager that is not started and goes to ERROR. Instead the
 * components wait in PAUSED and become operational with the server startup. */
START_TEST(Server_EnableAllBeforeStartup_PausesAndRecovers) {
    UA_PubSubConnectionConfig cfg;
    memset(&cfg, 0, sizeof(UA_PubSubConnectionConfig));
    cfg.name = UA_STRING("Pre-start EnableAll Connection");
    cfg.transportProfileUri =
        UA_STRING("http://opcfoundation.org/UA-Profile/Transport/pubsub-udp-uadp");
    UA_NetworkAddressUrlDataType addressUrl =
        {UA_STRING_NULL, UA_STRING("opc.udp://127.0.0.1:4840/")};
    UA_Variant_setScalar(&cfg.address, &addressUrl,
                         &UA_TYPES[UA_TYPES_NETWORKADDRESSURLDATATYPE]);
    cfg.publisherId.idType = UA_PUBLISHERIDTYPE_UINT16;
    cfg.publisherId.id.uint16 = 2234;
    UA_StatusCode res =
        UA_Server_addPubSubConnection(server, &cfg, &connectionIdent);
    ck_assert_int_eq(res, UA_STATUSCODE_GOOD);

    /* A WriterGroup makes the connection open a send channel */
    addMinimalWriterGroup();

    res = UA_Server_enableAllPubSubComponents(server);
    ck_assert_int_eq(res, UA_STATUSCODE_GOOD);

    UA_PubSubManager *psm = getPSM(server);
    UA_PubSubConnection *connection =
        UA_PubSubConnection_find(psm, connectionIdent);
    ck_assert_ptr_ne(connection, NULL);
    ck_assert_int_eq(connection->head.state, UA_PUBSUBSTATE_PAUSED);

    res = UA_Server_run_startup(server);
    ck_assert_int_eq(res, UA_STATUSCODE_GOOD);
    ck_assert_int_eq(connection->head.state, UA_PUBSUBSTATE_OPERATIONAL);

    UA_WriterGroup *wg = UA_WriterGroup_find(psm, writerGroupIdent);
    ck_assert_ptr_ne(wg, NULL);
    ck_assert_int_ne(wg->head.state, UA_PUBSUBSTATE_ERROR);
} END_TEST

/* A start request while the channels are closing must not report success */
START_TEST(Server_StartWhileStopping) {
    ck_assert_uint_eq(UA_Server_run_startup(server), UA_STATUSCODE_GOOD);
    addMinimalPubSubConnection();
    addMinimalWriterGroup();
    ck_assert_uint_eq(UA_Server_enableAllPubSubComponents(server), UA_STATUSCODE_GOOD);
    UA_PubSubManager *psm = getPSM(server);
    UA_Server_disableAllPubSubComponents(server);
    ck_assert_int_eq(psm->drv.state, UA_LIFECYCLESTATE_STOPPING);

    lockServer(server);
    ck_assert_uint_eq(psm->drv.start(&psm->drv), UA_STATUSCODE_BADINTERNALERROR);
    ck_assert_uint_eq(UA_PubSubManager_setEnabled(psm, true), UA_STATUSCODE_BADINTERNALERROR);
    unlockServer(server);
    ck_assert_uint_eq(UA_Server_enableAllPubSubComponents(server),
                      UA_STATUSCODE_BADINTERNALERROR);
    ck_assert_int_eq(psm->drv.state, UA_LIFECYCLESTATE_STOPPING);

    /* The start succeeds once the last channel has closed */
    for(size_t i = 0; i < 10 && psm->drv.state != UA_LIFECYCLESTATE_STOPPED; i++)
        UA_Server_run_iterate(server, false);
    ck_assert_int_eq(psm->drv.state, UA_LIFECYCLESTATE_STOPPED);
    ck_assert_uint_eq(UA_Server_enableAllPubSubComponents(server), UA_STATUSCODE_GOOD);
    ck_assert_int_eq(psm->drv.state, UA_LIFECYCLESTATE_STARTED);
} END_TEST

static size_t openAttempts;
static TestConnectionManager_CallbackOverloads savedUdp;

static UA_StatusCode
failFirstOpen(UA_ConnectionManager *cm, const UA_KeyValueMap *params, void *application,
              void *context, UA_ConnectionManager_connectionCallback callback) {
    if(++openAttempts == 1)
        return UA_STATUSCODE_BADCOMMUNICATIONERROR;
    return savedUdp.openConnection(cm, params, application, context, callback);
}

/* A transient failure must be visible to the caller. Continue with the next
 * connection, but leave the failed one for an explicit retry. */
START_TEST(Server_ResumeAfterOpenFailure) {
    if(_i != 0) {
        ck_assert_uint_eq(UA_Server_run_startup(server), UA_STATUSCODE_GOOD);
        UA_Server_disableAllPubSubComponents(server);
    }

    UA_PubSubManager *psm = getPSM(server);
    for(size_t i = 0; i < 2; i++) {
        addMinimalPubSubConnection();
        addMinimalWriterGroup();
        ck_assert_uint_eq(UA_Server_enablePubSubConnection(server, connectionIdent),
                          UA_STATUSCODE_GOOD);
    }
    UA_PubSubConnection *first = TAILQ_FIRST(&psm->connections);
    UA_PubSubConnection *second = TAILQ_NEXT(first, listEntry);
    ck_assert_uint_eq(first->head.state, UA_PUBSUBSTATE_PAUSED);
    ck_assert_uint_eq(second->head.state, UA_PUBSUBSTATE_PAUSED);

    UA_ConnectionManager *cm = getCM(server->config.eventLoop, UA_STRING("udp"));
    ck_assert_ptr_nonnull(cm);
    openAttempts = 0;
    savedUdp.openConnection = cm->openConnection;
    cm->openConnection = failFirstOpen;
    UA_StatusCode res = UA_STATUSCODE_GOOD;
    if(_i == 0) {
        /* Individual transport failures do not prevent server startup. */
        res = UA_Server_run_startup(server);
    } else if(_i == 1) {
        res = UA_Server_enableAllPubSubComponents(server);
#ifdef UA_ENABLE_PUBSUB_INFORMATIONMODEL
    } else {
        UA_CallMethodRequest request = {0};
        request.objectId = UA_NS0ID(PUBLISHSUBSCRIBE);
        request.methodId = UA_NS0ID(PUBSUBSTATUSTYPE_ENABLE);
        UA_CallMethodResult result = UA_Server_call(server, &request);
        res = result.statusCode;
        UA_CallMethodResult_clear(&result);
#endif
    }
    cm->openConnection = savedUdp.openConnection;
    ck_assert_uint_eq(res, _i == 0 ? UA_STATUSCODE_GOOD : UA_STATUSCODE_BADCOMMUNICATIONERROR);
    ck_assert_uint_eq(openAttempts, 2);
    ck_assert_uint_eq(first->head.state, UA_PUBSUBSTATE_ERROR);
    ck_assert_uint_eq(second->head.state, UA_PUBSUBSTATE_OPERATIONAL);
    ck_assert_uint_eq(UA_Server_enablePubSubConnection(server, first->head.identifier),
                      UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(first->head.state, UA_PUBSUBSTATE_OPERATIONAL);
} END_TEST

START_TEST(Server_SkipDisabledOnResume) {
    if(_i == 1) {
        ck_assert_uint_eq(UA_Server_run_startup(server), UA_STATUSCODE_GOOD);
        UA_Server_disableAllPubSubComponents(server);
    }
    addMinimalPubSubConnection();
    server->config.pubSubConfig.beforeStateChangeCallback = testBeforeStateChangeCallback;
    if(_i == 0) {
        ck_assert_uint_eq(UA_Server_run_startup(server), UA_STATUSCODE_GOOD);
        ck_assert_uint_eq(beforeStateChangeCallbackCount, 0);
    } else {
        ck_assert_uint_eq(UA_Server_enableAllPubSubComponents(server), UA_STATUSCODE_GOOD);
        ck_assert_uint_eq(beforeStateChangeCallbackCount, 1);
        ck_assert_uint_eq(beforeStateChangeCallbackLastTarget, UA_PUBSUBSTATE_OPERATIONAL);
    }
    server->config.pubSubConfig.beforeStateChangeCallback = NULL;
} END_TEST

/* A WriterGroup with its own UDP address can be added before the server and
 * its ConnectionManagers are started. The transport validation is deferred
 * until startup. */
START_TEST(WriterGroup_UdpAddressBeforeStartup_IsAccepted) {
    addMinimalPubSubConnection();

    UA_NetworkAddressUrlDataType addressUrl =
        {UA_STRING_NULL, UA_STRING("opc.udp://127.0.0.1:4841/")};
    UA_DatagramWriterGroupTransport2DataType transport;
    UA_DatagramWriterGroupTransport2DataType_init(&transport);
    UA_ExtensionObject_setValue(&transport.address, &addressUrl,
                                &UA_TYPES[UA_TYPES_NETWORKADDRESSURLDATATYPE]);

    UA_UadpWriterGroupMessageDataType messageSettings;
    UA_UadpWriterGroupMessageDataType_init(&messageSettings);

    UA_WriterGroupConfig cfg;
    memset(&cfg, 0, sizeof(UA_WriterGroupConfig));
    cfg.name = UA_STRING("Pre-start WG");
    cfg.publishingInterval = 100.0;
    cfg.writerGroupId = 1;
    cfg.encodingMimeType = UA_PUBSUB_ENCODING_UADP;
    UA_ExtensionObject_setValue(&cfg.messageSettings, &messageSettings,
                                &UA_TYPES[UA_TYPES_UADPWRITERGROUPMESSAGEDATATYPE]);
    UA_ExtensionObject_setValue(&cfg.transportSettings, &transport,
                                &UA_TYPES[UA_TYPES_DATAGRAMWRITERGROUPTRANSPORT2DATATYPE]);

    UA_StatusCode res =
        UA_Server_addWriterGroup(server, connectionIdent, &cfg, &writerGroupIdent);
    ck_assert_int_eq(res, UA_STATUSCODE_GOOD);

    /* The deferred validation does not prevent the group from running after
     * the startup */
    res = UA_Server_run_startup(server);
    ck_assert_int_eq(res, UA_STATUSCODE_GOOD);
    res = UA_Server_enablePubSubConnection(server, connectionIdent);
    ck_assert_int_eq(res, UA_STATUSCODE_GOOD);
    res = UA_Server_enableWriterGroup(server, writerGroupIdent);
    ck_assert_int_eq(res, UA_STATUSCODE_GOOD);

    UA_PubSubState st = UA_PUBSUBSTATE_DISABLED;
    res = UA_Server_getWriterGroupState(server, writerGroupIdent, &st);
    ck_assert_int_eq(res, UA_STATUSCODE_GOOD);
    ck_assert_int_eq(st, UA_PUBSUBSTATE_OPERATIONAL);
} END_TEST

/* WriterGroup: enabling while the parent PubSubConnection is in
 * DISABLED state must land the WriterGroup in the PAUSED state. This
 * exercises the "if(connection->head.state != UA_PUBSUBSTATE_OPERATIONAL)"
 * branch in UA_WriterGroup_setPubSubState, which is a sibling of the
 * "server not started" branch (psm->sc.state != UA_LIFECYCLESTATE_STARTED)
 * covered by the connection state machine. */
START_TEST(WriterGroup_EnableWhileConnectionDisabled_GoesToPaused) {
    UA_Server_run_startup(server);
    addMinimalPubSubConnection();
    addMinimalWriterGroup();
    /* The connection starts in DISABLED so the WriterGroup cannot go
     * to OPERATIONAL. It must end up in PAUSED. */
    UA_StatusCode res =
        UA_Server_enableWriterGroup(server, writerGroupIdent);
    ck_assert_int_eq(res, UA_STATUSCODE_GOOD);

    UA_PubSubState st = UA_PUBSUBSTATE_DISABLED;
    res = UA_Server_getWriterGroupState(server, writerGroupIdent, &st);
    ck_assert_int_eq(res, UA_STATUSCODE_GOOD);
    ck_assert_int_eq(st, UA_PUBSUBSTATE_PAUSED);

    res = UA_Server_disableWriterGroup(server, writerGroupIdent);
    ck_assert_int_eq(res, UA_STATUSCODE_GOOD);
    res = UA_Server_getWriterGroupState(server, writerGroupIdent, &st);
    ck_assert_int_eq(res, UA_STATUSCODE_GOOD);
    ck_assert_int_eq(st, UA_PUBSUBSTATE_DISABLED);
} END_TEST

/* ReaderGroup: enabling while the parent PubSubConnection is in
 * DISABLED state must land the ReaderGroup in the PAUSED state. This
 * exercises the same branch in UA_ReaderGroup_setPubSubState. */
START_TEST(ReaderGroup_EnableWhileConnectionDisabled_GoesToPaused) {
    UA_Server_run_startup(server);
    addMinimalPubSubConnection();
    addMinimalReaderGroup();

    UA_StatusCode res =
        UA_Server_enableReaderGroup(server, readerGroupIdent);
    ck_assert_int_eq(res, UA_STATUSCODE_GOOD);

    UA_PubSubState st = UA_PUBSUBSTATE_DISABLED;
    res = UA_Server_getReaderGroupState(server, readerGroupIdent, &st);
    ck_assert_int_eq(res, UA_STATUSCODE_GOOD);
    ck_assert_int_eq(st, UA_PUBSUBSTATE_PAUSED);

    res = UA_Server_disableReaderGroup(server, readerGroupIdent);
    ck_assert_int_eq(res, UA_STATUSCODE_GOOD);
    res = UA_Server_getReaderGroupState(server, readerGroupIdent, &st);
    ck_assert_int_eq(res, UA_STATUSCODE_GOOD);
    ck_assert_int_eq(st, UA_PUBSUBSTATE_DISABLED);
} END_TEST

/* Register the beforeStateChangeCallback. Starting the server and then
 * enabling the WriterGroup must invoke the callback. */
START_TEST(WriterGroup_BeforeStateChangeCallbackIsInvoked) {
    UA_Server_run_startup(server);
    addMinimalPubSubConnection();
    addMinimalWriterGroup();

    UA_ServerConfig *sc = UA_Server_getConfig(server);
    sc->pubSubConfig.beforeStateChangeCallback = testBeforeStateChangeCallback;

    UA_StatusCode res =
        UA_Server_enableWriterGroup(server, writerGroupIdent);
    ck_assert_int_eq(res, UA_STATUSCODE_GOOD);

    /* The callback should have been invoked at least once for the
     * enable call. The target state observed must be OPERATIONAL (or
     * something the callback can rewrite). We do not assert the exact
     * node id since the WriterGroup is enabled as a side-effect of the
     * connection becoming operational. */
    ck_assert_uint_ge(beforeStateChangeCallbackCount, 1);
    ck_assert(beforeStateChangeCallbackLastIdValid);
    ck_assert_int_eq(beforeStateChangeCallbackLastTarget,
                     UA_PUBSUBSTATE_OPERATIONAL);

    /* Disable the WriterGroup - this triggers another callback
     * invocation with target DISABLED. */
    size_t prev = beforeStateChangeCallbackCount;
    res = UA_Server_disableWriterGroup(server, writerGroupIdent);
    ck_assert_int_eq(res, UA_STATUSCODE_GOOD);
    ck_assert_uint_gt(beforeStateChangeCallbackCount, prev);
    ck_assert_int_eq(beforeStateChangeCallbackLastTarget,
                     UA_PUBSUBSTATE_DISABLED);
} END_TEST

/* Same as above for ReaderGroup. */
START_TEST(ReaderGroup_BeforeStateChangeCallbackIsInvoked) {
    UA_Server_run_startup(server);
    addMinimalPubSubConnection();
    addMinimalReaderGroup();

    UA_ServerConfig *sc = UA_Server_getConfig(server);
    sc->pubSubConfig.beforeStateChangeCallback = testBeforeStateChangeCallback;

    UA_StatusCode res =
        UA_Server_enableReaderGroup(server, readerGroupIdent);
    ck_assert_int_eq(res, UA_STATUSCODE_GOOD);

    ck_assert_uint_ge(beforeStateChangeCallbackCount, 1);
    ck_assert(beforeStateChangeCallbackLastIdValid);
    ck_assert_int_eq(beforeStateChangeCallbackLastTarget,
                     UA_PUBSUBSTATE_OPERATIONAL);

    size_t prev = beforeStateChangeCallbackCount;
    res = UA_Server_disableReaderGroup(server, readerGroupIdent);
    ck_assert_int_eq(res, UA_STATUSCODE_GOOD);
    ck_assert_uint_gt(beforeStateChangeCallbackCount, prev);
    ck_assert_int_eq(beforeStateChangeCallbackLastTarget,
                     UA_PUBSUBSTATE_DISABLED);
} END_TEST

/* Setting deleteFlag on a WriterGroup and then trying to enable it must
 * fail with UA_STATUSCODE_BADINTERNALERROR. */
START_TEST(WriterGroup_EnableWhenDeleteFlagSet_Fails) {
    UA_Server_run_startup(server);
    addMinimalPubSubConnection();
    addMinimalWriterGroup();

    /* Reach into the internal structure to set deleteFlag without
     * removing the group from the connection. The user-facing
     * UA_Server_removeWriterGroup is asynchronous (delete + disable) and
     * would set the state to DISABLED on its own. */
    UA_PubSubManager *psm = getPSM(server);
    UA_WriterGroup *wg = UA_WriterGroup_find(psm, writerGroupIdent);
    ck_assert_ptr_ne(wg, NULL);
    wg->deleteFlag = UA_WG_DELETE_WRITERS;

    UA_StatusCode res =
        UA_Server_enableWriterGroup(server, writerGroupIdent);
    ck_assert_int_eq(res, UA_STATUSCODE_BADINTERNALERROR);

    /* Disabling is allowed even when deleteFlag is set. */
    res = UA_Server_disableWriterGroup(server, writerGroupIdent);
    ck_assert_int_eq(res, UA_STATUSCODE_GOOD);
} END_TEST

/* Same as above for ReaderGroup. */
START_TEST(ReaderGroup_EnableWhenDeleteFlagSet_Fails) {
    UA_Server_run_startup(server);
    addMinimalPubSubConnection();
    addMinimalReaderGroup();

    UA_PubSubManager *psm = getPSM(server);
    UA_ReaderGroup *rg = UA_ReaderGroup_find(psm, readerGroupIdent);
    ck_assert_ptr_ne(rg, NULL);
    rg->deleteFlag = true;

    UA_StatusCode res =
        UA_Server_enableReaderGroup(server, readerGroupIdent);
    ck_assert_int_eq(res, UA_STATUSCODE_BADINTERNALERROR);

    res = UA_Server_disableReaderGroup(server, readerGroupIdent);
    ck_assert_int_eq(res, UA_STATUSCODE_GOOD);
} END_TEST

/* A componentLifecycleCallback that returns a bad statuscode must
 * abort the addition of a new PubSubConnection. */
static UA_StatusCode
lifecycleCallbackAbortAll(UA_Server *s, const UA_NodeId id,
                          const UA_PubSubComponentType componentType,
                          UA_Boolean remove) {
    (void)s; (void)id; (void)componentType; (void)remove;
    return UA_STATUSCODE_BADUNEXPECTEDERROR;
}

START_TEST(AddConnection_AbortedByLifecycleCallback) {
    UA_ServerConfig *sc = UA_Server_getConfig(server);
    sc->pubSubConfig.componentLifecycleCallback = lifecycleCallbackAbortAll;

    UA_PubSubConnectionConfig cfg;
    memset(&cfg, 0, sizeof(UA_PubSubConnectionConfig));
    cfg.name = UA_STRING("Refused Connection");
    cfg.transportProfileUri =
        UA_STRING("http://opcfoundation.org/UA-Profile/Transport/pubsub-udp-uadp");
    UA_NetworkAddressUrlDataType addressUrl =
        {UA_STRING_NULL, UA_STRING("opc.udp://224.0.0.22:4840/")};
    UA_Variant_setScalar(&cfg.address, &addressUrl,
                         &UA_TYPES[UA_TYPES_NETWORKADDRESSURLDATATYPE]);
    cfg.publisherId.idType = UA_PUBLISHERIDTYPE_UINT16;
    cfg.publisherId.id.uint16 = 1;
    UA_NodeId outId = UA_NODEID_NULL;
    UA_StatusCode res = UA_Server_addPubSubConnection(server, &cfg, &outId);
    ck_assert_int_eq(res, UA_STATUSCODE_BADUNEXPECTEDERROR);
    ck_assert(UA_NodeId_isNull(&outId));
} END_TEST

/* Adding a WriterGroup must abort cleanly when the lifecycle callback refuses
 * it. The group must not leak (verified via ASan in the CI run). */
START_TEST(AddWriterGroup_AbortedByLifecycleCallback) {
    addMinimalPubSubConnection();

    UA_ServerConfig *sc = UA_Server_getConfig(server);
    sc->pubSubConfig.componentLifecycleCallback = lifecycleCallbackAbortAll;

    UA_WriterGroupConfig cfg;
    memset(&cfg, 0, sizeof(UA_WriterGroupConfig));
    cfg.name = UA_STRING("Refused WG");
    cfg.publishingInterval = 100.0;
    cfg.writerGroupId = 1;
    cfg.encodingMimeType = UA_PUBSUB_ENCODING_UADP;
    UA_NodeId outId = UA_NODEID_NULL;
    UA_StatusCode res = UA_Server_addWriterGroup(server, connectionIdent, &cfg, &outId);
    ck_assert_int_eq(res, UA_STATUSCODE_BADUNEXPECTEDERROR);
    ck_assert(UA_NodeId_isNull(&outId));

    /* Clear the abort callback so teardown can remove the connection. */
    sc->pubSubConfig.componentLifecycleCallback = NULL;
} END_TEST

/* Adding a ReaderGroup must abort cleanly when the lifecycle callback refuses
 * it. The group must not leak. */
START_TEST(AddReaderGroup_AbortedByLifecycleCallback) {
    addMinimalPubSubConnection();

    UA_ServerConfig *sc = UA_Server_getConfig(server);
    sc->pubSubConfig.componentLifecycleCallback = lifecycleCallbackAbortAll;

    UA_ReaderGroupConfig cfg;
    memset(&cfg, 0, sizeof(UA_ReaderGroupConfig));
    cfg.name = UA_STRING("Refused RG");
    UA_NodeId outId = UA_NODEID_NULL;
    UA_StatusCode res = UA_Server_addReaderGroup(server, connectionIdent, &cfg, &outId);
    ck_assert_int_eq(res, UA_STATUSCODE_BADUNEXPECTEDERROR);
    ck_assert(UA_NodeId_isNull(&outId));

    /* Clear the abort callback so teardown can remove the connection. */
    sc->pubSubConfig.componentLifecycleCallback = NULL;
} END_TEST

/* Public-API invalid-argument paths for addReaderGroup. */
START_TEST(AddReaderGroup_InvalidArguments_Rejected) {
    /* NULL server */
    UA_ReaderGroupConfig cfg;
    memset(&cfg, 0, sizeof(UA_ReaderGroupConfig));
    cfg.name = UA_STRING("Unused");
    UA_NodeId outId = UA_NODEID_NULL;
    UA_StatusCode res = UA_Server_addReaderGroup(NULL, UA_NODEID_NULL, &cfg, &outId);
    ck_assert_int_eq(res, UA_STATUSCODE_BADINVALIDARGUMENT);

    /* NULL config */
    res = UA_Server_addReaderGroup(server, UA_NODEID_NULL, NULL, &outId);
    ck_assert_int_eq(res, UA_STATUSCODE_BADINVALIDARGUMENT);
} END_TEST

/* Public-API invalid-argument paths for addWriterGroup. */
START_TEST(AddWriterGroup_InvalidArguments_Rejected) {
    UA_WriterGroupConfig cfg;
    memset(&cfg, 0, sizeof(UA_WriterGroupConfig));
    cfg.name = UA_STRING("Unused");
    cfg.publishingInterval = 100.0;
    UA_NodeId outId = UA_NODEID_NULL;

    UA_StatusCode res = UA_Server_addWriterGroup(NULL, UA_NODEID_NULL, &cfg, &outId);
    ck_assert_int_eq(res, UA_STATUSCODE_BADINVALIDARGUMENT);

    res = UA_Server_addWriterGroup(server, UA_NODEID_NULL, NULL, &outId);
    ck_assert_int_eq(res, UA_STATUSCODE_BADINVALIDARGUMENT);
} END_TEST

/* Public-API invalid-argument paths for the state getters. */
START_TEST(GetState_InvalidArguments_Rejected) {
    UA_PubSubState st = UA_PUBSUBSTATE_DISABLED;
    UA_StatusCode res =
        UA_Server_getWriterGroupState(NULL, UA_NODEID_NULL, &st);
    ck_assert_int_eq(res, UA_STATUSCODE_BADINVALIDARGUMENT);

    res = UA_Server_getReaderGroupState(NULL, UA_NODEID_NULL, &st);
    ck_assert_int_eq(res, UA_STATUSCODE_BADINVALIDARGUMENT);
} END_TEST

/* Public-API invalid-argument paths for the config getters. */
START_TEST(GetConfig_InvalidArguments_Rejected) {
    UA_WriterGroupConfig wcfg;
    UA_StatusCode res =
        UA_Server_getWriterGroupConfig(NULL, UA_NODEID_NULL, &wcfg);
    ck_assert_int_eq(res, UA_STATUSCODE_BADINVALIDARGUMENT);

    res = UA_Server_getWriterGroupConfig(server, UA_NODEID_NULL, NULL);
    ck_assert_int_eq(res, UA_STATUSCODE_BADINVALIDARGUMENT);

    UA_ReaderGroupConfig rcfg;
    res = UA_Server_getReaderGroupConfig(NULL, UA_NODEID_NULL, &rcfg);
    ck_assert_int_eq(res, UA_STATUSCODE_BADINVALIDARGUMENT);

    res = UA_Server_getReaderGroupConfig(server, UA_NODEID_NULL, NULL);
    ck_assert_int_eq(res, UA_STATUSCODE_BADINVALIDARGUMENT);
} END_TEST

/* Typed operations must not dispatch to a different component with a
 * valid id. WriterGroups historically report BadInternalError on a miss. */
START_TEST(ExplicitStateChangeChecksType) {
    addMinimalPubSubConnection();
    addMinimalWriterGroup();
    ck_assert_uint_eq(UA_Server_enablePubSubConnection(server, writerGroupIdent),
                      UA_STATUSCODE_BADNOTFOUND);
    ck_assert_uint_eq(UA_Server_enableWriterGroup(server, connectionIdent),
                      UA_STATUSCODE_BADINTERNALERROR);
    ck_assert_uint_eq(UA_Server_disableReaderGroup(server, writerGroupIdent),
                      UA_STATUSCODE_BADNOTFOUND);
    ck_assert_uint_eq(UA_Server_enableDataSetReader(server, connectionIdent),
                      UA_STATUSCODE_BADNOTFOUND);
    ck_assert_uint_eq(UA_Server_disableDataSetWriter(server, writerGroupIdent),
                      UA_STATUSCODE_BADNOTFOUND);
    UA_PubSubConnection *c = UA_PubSubConnection_find(getPSM(server), connectionIdent);
    ck_assert_ptr_nonnull(c);
    ck_assert_uint_eq(c->head.state, UA_PUBSUBSTATE_DISABLED);
} END_TEST

/* removePubSubConnection for a connection that does not exist must
 * return BADNOTFOUND. */
START_TEST(RemovePubSubConnection_UnknownReturnsBadNotFound) {
    UA_StatusCode res =
        UA_Server_removePubSubConnection(server, UA_NODEID_NUMERIC(0, 9999));
    ck_assert_int_eq(res, UA_STATUSCODE_BADNOTFOUND);
} END_TEST

/* removeWriterGroup / removeReaderGroup for a group that does not exist
 * must return BADNOTFOUND. */
START_TEST(RemoveWriterGroup_UnknownReturnsBadNotFound) {
    UA_StatusCode res =
        UA_Server_removeWriterGroup(server, UA_NODEID_NUMERIC(0, 9999));
    ck_assert_int_eq(res, UA_STATUSCODE_BADNOTFOUND);
} END_TEST

START_TEST(RemoveReaderGroup_UnknownReturnsBadNotFound) {
    UA_StatusCode res =
        UA_Server_removeReaderGroup(server, UA_NODEID_NUMERIC(0, 9999));
    ck_assert_int_eq(res, UA_STATUSCODE_BADNOTFOUND);
} END_TEST

/* Removal notifications per component type */
static size_t removeNotifications[8];

static UA_StatusCode
removeCountingCallback(UA_Server *s, const UA_NodeId id,
                       const UA_PubSubComponentType componentType,
                       UA_Boolean remove) {
    if(remove && (size_t)componentType < 8)
        removeNotifications[componentType]++;
    return UA_STATUSCODE_GOOD;
}

/* A deferred delete (sockets still open) completes in later EventLoop
 * iterations. The application is asked only once per component. */
START_TEST(DeferredDeleteNotifiesOnce) {
    UA_Server_run_startup(server);
    addMinimalPubSubConnection();
    addMinimalWriterGroup();
    UA_StatusCode res = UA_Server_enableAllPubSubComponents(server);
    ck_assert_int_eq(res, UA_STATUSCODE_GOOD);
    for(size_t i = 0; i < 5; i++) {
        UA_fakeSleep(50);
        UA_Server_run_iterate(server, false);
    }

    UA_PubSubManager *psm = getPSM(server);
    memset(removeNotifications, 0, sizeof(removeNotifications));
    UA_ServerConfig *sc = UA_Server_getConfig(server);
    sc->pubSubConfig.componentLifecycleCallback = removeCountingCallback;
    res = UA_Server_removePubSubConnection(server, connectionIdent);
    ck_assert_int_eq(res, UA_STATUSCODE_GOOD);
    while(psm->connectionsSize > 0) {
        UA_fakeSleep(50);
        UA_Server_run_iterate(server, false);
    }
    sc->pubSubConfig.componentLifecycleCallback = NULL;
    ck_assert_uint_eq(psm->connectionsSize, 0);
    ck_assert_uint_eq(removeNotifications[UA_PUBSUBCOMPONENT_CONNECTION], 1);
    ck_assert_uint_eq(removeNotifications[UA_PUBSUBCOMPONENT_WRITERGROUP], 1);
} END_TEST

static Suite *
stateMachineSuite(void) {
    Suite *s = suite_create("PubSub state machine edge cases");

    TCase *tc_connection_state =
        tcase_create("PubSubConnection state-machine branches");
    tcase_add_checked_fixture(tc_connection_state, setup, teardown);
    tcase_add_test(tc_connection_state,
                   Connection_EnableBeforeStartup_PausesAndRecovers);
    tcase_add_test(tc_connection_state,
                   Server_EnableAllBeforeStartup_PausesAndRecovers);
    tcase_add_test(tc_connection_state, Server_StartWhileStopping);
    tcase_add_loop_test(tc_connection_state, Server_SkipDisabledOnResume, 0, 2);
#ifdef UA_ENABLE_PUBSUB_INFORMATIONMODEL
    tcase_add_loop_test(tc_connection_state, Server_ResumeAfterOpenFailure, 0, 3);
#else
    tcase_add_loop_test(tc_connection_state, Server_ResumeAfterOpenFailure, 0, 2);
#endif

    TCase *tc_wg_state = tcase_create("WriterGroup state-machine branches");
    tcase_add_checked_fixture(tc_wg_state, setup, teardown);
    tcase_add_test(tc_wg_state, WriterGroup_UdpAddressBeforeStartup_IsAccepted);
    tcase_add_test(tc_wg_state, WriterGroup_EnableWhileConnectionDisabled_GoesToPaused);
    tcase_add_test(tc_wg_state, WriterGroup_BeforeStateChangeCallbackIsInvoked);
    tcase_add_test(tc_wg_state, WriterGroup_EnableWhenDeleteFlagSet_Fails);
    tcase_add_test(tc_wg_state, AddWriterGroup_InvalidArguments_Rejected);

    TCase *tc_rg_state = tcase_create("ReaderGroup state-machine branches");
    tcase_add_checked_fixture(tc_rg_state, setup, teardown);
    tcase_add_test(tc_rg_state, ReaderGroup_EnableWhileConnectionDisabled_GoesToPaused);
    tcase_add_test(tc_rg_state, ReaderGroup_BeforeStateChangeCallbackIsInvoked);
    tcase_add_test(tc_rg_state, ReaderGroup_EnableWhenDeleteFlagSet_Fails);
    tcase_add_test(tc_rg_state, AddReaderGroup_InvalidArguments_Rejected);

    TCase *tc_api = tcase_create("PubSub public-API invalid-arg paths");
    tcase_add_checked_fixture(tc_api, setup, teardown);
    tcase_add_test(tc_api, AddConnection_AbortedByLifecycleCallback);
    tcase_add_test(tc_api, AddWriterGroup_AbortedByLifecycleCallback);
    tcase_add_test(tc_api, AddReaderGroup_AbortedByLifecycleCallback);
    tcase_add_test(tc_api, GetState_InvalidArguments_Rejected);
    tcase_add_test(tc_api, GetConfig_InvalidArguments_Rejected);
    tcase_add_test(tc_api, ExplicitStateChangeChecksType);
    tcase_add_test(tc_api, RemovePubSubConnection_UnknownReturnsBadNotFound);
    tcase_add_test(tc_api, RemoveWriterGroup_UnknownReturnsBadNotFound);
    tcase_add_test(tc_api, RemoveReaderGroup_UnknownReturnsBadNotFound);
    tcase_add_test(tc_api, DeferredDeleteNotifiesOnce);

    suite_add_tcase(s, tc_connection_state);
    suite_add_tcase(s, tc_wg_state);
    suite_add_tcase(s, tc_rg_state);
    suite_add_tcase(s, tc_api);
    return s;
}

int
main(void) {
    Suite *s = stateMachineSuite();
    SRunner *sr = srunner_create(s);
    srunner_set_fork_status(sr, CK_NOFORK);
    srunner_run_all(sr, CK_NORMAL);
    int number_failed = srunner_ntests_failed(sr);
    srunner_free(sr);
    return (number_failed == 0) ? EXIT_SUCCESS : EXIT_FAILURE;
}
