/* This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/.
 *
 *    Copyright 2015 (c) Chris Iatrou
 *    Copyright 2015-2017 (c) Florian Palm
 *    Copyright 2015-2018 (c) Fraunhofer IOSB (Author: Julius Pfrommer)
 *    Copyright 2015-2016 (c) Sten Grüner
 *    Copyright 2015 (c) Oleksiy Vasylyev
 *    Copyright 2016 (c) LEvertz
 *    Copyright 2017 (c) Stefan Profanter, fortiss GmbH
 *    Copyright 2017 (c) Julian Grothoff
 *    Copyright 2020 (c) Hilscher Gesellschaft für Systemautomation mbH (Author: Martin Lang)
 *    Copyright (c) 2025 Pilz GmbH & Co. KG, Author: Marcel Patzlaff
 */

#include "ua_services.h"
#include "ua_server_internal.h"

static const UA_QualifiedName argumentNames[] = {
    {0, UA_STRING_STATIC("InputArguments")},
    {0, UA_STRING_STATIC("OutputArguments")}
};

/* The two property descriptions are supplied in argumentNames order.
 * Existing NodeSet properties take precedence. */
typedef struct {
    size_t size;
    const UA_Argument *args;
    UA_NodeId requestedId;
    UA_NodeId *outId;
} ArgumentProperty;

typedef struct {
    UA_MethodCallback callback;
    UA_Boolean lock;
    ArgumentProperty properties[2];
} MethodDefinition;

static UA_StatusCode
addArgumentProperty(UA_Server *server, UA_Byte owner, UA_NodeId methodId,
                    UA_QualifiedName name, const ArgumentProperty *property,
                    UA_NodeId *outId) {
    UA_VariableAttributes attr = UA_VariableAttributes_default;
    attr.displayName.text = name.name;
    attr.dataType = UA_TYPES[UA_TYPES_ARGUMENT].typeId;
    attr.valueRank = UA_VALUERANK_ONE_DIMENSION;
    UA_UInt32 dimension = (UA_UInt32)property->size;
    attr.arrayDimensions = &dimension;
    attr.arrayDimensionsSize = 1;
    UA_Variant_setArray(&attr.value, (void*)(uintptr_t)property->args,
                        property->size, &UA_TYPES[UA_TYPES_ARGUMENT]);
    UA_StatusCode res;
    UA_WITH_NODEOWNER(server, owner,
        res = addNode(server, UA_NODECLASS_VARIABLE, property->requestedId, methodId,
                      UA_NS0ID(HASPROPERTY), name, UA_NS0ID(PROPERTYTYPE), &attr,
                      &UA_TYPES[UA_TYPES_VARIABLEATTRIBUTES], NULL, outId));
    return res;
}

