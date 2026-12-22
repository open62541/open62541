/* This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/. */

#include "pubsub_publisher_fixture.h"

#ifdef UA_ENABLE_PUBSUB_INFORMATIONMODEL
/* Reject a method reference after the connection root has been constructed. */
static UA_NodeId partialConnection;

static UA_StatusCode
failMethodLink(UA_Nodestore *ns, const UA_NodeId *id, UA_Byte type, UA_Boolean forward,
               const UA_ExpandedNodeId *target, UA_UInt32 hash, UA_Boolean add) {
    UA_NodeId method = UA_NS0ID(PUBSUBCONNECTIONTYPE_ADDWRITERGROUP);
    if(forward && add && UA_NodeId_equal(&target->nodeId, &method)) {
        partialConnection = *id;
        return UA_STATUSCODE_BADOUTOFMEMORY;
    }
    return UA_STATUSCODE_BADNOTSUPPORTED;
}

START_TEST(ConnectionRepresentationFailure) {
    UA_PubSubConnectionConfig cc = readerGroup->linkedConnection->config;
    cc.name = UA_STRING("partial connection");
    UA_NodeId id = UA_NODEID_NULL;
    size_t before = getPSM(server)->connectionsSize;
    UA_Nodestore ns = *server->config.nodestore;
    server->config.pubSubConfig.enableInformationModelMethods = true;
    server->config.nodestore->editReference = failMethodLink;
    UA_StatusCode res = UA_Server_addPubSubConnection(server, &cc, &id);
    server->config.nodestore->editReference = ns.editReference;
    ck_assert(!UA_NodeId_isNull(&partialConnection));
    ck_assert_uint_eq(res, UA_STATUSCODE_BADOUTOFMEMORY);
    ck_assert_uint_eq(getPSM(server)->connectionsSize, before);
    ck_assert(UA_NodeId_isNull(&id));
    const void *owner = NULL;
    ck_assert_uint_eq(UA_Server_getNodeOwner(server, partialConnection, &owner),
                      UA_STATUSCODE_BADNODEIDUNKNOWN);
} END_TEST
#endif

int
main(void) {
    Suite *suite = suite_create("PubSub creation rollback");
    TCase *tc = tcase_create("Registration");
    tcase_add_checked_fixture(tc, setup, teardown);
#ifdef UA_ENABLE_PUBSUB_INFORMATIONMODEL
    tcase_add_test(tc, ConnectionRepresentationFailure);
#endif
    suite_add_tcase(suite, tc);
    SRunner *runner = srunner_create(suite);
    srunner_set_fork_status(runner, CK_NOFORK);
    srunner_run_all(runner, CK_NORMAL);
    int failed = srunner_ntests_failed(runner);
    srunner_free(runner);
    return failed ? EXIT_FAILURE : EXIT_SUCCESS;
}
