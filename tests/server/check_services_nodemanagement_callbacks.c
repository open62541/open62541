/* This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/. */

/* Server node management and context function tests */
#ifndef _GNU_SOURCE
# define _GNU_SOURCE
#endif

#include <open62541/client.h>
#include <open62541/client_config_default.h>
#include <open62541/client_highlevel.h>
#include <open62541/client_subscriptions.h>
#include <open62541/server.h>
#include <open62541/server_config_default.h>
#include <open62541/types.h>
#include <stdlib.h>
#include <check.h>
#include "testing_clock.h"
#include "thread_wrapper.h"
#include "test_helpers.h"
#include "ua_server_internal.h"
#include "client/ua_client_internal.h"

static UA_Server *server;
static UA_atomic(uintptr_t) running;
static THREAD_HANDLE server_thread;

static UA_StatusCode
myTestMethod(UA_Server *s,
             const UA_NodeId *sessionId, void *sessionContext,
             const UA_NodeId *methodId, void *methodContext,
             const UA_NodeId *objectId, void *objectContext,
             size_t inputSize, const UA_Variant *input,
             size_t outputSize, UA_Variant *output) {
    (void)s; (void)sessionId; (void)sessionContext;
    (void)methodId; (void)methodContext; (void)objectId; (void)objectContext;
    if(inputSize == 1) {
        UA_Int32 val = *(UA_Int32 *)input[0].data;
        val *= 3;
        UA_Variant_setScalarCopy(output, &val, &UA_TYPES[UA_TYPES_INT32]);
    }
    return UA_STATUSCODE_GOOD;
}

static UA_StatusCode
myTestMethod2(UA_Server *s,
              const UA_NodeId *sessionId, void *sessionContext,
              const UA_NodeId *methodId, void *methodContext,
              const UA_NodeId *objectId, void *objectContext,
              size_t inputSize, const UA_Variant *input,
              size_t outputSize, UA_Variant *output) {
    (void)s; (void)sessionId; (void)sessionContext;
    (void)methodId; (void)methodContext; (void)objectId; (void)objectContext;
    (void)inputSize; (void)input; (void)outputSize; (void)output;
    return UA_STATUSCODE_GOOD;
}

static void
onRead(UA_Server *s, const UA_NodeId *sessionId,
       void *sessionContext, const UA_NodeId *nodeId,
       void *nodeContext, const UA_NumericRange *range,
       const UA_DataValue *dv) {
    (void)s; (void)sessionId; (void)sessionContext;
    (void)nodeId; (void)nodeContext; (void)range; (void)dv;
}

static void
onWrite(UA_Server *s, const UA_NodeId *sessionId,
        void *sessionContext, const UA_NodeId *nodeId,
        void *nodeContext, const UA_NumericRange *range,
        const UA_DataValue *dv) {
    (void)s; (void)sessionId; (void)sessionContext;
    (void)nodeId; (void)nodeContext; (void)range; (void)dv;
}

THREAD_CALLBACK(serverloop) {
    while(UA_atomic_load(&running))
        UA_Server_run_iterate(server, true);
    return 0;
}

static void setup(void) {
    server = UA_Server_newForUnitTest();
    ck_assert(server != NULL);

    /* Variable node */
    UA_VariableAttributes vattr = UA_VariableAttributes_default;
    UA_Int32 val = 100;
    UA_Variant_setScalar(&vattr.value, &val, &UA_TYPES[UA_TYPES_INT32]);
    vattr.accessLevel = UA_ACCESSLEVELMASK_READ | UA_ACCESSLEVELMASK_WRITE;
    vattr.writeMask = 0xFFFFFFFF;
    UA_Server_addVariableNode(server,
        UA_NODEID_NUMERIC(1, 80001),
        UA_NODEID_NUMERIC(0, UA_NS0ID_OBJECTSFOLDER),
        UA_NODEID_NUMERIC(0, UA_NS0ID_ORGANIZES),
        UA_QUALIFIEDNAME(1, "NmgmtTestVar"),
        UA_NODEID_NUMERIC(0, UA_NS0ID_BASEDATAVARIABLETYPE),
        vattr, NULL, NULL);

    /* Method node */
    UA_Argument inputArg;
    UA_Argument_init(&inputArg);
    inputArg.name = UA_STRING("input");
    inputArg.dataType = UA_TYPES[UA_TYPES_INT32].typeId;
    inputArg.valueRank = UA_VALUERANK_SCALAR;
    UA_Argument outputArg;
    UA_Argument_init(&outputArg);
    outputArg.name = UA_STRING("output");
    outputArg.dataType = UA_TYPES[UA_TYPES_INT32].typeId;
    outputArg.valueRank = UA_VALUERANK_SCALAR;

    UA_MethodAttributes methAttr = UA_MethodAttributes_default;
    methAttr.executable = true;
    methAttr.userExecutable = true;
    UA_Server_addMethodNode(server,
        UA_NODEID_NUMERIC(1, 80002),
        UA_NODEID_NUMERIC(0, UA_NS0ID_OBJECTSFOLDER),
        UA_NODEID_NUMERIC(0, UA_NS0ID_HASCOMPONENT),
        UA_QUALIFIEDNAME(1, "NmgmtTestMethod"),
        methAttr, myTestMethod,
        1, &inputArg, 1, &outputArg, NULL, NULL);

    /* Second variable for triggering tests */
    UA_VariableAttributes vattr2 = UA_VariableAttributes_default;
    UA_Int32 val2 = 200;
    UA_Variant_setScalar(&vattr2.value, &val2, &UA_TYPES[UA_TYPES_INT32]);
    vattr2.accessLevel = UA_ACCESSLEVELMASK_READ | UA_ACCESSLEVELMASK_WRITE;
    UA_Server_addVariableNode(server,
        UA_NODEID_NUMERIC(1, 80003),
        UA_NODEID_NUMERIC(0, UA_NS0ID_OBJECTSFOLDER),
        UA_NODEID_NUMERIC(0, UA_NS0ID_ORGANIZES),
        UA_QUALIFIEDNAME(1, "NmgmtTrigVar"),
        UA_NODEID_NUMERIC(0, UA_NS0ID_BASEDATAVARIABLETYPE),
        vattr2, NULL, NULL);

    UA_atomic_store(&running, true);
    UA_Server_run_startup(server);
    THREAD_CREATE(server_thread, serverloop);
}

static void teardown(void) {
    UA_atomic_store(&running, false);
    THREAD_JOIN(server_thread);
    UA_Server_run_shutdown(server);
    UA_Server_delete(server);
}

static UA_Client *connectClient(void) {
    UA_Client *client = UA_Client_newForUnitTest();
    UA_StatusCode res = UA_Client_connect(client, "opc.tcp://localhost:4840");
    ck_assert_uint_eq(res, UA_STATUSCODE_GOOD);
    return client;
}

static void disconnectClient(UA_Client *client) {
    UA_Client_disconnect(client);
    UA_Client_delete(client);
}

/* === getNodeContext / setNodeContext === */
START_TEST(nodeContext_getSet) {
    int myCtx = 42;
    UA_StatusCode res = UA_Server_setNodeContext(server,
        UA_NODEID_NUMERIC(1, 80001), &myCtx);
    ck_assert_uint_eq(res, UA_STATUSCODE_GOOD);

    void *ctx = NULL;
    res = UA_Server_getNodeContext(server, UA_NODEID_NUMERIC(1, 80001), &ctx);
    ck_assert_uint_eq(res, UA_STATUSCODE_GOOD);
    ck_assert_ptr_eq(ctx, &myCtx);
} END_TEST

START_TEST(nodeContext_badNode) {
    void *ctx = NULL;
    UA_StatusCode res = UA_Server_getNodeContext(server,
        UA_NODEID_NUMERIC(1, 99999), &ctx);
    ck_assert(res != UA_STATUSCODE_GOOD);
} END_TEST

/* === setVariableNodeDynamic === */
START_TEST(setDynamic) {
    UA_StatusCode res = UA_Server_setVariableNodeDynamic(server,
        UA_NODEID_NUMERIC(1, 80001), true);
    ck_assert_uint_eq(res, UA_STATUSCODE_GOOD);

    /* Set back */
    res = UA_Server_setVariableNodeDynamic(server,
        UA_NODEID_NUMERIC(1, 80001), false);
    ck_assert_uint_eq(res, UA_STATUSCODE_GOOD);
} END_TEST

/* === getMethodNodeCallback / setMethodNodeCallback === */
START_TEST(methodCallback_getSet) {
    UA_MethodCallback cb = NULL;
    UA_StatusCode res = UA_Server_getMethodNodeCallback(server,
        UA_NODEID_NUMERIC(1, 80002), &cb);
    ck_assert_uint_eq(res, UA_STATUSCODE_GOOD);
    ck_assert_ptr_eq((void*)(uintptr_t)cb, (void*)(uintptr_t)myTestMethod);

    /* Change callback */
    res = UA_Server_setMethodNodeCallback(server,
        UA_NODEID_NUMERIC(1, 80002), myTestMethod2);
    ck_assert_uint_eq(res, UA_STATUSCODE_GOOD);

    cb = NULL;
    res = UA_Server_getMethodNodeCallback(server,
        UA_NODEID_NUMERIC(1, 80002), &cb);
    ck_assert_uint_eq(res, UA_STATUSCODE_GOOD);
    ck_assert_ptr_eq((void*)(uintptr_t)cb, (void*)(uintptr_t)myTestMethod2);
} END_TEST

