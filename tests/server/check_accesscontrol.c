/* This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/. */

#include <open62541/client.h>
#include <open62541/client_config_default.h>
#include <open62541/client_highlevel.h>
#include <open62541/plugin/accesscontrol_default.h>
#include <open62541/server.h>
#include <open62541/server_config_default.h>
#include <open62541/types.h>

#include "server/ua_server_internal.h"

#include <stdlib.h>
#include <check.h>

#include "test_helpers.h"
#include "thread_wrapper.h"

static UA_Server *server;
static UA_Boolean running;
static THREAD_HANDLE server_thread;

static const size_t usernamePasswordsSize = 2;
static UA_UsernamePasswordLogin usernamePasswords[2] = {
    {UA_STRING_STATIC("user1"), UA_STRING_STATIC("password")},
    {UA_STRING_STATIC("user2"), UA_STRING_STATIC("password1")}};

THREAD_CALLBACK(serverloop) {
    while(running)
        UA_Server_run_iterate(server, true);
    return 0;
}

static void setup(void) {
    running = true;
    server = UA_Server_newForUnitTest();
    ck_assert(server != NULL);

    UA_ServerConfig *sc = UA_Server_getConfig(server);
    sc->allowNonePolicyPassword = true;

    /* Instatiate a new AccessControl plugin that knows username/pw */
    UA_ServerConfig *config = UA_Server_getConfig(server);
    UA_SecurityPolicy *sp = &config->securityPolicies[config->securityPoliciesSize-1];
    UA_AccessControl_default(config, true, &sp->policyUri,
                             usernamePasswordsSize, usernamePasswords);

    UA_Server_run_startup(server);
    THREAD_CREATE(server_thread, serverloop);
}

static void teardown(void) {
    running = false;
    THREAD_JOIN(server_thread);
    UA_Server_run_shutdown(server);
    UA_Server_delete(server);
}

/* UserTokenPolicies configured manually on the endpoint are served to the
 * client as they are, without the SecurityMode/SecurityPolicy postfix that
 * the server otherwise appends. ActivateSession must still match them. */
static void setupManualTokenPolicies(void) {
    running = true;
    server = UA_Server_newForUnitTest();
    ck_assert(server != NULL);

    UA_ServerConfig *config = UA_Server_getConfig(server);
    config->allowNonePolicyPassword = true;
    UA_SecurityPolicy *sp = &config->securityPolicies[config->securityPoliciesSize-1];
    UA_AccessControl_default(config, true, &sp->policyUri,
                             usernamePasswordsSize, usernamePasswords);

    for(size_t i = 0; i < config->endpointsSize; i++) {
        UA_EndpointDescription *ed = &config->endpoints[i];
        UA_StatusCode res =
            UA_Array_copy(config->accessControl.userTokenPolicies,
                          config->accessControl.userTokenPoliciesSize,
                          (void**)&ed->userIdentityTokens,
                          &UA_TYPES[UA_TYPES_USERTOKENPOLICY]);
        ck_assert_uint_eq(res, UA_STATUSCODE_GOOD);
        ed->userIdentityTokensSize = config->accessControl.userTokenPoliciesSize;
    }

    UA_Server_run_startup(server);
    THREAD_CREATE(server_thread, serverloop);
}

START_TEST(Client_anonymous) {
    UA_Client *client = UA_Client_newForUnitTest();
    UA_StatusCode retval = UA_Client_connect(client, "opc.tcp://localhost:4840");

    ck_assert_uint_eq(retval, UA_STATUSCODE_GOOD);

    UA_Client_disconnect(client);
    UA_Client_delete(client);
} END_TEST

START_TEST(Client_user_pass_ok) {
    UA_Client *client = UA_Client_newForUnitTest();
    UA_StatusCode retval =
        UA_Client_connectUsername(client, "opc.tcp://localhost:4840", "user1", "password");
    ck_assert_uint_eq(retval, UA_STATUSCODE_GOOD);
    UA_Client_disconnect(client);
    UA_Client_delete(client);
} END_TEST