static UA_StatusCode
addMethodNodeEx_finish(UA_Server *server, UA_NodeId nodeId,
                       const MethodDefinition *def) {
    UA_StatusCode retval;
    if(!getServiceSession(server, &retval))
        return retval;

    /* Reject locked Methods before creating children or running their
     * constructors. Callback installation rechecks the lock after creation. */
    const UA_Node *node = UA_NODESTORE_GET_SELECTIVE(server, &nodeId,
        UA_NODEATTRIBUTESMASK_NONE, UA_REFERENCETYPESET_NONE, UA_BROWSEDIRECTION_INVALID);
    if(!node)
        return UA_STATUSCODE_BADNODEIDUNKNOWN;
    UA_Byte owner = node->head.ownerIndex;
    UA_Boolean locked = nodeHasAnyLock(&node->head, UA_NODELOCK_CALLBACKS);
    UA_NODESTORE_RELEASE(server, node);
    if(locked)
        return UA_STATUSCODE_BADNOTWRITABLE;

    /* Borrow existing NodeIds from the browse result. Only the properties
     * created here need to be rolled back on failure. */
    UA_NodeId added[2] = {UA_NODEID_NULL, UA_NODEID_NULL};
    const UA_NodeId *ids[2] = {&added[0], &added[1]};
    UA_BrowseDescription bd;
    UA_BrowseDescription_init(&bd);
    bd.nodeId = nodeId;
    bd.referenceTypeId = UA_NS0ID(HASPROPERTY);
    bd.nodeClassMask = UA_NODECLASS_VARIABLE;
    bd.resultMask = UA_BROWSERESULTMASK_BROWSENAME;
    UA_BrowseResult br = browseAll(server, &bd);
    retval = br.statusCode;
    if(retval != UA_STATUSCODE_GOOD)
        goto cleanup;
    for(size_t i = 0; i < br.referencesSize; i++) {
        const UA_ReferenceDescription *rd = &br.references[i];
        for(size_t j = 0; j < 2; j++) {
            if(UA_QualifiedName_equal(&rd->browseName, &argumentNames[j]))
                ids[j] = &rd->nodeId.nodeId;
        }
    }

    for(size_t i = 0; i < 2; i++) {
        if(!def->properties[i].size || !UA_NodeId_isNull(ids[i]))
            continue;
        retval = addArgumentProperty(server, owner, nodeId, argumentNames[i],
                                     &def->properties[i], &added[i]);
        if(retval != UA_STATUSCODE_GOOD)
            goto cleanup;
    }

    retval = setMethodNode_callbackEx(server, nodeId, def->callback, def->lock);
    if(retval != UA_STATUSCODE_GOOD)
        goto cleanup;
    retval = addNode_finish(server, &nodeId);
    if(retval != UA_STATUSCODE_GOOD)
        goto cleanup;
    recordModelChangeEvent(server, &nodeId, UA_MODELCHANGESTRUCTUREVERBMASK_NODEADDED);
    for(size_t i = 0; i < 2; i++) {
        if(def->properties[i].outId)
            UA_NodeId_copy(ids[i], def->properties[i].outId);
    }

 cleanup:
    for(size_t i = 0; i < 2; i++) {
        if(retval != UA_STATUSCODE_GOOD && !UA_NodeId_isNull(&added[i]))
            rollbackNode(server, added[i]);
        UA_NodeId_clear(&added[i]);
    }
    UA_BrowseResult_clear(&br);
    return retval;
}

UA_StatusCode
UA_Server_addMethodNode_finish(UA_Server *server, const UA_NodeId nodeId,
                               UA_MethodCallback method,
                               size_t inputArgumentsSize,
                               const UA_Argument* inputArguments,
                               size_t outputArgumentsSize,
                               const UA_Argument* outputArguments) {
    lockServer(server);
    beginModelChange(server);
    const MethodDefinition def = {method, false, {
        {inputArgumentsSize, inputArguments, UA_NODEID_NULL, NULL},
        {outputArgumentsSize, outputArguments, UA_NODEID_NULL, NULL}
    }};
    UA_StatusCode res = addMethodNodeEx_finish(server, nodeId, &def);
    endModelChange(server);
    unlockServer(server);
    return res;
}

UA_StatusCode
addMethodNode(UA_Server *server, UA_Boolean lock,
              const UA_NodeId requestedNewNodeId,
              const UA_NodeId parentNodeId, const UA_NodeId referenceTypeId,
              const UA_QualifiedName browseName,
              const UA_MethodAttributes *attr, UA_MethodCallback method,
              size_t inputArgumentsSize, const UA_Argument *inputArguments,
              const UA_NodeId inputArgumentsRequestedNewNodeId,
              UA_NodeId *inputArgumentsOutNewNodeId,
              size_t outputArgumentsSize, const UA_Argument *outputArguments,
              const UA_NodeId outputArgumentsRequestedNewNodeId,
              UA_NodeId *outputArgumentsOutNewNodeId,
              void *nodeContext, UA_NodeId *outNewNodeId) {
    UA_NodeId newId = UA_NODEID_NULL;
    beginModelChange(server);
    UA_StatusCode retval = addNode_begin(server, UA_NODECLASS_METHOD, requestedNewNodeId,
                                         parentNodeId, referenceTypeId, browseName,
                                         UA_NODEID_NULL, attr, &UA_TYPES[UA_TYPES_METHODATTRIBUTES],
                                         nodeContext, &newId);
    if(retval == UA_STATUSCODE_GOOD) {
        const MethodDefinition def = {method, lock, {
            {inputArgumentsSize, inputArguments,
             inputArgumentsRequestedNewNodeId, inputArgumentsOutNewNodeId},
            {outputArgumentsSize, outputArguments,
             outputArgumentsRequestedNewNodeId, outputArgumentsOutNewNodeId}
        }};
        retval = addMethodNodeEx_finish(server, newId, &def);
        if(retval != UA_STATUSCODE_GOOD)
            rollbackNode(server, newId);
    }
    if(retval == UA_STATUSCODE_GOOD && outNewNodeId)
        *outNewNodeId = newId;
    else
        UA_NodeId_clear(&newId);
    endModelChange(server);
    return retval;
}