static void
readWithOwner(UA_Server *s, const UA_NodeId *sessionId, void *sessionContext,
              const UA_NodeId *nodeId, void *nodeContext,
              const UA_NumericRange *range, const UA_DataValue *value) {
    *(UA_Boolean*)nodeContext = true;
    ck_assert_ptr_null(UA_Server_getCurrentNodeOwner(s));
    ck_assert_uint_eq(UA_Server_popNodeOwner(s), UA_STATUSCODE_BADINVALIDSTATE);
    ck_assert_uint_eq(UA_Server_pushNodeOwner(s, UA_Server_getDrivers(s)), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(UA_Server_pushNodeOwner(s, NULL), UA_STATUSCODE_GOOD);
    /* Both pushes are unwound on callback return. */
}

START_TEST(nodeOwnerStack) {
    UA_NodeId id = UA_NODEID_NUMERIC(1, 80001);
    UA_Boolean called = false;
    ck_assert_uint_eq(UA_Server_setNodeContext(server, id, &called), UA_STATUSCODE_GOOD);
    UA_ValueSourceNotifications notifications = {readWithOwner, NULL};
    ck_assert_uint_eq(UA_Server_setVariableNode_internalValueSource(server, id, NULL, &notifications),
                      UA_STATUSCODE_GOOD);
    ck_assert_ptr_null(UA_Server_getCurrentNodeOwner(server));
    ck_assert_uint_eq(UA_Server_pushNodeOwner(server, server), UA_STATUSCODE_GOOD);
    UA_Variant value;
    ck_assert_uint_eq(UA_Server_readValue(server, id, &value), UA_STATUSCODE_GOOD);
    UA_Variant_clear(&value);
    ck_assert(called);
    ck_assert_uint_eq(UA_Server_setVariableNode_internalValueSource(server, id, NULL, NULL),
                      UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(UA_Server_setNodeContext(server, id, NULL), UA_STATUSCODE_GOOD);
    ck_assert_ptr_eq(UA_Server_getCurrentNodeOwner(server), server);
    ck_assert_uint_eq(UA_Server_pushSession(server, &UA_NODEID_NULL), UA_STATUSCODE_GOOD);
    ck_assert_ptr_eq(UA_Server_getCurrentNodeOwner(server), server);
    ck_assert_uint_ne(UA_Server_readValue(server, id, &value), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(UA_Server_popSession(server), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(UA_Server_popNodeOwner(server), UA_STATUSCODE_GOOD);

    for(size_t i = 0; i < UA_NODEOWNERSTACK_MAX; i++)
        ck_assert_uint_eq(UA_Server_pushNodeOwner(server, server), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(UA_Server_pushNodeOwner(server, NULL), UA_STATUSCODE_BADTOOMANYOPERATIONS);
    ck_assert_ptr_eq(UA_Server_getCurrentNodeOwner(server), server);
    for(size_t i = 0; i < UA_NODEOWNERSTACK_MAX; i++)
        ck_assert_uint_eq(UA_Server_popNodeOwner(server), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(UA_Server_popNodeOwner(server), UA_STATUSCODE_BADINVALIDSTATE);
    ck_assert_ptr_null(UA_Server_getCurrentNodeOwner(server));
} END_TEST

START_TEST(driverOwnerSlots) {
    UA_Driver drivers[UA_MAX_NODE_OWNERS];
    memset(drivers, 0, sizeof(drivers));
    UA_NodeId app = UA_NODEID_NUMERIC(1, 80001);
    ck_assert_uint_eq(UA_Server_pushNodeOwner(server, &drivers[0]),
                      UA_STATUSCODE_BADINVALIDSTATE);
    size_t count = 0;
    while(count < UA_MAX_NODE_OWNERS &&
          UA_Server_addDriver(server, &drivers[count]) == UA_STATUSCODE_GOOD)
        count++;
    ck_assert(count > 0 && count < UA_MAX_NODE_OWNERS);
    ck_assert_uint_eq(UA_Server_pushNodeOwner(server, &drivers[0]), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(UA_Server_transferNodeOwnership(server, app, NULL), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(UA_Server_popNodeOwner(server), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(UA_Server_removeDriver(server, &drivers[0]), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(UA_Server_addDriver(server, &drivers[count]), UA_STATUSCODE_BADRESOURCEUNAVAILABLE);
    const void *owner;
    ck_assert_uint_eq(UA_Server_getNodeOwner(server, app, &owner), UA_STATUSCODE_GOOD);
    ck_assert_ptr_eq(owner, &drivers[0]);
    ck_assert_uint_eq(UA_Server_pushNodeOwner(server, &drivers[0]), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(UA_Server_transferNodeOwnership(server, UA_NS0ID(OBJECTSFOLDER), server),
                      UA_STATUSCODE_BADINVALIDSTATE);
    ck_assert_uint_eq(UA_Server_addObjectNode(server, UA_NODEID_NULL, UA_NS0ID(OBJECTSFOLDER),
        UA_NS0ID(ORGANIZES), UA_QUALIFIEDNAME(1, "Detached"), UA_NS0ID(FOLDERTYPE),
        UA_ObjectAttributes_default, NULL, NULL), UA_STATUSCODE_BADINVALIDSTATE);
    /* Transferring the last node releases its reference, but the outer
     * owner scope still pins the slot until its matching pop. */
    ck_assert_uint_eq(UA_Server_pushNodeOwner(server, NULL), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(UA_Server_transferNodeOwnership(server, app, &drivers[0]),
                      UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(UA_Server_popNodeOwner(server), UA_STATUSCODE_GOOD);
    ck_assert_ptr_eq(UA_Server_getCurrentNodeOwner(server), &drivers[0]);
    ck_assert_uint_eq(UA_Server_addDriver(server, &drivers[count]), UA_STATUSCODE_BADRESOURCEUNAVAILABLE);
    ck_assert_uint_eq(UA_Server_popNodeOwner(server), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(UA_Server_addDriver(server, &drivers[count]), UA_STATUSCODE_GOOD);
    for(size_t i = 1; i <= count; i++)
        ck_assert_uint_eq(UA_Server_removeDriver(server, &drivers[i]), UA_STATUSCODE_GOOD);
} END_TEST

START_TEST(nodeOwnership) {
    UA_NodeId app = UA_NODEID_NUMERIC(1, 80001);
    UA_NodeId builtin = UA_NS0ID(OBJECTSFOLDER);
    const void *owner = NULL;
    ck_assert_uint_eq(UA_Server_getNodeOwner(server, builtin, &owner), UA_STATUSCODE_GOOD);
    ck_assert_ptr_eq(owner, server);
    ck_assert_uint_eq(UA_Server_getNodeOwner(server, app, &owner), UA_STATUSCODE_GOOD);
    ck_assert_ptr_null(owner);

    UA_Driver *driver = UA_Server_getDrivers(server);
    ck_assert_ptr_nonnull(driver);
    ck_assert_uint_eq(UA_Server_setNodeLocks(server, app, UA_NODELOCK_CONTEXT),
                      UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(UA_Server_pushNodeOwner(server, driver), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(UA_Server_transferNodeOwnership(server, app, NULL), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(UA_Server_popNodeOwner(server), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(UA_Server_setNodeLocks(server, app, 0), UA_STATUSCODE_BADINVALIDSTATE);
    ck_assert_uint_eq(UA_Server_pushNodeOwner(server, server), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(UA_Server_transferNodeOwnership(server, app, NULL),
                      UA_STATUSCODE_BADINVALIDSTATE);
    ck_assert_uint_eq(UA_Server_popNodeOwner(server), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(UA_Server_getNodeOwner(server, app, &owner), UA_STATUSCODE_GOOD);
    ck_assert_ptr_eq(owner, driver);
    ck_assert_uint_eq(UA_Server_transferNodeOwnership(server, app, driver), UA_STATUSCODE_GOOD);
    UA_NodeLockMask mask;
    ck_assert_uint_eq(UA_Server_getNodeLocks(server, app, &mask), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(mask, UA_NODELOCK_CONTEXT);
    ck_assert_uint_eq(UA_Server_getNodeOwner(server, UA_NODEID_NUMERIC(1, 99999), &owner),
                      UA_STATUSCODE_BADNODEIDUNKNOWN);
    ck_assert_ptr_null(owner);
} END_TEST

static UA_Boolean
transferChildOnDelete(UA_Server *s, UA_AccessControl *ac, const UA_NodeId *sessionId,
                      void *context, const UA_DeleteNodesItem *item) {
    if(UA_NodeId_equal(&item->nodeId, (const UA_NodeId*)context)) {
        ck_assert_uint_eq(UA_Server_pushNodeOwner(s, s), UA_STATUSCODE_GOOD);
        ck_assert_uint_eq(UA_Server_transferNodeOwnership(s, item->nodeId, NULL),
                          UA_STATUSCODE_GOOD);
        ck_assert_uint_eq(UA_Server_setNodeLocks(s, item->nodeId, UA_NODELOCK_DELETE),
                          UA_STATUSCODE_GOOD);
        ck_assert_uint_eq(UA_Server_popNodeOwner(s), UA_STATUSCODE_GOOD);
    }
    return true;
}

START_TEST(deleteChildTransferredByAccessHook) {
    UA_NodeId parent, child, session;
    ck_assert_uint_eq(UA_Server_addObjectNode(server, UA_NODEID_NULL, UA_NS0ID(OBJECTSFOLDER),
        UA_NS0ID(ORGANIZES), UA_QUALIFIEDNAME(1, "Parent"), UA_NS0ID(FOLDERTYPE),
        UA_ObjectAttributes_default, NULL, &parent), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(UA_Server_addObjectNode(server, UA_NODEID_NULL, parent, UA_NS0ID(ORGANIZES),
        UA_QUALIFIEDNAME(1, "Child"), UA_NS0ID(FOLDERTYPE), UA_ObjectAttributes_default,
        NULL, &child), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(UA_Server_createSession(server, &child, NULL, &session), UA_STATUSCODE_GOOD);
    UA_Server_getConfig(server)->accessControl.allowDeleteNode = transferChildOnDelete;
    ck_assert_uint_eq(UA_Server_pushSession(server, &session), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(UA_Server_deleteNode(server, parent, true), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(UA_Server_popSession(server), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(UA_Server_closeSession(server, &session), UA_STATUSCODE_GOOD);
    const void *owner;
    ck_assert_uint_eq(UA_Server_getNodeOwner(server, parent, &owner), UA_STATUSCODE_BADNODEIDUNKNOWN);
    ck_assert_uint_eq(UA_Server_getNodeOwner(server, child, &owner), UA_STATUSCODE_GOOD);
    ck_assert_ptr_eq(owner, server);
    UA_NodeId_clear(&parent);
    UA_NodeId_clear(&child);
} END_TEST

static UA_Boolean
allowExceptChild(UA_Server *s, UA_AccessControl *ac, const UA_NodeId *sessionId,
                 void *context, const UA_DeleteNodesItem *item) {
    return context && !UA_NodeId_equal((const UA_NodeId*)context, &item->nodeId);
}

START_TEST(deleteNodeRespectsOwnership) {
    UA_Driver driver;
    memset(&driver, 0, sizeof(driver));
    ck_assert_uint_eq(UA_Server_addDriver(server, &driver), UA_STATUSCODE_GOOD);
    UA_NodeId parent, child;
    ck_assert_uint_eq(UA_Server_pushNodeOwner(server, &driver), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(UA_Server_addObjectNode(server, UA_NODEID_NULL, UA_NS0ID(OBJECTSFOLDER),
        UA_NS0ID(ORGANIZES), UA_QUALIFIEDNAME(1, "Parent"), UA_NS0ID(FOLDERTYPE),
        UA_ObjectAttributes_default, NULL, &parent), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(UA_Server_addObjectNode(server, UA_NODEID_NULL, parent, UA_NS0ID(ORGANIZES),
        UA_QUALIFIEDNAME(1, "Child"), UA_NS0ID(FOLDERTYPE), UA_ObjectAttributes_default,
        NULL, &child), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(UA_Server_popNodeOwner(server), UA_STATUSCODE_GOOD);
    /* Crossing this ownership boundary must preserve the application's subtree. */
    UA_NodeId app;
    ck_assert_uint_eq(UA_Server_addObjectNode(server, UA_NODEID_NULL, parent, UA_NS0ID(ORGANIZES),
        UA_QUALIFIEDNAME(1, "Application child"), UA_NS0ID(FOLDERTYPE), UA_ObjectAttributes_default,
        NULL, &app), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(UA_Server_pushNodeOwner(server, &driver), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(UA_Server_setNodeLocks(server, child, UA_NODELOCK_DELETE),
                      UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(UA_Server_popNodeOwner(server), UA_STATUSCODE_GOOD);
    UA_Client *client = connectClient();
    UA_NodeId network;
    ck_assert_uint_eq(UA_Client_addObjectNode(client, UA_NODEID_NULL, parent, UA_NS0ID(ORGANIZES),
        UA_QUALIFIEDNAME(1, "Network child"), UA_NS0ID(FOLDERTYPE),
        UA_ObjectAttributes_default, &network), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(UA_Client_deleteReference(client, child, UA_NS0ID(ORGANIZES), false,
        UA_EXPANDEDNODEID_NODEID(parent), true), UA_STATUSCODE_BADREFERENCENOTALLOWED);
    ck_assert_uint_eq(UA_Client_deleteNode(client, parent, true), UA_STATUSCODE_BADNODELETERIGHTS);
    UA_Client_delete(client);
    ck_assert_uint_eq(UA_Server_deleteNode(server, child, false), UA_STATUSCODE_BADNODELETERIGHTS);
    ck_assert_uint_eq(UA_Server_checkDeleteNode(server, parent, true), UA_STATUSCODE_BADNODELETERIGHTS);
    ck_assert_uint_eq(UA_Server_deleteNode(server, parent, true), UA_STATUSCODE_BADNODELETERIGHTS);
    ck_assert_uint_eq(UA_Server_setNodeLocks(server, child, 0), UA_STATUSCODE_BADINVALIDSTATE);
    ck_assert_uint_eq(UA_Server_deleteNode(server, child, true), UA_STATUSCODE_BADNODELETERIGHTS);
    ck_assert_uint_eq(UA_Server_pushNodeOwner(server, &driver), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(UA_Server_setNodeLocks(server, child, 0), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(UA_Server_popNodeOwner(server), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(UA_Server_checkDeleteNode(server, parent, true), UA_STATUSCODE_GOOD);
    UA_NodeId session;
    ck_assert_uint_eq(UA_Server_createSession(server, &child, NULL, &session), UA_STATUSCODE_GOOD);
    UA_Server_getConfig(server)->accessControl.allowDeleteNode = allowExceptChild;
    ck_assert_uint_eq(UA_Server_pushSession(server, &session), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(UA_Server_checkDeleteNode(server, parent, true),
                      UA_STATUSCODE_BADUSERACCESSDENIED);
    ck_assert_uint_eq(UA_Server_deleteNode(server, parent, true), UA_STATUSCODE_BADUSERACCESSDENIED);
    ck_assert_uint_eq(UA_Server_popSession(server), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(UA_Server_closeSession(server, &session), UA_STATUSCODE_GOOD);
    UA_NodeClass cls;
    ck_assert_uint_eq(UA_Server_readNodeClass(server, parent, &cls), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(UA_Server_readNodeClass(server, child, &cls), UA_STATUSCODE_GOOD);
    /* The application's second reference to child does not keep it alive. */
    ck_assert_uint_eq(UA_Server_addReference(server, app, UA_NS0ID(ORGANIZES),
        UA_EXPANDEDNODEID_NODEID(child), true), UA_STATUSCODE_GOOD);

    ck_assert_uint_eq(UA_Server_deleteReference(server, parent, UA_NS0ID(ORGANIZES), true,
        UA_EXPANDEDNODEID_NODEID(child), true), UA_STATUSCODE_BADREFERENCENOTALLOWED);
    ck_assert_uint_eq(UA_Server_addReference(server, child, UA_NS0ID(ORGANIZES),
        UA_EXPANDEDNODEID_NODEID(parent), true), UA_STATUSCODE_BADREFERENCENOTALLOWED);

    /* A second parent with the same owner keeps shared alive. */
    UA_NodeId otherParent, shared;
    ck_assert_uint_eq(UA_Server_pushNodeOwner(server, &driver), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(UA_Server_addObjectNode(server, UA_NODEID_NULL, UA_NS0ID(OBJECTSFOLDER),
        UA_NS0ID(ORGANIZES), UA_QUALIFIEDNAME(1, "Other parent"), UA_NS0ID(FOLDERTYPE),
        UA_ObjectAttributes_default, NULL, &otherParent), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(UA_Server_addObjectNode(server, UA_NODEID_NULL, parent, UA_NS0ID(ORGANIZES),
        UA_QUALIFIEDNAME(1, "Shared child"), UA_NS0ID(FOLDERTYPE), UA_ObjectAttributes_default,
        NULL, &shared), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(UA_Server_popNodeOwner(server), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(UA_Server_addReference(server, otherParent, UA_NS0ID(ORGANIZES),
        UA_EXPANDEDNODEID_NODEID(shared), true), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(UA_Server_deleteReference(server, parent, UA_NS0ID(ORGANIZES), true,
        UA_EXPANDEDNODEID_NODEID(shared), false), UA_STATUSCODE_BADREFERENCENOTALLOWED);
    ck_assert_uint_eq(UA_Server_deleteReference(server, parent, UA_NS0ID(ORGANIZES), true,
        UA_EXPANDEDNODEID_NODEID(shared), true), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(UA_Server_addReference(server, parent, UA_NS0ID(ORGANIZES),
        UA_EXPANDEDNODEID_NODEID(shared), true), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(UA_Server_setNodeLocks(server, app, UA_NODELOCK_DELETE), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(UA_Server_deleteNode(server, parent, true), UA_STATUSCODE_GOOD);
    const void *owner;
    ck_assert_uint_eq(UA_Server_getNodeOwner(server, parent, &owner), UA_STATUSCODE_BADNODEIDUNKNOWN);
    ck_assert_uint_eq(UA_Server_getNodeOwner(server, network, &owner), UA_STATUSCODE_GOOD);
    ck_assert_ptr_null(owner);
    ck_assert_uint_eq(UA_Server_deleteNode(server, network, true), UA_STATUSCODE_GOOD);
    UA_NodeId_clear(&network);
    ck_assert_uint_eq(UA_Server_getNodeOwner(server, child, &owner), UA_STATUSCODE_BADNODEIDUNKNOWN);
    ck_assert_uint_eq(UA_Server_getNodeOwner(server, app, &owner), UA_STATUSCODE_GOOD);
    ck_assert_ptr_null(owner);
    ck_assert_uint_eq(UA_Server_setNodeLocks(server, app, 0), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(UA_Server_deleteNode(server, app, true), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(UA_Server_getNodeOwner(server, shared, &owner), UA_STATUSCODE_GOOD);
    ck_assert_ptr_eq(owner, &driver);
    ck_assert_uint_eq(UA_Server_deleteNode(server, otherParent, true), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(UA_Server_getNodeOwner(server, shared, &owner), UA_STATUSCODE_BADNODEIDUNKNOWN);
    ck_assert_uint_eq(UA_Server_removeDriver(server, &driver), UA_STATUSCODE_GOOD);
    UA_NodeId_clear(&otherParent);
    UA_NodeId_clear(&shared);
    UA_NodeId_clear(&app);
    UA_NodeId_clear(&parent);
    UA_NodeId_clear(&child);
} END_TEST

START_TEST(ownershipOfMethodArguments) {
    UA_NodeId method;
    UA_MethodAttributes attr = UA_MethodAttributes_default;
    ck_assert_uint_eq(UA_Server_pushNodeOwner(server, server), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(UA_Server_addNode_begin(server, UA_NODECLASS_METHOD, UA_NODEID_NULL,
        UA_NS0ID(OBJECTSFOLDER), UA_NS0ID(HASCOMPONENT), UA_QUALIFIEDNAME(1, "OwnedMethod"),
        UA_NODEID_NULL, &attr, &UA_TYPES[UA_TYPES_METHODATTRIBUTES], NULL, &method),
        UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(UA_Server_setNodeLocks(server, method, UA_NODELOCK_DELETE), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(UA_Server_popNodeOwner(server), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(UA_Server_deleteNode(server, method, true), UA_STATUSCODE_BADNODELETERIGHTS);
    UA_Argument arg;
    UA_Argument_init(&arg);
    arg.dataType = UA_NS0ID(UINT32);
    arg.valueRank = UA_VALUERANK_SCALAR;
    ck_assert_uint_eq(UA_Server_addMethodNode_finish(server, method, myTestMethod2, 1, &arg, 0, NULL),
                      UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(UA_Server_transferNodeOwnership(server, method, server), UA_STATUSCODE_GOOD);
    UA_RelativePathElement element = {UA_NS0ID(HASPROPERTY), false, false,
                                      UA_QUALIFIEDNAME(0, "InputArguments")};
    UA_BrowsePath path = {method, {1, &element}};
    UA_BrowsePathResult br = UA_Server_translateBrowsePathToNodeIds(server, &path);
    ck_assert_uint_eq(br.statusCode, UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(br.targetsSize, 1);
    const void *owner = NULL;
    ck_assert_uint_eq(UA_Server_getNodeOwner(server, br.targets[0].targetId.nodeId, &owner),
                      UA_STATUSCODE_GOOD);
    ck_assert_ptr_eq(owner, server);
    UA_BrowsePathResult_clear(&br);
    UA_NodeId_clear(&method);
} END_TEST

START_TEST(nodeLocks_ownerBits) {
    UA_NodeId id = UA_NODEID_NUMERIC(1, 80001);
    UA_NodeLockMask locks = UA_NODELOCK_OWNERBITS | UA_NODELOCK_DELETE;
    UA_NodeLockMask mask = 0;
    ck_assert_uint_eq(UA_Server_setNodeLocks(server, id, locks), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(UA_Server_getNodeLocks(server, id, &mask), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(mask, locks);

    /* No change of the owner */
    ck_assert_uint_eq(UA_Server_transferNodeOwnership(server, id, NULL), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(UA_Server_getNodeLocks(server, id, &mask), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(mask, locks);

    /* A new owner keeps only the locks */
    ck_assert_uint_eq(UA_Server_pushNodeOwner(server, server), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(UA_Server_transferNodeOwnership(server, id, NULL), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(UA_Server_popNodeOwner(server), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(UA_Server_getNodeLocks(server, id, &mask), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(mask, UA_NODELOCK_DELETE);
} END_TEST

START_TEST(nodeLocks) {
    UA_NodeId var = UA_NODEID_NUMERIC(1, 80001);
    UA_NodeId method = UA_NODEID_NUMERIC(1, 80002);
    UA_NodeLockMask both = UA_NODELOCK_CONTEXT | UA_NODELOCK_CALLBACKS;
    UA_NodeLockMask mask = 0xff;
    ck_assert_uint_eq(UA_Server_getNodeLocks(server, var, &mask), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(mask, 0);
    ck_assert_uint_eq(UA_Server_setNodeLocks(server, var, both), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(UA_Server_setNodeLocks(server, var, 0x80), UA_STATUSCODE_BADINVALIDARGUMENT);
    ck_assert_uint_eq(UA_Server_getNodeLocks(server, var, &mask), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(mask, both);

    UA_DataValue dv;
    UA_DataValue_init(&dv);
    UA_DataValue *external = &dv;
    UA_CallbackValueSource source = {0};
    ck_assert_uint_eq(UA_Server_setVariableNode_callbackValueSource(server, var, source),
                      UA_STATUSCODE_BADNOTWRITABLE);
    ck_assert_uint_eq(UA_Server_setVariableNode_externalValueSource(server, var, &external, NULL),
                      UA_STATUSCODE_BADNOTWRITABLE);
    ck_assert_uint_eq(UA_Server_setVariableNode_internalValueSource(server, var, NULL, NULL),
                      UA_STATUSCODE_BADNOTWRITABLE);
    ck_assert_uint_eq(UA_Server_setNodeContext(server, var, &dv), UA_STATUSCODE_BADNOTWRITABLE);
    UA_Int32 number = 42;
    UA_Variant value;
    UA_Variant_setScalar(&value, &number, &UA_TYPES[UA_TYPES_INT32]);
    ck_assert_uint_eq(UA_Server_writeValue(server, var, value), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(UA_Server_setNodeLocks(server, var, UA_NODELOCK_CONTEXT),
                      UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(UA_Server_setVariableNode_internalValueSource(server, var, NULL, NULL),
                      UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(UA_Server_setNodeContext(server, var, &dv), UA_STATUSCODE_BADNOTWRITABLE);
    ck_assert_uint_eq(UA_Server_setNodeLocks(server, var, 0), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(UA_Server_setNodeContext(server, var, NULL), UA_STATUSCODE_GOOD);

    ck_assert_uint_eq(UA_Server_setNodeLocks(server, method, UA_NODELOCK_CALLBACKS),
                      UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(UA_Server_setMethodNodeCallback(server, method, NULL),
                      UA_STATUSCODE_BADNOTWRITABLE);
    ck_assert_uint_eq(UA_Server_addMethodNode_finish(server, method, NULL, 0, NULL, 0, NULL),
                      UA_STATUSCODE_BADNOTWRITABLE);
    UA_MethodCallback installed;
    ck_assert_uint_eq(UA_Server_getMethodNodeCallback(server, method, &installed), UA_STATUSCODE_GOOD);
    ck_assert(installed == myTestMethod);
    ck_assert_uint_eq(UA_Server_pushNodeOwner(server, server), UA_STATUSCODE_GOOD);
    UA_NodeId types[2] = {UA_NS0ID(BASEOBJECTTYPE), UA_NS0ID(BASEVARIABLETYPE)};
    UA_NodeTypeLifecycle lifecycle = {0};
    for(size_t i = 0; i < 2; i++) {
        ck_assert_uint_eq(UA_Server_setNodeLocks(server, types[i], both), UA_STATUSCODE_GOOD);
        ck_assert_uint_eq(UA_Server_setNodeTypeLifecycle(server, types[i], lifecycle),
                          UA_STATUSCODE_BADNOTWRITABLE);
    }
    /* No effect without callbacks, but not an error */
    ck_assert_uint_eq(UA_Server_setNodeLocks(server, UA_NS0ID(OBJECTSFOLDER), both),
                      UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(UA_Server_getNodeLocks(server, UA_NS0ID(OBJECTSFOLDER), &mask),
                      UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(mask, both);
    ck_assert_uint_eq(UA_Server_popNodeOwner(server), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(UA_Server_setNodeLocks(server, UA_NODEID_NULL, both),
                      UA_STATUSCODE_BADNODEIDUNKNOWN);
} END_TEST

/* Only the owner can change the references of a node with locked references */
START_TEST(nodeLockReferences) {
    UA_NodeId locked = UA_NODEID_NUMERIC(1, 80001);
    UA_NodeId other = UA_NODEID_NUMERIC(1, 80003);
    UA_NodeId child = UA_NODEID_NUMERIC(1, 80020);
    UA_NodeId objects = UA_NS0ID(OBJECTSFOLDER);
    UA_NodeId organizes = UA_NS0ID(ORGANIZES);
    UA_NodeId hasComponent = UA_NS0ID(HASCOMPONENT);
    UA_ExpandedNodeId lockedEx = UA_NODEID2EXPANDEDNODEID(locked);
    UA_ExpandedNodeId otherEx = UA_NODEID2EXPANDEDNODEID(other);
    ck_assert_uint_eq(UA_Server_setNodeLocks(server, locked, UA_NODELOCK_ADDREFERENCES |
                                             UA_NODELOCK_DELETEREFERENCES),
                      UA_STATUSCODE_GOOD);

    /* The application owns the node. Move the node to the server. */
    ck_assert_uint_eq(UA_Server_addReference(server, other, hasComponent, lockedEx, true),
                      UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(UA_Server_deleteReference(server, other, hasComponent, true,
                                                lockedEx, true), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(UA_Server_pushNodeOwner(server, server), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(UA_Server_transferNodeOwnership(server, locked, NULL),
                      UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(UA_Server_popNodeOwner(server), UA_STATUSCODE_GOOD);

    /* As the source and as the target, in both directions */
    for(size_t i = 0; i < 2; i++) {
        UA_Boolean forward = (i == 0);
        ck_assert_uint_eq(UA_Server_addReference(server, locked, hasComponent, otherEx, forward),
                          UA_STATUSCODE_BADREFERENCENOTALLOWED);
        ck_assert_uint_eq(UA_Server_addReference(server, other, hasComponent, lockedEx, forward),
                          UA_STATUSCODE_BADREFERENCENOTALLOWED);
    }
    ck_assert_uint_eq(UA_Server_deleteReference(server, objects, organizes, true,
                                                lockedEx, true),
                      UA_STATUSCODE_BADREFERENCENOTALLOWED);
    ck_assert_uint_eq(UA_Server_deleteReference(server, locked, organizes, false,
                                                UA_NS0EXID(OBJECTSFOLDER), false),
                      UA_STATUSCODE_BADREFERENCENOTALLOWED);

    /* A failed AddNodes leaves nothing behind */
    ck_assert_uint_eq(UA_Server_addVariableNode(server, child, locked, hasComponent,
                          UA_QUALIFIEDNAME(1, "Child"), UA_NS0ID(BASEDATAVARIABLETYPE),
                          UA_VariableAttributes_default, NULL, NULL),
                      UA_STATUSCODE_BADREFERENCENOTALLOWED);
    UA_NodeClass nc;
    ck_assert_uint_eq(UA_Server_readNodeClass(server, child, &nc),
                      UA_STATUSCODE_BADNODEIDUNKNOWN);

    /* The same for clients */
    UA_Client *client = connectClient();
    ck_assert_uint_eq(UA_Client_addReference(client, other, hasComponent, true, UA_STRING_NULL,
                                             lockedEx, UA_NODECLASS_VARIABLE),
                      UA_STATUSCODE_BADREFERENCENOTALLOWED);
    ck_assert_uint_eq(UA_Client_deleteReference(client, objects, organizes, true, lockedEx, true),
                      UA_STATUSCODE_BADREFERENCENOTALLOWED);
    UA_Client_disconnect(client);
    UA_Client_delete(client);

    /* The owner is not restricted. The owner of the other end can delete the
     * reference, but not add it again. */
    for(size_t i = 0; i < 2; i++) {
        ck_assert_uint_eq(UA_Server_pushNodeOwner(server, server), UA_STATUSCODE_GOOD);
        ck_assert_uint_eq(UA_Server_addReference(server, other, hasComponent, lockedEx, true),
                          UA_STATUSCODE_GOOD);
        ck_assert_uint_eq(UA_Server_popNodeOwner(server), UA_STATUSCODE_GOOD);
        if(i == 1)
            break;
        ck_assert_uint_eq(UA_Server_deleteReference(server, other, hasComponent, true,
                                                    lockedEx, true), UA_STATUSCODE_GOOD);
        ck_assert_uint_eq(UA_Server_addReference(server, other, hasComponent, lockedEx, true),
                          UA_STATUSCODE_BADREFERENCENOTALLOWED);
    }

    /* Deleting a node removes the references to it */
    ck_assert_uint_eq(UA_Server_deleteNode(server, other, true), UA_STATUSCODE_GOOD);
    UA_BrowseDescription bd;
    UA_BrowseDescription_init(&bd);
    bd.nodeId = locked;
    bd.browseDirection = UA_BROWSEDIRECTION_INVERSE;
    bd.referenceTypeId = hasComponent;
    UA_BrowseResult br = UA_Server_browse(server, 0, &bd);
    ck_assert_uint_eq(br.statusCode, UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(br.referencesSize, 0);
    UA_BrowseResult_clear(&br);
} END_TEST

/* Each lock on its own */
START_TEST(nodeLockReferences_separate) {
    UA_NodeId locked = UA_NODEID_NUMERIC(1, 80001);
    UA_NodeId objects = UA_NS0ID(OBJECTSFOLDER);
    UA_NodeId organizes = UA_NS0ID(ORGANIZES);
    UA_NodeId hasComponent = UA_NS0ID(HASCOMPONENT);
    UA_ExpandedNodeId lockedEx = UA_NODEID2EXPANDEDNODEID(locked);
    UA_ExpandedNodeId otherEx = UA_NODEID2EXPANDEDNODEID(UA_NODEID_NUMERIC(1, 80003));
    UA_Boolean lockAdd = (_i == 0);

    ck_assert_uint_eq(UA_Server_pushNodeOwner(server, server), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(UA_Server_transferNodeOwnership(server, locked, NULL),
                      UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(UA_Server_setNodeLocks(server, locked, lockAdd ?
                          UA_NODELOCK_ADDREFERENCES : UA_NODELOCK_DELETEREFERENCES),
                      UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(UA_Server_popNodeOwner(server), UA_STATUSCODE_GOOD);

    /* The application owns the other node, but not the Objects folder */
    ck_assert_uint_eq(UA_Server_addReference(server, locked, hasComponent, otherEx, true),
                      lockAdd ? UA_STATUSCODE_BADREFERENCENOTALLOWED : UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(UA_Server_deleteReference(server, objects, organizes, true, lockedEx, true),
                      lockAdd ? UA_STATUSCODE_GOOD : UA_STATUSCODE_BADREFERENCENOTALLOWED);
} END_TEST

/* The server can remove its own nodes despite the lock. But not others. */
START_TEST(deleteServerNode_locked) {
    UA_NodeId locked = UA_NODEID_NUMERIC(1, 80001);
    ck_assert_uint_eq(UA_Server_setNodeLocks(server, locked, UA_NODELOCK_DELETE),
                      UA_STATUSCODE_GOOD);
    lockServer(server);
    UA_StatusCode res = deleteServerNode(server, locked);
    unlockServer(server);
    ck_assert_uint_eq(res, UA_STATUSCODE_BADNODELETERIGHTS);

    ck_assert_uint_eq(UA_Server_pushNodeOwner(server, server), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(UA_Server_transferNodeOwnership(server, locked, NULL),
                      UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(UA_Server_deleteNode(server, locked, true),
                      UA_STATUSCODE_BADNODELETERIGHTS);
    ck_assert_uint_eq(UA_Server_popNodeOwner(server), UA_STATUSCODE_GOOD);
    lockServer(server);
    res = deleteServerNode(server, locked);
    unlockServer(server);
    ck_assert_uint_eq(res, UA_STATUSCODE_GOOD);
    UA_NodeClass nc;
    ck_assert_uint_eq(UA_Server_readNodeClass(server, locked, &nc),
                      UA_STATUSCODE_BADNODEIDUNKNOWN);
} END_TEST

/* === Session-specific access === */
static UA_StatusCode
readStatus(UA_Client *client, UA_NodeId id, UA_AttributeId attribute) {
    UA_ReadValueId rvi;
    UA_ReadValueId_init(&rvi);
    rvi.nodeId = id;
    rvi.attributeId = attribute;
    UA_DataValue dv = UA_Client_read(client, &rvi);
    UA_StatusCode res = dv.hasStatus ? dv.status : UA_STATUSCODE_GOOD;
    UA_DataValue_clear(&dv);
    return res;
}

static void
checkNodeHidden(UA_Client *client, UA_NodeId id, UA_Boolean hidden) {
    UA_StatusCode expected = hidden ? UA_STATUSCODE_BADNODEIDUNKNOWN : UA_STATUSCODE_GOOD;
    ck_assert_uint_eq(readStatus(client, id, UA_ATTRIBUTEID_VALUE), expected);
    ck_assert_uint_eq(readStatus(client, id, UA_ATTRIBUTEID_BROWSENAME), expected);

    UA_LocalizedText name = UA_LOCALIZEDTEXT("", "changed");
    UA_StatusCode res = UA_Client_writeDisplayNameAttribute(client, id, &name);
    ck_assert((res == UA_STATUSCODE_BADNODEIDUNKNOWN) == hidden);

    /* As the start and as the target of Browse */
    UA_BrowseDescription bd;
    UA_BrowseDescription_init(&bd);
    bd.nodeId = id;
    UA_BrowseResult br = UA_Client_browse(client, NULL, 0, &bd);
    ck_assert_uint_eq(br.statusCode, expected);
    UA_BrowseResult_clear(&br);
    bd.nodeId = UA_NS0ID(OBJECTSFOLDER);
    br = UA_Client_browse(client, NULL, 0, &bd);
    ck_assert_uint_eq(br.statusCode, UA_STATUSCODE_GOOD);
    UA_Boolean found = false;
    for(size_t i = 0; i < br.referencesSize; i++)
        found |= UA_NodeId_equal(&br.references[i].nodeId.nodeId, &id);
    ck_assert(found == !hidden);
    UA_BrowseResult_clear(&br);

    /* As the start of TranslateBrowsePathsToNodeIds */
    UA_RelativePathElement rpe;
    UA_RelativePathElement_init(&rpe);
    rpe.targetName = UA_QUALIFIEDNAME(1, "DoesNotExist");
    UA_BrowsePath bp;
    UA_BrowsePath_init(&bp);
    bp.startingNode = id;
    bp.relativePath.elementsSize = 1;
    bp.relativePath.elements = &rpe;
    UA_TranslateBrowsePathsToNodeIdsRequest req;
    UA_TranslateBrowsePathsToNodeIdsRequest_init(&req);
    req.browsePathsSize = 1;
    req.browsePaths = &bp;
    UA_TranslateBrowsePathsToNodeIdsResponse resp =
        UA_Client_Service_translateBrowsePathsToNodeIds(client, req);
    ck_assert_uint_eq(resp.resultsSize, 1);
    ck_assert_uint_eq(resp.results[0].statusCode,
                      hidden ? UA_STATUSCODE_BADNODEIDUNKNOWN : UA_STATUSCODE_BADNOMATCH);
    UA_TranslateBrowsePathsToNodeIdsResponse_clear(&resp);
}

static void
hideNode(UA_NodeId id) {
    UA_NodeLockMask locks;
    ck_assert_uint_eq(UA_Server_pushNodeOwner(server, server), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(UA_Server_transferNodeOwnership(server, id, NULL), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(UA_Server_getNodeLocks(server, id, &locks), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(UA_Server_setNodeLocks(server, id, locks | UA_NODELOCK_ACCESS),
                      UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(UA_Server_popNodeOwner(server), UA_STATUSCODE_GOOD);
}

START_TEST(nodeAccessCheck) {
    UA_NodeId id = UA_NODEID_NUMERIC(1, 80001);
    UA_Client *client = connectClient();
    checkNodeHidden(client, id, false);

    /* The bit has no meaning for the nodes of the application */
    ck_assert_uint_eq(UA_Server_setNodeLocks(server, id, UA_NODELOCK_ACCESS),
                      UA_STATUSCODE_GOOD);
    checkNodeHidden(client, id, false);

    hideNode(id);
    checkNodeHidden(client, id, true);
    ck_assert_uint_eq(UA_Server_setNodeLocks(server, id, 0), UA_STATUSCODE_BADINVALIDSTATE);

    /* The local API is not restricted */
    UA_QualifiedName bn;
    ck_assert_uint_eq(UA_Server_readBrowseName(server, id, &bn), UA_STATUSCODE_GOOD);
    UA_QualifiedName_clear(&bn);

    /* Visible after a change of the owner */
    ck_assert_uint_eq(UA_Server_transferNodeOwnership(server, id, server), UA_STATUSCODE_GOOD);
    checkNodeHidden(client, id, false);

    disconnectClient(client);
} END_TEST

/* Hidden nodes cannot be told apart from missing nodes */
static UA_StatusCode
readStatusEx(UA_Client *client, UA_NodeId id, UA_AttributeId attribute,
             char *encoding, char *range) {
    UA_ReadValueId rvi;
    UA_ReadValueId_init(&rvi);
    rvi.nodeId = id;
    rvi.attributeId = attribute;
    rvi.dataEncoding.name = UA_STRING(encoding);
    rvi.indexRange = UA_STRING(range);
    UA_DataValue dv = UA_Client_read(client, &rvi);
    UA_StatusCode res = dv.hasStatus ? dv.status : UA_STATUSCODE_GOOD;
    /* Timestamps would also make a difference */
    ck_assert(res != UA_STATUSCODE_BADNODEIDUNKNOWN ||
              (!dv.hasServerTimestamp && !dv.hasSourceTimestamp));
    UA_DataValue_clear(&dv);
    return res;
}

static UA_StatusCode
callStatus(UA_Client *client, UA_NodeId object, UA_NodeId method) {
    UA_Int32 val = 1;
    UA_Variant input;
    UA_Variant_setScalar(&input, &val, &UA_TYPES[UA_TYPES_INT32]);
    size_t outputSize = 0;
    UA_Variant *output = NULL;
    UA_StatusCode res = UA_Client_call(client, object, method, 1, &input,
                                       &outputSize, &output);
    UA_Array_delete(output, outputSize, &UA_TYPES[UA_TYPES_VARIANT]);
    return res;
}

#ifdef UA_ENABLE_HISTORIZING
static size_t historyCalls;

/* Uses the NodeId for the lookup, like a backend that does not ask the server */
static UA_StatusCode
testHistoryStatus(const UA_NodeId *id) {
    UA_NodeId known = UA_NODEID_NUMERIC(1, 80001);
    historyCalls++;
    return UA_NodeId_equal(id, &known) ? UA_STATUSCODE_GOOD : UA_STATUSCODE_BADNODEIDUNKNOWN;
}

static void
testReadRaw(UA_Server *s, void *hdbContext, const UA_NodeId *sessionId,
            void *sessionContext, const UA_RequestHeader *requestHeader,
            const UA_ReadRawModifiedDetails *details, UA_TimestampsToReturn ttr,
            UA_Boolean release, size_t nodesToReadSize,
            const UA_HistoryReadValueId *nodesToRead, UA_HistoryReadResponse *response,
            UA_HistoryData * const * const historyData) {
    (void)s; (void)hdbContext; (void)sessionId; (void)sessionContext; (void)requestHeader;
    (void)details; (void)ttr; (void)release; (void)historyData;
    for(size_t i = 0; i < nodesToReadSize; i++)
        response->results[i].statusCode = testHistoryStatus(&nodesToRead[i].nodeId);
}

static void
testUpdateData(UA_Server *s, void *hdbContext, const UA_NodeId *sessionId,
               void *sessionContext, const UA_RequestHeader *requestHeader,
               const UA_UpdateDataDetails *details, UA_HistoryUpdateResult *result) {
    (void)s; (void)hdbContext; (void)sessionId; (void)sessionContext; (void)requestHeader;
    result->statusCode = testHistoryStatus(&details->nodeId);
}

static void
testDeleteRaw(UA_Server *s, void *hdbContext, const UA_NodeId *sessionId,
              void *sessionContext, const UA_RequestHeader *requestHeader,
              const UA_DeleteRawModifiedDetails *details, UA_HistoryUpdateResult *result) {
    (void)s; (void)hdbContext; (void)sessionId; (void)sessionContext; (void)requestHeader;
    result->statusCode = testHistoryStatus(&details->nodeId);
}

static UA_StatusCode
historyUpdateStatus(UA_Client *client, void *details, const UA_DataType *type) {
    UA_ExtensionObject eo;
    UA_ExtensionObject_setValueNoDelete(&eo, details, type);
    UA_HistoryUpdateRequest req;
    UA_HistoryUpdateRequest_init(&req);
    req.historyUpdateDetails = &eo;
    req.historyUpdateDetailsSize = 1;
    UA_HistoryUpdateResponse resp = UA_Client_Service_historyUpdate(client, req);
    ck_assert_uint_eq(resp.resultsSize, 1);
    UA_StatusCode res = resp.results[0].statusCode;
    UA_HistoryUpdateResponse_clear(&resp);
    return res;
}

static UA_StatusCode
historyReadStatus(UA_Client *client, UA_NodeId id, UA_NodeId second,
                  UA_StatusCode *secondStatus) {
    UA_ReadRawModifiedDetails details;
    UA_ReadRawModifiedDetails_init(&details);
    UA_HistoryReadValueId ids[2];
    UA_HistoryReadValueId_init(&ids[0]);
    UA_HistoryReadValueId_init(&ids[1]);
    ids[0].nodeId = id;
    ids[1].nodeId = second;
    UA_HistoryReadRequest req;
    UA_HistoryReadRequest_init(&req);
    UA_ExtensionObject_setValueNoDelete(&req.historyReadDetails, &details,
                                        &UA_TYPES[UA_TYPES_READRAWMODIFIEDDETAILS]);
    req.nodesToRead = ids;
    req.nodesToReadSize = 2;
    UA_HistoryReadResponse resp = UA_Client_Service_historyRead(client, req);
    ck_assert_uint_eq(resp.responseHeader.serviceResult, UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(resp.resultsSize, 2);
    UA_StatusCode res = resp.results[0].statusCode;
    *secondStatus = resp.results[1].statusCode;
    UA_HistoryReadResponse_clear(&resp);
    return res;
}
#endif

#define HIDDEN_CODES 24

/* Returns the StatusCode of every operation on the node */
static size_t
allStatusCodes(UA_Client *client, UA_NodeId id, UA_StatusCode *codes) {
    UA_NodeId objects = UA_NS0ID(OBJECTSFOLDER);
    UA_NodeId organizes = UA_NS0ID(ORGANIZES);
    UA_NodeId visible = UA_NODEID_NUMERIC(1, 80003);
    UA_ExpandedNodeId idEx = UA_NODEID2EXPANDEDNODEID(id);
    UA_ExpandedNodeId visibleEx = UA_NODEID2EXPANDEDNODEID(visible);
    size_t n = 0;

    /* Read and Write */
    codes[n++] = readStatusEx(client, id, UA_ATTRIBUTEID_VALUE, "", "");
    codes[n++] = readStatusEx(client, id, UA_ATTRIBUTEID_VALUE, "Default XML", "");
    codes[n++] = readStatusEx(client, id, UA_ATTRIBUTEID_VALUE, "unknown", "");
    codes[n++] = readStatusEx(client, id, UA_ATTRIBUTEID_BROWSENAME, "", "1");
    codes[n++] = readStatusEx(client, id, UA_ATTRIBUTEID_INVERSENAME, "", "");
    UA_Double wrongType = 1.0;
    UA_Variant value;
    UA_Variant_setScalar(&value, &wrongType, &UA_TYPES[UA_TYPES_DOUBLE]);
    codes[n++] = UA_Client_writeValueAttribute(client, id, &value);

    /* Call */
    codes[n++] = callStatus(client, objects, id);
    codes[n++] = callStatus(client, id, UA_NODEID_NUMERIC(1, 80002));
    codes[n++] = callStatus(client, id, id);

    /* References, as the source, as the target and both */
    UA_NodeClass none = UA_NODECLASS_UNSPECIFIED;
    codes[n++] = UA_Client_addReference(client, id, organizes, true, UA_STRING_NULL,
                                        visibleEx, none);
    codes[n++] = UA_Client_addReference(client, visible, organizes, true, UA_STRING_NULL,
                                        idEx, none);
    codes[n++] = UA_Client_addReference(client, visible, organizes, true, UA_STRING_NULL,
                                        idEx, UA_NODECLASS_VIEW);
    codes[n++] = UA_Client_addReference(client, id, organizes, true, UA_STRING_NULL,
                                        idEx, none);
    codes[n++] = UA_Client_deleteReference(client, objects, organizes, true, idEx, true);
    codes[n++] = UA_Client_deleteReference(client, id, organizes, false,
                                           UA_NODEID2EXPANDEDNODEID(objects), true);
    codes[n++] = UA_Client_deleteReference(client, id, organizes, true, idEx, true);

    /* Nodes */
    codes[n++] = UA_Client_addVariableNode(client, UA_NODEID_NULL, id, organizes,
                                           UA_QUALIFIEDNAME(1, "Child"),
                                           UA_NS0ID(BASEDATAVARIABLETYPE),
                                           UA_VariableAttributes_default, NULL);
    codes[n++] = UA_Client_deleteNode(client, id, true);

#ifdef UA_ENABLE_SUBSCRIPTIONS
    UA_CreateSubscriptionResponse sub =
        UA_Client_Subscriptions_create(client, UA_CreateSubscriptionRequest_default(),
                                       NULL, NULL, NULL);
    ck_assert_uint_eq(sub.responseHeader.serviceResult, UA_STATUSCODE_GOOD);
    UA_MonitoredItemCreateResult mon =
        UA_Client_MonitoredItems_createDataChange(client, sub.subscriptionId,
                                                  UA_TIMESTAMPSTORETURN_BOTH,
                                                  UA_MonitoredItemCreateRequest_default(id),
                                                  NULL, NULL, NULL);
    codes[n++] = mon.statusCode;
    UA_MonitoredItemCreateResult_clear(&mon);
    UA_Client_Subscriptions_deleteSingle(client, sub.subscriptionId);
#endif

#ifdef UA_ENABLE_HISTORIZING
    codes[n] = historyReadStatus(client, id, visible, &codes[n+1]);
    n += 2;
    UA_UpdateDataDetails update;
    UA_UpdateDataDetails_init(&update);
    update.nodeId = id;
    codes[n++] = historyUpdateStatus(client, &update, &UA_TYPES[UA_TYPES_UPDATEDATADETAILS]);
    UA_DeleteRawModifiedDetails del;
    UA_DeleteRawModifiedDetails_init(&del);
    del.nodeId = id;
    codes[n++] = historyUpdateStatus(client, &del,
                                     &UA_TYPES[UA_TYPES_DELETERAWMODIFIEDDETAILS]);
#endif
    ck_assert_uint_le(n, HIDDEN_CODES);
    return n;
}

START_TEST(hiddenLikeMissing) {
    UA_NodeId ids[2] = {UA_NODEID_NUMERIC(1, 80001), UA_NODEID_NUMERIC(1, 80002)};
    UA_NodeId hidden = ids[_i % 2];
    UA_Boolean strict = (_i >= 2); /* The Roles don't allow anything */
#ifdef UA_ENABLE_HISTORIZING
    UA_HistoryDatabase *hdb = &UA_Server_getConfig(server)->historyDatabase;
    hdb->context = &historyCalls;
    hdb->readRaw = testReadRaw;
    hdb->updateData = testUpdateData;
    hdb->deleteRawModified = testDeleteRaw;
    historyCalls = 0;
#endif
    /* The locks must not make a difference */
    ck_assert_uint_eq(UA_Server_setNodeLocks(server, hidden, UA_NODELOCK_DELETE |
                                             UA_NODELOCK_ADDREFERENCES |
                                             UA_NODELOCK_DELETEREFERENCES),
                      UA_STATUSCODE_GOOD);
    hideNode(hidden);

    UA_Client *client = connectClient();
#ifdef UA_ENABLE_RBAC
    UA_Server_getConfig(server)->allPermissionsForAnonymous = !strict;
#endif
    UA_StatusCode missingCodes[HIDDEN_CODES];
    UA_StatusCode hiddenCodes[HIDDEN_CODES];
    size_t missingSize =
        allStatusCodes(client, UA_NODEID_NUMERIC(1, 99999), missingCodes);
    size_t hiddenSize = allStatusCodes(client, hidden, hiddenCodes);
    ck_assert_uint_eq(missingSize, hiddenSize);
    for(size_t i = 0; i < hiddenSize; i++) {
        ck_assert_msg(hiddenCodes[i] == missingCodes[i], "Operation %u: hidden %s, missing %s",
                      (unsigned)i, UA_StatusCode_name(hiddenCodes[i]),
                      UA_StatusCode_name(missingCodes[i]));
        ck_assert_uint_ne(hiddenCodes[i], UA_STATUSCODE_GOOD);
        ck_assert(strict || hiddenCodes[i] != UA_STATUSCODE_BADUSERACCESSDENIED);
    }
#ifdef UA_ENABLE_HISTORIZING
    ck_assert_uint_gt(historyCalls, 0);
    /* Other nodes of the same request are not affected */
    if(_i % 2 == 1) {
        UA_StatusCode second;
        ck_assert_uint_eq(historyReadStatus(client, ids[1], ids[0], &second),
                          UA_STATUSCODE_BADNODEIDUNKNOWN);
        ck_assert_uint_eq(second, UA_STATUSCODE_GOOD);
    }
    memset(hdb, 0, sizeof(UA_HistoryDatabase));
#endif
    disconnectClient(client);

    /* Nothing was changed */
    UA_NodeClass nc;
    ck_assert_uint_eq(UA_Server_readNodeClass(server, hidden, &nc), UA_STATUSCODE_GOOD);
} END_TEST

START_TEST(deleteParentOfHiddenNode) {
    UA_NodeId parent, child;
    ck_assert_uint_eq(UA_Server_addObjectNode(server, UA_NODEID_NULL, UA_NS0ID(OBJECTSFOLDER),
        UA_NS0ID(ORGANIZES), UA_QUALIFIEDNAME(1, "Parent"), UA_NS0ID(FOLDERTYPE),
        UA_ObjectAttributes_default, NULL, &parent), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(UA_Server_addObjectNode(server, UA_NODEID_NULL, parent,
        UA_NS0ID(ORGANIZES), UA_QUALIFIEDNAME(1, "Child"), UA_NS0ID(FOLDERTYPE),
        UA_ObjectAttributes_default, NULL, &child), UA_STATUSCODE_GOOD);
    hideNode(child);

    /* Only children with the same owner are deleted */
    ck_assert_uint_eq(UA_Server_pushNodeOwner(server, server), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(UA_Server_transferNodeOwnership(server, parent, NULL),
                      UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(UA_Server_popNodeOwner(server), UA_STATUSCODE_GOOD);

    UA_Client *client = connectClient();
    ck_assert_uint_eq(UA_Client_deleteNode(client, parent, true),
                      UA_STATUSCODE_BADUSERACCESSDENIED);
    disconnectClient(client);
    UA_NodeClass nc;
    ck_assert_uint_eq(UA_Server_readNodeClass(server, parent, &nc), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(UA_Server_readNodeClass(server, child, &nc), UA_STATUSCODE_GOOD);

    /* The local API is not restricted */
    ck_assert_uint_eq(UA_Server_deleteNode(server, parent, true), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(UA_Server_readNodeClass(server, child, &nc),
                      UA_STATUSCODE_BADNODEIDUNKNOWN);
} END_TEST

/* === addMethodNodeEx === */
START_TEST(addMethodNodeEx_test) {
    UA_Argument inputArg;
    UA_Argument_init(&inputArg);
    inputArg.name = UA_STRING("in");
    inputArg.dataType = UA_TYPES[UA_TYPES_INT32].typeId;
    inputArg.valueRank = UA_VALUERANK_SCALAR;
    UA_Argument outputArg;
    UA_Argument_init(&outputArg);
    outputArg.name = UA_STRING("out");
    outputArg.dataType = UA_TYPES[UA_TYPES_INT32].typeId;
    outputArg.valueRank = UA_VALUERANK_SCALAR;

    UA_MethodAttributes methAttr = UA_MethodAttributes_default;
    methAttr.executable = true;
    methAttr.userExecutable = true;

    UA_NodeId inputId = UA_NODEID_STRING(1, "MethodEx.InputArguments");
    UA_NodeId outputId = UA_NODEID_NUMERIC(1, 80012);
    UA_NodeId outInputArgNodeId = UA_NODEID_NULL;
    UA_NodeId outOutputArgNodeId = UA_NODEID_NULL;
    UA_NodeId outMethodNodeId = UA_NODEID_NULL;

    UA_StatusCode res = UA_Server_addMethodNodeEx(server,
        UA_NODEID_NUMERIC(1, 80010),
        UA_NODEID_NUMERIC(0, UA_NS0ID_OBJECTSFOLDER),
        UA_NODEID_NUMERIC(0, UA_NS0ID_HASCOMPONENT),
        UA_QUALIFIEDNAME(1, "MethodEx"),
        methAttr, myTestMethod,
        1, &inputArg, inputId, &outInputArgNodeId,
        1, &outputArg, outputId, &outOutputArgNodeId,
        NULL, &outMethodNodeId);
    ck_assert_uint_eq(res, UA_STATUSCODE_GOOD);
    ck_assert(!UA_NodeId_isNull(&outMethodNodeId));
    ck_assert(UA_NodeId_equal(&inputId, &outInputArgNodeId));
    ck_assert(UA_NodeId_equal(&outputId, &outOutputArgNodeId));
    UA_NodeId_clear(&outInputArgNodeId);
    UA_NodeId_clear(&outOutputArgNodeId);
    UA_NodeId_clear(&outMethodNodeId);
} END_TEST

/* === valueCallback === */
START_TEST(valueCallback_test) {
    UA_ValueCallback cb;
    cb.onRead = onRead;
    cb.onWrite = onWrite;
    UA_StatusCode res = UA_Server_setVariableNode_valueCallback(server,
        UA_NODEID_NUMERIC(1, 80001), cb);
    ck_assert_uint_eq(res, UA_STATUSCODE_GOOD);

    /* Read to trigger onRead */
    UA_Variant out;
    UA_Variant_init(&out);
    res = UA_Server_readValue(server, UA_NODEID_NUMERIC(1, 80001), &out);
    ck_assert_uint_eq(res, UA_STATUSCODE_GOOD);
    UA_Variant_clear(&out);

    /* Write to trigger onWrite */
    UA_Int32 newVal = 555;
    UA_Variant wv;
    UA_Variant_setScalar(&wv, &newVal, &UA_TYPES[UA_TYPES_INT32]);
    res = UA_Server_writeValue(server, UA_NODEID_NUMERIC(1, 80001), wv);
    ck_assert_uint_eq(res, UA_STATUSCODE_GOOD);
} END_TEST

/* === Client browse / browseNext / translateBrowsePath (highlevel) === */
START_TEST(clientBrowse_highlevel) {
    UA_Client *client = connectClient();
    UA_BrowseDescription bd;
    UA_BrowseDescription_init(&bd);
    bd.nodeId = UA_NODEID_NUMERIC(0, UA_NS0ID_OBJECTSFOLDER);
    bd.resultMask = UA_BROWSERESULTMASK_ALL;
    bd.browseDirection = UA_BROWSEDIRECTION_FORWARD;
    bd.referenceTypeId = UA_NODEID_NUMERIC(0, UA_NS0ID_ORGANIZES);

    UA_BrowseResult res = UA_Client_browse(client, NULL, 2, &bd);
    ck_assert_uint_eq(res.statusCode, UA_STATUSCODE_GOOD);
    ck_assert(res.referencesSize > 0);

    /* Always try browseNext, even if no continuationPoint */
    UA_BrowseResult next = UA_Client_browseNext(client, true,
                                                 res.continuationPoint);
    UA_BrowseResult_clear(&next);
    UA_BrowseResult_clear(&res);

    disconnectClient(client);
} END_TEST

START_TEST(clientTranslate_highlevel) {
    UA_Client *client = connectClient();
    UA_BrowsePath bp;
    UA_BrowsePath_init(&bp);
    bp.startingNode = UA_NODEID_NUMERIC(0, UA_NS0ID_OBJECTSFOLDER);
    UA_RelativePathElement rpe;
    UA_RelativePathElement_init(&rpe);
    rpe.targetName = UA_QUALIFIEDNAME(0, "Server");
    rpe.referenceTypeId = UA_NODEID_NUMERIC(0, UA_NS0ID_ORGANIZES);
    bp.relativePath.elements = &rpe;
    bp.relativePath.elementsSize = 1;

    UA_BrowsePathResult res = UA_Client_translateBrowsePathToNodeIds(client, &bp);
    ck_assert_uint_eq(res.statusCode, UA_STATUSCODE_GOOD);
    ck_assert(res.targetsSize > 0);
    UA_BrowsePathResult_clear(&res);

    disconnectClient(client);
} END_TEST

/* === Async add node variants === */
static void asyncAddNodeCb(UA_Client *client, void *userdata,
                           UA_UInt32 requestId, UA_AddNodesResponse *resp) {
    (void)client; (void)userdata; (void)requestId; (void)resp;
}

START_TEST(asyncAddVariable) {
    UA_Client *client = connectClient();
    UA_VariableAttributes attr = UA_VariableAttributes_default;
    UA_UInt32 reqId = 0;
    UA_StatusCode res = UA_Client_addVariableNode_async(client,
        UA_NODEID_NUMERIC(1, 80100),
        UA_NODEID_NUMERIC(0, UA_NS0ID_OBJECTSFOLDER),
        UA_NODEID_NUMERIC(0, UA_NS0ID_ORGANIZES),
        UA_QUALIFIEDNAME(1, "AsyncVar"),
        UA_NODEID_NUMERIC(0, UA_NS0ID_BASEDATAVARIABLETYPE),
        attr, NULL, asyncAddNodeCb, NULL, &reqId);
    ck_assert_uint_eq(res, UA_STATUSCODE_GOOD);
    for(int i = 0; i < 10; i++) UA_Client_run_iterate(client, 50);
    disconnectClient(client);
} END_TEST

START_TEST(asyncAddObject) {
    UA_Client *client = connectClient();
    UA_ObjectAttributes attr = UA_ObjectAttributes_default;
    UA_UInt32 reqId = 0;
    UA_StatusCode res = UA_Client_addObjectNode_async(client,
        UA_NODEID_NUMERIC(1, 80101),
        UA_NODEID_NUMERIC(0, UA_NS0ID_OBJECTSFOLDER),
        UA_NODEID_NUMERIC(0, UA_NS0ID_ORGANIZES),
        UA_QUALIFIEDNAME(1, "AsyncObj"),
        UA_NODEID_NUMERIC(0, UA_NS0ID_BASEOBJECTTYPE),
        attr, NULL, asyncAddNodeCb, NULL, &reqId);
    ck_assert_uint_eq(res, UA_STATUSCODE_GOOD);
    for(int i = 0; i < 10; i++) UA_Client_run_iterate(client, 50);
    disconnectClient(client);
} END_TEST

START_TEST(asyncAddObjectType) {
    UA_Client *client = connectClient();
    UA_ObjectTypeAttributes attr = UA_ObjectTypeAttributes_default;
    UA_UInt32 reqId = 0;
    UA_StatusCode res = UA_Client_addObjectTypeNode_async(client,
        UA_NODEID_NUMERIC(1, 80102),
        UA_NODEID_NUMERIC(0, UA_NS0ID_BASEOBJECTTYPE),
        UA_NODEID_NUMERIC(0, UA_NS0ID_HASSUBTYPE),
        UA_QUALIFIEDNAME(1, "AsyncObjType"),
        attr, NULL, asyncAddNodeCb, NULL, &reqId);
    ck_assert_uint_eq(res, UA_STATUSCODE_GOOD);
    for(int i = 0; i < 10; i++) UA_Client_run_iterate(client, 50);
    disconnectClient(client);
} END_TEST

START_TEST(asyncAddVariableType) {
    UA_Client *client = connectClient();
    UA_VariableTypeAttributes attr = UA_VariableTypeAttributes_default;
    UA_UInt32 reqId = 0;
    UA_StatusCode res = UA_Client_addVariableTypeNode_async(client,
        UA_NODEID_NUMERIC(1, 80103),
        UA_NODEID_NUMERIC(0, UA_NS0ID_BASEDATAVARIABLETYPE),
        UA_NODEID_NUMERIC(0, UA_NS0ID_HASSUBTYPE),
        UA_QUALIFIEDNAME(1, "AsyncVarType"),
        attr, NULL, asyncAddNodeCb, NULL, &reqId);
    ck_assert_uint_eq(res, UA_STATUSCODE_GOOD);
    for(int i = 0; i < 10; i++) UA_Client_run_iterate(client, 50);
    disconnectClient(client);
} END_TEST

START_TEST(asyncAddView) {
    UA_Client *client = connectClient();
    UA_ViewAttributes attr = UA_ViewAttributes_default;
    UA_UInt32 reqId = 0;
    UA_StatusCode res = UA_Client_addViewNode_async(client,
        UA_NODEID_NUMERIC(1, 80104),
        UA_NODEID_NUMERIC(0, UA_NS0ID_VIEWSFOLDER),
        UA_NODEID_NUMERIC(0, UA_NS0ID_ORGANIZES),
        UA_QUALIFIEDNAME(1, "AsyncView"),
        attr, NULL, asyncAddNodeCb, NULL, &reqId);
    ck_assert_uint_eq(res, UA_STATUSCODE_GOOD);
    for(int i = 0; i < 10; i++) UA_Client_run_iterate(client, 50);
    disconnectClient(client);
} END_TEST

START_TEST(asyncAddRefType) {
    UA_Client *client = connectClient();
    UA_ReferenceTypeAttributes attr = UA_ReferenceTypeAttributes_default;
    UA_UInt32 reqId = 0;
    UA_StatusCode res = UA_Client_addReferenceTypeNode_async(client,
        UA_NODEID_NUMERIC(1, 80105),
        UA_NODEID_NUMERIC(0, UA_NS0ID_ORGANIZES),
        UA_NODEID_NUMERIC(0, UA_NS0ID_HASSUBTYPE),
        UA_QUALIFIEDNAME(1, "AsyncRefType"),
        attr, NULL, asyncAddNodeCb, NULL, &reqId);
    ck_assert_uint_eq(res, UA_STATUSCODE_GOOD);
    for(int i = 0; i < 10; i++) UA_Client_run_iterate(client, 50);
    disconnectClient(client);
} END_TEST

START_TEST(asyncAddDataType) {
    UA_Client *client = connectClient();
    UA_DataTypeAttributes attr = UA_DataTypeAttributes_default;
    UA_UInt32 reqId = 0;
    UA_StatusCode res = UA_Client_addDataTypeNode_async(client,
        UA_NODEID_NUMERIC(1, 80106),
        UA_NODEID_NUMERIC(0, UA_NS0ID_BASEDATATYPE),
        UA_NODEID_NUMERIC(0, UA_NS0ID_HASSUBTYPE),
        UA_QUALIFIEDNAME(1, "AsyncDataType"),
        attr, NULL, asyncAddNodeCb, NULL, &reqId);
    ck_assert_uint_eq(res, UA_STATUSCODE_GOOD);
    for(int i = 0; i < 10; i++) UA_Client_run_iterate(client, 50);
    disconnectClient(client);
} END_TEST

START_TEST(asyncAddMethod) {
    UA_Client *client = connectClient();
    UA_MethodAttributes attr = UA_MethodAttributes_default;
    attr.executable = true;
    attr.userExecutable = true;
    UA_UInt32 reqId = 0;
    UA_StatusCode res = UA_Client_addMethodNode_async(client,
        UA_NODEID_NUMERIC(1, 80107),
        UA_NODEID_NUMERIC(0, UA_NS0ID_OBJECTSFOLDER),
        UA_NODEID_NUMERIC(0, UA_NS0ID_HASCOMPONENT),
        UA_QUALIFIEDNAME(1, "AsyncMethod"),
        attr, NULL, asyncAddNodeCb, NULL, &reqId);
    ck_assert_uint_eq(res, UA_STATUSCODE_GOOD);
    for(int i = 0; i < 10; i++) UA_Client_run_iterate(client, 50);
    disconnectClient(client);
} END_TEST

/* === Async writes (additional) === */
static void asyncWriteResp(UA_Client *c, void *ud, UA_UInt32 rId,
                           UA_WriteResponse *wr) {
    (void)c; (void)ud; (void)rId; (void)wr;
}

START_TEST(asyncWriteNodeId) {
    UA_Client *client = connectClient();
    UA_NodeId nid = UA_NODEID_NUMERIC(1, 80001);
    UA_UInt32 reqId = 0;
    UA_Client_writeNodeIdAttribute_async(client,
        UA_NODEID_NUMERIC(1, 80001), &nid, asyncWriteResp, NULL, &reqId);
    for(int i = 0; i < 10; i++) UA_Client_run_iterate(client, 50);
    disconnectClient(client);
} END_TEST

START_TEST(asyncWriteNodeClass) {
    UA_Client *client = connectClient();
    UA_NodeClass nc = UA_NODECLASS_VARIABLE;
    UA_UInt32 reqId = 0;
    UA_Client_writeNodeClassAttribute_async(client,
        UA_NODEID_NUMERIC(1, 80001), &nc, asyncWriteResp, NULL, &reqId);
    for(int i = 0; i < 10; i++) UA_Client_run_iterate(client, 50);
    disconnectClient(client);
} END_TEST

START_TEST(asyncWriteBrowseName) {
    UA_Client *client = connectClient();
    UA_QualifiedName bn = UA_QUALIFIEDNAME(1, "newname");
    UA_UInt32 reqId = 0;
    UA_Client_writeBrowseNameAttribute_async(client,
        UA_NODEID_NUMERIC(1, 80001), &bn, asyncWriteResp, NULL, &reqId);
    for(int i = 0; i < 10; i++) UA_Client_run_iterate(client, 50);
    disconnectClient(client);
} END_TEST

START_TEST(asyncWriteIsAbstract) {
    UA_Client *client = connectClient();
    UA_Boolean ia = false;
    UA_UInt32 reqId = 0;
    UA_Client_writeIsAbstractAttribute_async(client,
        UA_NODEID_NUMERIC(0, UA_NS0ID_BASEOBJECTTYPE), &ia, asyncWriteResp, NULL, &reqId);
    for(int i = 0; i < 10; i++) UA_Client_run_iterate(client, 50);
    disconnectClient(client);
} END_TEST

START_TEST(asyncWriteSymmetric) {
    UA_Client *client = connectClient();
    UA_Boolean sym = false;
    UA_UInt32 reqId = 0;
    UA_Client_writeSymmetricAttribute_async(client,
        UA_NODEID_NUMERIC(0, UA_NS0ID_ORGANIZES), &sym, asyncWriteResp, NULL, &reqId);
    for(int i = 0; i < 10; i++) UA_Client_run_iterate(client, 50);
    disconnectClient(client);
} END_TEST

START_TEST(asyncWriteInverseName) {
    UA_Client *client = connectClient();
    UA_LocalizedText inv = UA_LOCALIZEDTEXT("en", "InverseTest");
    UA_UInt32 reqId = 0;
    UA_Client_writeInverseNameAttribute_async(client,
        UA_NODEID_NUMERIC(0, UA_NS0ID_ORGANIZES), &inv, asyncWriteResp, NULL, &reqId);
    for(int i = 0; i < 10; i++) UA_Client_run_iterate(client, 50);
    disconnectClient(client);
} END_TEST

START_TEST(asyncWriteContainsNoLoops) {
    UA_Client *client = connectClient();
    UA_Boolean cnl = false;
    UA_UInt32 reqId = 0;
    UA_Client_writeContainsNoLoopsAttribute_async(client,
        UA_NODEID_NUMERIC(0, UA_NS0ID_VIEWSFOLDER), &cnl, asyncWriteResp, NULL, &reqId);
    for(int i = 0; i < 10; i++) UA_Client_run_iterate(client, 50);
    disconnectClient(client);
} END_TEST

START_TEST(asyncWriteEventNotifier) {
    UA_Client *client = connectClient();
    UA_Byte en = 0;
    UA_UInt32 reqId = 0;
    UA_Client_writeEventNotifierAttribute_async(client,
        UA_NODEID_NUMERIC(0, UA_NS0ID_SERVER), &en, asyncWriteResp, NULL, &reqId);
    for(int i = 0; i < 10; i++) UA_Client_run_iterate(client, 50);
    disconnectClient(client);
} END_TEST

START_TEST(asyncWriteDataType) {
    UA_Client *client = connectClient();
    UA_NodeId dt = UA_NODEID_NUMERIC(0, UA_NS0ID_INT32);
    UA_UInt32 reqId = 0;
    UA_Client_writeDataTypeAttribute_async(client,
        UA_NODEID_NUMERIC(1, 80001), &dt, asyncWriteResp, NULL, &reqId);
    for(int i = 0; i < 10; i++) UA_Client_run_iterate(client, 50);
    disconnectClient(client);
} END_TEST

START_TEST(asyncWriteValueRank) {
    UA_Client *client = connectClient();
    UA_Int32 vr = UA_VALUERANK_SCALAR;
    UA_UInt32 reqId = 0;
    UA_Client_writeValueRankAttribute_async(client,
        UA_NODEID_NUMERIC(1, 80001), &vr, asyncWriteResp, NULL, &reqId);
    for(int i = 0; i < 10; i++) UA_Client_run_iterate(client, 50);
    disconnectClient(client);
} END_TEST

START_TEST(asyncWriteAccessLevel) {
    UA_Client *client = connectClient();
    UA_Byte al = UA_ACCESSLEVELMASK_READ | UA_ACCESSLEVELMASK_WRITE;
    UA_UInt32 reqId = 0;
    UA_Client_writeAccessLevelAttribute_async(client,
        UA_NODEID_NUMERIC(1, 80001), &al, asyncWriteResp, NULL, &reqId);
    for(int i = 0; i < 10; i++) UA_Client_run_iterate(client, 50);
    disconnectClient(client);
} END_TEST

START_TEST(asyncWriteMinSampling) {
    UA_Client *client = connectClient();
    UA_Double ms = 100.0;
    UA_UInt32 reqId = 0;
    UA_Client_writeMinimumSamplingIntervalAttribute_async(client,
        UA_NODEID_NUMERIC(1, 80001), &ms, asyncWriteResp, NULL, &reqId);
    for(int i = 0; i < 10; i++) UA_Client_run_iterate(client, 50);
    disconnectClient(client);
} END_TEST

START_TEST(asyncWriteHistorizing) {
    UA_Client *client = connectClient();
    UA_Boolean h = false;
    UA_UInt32 reqId = 0;
    UA_Client_writeHistorizingAttribute_async(client,
        UA_NODEID_NUMERIC(1, 80001), &h, asyncWriteResp, NULL, &reqId);
    for(int i = 0; i < 10; i++) UA_Client_run_iterate(client, 50);
    disconnectClient(client);
} END_TEST

START_TEST(asyncWriteExecutable) {
    UA_Client *client = connectClient();
    UA_Boolean e = true;
    UA_UInt32 reqId = 0;
    UA_Client_writeExecutableAttribute_async(client,
        UA_NODEID_NUMERIC(1, 80002), &e, asyncWriteResp, NULL, &reqId);
    for(int i = 0; i < 10; i++) UA_Client_run_iterate(client, 50);
    disconnectClient(client);
} END_TEST

START_TEST(asyncWriteAccessLevelEx) {
    UA_Client *client = connectClient();
    UA_UInt32 ale = 3;
    UA_UInt32 reqId = 0;
    UA_Client_writeAccessLevelExAttribute_async(client,
        UA_NODEID_NUMERIC(1, 80001), &ale, asyncWriteResp, NULL, &reqId);
    for(int i = 0; i < 10; i++) UA_Client_run_iterate(client, 50);
    disconnectClient(client);
} END_TEST

#ifdef UA_ENABLE_SUBSCRIPTIONS
/* === SetTriggering via client === */
START_TEST(setTriggering_test) {
    UA_Client *client = connectClient();

    /* Create subscription */
    UA_CreateSubscriptionRequest subReq = UA_CreateSubscriptionRequest_default();
    UA_CreateSubscriptionResponse subResp =
        UA_Client_Subscriptions_create(client, subReq, NULL, NULL, NULL);
    ck_assert_uint_eq(subResp.responseHeader.serviceResult, UA_STATUSCODE_GOOD);
    UA_UInt32 subId = subResp.subscriptionId;

    /* Create two monitored items */
    UA_MonitoredItemCreateRequest miReq1 =
        UA_MonitoredItemCreateRequest_default(UA_NODEID_NUMERIC(1, 80001));
    UA_MonitoredItemCreateResult miRes1 =
        UA_Client_MonitoredItems_createDataChange(client, subId,
            UA_TIMESTAMPSTORETURN_BOTH, miReq1, NULL, NULL, NULL);
    ck_assert_uint_eq(miRes1.statusCode, UA_STATUSCODE_GOOD);

    UA_MonitoredItemCreateRequest miReq2 =
        UA_MonitoredItemCreateRequest_default(UA_NODEID_NUMERIC(1, 80003));
    /* Set sampling mode so we can use it as triggered item */
    miReq2.monitoringMode = UA_MONITORINGMODE_SAMPLING;
    UA_MonitoredItemCreateResult miRes2 =
        UA_Client_MonitoredItems_createDataChange(client, subId,
            UA_TIMESTAMPSTORETURN_BOTH, miReq2, NULL, NULL, NULL);
    ck_assert_uint_eq(miRes2.statusCode, UA_STATUSCODE_GOOD);

    /* SetTriggering: Add link */
    UA_SetTriggeringRequest trigReq;
    UA_SetTriggeringRequest_init(&trigReq);
    trigReq.subscriptionId = subId;
    trigReq.triggeringItemId = miRes1.monitoredItemId;
    trigReq.linksToAddSize = 1;
    UA_UInt32 linkToAdd = miRes2.monitoredItemId;
    trigReq.linksToAdd = &linkToAdd;

    UA_SetTriggeringResponse trigResp =
        UA_Client_MonitoredItems_setTriggering(client, trigReq);
    ck_assert_uint_eq(trigResp.responseHeader.serviceResult, UA_STATUSCODE_GOOD);
    UA_SetTriggeringResponse_clear(&trigResp);

    /* SetTriggering: Remove link */
    UA_SetTriggeringRequest trigReq2;
    UA_SetTriggeringRequest_init(&trigReq2);
    trigReq2.subscriptionId = subId;
    trigReq2.triggeringItemId = miRes1.monitoredItemId;
    trigReq2.linksToRemoveSize = 1;
    trigReq2.linksToRemove = &linkToAdd;

    UA_SetTriggeringResponse trigResp2 =
        UA_Client_MonitoredItems_setTriggering(client, trigReq2);
    ck_assert_uint_eq(trigResp2.responseHeader.serviceResult, UA_STATUSCODE_GOOD);
    UA_SetTriggeringResponse_clear(&trigResp2);

    /* Cleanup */
    UA_Client_Subscriptions_deleteSingle(client, subId);
    disconnectClient(client);
} END_TEST
#endif /* UA_ENABLE_SUBSCRIPTIONS */

static Suite *testSuite_nodeManagement(void) {
    TCase *tc_ctx = tcase_create("NodeContext");
    tcase_add_checked_fixture(tc_ctx, setup, teardown);
    tcase_add_test(tc_ctx, nodeOwnership);
    tcase_add_test(tc_ctx, nodeOwnerStack);
    tcase_add_test(tc_ctx, driverOwnerSlots);
    tcase_add_test(tc_ctx, deleteNodeRespectsOwnership);
    tcase_add_test(tc_ctx, deleteChildTransferredByAccessHook);
    tcase_add_test(tc_ctx, ownershipOfMethodArguments);
    tcase_add_test(tc_ctx, nodeLocks);
    tcase_add_test(tc_ctx, nodeLocks_ownerBits);
    tcase_add_test(tc_ctx, nodeLockReferences);
    tcase_add_loop_test(tc_ctx, nodeLockReferences_separate, 0, 2);
    tcase_add_test(tc_ctx, deleteServerNode_locked);
    tcase_add_test(tc_ctx, nodeAccessCheck);
#ifdef UA_ENABLE_RBAC
    tcase_add_loop_test(tc_ctx, hiddenLikeMissing, 0, 4);
#else
    tcase_add_loop_test(tc_ctx, hiddenLikeMissing, 0, 2);
#endif
    tcase_add_test(tc_ctx, deleteParentOfHiddenNode);
    tcase_add_test(tc_ctx, nodeContext_getSet);
    tcase_add_test(tc_ctx, nodeContext_badNode);
    tcase_add_test(tc_ctx, setDynamic);
    tcase_add_test(tc_ctx, methodCallback_getSet);
    tcase_add_test(tc_ctx, addMethodNodeEx_test);
    tcase_add_test(tc_ctx, valueCallback_test);

    TCase *tc_browse = tcase_create("ClientBrowseHL");
    tcase_add_checked_fixture(tc_browse, setup, teardown);
    tcase_add_test(tc_browse, clientBrowse_highlevel);
    tcase_add_test(tc_browse, clientTranslate_highlevel);

    TCase *tc_asyncAdd = tcase_create("AsyncAddNodes");
    tcase_add_checked_fixture(tc_asyncAdd, setup, teardown);
    tcase_add_test(tc_asyncAdd, asyncAddVariable);
    tcase_add_test(tc_asyncAdd, asyncAddObject);
    tcase_add_test(tc_asyncAdd, asyncAddObjectType);
    tcase_add_test(tc_asyncAdd, asyncAddVariableType);
    tcase_add_test(tc_asyncAdd, asyncAddView);
    tcase_add_test(tc_asyncAdd, asyncAddRefType);
    tcase_add_test(tc_asyncAdd, asyncAddDataType);
    tcase_add_test(tc_asyncAdd, asyncAddMethod);

    TCase *tc_asyncW = tcase_create("AsyncWriteExtra");
    tcase_add_checked_fixture(tc_asyncW, setup, teardown);
    tcase_add_test(tc_asyncW, asyncWriteNodeId);
    tcase_add_test(tc_asyncW, asyncWriteNodeClass);
    tcase_add_test(tc_asyncW, asyncWriteBrowseName);
    tcase_add_test(tc_asyncW, asyncWriteIsAbstract);
    tcase_add_test(tc_asyncW, asyncWriteSymmetric);
    tcase_add_test(tc_asyncW, asyncWriteInverseName);
    tcase_add_test(tc_asyncW, asyncWriteContainsNoLoops);
    tcase_add_test(tc_asyncW, asyncWriteEventNotifier);
    tcase_add_test(tc_asyncW, asyncWriteDataType);
    tcase_add_test(tc_asyncW, asyncWriteValueRank);
    tcase_add_test(tc_asyncW, asyncWriteAccessLevel);
    tcase_add_test(tc_asyncW, asyncWriteMinSampling);
    tcase_add_test(tc_asyncW, asyncWriteHistorizing);
    tcase_add_test(tc_asyncW, asyncWriteExecutable);
    tcase_add_test(tc_asyncW, asyncWriteAccessLevelEx);

#ifdef UA_ENABLE_SUBSCRIPTIONS
    TCase *tc_trig = tcase_create("SetTriggering");
    tcase_add_checked_fixture(tc_trig, setup, teardown);
    tcase_add_test(tc_trig, setTriggering_test);
#endif

    Suite *s = suite_create("Node Management Extra");
    suite_add_tcase(s, tc_ctx);
    suite_add_tcase(s, tc_browse);
    suite_add_tcase(s, tc_asyncAdd);
    suite_add_tcase(s, tc_asyncW);
#ifdef UA_ENABLE_SUBSCRIPTIONS
    suite_add_tcase(s, tc_trig);
#endif
    return s;
}

int main(void) {
    int number_failed = 0;
    Suite *s = testSuite_nodeManagement();
    SRunner *sr = srunner_create(s);
    srunner_set_fork_status(sr, CK_NOFORK);
    srunner_run_all(sr, CK_NORMAL);
    number_failed += srunner_ntests_failed(sr);
    srunner_free(sr);
    return (number_failed == 0) ? EXIT_SUCCESS : EXIT_FAILURE;
}