START_TEST(Client_user_fail) {
    UA_Client *client = UA_Client_newForUnitTest();
    UA_StatusCode retval =
        UA_Client_connectUsername(client, "opc.tcp://localhost:4840", "user0", "password");
    ck_assert_uint_eq(retval, UA_STATUSCODE_BADUSERACCESSDENIED);
    UA_Client_disconnect(client);
    UA_Client_delete(client);
} END_TEST

START_TEST(Client_user_pass_manualTokenPolicies) {
    UA_Client *client = UA_Client_newForUnitTest();
    UA_StatusCode retval =
        UA_Client_connectUsername(client, "opc.tcp://localhost:4840", "user1", "password");
    ck_assert_uint_eq(retval, UA_STATUSCODE_GOOD);
    UA_Client_disconnect(client);
    UA_Client_delete(client);
} END_TEST

START_TEST(Client_pass_fail) {
    UA_Client *client = UA_Client_newForUnitTest();
    UA_StatusCode retval =
        UA_Client_connectUsername(client, "opc.tcp://localhost:4840", "user1", "secret");
    ck_assert_uint_eq(retval, UA_STATUSCODE_BADUSERACCESSDENIED);
    UA_Client_disconnect(client);
    UA_Client_delete(client);
} END_TEST

static UA_Boolean
allowBrowseNode(UA_Server *s, UA_AccessControl *ac,
                const UA_NodeId *sessionId, void *sessionContext,
                const UA_NodeId *nodeId, void *nodeContext) {
    UA_LOCK_ASSERT(&s->serviceMutex);
    UA_Variant attribute;
    UA_Variant_init(&attribute);
    UA_Server_getSessionAttribute(s, sessionId,
                                  UA_QUALIFIEDNAME(0, "my_custom_attribute"),
                                  &attribute);
    return true;
}

static UA_Boolean
denyTestNodeBrowse(UA_Server *s, UA_AccessControl *ac,
                   const UA_NodeId *sessionId, void *sessionContext,
                   const UA_NodeId *nodeId, void *nodeContext) {
    (void)s;
    (void)ac;
    (void)sessionId;
    (void)sessionContext;
    (void)nodeContext;
    const UA_NodeId denied = UA_NODEID_NUMERIC(1, 5001);
    return !UA_NodeId_equal(nodeId, &denied);
}

static void setCustomAccessControl(UA_ServerConfig* config) {
    UA_Boolean allowAnonymous = true;
    UA_AccessControl_default(config, allowAnonymous, NULL, 0, NULL);
    config->accessControl.allowBrowseNode = allowBrowseNode;
}