UA_StatusCode
UA_Server_addMethodNodeEx(UA_Server *server, const UA_NodeId requestedNewNodeId,
                          const UA_NodeId parentNodeId,
                          const UA_NodeId referenceTypeId,
                          const UA_QualifiedName browseName,
                          const UA_MethodAttributes attr, UA_MethodCallback method,
                          size_t inputArgumentsSize, const UA_Argument *inputArguments,
                          const UA_NodeId inputArgumentsRequestedNewNodeId,
                          UA_NodeId *inputArgumentsOutNewNodeId,
                          size_t outputArgumentsSize, const UA_Argument *outputArguments,
                          const UA_NodeId outputArgumentsRequestedNewNodeId,
                          UA_NodeId *outputArgumentsOutNewNodeId,
                          void *nodeContext, UA_NodeId *outNewNodeId) {
    lockServer(server);
    UA_StatusCode res = addMethodNode(server, false, requestedNewNodeId,
                                      parentNodeId, referenceTypeId,
                                      browseName, &attr, method,
                                      inputArgumentsSize, inputArguments,
                                      inputArgumentsRequestedNewNodeId,
                                      inputArgumentsOutNewNodeId,
                                      outputArgumentsSize,
                                      outputArguments,
                                      outputArgumentsRequestedNewNodeId,
                                      outputArgumentsOutNewNodeId,
                                      nodeContext, outNewNodeId);
    unlockServer(server);
    return res;
}

UA_StatusCode
UA_Server_addMethodNode(UA_Server *server, const UA_NodeId requestedNewNodeId,
                        const UA_NodeId parentNodeId, const UA_NodeId referenceTypeId,
                        const UA_QualifiedName browseName, const UA_MethodAttributes attr,
                        UA_MethodCallback method,
                        size_t inputArgumentsSize, const UA_Argument *inputArguments,
                        size_t outputArgumentsSize, const UA_Argument *outputArguments,
                        void *nodeContext, UA_NodeId *outNewNodeId) {
    return UA_Server_addMethodNodeEx(server, requestedNewNodeId, parentNodeId,
                                     referenceTypeId, browseName, attr, method,
                                     inputArgumentsSize, inputArguments,
                                     UA_NODEID_NULL, NULL,
                                     outputArgumentsSize, outputArguments,
                                     UA_NODEID_NULL, NULL,
                                     nodeContext, outNewNodeId);
}

UA_StatusCode
setMethodNode_callbackEx(UA_Server *server, const UA_NodeId methodNodeId,
                         UA_MethodCallback methodCallback, UA_Boolean lock) {
    UA_Node *node;
    UA_StatusCode res = getNodeForCallbackEdit(server, &methodNodeId, UA_NODECLASS_METHOD,
                                              UA_NODELOCK_CALLBACKS, lock, &node);
    if(res == UA_STATUSCODE_GOOD) {
        node->methodNode.method = methodCallback;
        UA_NODESTORE_RELEASE(server, node);
    }
    return res;
}

UA_StatusCode
UA_Server_setMethodNodeCallback(UA_Server *server,
                                const UA_NodeId methodNodeId,
                                UA_MethodCallback methodCallback) {
    lockServer(server);
    UA_StatusCode retVal = setMethodNode_callbackEx(server, methodNodeId, methodCallback, false);
    unlockServer(server);
    return retVal;
}

