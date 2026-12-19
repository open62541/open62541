/* This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/.
 *
 * Copyright 2019 (c) basysKom GmbH <opensource@basyskom.com> (Author: Frank Meerkötter)
 */

#include <open62541/server.h>
#include <open62541/server_config_default.h>
#include <open62541/types.h>

#include "server/ua_server_internal.h"
#include "server/ua_services.h"
#include "test_helpers.h"

#include <stdio.h>
#include <stdlib.h>
#include <time.h>

#include "check.h"

static UA_Server *server = NULL;
static UA_NodeId methodIdInCallback;

static UA_StatusCode
methodCallback(UA_Server *serverArg,
         const UA_NodeId *sessionId, void *sessionHandle,
         const UA_NodeId *methodId, void *methodContext,
         const UA_NodeId *objectId, void *objectContext,
         size_t inputSize, const UA_Variant *input,
         size_t outputSize, UA_Variant *output)
{
    UA_NodeId_copy(methodId, &methodIdInCallback);
    return UA_STATUSCODE_GOOD;
}

static UA_StatusCode
methodCallbackBadWithOutput(UA_Server *serverArg,
         const UA_NodeId *sessionId, void *sessionHandle,
         const UA_NodeId *methodId, void *methodContext,
         const UA_NodeId *objectId, void *objectContext,
         size_t inputSize, const UA_Variant *input,
         size_t outputSize, UA_Variant *output)
{
    /* Write an output value before failing */
    UA_UInt32 value = 42;
    if(outputSize > 0)
        UA_Variant_setScalarCopy(&output[0], &value, &UA_TYPES[UA_TYPES_UINT32]);
    return UA_STATUSCODE_BADUNEXPECTEDERROR;
}

static void setup(void) {
    server = UA_Server_newForUnitTest();
    ck_assert(server != NULL);
    UA_NodeId_init(&methodIdInCallback);

    UA_MethodAttributes noFpAttr = UA_MethodAttributes_default;
    noFpAttr.description = UA_LOCALIZEDTEXT("en-US","No function pointer attached");
    noFpAttr.displayName = UA_LOCALIZEDTEXT("en-US","No function pointer attached");
    noFpAttr.executable = true;
    noFpAttr.userExecutable = true;
    UA_Server_addMethodNode(server, UA_NODEID_STRING(1, "nofunctionpointer"),
                            UA_NODEID_NUMERIC(0, UA_NS0ID_OBJECTSFOLDER),
                            UA_NODEID_NUMERIC(0, UA_NS0ID_HASCOMPONENT),
                            UA_QUALIFIEDNAME(1, "No function pointer"),
                            noFpAttr, NULL, // no callback
                            0, NULL, 0, NULL, NULL, NULL);

    UA_MethodAttributes nonExecAttr = UA_MethodAttributes_default;
    nonExecAttr.description = UA_LOCALIZEDTEXT("en-US","Not executable");
    nonExecAttr.displayName = UA_LOCALIZEDTEXT("en-US","Not executable");
    nonExecAttr.executable = false;
    nonExecAttr.userExecutable = true;
    UA_Server_addMethodNode(server, UA_NODEID_STRING(1, "nonexec"),
                            UA_NODEID_NUMERIC(0, UA_NS0ID_OBJECTSFOLDER),
                            UA_NODEID_NUMERIC(0, UA_NS0ID_HASCOMPONENT),
                            UA_QUALIFIEDNAME(1, "Not executable"),
                            nonExecAttr, &methodCallback,
                            0, NULL, 0, NULL, NULL, NULL);

    /* Add callback to ServerType's getMonitoredItems method */
    UA_Server_setMethodNodeCallback(server,
                                    UA_NODEID_NUMERIC(0,UA_NS0ID_SERVERTYPE_GETMONITOREDITEMS),
                                    &methodCallback);
}

static void teardown(void) {
    UA_Server_delete(server);
    UA_NodeId_clear(&methodIdInCallback);
}

START_TEST(callUnknownMethod) {
    const UA_UInt32 UA_NS0ID_UNKNOWN_METHOD = 60000;

    UA_CallMethodRequest callMethodRequest;
    UA_CallMethodRequest_init(&callMethodRequest);
    callMethodRequest.methodId = UA_NODEID_NUMERIC(0, UA_NS0ID_UNKNOWN_METHOD);

    UA_CallMethodResult result;
    UA_CallMethodResult_init(&result);
    result = UA_Server_call(server, &callMethodRequest);
    ck_assert_int_eq(result.statusCode, UA_STATUSCODE_BADMETHODINVALID);
} END_TEST

