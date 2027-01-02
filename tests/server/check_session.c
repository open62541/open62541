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
#include <time.h>

#include "thread_wrapper.h"

UA_Server *server;
UA_Boolean running;
THREAD_HANDLE server_thread;
/* Protect fixture state even when the library's own locks are disabled. */
static MUTEX_HANDLE fixtureMutex;

THREAD_CALLBACK(serverloop) {
    for(;;) {
        (void)MUTEX_LOCK(fixtureMutex);
        if(!running) {
            (void)MUTEX_UNLOCK(fixtureMutex);
            break;
        }
        UA_Server_run_iterate(server, false);
        (void)MUTEX_UNLOCK(fixtureMutex);
        /* Wait outside the fixture lock so the test thread can acquire it. */
#ifdef UA_ARCHITECTURE_WIN32
        Sleep(1);
#else
        struct timespec delay = {0, 1000000};
        nanosleep(&delay, NULL);
#endif
    }
    return 0;
}

static void setupLocal(void) {
    server = UA_Server_newForUnitTest();
    ck_assert_ptr_nonnull(server);
    ck_assert_uint_eq(UA_Server_run_startup(server), UA_STATUSCODE_GOOD);
}

static void teardownLocal(void) {
    UA_Server_run_shutdown(server);
    UA_Server_delete(server);
    server = NULL;
}

static void setup(void) {
    setupLocal();
    ck_assert(MUTEX_INIT(fixtureMutex));
    running = true;
    THREAD_CREATE(server_thread, serverloop);
}

static void teardown(void) {
    if(server) {
        (void)MUTEX_LOCK(fixtureMutex);
        running = false;
        (void)MUTEX_UNLOCK(fixtureMutex);
        THREAD_JOIN(server_thread);
        teardownLocal();
    }
    (void)MUTEX_DESTROY(fixtureMutex);
}

/* Opening a new SecureChannel drives the server EventLoop through another
 * iteration and therefore processes callbacks delayed by the preceding
 * request. */
static void
processDelayedServerCallbacks(void) {
    UA_Client *client = UA_Client_newForUnitTest();
    ck_assert_uint_eq(UA_Client_connectSecureChannel(
        client, "opc.tcp://localhost:4840"), UA_STATUSCODE_GOOD);
    UA_Client_disconnect(client);
    UA_Client_delete(client);
}

static UA_StatusCode
createSessionRaw(UA_Client *client, UA_CreateSessionResponse *response) {
    UA_CreateSessionRequest request;
    UA_CreateSessionRequest_init(&request);
    UA_CreateSessionResponse_init(response);
    __UA_Client_Service(client, &request, &UA_TYPES[UA_TYPES_CREATESESSIONREQUEST],
                        response, &UA_TYPES[UA_TYPES_CREATESESSIONRESPONSE]);
    return response->responseHeader.serviceResult;
}