UA_StatusCode
UA_Server_getMethodNodeCallback(UA_Server *server,
                                const UA_NodeId methodNodeId,
                                UA_MethodCallback *outMethodCallback) {
    lockServer(server);
    const UA_Node *node =
        UA_NODESTORE_GET_SELECTIVE(server, &methodNodeId, UA_NODEATTRIBUTESMASK_NODECLASS,
                                   UA_REFERENCETYPESET_NONE, UA_BROWSEDIRECTION_INVALID);
    if(!node) {
        unlockServer(server);
        return UA_STATUSCODE_BADNODEIDUNKNOWN;
    }

    if(node->head.nodeClass != UA_NODECLASS_METHOD) {
        UA_NODESTORE_RELEASE(server, node);
        unlockServer(server);
        return UA_STATUSCODE_BADNODECLASSINVALID;
    }

    *outMethodCallback = node->methodNode.method;
    UA_NODESTORE_RELEASE(server, node);
    unlockServer(server);
    return UA_STATUSCODE_GOOD;
}

/******************/
/* Method Service */
/******************/

struct GetArgumentsNodeContext {
    UA_Server *server;
    UA_String withBrowseName;
};

static UA_StatusCode
getArgumentsValue(const UA_VariableNode *argRequirements,
                  const UA_Variant **argVal, size_t *argsSize) {
    if(argRequirements->valueSourceType != UA_VALUESOURCETYPE_INTERNAL)
        return UA_STATUSCODE_BADINTERNALERROR;
    if(!argRequirements->valueSource.internal.value.hasValue)
        return UA_STATUSCODE_BADINTERNALERROR;

    const UA_Variant *value =
        &argRequirements->valueSource.internal.value.value;
    if(value->type != &UA_TYPES[UA_TYPES_ARGUMENT])
        return UA_STATUSCODE_BADINTERNALERROR;

    if(argVal)
        *argVal = value;
    *argsSize = value->arrayLength;
    if(UA_Variant_isScalar(value))
        *argsSize = 1;
    if(*argsSize > UA_MAX_METHOD_ARGUMENTS)
        return UA_STATUSCODE_BADTOOMANYARGUMENTS;
    return UA_STATUSCODE_GOOD;
}

static void *
getArgumentsNodeCallback(void *context, UA_ReferenceTarget *t) {
    struct GetArgumentsNodeContext *ctx = (struct GetArgumentsNodeContext*)context;
    if(!UA_NodePointer_isLocal(t->targetId))
        return NULL;
    const UA_Node *refTarget =
        UA_NODESTORE_GETFROMREF_SELECTIVE(ctx->server, t->targetId,
                                          UA_NODEATTRIBUTESMASK_NODECLASS |
                                          UA_NODEATTRIBUTESMASK_BROWSENAME |
                                          UA_NODEATTRIBUTESMASK_VALUE,
                                          UA_REFERENCETYPESET_NONE,
                                          UA_BROWSEDIRECTION_INVALID);
    if(!refTarget)
        return NULL;
    if(refTarget->head.nodeClass == UA_NODECLASS_VARIABLE &&
       refTarget->head.browseName.namespaceIndex == 0 &&
       UA_String_equal(&ctx->withBrowseName, &refTarget->head.browseName.name)) {
        return (void*)(uintptr_t)&refTarget->variableNode;
    }
    UA_NODESTORE_RELEASE(ctx->server, refTarget);
    return NULL;
}

static const UA_VariableNode *
getArgumentsVariableNode(UA_Server *server, const UA_NodeHead *head,
                         UA_String withBrowseName) {
    for(size_t i = 0; i < head->referencesSize; ++i) {
        UA_NodeReferenceKind *rk = &head->references[i];
        if(rk->isInverse)
            continue;
        if(rk->referenceTypeIndex != UA_REFERENCETYPEINDEX_HASPROPERTY)
            continue;
        struct GetArgumentsNodeContext ctx;
        ctx.server = server;
        ctx.withBrowseName = withBrowseName;
        return (const UA_VariableNode*)
            UA_NodeReferenceKind_iterate(rk, getArgumentsNodeCallback, &ctx);
    }
    return NULL;
}

