/* This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/.
 *
 *    Copyright 2026 (c) o6 Automation GmbH (Author: Andreas Ebner)
 *
 * Exercise method dispatch, argument validation and signature properties.
 */

#include <open62541/server.h>
#include <open62541/server_config_default.h>
#include <open62541/types.h>

#include "server/ua_server_internal.h"
#include "server/ua_services.h"
#include "test_helpers.h"

#include <check.h>
#include <stdlib.h>
#include <string.h>

static UA_Server *server;
static UA_NodeId testObjectId;
static UA_NodeId methodWithInt32In;
static UA_NodeId methodNoArgs;
static UA_NodeId methodWithOutput;
static UA_NodeId outputArgumentsId;
static UA_UInt32 lastMethodCalled = 0;
static const UA_DataType *lastInputType;
static size_t lastOutputSize = 0;
static size_t propertyLeases;

static UA_StatusCode
testMethodCallback(UA_Server *s, const UA_NodeId *sessionId, void *sessionHandle,
                   const UA_NodeId *methodId, void *methodContext,
                   const UA_NodeId *objectId, void *objectContext,
                   size_t inputSize, const UA_Variant *input,
                   size_t outputSize, UA_Variant *output) {
    (void)s; (void)sessionId; (void)sessionHandle; (void)methodId;
    (void)methodContext; (void)objectId; (void)objectContext;
    (void)output;
    ck_assert_uint_eq(propertyLeases, 0);
    lastMethodCalled = 1;
    lastInputType = inputSize ? input[0].type : NULL;
    lastOutputSize = outputSize;
    return UA_STATUSCODE_GOOD;
}

static void setup(void) {
    server = UA_Server_newForUnitTest();
    ck_assert_ptr_ne(server, NULL);
    UA_Server_run_startup(server);
    lastMethodCalled = 0;
    lastInputType = NULL;
    lastOutputSize = 0;

    /* Create a parent Object that will own our test methods. */
    UA_ObjectAttributes objAttr = UA_ObjectAttributes_default;
    objAttr.displayName = UA_LOCALIZEDTEXT("en-US", "MethodTestObj");
    UA_NodeId objId;
    UA_StatusCode res = UA_Server_addObjectNode(
        server, UA_NODEID_NULL, UA_NODEID_NUMERIC(0, UA_NS0ID_OBJECTSFOLDER),
        UA_NODEID_NUMERIC(0, UA_NS0ID_ORGANIZES),
        UA_QUALIFIEDNAME(1, "MethodTestObj"),
        UA_NODEID_NUMERIC(0, UA_NS0ID_BASEOBJECTTYPE),
        objAttr, NULL, &objId);
    ck_assert_uint_eq(res, UA_STATUSCODE_GOOD);
    UA_NodeId_copy(&objId, &testObjectId);

    /* Method #1: takes one Int32 input argument. */
    UA_Argument inArg;
    UA_Argument_init(&inArg);
    inArg.name = UA_STRING("x");
    inArg.dataType = UA_TYPES[UA_TYPES_INT32].typeId;
    inArg.valueRank = -1; /* scalar */
    UA_MethodAttributes methAttr = UA_MethodAttributes_default;
    methAttr.displayName = UA_LOCALIZEDTEXT("en-US", "methodWithInt32In");
    methAttr.executable = true;
    res = UA_Server_addMethodNode(
        server, UA_NODEID_NULL, objId,
        UA_NODEID_NUMERIC(0, UA_NS0ID_HASCOMPONENT),
        UA_QUALIFIEDNAME(1, "methodWithInt32In"),
        methAttr, testMethodCallback,
        1, &inArg, 0, NULL,
        NULL, &methodWithInt32In);
    ck_assert_uint_eq(res, UA_STATUSCODE_GOOD);

    /* Method #2: takes no arguments. */
    methAttr.displayName = UA_LOCALIZEDTEXT("en-US", "methodNoArgs");
    res = UA_Server_addMethodNode(
        server, UA_NODEID_NULL, objId,
        UA_NODEID_NUMERIC(0, UA_NS0ID_HASCOMPONENT),
        UA_QUALIFIEDNAME(1, "methodNoArgs"),
        methAttr, testMethodCallback,
        0, NULL, 0, NULL,
        NULL, &methodNoArgs);
    ck_assert_uint_eq(res, UA_STATUSCODE_GOOD);

    /* Method #3: returns one String output argument. Keep the NodeId of the
     * OutputArguments property to verify its immutable projection. */
    UA_Argument outArg;
    UA_Argument_init(&outArg);
    outArg.name = UA_STRING("result");
    outArg.dataType = UA_TYPES[UA_TYPES_STRING].typeId;
    outArg.valueRank = UA_VALUERANK_SCALAR;
    methAttr.displayName = UA_LOCALIZEDTEXT("en-US", "methodWithOutput");
    res = UA_Server_addMethodNodeEx(
        server, UA_NODEID_NULL, objId,
        UA_NODEID_NUMERIC(0, UA_NS0ID_HASCOMPONENT),
        UA_QUALIFIEDNAME(1, "methodWithOutput"), methAttr,
        testMethodCallback, 0, NULL, UA_NODEID_NULL, NULL,
        1, &outArg, UA_NODEID_NULL, &outputArgumentsId,
        NULL, &methodWithOutput);
    ck_assert_uint_eq(res, UA_STATUSCODE_GOOD);
}

static void teardown(void) {
    UA_NodeId_clear(&testObjectId);
    UA_NodeId_clear(&methodWithInt32In);
    UA_NodeId_clear(&methodNoArgs);
    UA_NodeId_clear(&methodWithOutput);
    UA_NodeId_clear(&outputArgumentsId);
    UA_Server_run_shutdown(server);
    UA_Server_delete(server);
}

/* ==== Tests ==== */

