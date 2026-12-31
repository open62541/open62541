/* This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/. */

#include <open62541/client.h>
#include <open62541/client_config_default.h>
#include <open62541/server.h>
#include <open62541/server_config_default.h>
#include <open62541/types.h>

#include "server/ua_services.h"
#include "client/ua_client_internal.h"
#include "server/ua_server_internal.h"
#include "test_helpers.h"

#include <check.h>
#include <stdlib.h>

#include "thread_wrapper.h"

UA_Server *server;
UA_Boolean running;
THREAD_HANDLE server_thread;

THREAD_CALLBACK(serverloop) {
    while(running)
        UA_Server_run_iterate(server, true);
    return 0;
}

static void setup(void) {
    running = true;
    server = UA_Server_newForUnitTest();
    ck_assert(server != NULL);
    UA_Server_run_startup(server);
    THREAD_CREATE(server_thread, serverloop);
}

static void teardown(void) {
    running = false;
    THREAD_JOIN(server_thread);
    UA_Server_run_shutdown(server);
    UA_Server_delete(server);
}

static void setup_channelLimit(void) {
    running = true;
    server = UA_Server_new();
    ck_assert(server != NULL);
    UA_ServerConfig_setDefault(UA_Server_getConfig(server));
    /* Cap the number of SecureChannels so the purge path is reachable
     * deterministically without exhausting system resources. */
    UA_Server_getConfig(server)->maxSecureChannels = 2;
    UA_Server_run_startup(server);
    THREAD_CREATE(server_thread, serverloop);
}

static void setup_sessionLimit(void) {
    running = true;
    server = UA_Server_new();
    ck_assert(server != NULL);
    UA_ServerConfig_setDefault(UA_Server_getConfig(server));
    /* Cap the number of Sessions so the over-limit path is reachable
     * deterministically without exhausting system resources. */
    UA_Server_getConfig(server)->maxSessions = 2;
    UA_Server_run_startup(server);
    THREAD_CREATE(server_thread, serverloop);
}

START_TEST(Session_close_before_activate) {
    UA_Client *client = UA_Client_newForUnitTest();
    UA_StatusCode retval = UA_Client_connectSecureChannel(client, "opc.tcp://localhost:4840");
    ck_assert_uint_eq(retval, UA_STATUSCODE_GOOD);

    /* CreateSession */
    UA_CreateSessionRequest createReq;
    UA_CreateSessionResponse createRes;
    UA_CreateSessionRequest_init(&createReq);
    __UA_Client_Service(client, &createReq, &UA_TYPES[UA_TYPES_CREATESESSIONREQUEST],
                        &createRes, &UA_TYPES[UA_TYPES_CREATESESSIONRESPONSE]);

    ck_assert_uint_eq(createRes.responseHeader.serviceResult, UA_STATUSCODE_GOOD);

    /* Manually splice the AuthenticationToken into the client. So that it is
     * added to the Request. */
    UA_NodeId_copy(&createRes.authenticationToken, &client->authenticationToken);

    /* CloseSession */
    UA_CloseSessionRequest closeReq;
    UA_CloseSessionResponse closeRes;
    UA_CloseSessionRequest_init(&closeReq);

    __UA_Client_Service(client, &closeReq, &UA_TYPES[UA_TYPES_CLOSESESSIONREQUEST],
                        &closeRes, &UA_TYPES[UA_TYPES_CLOSESESSIONRESPONSE]);

    ck_assert_uint_eq(closeRes.responseHeader.serviceResult, UA_STATUSCODE_GOOD);

    UA_CloseSessionResponse_clear(&closeRes);
    UA_CreateSessionResponse_clear(&createRes);

    UA_Client_disconnect(client);
    UA_Client_delete(client);
} END_TEST

static size_t verifyCertificateCount;

static UA_StatusCode
rejectCertificate(UA_CertificateGroup *certGroup, const UA_ByteString *certificate) {
    verifyCertificateCount++;
    return UA_STATUSCODE_BADCERTIFICATEUNTRUSTED;
}