static void *
matchOptionalInputName(void *context, UA_ReferenceTarget *t) {
    struct GetArgumentsNodeContext *ctx = (struct GetArgumentsNodeContext*)context;
    if(!UA_NodePointer_isLocal(t->targetId))
        return NULL;
    const UA_Node *description =
        UA_NODESTORE_GETFROMREF_SELECTIVE(ctx->server, t->targetId,
                                          UA_NODEATTRIBUTESMASK_NODECLASS |
                                          UA_NODEATTRIBUTESMASK_BROWSENAME,
                                          UA_REFERENCETYPESET_NONE,
                                          UA_BROWSEDIRECTION_INVALID);
    if(!description)
        return NULL;
    /* Argument names have no namespace. */
    UA_Boolean matches = description->head.nodeClass == UA_NODECLASS_VARIABLE &&
        UA_String_equal(&ctx->withBrowseName, &description->head.browseName.name);
    UA_NODESTORE_RELEASE(ctx->server, description);
    return matches ? t : NULL;
}

static UA_Boolean
isOptionalInput(UA_Server *server, const UA_NodeHead *method,
                const UA_ReferenceTypeSet *optionalRefs, UA_String name) {
    struct GetArgumentsNodeContext ctx = {server, name};
    for(size_t i = 0; i < method->referencesSize; ++i) {
        UA_NodeReferenceKind *rk = &method->references[i];
        if(rk->isInverse ||
           !UA_ReferenceTypeSet_contains(optionalRefs, rk->referenceTypeIndex))
            continue;
        if(UA_NodeReferenceKind_iterate(rk, matchOptionalInputName, &ctx))
            return true;
    }
    return false;
}

/* inputArgumentResults has the length request->inputArgumentsSize */
static UA_StatusCode
checkAdjustArguments(UA_Server *server, const UA_NodeHead *method,
                     const UA_VariableNode *argRequirements, size_t argsSize,
                     UA_Variant *args, UA_StatusCode *inputArgumentResults) {
    /* Verify that we have a Variant containing UA_Argument (scalar or array) in
     * the "InputArguments" node */
    const UA_Variant *argVal;
    size_t argReqsSize;
    UA_StatusCode retval =
        getArgumentsValue(argRequirements, &argVal, &argReqsSize);
    if(retval != UA_STATUSCODE_GOOD)
        return retval;

    if(argReqsSize < argsSize)
        return UA_STATUSCODE_BADTOOMANYARGUMENTS;

    UA_Argument *argReqs = (UA_Argument*)argVal->data;
    if(argsSize < argReqsSize) {
        /* Only trailing inputs described as optional may be omitted. */
        const UA_NodeId optional =
            UA_NODEID_NUMERIC(0, UA_NS0ID_HASOPTIONALINPUTARGUMENTDESCRIPTION);
        UA_ReferenceTypeSet refs;
        if(referenceTypeIndices(server, &optional, &refs, true) != UA_STATUSCODE_GOOD)
            return UA_STATUSCODE_BADARGUMENTSMISSING;
        for(size_t i = argsSize; i < argReqsSize; i++) {
            if(!isOptionalInput(server, method, &refs, argReqs[i].name))
                return UA_STATUSCODE_BADARGUMENTSMISSING;
        }
    }

    /* Type-check the supplied arguments against the definition */
    for(size_t i = 0; i < argsSize; ++i) {
        const UA_Argument *req = &argReqs[i];
        const UA_DataType *type = UA_Server_findDataType(server, &req->dataType);
        if(!typeCheckValue(server, req, type, &args[i], &args[i], NULL)) {
            inputArgumentResults[i] = UA_STATUSCODE_BADTYPEMISMATCH;
            retval = UA_STATUSCODE_BADINVALIDARGUMENT;
        }
    }
    return retval;
}