START_TEST(Server_sessionParameter) {
    server = UA_Server_newForUnitTest();
    UA_ServerConfig *config = UA_Server_getConfig(server);
    setCustomAccessControl(config);
    UA_Server_run_startup(server);

    running = true;
    THREAD_CREATE(server_thread, serverloop);

    UA_Client *client = UA_Client_newForUnitTest();
    UA_StatusCode retval = UA_Client_connect(client, "opc.tcp://localhost:4840");

    ck_assert_uint_eq(retval, UA_STATUSCODE_GOOD);

    UA_BrowseDescription bd;
    UA_BrowseDescription_init(&bd);
    bd.nodeId = UA_NODEID_NUMERIC(0, UA_NS0ID_SERVER);
    bd.browseDirection = UA_BROWSEDIRECTION_BOTH;
    bd.includeSubtypes = true;
    bd.referenceTypeId = UA_NODEID_NUMERIC(0, UA_NS0ID_HIERARCHICALREFERENCES);

    UA_BrowseRequest request;
    UA_BrowseRequest_init(&request);
    request.nodesToBrowse = &bd;
    request.nodesToBrowseSize = 1;

    UA_BrowseResponse br = UA_Client_Service_browse(client, request);
    UA_assert(br.resultsSize == 1);
    UA_assert(br.results[0].referencesSize > 0);
    UA_assert(br.results[0].statusCode == UA_STATUSCODE_GOOD);
    UA_BrowseResponse_clear(&br);

    /* TranslateBrowsePaths invokes allowBrowseNode for both intermediate and
     * terminal targets. The callback must run with the same server locking as
     * the Browse service above. */
    UA_RelativePathElement elem;
    UA_RelativePathElement_init(&elem);
    elem.referenceTypeId = UA_NODEID_NUMERIC(0, UA_NS0ID_ORGANIZES);
    elem.targetName = UA_QUALIFIEDNAME(0, "Server");

    UA_BrowsePath path;
    UA_BrowsePath_init(&path);
    path.startingNode = UA_NODEID_NUMERIC(0, UA_NS0ID_OBJECTSFOLDER);
    path.relativePath.elements = &elem;
    path.relativePath.elementsSize = 1;

    UA_TranslateBrowsePathsToNodeIdsRequest translateRequest;
    UA_TranslateBrowsePathsToNodeIdsRequest_init(&translateRequest);
    translateRequest.browsePaths = &path;
    translateRequest.browsePathsSize = 1;

    UA_TranslateBrowsePathsToNodeIdsResponse translateResponse =
        UA_Client_Service_translateBrowsePathsToNodeIds(client, translateRequest);
    ck_assert_uint_eq(translateResponse.responseHeader.serviceResult,
                      UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(translateResponse.resultsSize, 1);
    ck_assert_uint_eq(translateResponse.results[0].statusCode,
                      UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(translateResponse.results[0].targetsSize, 1);
    UA_NodeId *targetId =
        &translateResponse.results[0].targets[0].targetId.nodeId;
    ck_assert_uint_eq(targetId->namespaceIndex, 0);
    ck_assert_uint_eq(targetId->identifierType, UA_NODEIDTYPE_NUMERIC);
    ck_assert_uint_eq(targetId->identifier.numeric, UA_NS0ID_SERVER);
    UA_TranslateBrowsePathsToNodeIdsResponse_clear(&translateResponse);

    UA_Client_disconnect(client);
    UA_Client_delete(client);

    running = false;
    THREAD_JOIN(server_thread);
    UA_Server_run_shutdown(server);
    UA_Server_delete(server);
} END_TEST

static UA_Byte
customGetUserAccessLevel(UA_Server *server, UA_AccessControl *ac,
                         const UA_NodeId *sessionId, void *sessionContext,
                         const UA_NodeId *nodeId, void *nodeContext) {
    UA_QualifiedName key = UA_QUALIFIEDNAME(1, "test");
    UA_Variant variant;
    double value = 11.11;
    UA_Variant_setScalar(&variant, &value, &UA_TYPES[UA_TYPES_DOUBLE]);
    UA_StatusCode status = UA_Server_setSessionAttribute(server, sessionId, key, &variant);
    ck_assert_uint_eq(status, UA_STATUSCODE_GOOD);
    return 0xFF;
}

START_TEST(Server_setSessionParameter) {
    server = UA_Server_newForUnitTest();
    UA_ServerConfig *config = UA_Server_getConfig(server);
    setCustomAccessControl(config);
    config->accessControl.getUserAccessLevel = customGetUserAccessLevel;

    UA_Server_run_startup(server);

    running = true;
    THREAD_CREATE(server_thread, serverloop);

    UA_Client *client = UA_Client_newForUnitTest();
    UA_StatusCode retval = UA_Client_connect(client, "opc.tcp://localhost:4840");
    ck_assert_uint_eq(retval, UA_STATUSCODE_GOOD);

    UA_Variant val;
    UA_NodeId nodeId = UA_NODEID_NUMERIC(0, UA_NS0ID_SERVER_SERVERSTATUS_CURRENTTIME);
    retval = UA_Client_readValueAttribute(client, nodeId, &val);
    ck_assert_uint_eq(retval, UA_STATUSCODE_GOOD);
    UA_Variant_clear(&val);

    UA_Client_disconnect(client);
    UA_Client_delete(client);

    running = false;
    THREAD_JOIN(server_thread);
    UA_Server_run_shutdown(server);
    UA_Server_delete(server);
} END_TEST

START_TEST(Client_commonAttributes_requireBrowse) {
    server = UA_Server_new();
    UA_ServerConfig *config = UA_Server_getConfig(server);
    UA_ServerConfig_setDefault(config);
    config->accessControl.allowBrowseNode = denyTestNodeBrowse;

    UA_VariableAttributes attr = UA_VariableAttributes_default;
    UA_Int32 value = 42;
    UA_Variant_setScalar(&attr.value, &value, &UA_TYPES[UA_TYPES_INT32]);
    attr.accessLevel = UA_ACCESSLEVELMASK_READ;
    const UA_NodeId nodeId = UA_NODEID_NUMERIC(1, 5001);
    ck_assert_uint_eq(UA_Server_addVariableNode(
        server, nodeId, UA_NODEID_NUMERIC(0, UA_NS0ID_OBJECTSFOLDER),
        UA_NODEID_NUMERIC(0, UA_NS0ID_ORGANIZES),
        UA_QUALIFIEDNAME(1, "BrowseDenied"),
        UA_NODEID_NUMERIC(0, UA_NS0ID_BASEDATAVARIABLETYPE),
        attr, NULL, NULL), UA_STATUSCODE_GOOD);

    ck_assert_uint_eq(UA_Server_run_startup(server), UA_STATUSCODE_GOOD);
    running = true;
    THREAD_CREATE(server_thread, serverloop);

    UA_Client *client = UA_Client_new();
    UA_ClientConfig_setDefault(UA_Client_getConfig(client));
    ck_assert_uint_eq(UA_Client_connect(client, "opc.tcp://localhost:4840"),
                      UA_STATUSCODE_GOOD);

    UA_Byte userAccessLevel = 0;
    ck_assert_uint_eq(UA_Client_readUserAccessLevelAttribute(
        client, nodeId, &userAccessLevel), UA_STATUSCODE_BADUSERACCESSDENIED);

    UA_Variant readValue;
    UA_Variant_init(&readValue);
    ck_assert_uint_eq(UA_Client_readValueAttribute(client, nodeId, &readValue),
                      UA_STATUSCODE_GOOD);
    UA_Variant_clear(&readValue);

    UA_Client_disconnect(client);
    UA_Client_delete(client);
    running = false;
    THREAD_JOIN(server_thread);
    UA_Server_run_shutdown(server);
    UA_Server_delete(server);
} END_TEST

/* The services call these callbacks without a NULL check. So the server does
 * not start if one of them is missing. */
START_TEST(Server_nullMandatoryCallback) {
    server = UA_Server_newForUnitTest();
    UA_ServerConfig *config = UA_Server_getConfig(server);
    UA_AccessControl_default(config, true, NULL, 0, NULL);
    UA_AccessControl *ac = &config->accessControl;
    switch(_i) {
    case 0: ac->activateSession = NULL; break;
    case 1: ac->getUserRightsMask = NULL; break;
    case 2: ac->getUserAccessLevel = NULL; break;
    case 3: ac->getUserExecutable = NULL; break;
    case 4: ac->getUserExecutableOnObject = NULL; break;
    default: ac->allowBrowseNode = NULL; break;
    }
    ck_assert_uint_eq(UA_Server_run_startup(server),
                      UA_STATUSCODE_BADCONFIGURATIONERROR);
    ck_assert_int_eq(UA_Server_getLifecycleState(server),
                     UA_LIFECYCLESTATE_STOPPED);
    UA_Server_delete(server);
} END_TEST

static UA_StatusCode
loginCallbackStub(const UA_String *userName, const UA_ByteString *password,
                  size_t loginSize, const UA_UsernamePasswordLogin *login,
                  void **sessionContext, void *loginContext) {
    (void)userName; (void)password; (void)loginSize;
    (void)login; (void)sessionContext; (void)loginContext;
    return UA_STATUSCODE_BADUSERACCESSDENIED;
}

/* A login callback verifies the credentials itself, so the caller has no list to
 * hand over -- that is the point of the callback variant. The UserName policy has
 * to be announced all the same, otherwise no client is ever told that
 * username/password login exists and the callback is never reached.
 * Passing a dummy list to work around it is not a neutral workaround: the obvious
 * filler, an empty password, makes the built-in comparison succeed (a
 * constant-time compare over zero bytes returns true), so anyone knowing the user
 * name would get in. */
START_TEST(Server_usernamePolicyWithLoginCallbackOnly) {
    UA_Server *s = UA_Server_newForUnitTest();
    ck_assert_ptr_ne(s, NULL);
    UA_ServerConfig *config = UA_Server_getConfig(s);

    UA_String policy = UA_STRING_STATIC("http://opcfoundation.org/UA/SecurityPolicy#None");
    UA_StatusCode retval =
        UA_AccessControl_defaultWithLoginCallback(config, true, &policy,
                                                  0, NULL, loginCallbackStub, NULL);
    ck_assert_uint_eq(retval, UA_STATUSCODE_GOOD);

    UA_Boolean foundUserName = false;
    UA_Boolean foundAnonymous = false;
    for(size_t i = 0; i < config->accessControl.userTokenPoliciesSize; i++) {
        if(config->accessControl.userTokenPolicies[i].tokenType == UA_USERTOKENTYPE_USERNAME)
            foundUserName = true;
        if(config->accessControl.userTokenPolicies[i].tokenType == UA_USERTOKENTYPE_ANONYMOUS)
            foundAnonymous = true;
    }

    /* Anonymous was requested and must still be there: without this witness, a
     * configuration that announced nothing at all would pass the check below. */
    ck_assert(foundAnonymous);
    ck_assert(foundUserName);

    UA_Server_delete(s);
} END_TEST

/* A failed test ends before it stops its server thread and deletes its
 * server. The thread would then run on the server of the next test. The tests
 * clear running right before they delete their server. */
static void
cleanupServerTest(void) {
    if(!running)
        return;
    running = false;
    THREAD_JOIN(server_thread);
    UA_Server_run_shutdown(server);
    UA_Server_delete(server);
}

static Suite* testSuite_Client(void) {
    Suite *s = suite_create("Client");
    TCase *tc_client_user = tcase_create("Client User/Password");
    tcase_add_checked_fixture(tc_client_user, setup, teardown);
    tcase_add_test(tc_client_user, Client_anonymous);
    tcase_add_test(tc_client_user, Client_user_pass_ok);
    tcase_add_test(tc_client_user, Client_user_fail);
    tcase_add_test(tc_client_user, Client_pass_fail);
    suite_add_tcase(s,tc_client_user);

    TCase *tc_manual = tcase_create("Client User/Password, manual UserTokenPolicies");
    tcase_add_checked_fixture(tc_manual, setupManualTokenPolicies, teardown);
    tcase_add_test(tc_manual, Client_user_pass_manualTokenPolicies);
    suite_add_tcase(s,tc_manual);

    TCase *tc_server = tcase_create("Server-Side Access Control");
    tcase_add_checked_fixture(tc_server, NULL, cleanupServerTest);
    tcase_add_test(tc_server, Server_sessionParameter);
    tcase_add_test(tc_server, Server_setSessionParameter);
    tcase_add_test(tc_server, Client_commonAttributes_requireBrowse);
    tcase_add_loop_test(tc_server, Server_nullMandatoryCallback, 0, 6);
    tcase_add_test(tc_server, Server_usernamePolicyWithLoginCallbackOnly);
    suite_add_tcase(s,tc_server);
    return s;
}

int main(void) {
    Suite *s = testSuite_Client();
    SRunner *sr = srunner_create(s);
    srunner_set_fork_status(sr, CK_NOFORK);
    srunner_run_all(sr,CK_NORMAL);
    int number_failed = srunner_ntests_failed(sr);
    srunner_free(sr);
    return (number_failed == 0) ? EXIT_SUCCESS : EXIT_FAILURE;
}