START_TEST(callKnownMethodOnUnknownObject) {
    const UA_UInt32 UA_NS0ID_UNKNOWN_OBJECT = 60000;

    UA_CallMethodRequest callMethodRequest;
    UA_CallMethodRequest_init(&callMethodRequest);
    callMethodRequest.methodId = UA_NODEID_NUMERIC(0, UA_NS0ID_SERVER_REQUESTSERVERSTATECHANGE);
    callMethodRequest.objectId = UA_NODEID_NUMERIC(0, UA_NS0ID_UNKNOWN_OBJECT);

    UA_CallMethodResult result;
    UA_CallMethodResult_init(&result);
    result = UA_Server_call(server, &callMethodRequest);
    ck_assert_int_eq(result.statusCode, UA_STATUSCODE_BADMETHODINVALID);
} END_TEST

START_TEST(callMethodAndObjectExistsButMethodHasWrongNodeClass) {
    UA_CallMethodRequest callMethodRequest;
    UA_CallMethodRequest_init(&callMethodRequest);
    callMethodRequest.methodId = UA_NODEID_NUMERIC(0, UA_NS0ID_SERVER_SERVERSTATUS);  // not a method
    callMethodRequest.objectId = UA_NODEID_NUMERIC(0, UA_NS0ID_SERVER);

    UA_CallMethodResult result;
    UA_CallMethodResult_init(&result);
    result = UA_Server_call(server, &callMethodRequest);
    ck_assert_int_eq(result.statusCode, UA_STATUSCODE_BADNODECLASSINVALID);

    /* The service must finish synchronously for an invalid method. */
    UA_CallRequest request;
    UA_CallRequest_init(&request);
    request.methodsToCall = &callMethodRequest;
    request.methodsToCallSize = 1;
    UA_CallResponse response;
    UA_CallResponse_init(&response);

    ck_assert_uint_eq(UA_Server_run_startup(server), UA_STATUSCODE_GOOD);
    lockServer(server);
    UA_Boolean finished = Service_Call(server, &request, &response);
    unlockServer(server);

    ck_assert(finished);
    ck_assert_uint_eq(response.responseHeader.serviceResult, UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(response.resultsSize, 1);
    ck_assert_uint_eq(response.results[0].statusCode, UA_STATUSCODE_BADNODECLASSINVALID);
    UA_CallResponse_clear(&response);
    ck_assert_uint_eq(UA_Server_run_shutdown(server), UA_STATUSCODE_GOOD);
} END_TEST

START_TEST(callMethodOnUnrelatedObject) {
    /* Minimal nodeset does not add any method nodes we may call here */
#if defined(UA_GENERATED_NAMESPACE_ZERO) && defined(UA_ENABLE_SUBSCRIPTIONS)
    UA_CallMethodRequest callMethodRequest;
    UA_CallMethodRequest_init(&callMethodRequest);
    callMethodRequest.methodId = UA_NODEID_NUMERIC(0, UA_NS0ID_SERVER_GETMONITOREDITEMS);
    callMethodRequest.objectId = UA_NODEID_NUMERIC(0, UA_NS0ID_OBJECTSFOLDER);  // not connected via hasComponent

    UA_CallMethodResult result;
    UA_CallMethodResult_init(&result);
    result = UA_Server_call(server, &callMethodRequest);
    ck_assert_int_eq(result.statusCode, UA_STATUSCODE_BADMETHODINVALID);
#endif
} END_TEST

START_TEST(callMethodAndObjectExistsButNoFunctionPointerAttached) {
    UA_CallMethodRequest callMethodRequest;
    UA_CallMethodRequest_init(&callMethodRequest);
    callMethodRequest.methodId = UA_NODEID_STRING(1, "nofunctionpointer");
    callMethodRequest.objectId = UA_NODEID_NUMERIC(0, UA_NS0ID_OBJECTSFOLDER);

    UA_CallMethodResult result;
    UA_CallMethodResult_init(&result);
    result = UA_Server_call(server, &callMethodRequest);
    ck_assert_int_eq(result.statusCode, UA_STATUSCODE_BADINTERNALERROR);
} END_TEST

START_TEST(callMethodNonExecutable) {
    UA_CallMethodRequest callMethodRequest;
    UA_CallMethodRequest_init(&callMethodRequest);
    callMethodRequest.methodId = UA_NODEID_STRING(1, "nonexec");
    callMethodRequest.objectId = UA_NODEID_NUMERIC(0, UA_NS0ID_OBJECTSFOLDER);

    UA_CallMethodResult result;
    UA_CallMethodResult_init(&result);
    result = UA_Server_call(server, &callMethodRequest);
    ck_assert_int_eq(result.statusCode, UA_STATUSCODE_BADNOTEXECUTABLE);
} END_TEST

START_TEST(callMethodWithMissingArguments) {
/* Minimal nodeset does not add any method nodes we may call here */
#if defined(UA_GENERATED_NAMESPACE_ZERO) && defined(UA_ENABLE_SUBSCRIPTIONS)
    UA_CallMethodRequest callMethodRequest;
    UA_CallMethodRequest_init(&callMethodRequest);
    callMethodRequest.methodId = UA_NODEID_NUMERIC(0, UA_NS0ID_SERVER_GETMONITOREDITEMS);
    callMethodRequest.objectId = UA_NODEID_NUMERIC(0, UA_NS0ID_SERVER);

    UA_CallMethodResult result;
    UA_CallMethodResult_init(&result);
    result = UA_Server_call(server, &callMethodRequest);
    ck_assert_int_eq(result.statusCode, UA_STATUSCODE_BADARGUMENTSMISSING);
#endif
} END_TEST

START_TEST(callMethodWithTooManyArguments) {
/* Minimal nodeset does not add any method nodes we may call here */
#if defined(UA_GENERATED_NAMESPACE_ZERO) && defined(UA_ENABLE_SUBSCRIPTIONS)
    UA_Variant inputArguments[2];
    UA_Variant_init(&inputArguments[0]);
    UA_Variant_init(&inputArguments[1]);

    UA_CallMethodRequest callMethodRequest;
    UA_CallMethodRequest_init(&callMethodRequest);
    callMethodRequest.inputArgumentsSize = 2;         // 1 would be correct
    callMethodRequest.inputArguments = (UA_Variant*)&inputArguments;
    callMethodRequest.methodId = UA_NODEID_NUMERIC(0, UA_NS0ID_SERVER_GETMONITOREDITEMS);
    callMethodRequest.objectId = UA_NODEID_NUMERIC(0, UA_NS0ID_SERVER);

    UA_CallMethodResult result;
    UA_CallMethodResult_init(&result);
    result = UA_Server_call(server, &callMethodRequest);
    ck_assert_int_eq(result.statusCode, UA_STATUSCODE_BADTOOMANYARGUMENTS);
#endif
} END_TEST

START_TEST(callMethodWithWronglyTypedArguments) {
/* Minimal nodeset does not add any method nodes we may call here */
#if defined(UA_GENERATED_NAMESPACE_ZERO) && defined(UA_ENABLE_SUBSCRIPTIONS)
    UA_Variant inputArgument;
    UA_Variant_init(&inputArgument);
    UA_Double wrongType = 1.0;
    UA_Variant_setScalar(&inputArgument, &wrongType, &UA_TYPES[UA_TYPES_DOUBLE]);  // UA_UInt32 would be correct

    UA_CallMethodRequest callMethodRequest;
    UA_CallMethodRequest_init(&callMethodRequest);
    callMethodRequest.inputArgumentsSize = 1;
    callMethodRequest.inputArguments = &inputArgument;
    callMethodRequest.methodId = UA_NODEID_NUMERIC(0, UA_NS0ID_SERVER_GETMONITOREDITEMS);
    callMethodRequest.objectId = UA_NODEID_NUMERIC(0, UA_NS0ID_SERVER);

    UA_CallMethodResult result;
    UA_CallMethodResult_init(&result);
    result = UA_Server_call(server, &callMethodRequest);

    ck_assert_uint_gt(result.inputArgumentResultsSize, 0);
    ck_assert_int_eq(result.inputArgumentResults[0], UA_STATUSCODE_BADTYPEMISMATCH);
    ck_assert_int_eq(result.statusCode, UA_STATUSCODE_BADINVALIDARGUMENT);

    UA_Array_delete(result.inputArgumentResults, result.inputArgumentResultsSize,
                    &UA_TYPES[UA_TYPES_STATUSCODE]);
#endif
} END_TEST

START_TEST(callMethodWithEmptyArgument) {
/* Minimal nodeset does not add any method nodes we may call here */
#if defined(UA_GENERATED_NAMESPACE_ZERO) && defined(UA_ENABLE_SUBSCRIPTIONS)
    UA_Variant inputArgument;
    UA_Variant_init(&inputArgument);

    UA_CallMethodRequest callMethodRequest;
    UA_CallMethodRequest_init(&callMethodRequest);
    callMethodRequest.inputArgumentsSize = 1;
    callMethodRequest.inputArguments = &inputArgument;
    callMethodRequest.methodId = UA_NODEID_NUMERIC(0, UA_NS0ID_SERVER_GETMONITOREDITEMS);
    callMethodRequest.objectId = UA_NODEID_NUMERIC(0, UA_NS0ID_SERVER);

    UA_CallMethodResult result;
    UA_CallMethodResult_init(&result);
    result = UA_Server_call(server, &callMethodRequest);

    ck_assert_uint_gt(result.inputArgumentResultsSize, 0);
    ck_assert_int_eq(result.inputArgumentResults[0], UA_STATUSCODE_BADTYPEMISMATCH);
    ck_assert_int_eq(result.statusCode, UA_STATUSCODE_BADINVALIDARGUMENT);

    UA_Array_delete(result.inputArgumentResults, result.inputArgumentResultsSize,
                    &UA_TYPES[UA_TYPES_STATUSCODE]);
#endif
} END_TEST

START_TEST(callMethodWithEmptyOutputArguments) {
/* Minimal nodeset does not add any method nodes we may call here */
#if defined(UA_GENERATED_NAMESPACE_ZERO) && defined(UA_ENABLE_SUBSCRIPTIONS)
    /* Replace the two-element OutputArguments definition with an empty,
     * correctly typed Argument array. The built-in callback must reject the
     * resulting outputSize before writing output[0] and output[1]. */
    UA_DataValue outputArguments;
    UA_DataValue_init(&outputArguments);
    outputArguments.hasValue = true;
    UA_Variant_setArray(&outputArguments.value, UA_EMPTY_ARRAY_SENTINEL, 0,
                        &UA_TYPES[UA_TYPES_ARGUMENT]);
    UA_StatusCode res = UA_Server_setVariableNode_internalValueSource(
        server,
        UA_NODEID_NUMERIC(0, UA_NS0ID_SERVER_GETMONITOREDITEMS_OUTPUTARGUMENTS),
        &outputArguments, NULL);
    ck_assert_uint_eq(res, UA_STATUSCODE_GOOD);

    UA_UInt32 subscriptionId = 0;
    UA_Variant inputArgument;
    UA_Variant_init(&inputArgument);
    UA_Variant_setScalar(&inputArgument, &subscriptionId,
                         &UA_TYPES[UA_TYPES_UINT32]);

    UA_CallMethodRequest req;
    UA_CallMethodRequest_init(&req);
    req.objectId = UA_NODEID_NUMERIC(0, UA_NS0ID_SERVER);
    req.methodId = UA_NODEID_NUMERIC(0, UA_NS0ID_SERVER_GETMONITOREDITEMS);
    req.inputArgumentsSize = 1;
    req.inputArguments = &inputArgument;

    UA_CallMethodResult result = UA_Server_call(server, &req);
    ck_assert_uint_eq(result.statusCode, UA_STATUSCODE_BADARGUMENTSMISSING);
    UA_CallMethodResult_clear(&result);
#endif
} END_TEST

START_TEST(callMethodBadResultHasNoOutputArguments) {
    /* Part 4, 5.12.2.2: The outputArguments list shall be empty if the
     * statusCode Severity is Bad */
    UA_Argument outputArgument;
    UA_Argument_init(&outputArgument);
    outputArgument.name = UA_STRING("Output");
    outputArgument.dataType = UA_TYPES[UA_TYPES_UINT32].typeId;
    outputArgument.valueRank = UA_VALUERANK_SCALAR;

    UA_MethodAttributes attr = UA_MethodAttributes_default;
    attr.displayName = UA_LOCALIZEDTEXT("en-US","Bad with output");
    attr.executable = true;
    attr.userExecutable = true;
    UA_StatusCode res =
        UA_Server_addMethodNode(server, UA_NODEID_STRING(1, "badwithoutput"),
                                UA_NODEID_NUMERIC(0, UA_NS0ID_OBJECTSFOLDER),
                                UA_NODEID_NUMERIC(0, UA_NS0ID_HASCOMPONENT),
                                UA_QUALIFIEDNAME(1, "Bad with output"),
                                attr, &methodCallbackBadWithOutput,
                                0, NULL, 1, &outputArgument, NULL, NULL);
    ck_assert_uint_eq(res, UA_STATUSCODE_GOOD);

    UA_CallMethodRequest req;
    UA_CallMethodRequest_init(&req);
    req.methodId = UA_NODEID_STRING(1, "badwithoutput");
    req.objectId = UA_NODEID_NUMERIC(0, UA_NS0ID_OBJECTSFOLDER);

    UA_CallMethodResult result = UA_Server_call(server, &req);
    ck_assert_uint_eq(result.statusCode, UA_STATUSCODE_BADUNEXPECTEDERROR);
    ck_assert_uint_eq(result.outputArgumentsSize, 0);
    UA_CallMethodResult_clear(&result);
} END_TEST

START_TEST(callMethodWithArrayForScalarArgument) {
/* Minimal nodeset does not add any method nodes we may call here */
#if defined(UA_GENERATED_NAMESPACE_ZERO) && defined(UA_ENABLE_SUBSCRIPTIONS)
    /* A null UInt32 array (data NULL) and an empty ExtensionObject array (data
     * is the sentinel) must not be accepted for the scalar SubscriptionId */
    UA_Variant inputArguments[2];
    UA_Variant_init(&inputArguments[0]);
    inputArguments[0].type = &UA_TYPES[UA_TYPES_UINT32];
    UA_Variant_init(&inputArguments[1]);
    UA_Variant_setArray(&inputArguments[1], UA_EMPTY_ARRAY_SENTINEL, 0,
                        &UA_TYPES[UA_TYPES_EXTENSIONOBJECT]);

    for(size_t i = 0; i < 2; i++) {
        UA_CallMethodRequest callMethodRequest;
        UA_CallMethodRequest_init(&callMethodRequest);
        callMethodRequest.inputArgumentsSize = 1;
        callMethodRequest.inputArguments = &inputArguments[i];
        callMethodRequest.methodId = UA_NODEID_NUMERIC(0, UA_NS0ID_SERVER_GETMONITOREDITEMS);
        callMethodRequest.objectId = UA_NODEID_NUMERIC(0, UA_NS0ID_SERVER);

        UA_CallMethodResult result;
        UA_CallMethodResult_init(&result);
        result = UA_Server_call(server, &callMethodRequest);

        ck_assert_uint_gt(result.inputArgumentResultsSize, 0);
        ck_assert_int_eq(result.inputArgumentResults[0], UA_STATUSCODE_BADTYPEMISMATCH);
        ck_assert_int_eq(result.statusCode, UA_STATUSCODE_BADINVALIDARGUMENT);

        UA_CallMethodResult_clear(&result);
    }
#endif
} END_TEST

#ifdef UA_GENERATED_NAMESPACE_ZERO_FULL
static UA_StatusCode
recordInputs(UA_Server *s, const UA_NodeId *sessionId, void *sessionContext,
             const UA_NodeId *methodId, void *methodContext,
             const UA_NodeId *objectId, void *objectContext,
             size_t inputSize, const UA_Variant *input,
             size_t outputSize, UA_Variant *output) {
    *(size_t*)methodContext = inputSize;
    for(size_t i = 0; i < inputSize; i++)
        ck_assert_uint_eq(*(UA_UInt32*)input[i].data, i + 1);
    return UA_STATUSCODE_GOOD;
}

START_TEST(callWithOptionalInputs) {
    UA_Argument args[2];
    UA_Argument_init(&args[0]);
    args[0].name = UA_STRING("value");
    args[0].dataType = UA_TYPES[UA_TYPES_UINT32].typeId;
    args[0].valueRank = UA_VALUERANK_SCALAR;
    args[1] = args[0];
    args[1].name = UA_STRING("factor");

    UA_CallMethodRequest req;
    UA_CallMethodRequest_init(&req);
    req.objectId = UA_NODEID_NUMERIC(0, UA_NS0ID_OBJECTSFOLDER);
    UA_MethodAttributes attr = UA_MethodAttributes_default;
    attr.executable = true;
    size_t received = 0;
    UA_StatusCode res = UA_Server_addMethodNode(
        server, UA_NODEID_NULL, req.objectId, UA_NODEID_NUMERIC(0, UA_NS0ID_HASCOMPONENT),
        UA_QUALIFIEDNAME(1, "Scale"), attr, recordInputs, 2, args,
        0, NULL, &received, &req.methodId);
    ck_assert_uint_eq(res, UA_STATUSCODE_GOOD);

    UA_NodeId optional = UA_NODEID_NUMERIC(0, UA_NS0ID_HASOPTIONALINPUTARGUMENTDESCRIPTION);
    UA_NodeId varType = UA_NODEID_NUMERIC(0, UA_NS0ID_BASEDATAVARIABLETYPE);
    UA_VariableAttributes var = UA_VariableAttributes_default;
    var.dataType = args[1].dataType;
    UA_UInt32 values[2] = {1, 2};
    UA_Variant_setScalar(&var.value, &values[1], &UA_TYPES[UA_TYPES_UINT32]);
    res = UA_Server_addVariableNode(server, UA_NODEID_NULL, req.methodId, optional,
                                    UA_QUALIFIEDNAME(1, "factor"), varType, var, NULL, NULL);
    ck_assert_uint_eq(res, UA_STATUSCODE_GOOD);

    /* A trailing optional input may be omitted. The first input is required. */
    UA_CallMethodResult result = UA_Server_call(server, &req);
    ck_assert_uint_eq(result.statusCode, UA_STATUSCODE_BADARGUMENTSMISSING);
    UA_CallMethodResult_clear(&result);

    UA_Variant inputs[2];
    UA_Variant_setScalar(&inputs[0], &values[0], &UA_TYPES[UA_TYPES_UINT32]);
    UA_Variant_setScalar(&inputs[1], &values[1], &UA_TYPES[UA_TYPES_UINT32]);
    req.inputArguments = inputs;
    for(size_t n = 1; n <= 2; n++) {
        req.inputArgumentsSize = n;
        result = UA_Server_call(server, &req);
        ck_assert_uint_eq(result.statusCode, UA_STATUSCODE_GOOD);
        ck_assert_uint_eq(received, n);
        UA_CallMethodResult_clear(&result);
    }

    /* Diagnostics describe only the supplied arguments. */
    UA_String wrongType = UA_STRING("wrong type");
    UA_Variant_setScalar(&inputs[0], &wrongType, &UA_TYPES[UA_TYPES_STRING]);
    req.inputArgumentsSize = 1;
    result = UA_Server_call(server, &req);
    ck_assert_uint_eq(result.statusCode, UA_STATUSCODE_BADINVALIDARGUMENT);
    ck_assert_uint_eq(result.inputArgumentResultsSize, 1);
    ck_assert_uint_eq(result.inputArgumentResults[0], UA_STATUSCODE_BADTYPEMISMATCH);
    UA_CallMethodResult_clear(&result);

    /* With both inputs marked optional the callback can receive zero inputs. */
    res = UA_Server_addVariableNode(server, UA_NODEID_NULL, req.methodId, optional,
                                    UA_QUALIFIEDNAME(1, "value"), varType, var, NULL, NULL);
    ck_assert_uint_eq(res, UA_STATUSCODE_GOOD);
    req.inputArguments = NULL;
    req.inputArgumentsSize = 0;
    result = UA_Server_call(server, &req);
    ck_assert_uint_eq(result.statusCode, UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(received, 0);
    UA_CallMethodResult_clear(&result);
} END_TEST
#endif

START_TEST(callObjectTypeMethodOnInstance) {
/* Minimal nodeset does not add any method nodes we may call here */
#if defined(UA_GENERATED_NAMESPACE_ZERO_FULL) && defined(UA_ENABLE_SUBSCRIPTIONS)
    UA_NodeId method = UA_NS0ID(SERVER_GETMONITOREDITEMS);
    ck_assert_uint_eq(UA_Server_setMethodNodeCallback(server, method, methodCallback),
                      UA_STATUSCODE_BADNOTWRITABLE);
    ck_assert_uint_eq(UA_Server_pushNodeOwner(server, server), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(UA_Server_setNodeLocks(server, method, 0), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(UA_Server_popNodeOwner(server), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(UA_Server_setMethodNodeCallback(server, method, methodCallback),
                      UA_STATUSCODE_GOOD);

    UA_Variant inputArgument;
    UA_Variant_init(&inputArgument);
    UA_UInt32 inputArgumentValue = 0;
    UA_Variant_setScalar(&inputArgument, &inputArgumentValue, &UA_TYPES[UA_TYPES_UINT32]);

    UA_CallMethodRequest callMethodRequest;
    UA_CallMethodRequest_init(&callMethodRequest);
    callMethodRequest.inputArgumentsSize = 1;
    callMethodRequest.inputArguments = &inputArgument;
    callMethodRequest.methodId = UA_NODEID_NUMERIC(0, UA_NS0ID_SERVERTYPE_GETMONITOREDITEMS);
    callMethodRequest.objectId = UA_NODEID_NUMERIC(0, UA_NS0ID_SERVER);

    UA_CallMethodResult result;
    UA_CallMethodResult_init(&result);
    result = UA_Server_call(server, &callMethodRequest);

    ck_assert_int_eq(result.statusCode, UA_STATUSCODE_GOOD);
    UA_NodeId expected = UA_NODEID_NUMERIC(0, UA_NS0ID_SERVER_GETMONITOREDITEMS);
    UA_NodeId unexpected = UA_NODEID_NUMERIC(0, UA_NS0ID_SERVERTYPE_GETMONITOREDITEMS);
    ck_assert_int_eq(1, UA_NodeId_equal(&expected, &methodIdInCallback));
    ck_assert_int_eq(0, UA_NodeId_equal(&unexpected, &methodIdInCallback));
    UA_CallMethodResult_clear(&result);
#endif
} END_TEST

START_TEST(callObjectTypeMethodOnInstance2) {
/* Minimal nodeset does not add any method nodes we may call here */
#if defined(UA_GENERATED_NAMESPACE_ZERO) && defined(UA_ENABLE_SUBSCRIPTIONS)
    /* Add an object type */
    UA_NodeId objecttypeid = UA_NODEID_NUMERIC(0, 13371337);
    UA_ObjectTypeAttributes attr = UA_ObjectTypeAttributes_default;
    attr.displayName = UA_LOCALIZEDTEXT("en-US","my objecttype");
    UA_StatusCode res =
        UA_Server_addObjectTypeNode(server, objecttypeid,
                                    UA_NODEID_NUMERIC(0, UA_NS0ID_BASEOBJECTTYPE),
                                    UA_NODEID_NUMERIC(0, UA_NS0ID_HASSUBTYPE),
                                    UA_QUALIFIEDNAME(0, "myobjecttype"), attr,
                                    NULL, NULL);
    ck_assert_int_eq(res, UA_STATUSCODE_GOOD);

    /* Add a method to the object type. But don't make the method a mandatory child. */
    UA_NodeId methodid = UA_NODEID_NUMERIC(0, 4711);
    UA_MethodAttributes methodAttr = UA_MethodAttributes_default;
    methodAttr.description = UA_LOCALIZEDTEXT("en-US","my method");
    methodAttr.displayName = UA_LOCALIZEDTEXT("en-US","my method");
    methodAttr.executable = true;
    methodAttr.userExecutable = true;
    UA_Server_addMethodNode(server, methodid,
                            objecttypeid,
                            UA_NODEID_NUMERIC(0, UA_NS0ID_HASCOMPONENT),
                            UA_QUALIFIEDNAME(1, "Not executable"),
                            methodAttr, &methodCallback,
                            0, NULL, 0, NULL, NULL, NULL);

    /* Instantiate the object type. This does not create a copy of the method. */
    UA_NodeId objId;
    UA_ObjectAttributes attr2 = UA_ObjectAttributes_default;
    attr2.displayName = UA_LOCALIZEDTEXT("en-US","my object");
    res = UA_Server_addObjectNode(server, UA_NODEID_NULL,
                                  UA_NODEID_NUMERIC(0, UA_NS0ID_OBJECTSFOLDER),
                                  UA_NODEID_NUMERIC(0, UA_NS0ID_HASCOMPONENT),
                                  UA_QUALIFIEDNAME(0, "MyObjectNode"), objecttypeid,
                                  attr2, NULL, &objId);
    ck_assert_int_eq(res, UA_STATUSCODE_GOOD);
    
    UA_CallMethodRequest callMethodRequest;
    UA_CallMethodRequest_init(&callMethodRequest);
    callMethodRequest.methodId = methodid;
    callMethodRequest.objectId = objId;

    UA_CallMethodResult result;
    UA_CallMethodResult_init(&result);
    result = UA_Server_call(server, &callMethodRequest);

    /* Has to fail because the method is not directly referenced from the
     * object. Even though we look up that the method is defined in its
     * ObjectType this is not sufficient to evaluate the required role
     * permissions! */
    ck_assert_int_eq(result.statusCode, UA_STATUSCODE_BADMETHODINVALID);
    UA_CallMethodResult_clear(&result);
#endif
} END_TEST

START_TEST(callObjectTypeMethod) {
/* Minimal nodeset does not add any method nodes we may call here */
#if defined(UA_GENERATED_NAMESPACE_ZERO_FULL) && defined(UA_ENABLE_SUBSCRIPTIONS)
    /* replace callback function on target method with ours */
    UA_Server_setMethodNodeCallback(
        server,
        UA_NODEID_NUMERIC(0, UA_NS0ID_SERVERTYPE_GETMONITOREDITEMS),
        methodCallback
    );

    UA_Variant inputArgument;
    UA_Variant_init(&inputArgument);
    UA_UInt32 inputArgumentValue = 0;
    UA_Variant_setScalar(&inputArgument, &inputArgumentValue, &UA_TYPES[UA_TYPES_UINT32]);

    UA_CallMethodRequest callMethodRequest;
    UA_CallMethodRequest_init(&callMethodRequest);
    callMethodRequest.inputArgumentsSize = 1;
    callMethodRequest.inputArguments = &inputArgument;
    callMethodRequest.methodId = UA_NODEID_NUMERIC(0, UA_NS0ID_SERVERTYPE_GETMONITOREDITEMS);
    callMethodRequest.objectId = UA_NODEID_NUMERIC(0, UA_NS0ID_SERVERTYPE);

    UA_CallMethodResult result;
    UA_CallMethodResult_init(&result);
    result = UA_Server_call(server, &callMethodRequest);

    ck_assert_int_eq(result.statusCode, UA_STATUSCODE_GOOD);
    UA_NodeId expected = UA_NODEID_NUMERIC(0, UA_NS0ID_SERVERTYPE_GETMONITOREDITEMS);
    ck_assert_int_eq(1, UA_NodeId_equal(&expected, &methodIdInCallback));
    UA_CallMethodResult_clear(&result);
#endif
} END_TEST

START_TEST(callObjectTypeMethod2) {
/* Minimal nodeset does not add any method nodes we may call here */
#if defined(UA_GENERATED_NAMESPACE_ZERO) && defined(UA_ENABLE_SUBSCRIPTIONS)
    UA_Variant inputArgument;
    UA_Variant_init(&inputArgument);
    UA_UInt32 inputArgumentValue = 0;
    UA_Variant_setScalar(&inputArgument, &inputArgumentValue, &UA_TYPES[UA_TYPES_UINT32]);

    UA_CallMethodRequest callMethodRequest;
    UA_CallMethodRequest_init(&callMethodRequest);
    callMethodRequest.inputArgumentsSize = 1;
    callMethodRequest.inputArguments = &inputArgument;
    callMethodRequest.methodId = UA_NODEID_NUMERIC(0, UA_NS0ID_SERVER_GETMONITOREDITEMS);
    callMethodRequest.objectId = UA_NODEID_NUMERIC(0, UA_NS0ID_SERVERTYPE);

    UA_CallMethodResult result;
    UA_CallMethodResult_init(&result);
    result = UA_Server_call(server, &callMethodRequest);

    /* Should not work because method is not owned by ServerType. */
    ck_assert_int_eq(result.statusCode, UA_STATUSCODE_BADMETHODINVALID);
    UA_CallMethodResult_clear(&result);
#endif
} END_TEST

int main(void) {
    Suite *s = suite_create("services_call");

    TCase *tc_call = tcase_create("call - error branches");
    tcase_add_checked_fixture(tc_call, setup, teardown);
    tcase_add_test(tc_call, callUnknownMethod);
    tcase_add_test(tc_call, callKnownMethodOnUnknownObject);
    tcase_add_test(tc_call, callMethodAndObjectExistsButMethodHasWrongNodeClass);
    tcase_add_test(tc_call, callMethodAndObjectExistsButNoFunctionPointerAttached);
    tcase_add_test(tc_call, callMethodNonExecutable);
    tcase_add_test(tc_call, callMethodOnUnrelatedObject);
#ifdef UA_GENERATED_NAMESPACE_ZERO_FULL
    tcase_add_test(tc_call, callWithOptionalInputs);
#endif
    tcase_add_test(tc_call, callMethodWithMissingArguments);
    tcase_add_test(tc_call, callMethodWithTooManyArguments);
    tcase_add_test(tc_call, callMethodWithWronglyTypedArguments);
    tcase_add_test(tc_call, callMethodWithEmptyArgument);
    tcase_add_test(tc_call, callMethodWithEmptyOutputArguments);
    tcase_add_test(tc_call, callMethodBadResultHasNoOutputArguments);
    tcase_add_test(tc_call, callMethodWithArrayForScalarArgument);
    tcase_add_test(tc_call, callObjectTypeMethodOnInstance);
    tcase_add_test(tc_call, callObjectTypeMethodOnInstance2);
    tcase_add_test(tc_call, callObjectTypeMethod);
    tcase_add_test(tc_call, callObjectTypeMethod2);
    suite_add_tcase(s, tc_call);

    SRunner *sr = srunner_create(s);
    srunner_set_fork_status(sr, CK_NOFORK);
    srunner_run_all(sr, CK_NORMAL);
    int number_failed = srunner_ntests_failed(sr);
    srunner_free(sr);
    return (number_failed == 0) ? EXIT_SUCCESS : EXIT_FAILURE;
}