static UA_StatusCode
checkMethodInTypeHierarchy(UA_Server *server,
                           const UA_NodeId *contextId, const UA_NodeId *methodId,
                           const UA_QualifiedName *methodBrowseName) {
    /* Get the type hierarchy "upwards" from the context */
    UA_NodeId *typeHierarchy;
    size_t typeHierarchySize;
    UA_StatusCode res =
        getTypeAndInterfaceHierarchy(server, contextId, false,
                                     &typeHierarchy, &typeHierarchySize);
    if(res != UA_STATUSCODE_GOOD)
        return res;

    /* Check if the method is in the type hierarchy */
    for(size_t i = 0; i < typeHierarchySize; i++) {
        UA_NodeId contained;
        res = findChildByBrowsename(server, typeHierarchy[i],
                                    UA_NODECLASS_METHOD,
                                    UA_REFERENCETYPEINDEX_HASCOMPONENT,
                                    UA_NS0ID(HASCOMPONENT),
                                    methodBrowseName, &contained);
        if(res == UA_STATUSCODE_BADNOTFOUND)
            continue;
        if(res != UA_STATUSCODE_GOOD)
            break;
        UA_Boolean found = UA_NodeId_equal(&contained, methodId);
        UA_NodeId_clear(&contained);
        res = (found) ? UA_STATUSCODE_GOOD : UA_STATUSCODE_BADNOTFOUND;
        if(found)
            break;
    }

    /* Clean up and return */
    UA_Array_delete(typeHierarchy, typeHierarchySize, &UA_TYPES[UA_TYPES_NODEID]);
    return res;
}

static UA_StatusCode
callWithResolvedMethodAndObject(UA_Server *server,
                                const UA_CallMethodRequest *request,
                                UA_CallMethodResult *result,
                                const UA_MethodNode *resolvedMethod,
                                const UA_Node *callContext) {
    /* Is there a method to execute? */
    if(!resolvedMethod->method)
        return UA_STATUSCODE_BADINTERNALERROR;

    /* Verify access rights */
    UA_Boolean executable = resolvedMethod->executable;
    if(!executable)
        return UA_STATUSCODE_BADNOTEXECUTABLE;

    UA_Session *session = currentSession(server);
    if(session != &server->adminSession) {
        UA_SESSION_CALLBACK(server,
            executable = server->config.accessControl.
                getUserExecutableOnObject(server, &server->config.accessControl,
                                          &session->sessionId, session->context,
                                          &resolvedMethod->head.nodeId,
                                          resolvedMethod->head.context,
                                          &request->objectId,
                                          callContext->head.context));
    }
    if(!executable)
        return UA_STATUSCODE_BADUSERACCESSDENIED;

    /* The input arguments are const and not changed. We move the input
     * arguments to a secondary array that is mutable. This is used for small
     * adjustments on the type level during the type checking. But it has to be
     * ensured that the original array can still by _clear'ed after the methods
     * call. */
    if(request->inputArgumentsSize > UA_MAX_METHOD_ARGUMENTS)
        return UA_STATUSCODE_BADTOOMANYARGUMENTS;

    UA_Variant mutableInputArgs[UA_MAX_METHOD_ARGUMENTS];
    if(request->inputArgumentsSize > 0)
        memcpy(mutableInputArgs, request->inputArguments,
               sizeof(UA_Variant) * request->inputArgumentsSize);

    /* Allocate the inputArgumentResults array */
    result->inputArgumentResults = (UA_StatusCode*)
        UA_Array_new(request->inputArgumentsSize, &UA_TYPES[UA_TYPES_STATUSCODE]);
    if(!result->inputArgumentResults)
        return UA_STATUSCODE_BADOUTOFMEMORY;
    result->inputArgumentResultsSize = request->inputArgumentsSize;

    /* Type-check the input arguments */
    UA_StatusCode res = UA_STATUSCODE_GOOD;
    const UA_VariableNode *inputArguments =
        getArgumentsVariableNode(server, &resolvedMethod->head,
                                 UA_STRING("InputArguments"));
    if(inputArguments) {
        res = checkAdjustArguments(server, &resolvedMethod->head, inputArguments,
                                   request->inputArgumentsSize,
                                   mutableInputArgs, result->inputArgumentResults);
        UA_NODESTORE_RELEASE(server, (const UA_Node*)inputArguments);
    } else if(request->inputArgumentsSize > 0) {
        res = UA_STATUSCODE_BADTOOMANYARGUMENTS;
    }

    /* Return inputArgumentResults only for BADINVALIDARGUMENT */
    if(res != UA_STATUSCODE_BADINVALIDARGUMENT) {
        UA_Array_delete(result->inputArgumentResults,
                        result->inputArgumentResultsSize,
                        &UA_TYPES[UA_TYPES_STATUSCODE]);
        result->inputArgumentResults = NULL;
        result->inputArgumentResultsSize = 0;
    }

    /* Error during type-checking? */
    if(res != UA_STATUSCODE_GOOD)
        return res;

    /* Get the output arguments node */
    const UA_VariableNode *outputArguments =
        getArgumentsVariableNode(server, &resolvedMethod->head,
                                 UA_STRING("OutputArguments"));

    /* Allocate the output arguments array. Always allocate memory, hence the
     * +1, even if the length is zero. Because we need a unique outputArguments
     * pointer as the key for async operations. The memory gets deleted in
     * UA_Array_delete even if the outputArgumentsSize is zero. */
    size_t outputArgsSize = 0;
    if(outputArguments) {
        res = getArgumentsValue(outputArguments, NULL, &outputArgsSize);
        UA_NODESTORE_RELEASE(server, (const UA_Node*)outputArguments);
        if(res != UA_STATUSCODE_GOOD)
            return res;
    }
    result->outputArguments = (UA_Variant*)
        UA_Array_new(outputArgsSize+1, &UA_TYPES[UA_TYPES_VARIANT]);
    if(!result->outputArguments)
        return UA_STATUSCODE_BADOUTOFMEMORY;
    result->outputArgumentsSize = outputArgsSize;

    /* Invoke the method with the server mutex held. Async callbacks schedule
     * work and return without waiting for it. */
    UA_SESSION_CALLBACK(server,
        res = resolvedMethod->method(server, &session->sessionId, session->context,
                                     &resolvedMethod->head.nodeId,
                                     resolvedMethod->head.context,
                                     &callContext->head.nodeId, callContext->head.context,
                                     request->inputArgumentsSize, mutableInputArgs,
                                     result->outputArgumentsSize, result->outputArguments));

    /* TODO: Verify Output matches the argument definition */

#ifdef UA_ENABLE_AUDITING
    /* Async output remains application-owned; only audit synchronous calls. */
    if(res != UA_STATUSCODE_GOODCOMPLETESASYNCHRONOUSLY &&
       server->config.auditingEnabled && server->config.auditMethodUpdateEnabled) {
        auditMethodUpdateEvent(server, session->channel, session, (res == UA_STATUSCODE_GOOD),
                               &callContext->head.nodeId, &resolvedMethod->head.nodeId,
                               res, request->inputArgumentsSize, mutableInputArgs,
                               result->outputArgumentsSize, result->outputArguments);
    }
#endif

    return res;
}