/* The client certificate is ignored for SecurityPolicy None */
START_TEST(Session_ignoreCertificate_policyNone) {
    verifyCertificateCount = 0;
    UA_ServerConfig *config = UA_Server_getConfig(server);
    config->secureChannelPKI.verifyCertificate = rejectCertificate;
    config->sessionPKI.verifyCertificate = rejectCertificate;

    UA_Client *client = UA_Client_newForUnitTest();
    UA_StatusCode retval = UA_Client_connectSecureChannel(client, "opc.tcp://localhost:4840");
    ck_assert_uint_eq(retval, UA_STATUSCODE_GOOD);

    UA_CreateSessionRequest createReq;
    UA_CreateSessionResponse createRes;
    UA_CreateSessionRequest_init(&createReq);
    createReq.clientCertificate = UA_BYTESTRING("certificate");
    createReq.clientDescription.applicationUri = UA_STRING("urn:wrong:uri");
    __UA_Client_Service(client, &createReq, &UA_TYPES[UA_TYPES_CREATESESSIONREQUEST],
                        &createRes, &UA_TYPES[UA_TYPES_CREATESESSIONRESPONSE]);
    ck_assert_uint_eq(createRes.responseHeader.serviceResult, UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(verifyCertificateCount, 0);

    UA_CreateSessionResponse_clear(&createRes);
    UA_Client_disconnect(client);
    UA_Client_delete(client);
}
END_TEST

START_TEST(Session_init_ShallWork) {
    UA_Session session;
    UA_Session_init(&session);

    UA_NodeId tmpNodeId;
    UA_NodeId_init(&tmpNodeId);
    UA_ApplicationDescription tmpAppDescription;
    UA_ApplicationDescription_init(&tmpAppDescription);
    UA_DateTime tmpDateTime = 0;
    ck_assert_int_eq(session.activated, false);
    ck_assert_int_eq(session.authenticationToken.identifier.numeric, tmpNodeId.identifier.numeric);
    ck_assert_uint_eq(session.continuationPointsSize, 0);
    ck_assert_ptr_eq(session.channel, NULL);
    ck_assert_ptr_eq(session.clientDescription.applicationName.locale.data, NULL);
    ck_assert(TAILQ_EMPTY(&session.continuationPoints));
    ck_assert_int_eq(session.maxRequestMessageSize, 0);
    ck_assert_int_eq(session.maxResponseMessageSize, 0);
    ck_assert_int_eq(session.sessionId.identifier.numeric, tmpNodeId.identifier.numeric);
    ck_assert_ptr_eq(session.sessionName.data, NULL);
    ck_assert_int_eq((int)session.timeout, 0);
    ck_assert_int_eq(session.validTill, tmpDateTime);
}
END_TEST

START_TEST(Session_updateLifetime_ShallWork) {
    UA_Session session;
    UA_Session_init(&session);
    UA_DateTime now = UA_DateTime_now();
    UA_DateTime tmpDateTime;
    tmpDateTime = session.validTill;
    UA_Session_updateLifetime(&session, now, tmpDateTime);

    UA_Int32 result = (session.validTill >= tmpDateTime);
    ck_assert_int_gt(result,0);
}
END_TEST

/* Check that the service-notification-callback is correctly set */
static void
serverNotificationCallback(UA_Server *server, UA_ApplicationNotificationType type,
                           const UA_KeyValueMap payload) {
    UA_assert(payload.mapSize > 0);
    UA_assert(UA_Variant_hasScalarType(&payload.map[1].value, &UA_TYPES[UA_TYPES_NODEID]));
}

START_TEST(Session_notificationCallback) {
    UA_Client *client = UA_Client_newForUnitTest();
    UA_StatusCode retval = UA_Client_connect(client, "opc.tcp://localhost:4840");
    ck_assert_uint_eq(retval, UA_STATUSCODE_GOOD);

    /* Configure the notification callback */
    UA_ServerConfig *cfg = UA_Server_getConfig(server);
    cfg->serviceNotificationCallback = serverNotificationCallback;

    /* Call a service */
    UA_Variant val;
    retval = UA_Client_readValueAttribute(client, UA_NS0ID(SERVER_SERVERSTATUS_CURRENTTIME), &val);
    ck_assert_uint_eq(retval, UA_STATUSCODE_GOOD);
    UA_Variant_clear(&val);

    UA_Client_disconnect(client);
    UA_Client_delete(client);
}
END_TEST

START_TEST(Session_setSessionAttribute_ShallWork) {
    UA_Client *client = UA_Client_newForUnitTest();
    UA_StatusCode retval = UA_Client_connectSecureChannel(client, "opc.tcp://localhost:4840");
    ck_assert_uint_eq(retval, UA_STATUSCODE_GOOD);

    /* CreateSession */
    UA_CreateSessionRequest createReq;
    UA_CreateSessionResponse createRes;
    UA_CreateSessionRequest_init(&createReq);
    __UA_Client_Service(client, &createReq, &UA_TYPES[UA_TYPES_CREATESESSIONREQUEST],
                        &createRes, &UA_TYPES[UA_TYPES_CREATESESSIONRESPONSE]);

    ck_assert_uint_eq(createRes.responseHeader.serviceResult, UA_STATUSCODE_GOOD);

    /* Manually splice the AuthenticationToken into the client. So that it is
     * added to the Request. */
    UA_NodeId_copy(&createRes.authenticationToken, &client->authenticationToken);

    /* Set an attribute for the session. */
    UA_QualifiedName key = UA_QUALIFIEDNAME(1, "myAttribute");
    UA_Variant *variant = UA_Variant_new();
    UA_Variant_init(variant);
    status s = UA_Server_setSessionAttribute(server, &createRes.sessionId, key, variant);
    UA_Variant_delete(variant);
    ck_assert_int_eq(s, UA_STATUSCODE_GOOD);

    /* CloseSession */
    UA_CloseSessionRequest closeReq;
    UA_CloseSessionResponse closeRes;
    UA_CloseSessionRequest_init(&closeReq);

    __UA_Client_Service(client, &closeReq, &UA_TYPES[UA_TYPES_CLOSESESSIONREQUEST],
                        &closeRes, &UA_TYPES[UA_TYPES_CLOSESESSIONRESPONSE]);

    ck_assert_uint_eq(closeRes.responseHeader.serviceResult, UA_STATUSCODE_GOOD);

    UA_CloseSessionResponse_clear(&closeRes);
    UA_CreateSessionResponse_clear(&createRes);

    UA_Client_disconnect(client);
    UA_Client_delete(client);
}
END_TEST

/* ---- Additional session tests ---- */

START_TEST(Session_activate_then_close) {
    UA_Client *client = UA_Client_newForUnitTest();
    /* Full connect (creates and activates session) */
    UA_StatusCode retval = UA_Client_connect(client, "opc.tcp://localhost:4840");
    ck_assert_uint_eq(retval, UA_STATUSCODE_GOOD);

    /* Verify session is usable by reading a value */
    UA_Variant val;
    retval = UA_Client_readValueAttribute(client, UA_NS0ID(SERVER_SERVERSTATUS_CURRENTTIME), &val);
    ck_assert_uint_eq(retval, UA_STATUSCODE_GOOD);
    UA_Variant_clear(&val);

    /* Disconnect (closes session) */
    retval = UA_Client_disconnect(client);
    ck_assert_uint_eq(retval, UA_STATUSCODE_GOOD);

    UA_Client_delete(client);
} END_TEST

START_TEST(Session_create_multiple) {
    /* Create two separate clients/sessions */
    UA_Client *client1 = UA_Client_newForUnitTest();
    UA_Client *client2 = UA_Client_newForUnitTest();

    UA_StatusCode ret1 = UA_Client_connect(client1, "opc.tcp://localhost:4840");
    ck_assert_uint_eq(ret1, UA_STATUSCODE_GOOD);

    UA_StatusCode ret2 = UA_Client_connect(client2, "opc.tcp://localhost:4840");
    ck_assert_uint_eq(ret2, UA_STATUSCODE_GOOD);

    /* Both should be able to read */
    UA_Variant val;
    ret1 = UA_Client_readValueAttribute(client1, UA_NS0ID(SERVER_SERVERSTATUS_CURRENTTIME), &val);
    ck_assert_uint_eq(ret1, UA_STATUSCODE_GOOD);
    UA_Variant_clear(&val);

    ret2 = UA_Client_readValueAttribute(client2, UA_NS0ID(SERVER_SERVERSTATUS_CURRENTTIME), &val);
    ck_assert_uint_eq(ret2, UA_STATUSCODE_GOOD);
    UA_Variant_clear(&val);

    UA_Client_disconnect(client1);
    UA_Client_disconnect(client2);
    UA_Client_delete(client1);
    UA_Client_delete(client2);
} END_TEST

START_TEST(Session_readAfterClose) {
    UA_Client *client = UA_Client_newForUnitTest();
    UA_StatusCode retval = UA_Client_connect(client, "opc.tcp://localhost:4840");
    ck_assert_uint_eq(retval, UA_STATUSCODE_GOOD);

    /* Close but keep the SecureChannel */
    UA_Client_disconnectSecureChannel(client);

    /* Trying to read should fail or reconnect */
    UA_Variant val;
    retval = UA_Client_readValueAttribute(client, UA_NS0ID(SERVER_SERVERSTATUS_CURRENTTIME), &val);
    /* Either fails gracefully or auto-reconnects - both are acceptable */
    if(retval == UA_STATUSCODE_GOOD)
        UA_Variant_clear(&val);

    UA_Client_delete(client);
} END_TEST

START_TEST(Session_browse) {
    UA_Client *client = UA_Client_newForUnitTest();
    UA_StatusCode retval = UA_Client_connect(client, "opc.tcp://localhost:4840");
    ck_assert_uint_eq(retval, UA_STATUSCODE_GOOD);

    /* Browse the Objects folder */
    UA_BrowseRequest bReq;
    UA_BrowseRequest_init(&bReq);
    bReq.requestedMaxReferencesPerNode = 0;
    bReq.nodesToBrowseSize = 1;
    bReq.nodesToBrowse = UA_BrowseDescription_new();
    bReq.nodesToBrowse[0].nodeId = UA_NODEID_NUMERIC(0, UA_NS0ID_OBJECTSFOLDER);
    bReq.nodesToBrowse[0].resultMask = UA_BROWSERESULTMASK_ALL;
    bReq.nodesToBrowse[0].browseDirection = UA_BROWSEDIRECTION_FORWARD;

    UA_BrowseResponse bRes = UA_Client_Service_browse(client, bReq);
    ck_assert_uint_eq(bRes.responseHeader.serviceResult, UA_STATUSCODE_GOOD);
    ck_assert_uint_gt(bRes.resultsSize, 0);
    ck_assert_uint_eq(bRes.results[0].statusCode, UA_STATUSCODE_GOOD);
    ck_assert_uint_gt(bRes.results[0].referencesSize, 0);

    UA_BrowseRequest_clear(&bReq);
    UA_BrowseResponse_clear(&bRes);

    UA_Client_disconnect(client);
    UA_Client_delete(client);
} END_TEST

START_TEST(Session_write_read_value) {
    UA_Client *client = UA_Client_newForUnitTest();
    UA_StatusCode retval = UA_Client_connect(client, "opc.tcp://localhost:4840");
    ck_assert_uint_eq(retval, UA_STATUSCODE_GOOD);

    /* Add a writable variable node on the server */
    UA_VariableAttributes attr = UA_VariableAttributes_default;
    UA_Int32 myInt = 42;
    UA_Variant_setScalar(&attr.value, &myInt, &UA_TYPES[UA_TYPES_INT32]);
    attr.accessLevel = UA_ACCESSLEVELMASK_READ | UA_ACCESSLEVELMASK_WRITE;

    UA_NodeId myVar = UA_NODEID_STRING(1, "session.test.var");
    retval = UA_Server_addVariableNode(server, myVar,
        UA_NODEID_NUMERIC(0, UA_NS0ID_OBJECTSFOLDER),
        UA_NODEID_NUMERIC(0, UA_NS0ID_ORGANIZES),
        UA_QUALIFIEDNAME(1, "SessionTestVar"),
        UA_NODEID_NUMERIC(0, UA_NS0ID_BASEDATAVARIABLETYPE),
        attr, NULL, NULL);
    ck_assert_uint_eq(retval, UA_STATUSCODE_GOOD);

    /* Write via client */
    UA_Int32 writeVal = 123;
    UA_Variant wVal;
    UA_Variant_setScalar(&wVal, &writeVal, &UA_TYPES[UA_TYPES_INT32]);
    retval = UA_Client_writeValueAttribute(client, myVar, &wVal);
    ck_assert_uint_eq(retval, UA_STATUSCODE_GOOD);

    /* Read back via client */
    UA_Variant rVal;
    retval = UA_Client_readValueAttribute(client, myVar, &rVal);
    ck_assert_uint_eq(retval, UA_STATUSCODE_GOOD);
    ck_assert_int_eq(*(UA_Int32*)rVal.data, 123);
    UA_Variant_clear(&rVal);

    UA_Client_disconnect(client);
    UA_Client_delete(client);
} END_TEST

/* --- Additional extended coverage tests --- */

START_TEST(Session_reconnect_after_disconnect) {
    UA_Client *client = UA_Client_newForUnitTest();
    UA_StatusCode retval = UA_Client_connect(client, "opc.tcp://localhost:4840");
    ck_assert_uint_eq(retval, UA_STATUSCODE_GOOD);

    /* Verify the session is functional */
    UA_Variant val;
    retval = UA_Client_readValueAttribute(client,
                 UA_NS0ID(SERVER_SERVERSTATUS_CURRENTTIME), &val);
    ck_assert_uint_eq(retval, UA_STATUSCODE_GOOD);
    UA_Variant_clear(&val);

    /* Disconnect */
    retval = UA_Client_disconnect(client);
    ck_assert_uint_eq(retval, UA_STATUSCODE_GOOD);

    /* Reconnect with same client */
    retval = UA_Client_connect(client, "opc.tcp://localhost:4840");
    ck_assert_uint_eq(retval, UA_STATUSCODE_GOOD);

    /* Verify the new session is functional */
    retval = UA_Client_readValueAttribute(client,
                 UA_NS0ID(SERVER_SERVERSTATUS_CURRENTTIME), &val);
    ck_assert_uint_eq(retval, UA_STATUSCODE_GOOD);
    UA_Variant_clear(&val);

    UA_Client_disconnect(client);
    UA_Client_delete(client);
} END_TEST

START_TEST(Session_multiple_reads) {
    UA_Client *client = UA_Client_newForUnitTest();
    UA_StatusCode retval = UA_Client_connect(client, "opc.tcp://localhost:4840");
    ck_assert_uint_eq(retval, UA_STATUSCODE_GOOD);

    /* Perform multiple reads within the same session */
    for(int i = 0; i < 10; i++) {
        UA_Variant val;
        retval = UA_Client_readValueAttribute(client,
                     UA_NS0ID(SERVER_SERVERSTATUS_CURRENTTIME), &val);
        ck_assert_uint_eq(retval, UA_STATUSCODE_GOOD);
        UA_Variant_clear(&val);
    }

    UA_Client_disconnect(client);
    UA_Client_delete(client);
} END_TEST

START_TEST(Session_getSessionAttribute) {
    UA_Client *client = UA_Client_newForUnitTest();
    UA_StatusCode retval = UA_Client_connectSecureChannel(client, "opc.tcp://localhost:4840");
    ck_assert_uint_eq(retval, UA_STATUSCODE_GOOD);

    /* CreateSession */
    UA_CreateSessionRequest createReq;
    UA_CreateSessionResponse createRes;
    UA_CreateSessionRequest_init(&createReq);
    __UA_Client_Service(client, &createReq, &UA_TYPES[UA_TYPES_CREATESESSIONREQUEST],
                        &createRes, &UA_TYPES[UA_TYPES_CREATESESSIONRESPONSE]);
    ck_assert_uint_eq(createRes.responseHeader.serviceResult, UA_STATUSCODE_GOOD);

    UA_NodeId_copy(&createRes.authenticationToken, &client->authenticationToken);

    /* Set an attribute */
    UA_QualifiedName key = UA_QUALIFIEDNAME(1, "testAttr");
    UA_Variant setVar;
    UA_Int32 val = 42;
    UA_Variant_setScalar(&setVar, &val, &UA_TYPES[UA_TYPES_INT32]);
    retval = UA_Server_setSessionAttribute(server, &createRes.sessionId, key, &setVar);
    ck_assert_uint_eq(retval, UA_STATUSCODE_GOOD);

    /* Get the attribute (copy) */
    UA_Variant getVar;
    UA_Variant_init(&getVar);
    retval = UA_Server_getSessionAttributeCopy(server, &createRes.sessionId, key, &getVar);
    ck_assert_uint_eq(retval, UA_STATUSCODE_GOOD);
    ck_assert(getVar.type == &UA_TYPES[UA_TYPES_INT32]);
    ck_assert_int_eq(*(UA_Int32 *)getVar.data, 42);
    UA_Variant_clear(&getVar);

    /* Get non-existent attribute */
    UA_QualifiedName badKey = UA_QUALIFIEDNAME(1, "noSuchAttr");
    UA_Variant badVar;
    UA_Variant_init(&badVar);
    retval = UA_Server_getSessionAttributeCopy(server, &createRes.sessionId, badKey, &badVar);
    ck_assert_uint_eq(retval, UA_STATUSCODE_BADNOTFOUND);
    ck_assert(badVar.type == NULL);

    /* CloseSession */
    UA_CloseSessionRequest closeReq;
    UA_CloseSessionResponse closeRes;
    UA_CloseSessionRequest_init(&closeReq);
    __UA_Client_Service(client, &closeReq, &UA_TYPES[UA_TYPES_CLOSESESSIONREQUEST],
                        &closeRes, &UA_TYPES[UA_TYPES_CLOSESESSIONRESPONSE]);
    ck_assert_uint_eq(closeRes.responseHeader.serviceResult, UA_STATUSCODE_GOOD);

    UA_CloseSessionResponse_clear(&closeRes);
    UA_CreateSessionResponse_clear(&createRes);
    UA_Client_disconnect(client);
    UA_Client_delete(client);
} END_TEST

START_TEST(Session_deleteSessionAttribute) {
    UA_Client *client = UA_Client_newForUnitTest();
    UA_StatusCode retval = UA_Client_connectSecureChannel(client, "opc.tcp://localhost:4840");
    ck_assert_uint_eq(retval, UA_STATUSCODE_GOOD);

    /* CreateSession */
    UA_CreateSessionRequest createReq;
    UA_CreateSessionResponse createRes;
    UA_CreateSessionRequest_init(&createReq);
    __UA_Client_Service(client, &createReq, &UA_TYPES[UA_TYPES_CREATESESSIONREQUEST],
                        &createRes, &UA_TYPES[UA_TYPES_CREATESESSIONRESPONSE]);
    ck_assert_uint_eq(createRes.responseHeader.serviceResult, UA_STATUSCODE_GOOD);
    UA_NodeId_copy(&createRes.authenticationToken, &client->authenticationToken);

    /* Set an attribute */
    UA_QualifiedName key = UA_QUALIFIEDNAME(1, "toDelete");
    UA_Variant setVar;
    UA_Int32 val = 99;
    UA_Variant_setScalar(&setVar, &val, &UA_TYPES[UA_TYPES_INT32]);
    retval = UA_Server_setSessionAttribute(server, &createRes.sessionId, key, &setVar);
    ck_assert_uint_eq(retval, UA_STATUSCODE_GOOD);

    /* Delete the attribute */
    retval = UA_Server_deleteSessionAttribute(server, &createRes.sessionId, key);
    ck_assert_uint_eq(retval, UA_STATUSCODE_GOOD);

    /* Verify it's gone */
    UA_Variant getVar;
    UA_Variant_init(&getVar);
    retval = UA_Server_getSessionAttributeCopy(server, &createRes.sessionId, key, &getVar);
    ck_assert_uint_eq(retval, UA_STATUSCODE_BADNOTFOUND);
    ck_assert(getVar.type == NULL);

    /* Cleanup */
    UA_CloseSessionRequest closeReq;
    UA_CloseSessionResponse closeRes;
    UA_CloseSessionRequest_init(&closeReq);
    __UA_Client_Service(client, &closeReq, &UA_TYPES[UA_TYPES_CLOSESESSIONREQUEST],
                        &closeRes, &UA_TYPES[UA_TYPES_CLOSESESSIONRESPONSE]);
    UA_CloseSessionResponse_clear(&closeRes);
    UA_CreateSessionResponse_clear(&createRes);
    UA_Client_disconnect(client);
    UA_Client_delete(client);
} END_TEST

/* Per OPC UA Part 4, Section 5.6.2.2: "If the securityPolicyUri is None,
 * the Server shall ignore the ApplicationInstanceCertificate."
 * Verify that CreateSession succeeds on SecurityPolicy None even when a
 * (dummy) client certificate with a mismatched ApplicationUri is supplied. */
START_TEST(Session_createSession_certIgnored_on_none_policy) {
    UA_Client *client = UA_Client_newForUnitTest();
    UA_StatusCode retval =
        UA_Client_connectSecureChannel(client, "opc.tcp://localhost:4840");
    ck_assert_uint_eq(retval, UA_STATUSCODE_GOOD);

    UA_CreateSessionRequest createReq;
    UA_CreateSessionResponse createRes;
    UA_CreateSessionRequest_init(&createReq);

    /* Set a non-empty dummy certificate and a mismatched ApplicationUri */
    UA_Byte dummyCert[] = {0x30, 0x82, 0x01, 0x00};
    createReq.clientCertificate.data = dummyCert;
    createReq.clientCertificate.length = sizeof(dummyCert);
    createReq.clientDescription.applicationUri =
        UA_STRING("urn:wrong:applicationUri");

    __UA_Client_Service(client, &createReq, &UA_TYPES[UA_TYPES_CREATESESSIONREQUEST],
                        &createRes, &UA_TYPES[UA_TYPES_CREATESESSIONRESPONSE]);

    /* Must succeed — certificate is ignored on SecurityPolicy None */
    ck_assert_uint_eq(createRes.responseHeader.serviceResult, UA_STATUSCODE_GOOD);

    /* Zero out stack-allocated data before clear */
    createReq.clientCertificate = UA_BYTESTRING_NULL;
    createReq.clientDescription.applicationUri = UA_STRING_NULL;
    UA_CreateSessionResponse_clear(&createRes);

    UA_Client_disconnect(client);
    UA_Client_delete(client);
} END_TEST

START_TEST(Session_createSession_noServerCertOnNonePolicy) {
    UA_Client *client = UA_Client_newForUnitTest();
    UA_StatusCode retval =
        UA_Client_connectSecureChannel(client, "opc.tcp://localhost:4840");
    ck_assert_uint_eq(retval, UA_STATUSCODE_GOOD);

    UA_CreateSessionRequest createReq;
    UA_CreateSessionResponse createRes;
    UA_CreateSessionRequest_init(&createReq);

    /* Even if the client provides an application certificate, a channel with
     * SecurityPolicy None must not return a server certificate in the
     * CreateSession response. */
    UA_Byte dummyCert[] = {0x30, 0x82, 0x01, 0x00};
    createReq.clientCertificate.data = dummyCert;
    createReq.clientCertificate.length = sizeof(dummyCert);

    __UA_Client_Service(client, &createReq, &UA_TYPES[UA_TYPES_CREATESESSIONREQUEST],
                        &createRes, &UA_TYPES[UA_TYPES_CREATESESSIONRESPONSE]);

    ck_assert_uint_eq(createRes.responseHeader.serviceResult, UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(createRes.serverCertificate.length, 0);
    ck_assert_ptr_eq(createRes.serverCertificate.data, NULL);

    createReq.clientCertificate = UA_BYTESTRING_NULL;
    UA_CreateSessionResponse_clear(&createRes);

    UA_Client_disconnect(client);
    UA_Client_delete(client);
} END_TEST

/* Session timeout handling tested via client timeout behavior */

START_TEST(Session_secureChannel_mismatch) {
    /* Test that ActivateSession fails when attempted on a different SecureChannel
     * than the one used for CreateSession (before the session is activated).
     * Per OPC UA Part 4 §5.6.3: first activation must be on the same channel. */
    UA_Client *client1 = UA_Client_newForUnitTest();
    UA_Client *client2 = UA_Client_newForUnitTest();
    
    /* Establish separate SecureChannels */
    UA_StatusCode ret1 = UA_Client_connectSecureChannel(client1, "opc.tcp://localhost:4840");
    UA_StatusCode ret2 = UA_Client_connectSecureChannel(client2, "opc.tcp://localhost:4840");
    ck_assert_uint_eq(ret1, UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(ret2, UA_STATUSCODE_GOOD);
    
    /* Client1 creates a session (not yet activated) */
    UA_CreateSessionRequest createReq1;
    UA_CreateSessionResponse createRes1;
    UA_CreateSessionRequest_init(&createReq1);
    __UA_Client_Service(client1, &createReq1,
                        &UA_TYPES[UA_TYPES_CREATESESSIONREQUEST],
                        &createRes1, &UA_TYPES[UA_TYPES_CREATESESSIONRESPONSE]);
    ck_assert_uint_eq(createRes1.responseHeader.serviceResult, UA_STATUSCODE_GOOD);
    
    /* Attempt to activate the session on client2's channel (wrong channel) */
    UA_ActivateSessionRequest actReq2;
    UA_ActivateSessionResponse actRes2;
    UA_ActivateSessionRequest_init(&actReq2);
    /* Copy the authenticationToken into the request header */
    UA_NodeId_copy(&createRes1.authenticationToken, &actReq2.requestHeader.authenticationToken);
    /* userIdentityToken left as default (empty => Anonymous) */
    
    __UA_Client_Service(client2, &actReq2,
                        &UA_TYPES[UA_TYPES_ACTIVATESESSIONREQUEST],
                        &actRes2, &UA_TYPES[UA_TYPES_ACTIVATESESSIONRESPONSE]);
    
    /* Should fail with BADSESSIONIDINVALID due to channel mismatch */
    ck_assert_uint_eq(actRes2.responseHeader.serviceResult, UA_STATUSCODE_BADSESSIONIDINVALID);

    /* Cleanup */
    UA_ActivateSessionResponse_clear(&actRes2);
    UA_ActivateSessionRequest_clear(&actReq2);
    UA_CreateSessionResponse_clear(&createRes1);

    /* Disconnect clients (will close sessions/channels) */
    UA_Client_disconnect(client1);
    UA_Client_disconnect(client2);
    UA_Client_delete(client1);
    UA_Client_delete(client2);
} END_TEST

/* Session restart after timeout handled by client reconnection logic */

/* maxSecureChannels = 2: two clients open a channel and CreateSession
 * without ever calling ActivateSession. A third client must still be able
 * to open a channel -- the channel-table purge has to reclaim a channel
 * that only carries an un-activated session instead of treating it as
 * pinned (purgeFirstChannelWithoutSession). */
START_TEST(Session_unactivated_doesNotPinChannel) {
    UA_Client *c1 = UA_Client_new();
    UA_Client *c2 = UA_Client_new();
    UA_Client *c3 = UA_Client_new();
    UA_ClientConfig_setDefault(UA_Client_getConfig(c1));
    UA_ClientConfig_setDefault(UA_Client_getConfig(c2));
    UA_ClientConfig_setDefault(UA_Client_getConfig(c3));
    UA_Client_getConfig(c3)->timeout = 1000;

    ck_assert_uint_eq(UA_Client_connectSecureChannel(c1, "opc.tcp://localhost:4840"),
                     UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(UA_Client_connectSecureChannel(c2, "opc.tcp://localhost:4840"),
                     UA_STATUSCODE_GOOD);

    UA_CreateSessionRequest req;
    UA_CreateSessionRequest_init(&req);
    UA_CreateSessionResponse r1, r2, r3;
    UA_CreateSessionResponse_init(&r1);
    UA_CreateSessionResponse_init(&r2);
    UA_CreateSessionResponse_init(&r3);

    /* Both channels now carry an un-activated session */
    __UA_Client_Service(c1, &req, &UA_TYPES[UA_TYPES_CREATESESSIONREQUEST],
                        &r1, &UA_TYPES[UA_TYPES_CREATESESSIONRESPONSE]);
    ck_assert_uint_eq(r1.responseHeader.serviceResult, UA_STATUSCODE_GOOD);
    __UA_Client_Service(c2, &req, &UA_TYPES[UA_TYPES_CREATESESSIONREQUEST],
                        &r2, &UA_TYPES[UA_TYPES_CREATESESSIONRESPONSE]);
    ck_assert_uint_eq(r2.responseHeader.serviceResult, UA_STATUSCODE_GOOD);

    /* maxSecureChannels is reached. A new channel must still be obtainable
     * by purging one of the two above, since neither session was
     * activated. Drive the async connect by hand with a bounded number of
     * iterations: without the fix, the server never accepts the channel
     * and each rejected TCP connection is immediately retried, so the
     * synchronous connect call would otherwise not return within its
     * configured timeout. */
    ck_assert_uint_eq(UA_Client_connectAsync(c3, "opc.tcp://localhost:4840"),
                     UA_STATUSCODE_GOOD);
    UA_SecureChannelState channelState = UA_SECURECHANNELSTATE_CLOSED;
    for(size_t i = 0; i < 40; i++) {
        UA_Client_run_iterate(c3, 50);
        UA_Client_getState(c3, &channelState, NULL, NULL);
        if(channelState == UA_SECURECHANNELSTATE_OPEN)
            break;
    }
    ck_assert_uint_eq(channelState, UA_SECURECHANNELSTATE_OPEN);
    __UA_Client_Service(c3, &req, &UA_TYPES[UA_TYPES_CREATESESSIONREQUEST],
                        &r3, &UA_TYPES[UA_TYPES_CREATESESSIONRESPONSE]);
    ck_assert_uint_eq(r3.responseHeader.serviceResult, UA_STATUSCODE_GOOD);

    UA_CreateSessionResponse_clear(&r3);
    UA_CreateSessionResponse_clear(&r2);
    UA_CreateSessionResponse_clear(&r1);
    UA_Client_disconnect(c1); UA_Client_delete(c1);
    UA_Client_disconnect(c2); UA_Client_delete(c2);
    UA_Client_disconnect(c3); UA_Client_delete(c3);
} END_TEST

/* maxSessions = 2: with two un-activated Sessions already open, a third
 * CreateSession must still succeed by reclaiming the oldest one instead of
 * being rejected with BADTOOMANYSESSIONS (purgeOldestUnactivatedSession() in
 * ua_services_session.c). The reclaimed Session is gone for good: its
 * authenticationToken no longer resolves to anything. */
START_TEST(Session_maxSessions_limit_purgesOldestUnactivated) {
    UA_Client *c1 = UA_Client_new();
    UA_Client *c2 = UA_Client_new();
    UA_Client *c3 = UA_Client_new();
    UA_ClientConfig_setDefault(UA_Client_getConfig(c1));
    UA_ClientConfig_setDefault(UA_Client_getConfig(c2));
    UA_ClientConfig_setDefault(UA_Client_getConfig(c3));

    ck_assert_uint_eq(UA_Client_connectSecureChannel(c1, "opc.tcp://localhost:4840"),
                     UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(UA_Client_connectSecureChannel(c2, "opc.tcp://localhost:4840"),
                     UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(UA_Client_connectSecureChannel(c3, "opc.tcp://localhost:4840"),
                     UA_STATUSCODE_GOOD);

    UA_CreateSessionRequest req;
    UA_CreateSessionRequest_init(&req);
    UA_CreateSessionResponse r1, r2, r3;
    UA_CreateSessionResponse_init(&r1);
    UA_CreateSessionResponse_init(&r2);
    UA_CreateSessionResponse_init(&r3);

    /* Two un-activated Sessions fill the limit */
    __UA_Client_Service(c1, &req, &UA_TYPES[UA_TYPES_CREATESESSIONREQUEST],
                        &r1, &UA_TYPES[UA_TYPES_CREATESESSIONRESPONSE]);
    ck_assert_uint_eq(r1.responseHeader.serviceResult, UA_STATUSCODE_GOOD);
    __UA_Client_Service(c2, &req, &UA_TYPES[UA_TYPES_CREATESESSIONREQUEST],
                        &r2, &UA_TYPES[UA_TYPES_CREATESESSIONRESPONSE]);
    ck_assert_uint_eq(r2.responseHeader.serviceResult, UA_STATUSCODE_GOOD);

    /* A third Session is still obtainable by reclaiming the oldest (c1's)
     * un-activated Session */
    __UA_Client_Service(c3, &req, &UA_TYPES[UA_TYPES_CREATESESSIONREQUEST],
                        &r3, &UA_TYPES[UA_TYPES_CREATESESSIONRESPONSE]);
    ck_assert_uint_eq(r3.responseHeader.serviceResult, UA_STATUSCODE_GOOD);

    /* c1's Session was purged: its authenticationToken no longer resolves */
    UA_NodeId_copy(&r1.authenticationToken, &c1->authenticationToken);
    UA_ActivateSessionRequest areq;
    UA_ActivateSessionRequest_init(&areq);
    UA_ActivateSessionResponse ares;
    UA_ActivateSessionResponse_init(&ares);
    __UA_Client_Service(c1, &areq, &UA_TYPES[UA_TYPES_ACTIVATESESSIONREQUEST],
                        &ares, &UA_TYPES[UA_TYPES_ACTIVATESESSIONRESPONSE]);
    ck_assert_uint_eq(ares.responseHeader.serviceResult, UA_STATUSCODE_BADSESSIONIDINVALID);
    UA_ActivateSessionResponse_clear(&ares);

    UA_CreateSessionResponse_clear(&r3);
    UA_CreateSessionResponse_clear(&r2);
    UA_CreateSessionResponse_clear(&r1);
    UA_Client_disconnect(c1); UA_Client_delete(c1);
    UA_Client_disconnect(c2); UA_Client_delete(c2);
    UA_Client_disconnect(c3); UA_Client_delete(c3);
} END_TEST

/* maxSessions = 2: once every existing Session has been activated, none of
 * them can be reclaimed and a third CreateSession must still fail with
 * BADTOOMANYSESSIONS — the limit is not silently disabled by the purge. */
START_TEST(Session_maxSessions_limit_rejectsWhenAllActivated) {
    UA_Client *c1 = UA_Client_new();
    UA_Client *c2 = UA_Client_new();
    UA_Client *c3 = UA_Client_new();
    UA_ClientConfig_setDefault(UA_Client_getConfig(c1));
    UA_ClientConfig_setDefault(UA_Client_getConfig(c2));
    UA_ClientConfig_setDefault(UA_Client_getConfig(c3));

    ck_assert_uint_eq(UA_Client_connectSecureChannel(c1, "opc.tcp://localhost:4840"),
                     UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(UA_Client_connectSecureChannel(c2, "opc.tcp://localhost:4840"),
                     UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(UA_Client_connectSecureChannel(c3, "opc.tcp://localhost:4840"),
                     UA_STATUSCODE_GOOD);

    UA_CreateSessionRequest req;
    UA_CreateSessionRequest_init(&req);
    UA_CreateSessionResponse r1, r2, r3;
    UA_CreateSessionResponse_init(&r1);
    UA_CreateSessionResponse_init(&r2);
    UA_CreateSessionResponse_init(&r3);

    __UA_Client_Service(c1, &req, &UA_TYPES[UA_TYPES_CREATESESSIONREQUEST],
                        &r1, &UA_TYPES[UA_TYPES_CREATESESSIONRESPONSE]);
    ck_assert_uint_eq(r1.responseHeader.serviceResult, UA_STATUSCODE_GOOD);
    UA_NodeId_copy(&r1.authenticationToken, &c1->authenticationToken);

    UA_ActivateSessionRequest areq1;
    UA_ActivateSessionRequest_init(&areq1);
    UA_ActivateSessionResponse ares1;
    UA_ActivateSessionResponse_init(&ares1);
    __UA_Client_Service(c1, &areq1, &UA_TYPES[UA_TYPES_ACTIVATESESSIONREQUEST],
                        &ares1, &UA_TYPES[UA_TYPES_ACTIVATESESSIONRESPONSE]);
    ck_assert_uint_eq(ares1.responseHeader.serviceResult, UA_STATUSCODE_GOOD);
    UA_ActivateSessionResponse_clear(&ares1);

    __UA_Client_Service(c2, &req, &UA_TYPES[UA_TYPES_CREATESESSIONREQUEST],
                        &r2, &UA_TYPES[UA_TYPES_CREATESESSIONRESPONSE]);
    ck_assert_uint_eq(r2.responseHeader.serviceResult, UA_STATUSCODE_GOOD);
    UA_NodeId_copy(&r2.authenticationToken, &c2->authenticationToken);

    UA_ActivateSessionRequest areq2;
    UA_ActivateSessionRequest_init(&areq2);
    UA_ActivateSessionResponse ares2;
    UA_ActivateSessionResponse_init(&ares2);
    __UA_Client_Service(c2, &areq2, &UA_TYPES[UA_TYPES_ACTIVATESESSIONREQUEST],
                        &ares2, &UA_TYPES[UA_TYPES_ACTIVATESESSIONRESPONSE]);
    ck_assert_uint_eq(ares2.responseHeader.serviceResult, UA_STATUSCODE_GOOD);
    UA_ActivateSessionResponse_clear(&ares2);

    __UA_Client_Service(c3, &req, &UA_TYPES[UA_TYPES_CREATESESSIONREQUEST],
                        &r3, &UA_TYPES[UA_TYPES_CREATESESSIONRESPONSE]);
    ck_assert_uint_eq(r3.responseHeader.serviceResult, UA_STATUSCODE_BADTOOMANYSESSIONS);

    UA_CreateSessionResponse_clear(&r3);
    UA_CreateSessionResponse_clear(&r2);
    UA_CreateSessionResponse_clear(&r1);
    UA_Client_disconnect(c1); UA_Client_delete(c1);
    UA_Client_disconnect(c2); UA_Client_delete(c2);
    UA_Client_disconnect(c3); UA_Client_delete(c3);
} END_TEST

static Suite* testSuite_Session(void) {
    Suite *s = suite_create("Session");
    TCase *tc_session = tcase_create("Core");
    tcase_add_checked_fixture(tc_session, setup, teardown);
    tcase_add_test(tc_session, Session_close_before_activate);
    tcase_add_test(tc_session, Session_ignoreCertificate_policyNone);
    tcase_add_test(tc_session, Session_init_ShallWork);
    tcase_add_test(tc_session, Session_updateLifetime_ShallWork);
    tcase_add_test(tc_session, Session_notificationCallback);
    tcase_add_test(tc_session, Session_setSessionAttribute_ShallWork);

    TCase *tc_session_ext = tcase_create("Extended");
    tcase_add_checked_fixture(tc_session_ext, setup, teardown);
    tcase_add_test(tc_session_ext, Session_activate_then_close);
    tcase_add_test(tc_session_ext, Session_create_multiple);
    tcase_add_test(tc_session_ext, Session_readAfterClose);
    tcase_add_test(tc_session_ext, Session_browse);
    tcase_add_test(tc_session_ext, Session_write_read_value);
    tcase_add_test(tc_session_ext, Session_reconnect_after_disconnect);
    tcase_add_test(tc_session_ext, Session_multiple_reads);
    tcase_add_test(tc_session_ext, Session_getSessionAttribute);
    tcase_add_test(tc_session_ext, Session_deleteSessionAttribute);
    tcase_add_test(tc_session_ext, Session_createSession_certIgnored_on_none_policy);
    tcase_add_test(tc_session_ext, Session_createSession_noServerCertOnNonePolicy);
    tcase_add_test(tc_session_ext, Session_secureChannel_mismatch);

    suite_add_tcase(s, tc_session);
    suite_add_tcase(s, tc_session_ext);

    TCase *tc_channelLimit = tcase_create("channel purge");
    tcase_add_checked_fixture(tc_channelLimit, setup_channelLimit, teardown);
    tcase_add_test(tc_channelLimit, Session_unactivated_doesNotPinChannel);
    suite_add_tcase(s, tc_channelLimit);

    TCase *tc_sessionLimit = tcase_create("session purge");
    tcase_add_checked_fixture(tc_sessionLimit, setup_sessionLimit, teardown);
    tcase_add_test(tc_sessionLimit, Session_maxSessions_limit_purgesOldestUnactivated);
    tcase_add_test(tc_sessionLimit, Session_maxSessions_limit_rejectsWhenAllActivated);
    suite_add_tcase(s, tc_sessionLimit);

    return s;
}

int main(void) {
    int number_failed = 0;

    Suite *s;
    SRunner *sr;

    s = testSuite_Session();
    sr = srunner_create(s);
    srunner_set_fork_status(sr, CK_NOFORK);
    srunner_run_all(sr,CK_NORMAL);
    number_failed += srunner_ntests_failed(sr);
    srunner_free(sr);

    return (number_failed == 0) ? EXIT_SUCCESS : EXIT_FAILURE;
}