static UA_StatusCode
activateSessionRaw(UA_Client *client) {
    UA_ActivateSessionRequest request;
    UA_ActivateSessionRequest_init(&request);
    UA_ActivateSessionResponse response;
    UA_ActivateSessionResponse_init(&response);
    __UA_Client_Service(client, &request, &UA_TYPES[UA_TYPES_ACTIVATESESSIONREQUEST],
                        &response, &UA_TYPES[UA_TYPES_ACTIVATESESSIONRESPONSE]);
    UA_StatusCode result = response.responseHeader.serviceResult;
    UA_ActivateSessionResponse_clear(&response);
    return result;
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
    ck_assert_int_eq(session.state, UA_SESSIONSTATE_CREATED);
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

static void (*originalDeleteCloseSession)(
    UA_Server*, UA_AccessControl*, const UA_NodeId*, void*);
static size_t deleteCloseSessionCalls;

static void
observeDeleteCloseSession(UA_Server *server_, UA_AccessControl *ac,
                          const UA_NodeId *sessionId, void *sessionContext) {
    deleteCloseSessionCalls++;
    originalDeleteCloseSession(server_, ac, sessionId, sessionContext);
}

START_TEST(Session_shutdownCleansSessionBeforeStopped) {
    UA_Client *client = UA_Client_newForUnitTest();
    ck_assert_uint_eq(UA_Client_connect(client, "opc.tcp://localhost:4840"),
                      UA_STATUSCODE_GOOD);

    (void)MUTEX_LOCK(fixtureMutex);
    running = false;
    (void)MUTEX_UNLOCK(fixtureMutex);
    THREAD_JOIN(server_thread);
    UA_ServerConfig *cfg = UA_Server_getConfig(server);
    originalDeleteCloseSession = cfg->accessControl.closeSession;
    cfg->accessControl.closeSession = observeDeleteCloseSession;
    deleteCloseSessionCalls = 0;

    ck_assert_uint_eq(deleteCloseSessionCalls, 0);
    ck_assert_uint_eq(UA_Server_run_shutdown(server), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(deleteCloseSessionCalls, 1);
    ck_assert_uint_eq(UA_Server_delete(server), UA_STATUSCODE_GOOD);
    server = NULL;
    ck_assert_uint_eq(deleteCloseSessionCalls, 1);

    UA_Client_delete(client);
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

static UA_Boolean nullSessionAccessChecked;

static UA_Byte
allowReadForTest(UA_Server *s, UA_AccessControl *ac, const UA_NodeId *sessionId,
                 void *sessionContext, const UA_NodeId *nodeId, void *nodeContext) {
    nullSessionAccessChecked = true;
    return 0xff;
}

START_TEST(Session_localLifetimeAndContext) {
    UA_NodeId localId;
    static int first, second;
    void *context = NULL;
    ck_assert_uint_eq(UA_Server_createSession(server, &first, NULL, &localId), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(UA_Server_getSessionContext(server, &localId, &context), UA_STATUSCODE_GOOD);
    ck_assert_ptr_eq(context, &first);
    ck_assert_uint_eq(UA_Server_setSessionContext(server, &localId, &second), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(UA_Server_setSessionContext(server, NULL, &first), UA_STATUSCODE_GOOD);
    UA_NodeId adminId;
    ck_assert_uint_eq(UA_Server_getCurrentSessionId(server, &adminId), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(UA_Server_getSessionContext(server, &adminId, &context), UA_STATUSCODE_GOOD);
    ck_assert_ptr_eq(context, &first);
    ck_assert_uint_eq(UA_Server_closeSession(server, &adminId), UA_STATUSCODE_BADINVALIDSTATE);
    ck_assert_uint_eq(UA_Server_getSessionContext(server, &UA_NODEID_NULL, &context),
                      UA_STATUSCODE_BADSESSIONIDINVALID);
    ck_assert_uint_eq(UA_Server_setSessionContext(server, &UA_NODEID_NULL, &first),
                      UA_STATUSCODE_BADSESSIONIDINVALID);
    ck_assert_uint_eq(UA_Server_closeSession(server, NULL), UA_STATUSCODE_BADINVALIDSTATE);
    ck_assert_uint_eq(UA_Server_closeSession(server, &UA_NODEID_NULL),
                      UA_STATUSCODE_BADSESSIONIDINVALID);

    UA_QualifiedName attr = UA_QUALIFIEDNAME(1, "adminValue");
    UA_UInt32 number = 42, result = 0;
    UA_Variant value;
    UA_Variant_setScalar(&value, &number, &UA_TYPES[UA_TYPES_UINT32]);
    ck_assert_uint_eq(UA_Server_setSessionAttribute(server, NULL, attr, &value),
                      UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(UA_Server_getSessionAttribute_scalar(server, &adminId, attr,
                                                          value.type, &result),
                      UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(result, number);
    UA_Variant copy;
    ck_assert_uint_eq(UA_Server_getSessionAttributeCopy(server, NULL, attr, &copy),
                      UA_STATUSCODE_GOOD);
    ck_assert(UA_Variant_hasScalarType(&copy, value.type));
    ck_assert_uint_eq(*(UA_UInt32*)copy.data, number);
    UA_Variant_clear(&copy);
    ck_assert_uint_eq(UA_Server_deleteSessionAttribute(server, NULL, attr),
                      UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(UA_Server_getSessionAttribute(server, &adminId, attr, &copy),
                      UA_STATUSCODE_BADNOTFOUND);
#ifdef UA_ENABLE_RBAC
    UA_NodeId role = UA_NS0ID(WELLKNOWNROLE_OBSERVER);
    UA_Variant roles, out;
    UA_Variant_setArray(&roles, &role, 1, &UA_TYPES[UA_TYPES_NODEID]);
    UA_QualifiedName key = UA_QUALIFIEDNAME(0, "roles");
    ck_assert_uint_eq(UA_Server_setSessionAttribute(server, &UA_NODEID_NULL, key, &roles),
                      UA_STATUSCODE_BADSESSIONIDINVALID);
    ck_assert_uint_eq(UA_Server_setSessionAttribute(server, &localId, key, &roles),
                      UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(UA_Server_getSessionAttributeCopy(server, &localId, key, &out),
                      UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(out.arrayLength, 1);
    ck_assert(UA_NodeId_equal((UA_NodeId*)out.data, &role));
    UA_Variant_clear(&out);
#endif

    lockServer(server);
    UA_CreateSessionRequest req;
    UA_CreateSessionRequest_init(&req);
    req.requestedSessionTimeout = 1;
    UA_Session *network;
    ck_assert_uint_eq(UA_Session_create(server, NULL, &req, &network), UA_STATUSCODE_GOOD);
    UA_NodeId networkId = network->sessionId;
    ck_assert_uint_eq(UA_Server_setSessionContext(server, &networkId, &first), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(UA_Server_getSessionContext(server, &networkId, &context), UA_STATUSCODE_GOOD);
    ck_assert_ptr_eq(context, &first);
    ck_assert_uint_eq(UA_Server_setSessionContext(server, &networkId, NULL), UA_STATUSCODE_GOOD);
    cleanupSessions(server, UA_INT64_MAX);
    ck_assert_ptr_null(getSessionById(server, &networkId));
    ck_assert_uint_eq(UA_Server_getSessionContext(server, &networkId, &context),
                      UA_STATUSCODE_BADSESSIONIDINVALID);
    ck_assert_ptr_null(findSessionByToken(server, &localId));
    ck_assert_ptr_null(findSessionByToken(server, &UA_NODEID_NULL));
    unlockServer(server);

    server->config.maxSessions = 1;
    UA_NodeId other;
    ck_assert_uint_eq(UA_Server_createSession(server, NULL, NULL, &other), UA_STATUSCODE_BADTOOMANYSESSIONS);
    ck_assert_uint_eq(UA_Server_pushSession(server, &localId), UA_STATUSCODE_GOOD);
    ck_assert_ptr_eq(currentSession(server)->context, &second);
    UA_Session_updateLifetime(currentSession(server), 1, 1);
    ck_assert_int_eq(currentSession(server)->validTill, UA_INT64_MAX);
    UA_NodeClass nc;
    ck_assert_uint_eq(UA_Server_readNodeClass(server, UA_NS0ID(SERVER), &nc), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(UA_Server_closeSession(server, &localId), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(UA_Server_readNodeClass(server, UA_NS0ID(SERVER), &nc),
                      UA_STATUSCODE_BADSESSIONCLOSED);
    ck_assert_uint_eq(UA_Server_popSession(server), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(UA_Server_setSessionContext(server, &localId, NULL),
                      UA_STATUSCODE_BADSESSIONIDINVALID);
    ck_assert_uint_eq(UA_Server_setSessionContext(server, NULL, NULL), UA_STATUSCODE_GOOD);
    /* Leave this session for normal server shutdown. */
    ck_assert_uint_eq(UA_Server_createSession(server, NULL, NULL, &other), UA_STATUSCODE_GOOD);
}
END_TEST

static void
closeLocalOnCreation(UA_Server *s, UA_ApplicationNotificationType type,
                     const UA_KeyValueMap payload) {
    if(type == UA_APPLICATIONNOTIFICATIONTYPE_SESSION_CREATED) {
        const UA_NodeId *id = (const UA_NodeId*)payload.map[0].value.data;
        ck_assert_uint_eq(UA_Server_closeSession(s, id), UA_STATUSCODE_GOOD);
    }
}

static void
unexpectedLocalPluginClose(UA_Server *s, UA_AccessControl *ac,
                           const UA_NodeId *id, void *context) {
    ck_abort_msg("A local session must not invoke the network AccessControl close hook");
}

static unsigned localNotifications;

static void
observeLocalAttributes(UA_Server *s, UA_ApplicationNotificationType type,
                       const UA_KeyValueMap payload) {
    if(type != UA_APPLICATIONNOTIFICATIONTYPE_SESSION_CREATED &&
       type != UA_APPLICATIONNOTIFICATIONTYPE_SESSION_ACTIVATED)
        return;
    const UA_NodeId *id = (const UA_NodeId*)UA_KeyValueMap_getScalar(
        &payload, UA_QUALIFIEDNAME(0, "session-id"), &UA_TYPES[UA_TYPES_NODEID]);
    const UA_UInt32 *value = (const UA_UInt32*)UA_KeyValueMap_getScalar(
        &payload, UA_QUALIFIEDNAME(1, "origin"), &UA_TYPES[UA_TYPES_UINT32]);
    ck_assert_ptr_nonnull(id);
    ck_assert_ptr_nonnull(value);
    ck_assert_uint_eq(*value, 42);
    void *context = NULL;
    ck_assert_uint_eq(UA_Server_getSessionContext(s, id, &context), UA_STATUSCODE_GOOD);
    ck_assert_ptr_eq(context, &localNotifications);
    localNotifications++;
}

START_TEST(Session_invalidAttributesPreservePendingClient) {
    /* A network session waiting for ActivateSession occupies the last slot. */
    UA_Client *client = UA_Client_newForUnitTest();
    ck_assert_uint_eq(UA_Client_connectSecureChannel(client, "opc.tcp://localhost:4840"),
                      UA_STATUSCODE_GOOD);
    UA_CreateSessionResponse pending;
    ck_assert_uint_eq(createSessionRaw(client, &pending), UA_STATUSCODE_GOOD);

    (void)MUTEX_LOCK(fixtureMutex);
    server->config.maxSessions = 1;
    UA_KeyValuePair item = {0};
    item.key = UA_QUALIFIEDNAME(0, "clientDescription");
    UA_KeyValueMap attributes = {1, &item};
    UA_NodeId id = UA_NODEID_NULL;
    UA_StatusCode invalid = UA_Server_createSession(server, NULL, &attributes, &id);
    UA_Boolean noId = UA_NodeId_isNull(&id);
    void *context = NULL;
    UA_StatusCode preserved = UA_Server_getSessionContext(server, &pending.sessionId, &context);
    size_t before = server->sessionCount;

    /* A valid local session can still reclaim the pending client's slot. */
    UA_StatusCode valid = UA_Server_createSession(server, NULL, NULL, &id);
    UA_StatusCode reclaimed = UA_Server_getSessionContext(server, &pending.sessionId, &context);
    size_t after = server->sessionCount;
    (void)MUTEX_UNLOCK(fixtureMutex);
    UA_CreateSessionResponse_clear(&pending);
    UA_Client_delete(client);
    ck_assert_uint_eq(invalid, UA_STATUSCODE_BADNOTWRITABLE);
    ck_assert(noId);
    ck_assert_uint_eq(preserved, UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(before, 1);
    ck_assert_uint_eq(valid, UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(reclaimed, UA_STATUSCODE_BADSESSIONIDINVALID);
    ck_assert_uint_eq(after, 1);
}
END_TEST

START_TEST(Session_attributeErrorPrecedence) {
    UA_NodeId missing = UA_NODEID_NUMERIC(1, 12345);
    UA_QualifiedName reserved = UA_QUALIFIEDNAME(0, "clientDescription");
    UA_QualifiedName custom = UA_QUALIFIEDNAME(1, "clientDescription");
    UA_Variant value = {0};
    ck_assert_uint_eq(UA_Server_setSessionAttribute(server, &UA_NODEID_NULL, reserved, &value),
                      UA_STATUSCODE_BADSESSIONIDINVALID);
    ck_assert_uint_eq(UA_Server_setSessionAttribute(server, &missing, reserved, &value),
                      UA_STATUSCODE_BADNOTWRITABLE);
    ck_assert_uint_eq(UA_Server_deleteSessionAttribute(server, &missing, reserved),
                      UA_STATUSCODE_BADNOTWRITABLE);
    ck_assert_uint_eq(UA_Server_setSessionAttribute(server, &missing, custom, &value),
                      UA_STATUSCODE_BADSESSIONIDINVALID);
}
END_TEST

START_TEST(Session_initialAttributes) {
    UA_Server *s = UA_Server_newForUnitTest();
    localNotifications = 0;
    s->config.sessionNotificationCallback = observeLocalAttributes;
    UA_UInt32 number = 42;
    UA_KeyValuePair items[2];
    items[0].key = UA_QUALIFIEDNAME(1, "origin");
    UA_Variant_setScalar(&items[0].value, &number, &UA_TYPES[UA_TYPES_UINT32]);
    items[1] = items[0];
    items[1].key = UA_QUALIFIEDNAME(0, "clientDescription");
    UA_KeyValueMap attributes = {2, items};
    UA_NodeId id = UA_NODEID_NULL;
    ck_assert_uint_eq(UA_Server_createSession(s, NULL, &attributes, &id),
                      UA_STATUSCODE_BADNOTWRITABLE);
    ck_assert(UA_NodeId_isNull(&id));
    ck_assert_uint_eq(s->sessionCount, 0);
    ck_assert_uint_eq(s->activeSessionCount, 0);
    ck_assert_uint_eq(localNotifications, 0);

    attributes.mapSize = 1;
#ifdef UA_ENABLE_RBAC
    items[1].key = UA_QUALIFIEDNAME(0, "roles");
    attributes.mapSize = 2;
    ck_assert_uint_eq(UA_Server_createSession(s, NULL, &attributes, &id),
                      UA_STATUSCODE_BADINVALIDARGUMENT);
    UA_NodeId role = UA_NS0ID(WELLKNOWNROLE_OBSERVER);
    UA_Variant_setArray(&items[1].value, &role, 1, &UA_TYPES[UA_TYPES_NODEID]);
#endif
    ck_assert_uint_eq(UA_Server_createSession(s, &localNotifications, &attributes, &id),
                      UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(localNotifications, 2);
    number = 0;
    UA_UInt32 stored = 0;
    ck_assert_uint_eq(UA_Server_getSessionAttribute_scalar(
        s, &id, items[0].key, &UA_TYPES[UA_TYPES_UINT32], &stored), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(stored, 42);

    /* Initial attributes remain ordinary session attributes. A failed
     * replacement must leave the previous value intact. */
    UA_QualifiedName key = items[0].key;
    ck_assert_uint_eq(UA_Server_setSessionAttribute(s, &id, key, &items[0].value),
                      UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(UA_Server_setSessionAttribute(s, &id, key, NULL),
                      UA_STATUSCODE_BADINVALIDARGUMENT);
    ck_assert_uint_eq(UA_Server_getSessionAttribute_scalar(
        s, &id, key, &UA_TYPES[UA_TYPES_UINT32], &stored), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(stored, 0);
    ck_assert_uint_eq(UA_Server_deleteSessionAttribute(s, &id, key), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(UA_Server_getSessionAttribute_scalar(
        s, &id, key, &UA_TYPES[UA_TYPES_UINT32], &stored), UA_STATUSCODE_BADNOTFOUND);
#ifdef UA_ENABLE_RBAC
    UA_Variant roles;
    ck_assert_uint_eq(UA_Server_getSessionAttributeCopy(s, &id, items[1].key, &roles),
                      UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(roles.arrayLength, 1);
    ck_assert(UA_NodeId_equal(&role, (UA_NodeId*)roles.data));
    UA_Variant_clear(&roles);
#endif
    ck_assert_uint_eq(UA_Server_delete(s), UA_STATUSCODE_GOOD);
}
END_TEST

START_TEST(Session_localBeforeStartup) {
    UA_Server *s = UA_Server_newForUnitTest();
    UA_NodeId id;
    s->config.accessControl.closeSession = unexpectedLocalPluginClose;
    s->config.sessionNotificationCallback = closeLocalOnCreation;
    ck_assert_uint_eq(UA_Server_createSession(s, NULL, NULL, &id), UA_STATUSCODE_BADSESSIONCLOSED);
    s->config.sessionNotificationCallback = NULL;
    ck_assert_uint_eq(UA_Server_createSession(s, NULL, NULL, &id), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(UA_Server_delete(s), UA_STATUSCODE_GOOD);
}
END_TEST

START_TEST(Session_nestedContext) {
    UA_NodeId adminId, current;
    ck_assert_uint_eq(UA_Server_getCurrentSessionId(server, &adminId), UA_STATUSCODE_GOOD);
    ck_assert(!UA_NodeId_isNull(&adminId));
    ck_assert_uint_eq(UA_Server_pushNullSession(server), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(UA_Server_getCurrentSessionId(server, &current), UA_STATUSCODE_GOOD);
    ck_assert(UA_NodeId_isNull(&current));
    ck_assert_ptr_eq(currentSession(server), &server->nullSession);
    ck_assert_uint_eq(UA_Server_pushSession(server, NULL), UA_STATUSCODE_GOOD);
    ck_assert_ptr_eq(currentSession(server), &server->adminSession);
    ck_assert_uint_eq(UA_Server_popSession(server), UA_STATUSCODE_GOOD);
    ck_assert_ptr_eq(currentSession(server), &server->nullSession);
    /* The all-zero Guid is another OPC UA encoding of a null NodeId. */
    UA_NodeId nullGuid = UA_NODEID_GUID(0, UA_GUID_NULL);
    ck_assert_uint_eq(UA_Server_pushSession(server, &nullGuid), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(UA_Server_popSession(server), UA_STATUSCODE_GOOD);

    /* Exercise the operation below the service-level activation check. */
    nullSessionAccessChecked = false;
    UA_AccessControl saved = server->config.accessControl;
    server->config.accessControl.getUserAccessLevel = allowReadForTest;
    UA_ReadValueId read;
    UA_ReadValueId_init(&read);
    read.nodeId = UA_NS0ID(SERVER_SERVERSTATUS_STATE);
    read.attributeId = UA_ATTRIBUTEID_VALUE;
    UA_DataValue value;
    UA_DataValue_init(&value);
    ck_assert(Operation_Read(server, UA_TIMESTAMPSTORETURN_NEITHER, &read, &value, NULL));
    ck_assert_uint_eq(value.status, UA_STATUSCODE_BADUSERACCESSDENIED);
    ck_assert(!nullSessionAccessChecked);
    UA_DataValue_clear(&value);
    server->config.accessControl.getUserAccessLevel = saved.getUserAccessLevel;

    UA_NodeClass nc;
    ck_assert_uint_eq(UA_Server_readNodeClass(server, UA_NS0ID(SERVER), &nc),
                      UA_STATUSCODE_BADSESSIONIDINVALID);
    ck_assert_uint_eq(UA_Server_writeWriteMask(server, UA_NODEID_NULL, 0),
                      UA_STATUSCODE_BADSESSIONIDINVALID);
    UA_CallMethodRequest call;
    UA_CallMethodRequest_init(&call);
    UA_CallMethodResult result = UA_Server_call(server, &call);
    ck_assert_uint_eq(result.statusCode, UA_STATUSCODE_BADSESSIONIDINVALID);
    UA_CallMethodResult_clear(&result);
    for(size_t i = 1; i < UA_SESSIONSTACK_MAX; i++)
        ck_assert_uint_eq(UA_Server_pushAdminSession(server), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(UA_Server_pushAdminSession(server), UA_STATUSCODE_BADTOOMANYOPERATIONS);
    ck_assert_uint_eq(UA_Server_pushNullSession(server), UA_STATUSCODE_BADTOOMANYOPERATIONS);
    ck_assert_uint_eq(UA_Server_readNodeClass(server, UA_NS0ID(SERVER), &nc), UA_STATUSCODE_GOOD);
#ifdef UA_GENERATED_NAMESPACE_ZERO
    /* Both the write and the nested read of ShutdownReason fit on a full stack. */
    UA_LocalizedText reason = UA_LOCALIZEDTEXT("en", "Planned maintenance");
    UA_Variant valueToWrite;
    UA_Variant_setScalar(&valueToWrite, &reason, &UA_TYPES[UA_TYPES_LOCALIZEDTEXT]);
    ck_assert_uint_eq(UA_Server_writeValue(server, UA_NS0ID(SERVER_SERVERSTATUS_SHUTDOWNREASON),
                                          valueToWrite), UA_STATUSCODE_GOOD);
    UA_Variant status;
    ck_assert_uint_eq(UA_Server_readValue(server, UA_NS0ID(SERVER_SERVERSTATUS), &status),
                      UA_STATUSCODE_GOOD);
    ck_assert(UA_Variant_hasScalarType(&status, &UA_TYPES[UA_TYPES_SERVERSTATUSDATATYPE]));
    UA_ServerStatusDataType *data = (UA_ServerStatusDataType*)status.data;
    ck_assert(UA_LocalizedText_equal(&reason, &data->shutdownReason));
    UA_Variant_clear(&status);
#endif
    for(size_t i = 1; i < UA_SESSIONSTACK_MAX; i++)
        ck_assert_uint_eq(UA_Server_popSession(server), UA_STATUSCODE_GOOD);
    ck_assert_ptr_eq(currentSession(server), &server->nullSession);
    ck_assert_uint_eq(UA_Server_popSession(server), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(UA_Server_popSession(server), UA_STATUSCODE_BADINVALIDSTATE);
    UA_NodeId_clear(&current);
    UA_NodeId_clear(&adminId);
}
END_TEST

/* Each child callback inherits the outer admin push. Leaving a null push
 * behind must affect neither the next child nor the surrounding callback. */
static UA_StatusCode
nestedChildCallback(UA_NodeId child, UA_Boolean inverse, UA_NodeId ref, void *handle) {
    UA_Server *s = (UA_Server*)handle;
    ck_assert_ptr_eq(currentSession(s), &s->adminSession);
    ck_assert_uint_eq(UA_Server_popSession(s), UA_STATUSCODE_BADINVALIDSTATE);
    return UA_Server_pushNullSession(s);
}

static unsigned serviceScopesChecked;
static void
checkRestoredServiceSession(UA_Server *s, UA_ApplicationNotificationType type,
                            const UA_KeyValueMap payload) {
    if(!(type & UA_APPLICATIONNOTIFICATIONTYPE_SERVICE))
        return;
    ck_assert_ptr_eq(currentSession(s), &s->adminSession);
    const UA_NodeId *requestSession = (const UA_NodeId*)
        UA_KeyValueMap_getScalar(&payload, UA_QUALIFIEDNAME(0, "session-id"),
                                 &UA_TYPES[UA_TYPES_NODEID]);
    ck_assert_ptr_ne(requestSession, NULL);
    ck_assert(!UA_NodeId_equal(requestSession, &s->adminSession.sessionId));
    const UA_NodeId *service = (const UA_NodeId*)
        UA_KeyValueMap_getScalar(&payload, UA_QUALIFIEDNAME(0, "service-type"),
                                 &UA_TYPES[UA_TYPES_NODEID]);
    ck_assert_ptr_ne(service, NULL);
    if(UA_NodeId_equal(service, &UA_TYPES[UA_TYPES_CREATESESSIONREQUEST].typeId))
        ck_assert(UA_NodeId_isNull(requestSession));
    serviceScopesChecked++;
}

/* Check that the service-notification-callback is correctly set */
static void
serverNotificationCallback(UA_Server *server, UA_ApplicationNotificationType type,
                           const UA_KeyValueMap payload) {
    UA_assert(payload.mapSize > 0);
    UA_assert(UA_Variant_hasScalarType(&payload.map[1].value, &UA_TYPES[UA_TYPES_NODEID]));
    UA_NodeId current;
    ck_assert_uint_eq(UA_Server_getCurrentSessionId(server, &current), UA_STATUSCODE_GOOD);
    ck_assert(UA_NodeId_equal(&server->adminSession.sessionId, &current));
    UA_NodeId_clear(&current);

    ck_assert_uint_eq(UA_Server_popSession(server), UA_STATUSCODE_BADINVALIDSTATE);
    ck_assert_uint_eq(UA_Server_pushAdminSession(server), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(UA_Server_forEachChildNodeCall(server, UA_NS0ID(OBJECTSFOLDER),
                                                     nestedChildCallback, server),
                      UA_STATUSCODE_GOOD);
    ck_assert_ptr_eq(currentSession(server), &server->adminSession);
    ck_assert_uint_eq(UA_Server_popSession(server), UA_STATUSCODE_GOOD);
    ck_assert_ptr_eq(currentSession(server), &server->adminSession);

    /* Return with two pushes. The global notification must still enter as admin. */
    ck_assert_uint_eq(UA_Server_pushAdminSession(server), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(UA_Server_pushNullSession(server), UA_STATUSCODE_GOOD);
}

START_TEST(Session_notificationCallback) {
    UA_Client *client = UA_Client_newForUnitTest();
    /* Configure the notification callback */
    (void)MUTEX_LOCK(fixtureMutex);
    UA_ServerConfig *cfg = UA_Server_getConfig(server);
    serviceScopesChecked = 0;
    cfg->serviceNotificationCallback = serverNotificationCallback;
    cfg->globalNotificationCallback = checkRestoredServiceSession;
    (void)MUTEX_UNLOCK(fixtureMutex);

    UA_StatusCode retval = UA_Client_connect(client, "opc.tcp://localhost:4840");
    ck_assert_uint_eq(retval, UA_STATUSCODE_GOOD);

    /* Call a service */
    UA_Variant val;
    retval = UA_Client_readValueAttribute(client, UA_NS0ID(SERVER_SERVERSTATUS_CURRENTTIME), &val);
    ck_assert_uint_eq(retval, UA_STATUSCODE_GOOD);
    UA_Variant_clear(&val);

    /* The network callbacks ran on server_thread. This thread must be able
     * to acquire the lock again and enter the server as admin. */
    (void)MUTEX_LOCK(fixtureMutex);
    UA_NodeId id;
    ck_assert_uint_eq(UA_Server_getCurrentSessionId(server, &id), UA_STATUSCODE_GOOD);
    ck_assert(UA_NodeId_equal(&id, &server->adminSession.sessionId));
    UA_NodeId_clear(&id);
    ck_assert_uint_gt(serviceScopesChecked, 0);
    (void)MUTEX_UNLOCK(fixtureMutex);

    UA_Client_disconnect(client);
    UA_Client_delete(client);
}
END_TEST

static unsigned fullStackNotifications;
static void
checkFullStackNotification(UA_Server *s, UA_ApplicationNotificationType type,
                           const UA_KeyValueMap payload) {
    ck_assert_ptr_eq(currentSession(s), &s->adminSession);
    ck_assert_uint_eq(UA_Server_popSession(s), UA_STATUSCODE_BADINVALIDSTATE);
    ck_assert_uint_eq(UA_Server_pushNullSession(s), UA_STATUSCODE_BADTOOMANYOPERATIONS);
    fullStackNotifications++;
}

START_TEST(Session_notificationAtStackLimit) {
    for(size_t i = 0; i < UA_SESSIONSTACK_MAX; i++)
        ck_assert_uint_eq(UA_Server_pushNullSession(server), UA_STATUSCODE_GOOD);
    fullStackNotifications = 0;
    server->config.sessionNotificationCallback = checkFullStackNotification;
    UA_NodeId id;
    ck_assert_uint_eq(UA_Server_createSession(server, NULL, NULL, &id), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(fullStackNotifications, 2); /* Created and activated */
    ck_assert_ptr_eq(currentSession(server), &server->nullSession);
    server->config.sessionNotificationCallback = NULL;
    for(size_t i = 0; i < UA_SESSIONSTACK_MAX; i++)
        ck_assert_uint_eq(UA_Server_popSession(server), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(UA_Server_closeSession(server, &id), UA_STATUSCODE_GOOD);
    UA_NodeId_clear(&id);
}
END_TEST

static UA_Boolean closeSessionAtServiceBegin;
static UA_StatusCode closeSessionAtServiceBeginResult;

static void
closeSessionServiceNotification(UA_Server *server_,
                                UA_ApplicationNotificationType type,
                                const UA_KeyValueMap payload) {
    if(type != UA_APPLICATIONNOTIFICATIONTYPE_SERVICE_BEGIN ||
       !closeSessionAtServiceBegin)
        return;

    closeSessionAtServiceBegin = false;
    const UA_NodeId *sessionId = (const UA_NodeId*)payload.map[1].value.data;
    ck_assert_uint_eq(UA_Server_pushSession(server_, sessionId), UA_STATUSCODE_GOOD);
    closeSessionAtServiceBeginResult = UA_Server_closeSession(server_, sessionId);
    UA_NodeClass nc;
    ck_assert_uint_eq(UA_Server_readNodeClass(server_, UA_NS0ID(SERVER), &nc),
                      UA_STATUSCODE_BADSESSIONCLOSED);
    ck_assert_uint_eq(UA_Server_writeWriteMask(server_, UA_NODEID_NULL, 0),
                      UA_STATUSCODE_BADSESSIONCLOSED);
    UA_CallMethodRequest call;
    UA_CallMethodRequest_init(&call);
    UA_CallMethodResult result = UA_Server_call(server_, &call);
    ck_assert_uint_eq(result.statusCode, UA_STATUSCODE_BADSESSIONCLOSED);
    UA_CallMethodResult_clear(&result);
    /* Callback return pops the closed session and resumes its cleanup. */
}

START_TEST(Session_serviceBeginCallbackClosesCurrentSession) {
    UA_Client *client = UA_Client_newForUnitTest();
    ck_assert_uint_eq(UA_Client_connect(client, "opc.tcp://localhost:4840"),
                      UA_STATUSCODE_GOOD);

    (void)MUTEX_LOCK(fixtureMutex);
    UA_ServerConfig *cfg = UA_Server_getConfig(server);
    cfg->serviceNotificationCallback = closeSessionServiceNotification;
    closeSessionAtServiceBeginResult = UA_STATUSCODE_BADUNEXPECTEDERROR;
    closeSessionAtServiceBegin = true;
    (void)MUTEX_UNLOCK(fixtureMutex);

    UA_Variant value;
    UA_Variant_init(&value);
    UA_StatusCode result = UA_Client_readValueAttribute(
        client, UA_NS0ID(SERVER_SERVERSTATUS_CURRENTTIME), &value);
    UA_Variant_clear(&value);

    (void)MUTEX_LOCK(fixtureMutex);
    UA_StatusCode closeResult = closeSessionAtServiceBeginResult;
    cfg->serviceNotificationCallback = NULL;
    (void)MUTEX_UNLOCK(fixtureMutex);
    ck_assert_uint_eq(closeResult, UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(result, UA_STATUSCODE_BADSESSIONCLOSED);

    UA_Client_disconnect(client);
    UA_Client_delete(client);
}
END_TEST

static void (*originalAccessControlCloseSession)(
    UA_Server*, UA_AccessControl*, const UA_NodeId*, void*);
static UA_StatusCode reentrantAccessControlCloseResult;

static void
reentrantAccessControlCloseSession(UA_Server *server_, UA_AccessControl *ac,
                                   const UA_NodeId *sessionId,
                                   void *sessionContext) {
    reentrantAccessControlCloseResult =
        UA_Server_closeSession(server_, sessionId);
    originalAccessControlCloseSession(server_, ac, sessionId, sessionContext);
}

START_TEST(Session_accessControlCloseSessionIsReentrant) {
    UA_Client *client = UA_Client_newForUnitTest();
    ck_assert_uint_eq(UA_Client_connect(client, "opc.tcp://localhost:4840"),
                      UA_STATUSCODE_GOOD);

    (void)MUTEX_LOCK(fixtureMutex);
    UA_ServerConfig *cfg = UA_Server_getConfig(server);
    originalAccessControlCloseSession = cfg->accessControl.closeSession;
    cfg->accessControl.closeSession = reentrantAccessControlCloseSession;
    reentrantAccessControlCloseResult = UA_STATUSCODE_BADUNEXPECTEDERROR;
    (void)MUTEX_UNLOCK(fixtureMutex);

    UA_Client_disconnect(client);
    processDelayedServerCallbacks();

    (void)MUTEX_LOCK(fixtureMutex);
    UA_StatusCode closeResult = reentrantAccessControlCloseResult;
    cfg->accessControl.closeSession = originalAccessControlCloseSession;
    (void)MUTEX_UNLOCK(fixtureMutex);
    ck_assert_uint_eq(closeResult, UA_STATUSCODE_BADSESSIONIDINVALID);
    UA_Client_delete(client);
}
END_TEST

static UA_Boolean closeAtSessionNotification;
static UA_ApplicationNotificationType sessionNotificationToClose;
static UA_StatusCode sessionNotificationCloseResult;

static void
closeFromSessionNotification(UA_Server *server_,
                             UA_ApplicationNotificationType type,
                             const UA_KeyValueMap payload) {
    if(!closeAtSessionNotification || type != sessionNotificationToClose)
        return;
    closeAtSessionNotification = false;
    const UA_NodeId *sessionId = (const UA_NodeId*)payload.map[0].value.data;
    ck_assert_ptr_eq(currentSession(server_), &server_->adminSession);
    sessionNotificationCloseResult =
        UA_Server_closeSession(server_, sessionId);
}

START_TEST(Session_createdNotificationCloseReturnsSessionClosed) {
    UA_Client *client = UA_Client_newForUnitTest();
    ck_assert_uint_eq(UA_Client_connectSecureChannel(
        client, "opc.tcp://localhost:4840"), UA_STATUSCODE_GOOD);

    (void)MUTEX_LOCK(fixtureMutex);
    UA_ServerConfig *cfg = UA_Server_getConfig(server);
    cfg->sessionNotificationCallback = closeFromSessionNotification;
    closeAtSessionNotification = true;
    sessionNotificationToClose = UA_APPLICATIONNOTIFICATIONTYPE_SESSION_CREATED;
    sessionNotificationCloseResult = UA_STATUSCODE_BADUNEXPECTEDERROR;
    (void)MUTEX_UNLOCK(fixtureMutex);

    UA_CreateSessionResponse response;
    UA_StatusCode result = createSessionRaw(client, &response);
    (void)MUTEX_LOCK(fixtureMutex);
    UA_StatusCode closeResult = sessionNotificationCloseResult;
    cfg->sessionNotificationCallback = NULL;
    (void)MUTEX_UNLOCK(fixtureMutex);
    ck_assert_uint_eq(closeResult, UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(result, UA_STATUSCODE_BADSESSIONCLOSED);

    UA_CreateSessionResponse_clear(&response);
    UA_Client_disconnect(client);
    UA_Client_delete(client);
}
END_TEST

START_TEST(Session_activatedNotificationCloseReturnsSessionClosed) {
    UA_Client *client = UA_Client_newForUnitTest();
    ck_assert_uint_eq(UA_Client_connectSecureChannel(
        client, "opc.tcp://localhost:4840"), UA_STATUSCODE_GOOD);

    UA_CreateSessionResponse createResponse;
    ck_assert_uint_eq(createSessionRaw(client, &createResponse),
                      UA_STATUSCODE_GOOD);
    UA_NodeId_copy(&createResponse.authenticationToken,
                   &client->authenticationToken);

    (void)MUTEX_LOCK(fixtureMutex);
    UA_ServerConfig *cfg = UA_Server_getConfig(server);
    cfg->sessionNotificationCallback = closeFromSessionNotification;
    closeAtSessionNotification = true;
    sessionNotificationToClose = UA_APPLICATIONNOTIFICATIONTYPE_SESSION_ACTIVATED;
    sessionNotificationCloseResult = UA_STATUSCODE_BADUNEXPECTEDERROR;
    (void)MUTEX_UNLOCK(fixtureMutex);

    ck_assert_uint_eq(activateSessionRaw(client),
                      UA_STATUSCODE_BADSESSIONCLOSED);
    (void)MUTEX_LOCK(fixtureMutex);
    UA_StatusCode closeResult = sessionNotificationCloseResult;
    cfg->sessionNotificationCallback = NULL;
    (void)MUTEX_UNLOCK(fixtureMutex);
    ck_assert_uint_eq(closeResult, UA_STATUSCODE_GOOD);
    UA_CreateSessionResponse_clear(&createResponse);
    UA_Client_disconnect(client);
    UA_Client_delete(client);
}
END_TEST

static UA_StatusCode (*originalAccessControlActivateSession)(
    UA_Server*, UA_AccessControl*, const UA_EndpointDescription*,
    const UA_ByteString*, const UA_NodeId*, const UA_ExtensionObject*, void**);
static UA_StatusCode accessControlActivateCloseResult;

static UA_StatusCode
closeFromAccessControlActivateSession(
    UA_Server *server_, UA_AccessControl *ac,
    const UA_EndpointDescription *endpoint,
    const UA_ByteString *remoteCertificate, const UA_NodeId *sessionId,
    const UA_ExtensionObject *identityToken, void **sessionContext) {
    UA_StatusCode result = originalAccessControlActivateSession(
        server_, ac, endpoint, remoteCertificate, sessionId, identityToken,
        sessionContext);
    if(result == UA_STATUSCODE_GOOD)
        accessControlActivateCloseResult =
            UA_Server_closeSession(server_, sessionId);
    return result;
}

START_TEST(Session_accessControlActivateCloseReturnsSessionClosed) {
    UA_Client *client = UA_Client_newForUnitTest();
    ck_assert_uint_eq(UA_Client_connectSecureChannel(
        client, "opc.tcp://localhost:4840"), UA_STATUSCODE_GOOD);

    UA_CreateSessionResponse createResponse;
    ck_assert_uint_eq(createSessionRaw(client, &createResponse),
                      UA_STATUSCODE_GOOD);
    UA_NodeId_copy(&createResponse.authenticationToken,
                   &client->authenticationToken);

    (void)MUTEX_LOCK(fixtureMutex);
    UA_ServerConfig *cfg = UA_Server_getConfig(server);
    originalAccessControlActivateSession = cfg->accessControl.activateSession;
    cfg->accessControl.activateSession = closeFromAccessControlActivateSession;
    accessControlActivateCloseResult = UA_STATUSCODE_BADUNEXPECTEDERROR;
    (void)MUTEX_UNLOCK(fixtureMutex);

    ck_assert_uint_eq(activateSessionRaw(client),
                      UA_STATUSCODE_BADSESSIONCLOSED);
    (void)MUTEX_LOCK(fixtureMutex);
    UA_StatusCode closeResult = accessControlActivateCloseResult;
    cfg->accessControl.activateSession = originalAccessControlActivateSession;
    (void)MUTEX_UNLOCK(fixtureMutex);
    ck_assert_uint_eq(closeResult, UA_STATUSCODE_GOOD);
    UA_CreateSessionResponse_clear(&createResponse);
    UA_Client_disconnect(client);
    UA_Client_delete(client);
}
END_TEST

static UA_Byte (*originalAccessControlGetUserAccessLevel)(
    UA_Server*, UA_AccessControl*, const UA_NodeId*, void*,
    const UA_NodeId*, void*);
static void (*originalDeferredAccessControlCloseSession)(
    UA_Server*, UA_AccessControl*, const UA_NodeId*, void*);
static UA_Boolean closeAtUserAccessLevel;
static UA_Boolean accessControlCloseWasDeferred;
static size_t userAccessLevelCalls;
static size_t deferredAccessControlCloseCalls;
static UA_StatusCode userAccessLevelCloseResult;

static void
observeDeferredAccessControlClose(UA_Server *server_, UA_AccessControl *ac,
                                  const UA_NodeId *sessionId,
                                  void *sessionContext) {
    deferredAccessControlCloseCalls++;
    originalDeferredAccessControlCloseSession(server_, ac, sessionId,
                                              sessionContext);
}

static UA_Byte
closeFromGetUserAccessLevel(UA_Server *server_, UA_AccessControl *ac,
                            const UA_NodeId *sessionId, void *sessionContext,
                            const UA_NodeId *nodeId, void *nodeContext) {
    userAccessLevelCalls++;
    if(closeAtUserAccessLevel) {
        closeAtUserAccessLevel = false;
        userAccessLevelCloseResult =
            UA_Server_closeSession(server_, sessionId);
        accessControlCloseWasDeferred =
            (deferredAccessControlCloseCalls == 0);
    }
    return originalAccessControlGetUserAccessLevel(
        server_, ac, sessionId, sessionContext, nodeId, nodeContext);
}

START_TEST(Session_accessControlCloseStopsMultiReadAndDefersContextClose) {
    UA_Client *client = UA_Client_newForUnitTest();
    ck_assert_uint_eq(UA_Client_connect(client, "opc.tcp://localhost:4840"),
                      UA_STATUSCODE_GOOD);

    (void)MUTEX_LOCK(fixtureMutex);
    UA_ServerConfig *cfg = UA_Server_getConfig(server);
    originalAccessControlGetUserAccessLevel =
        cfg->accessControl.getUserAccessLevel;
    originalDeferredAccessControlCloseSession =
        cfg->accessControl.closeSession;
    cfg->accessControl.getUserAccessLevel = closeFromGetUserAccessLevel;
    cfg->accessControl.closeSession = observeDeferredAccessControlClose;
    closeAtUserAccessLevel = true;
    accessControlCloseWasDeferred = false;
    userAccessLevelCalls = 0;
    deferredAccessControlCloseCalls = 0;
    userAccessLevelCloseResult = UA_STATUSCODE_BADUNEXPECTEDERROR;
    (void)MUTEX_UNLOCK(fixtureMutex);

    UA_ReadRequest request;
    UA_ReadRequest_init(&request);
    UA_ReadValueId items[2];
    UA_ReadValueId_init(&items[0]);
    UA_ReadValueId_init(&items[1]);
    items[0].nodeId = UA_NS0ID(SERVER_SERVERSTATUS_CURRENTTIME);
    items[1].nodeId = UA_NS0ID(SERVER_SERVERSTATUS_CURRENTTIME);
    items[0].attributeId = UA_ATTRIBUTEID_VALUE;
    items[1].attributeId = UA_ATTRIBUTEID_VALUE;
    request.nodesToRead = items;
    request.nodesToReadSize = 2;

    UA_ReadResponse response = UA_Client_Service_read(client, request);
    processDelayedServerCallbacks();
    (void)MUTEX_LOCK(fixtureMutex);
    UA_StatusCode closeResult = userAccessLevelCloseResult;
    UA_Boolean wasDeferred = accessControlCloseWasDeferred;
    size_t accessCalls = userAccessLevelCalls;
    size_t closeCalls = deferredAccessControlCloseCalls;
    cfg->accessControl.getUserAccessLevel = originalAccessControlGetUserAccessLevel;
    cfg->accessControl.closeSession = originalDeferredAccessControlCloseSession;
    (void)MUTEX_UNLOCK(fixtureMutex);
    ck_assert_uint_eq(closeResult, UA_STATUSCODE_GOOD);
    ck_assert(wasDeferred);
    ck_assert_uint_eq(accessCalls, 1);
    ck_assert_uint_eq(response.responseHeader.serviceResult,
                      UA_STATUSCODE_BADSESSIONCLOSED);

    ck_assert_uint_eq(closeCalls, 1);
    request.nodesToRead = NULL;
    request.nodesToReadSize = 0;
    UA_ReadResponse_clear(&response);
    UA_Client_disconnect(client);
    UA_Client_delete(client);
}
END_TEST

/* TCP and WebSocket both use the UACP SecureChannel teardown below. */
START_TEST(Session_closedAttachedSessionDoesNotStallUacpTeardown) {
    UA_Client *client = UA_Client_newForUnitTest();
    ck_assert_uint_eq(UA_Client_connectSecureChannel(
        client, "opc.tcp://localhost:4840"), UA_STATUSCODE_GOOD);

    UA_CreateSessionResponse createResponse;
    ck_assert_uint_eq(createSessionRaw(client, &createResponse),
                      UA_STATUSCODE_GOOD);

    (void)MUTEX_LOCK(fixtureMutex);
    lockServer(server);
    UA_Session *session = getSessionById(server, &createResponse.sessionId);
    unlockServer(server);
    (void)MUTEX_UNLOCK(fixtureMutex);
    ck_assert_ptr_nonnull(session);

    /* Hold the fixture lock so the server cannot process the disconnect before
     * the client returns. Client-side completion does not imply server-side
     * teardown. Drive the server explicitly, also in single-threaded builds. */
    (void)MUTEX_LOCK(fixtureMutex);
    session->state = UA_SESSIONSTATE_CLOSED;
    UA_Client_disconnect(client);
    for(size_t i = 0; i < 20 && session->channel; i++)
        UA_Server_run_iterate(server, true);
    UA_Boolean detached = (session->channel == NULL);

    /* Restore the synthetic state and release all locks before asserting, so
     * fixture cleanup can still run when the regression fails. */
    session->state = UA_SESSIONSTATE_CREATED;
    UA_StatusCode closeResult =
        UA_Server_closeSession(server, &createResponse.sessionId);
    (void)MUTEX_UNLOCK(fixtureMutex);

    UA_CreateSessionResponse_clear(&createResponse);
    UA_Client_delete(client);
    ck_assert(detached);
    ck_assert_uint_eq(closeResult, UA_STATUSCODE_GOOD);
}
END_TEST

START_TEST(Session_builtinAttributes) {
    UA_NodeId id;
    ck_assert_uint_eq(UA_Server_createSession(server, NULL, NULL, &id), UA_STATUSCODE_GOOD);
    static const struct {
        UA_QualifiedName key;
        const UA_DataType *type;
        UA_Boolean array;
    } readOnly[] = {
        {{0, UA_STRING_STATIC("localeIds")}, &UA_TYPES[UA_TYPES_STRING], true},
        {{0, UA_STRING_STATIC("clientDescription")}, &UA_TYPES[UA_TYPES_APPLICATIONDESCRIPTION], false},
        {{0, UA_STRING_STATIC("sessionName")}, &UA_TYPES[UA_TYPES_STRING], false},
        {{0, UA_STRING_STATIC("clientUserId")}, &UA_TYPES[UA_TYPES_STRING], false},
        {{0, UA_STRING_STATIC("secureChannelId")}, &UA_TYPES[UA_TYPES_UINT32], false}
    };
    UA_Variant value;
    for(size_t i = 0; i < sizeof(readOnly) / sizeof(readOnly[0]); i++) {
        UA_QualifiedName key = readOnly[i].key;
        ck_assert_uint_eq(UA_Server_getSessionAttributeCopy(server, &id, key, &value),
                          UA_STATUSCODE_GOOD);
        ck_assert_ptr_eq(value.type, readOnly[i].type);
        ck_assert_int_eq(UA_Variant_isScalar(&value), !readOnly[i].array);
        ck_assert_uint_eq(UA_Server_setSessionAttribute(server, &id, key, &value),
                          UA_STATUSCODE_BADNOTWRITABLE);
        ck_assert_uint_eq(UA_Server_deleteSessionAttribute(server, &id, key),
                          UA_STATUSCODE_BADNOTWRITABLE);
        UA_Variant_clear(&value);
    }

    /* Names in other namespaces and plugin attributes use the key-value map. */
    static const UA_QualifiedName writable[] = {
        {1, UA_STRING_STATIC("localeIds")},
        {0, UA_STRING_STATIC("channelSecurityPolicyUri")},
#ifndef UA_ENABLE_RBAC
        {0, UA_STRING_STATIC("roles")},
#endif
    };
    UA_String str = UA_STRING("test");
    UA_Variant_setScalar(&value, &str, &UA_TYPES[UA_TYPES_STRING]);
    for(size_t i = 0; i < sizeof(writable) / sizeof(writable[0]); i++) {
        UA_Variant out;
        ck_assert_uint_eq(UA_Server_setSessionAttribute(server, &id, writable[i], &value),
                          UA_STATUSCODE_GOOD);
        ck_assert_uint_eq(UA_Server_getSessionAttributeCopy(server, &id, writable[i], &out),
                          UA_STATUSCODE_GOOD);
        ck_assert(UA_Variant_hasScalarType(&out, &UA_TYPES[UA_TYPES_STRING]));
        ck_assert(UA_String_equal((UA_String*)out.data, &str));
        UA_Variant_clear(&out);
        ck_assert_uint_eq(UA_Server_deleteSessionAttribute(server, &id, writable[i]),
                          UA_STATUSCODE_GOOD);
        ck_assert_uint_eq(UA_Server_getSessionAttributeCopy(server, &id, writable[i], &out),
                          UA_STATUSCODE_BADNOTFOUND);
    }
    ck_assert_uint_eq(UA_Server_closeSession(server, &id), UA_STATUSCODE_GOOD);
    UA_NodeId_clear(&id);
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

static UA_StatusCode
closeSessionRaw(UA_Client *client) {
    UA_CloseSessionRequest request;
    UA_CloseSessionRequest_init(&request);
    UA_CloseSessionResponse response;
    UA_CloseSessionResponse_init(&response);
    __UA_Client_Service(client, &request, &UA_TYPES[UA_TYPES_CLOSESESSIONREQUEST],
                        &response, &UA_TYPES[UA_TYPES_CLOSESESSIONRESPONSE]);
    UA_StatusCode result = response.responseHeader.serviceResult;
    UA_CloseSessionResponse_clear(&response);
    return result;
}

START_TEST(Session_closeSession_secureChannel_mismatch) {
    /* CloseSession with the AuthenticationToken of a Session that is bound to
     * another SecureChannel is rejected with Bad_SessionIdInvalid (Part 4,
     * 5.7.4.3), both before and after activation. The Session stays alive. */
    UA_Client *other = UA_Client_newForUnitTest();
    ck_assert_uint_eq(UA_Client_connectSecureChannel(other, "opc.tcp://localhost:4840"),
                      UA_STATUSCODE_GOOD);

    /* Not activated */
    UA_Client *client = UA_Client_newForUnitTest();
    ck_assert_uint_eq(UA_Client_connectSecureChannel(client, "opc.tcp://localhost:4840"),
                      UA_STATUSCODE_GOOD);
    UA_CreateSessionResponse createRes;
    ck_assert_uint_eq(createSessionRaw(client, &createRes), UA_STATUSCODE_GOOD);
    UA_NodeId_copy(&createRes.authenticationToken, &other->authenticationToken);
    ck_assert_uint_eq(closeSessionRaw(other), UA_STATUSCODE_BADSESSIONIDINVALID);
    UA_NodeId_copy(&createRes.authenticationToken, &client->authenticationToken);
    ck_assert_uint_eq(closeSessionRaw(client), UA_STATUSCODE_GOOD);
    UA_CreateSessionResponse_clear(&createRes);
    UA_Client_disconnect(client);
    UA_Client_delete(client);

    /* Activated */
    client = UA_Client_newForUnitTest();
    ck_assert_uint_eq(UA_Client_connect(client, "opc.tcp://localhost:4840"),
                      UA_STATUSCODE_GOOD);
    UA_NodeId_clear(&other->authenticationToken);
    UA_NodeId_copy(&client->authenticationToken, &other->authenticationToken);
    ck_assert_uint_eq(closeSessionRaw(other), UA_STATUSCODE_BADSESSIONIDINVALID);
    UA_Variant value;
    UA_Variant_init(&value);
    ck_assert_uint_eq(UA_Client_readValueAttribute(
        client, UA_NODEID_NUMERIC(0, UA_NS0ID_SERVER_SERVERSTATUS_STATE), &value),
        UA_STATUSCODE_GOOD);
    UA_Variant_clear(&value);
    UA_Client_disconnect(client);
    UA_Client_delete(client);

    UA_Client_disconnect(other);
    UA_Client_delete(other);
} END_TEST

/* Session restart after timeout handled by client reconnection logic */

static Suite* testSuite_Session(void) {
    Suite *s = suite_create("Session");
    TCase *tc_session = tcase_create("Core");
    tcase_add_checked_fixture(tc_session, setup, teardown);
    TCase *tc_local = tcase_create("Local");
    tcase_add_checked_fixture(tc_local, setupLocal, teardownLocal);
    tcase_add_test(tc_session, Session_close_before_activate);
    tcase_add_test(tc_local, Session_init_ShallWork);
    tcase_add_test(tc_local, Session_updateLifetime_ShallWork);
    tcase_add_test(tc_local, Session_localLifetimeAndContext);
    tcase_add_test(tc_local, Session_initialAttributes);
    tcase_add_test(tc_local, Session_attributeErrorPrecedence);
    tcase_add_test(tc_session, Session_invalidAttributesPreservePendingClient);
    tcase_add_test(tc_local, Session_localBeforeStartup);
    tcase_add_test(tc_local, Session_nestedContext);
    tcase_add_test(tc_session, Session_ignoreCertificate_policyNone);
    tcase_add_test(tc_session, Session_notificationCallback);
    tcase_add_test(tc_local, Session_notificationAtStackLimit);
    tcase_add_test(tc_session,
                   Session_shutdownCleansSessionBeforeStopped);
    tcase_add_test(tc_session, Session_serviceBeginCallbackClosesCurrentSession);
    tcase_add_test(tc_session, Session_accessControlCloseSessionIsReentrant);
    tcase_add_test(tc_session, Session_createdNotificationCloseReturnsSessionClosed);
    tcase_add_test(tc_session, Session_activatedNotificationCloseReturnsSessionClosed);
    tcase_add_test(tc_session, Session_accessControlActivateCloseReturnsSessionClosed);
    tcase_add_test(tc_session, Session_accessControlCloseStopsMultiReadAndDefersContextClose);
    tcase_add_test(tc_session,
                   Session_closedAttachedSessionDoesNotStallUacpTeardown);
    tcase_add_test(tc_local, Session_builtinAttributes);

    TCase *tc_session_ext = tcase_create("Extended");
    tcase_add_test(tc_session_ext, Session_setSessionAttribute_ShallWork);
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
    tcase_add_test(tc_session_ext, Session_closeSession_secureChannel_mismatch);

    suite_add_tcase(s, tc_local);
    suite_add_tcase(s, tc_session);
    suite_add_tcase(s, tc_session_ext);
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