static UA_StatusCode
callWithMethodAndObject(UA_Server *server,
                        const UA_CallMethodRequest *request,
                        UA_CallMethodResult *result,
                        const UA_Node *callMethod,
                        const UA_Node *callObject) {
    UA_LOCK_ASSERT(&server->serviceMutex);

    /* Verify the context object's NodeClass */
    if(callObject->head.nodeClass != UA_NODECLASS_OBJECT &&
       callObject->head.nodeClass != UA_NODECLASS_OBJECTTYPE)
        return UA_STATUSCODE_BADNODECLASSINVALID;

    /* Verify the method's NodeClass */
    if(callMethod->head.nodeClass != UA_NODECLASS_METHOD)
        return UA_STATUSCODE_BADNODECLASSINVALID;

    /* For object types the given method must be directly referenced!
     * OPC UA 1.05.06 will state in Part 4 - Call Service Parameters
     * the following for parameter "objectId":
     * "In case of an ObjectType the ObjectType shall be the source of a
     *  HasComponent Reference (or subtype of HasComponent Reference) to the
     *  Method specified in methodId" */

    /* Find the matching Method of the same BrowseName referenced directly by
     * the calling object */
    UA_NodeId resolvedMethodId;
    UA_StatusCode res =
        findChildByBrowsename(server, callObject->head.nodeId,
                              UA_NODECLASS_METHOD, UA_REFERENCETYPEINDEX_HASCOMPONENT,
                              UA_NS0ID(HASCOMPONENT), &callMethod->head.browseName,
                              &resolvedMethodId);
    if(res != UA_STATUSCODE_GOOD)
        return (res == UA_STATUSCODE_BADNOTFOUND) ?
            UA_STATUSCODE_BADMETHODINVALID : res;

    /* The resolved methodId is different */
    const UA_MethodNode *resolvedMethod = (const UA_MethodNode*)callMethod;
    if(!UA_NodeId_equal(&resolvedMethodId, &callMethod->head.nodeId)) {
        /* Check whether the original MethodId comes from an ObjectType that is
         * upwards in the type hierarchy. Downwards in the type hierarchy (or
         * even completely unrelated) is not allowed. */
        res = checkMethodInTypeHierarchy(server, &callObject->head.nodeId,
                                         &callMethod->head.nodeId,
                                         &callMethod->head.browseName);
        if(res != UA_STATUSCODE_GOOD) {
            if(res == UA_STATUSCODE_BADNOTFOUND)
                res = UA_STATUSCODE_BADMETHODINVALID;
            goto errout;
        }

        /* Get the resolved method node */
        resolvedMethod = (const UA_MethodNode*)
            UA_NODESTORE_GET_SELECTIVE(server, &resolvedMethodId,
                                       UA_NODEATTRIBUTESMASK_NODECLASS |
                                       UA_NODEATTRIBUTESMASK_EXECUTABLE,
                                       UA_REFERENCETYPESET_ALL,
                                       UA_BROWSEDIRECTION_FORWARD);
        if(!resolvedMethod) {
            res = UA_STATUSCODE_BADINTERNALERROR;
            goto errout;
        }
        if(resolvedMethod->head.nodeClass != UA_NODECLASS_METHOD) {
            res = UA_STATUSCODE_BADNODECLASSINVALID;
            goto errout;
        }
    }

    /* Run the main call logic */
    res = callWithResolvedMethodAndObject(server, request, result,
                                          resolvedMethod, callObject);

 errout:
    /* Release the resolved method node if it is different */
    if(resolvedMethod && (const UA_Node*)resolvedMethod != callMethod)
        UA_NODESTORE_RELEASE(server, (const UA_Node*)resolvedMethod);
    UA_NodeId_clear(&resolvedMethodId);
    return res;
}