START_TEST(Call_argumentPropertyProjectsImmutableSignature) {
    UA_RelativePathElement element = {UA_NS0ID(HASPROPERTY), false, false,
                                      UA_QUALIFIEDNAME(0, "InputArguments")};
    UA_BrowsePath path = {methodWithInt32In, {1, &element}};
    UA_BrowsePathResult browse = UA_Server_translateBrowsePathToNodeIds(server, &path);
    ck_assert_uint_eq(browse.statusCode, UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(browse.targetsSize, 1);
    UA_NodeId propertyId = browse.targets[0].targetId.nodeId;

    UA_Variant value;
    UA_Variant_init(&value);
    ck_assert_uint_eq(UA_Server_readValue(server, propertyId, &value),
                      UA_STATUSCODE_GOOD);
    ck_assert_ptr_eq(value.type, &UA_TYPES[UA_TYPES_ARGUMENT]);
    ck_assert_uint_eq(value.arrayLength, 1);
    UA_Argument *argument = (UA_Argument*)value.data;
    ck_assert(UA_NodeId_equal(&argument[0].dataType,
                              &UA_TYPES[UA_TYPES_INT32].typeId));
    ck_assert_uint_eq(UA_Server_writeValue(server, propertyId, value),
                      UA_STATUSCODE_BADWRITENOTSUPPORTED);
    UA_Variant_clear(&value);

    /* Editing the graph after finish cannot change the call signature. */
    ck_assert_uint_eq(UA_Server_deleteReference(server, methodWithInt32In,
        UA_NS0ID(HASPROPERTY), true, UA_EXPANDEDNODEID_NODEID(propertyId), true),
        UA_STATUSCODE_GOOD);
    UA_CallMethodRequest req;
    UA_CallMethodRequest_init(&req);
    req.objectId = testObjectId;
    req.methodId = methodWithInt32In;
    UA_CallMethodResult result = UA_Server_call(server, &req);
    ck_assert_uint_eq(result.statusCode, UA_STATUSCODE_BADARGUMENTSMISSING);
    UA_CallMethodResult_clear(&result);
    UA_BrowsePathResult_clear(&browse);
} END_TEST

static UA_NodeId
beginMethod(void) {
    UA_MethodAttributes methodAttr = UA_MethodAttributes_default;
    methodAttr.executable = true;
    UA_NodeId methodId;
    UA_StatusCode res = UA_Server_addNode_begin(
        server, UA_NODECLASS_METHOD, UA_NODEID_NULL, testObjectId,
        UA_NS0ID(HASCOMPONENT), UA_QUALIFIEDNAME(1, "emptyInputs"),
        UA_NODEID_NULL, (const UA_NodeAttributes*)&methodAttr,
        &UA_TYPES[UA_TYPES_METHODATTRIBUTES], NULL, &methodId);
    ck_assert_uint_eq(res, UA_STATUSCODE_GOOD);

    return methodId;
}

static UA_NodeId
addArgumentArray(UA_NodeId methodId, char *name, UA_Argument *arg) {
    UA_VariableAttributes attr = UA_VariableAttributes_default;
    attr.dataType = UA_NS0ID(ARGUMENT);
    attr.valueRank = UA_VALUERANK_ONE_DIMENSION;
    UA_UInt32 dimension = arg ? 1 : 0;
    attr.arrayDimensions = &dimension;
    attr.arrayDimensionsSize = 1;
    UA_Variant_setArray(&attr.value, arg ? arg : UA_EMPTY_ARRAY_SENTINEL,
                        dimension, &UA_TYPES[UA_TYPES_ARGUMENT]);
    UA_NodeId id;
    ck_assert_uint_eq(UA_Server_addVariableNode(server, UA_NODEID_NULL, methodId,
        UA_NS0ID(HASPROPERTY), UA_QUALIFIEDNAME(0, name), UA_NS0ID(PROPERTYTYPE),
        attr, NULL, &id), UA_STATUSCODE_GOOD);
    return id;
}

/* Present the same Method through a selective nodestore. The initial lookup
 * omits references. The second exposes stored inputs and an injected output. */
static UA_Nodestore backing;
static UA_Node projected[2], outputProperty;
static size_t signatureReads;
static UA_StatusCode propertyStatus, optionalStatus;

static const UA_Node *
getProjectedMethod(UA_Nodestore *ns, const UA_NodeId *id, UA_UInt32 mask,
                   UA_ReferenceTypeSet refs, UA_BrowseDirection direction) {
    if(!UA_NodeId_equal(id, &methodNoArgs))
        return backing.getNode(ns, id, mask, refs, direction);
    if(direction == UA_BROWSEDIRECTION_INVALID)
        return &projected[0];
    ck_assert_uint_eq(direction, UA_BROWSEDIRECTION_FORWARD);
    ck_assert(UA_ReferenceTypeSet_contains(&refs, UA_REFERENCETYPEINDEX_HASPROPERTY));
    signatureReads++;
    return &projected[1];
}

static UA_StatusCode
injectOutput(UA_Nodestore *ns, const UA_NodeId *id, const UA_ReferenceTypeSet *refs,
             UA_BrowseDirection direction, UA_Guid *token, size_t capacity,
             UA_NodeReferenceKind *kind) {
    if(!UA_NodeId_equal(id, &methodNoArgs))
        return UA_STATUSCODE_GOOD;
    if(!UA_ReferenceTypeSet_contains(refs, UA_REFERENCETYPEINDEX_HASPROPERTY))
        return optionalStatus;
    if(propertyStatus != UA_STATUSCODE_GOOD)
        return propertyStatus;
    ck_assert_uint_eq(direction, UA_BROWSEDIRECTION_FORWARD);
    ck_assert_uint_gt(capacity, 0);
    kind->referenceTypeIndex = UA_REFERENCETYPEINDEX_HASPROPERTY;
    kind->targetsSize = 1;
    kind->targets.array[0].targetNameHash = UA_QualifiedName_hash(&outputProperty.head.browseName);
    return UA_NodePointer_copy(UA_NodePointer_fromNodeId(&outputProperty.head.nodeId),
                               &kind->targets.array[0].targetId);
}

static const UA_Node *
getProjectedProperty(UA_Nodestore *ns, UA_NodePointer ptr, UA_UInt32 mask,
                     UA_ReferenceTypeSet refs, UA_BrowseDirection direction) {
    if(!UA_NodePointer_equal(ptr, UA_NodePointer_fromNodeId(&outputProperty.head.nodeId)))
        return backing.getNodeFromPtr(ns, ptr, mask, refs, direction);
    ck_assert(mask & UA_NODEATTRIBUTESMASK_NODEID);
    ck_assert(mask & UA_NODEATTRIBUTESMASK_VALUE);
    ck_assert(mask & UA_NODEATTRIBUTESMASK_BROWSENAME);
    ck_assert(mask & UA_NODEATTRIBUTESMASK_NODECLASS);
    propertyLeases++;
    return &outputProperty;
}

static void
releaseProjection(UA_Nodestore *ns, const UA_Node *node) {
    if(node == &outputProperty)
        propertyLeases--;
    else if(node != &projected[0] && node != &projected[1])
        backing.releaseNode(ns, node);
}

static void
checkProjectedCall(UA_CallMethodRequest *req, UA_StatusCode expected, size_t outputs) {
    lastMethodCalled = 0;
    UA_CallMethodResult result = UA_Server_call(server, req);
    ck_assert_uint_eq(result.statusCode, expected);
    ck_assert_uint_eq(result.outputArgumentsSize, outputs);
    ck_assert_uint_eq(lastMethodCalled, expected == UA_STATUSCODE_GOOD);
    if(expected == UA_STATUSCODE_GOOD)
        ck_assert_uint_eq(lastOutputSize, outputs);
    ck_assert_uint_eq(propertyLeases, 0);
    if(expected == UA_STATUSCODE_BADINVALIDARGUMENT) {
        ck_assert_uint_eq(result.inputArgumentResultsSize, 1);
        ck_assert_uint_eq(result.inputArgumentResults[0], UA_STATUSCODE_BADTYPEMISMATCH);
    }
    UA_CallMethodResult_clear(&result);
}

START_TEST(Call_selectivePropertySignature) {
    UA_Argument arg;
    UA_Argument_init(&arg);
    arg.name = UA_STRING("value");
    arg.dataType = UA_NS0ID(UINT32);
    arg.valueRank = UA_VALUERANK_SCALAR;
    UA_NodeId inputId = addArgumentArray(methodNoArgs, "InputArguments", &arg);
    UA_UInt32 value = 42;
#ifdef UA_GENERATED_NAMESPACE_ZERO_FULL
    UA_VariableAttributes va = UA_VariableAttributes_default;
    va.dataType = arg.dataType;
    UA_Variant_setScalar(&va.value, &value, &UA_TYPES[UA_TYPES_UINT32]);
    ck_assert_uint_eq(UA_Server_addVariableNode(server, UA_NODEID_NULL, methodNoArgs,
        UA_NS0ID(HASOPTIONALINPUTARGUMENTDESCRIPTION), UA_QUALIFIEDNAME(1, "value"),
        UA_NS0ID(BASEDATAVARIABLETYPE), va, NULL, NULL), UA_STATUSCODE_GOOD);
#endif
    UA_Nodestore *ns = UA_Server_getConfig(server)->nodestore;
    backing = *ns;
    const UA_Node *stored = UA_NODESTORE_GET(server, &methodNoArgs);
    projected[1].methodNode = stored->methodNode;
    /* A custom nodestore may omit lifecycle state for either signature. */
    projected[1].head.constructed = false;
    projected[0].methodNode = projected[1].methodNode;
    projected[0].head.references = NULL;
    projected[0].head.referencesSize = 0;
    memset(&outputProperty, 0, sizeof(outputProperty));
    outputProperty.head.nodeClass = UA_NODECLASS_VARIABLE;
    outputProperty.head.nodeId = UA_NODEID_NUMERIC(1, 900001);
    outputProperty.head.browseName = UA_QUALIFIEDNAME(0, "OutputArguments");
    UA_DataValue *dv = &outputProperty.variableNode.valueSource.internal.value;
    dv->hasValue = true;
    UA_Variant_setScalar(&dv->value, &arg, &UA_TYPES[UA_TYPES_ARGUMENT]);
    dv->value.storageType = UA_VARIANT_DATA_NODELETE;
    signatureReads = propertyLeases = 0;
    propertyStatus = optionalStatus = UA_STATUSCODE_GOOD;
    ns->getNode = getProjectedMethod;
    ns->getNodeFromPtr = getProjectedProperty;
    ns->getAdditionalReferences = injectOutput;
    ns->releaseNode = releaseProjection;

    UA_CallMethodRequest req;
    UA_CallMethodRequest_init(&req);
    req.objectId = testObjectId;
    req.methodId = methodNoArgs;
    /* Adding a property after finish cannot turn on the fallback. */
    checkProjectedCall(&req, UA_STATUSCODE_GOOD, 0);
    ck_assert_uint_eq(signatureReads, 0);
    projected[0].methodNode.inputArguments = NULL;
    projected[1].methodNode.inputArguments = NULL;
#ifdef UA_GENERATED_NAMESPACE_ZERO_FULL
    checkProjectedCall(&req, UA_STATUSCODE_GOOD, 1);
#else
    checkProjectedCall(&req, UA_STATUSCODE_BADARGUMENTSMISSING, 0);
#endif
    ck_assert_uint_eq(signatureReads, 1);

    /* A failed optional description lookup matters only for omitted inputs. */
#ifdef UA_GENERATED_NAMESPACE_ZERO_FULL
    optionalStatus = UA_STATUSCODE_BADNOTREADABLE;
    checkProjectedCall(&req, optionalStatus, 0);
#endif
    UA_Variant inputs[2];
    UA_Variant_init(&inputs[1]);
    UA_Variant_setScalar(&inputs[0], &value, &UA_TYPES[UA_TYPES_UINT32]);
    req.inputArguments = inputs;
    req.inputArgumentsSize = 1;
    checkProjectedCall(&req, UA_STATUSCODE_GOOD, 1);
    req.inputArgumentsSize = 2;
    checkProjectedCall(&req, UA_STATUSCODE_BADTOOMANYARGUMENTS, 0);
    optionalStatus = UA_STATUSCODE_GOOD;
    req.inputArgumentsSize = 1;
    UA_String wrong = UA_STRING("wrong");
    UA_Variant_setScalar(&inputs[0], &wrong, &UA_TYPES[UA_TYPES_STRING]);
    checkProjectedCall(&req, UA_STATUSCODE_BADINVALIDARGUMENT, 0);
    UA_Variant_setScalar(&inputs[0], &value, &UA_TYPES[UA_TYPES_UINT32]);

    /* A fresh signature is read on every call, including after errors. */
    UA_Argument oversized[UA_MAX_METHOD_ARGUMENTS + 1];
    memset(oversized, 0, sizeof(oversized));
    UA_Variant_setArray(&dv->value, oversized, UA_MAX_METHOD_ARGUMENTS + 1,
                        &UA_TYPES[UA_TYPES_ARGUMENT]);
    dv->value.storageType = UA_VARIANT_DATA_NODELETE;
    checkProjectedCall(&req, UA_STATUSCODE_BADTOOMANYARGUMENTS, 0);
    UA_Variant_setScalar(&dv->value, &value, &UA_TYPES[UA_TYPES_UINT32]);
    dv->value.storageType = UA_VARIANT_DATA_NODELETE;
    checkProjectedCall(&req, UA_STATUSCODE_BADINTERNALERROR, 0);
    propertyStatus = UA_STATUSCODE_BADCONTINUATIONPOINTINVALID;
    checkProjectedCall(&req, propertyStatus, 0);
    ns->getAdditionalReferences = NULL;
    checkProjectedCall(&req, UA_STATUSCODE_GOOD, 0);

    ns->getNode = backing.getNode;
    ns->getNodeFromPtr = backing.getNodeFromPtr;
    ns->releaseNode = backing.releaseNode;
    ns->getAdditionalReferences = backing.getAdditionalReferences;
    UA_NODESTORE_RELEASE(server, stored);
    UA_NodeId_clear(&inputId);
} END_TEST

/* A Method loaded directly into the nodestore never runs finish. */
static UA_NodeId
insertPropertyMethod(UA_NodeId parent) {
    UA_Nodestore *ns = UA_Server_getConfig(server)->nodestore;
    UA_Node *node = ns->newNode(ns, UA_NODECLASS_METHOD);
    ck_assert_ptr_ne(node, NULL);
    UA_NodeId declaration = UA_NODEID_NUMERIC(1, 909002);
    node->head.nodeId = declaration;
    node->head.ownerIndex = UA_NODEOWNER_APPLICATION;
    node->head.browseName = UA_QUALIFIEDNAME_ALLOC(1, "Compute");
    /* Leave the signature and lifecycle fields at their zero defaults. */
    node->methodNode.executable = true;
    node->methodNode.method = testMethodCallback;
    ck_assert_uint_eq(ns->insertNode(ns, node, NULL), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(UA_Server_addReference(server, parent, UA_NS0ID(HASCOMPONENT),
        UA_EXPANDEDNODEID_NODEID(declaration), true), UA_STATUSCODE_GOOD);
    return declaration;
}

struct SignatureSource {
    UA_NodeId id;
    UA_Argument arg;
    size_t reads;
    UA_StatusCode result;
    UA_StatusCode status;
};

static UA_StatusCode
readSignature(UA_Server *s, const UA_NodeId *sessionId, void *sessionContext,
              const UA_NodeId *nodeId, void *context, UA_Boolean timestamps,
              const UA_NumericRange *range, UA_DataValue *value) {
    (void)s; (void)sessionId; (void)sessionContext;
    struct SignatureSource *source = (struct SignatureSource*)context;
    ck_assert_ptr_ne(source, NULL);
    ck_assert(UA_NodeId_equal(nodeId, &source->id));
    ck_assert(!timestamps && !range);
    source->reads++;
    if(source->result != UA_STATUSCODE_GOOD)
        return source->result;
    value->hasStatus = true;
    value->status = source->status;
    value->hasValue = true;
    UA_Variant_setArray(&value->value, &source->arg, 1, &UA_TYPES[UA_TYPES_ARGUMENT]);
    value->value.storageType = UA_VARIANT_DATA_NODELETE;
    return UA_STATUSCODE_GOOD;
}

static void
addSignatureSource(UA_NodeId method, char *name, struct SignatureSource *source) {
    source->arg.dataType = UA_NS0ID(UINT32);
    source->arg.valueRank = UA_VALUERANK_SCALAR;
    source->id = addArgumentArray(method, name, &source->arg);
    ck_assert_uint_eq(UA_Server_setNodeContext(server, source->id, source), UA_STATUSCODE_GOOD);
    UA_CallbackValueSource callbacks = {readSignature, NULL};
    ck_assert_uint_eq(UA_Server_setVariableNode_callbackValueSource(server, source->id,
        callbacks), UA_STATUSCODE_GOOD);
}

START_TEST(Call_callbackPropertySignature) {
    UA_CallMethodRequest req;
    UA_CallMethodRequest_init(&req);
    req.objectId = testObjectId;
    req.methodId = insertPropertyMethod(testObjectId);
    struct SignatureSource input = {0}, output = {0};
    addSignatureSource(req.methodId, "InputArguments", &input);
    addSignatureSource(req.methodId, "OutputArguments", &output);
    UA_UInt32 number = 42;
    UA_Variant value;
    UA_Variant_setScalar(&value, &number, &UA_TYPES[UA_TYPES_UINT32]);
    req.inputArguments = &value;
    req.inputArgumentsSize = 1;
    checkProjectedCall(&req, UA_STATUSCODE_GOOD, 1);
    ck_assert_uint_eq(input.reads, 1);
    ck_assert_uint_eq(output.reads, 1);

    /* A changed input definition takes effect immediately. Invalid inputs
     * and failed reads must short-circuit before the output callback. */
    input.arg.dataType = UA_NS0ID(STRING);
    checkProjectedCall(&req, UA_STATUSCODE_BADINVALIDARGUMENT, 0);
    input.arg.dataType = UA_NS0ID(UINT32);
    input.result = UA_STATUSCODE_BADNOTREADABLE;
    checkProjectedCall(&req, input.result, 0);
    ck_assert_uint_eq(input.reads, 3);
    ck_assert_uint_eq(output.reads, 1);

    /* A successful read can still return a bad DataValue status. */
    input.result = UA_STATUSCODE_GOOD;
    input.status = UA_STATUSCODE_BADINTERNALERROR;
    checkProjectedCall(&req, input.status, 0);
    ck_assert_uint_eq(output.reads, 1);
    input.status = UA_STATUSCODE_GOOD;
    output.status = UA_STATUSCODE_BADNODATA;
    checkProjectedCall(&req, output.status, 0);
    output.status = UA_STATUSCODE_GOOD;
    checkProjectedCall(&req, UA_STATUSCODE_GOOD, 1);
    ck_assert_uint_eq(output.reads, 3);
    UA_NodeId_clear(&input.id);
    UA_NodeId_clear(&output.id);
} END_TEST

static void
onReadSignature(UA_Server *s, const UA_NodeId *sessionId, void *sessionContext,
                const UA_NodeId *nodeId, void *context, const UA_NumericRange *range,
                const UA_DataValue *value) {
    (void)s; (void)sessionId; (void)sessionContext; (void)nodeId; (void)range; (void)value;
    (*(size_t*)context)++;
}

START_TEST(Call_externalPropertySignature) {
    UA_CallMethodRequest req;
    UA_CallMethodRequest_init(&req);
    req.objectId = testObjectId;
    req.methodId = insertPropertyMethod(testObjectId);
    UA_NodeId id = addArgumentArray(req.methodId, "OutputArguments", NULL);
    size_t reads = 0;
    ck_assert_uint_eq(UA_Server_setNodeContext(server, id, &reads), UA_STATUSCODE_GOOD);
    UA_Argument arg;
    UA_Argument_init(&arg);
    arg.dataType = UA_NS0ID(UINT32);
    arg.valueRank = UA_VALUERANK_SCALAR;
    UA_DataValue dv;
    UA_DataValue_init(&dv);
    dv.hasValue = true;
    UA_Variant_setArray(&dv.value, &arg, 1, &UA_TYPES[UA_TYPES_ARGUMENT]);
    dv.value.storageType = UA_VARIANT_DATA_NODELETE;
    UA_DataValue *external = &dv;
    UA_ValueSourceNotifications notifications = {onReadSignature, NULL};
    ck_assert_uint_eq(UA_Server_setVariableNode_externalValueSource(server, id, &external,
        &notifications), UA_STATUSCODE_GOOD);
    checkProjectedCall(&req, UA_STATUSCODE_GOOD, 1);
    ck_assert_uint_eq(reads, 1);
    ck_assert_uint_eq(UA_Server_deleteNode(server, id, true), UA_STATUSCODE_GOOD);
    UA_NodeId_clear(&id);
} END_TEST

static UA_NodeId
addPropertyMethodType(UA_NodeId *outDeclaration, UA_Boolean copy) {
    UA_NodeId typeId = UA_NODEID_NUMERIC(1, 909001);
    ck_assert_uint_eq(UA_Server_addObjectTypeNode(server, typeId, UA_NS0ID(BASEOBJECTTYPE),
        UA_NS0ID(HASSUBTYPE), UA_QUALIFIEDNAME(1, "OwnerType"),
        UA_ObjectTypeAttributes_default, NULL, NULL), UA_STATUSCODE_GOOD);

    *outDeclaration = insertPropertyMethod(typeId);
    ck_assert_uint_eq(UA_Server_addReference(server, *outDeclaration, UA_NS0ID(HASMODELLINGRULE),
        UA_NS0EXID(MODELLINGRULE_MANDATORY), true), UA_STATUSCODE_GOOD);

    UA_Server_getConfig(server)->copyMethodsOnInstances = copy;
    return typeId;
}

START_TEST(instantiateSharedPropertyMethod) {
    UA_NodeId method;
    UA_NodeId typeId = addPropertyMethodType(&method, false);
    struct SignatureSource input = {0};
    if(_i == 0) {
        input.arg.dataType = UA_NS0ID(UINT32);
        input.arg.valueRank = UA_VALUERANK_SCALAR;
        input.id = addArgumentArray(method, "InputArguments", &input.arg);
    } else {
        addSignatureSource(method, "InputArguments", &input);
    }

    /* Constructing an instance must leave the shared declaration alone. */
    ck_assert_uint_eq(UA_Server_addObjectNode(server, UA_NODEID_NULL, UA_NS0ID(OBJECTSFOLDER),
        UA_NS0ID(ORGANIZES), UA_QUALIFIEDNAME(1, "Owner"), typeId,
        UA_ObjectAttributes_default, NULL, NULL), UA_STATUSCODE_GOOD);
    UA_NodeLockMask locks;
    ck_assert_uint_eq(UA_Server_getNodeLocks(server, input.id, &locks), UA_STATUSCODE_GOOD);
    ck_assert(!(locks & UA_NODELOCK_CALLBACKS));
    UA_Variant value;
    UA_Variant_init(&value);
    ck_assert_uint_eq(UA_Server_readValue(server, input.id, &value), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(input.reads, _i);
    UA_Variant_clear(&value);
    UA_NodeId_clear(&input.id);
} END_TEST

START_TEST(Call_copiedCallbackSignature) {
    UA_CallMethodRequest req;
    UA_CallMethodRequest_init(&req);
    UA_NodeId typeId = addPropertyMethodType(&req.methodId, true);
    struct SignatureSource input = {0}, output = {0};
    addSignatureSource(req.methodId, "InputArguments", &input);
    addSignatureSource(req.methodId, "OutputArguments", &output);

    /* A failed read must fail instantiation, not create a zero-output copy. */
    UA_NodeId instance = UA_NODEID_NUMERIC(1, 909003);
    output.result = UA_STATUSCODE_BADNOTREADABLE;
    ck_assert_uint_eq(UA_Server_addObjectNode(server, instance, UA_NS0ID(OBJECTSFOLDER),
        UA_NS0ID(ORGANIZES), UA_QUALIFIEDNAME(1, "Owner"), typeId,
        UA_ObjectAttributes_default, NULL, NULL), UA_STATUSCODE_BADNOTREADABLE);
    output.result = UA_STATUSCODE_GOOD;
    ck_assert_uint_eq(UA_Server_addObjectNode(server, instance, UA_NS0ID(OBJECTSFOLDER),
        UA_NS0ID(ORGANIZES), UA_QUALIFIEDNAME(1, "Owner"), typeId,
        UA_ObjectAttributes_default, NULL, NULL), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(input.reads, 2);
    ck_assert_uint_eq(output.reads, 2);

    /* The copy must no longer consult the declaration's callbacks. */
    input.arg.dataType = UA_NS0ID(STRING);
    output.result = UA_STATUSCODE_BADNOTREADABLE;
    req.objectId = instance;
    checkProjectedCall(&req, UA_STATUSCODE_BADARGUMENTSMISSING, 0);
    UA_UInt32 number = 42;
    UA_Variant value;
    UA_Variant_setScalar(&value, &number, &UA_TYPES[UA_TYPES_UINT32]);
    req.inputArguments = &value;
    req.inputArgumentsSize = 1;
    checkProjectedCall(&req, UA_STATUSCODE_GOOD, 1);
    ck_assert_uint_eq(input.reads, 2);
    ck_assert_uint_eq(output.reads, 2);

    req.objectId = typeId;
    checkProjectedCall(&req, UA_STATUSCODE_BADINVALIDARGUMENT, 0);
    ck_assert_uint_eq(input.reads, 3);
    UA_NodeId_clear(&input.id);
    UA_NodeId_clear(&output.id);
} END_TEST

START_TEST(Call_copiedPropertySignature) {
    UA_NodeId declaration;
    UA_NodeId typeId = addPropertyMethodType(&declaration, true);
    UA_CallMethodRequest req;
    UA_CallMethodRequest_init(&req);
    req.objectId = typeId;
    req.methodId = declaration;
    checkProjectedCall(&req, UA_STATUSCODE_GOOD, 0);
    UA_Argument arg;
    UA_Argument_init(&arg);
    arg.dataType = UA_NS0ID(UINT32);
    arg.valueRank = UA_VALUERANK_SCALAR;
    UA_NodeId outputId = addArgumentArray(declaration, "OutputArguments", &arg);
    checkProjectedCall(&req, UA_STATUSCODE_GOOD, 1);

    ck_assert_uint_eq(UA_Server_addObjectNode(server, UA_NODEID_NULL, UA_NS0ID(OBJECTSFOLDER),
        UA_NS0ID(ORGANIZES), UA_QUALIFIEDNAME(1, "Owner"), typeId,
        UA_ObjectAttributes_default, NULL, &req.objectId), UA_STATUSCODE_GOOD);
    /* Resolve the override, then confirm that it has its own output property. */
    ck_assert_uint_eq(UA_Server_deleteNode(server, outputId, true), UA_STATUSCODE_GOOD);
    checkProjectedCall(&req, UA_STATUSCODE_GOOD, 1);
    UA_NodeId_clear(&req.objectId);
    UA_NodeId_clear(&outputId);
} END_TEST

static UA_Boolean
hideArgumentProperty(UA_Server *s, UA_AccessControl *ac, const UA_NodeId *sessionId,
                     void *sessionContext, const UA_NodeId *nodeId, void *nodeContext) {
    return !UA_NodeId_equal(nodeId, (const UA_NodeId*)sessionContext);
}

START_TEST(finishHiddenArgumentProperty) {
    UA_Boolean generic = (_i >= 2);
    UA_NodeId method = beginMethod();
    UA_Argument arg = {0};
    arg.dataType = UA_NS0ID(UINT32);
    arg.valueRank = UA_VALUERANK_SCALAR;
    UA_NodeId input = addArgumentArray(method, "InputArguments", &arg);
    UA_NodeId output = addArgumentArray(method, "OutputArguments", &arg);
    if(generic)
        ck_assert_uint_eq(UA_Server_setMethodNodeCallback(server, method, testMethodCallback),
                          UA_STATUSCODE_GOOD);

    /* Hiding either property must not freeze an incomplete signature. */
    UA_Session session;
    UA_Session_init(&session);
    session.state = UA_SESSIONSTATE_ACTIVATED;
    session.sessionId = UA_NODEID_NUMERIC(1, 12345);
    session.context = (_i % 2) ? &output : &input;
    server->config.accessControl.allowBrowseNode = hideArgumentProperty;
    lockServer(server);
    ck_assert_uint_eq(pushSession(server, &session), UA_STATUSCODE_GOOD);
    UA_StatusCode res = generic ? UA_Server_addNode_finish(server, method) :
        UA_Server_addMethodNode_finish(server, method, testMethodCallback, 0, NULL, 0, NULL);
    popSession(server);
    UA_Session_clear(&session, server);
    unlockServer(server);
    ck_assert_uint_eq(res, UA_STATUSCODE_BADUSERACCESSDENIED);

    /* Retry with access to both properties. */
    res = generic ? UA_Server_addNode_finish(server, method) :
        UA_Server_addMethodNode_finish(server, method, testMethodCallback, 0, NULL, 0, NULL);
    ck_assert_uint_eq(res, UA_STATUSCODE_GOOD);
    UA_CallMethodRequest req;
    UA_CallMethodRequest_init(&req);
    req.objectId = testObjectId;
    req.methodId = method;
    checkProjectedCall(&req, UA_STATUSCODE_BADARGUMENTSMISSING, 0);
    UA_UInt32 number = 1;
    UA_Variant v;
    UA_Variant_setScalar(&v, &number, &UA_TYPES[UA_TYPES_UINT32]);
    req.inputArguments = &v;
    req.inputArgumentsSize = 1;
    checkProjectedCall(&req, UA_STATUSCODE_GOOD, 1);
    UA_NodeId_clear(&input);
    UA_NodeId_clear(&output);
    UA_NodeId_clear(&method);
} END_TEST

START_TEST(finishBadArgumentStatus) {
    UA_CallMethodRequest req = {0};
    req.objectId = testObjectId;
    req.methodId = beginMethod();
    ck_assert_uint_eq(UA_Server_setMethodNodeCallback(server, req.methodId, testMethodCallback),
                      UA_STATUSCODE_GOOD);
    UA_Argument arg = {0};
    arg.dataType = UA_NS0ID(UINT32);
    arg.valueRank = UA_VALUERANK_SCALAR;
    UA_NodeId input = addArgumentArray(req.methodId, "InputArguments", &arg);
    UA_NodeId output = addArgumentArray(req.methodId, "OutputArguments", &arg);
    UA_NodeId property = _i == 0 ? input : output;

    /* Valid argument data with a bad status must not become a frozen signature. */
    UA_DataValue dv = {0};
    dv.hasValue = true;
    dv.hasStatus = true;
    dv.status = _i == 0 ? UA_STATUSCODE_BADNODATA : UA_STATUSCODE_BADINTERNALERROR;
    UA_Variant_setArray(&dv.value, &arg, 1, &UA_TYPES[UA_TYPES_ARGUMENT]);
    ck_assert_uint_eq(UA_Server_writeDataValue(server, property, dv), UA_STATUSCODE_GOOD);

    UA_UInt32 number = 42;
    UA_Variant value;
    UA_Variant_setScalar(&value, &number, &UA_TYPES[UA_TYPES_UINT32]);
    req.inputArguments = &value;
    req.inputArgumentsSize = 1;
    checkProjectedCall(&req, dv.status, 0);
    ck_assert_uint_eq(UA_Server_addNode_finish(server, req.methodId), dv.status);
    checkProjectedCall(&req, dv.status, 0);

    /* Repair the original property and retry finish. */
    ck_assert_uint_eq(UA_Server_writeValue(server, property, dv.value), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(UA_Server_addNode_finish(server, req.methodId), UA_STATUSCODE_GOOD);
    checkProjectedCall(&req, UA_STATUSCODE_GOOD, 1);
    UA_NodeId_clear(&input);
    UA_NodeId_clear(&output);
    UA_NodeId_clear(&req.methodId);
} END_TEST

START_TEST(Call_lockedOutputLeavesInputsUntouched) {
    UA_NodeId methodId = beginMethod();
    UA_NodeId inputId = addArgumentArray(methodId, "InputArguments", NULL);
    UA_Argument arg;
    UA_Argument_init(&arg);
    arg.dataType = UA_NS0ID(INT32);
    arg.valueRank = UA_VALUERANK_SCALAR;
    UA_NodeId outputId = addArgumentArray(methodId, "OutputArguments", &arg);
    ck_assert_uint_eq(UA_Server_setNodeLocks(server, outputId, UA_NODELOCK_CALLBACKS),
                      UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(UA_Server_addMethodNode_finish(server, methodId, testMethodCallback,
                                                     0, NULL, 0, NULL),
                      UA_STATUSCODE_BADNOTWRITABLE);
    UA_NodeLockMask locks;
    ck_assert_uint_eq(UA_Server_getNodeLocks(server, inputId, &locks), UA_STATUSCODE_GOOD);
    ck_assert(!(locks & UA_NODELOCK_CALLBACKS));
    UA_MethodCallback callback;
    ck_assert_uint_eq(UA_Server_getMethodNodeCallback(server, methodId, &callback),
                      UA_STATUSCODE_GOOD);
    ck_assert(callback == NULL);

    ck_assert_uint_eq(UA_Server_setNodeLocks(server, outputId, 0), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(UA_Server_addMethodNode_finish(server, methodId, testMethodCallback,
                                                     0, NULL, 0, NULL),
                      UA_STATUSCODE_GOOD);
    UA_CallMethodRequest req;
    UA_CallMethodRequest_init(&req);
    req.objectId = testObjectId;
    req.methodId = methodId;
    UA_CallMethodResult result = UA_Server_call(server, &req);
    ck_assert_uint_eq(result.statusCode, UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(lastOutputSize, 1);
    UA_CallMethodResult_clear(&result);
} END_TEST

START_TEST(Call_emptyArgumentPropertyProjectsEmptyArray) {
    UA_NodeId methodId = beginMethod();
    UA_NodeId propertyId = addArgumentArray(methodId, "InputArguments", NULL);
    /* Generic finish also captures an existing property before the callback
     * is installed. */
    ck_assert_uint_eq(UA_Server_addNode_finish(server, methodId), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(UA_Server_setMethodNodeCallback(server, methodId, testMethodCallback),
                      UA_STATUSCODE_GOOD);
    UA_NodeLockMask locks;
    ck_assert_uint_eq(UA_Server_getNodeLocks(server, propertyId, &locks), UA_STATUSCODE_GOOD);
    ck_assert(locks & UA_NODELOCK_CALLBACKS);

    UA_Variant value;
    UA_Variant_init(&value);
    ck_assert_uint_eq(UA_Server_readValue(server, propertyId, &value),
                      UA_STATUSCODE_GOOD);
    ck_assert_ptr_eq(value.type, &UA_TYPES[UA_TYPES_ARGUMENT]);
    ck_assert_uint_eq(value.arrayLength, 0);
    ck_assert_ptr_eq(value.data, UA_EMPTY_ARRAY_SENTINEL);
    UA_Variant_clear(&value);

    UA_CallMethodRequest req;
    UA_CallMethodRequest_init(&req);
    req.objectId = testObjectId;
    req.methodId = methodId;
    UA_CallMethodResult result = UA_Server_call(server, &req);
    ck_assert_uint_eq(result.statusCode, UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(lastMethodCalled, 1);
    UA_CallMethodResult_clear(&result);
} END_TEST

/* Calling a no-argument method with arguments must return
 * BADTOOMANYARGUMENTS. This path is hit in callWithResolvedMethodAndObject
 * (line 181 of ua_services_method.c in the source tree). */
START_TEST(Call_noArgsMethod_withArgs_rejected) {
    UA_CallMethodRequest req;
    UA_CallMethodRequest_init(&req);
    req.objectId = testObjectId;
    req.methodId = methodNoArgs;

    /* Inject one bogus argument. */
    UA_Variant bogus;
    UA_Variant_init(&bogus);
    UA_Int32 v = 42;
    UA_Variant_setScalarCopy(&bogus, &v, &UA_TYPES[UA_TYPES_INT32]);
    req.inputArgumentsSize = 1;
    req.inputArguments = &bogus;

    UA_CallMethodResult result;
    UA_CallMethodResult_init(&result);
    result = UA_Server_call(server, &req);
    ck_assert_uint_eq(result.statusCode, UA_STATUSCODE_BADTOOMANYARGUMENTS);
    /* Method callback must not have run. */
    ck_assert_uint_eq(lastMethodCalled, 0);

    UA_CallMethodResult_clear(&result);
    UA_Variant_clear(&bogus);
} END_TEST

/* Calling a method with fewer arguments than its definition requires
 * returns BADARGUMENTSMISSING. The arguments are size-checked before
 * the type-check so a wrong count is reported first. */
START_TEST(Call_method_missingArgs_rejected) {
    UA_CallMethodRequest req;
    UA_CallMethodRequest_init(&req);
    req.objectId = testObjectId;
    req.methodId = methodWithInt32In;
    /* No input arguments supplied. */

    UA_CallMethodResult result;
    UA_CallMethodResult_init(&result);
    result = UA_Server_call(server, &req);
    ck_assert_uint_eq(result.statusCode, UA_STATUSCODE_BADARGUMENTSMISSING);
    ck_assert_uint_eq(lastMethodCalled, 0);

    UA_CallMethodResult_clear(&result);
} END_TEST

START_TEST(Call_method_typeMismatch_rejected) {
    UA_CallMethodRequest req;
    UA_CallMethodRequest_init(&req);
    req.objectId = testObjectId;
    req.methodId = methodWithInt32In;

    /* The method wants an Int32 but we send a String. */
    UA_Variant wrongType;
    UA_Variant_init(&wrongType);
    UA_String s = UA_STRING("not an int");
    UA_Variant_setScalarCopy(&wrongType, &s, &UA_TYPES[UA_TYPES_STRING]);
    req.inputArgumentsSize = 1;
    req.inputArguments = &wrongType;

    UA_CallMethodResult result;
    UA_CallMethodResult_init(&result);
    result = UA_Server_call(server, &req);
    ck_assert_uint_eq(result.statusCode, UA_STATUSCODE_BADINVALIDARGUMENT);
    /* The per-argument result array is set so the caller can see
     * exactly which argument failed. */
    ck_assert_uint_eq(result.inputArgumentResultsSize, 1);
    ck_assert(result.inputArgumentResults != NULL);
    ck_assert_uint_eq(result.inputArgumentResults[0],
                     UA_STATUSCODE_BADTYPEMISMATCH);
    ck_assert_uint_eq(lastMethodCalled, 0);

    UA_CallMethodResult_clear(&result);
    UA_Variant_clear(&wrongType);
} END_TEST

START_TEST(Call_method_correctArgs_succeeds) {
    UA_CallMethodRequest req;
    UA_CallMethodRequest_init(&req);
    req.objectId = testObjectId;
    req.methodId = methodWithInt32In;

    UA_Variant correctArg;
    UA_Variant_init(&correctArg);
    UA_Int32 v = 7;
    UA_Variant_setScalarCopy(&correctArg, &v, &UA_TYPES[UA_TYPES_INT32]);
    req.inputArgumentsSize = 1;
    req.inputArguments = &correctArg;

    UA_CallMethodResult result;
    UA_CallMethodResult_init(&result);
    result = UA_Server_call(server, &req);
    ck_assert_uint_eq(result.statusCode, UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(lastMethodCalled, 1);

    UA_CallMethodResult_clear(&result);
    UA_Variant_clear(&correctArg);
} END_TEST

START_TEST(Call_inputTypeRegisteredAfterFinish) {
    UA_DataType type = UA_TYPES[UA_TYPES_INT32];
    type.typeId = UA_NODEID_NUMERIC(1, 604200);
    type.typeKind = UA_DATATYPEKIND_ENUM;
    UA_Argument arg = {0};
    arg.name = UA_STRING("choice");
    arg.dataType = type.typeId;
    arg.valueRank = UA_VALUERANK_SCALAR;

    UA_CallMethodRequest req = {0};
    req.objectId = testObjectId;
    req.methodId = beginMethod();
    UA_StatusCode res = UA_Server_addMethodNode_finish(
        server, req.methodId, testMethodCallback, 1, &arg, 0, NULL);
    ck_assert_uint_eq(res, UA_STATUSCODE_GOOD);

    /* The descriptor was unavailable at finish. Call must still convert the Int32. */
    ck_assert_uint_eq(UA_Server_addDataType(server, UA_NS0ID(ENUMERATION), &type),
                      UA_STATUSCODE_GOOD);
    UA_Int32 choice = 1;
    UA_Variant input;
    UA_Variant_setScalar(&input, &choice, &UA_TYPES[UA_TYPES_INT32]);
    req.inputArguments = &input;
    req.inputArgumentsSize = 1;
    UA_CallMethodResult result = UA_Server_call(server, &req);
    ck_assert_uint_eq(result.statusCode, UA_STATUSCODE_GOOD);
    ck_assert_ptr_eq(lastInputType, UA_Server_findDataType(server, &type.typeId));
    ck_assert_ptr_eq(input.type, &UA_TYPES[UA_TYPES_INT32]);
    UA_CallMethodResult_clear(&result);
    UA_NodeId_clear(&req.methodId);
} END_TEST

static UA_StatusCode
checkByteArrays(UA_Server *s, const UA_NodeId *sessionId, void *sessionContext,
                const UA_NodeId *methodId, void *methodContext,
                const UA_NodeId *objectId, void *objectContext,
                size_t inputSize, const UA_Variant *input,
                size_t outputSize, UA_Variant *output) {
    ck_assert_uint_eq(inputSize, 2);
    for(size_t i = 0; i < inputSize; i++) {
        ck_assert(UA_Variant_hasArrayType(&input[i], &UA_TYPES[UA_TYPES_BYTE]));
        ck_assert_uint_eq(input[i].arrayLength, 3 - i);
    }
    lastMethodCalled++;
    return UA_STATUSCODE_GOOD;
}

START_TEST(Call_matchingTypesCheckRankAndDimensions) {
    UA_Argument args[2];
    UA_Argument_init(&args[0]);
    args[0].name = UA_STRING("values");
    args[0].dataType = UA_TYPES[UA_TYPES_BYTE].typeId;
    args[0].valueRank = UA_VALUERANK_ONE_DIMENSION;
    args[1] = args[0];
    args[1].name = UA_STRING("limits");
    UA_UInt32 maxLength = 2;
    args[1].arrayDimensionsSize = 1;
    args[1].arrayDimensions = &maxLength;

    UA_CallMethodRequest req;
    UA_CallMethodRequest_init(&req);
    req.objectId = testObjectId;
    UA_MethodAttributes attr = UA_MethodAttributes_default;
    attr.executable = true;
    UA_StatusCode res = UA_Server_addMethodNode(
        server, UA_NODEID_NULL, req.objectId, UA_NS0ID(HASCOMPONENT),
        UA_QUALIFIEDNAME(1, "checkArrays"), attr, checkByteArrays,
        2, args, 0, NULL, NULL, &req.methodId);
    ck_assert_uint_eq(res, UA_STATUSCODE_GOOD);

    /* Both types match. The first input is a scalar and the second is too long. */
    UA_Byte data[3] = {1, 2, 3};
    UA_Variant inputs[2];
    UA_Variant_setScalar(&inputs[0], data, &UA_TYPES[UA_TYPES_BYTE]);
    UA_Variant_setArray(&inputs[1], data, 3, &UA_TYPES[UA_TYPES_BYTE]);
    req.inputArguments = inputs;
    req.inputArgumentsSize = 2;
    UA_CallMethodResult result = UA_Server_call(server, &req);
    ck_assert_uint_eq(result.statusCode, UA_STATUSCODE_BADINVALIDARGUMENT);
    ck_assert_uint_eq(result.inputArgumentResultsSize, 2);
    ck_assert_uint_eq(result.inputArgumentResults[0], UA_STATUSCODE_BADTYPEMISMATCH);
    ck_assert_uint_eq(result.inputArgumentResults[1], UA_STATUSCODE_BADTYPEMISMATCH);
    ck_assert_uint_eq(lastMethodCalled, 0);
    UA_CallMethodResult_clear(&result);

    UA_Variant_setArray(&inputs[0], data, 3, &UA_TYPES[UA_TYPES_BYTE]);
    result = UA_Server_call(server, &req);
    ck_assert_uint_eq(result.statusCode, UA_STATUSCODE_BADINVALIDARGUMENT);
    ck_assert_uint_eq(result.inputArgumentResultsSize, 2);
    ck_assert_uint_eq(result.inputArgumentResults[0], UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(result.inputArgumentResults[1], UA_STATUSCODE_BADTYPEMISMATCH);
    UA_CallMethodResult_clear(&result);

    UA_Variant_setArray(&inputs[1], data, 2, &UA_TYPES[UA_TYPES_BYTE]);
    result = UA_Server_call(server, &req);
    ck_assert_uint_eq(result.statusCode, UA_STATUSCODE_GOOD);
    ck_assert_ptr_eq(result.inputArgumentResults, NULL);
    ck_assert_uint_eq(lastMethodCalled, 1);
    UA_CallMethodResult_clear(&result);

    /* The same 1D shape can be explicit. A 2D array must not be flattened. */
    UA_UInt32 dims[] = {2, 1};
    inputs[1].arrayDimensions = dims;
    inputs[1].arrayDimensionsSize = 1;
    result = UA_Server_call(server, &req);
    ck_assert_uint_eq(result.statusCode, UA_STATUSCODE_GOOD);
    UA_CallMethodResult_clear(&result);
    inputs[1].arrayDimensionsSize = 2;
    result = UA_Server_call(server, &req);
    ck_assert_uint_eq(result.statusCode, UA_STATUSCODE_BADINVALIDARGUMENT);
    UA_CallMethodResult_clear(&result);

    /* Adjust a later input without modifying the request. */
    UA_ByteString bytes = UA_BYTESTRING("ab");
    UA_Variant_setScalar(&inputs[1], &bytes, &UA_TYPES[UA_TYPES_BYTESTRING]);
    result = UA_Server_call(server, &req);
    ck_assert_uint_eq(result.statusCode, UA_STATUSCODE_GOOD);
    ck_assert(UA_Variant_hasScalarType(&inputs[1], &UA_TYPES[UA_TYPES_BYTESTRING]));
    ck_assert_ptr_eq(inputs[1].data, &bytes);
    UA_CallMethodResult_clear(&result);

    /* Both conversions must reach the callback. Check bounds after conversion. */
    UA_ByteString longer = UA_BYTESTRING("abc");
    UA_Variant_setScalar(&inputs[0], &longer, &UA_TYPES[UA_TYPES_BYTESTRING]);
    result = UA_Server_call(server, &req);
    ck_assert_uint_eq(result.statusCode, UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(lastMethodCalled, 4);
    ck_assert_ptr_eq(inputs[0].data, &longer);
    ck_assert_ptr_eq(inputs[1].data, &bytes);
    UA_CallMethodResult_clear(&result);

    /* A conversion in the first slot must preserve later unchanged inputs. */
    UA_Variant_setArray(&inputs[1], data, 2, &UA_TYPES[UA_TYPES_BYTE]);
    result = UA_Server_call(server, &req);
    ck_assert_uint_eq(result.statusCode, UA_STATUSCODE_GOOD);
    ck_assert_ptr_eq(inputs[0].data, &longer);
    ck_assert_ptr_eq(inputs[1].data, data);
    UA_CallMethodResult_clear(&result);

    UA_Variant_setScalar(&inputs[1], &longer, &UA_TYPES[UA_TYPES_BYTESTRING]);
    result = UA_Server_call(server, &req);
    ck_assert_uint_eq(result.statusCode, UA_STATUSCODE_BADINVALIDARGUMENT);
    ck_assert_uint_eq(result.inputArgumentResultsSize, 2);
    ck_assert_uint_eq(result.inputArgumentResults[1], UA_STATUSCODE_BADTYPEMISMATCH);
    ck_assert_uint_eq(lastMethodCalled, 5);
    UA_CallMethodResult_clear(&result);
    UA_NodeId_clear(&req.methodId);
} END_TEST

START_TEST(Call_outputArgumentsValueSourceLocked) {
    UA_CallbackValueSource source = {NULL, NULL};
    UA_StatusCode res = UA_Server_setVariableNode_callbackValueSource(
        server, outputArgumentsId, source);
    ck_assert_uint_eq(res, UA_STATUSCODE_BADNOTWRITABLE);

    /* The owner can replace the callback after explicitly unlocking it.
     * This does not change the signature used by Call. */
    ck_assert_uint_eq(UA_Server_setNodeLocks(server, outputArgumentsId, 0),
                      UA_STATUSCODE_GOOD);
    res = UA_Server_setVariableNode_callbackValueSource(server, outputArgumentsId, source);
    ck_assert_uint_eq(res, UA_STATUSCODE_GOOD);

    UA_CallMethodRequest req;
    UA_CallMethodRequest_init(&req);
    req.objectId = testObjectId;
    req.methodId = methodWithOutput;

    UA_CallMethodResult result = UA_Server_call(server, &req);
    ck_assert_uint_eq(result.statusCode, UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(lastOutputSize, 1);
    ck_assert_uint_eq(lastMethodCalled, 1);
    UA_CallMethodResult_clear(&result);
} END_TEST

START_TEST(Call_scalarArgumentProperties) {
    UA_NodeId method = beginMethod();
    UA_Argument arg;
    UA_Argument_init(&arg);
    arg.name = UA_STRING("value");
    arg.dataType = UA_NS0ID(UINT32);
    arg.valueRank = UA_VALUERANK_SCALAR;
    UA_VariableAttributes attr = UA_VariableAttributes_default;
    attr.dataType = UA_NS0ID(ARGUMENT);
    attr.valueRank = UA_VALUERANK_SCALAR;
    UA_Variant_setScalar(&attr.value, &arg, &UA_TYPES[UA_TYPES_ARGUMENT]);

    UA_NodeId ids[2];
    UA_QualifiedName names[2] = {UA_QUALIFIEDNAME(0, "InputArguments"),
                                 UA_QUALIFIEDNAME(0, "OutputArguments")};
    for(size_t i = 0; i < 2; i++)
        ck_assert_uint_eq(UA_Server_addVariableNode(server, UA_NODEID_NULL, method,
            UA_NS0ID(HASPROPERTY), names[i], UA_NS0ID(PROPERTYTYPE), attr, NULL, &ids[i]),
            UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(UA_Server_addMethodNode_finish(server, method, testMethodCallback,
                                                     0, NULL, 0, NULL), UA_STATUSCODE_GOOD);
    for(size_t i = 0; i < 2; i++) {
        UA_Int32 rank;
        ck_assert_uint_eq(UA_Server_readValueRank(server, ids[i], &rank), UA_STATUSCODE_GOOD);
        ck_assert_int_eq(rank, UA_VALUERANK_SCALAR);
        UA_Variant value;
        UA_Variant_init(&value);
        ck_assert_uint_eq(UA_Server_readValue(server, ids[i], &value), UA_STATUSCODE_GOOD);
        ck_assert(UA_Variant_hasScalarType(&value, &UA_TYPES[UA_TYPES_ARGUMENT]));
        ck_assert(UA_String_equal(&((UA_Argument*)value.data)->name, &arg.name));
        UA_Variant_clear(&value);
    }

    UA_DataValue replacement;
    UA_DataValue_init(&replacement);
    replacement.hasValue = true;
    replacement.value = attr.value;
    replacement.value.storageType = UA_VARIANT_DATA_NODELETE;
    ck_assert_uint_eq(UA_Server_setVariableNode_internalValueSource(server, ids[1],
        &replacement, NULL), UA_STATUSCODE_BADNOTWRITABLE);

    UA_CallMethodRequest req;
    UA_CallMethodRequest_init(&req);
    req.objectId = testObjectId;
    req.methodId = method;
    UA_CallMethodResult result = UA_Server_call(server, &req);
    ck_assert_uint_eq(result.statusCode, UA_STATUSCODE_BADARGUMENTSMISSING);
    UA_CallMethodResult_clear(&result);

    UA_UInt32 number = 42;
    UA_Variant input;
    UA_Variant_setScalar(&input, &number, &UA_TYPES[UA_TYPES_UINT32]);
    req.inputArguments = &input;
    req.inputArgumentsSize = 1;
    result = UA_Server_call(server, &req);
    ck_assert_uint_eq(result.statusCode, UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(lastMethodCalled, 1);
    ck_assert_uint_eq(lastOutputSize, 1);
    ck_assert_uint_eq(result.outputArgumentsSize, 1);
    UA_CallMethodResult_clear(&result);
    UA_NodeId_clear(&ids[0]);
    UA_NodeId_clear(&ids[1]);
    UA_NodeId_clear(&method);
} END_TEST

START_TEST(Check_methodOutputArgumentCount) {
    ck_assert_uint_eq(checkMethodOutputArguments(0, 1),
                      UA_STATUSCODE_BADARGUMENTSMISSING);
    ck_assert_uint_eq(checkMethodOutputArguments(1, 1),
                      UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(checkMethodOutputArguments(2, 1),
                      UA_STATUSCODE_BADTOOMANYARGUMENTS);
} END_TEST

/* ==== UA_MAX_METHOD_ARGUMENTS guard ==== */

START_TEST(Call_method_exceedsMaxArgs_rejected) {
    UA_CallMethodRequest req;
    UA_CallMethodRequest_init(&req);
    req.objectId = testObjectId;
    req.methodId = methodWithInt32In;

    UA_Variant args[UA_MAX_METHOD_ARGUMENTS + 1];
    memset(args, 0, sizeof(args));
    req.inputArgumentsSize = UA_MAX_METHOD_ARGUMENTS + 1;
    req.inputArguments = args;

    UA_CallMethodResult result = UA_Server_call(server, &req);
    ck_assert_uint_eq(result.statusCode, UA_STATUSCODE_BADTOOMANYARGUMENTS);

    UA_CallMethodResult_clear(&result);
} END_TEST

/* ==== Method node with wrong NodeClass ==== */

START_TEST(Call_methodNode_wrongNodeClass_rejected) {
    /* src/server/ua_services_method.c: ~270-271 (Operation_CallMethod):
     * The method's browseName is fetched via lookup; if the resulting
     * node is not UA_NODECLASS_METHOD, the call is rejected. The
     * existing tests use a valid methodId (the method is a
     * UA_NODECLASS_METHOD node) -- they don't exercise the
     * 'methodId points to a non-method node' branch.
     * We use one of the object nodes we created earlier as a
     * bogus methodId. */
    UA_CallMethodRequest req;
    UA_CallMethodRequest_init(&req);
    req.objectId = testObjectId;
    req.methodId = testObjectId; /* not a method node */

    UA_CallMethodResult result = UA_Server_call(server, &req);
    ck_assert(result.statusCode != UA_STATUSCODE_GOOD);

    UA_CallMethodResult_clear(&result);
} END_TEST

/* ==== Suite ==== */

static UA_NodeId failingMethod;

static UA_StatusCode
failMethodConstructor(UA_Server *s, const UA_NodeId *sessionId, void *sessionContext,
                      const UA_NodeId *nodeId, void **context) {
    return UA_NodeId_equal(nodeId, &failingMethod) ?
        UA_STATUSCODE_BADINTERNALERROR : UA_STATUSCODE_GOOD;
}

START_TEST(finishSharedArgumentProperty) {
    /* Finish the second parent first, as in a generated NodeSet. */
    failingMethod = beginMethod();
    UA_Argument arg = {0};
    arg.name = UA_STRING("shared");
    arg.dataType = UA_NS0ID(UINT32);
    arg.valueRank = UA_VALUERANK_SCALAR;
    UA_NodeId input = addArgumentArray(failingMethod, "InputArguments", &arg);
    UA_NodeId other = beginMethod();
    ck_assert_uint_eq(UA_Server_addReference(server, other, UA_NS0ID(HASPROPERTY),
        UA_EXPANDEDNODEID_NODEID(input), true), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(UA_Server_addNode_finish(server, other), UA_STATUSCODE_GOOD);

    /* A failed constructor must leave the other Method's projection locked. */
    UA_GlobalNodeLifecycle lifecycle = {0};
    lifecycle.constructor = failMethodConstructor;
    UA_GlobalNodeLifecycle *old = UA_Server_getConfig(server)->nodeLifecycle;
    UA_Server_getConfig(server)->nodeLifecycle = &lifecycle;
    UA_StatusCode res = UA_Server_addNode_finish(server, failingMethod);
    UA_Server_getConfig(server)->nodeLifecycle = old;
    ck_assert_uint_eq(res, UA_STATUSCODE_BADINTERNALERROR);
    UA_NodeLockMask locks;
    ck_assert_uint_eq(UA_Server_getNodeLocks(server, input, &locks), UA_STATUSCODE_GOOD);
    ck_assert(locks & UA_NODELOCK_CALLBACKS);

    ck_assert_uint_eq(UA_Server_addMethodNode_finish(server, failingMethod, testMethodCallback,
        0, NULL, 0, NULL), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(UA_Server_deleteNode(server, other, true), UA_STATUSCODE_GOOD);
    UA_Variant value;
    ck_assert_uint_eq(UA_Server_readValue(server, input, &value), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(value.arrayLength, 1);
    ck_assert(UA_String_equal(&((UA_Argument*)value.data)->name, &arg.name));
    UA_Variant_clear(&value);

    UA_CallMethodRequest req = {0};
    req.objectId = testObjectId;
    req.methodId = failingMethod;
    checkProjectedCall(&req, UA_STATUSCODE_BADARGUMENTSMISSING, 0);
    UA_UInt32 number = 42;
    UA_Variant_setScalar(&value, &number, &UA_TYPES[UA_TYPES_UINT32]);
    req.inputArguments = &value;
    req.inputArgumentsSize = 1;
    checkProjectedCall(&req, UA_STATUSCODE_GOOD, 0);
    UA_NodeId_clear(&input);
    UA_NodeId_clear(&other);
    UA_NodeId_clear(&failingMethod);
} END_TEST

static void
checkFailedFinish(UA_Boolean generic) {
    failingMethod = beginMethod();
    UA_Argument arg;
    UA_Argument_init(&arg);
    arg.name = UA_STRING("original");
    arg.dataType = UA_NS0ID(UINT32);
    arg.valueRank = UA_VALUERANK_SCALAR;
    UA_NodeId inputId = addArgumentArray(failingMethod, "InputArguments", &arg);
    if(generic)
        ck_assert_uint_eq(UA_Server_setMethodNodeCallback(server, failingMethod,
                            testMethodCallback), UA_STATUSCODE_GOOD);

    UA_GlobalNodeLifecycle lifecycle = {0};
    lifecycle.constructor = failMethodConstructor;
    UA_GlobalNodeLifecycle *old = UA_Server_getConfig(server)->nodeLifecycle;
    UA_Server_getConfig(server)->nodeLifecycle = &lifecycle;
    UA_StatusCode res = generic ? UA_Server_addNode_finish(server, failingMethod) :
        UA_Server_addMethodNode_finish(server, failingMethod, testMethodCallback,
                                       0, NULL, 1, &arg);
    UA_Server_getConfig(server)->nodeLifecycle = old;
    ck_assert_uint_eq(res, UA_STATUSCODE_BADINTERNALERROR);

    /* Keep the original callback and property. Remove the newly added output. */
    UA_MethodCallback callback;
    ck_assert_uint_eq(UA_Server_getMethodNodeCallback(server, failingMethod, &callback),
                      UA_STATUSCODE_GOOD);
    ck_assert(callback == (generic ? testMethodCallback : NULL));
    UA_NodeLockMask locks;
    ck_assert_uint_eq(UA_Server_getNodeLocks(server, inputId, &locks), UA_STATUSCODE_GOOD);
    ck_assert(!(locks & UA_NODELOCK_CALLBACKS));
    UA_Variant value;
    UA_Variant_init(&value);
    ck_assert_uint_eq(UA_Server_readValue(server, inputId, &value), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(value.arrayLength, 1);
    ck_assert(UA_String_equal(&((UA_Argument*)value.data)->name, &arg.name));
    UA_Variant_clear(&value);
    ck_assert_uint_eq(UA_Server_readObjectProperty(server, failingMethod,
        UA_QUALIFIEDNAME(0, "OutputArguments"), &value), UA_STATUSCODE_BADNOMATCH);

    UA_CallMethodRequest req;
    UA_CallMethodRequest_init(&req);
    req.objectId = testObjectId;
    req.methodId = failingMethod;
    UA_UInt32 number = 42;
    UA_Variant_setScalar(&value, &number, &UA_TYPES[UA_TYPES_UINT32]);
    req.inputArguments = &value;
    req.inputArgumentsSize = 1;
    /* Only generic finish had a callback before construction. That callback
     * can still use the restored InputArguments property before retry. */
    checkProjectedCall(&req, generic ? UA_STATUSCODE_GOOD : UA_STATUSCODE_BADINTERNALERROR, 0);

    res = generic ? UA_Server_addNode_finish(server, failingMethod) :
        UA_Server_addMethodNode_finish(server, failingMethod, testMethodCallback,
                                       0, NULL, 0, NULL);
    ck_assert_uint_eq(res, UA_STATUSCODE_GOOD);
    checkProjectedCall(&req, UA_STATUSCODE_GOOD, 0);
    UA_NodeId_clear(&inputId);
    UA_NodeId_clear(&failingMethod);
}

START_TEST(finishMethodConstructorFailure) {
    checkFailedFinish(false);
} END_TEST

static UA_NodeId nestedMethod;
static unsigned nestedConstructorCalls;

static UA_StatusCode
countNestedMethodConstructor(UA_Server *s, const UA_NodeId *sessionId,
                             void *sessionContext, const UA_NodeId *id, void **context) {
    if(UA_NodeId_equal(id, &nestedMethod))
        nestedConstructorCalls++;
    return UA_STATUSCODE_GOOD;
}

START_TEST(finishMethodThroughParent) {
    UA_NodeId parent;
    UA_ObjectAttributes obj = UA_ObjectAttributes_default;
    ck_assert_uint_eq(UA_Server_addNode_begin(server, UA_NODECLASS_OBJECT, UA_NODEID_NULL,
        UA_NS0ID(OBJECTSFOLDER), UA_NS0ID(ORGANIZES), UA_QUALIFIEDNAME(1, "Container"),
        UA_NS0ID(BASEOBJECTTYPE), &obj, &UA_TYPES[UA_TYPES_OBJECTATTRIBUTES], NULL, &parent),
        UA_STATUSCODE_GOOD);
    UA_MethodAttributes ma = UA_MethodAttributes_default;
    ma.executable = true;
    ck_assert_uint_eq(UA_Server_addNode_begin(server, UA_NODECLASS_METHOD, UA_NODEID_NULL,
        parent, UA_NS0ID(HASCOMPONENT), UA_QUALIFIEDNAME(1, "Child"), UA_NODEID_NULL,
        &ma, &UA_TYPES[UA_TYPES_METHODATTRIBUTES], NULL, &nestedMethod), UA_STATUSCODE_GOOD);
    UA_Argument arg;
    UA_Argument_init(&arg);
    arg.name = UA_STRING("number");
    arg.dataType = UA_NS0ID(UINT32);
    arg.valueRank = UA_VALUERANK_SCALAR;
    UA_NodeId input = addArgumentArray(nestedMethod, "InputArguments", &arg);
    UA_Boolean explicitFinish = (_i == 2);
    if(!explicitFinish)
        ck_assert_uint_eq(UA_Server_setMethodNodeCallback(server, nestedMethod, testMethodCallback),
                          UA_STATUSCODE_GOOD);

    UA_GlobalNodeLifecycle local = {0};
    local.constructor = countNestedMethodConstructor;
    UA_GlobalNodeLifecycle *old = UA_Server_getConfig(server)->nodeLifecycle;
    UA_Server_getConfig(server)->nodeLifecycle = &local;
    nestedConstructorCalls = 0;
    if(_i == 0)
        ck_assert_uint_eq(UA_Server_addNode_finish(server, nestedMethod), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(UA_Server_addNode_finish(server, parent), UA_STATUSCODE_GOOD);
    if(explicitFinish) {
        /* Supply the callback and a missing output after parent construction. */
        ck_assert_uint_eq(UA_Server_addMethodNode_finish(server, nestedMethod,
            testMethodCallback, 0, NULL, 1, &arg), UA_STATUSCODE_GOOD);
    } else {
        ck_assert_uint_eq(UA_Server_addNode_finish(server, nestedMethod), UA_STATUSCODE_GOOD);
    }
    UA_Server_getConfig(server)->nodeLifecycle = old;
    ck_assert_uint_eq(nestedConstructorCalls, 1);

    UA_NodeLockMask locks;
    ck_assert_uint_eq(UA_Server_getNodeLocks(server, input, &locks), UA_STATUSCODE_GOOD);
    ck_assert(locks & UA_NODELOCK_CALLBACKS);
    UA_Variant value;
    UA_Variant_setArray(&value, &arg, 1, &UA_TYPES[UA_TYPES_ARGUMENT]);
    ck_assert_uint_eq(UA_Server_writeValue(server, input, value),
                      UA_STATUSCODE_BADWRITENOTSUPPORTED);
    UA_CallMethodRequest req;
    UA_CallMethodRequest_init(&req);
    req.objectId = parent;
    req.methodId = nestedMethod;
    checkProjectedCall(&req, UA_STATUSCODE_BADARGUMENTSMISSING, 0);
    ck_assert_uint_eq(UA_Server_deleteNode(server, input, true), UA_STATUSCODE_GOOD);
    checkProjectedCall(&req, UA_STATUSCODE_BADARGUMENTSMISSING, 0);

    UA_UInt32 number = 42;
    UA_Variant_setScalar(&value, &number, &UA_TYPES[UA_TYPES_UINT32]);
    req.inputArguments = &value;
    req.inputArgumentsSize = 1;
    checkProjectedCall(&req, UA_STATUSCODE_GOOD, explicitFinish ? 1 : 0);
    UA_NodeId_clear(&parent);
    UA_NodeId_clear(&input);
    UA_NodeId_clear(&nestedMethod);
} END_TEST

START_TEST(finishGenericConstructorFailure) {
    checkFailedFinish(true);
} END_TEST

static size_t constructedChildren;

static UA_StatusCode
countConstructors(UA_Server *s, const UA_NodeId *sessionId, void *sessionContext,
                  const UA_NodeId *nodeId, void **context) {
    constructedChildren++;
    return UA_STATUSCODE_GOOD;
}

START_TEST(finishLockedMethodSkipsChildren) {
    UA_NodeId id = beginMethod();
    ck_assert_uint_eq(UA_Server_setNodeLocks(server, id, UA_NODELOCK_CALLBACKS),
                      UA_STATUSCODE_GOOD);
    UA_Argument arg;
    UA_Argument_init(&arg);
    arg.dataType = UA_NS0ID(UINT32);
    arg.valueRank = UA_VALUERANK_SCALAR;
    UA_GlobalNodeLifecycle lifecycle = {0};
    lifecycle.constructor = countConstructors;
    UA_GlobalNodeLifecycle *old = UA_Server_getConfig(server)->nodeLifecycle;
    UA_Server_getConfig(server)->nodeLifecycle = &lifecycle;
    constructedChildren = 0;
    UA_StatusCode res = UA_Server_addMethodNode_finish(server, id, testMethodCallback,
                                                       1, &arg, 0, NULL);
    UA_Server_getConfig(server)->nodeLifecycle = old;
    ck_assert_uint_eq(res, UA_STATUSCODE_BADNOTWRITABLE);
    ck_assert_uint_eq(constructedChildren, 0);
    UA_NodeId_clear(&id);
} END_TEST

static Suite *
testSuite(void) {
    Suite *s = suite_create("Services Method Coverage");
    TCase *tc = tcase_create("Operation_CallMethod error paths");
    tcase_set_timeout(tc, 30);
    tcase_add_checked_fixture(tc, setup, teardown);
    tcase_add_loop_test(tc, finishHiddenArgumentProperty, 0, 4);
    tcase_add_loop_test(tc, finishBadArgumentStatus, 0, 2);
    tcase_add_test(tc, finishLockedMethodSkipsChildren);
    tcase_add_test(tc, finishSharedArgumentProperty);
    tcase_add_test(tc, finishMethodConstructorFailure);
    tcase_add_test(tc, finishGenericConstructorFailure);
    tcase_add_loop_test(tc, finishMethodThroughParent, 0, 3);
    tcase_add_test(tc, Call_noArgsMethod_withArgs_rejected);
    tcase_add_test(tc, Call_method_missingArgs_rejected);
    tcase_add_test(tc, Call_method_typeMismatch_rejected);
    tcase_add_test(tc, Call_method_correctArgs_succeeds);
    tcase_add_test(tc, Call_inputTypeRegisteredAfterFinish);
    tcase_add_test(tc, Call_matchingTypesCheckRankAndDimensions);
    tcase_add_test(tc, Call_argumentPropertyProjectsImmutableSignature);
    tcase_add_test(tc, Call_selectivePropertySignature);
    tcase_add_loop_test(tc, instantiateSharedPropertyMethod, 0, 2);
    tcase_add_test(tc, Call_callbackPropertySignature);
    tcase_add_test(tc, Call_externalPropertySignature);
    tcase_add_test(tc, Call_copiedPropertySignature);
    tcase_add_test(tc, Call_copiedCallbackSignature);
    tcase_add_test(tc, Call_lockedOutputLeavesInputsUntouched);
    tcase_add_test(tc, Call_emptyArgumentPropertyProjectsEmptyArray);
    tcase_add_test(tc, Call_outputArgumentsValueSourceLocked);
    tcase_add_test(tc, Call_scalarArgumentProperties);
    tcase_add_test(tc, Check_methodOutputArgumentCount);
    tcase_add_test(tc, Call_method_exceedsMaxArgs_rejected);
    tcase_add_test(tc, Call_methodNode_wrongNodeClass_rejected);
    suite_add_tcase(s, tc);
    return s;
}

int main(void) {
    Suite *s = testSuite();
    SRunner *sr = srunner_create(s);
    srunner_set_fork_status(sr, CK_NOFORK);
    srunner_run_all(sr, CK_NORMAL);
    int number_failed = srunner_ntests_failed(sr);
    srunner_free(sr);
    return (number_failed == 0) ? EXIT_SUCCESS : EXIT_FAILURE;
}