UA_Boolean
Operation_CallMethod(UA_Server *server, const UA_CallMethodRequest *request,
                     UA_CallMethodResult *result) {
    UA_LOCK_ASSERT(&server->serviceMutex);

    if(currentSession(server) == &server->nullSession) {
        result->statusCode = UA_STATUSCODE_BADUSERACCESSDENIED;
        return true;
    }

    /* A directly referenced method is executed using this node. */
    const UA_Node *method =
        UA_NODESTORE_GET_SELECTIVE(server, &request->methodId,
                                   UA_NODEATTRIBUTESMASK_NODECLASS |
                                   UA_NODEATTRIBUTESMASK_BROWSENAME |
                                   UA_NODEATTRIBUTESMASK_EXECUTABLE,
                                   UA_REFERENCETYPESET_ALL,
                                   UA_BROWSEDIRECTION_FORWARD);
    if(!method) {
        result->statusCode = UA_STATUSCODE_BADMETHODINVALID;
        return true;
    }

    /* Get the object node. We only need the NodeClass attribute. But take all
     * references for now.
     *
     * TODO: Which references do we need actually? */
    const UA_Node *object =
        UA_NODESTORE_GET_SELECTIVE(server, &request->objectId,
                                   UA_NODEATTRIBUTESMASK_NODECLASS,
                                   UA_REFERENCETYPESET_ALL,
                                   UA_BROWSEDIRECTION_BOTH);
    if(!object) {
        result->statusCode = UA_STATUSCODE_BADNODEIDUNKNOWN;
        UA_NODESTORE_RELEASE(server, method);
        return true;
    }

    /* Continue with method and object (which can be an ObjectType) as
     * context */
    result->statusCode =
        callWithMethodAndObject(server, request, result, method, object);
    clearCallOutputIfBad(result);

    /* Release the method and object node */
    UA_NODESTORE_RELEASE(server, method);
    UA_NODESTORE_RELEASE(server, object);

    return (result->statusCode != UA_STATUSCODE_GOODCOMPLETESASYNCHRONOUSLY);
}

UA_CallMethodResult
UA_Server_call(UA_Server *server, const UA_CallMethodRequest *request) {
    UA_CallMethodResult result;
    UA_CallMethodResult_init(&result);
    lockServer(server);
    callNoAsync(server, request, &result);
    unlockServer(server);
    return result;
}
