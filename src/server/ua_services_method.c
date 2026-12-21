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

/********************/
/* Method Signatures */
/********************/

static const UA_QualifiedName argumentNames[] = {
    {0, UA_STRING_STATIC("InputArguments")},
    {0, UA_STRING_STATIC("OutputArguments")}
};

/* Index into the input/output pair, or 2 for an unrelated property. */
static size_t
argumentIndex(const UA_QualifiedName *name) {
    for(size_t i = 0; i < 2; i++) {
        if(UA_QualifiedName_equal(name, &argumentNames[i]))
            return i;
    }
    return 2;
}

/* Finish discovers properties under the caller's browse rights. Call reads
 * the signature as internal metadata after checking execution rights. */
struct ArgumentProperties {
    UA_Server *server;
    UA_Boolean forFinish;
    const UA_Node *method;
    const UA_Node *nodes[2];
};

static void *
collectArgumentProperty(void *context, UA_ReferenceTarget *target) {
    struct ArgumentProperties *ctx = (struct ArgumentProperties*)context;
    if(!UA_NodePointer_isLocal(target->targetId))
        return NULL;
    UA_UInt32 attrs = UA_NODEATTRIBUTESMASK_NODEID | UA_NODEATTRIBUTESMASK_NODECLASS |
        UA_NODEATTRIBUTESMASK_BROWSENAME;
    if(!ctx->forFinish)
        attrs |= UA_NODEATTRIBUTESMASK_VALUE;
    const UA_Node *node = UA_NODESTORE_GETFROMREF_SELECTIVE(ctx->server, target->targetId,
        attrs, UA_REFERENCETYPESET_NONE, UA_BROWSEDIRECTION_INVALID);
    if(!node)
        return NULL;
    if(node->head.nodeClass == UA_NODECLASS_VARIABLE) {
        size_t i = argumentIndex(&node->head.browseName);
        /* Finish scans all references, taking the last match as before.
         * Call can stop at the first complete pair. */
        if(i < 2 && (ctx->forFinish || !ctx->nodes[i])) {
            if(ctx->nodes[i])
                UA_NODESTORE_RELEASE(ctx->server, ctx->nodes[i]);
            ctx->nodes[i] = node;
            return !ctx->forFinish && ctx->nodes[0] && ctx->nodes[1] ? ctx : NULL;
        }
    }
    UA_NODESTORE_RELEASE(ctx->server, node);
    return NULL;
}

static UA_StatusCode
findArgumentProperties(struct ArgumentProperties *ctx, const UA_NodeId *methodId) {
    UA_ReferenceTypeSet refs = UA_REFTYPESET(UA_REFERENCETYPEINDEX_HASPROPERTY);
    /* Call also needs optional input descriptions and their subtypes. */
    ctx->method = UA_NODESTORE_GET_SELECTIVE(ctx->server, methodId,
        UA_NODEATTRIBUTESMASK_NODEID | UA_NODEATTRIBUTESMASK_NODECLASS,
        ctx->forFinish ? refs : UA_REFERENCETYPESET_ALL, UA_BROWSEDIRECTION_FORWARD);
    if(!ctx->method)
        return ctx->forFinish ? UA_STATUSCODE_BADNODEIDUNKNOWN : UA_STATUSCODE_BADMETHODINVALID;
    if(ctx->forFinish && !canBrowseNode(ctx->server, ctx->method))
        return UA_STATUSCODE_BADUSERACCESSDENIED;
    if(ctx->method->head.nodeClass != UA_NODECLASS_METHOD)
        return UA_STATUSCODE_BADNODECLASSINVALID;
    return iterateReferences(ctx->server, &ctx->method->head, &refs, UA_BROWSEDIRECTION_FORWARD,
                             NULL, collectArgumentProperty, ctx);
}

static void
releaseArgumentProperties(struct ArgumentProperties *ctx) {
    for(size_t i = 0; i < 2; i++) {
        if(ctx->nodes[i])
            UA_NODESTORE_RELEASE(ctx->server, ctx->nodes[i]);
    }
    if(ctx->method)
        UA_NODESTORE_RELEASE(ctx->server, ctx->method);
}

/* A validated scalar or array, borrowed until the property is rebound
 * at finish or the temporary read result is cleared after validation. */
typedef struct {
    UA_Argument *args;
    size_t size;
} ArgumentList;

static UA_StatusCode
getArgumentList(const UA_DataValue *dv, UA_StatusCode malformed, ArgumentList *list) {
    if(dv->hasStatus && UA_StatusCode_isBad(dv->status))
        return dv->status;
    const UA_Variant *v = &dv->value;
    if(!dv->hasValue || v->type != &UA_TYPES[UA_TYPES_ARGUMENT] ||
       (v->arrayLength && (!v->data || v->data == UA_EMPTY_ARRAY_SENTINEL)))
        return malformed;
    list->args = (UA_Argument*)v->data;
    list->size = UA_Variant_isScalar(v) ? 1 : v->arrayLength;
    return list->size > UA_MAX_METHOD_ARGUMENTS ?
        UA_STATUSCODE_BADTOOMANYARGUMENTS : UA_STATUSCODE_GOOD;
}

struct OptionalInputs {
    UA_Server *server;
    ArgumentList input;
    UA_Boolean optional[UA_MAX_METHOD_ARGUMENTS];
};

/* Argument names have no namespace. Read each description only once. */
static void *
markOptionalInputs(void *context, UA_ReferenceTarget *target) {
    struct OptionalInputs *ctx = (struct OptionalInputs*)context;
    if(!UA_NodePointer_isLocal(target->targetId))
        return NULL;
    const UA_Node *node = UA_NODESTORE_GETFROMREF_SELECTIVE(
        ctx->server, target->targetId,
        UA_NODEATTRIBUTESMASK_NODECLASS | UA_NODEATTRIBUTESMASK_BROWSENAME,
        UA_REFERENCETYPESET_NONE, UA_BROWSEDIRECTION_INVALID);
    if(!node)
        return NULL;
    if(node->head.nodeClass == UA_NODECLASS_VARIABLE) {
        for(size_t i = 0; i < ctx->input.size; ++i) {
            if(UA_String_equal(&ctx->input.args[i].name, &node->head.browseName.name))
                ctx->optional[i] = true;
        }
    }
    UA_NODESTORE_RELEASE(ctx->server, node);
    return NULL;
}

/* Finish passes zero supplied inputs and builds a persistent type cache.
 * The fallback passes a zeroed array so validation resolves only supplied inputs. */
static UA_StatusCode
resolveInputs(UA_Server *server, const UA_NodeHead *head, ArgumentList input,
              size_t supplied, const UA_DataType **types, UA_MethodNode *signature) {
    /* Only trailing optional arguments can be omitted. Reduced namespace
     * zero may lack the optional description reference type. */
    size_t required = input.size;
    const UA_NodeId optional = UA_NS0ID(HASOPTIONALINPUTARGUMENTDESCRIPTION);
    UA_ReferenceTypeSet refs;
    if(supplied < required &&
       referenceTypeIndices(server, &optional, &refs, true) == UA_STATUSCODE_GOOD) {
        struct OptionalInputs ctx = {server, input, {false}};
        UA_StatusCode res = iterateReferences(server, head, &refs, UA_BROWSEDIRECTION_FORWARD,
                                              NULL, markOptionalInputs, &ctx);
        if(res != UA_STATUSCODE_GOOD)
            return res;
        while(required && ctx.optional[required - 1])
            --required;
    }

    if(input.size && !types) {
        types = (const UA_DataType**)UA_malloc(input.size * sizeof(UA_DataType*));
        if(!types)
            return UA_STATUSCODE_BADOUTOFMEMORY;
        for(size_t i = 0; i < input.size; i++)
            types[i] = UA_Server_findDataType(server, &input.args[i].dataType);
    }

    /* A null inputArguments pointer selects property lookup on Call. */
    signature->inputArguments = input.size ? input.args : (UA_Argument*)UA_EMPTY_ARRAY_SENTINEL;
    signature->inputArgumentsSize = input.size;
    signature->requiredInputArgumentsSize = required;
    signature->inputArgumentTypes = types;
    return UA_STATUSCODE_GOOD;
}

/* Argument properties expose the MethodNode's signature. They do not own a
 * second copy of the arguments. This read path is cold compared with Call. */
struct ArgumentParent {
    UA_Server *server;
    const UA_Node *method;
};

static void *
getArgumentParent(void *context, UA_ReferenceTarget *target) {
    struct ArgumentParent *ctx = (struct ArgumentParent*)context;
    UA_Server *server = ctx->server;
    if(!UA_NodePointer_isLocal(target->targetId))
        return NULL;
    const UA_Node *node = UA_NODESTORE_GETFROMREF_SELECTIVE(server, target->targetId,
        UA_NODEATTRIBUTESMASK_NODECLASS, UA_REFERENCETYPESET_NONE,
        UA_BROWSEDIRECTION_INVALID);
    if(node && node->head.nodeClass == UA_NODECLASS_METHOD) {
        ctx->method = node;
        return ctx;
    }
    if(node)
        UA_NODESTORE_RELEASE(server, node);
    return NULL;
}

static UA_StatusCode
readMethodArguments(UA_Server *server, const UA_NodeId *sessionId,
                    void *sessionContext, const UA_NodeId *nodeId,
                    void *nodeContext, UA_Boolean includeSourceTimeStamp,
                    const UA_NumericRange *range, UA_DataValue *value) {
    (void)sessionId; (void)sessionContext; (void)nodeContext;
    (void)includeSourceTimeStamp;
    UA_ReferenceTypeSet refs = UA_REFTYPESET(UA_REFERENCETYPEINDEX_HASPROPERTY);
    const UA_Node *property = UA_NODESTORE_GET_SELECTIVE(server, nodeId,
        UA_NODEATTRIBUTESMASK_NODEID | UA_NODEATTRIBUTESMASK_BROWSENAME |
        UA_NODEATTRIBUTESMASK_VALUERANK, refs, UA_BROWSEDIRECTION_INVERSE);
    if(!property)
        return UA_STATUSCODE_BADNODEIDUNKNOWN;
    struct ArgumentParent ctx = {server, NULL};
    UA_StatusCode res = iterateReferences(server, &property->head, &refs,
                                          UA_BROWSEDIRECTION_INVERSE, NULL,
                                          getArgumentParent, &ctx);
    UA_Boolean input =
        UA_String_equal(&property->head.browseName.name, &argumentNames[0].name);
    UA_Boolean scalar = property->variableNode.valueRank == UA_VALUERANK_SCALAR;
    UA_NODESTORE_RELEASE(server, property);
    if(res != UA_STATUSCODE_GOOD)
        return res;
    if(!ctx.method)
        return UA_STATUSCODE_BADINTERNALERROR;
    const UA_MethodNode *mn = &ctx.method->methodNode;
    UA_Argument *args = input ? mn->inputArguments : mn->outputArguments;
    size_t size = input ? mn->inputArgumentsSize : mn->outputArgumentsSize;
    UA_Variant borrowed;
    /* A scalar property contributes one argument, just like a singleton
     * array. Preserve the declared shape when projecting it back. */
    if(scalar && size == 1)
        UA_Variant_setScalar(&borrowed, args, &UA_TYPES[UA_TYPES_ARGUMENT]);
    else
        UA_Variant_setArray(&borrowed, size ? args : UA_EMPTY_ARRAY_SENTINEL,
                            size, &UA_TYPES[UA_TYPES_ARGUMENT]);
    res = range ? UA_Variant_copyRange(&borrowed, &value->value, *range) :
                  UA_Variant_copy(&borrowed, &value->value);
    if(res == UA_STATUSCODE_GOOD)
        value->hasValue = true;
    UA_NODESTORE_RELEASE(server, ctx.method);
    return res;
}

static const UA_CallbackValueSource argumentSource = {readMethodArguments, NULL};

static UA_StatusCode
instantiateMethodChild(UA_Server *server, const UA_NodeId *parent,
                       const UA_ReferenceDescription *child) {
    if(child->nodeClass == UA_NODECLASS_VARIABLE) {
        const UA_NodeId hasProperty = UA_NS0ID(HASPROPERTY);
        if(UA_NodeId_equal(&child->referenceTypeId, &hasProperty)) {
            /* Install the locked read callback even without a ModellingRule. */
            if(argumentIndex(&child->browseName) < 2)
                return instantiateNewChild(server, parent, child, &argumentSource);

            /* Other properties are shared with the Method declaration. */
            return addRef(server, *parent, child->referenceTypeId, child->nodeId.nodeId, true);
        }

        /* Includes HasOptionalInputArgumentDescription and its subtypes. */
        const UA_NodeId description = UA_NS0ID(HASARGUMENTDESCRIPTION);
        if(isNodeInTree_singleRef(server, &child->referenceTypeId, &description,
                                  UA_REFERENCETYPEINDEX_HASSUBTYPE))
            return instantiateNewChild(server, parent, child, NULL);
    }
    return instantiateDeclaredChild(server, parent, child);
}

/* Keep the editable nodes until both properties have passed validation. */
static UA_StatusCode
editArgumentProperty(UA_Server *server, const UA_NodeId *id, UA_Byte owner,
                     UA_Node **property, ArgumentList *list) {
    if(UA_NodeId_isNull(id))
        return UA_STATUSCODE_GOOD;
    UA_StatusCode res = getNodeForCallbackEdit(server, id, UA_NODECLASS_VARIABLE,
                                              UA_NODELOCK_CALLBACKS, false, property);
    if(res != UA_STATUSCODE_GOOD)
        return res;
    UA_VariableNode *vn = &(*property)->variableNode;
    if(vn->head.ownerIndex != owner)
        return UA_STATUSCODE_BADINVALIDSTATE;
    /* Finish takes ownership of the argument array. */
    if(vn->valueSourceType != UA_VALUESOURCETYPE_INTERNAL ||
       vn->valueSource.internal.value.value.storageType != UA_VARIANT_DATA)
        return UA_STATUSCODE_BADNODEATTRIBUTESINVALID;
    return getArgumentList(&vn->valueSource.internal.value,
                           UA_STATUSCODE_BADNODEATTRIBUTESINVALID, list);
}

/* Keep the original value headers and notifications until construction
 * succeeds. Only the argument data moves into the Method. */
typedef struct {
    UA_DataValue value;
    UA_ValueSourceNotifications notifications;
} SavedProperty;

static void
bindArgumentProperty(UA_Node *property, SavedProperty *saved) {
    if(!property)
        return;
    UA_VariableNode *vn = &property->variableNode;
    saved->value = vn->valueSource.internal.value;
    saved->notifications = vn->valueSource.internal.notifications;
    UA_DataValue_init(&vn->valueSource.internal.value);
    installCallbackValueSource(vn, argumentSource);
    property->head.lockMask |= UA_NODELOCK_CALLBACKS;
}

static void
restoreArgumentProperty(UA_Server *server, const UA_NodeId *id, SavedProperty *saved,
                        UA_Argument *args, size_t size) {
    /* The constructor may have removed or replaced the property. */
    UA_Node *node = UA_NodeId_isNull(id) ? NULL : UA_NODESTORE_GET_EDIT(server, id);
    if(node) {
        UA_VariableNode *vn = &node->variableNode;
        if(node->head.nodeClass == UA_NODECLASS_VARIABLE &&
           vn->valueSourceType == UA_VALUESOURCETYPE_CALLBACK &&
           vn->valueSource.callback.read == readMethodArguments) {
            if(size)
                saved->value.value.data = args;
            vn->valueSourceType = UA_VALUESOURCETYPE_INTERNAL;
            vn->valueSource.internal.value = saved->value;
            vn->valueSource.internal.notifications = saved->notifications;
            node->head.lockMask &= (UA_NodeLockMask)~UA_NODELOCK_CALLBACKS;
            UA_DataValue_init(&saved->value);
            args = NULL;
            size = 0;
        }
        UA_NODESTORE_RELEASE(server, node);
    }
    UA_Array_delete(args, size, &UA_TYPES[UA_TYPES_ARGUMENT]);
}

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
checkMethodFinish(UA_Server *server, const UA_Node *node, const MethodDefinition *def) {
    const UA_NodeHead *head = &node->head;
    if(head->nodeClass != UA_NODECLASS_METHOD)
        return UA_STATUSCODE_BADNODECLASSINVALID;
    if(node->methodNode.inputArguments || node->methodNode.outputArguments ||
       (def && nodeHasAnyLock(head, UA_NODELOCK_CALLBACKS)))
        return UA_STATUSCODE_BADNOTWRITABLE;
    if(def && def->lock && head->ownerIndex != server->currentOwner)
        return UA_STATUSCODE_BADINVALIDSTATE;
    return UA_STATUSCODE_GOOD;
}

static void
restoreSignature(UA_Server *server, const UA_NodeId *nodeId, const UA_NodeId ids[2],
                 SavedProperty saved[2], UA_MethodCallback callback, UA_Boolean locked) {
    UA_Node *edit = UA_NODESTORE_GET_EDIT(server, nodeId);
    if(!edit)
        return;
    UA_MethodNode *method = &edit->methodNode;
    if(edit->head.nodeClass == UA_NODECLASS_METHOD && !edit->head.constructed &&
       method->inputArguments) {
        restoreArgumentProperty(server, &ids[0], &saved[0], method->inputArguments,
                                method->inputArgumentsSize);
        restoreArgumentProperty(server, &ids[1], &saved[1], method->outputArguments,
                                method->outputArgumentsSize);
        UA_free(method->inputArgumentTypes);
        method->inputArgumentTypes = NULL;
        method->inputArguments = method->outputArguments = NULL;
        method->inputArgumentsSize = method->outputArgumentsSize = 0;
        method->requiredInputArgumentsSize = 0;
        method->method = callback;
        if(locked)
            edit->head.lockMask &= (UA_NodeLockMask)~UA_NODELOCK_CALLBACKS;
    }
    UA_NODESTORE_RELEASE(server, edit);
}

/* Generic finish has no definition and preserves the installed callback. */
static UA_StatusCode
captureSignature(UA_Server *server, const UA_NodeId *nodeId,
                 const MethodDefinition *def, const UA_NodeId ids[2]) {
    UA_Node *edit = UA_NODESTORE_GET_EDIT(server, nodeId);
    if(!edit)
        return UA_STATUSCODE_BADNODEIDUNKNOWN;
    UA_Node *properties[2] = {NULL, NULL};
    ArgumentList lists[2] = {{0}};
    UA_StatusCode retval = checkMethodFinish(server, edit, def);
    if(retval != UA_STATUSCODE_GOOD)
        goto cleanup;

    for(size_t i = 0; i < 2; i++) {
        retval = editArgumentProperty(server, &ids[i], edit->head.ownerIndex,
                                      &properties[i], &lists[i]);
        if(retval != UA_STATUSCODE_GOOD)
            goto cleanup;
    }

    UA_MethodNode *method = &edit->methodNode;
    UA_Boolean constructed = method->head.constructed;
    retval = resolveInputs(server, &edit->head, lists[0], 0, NULL, method);
    if(retval != UA_STATUSCODE_GOOD)
        goto cleanup;

    /* Both properties are ready. Move the owned arrays and lock their sources. */
    method->outputArguments = lists[1].args;
    method->outputArgumentsSize = lists[1].size;
    SavedProperty saved[2];
    memset(saved, 0, sizeof(saved));
    UA_MethodCallback callback = method->method;
    for(size_t i = 0; i < 2; i++)
        bindArgumentProperty(properties[i], &saved[i]);
    if(def) {
        method->method = def->callback;
        if(def->lock)
            method->head.lockMask |= UA_NODELOCK_CALLBACKS;
    }

 cleanup:
    UA_NODESTORE_RELEASE(server, edit);
    for(size_t i = 0; i < 2; i++) {
        if(properties[i])
            UA_NODESTORE_RELEASE(server, properties[i]);
    }
    if(retval != UA_STATUSCODE_GOOD)
        return retval;

    /* The parent may already have run the Method's constructors. */
    if(!constructed)
        retval = recursiveCallConstructors(server, nodeId, NULL);
    if(retval != UA_STATUSCODE_GOOD)
        restoreSignature(server, nodeId, ids, saved, callback, def && def->lock);
    for(size_t i = 0; i < 2; i++) {
        saved[i].value.value.data = NULL;
        saved[i].value.value.arrayLength = 0;
        UA_DataValue_clear(&saved[i].value);
    }
    return retval;
}

static UA_StatusCode
addMethodNodeEx_finish(UA_Server *server, UA_NodeId nodeId,
                       const MethodDefinition *def) {
    UA_StatusCode retval;
    if(!getServiceSession(server, &retval))
        return retval;

    /* Keep the IDs across constructors, which may edit the Method or its
     * children. Release the read handles before acquiring editable nodes. */
    struct ArgumentProperties props = {server, true, NULL, {NULL, NULL}};
    UA_NodeId ids[2] = {UA_NODEID_NULL, UA_NODEID_NULL};
    UA_Boolean added[2] = {false, false};
    UA_Byte owner = 0;
    retval = findArgumentProperties(&props, &nodeId);
    if(retval == UA_STATUSCODE_GOOD) {
        owner = props.method->head.ownerIndex;
        retval = checkMethodFinish(server, props.method, def);
    }
    for(size_t i = 0; i < 2 && retval == UA_STATUSCODE_GOOD; i++) {
        if(!props.nodes[i])
            continue;
        /* A hidden property must never become a missing argument list. */
        if(!canBrowseNode(server, props.nodes[i])) {
            retval = UA_STATUSCODE_BADUSERACCESSDENIED;
            break;
        }
        retval = UA_NodeId_copy(&props.nodes[i]->head.nodeId, &ids[i]);
    }
    releaseArgumentProperties(&props);
    if(retval != UA_STATUSCODE_GOOD)
        goto cleanup;

    for(size_t i = 0; i < 2; i++) {
        if(!def || !def->properties[i].size || !UA_NodeId_isNull(&ids[i]))
            continue;
        retval = addArgumentProperty(server, owner, nodeId, argumentNames[i],
                                     &def->properties[i], &ids[i]);
        if(retval != UA_STATUSCODE_GOOD)
            goto cleanup;
        added[i] = true;
    }

    retval = captureSignature(server, &nodeId, def, ids);
    /* Generic finish records its own model change. */
    if(retval == UA_STATUSCODE_GOOD && def)
        recordModelChangeEvent(server, &nodeId, UA_MODELCHANGESTRUCTUREVERBMASK_NODEADDED);

 cleanup:
    for(size_t i = 0; i < 2; i++) {
        if(retval != UA_STATUSCODE_GOOD && added[i])
            rollbackNode(server, ids[i]);
        if(retval == UA_STATUSCODE_GOOD && def && def->properties[i].outId)
            *def->properties[i].outId = ids[i];
        else
            UA_NodeId_clear(&ids[i]);
    }
    return retval;
}

static UA_StatusCode
readArgumentProperty(UA_Server *server, const UA_Node *property,
                     UA_DataValue *value, ArgumentList *list) {
    const UA_VariableNode *vn = &property->variableNode;
    if(vn->valueSourceType != UA_VALUESOURCETYPE_INTERNAL)
        return UA_STATUSCODE_BADINTERNALERROR;
    UA_StatusCode res = UA_DataValue_copy(&vn->valueSource.internal.value, value);
    if(res != UA_STATUSCODE_GOOD)
        return res;
    return getArgumentList(value, UA_STATUSCODE_BADINTERNALERROR, list);
}

/* A declaration provided by the nodestore can have a dynamic signature.
 * Snapshot it before instantiating the children. The instance then uses
 * the same locked property callbacks as any other finished Method. */
static UA_StatusCode
copyPropertySignature(UA_Server *server, const UA_NodeId *declarationId,
                      const UA_NodeId *instanceId) {
    struct ArgumentProperties props = {server, false, NULL, {NULL, NULL}};
    UA_DataValue values[2];
    memset(values, 0, sizeof(values));
    ArgumentList lists[2] = {{0}};
    UA_StatusCode res = findArgumentProperties(&props, declarationId);
    for(size_t i = 0; i < 2 && res == UA_STATUSCODE_GOOD; i++) {
        if(props.nodes[i])
            res = readArgumentProperty(server, props.nodes[i], &values[i], &lists[i]);
    }
    if(res != UA_STATUSCODE_GOOD)
        goto cleanup;

    UA_Node *edit = UA_NODESTORE_GET_EDIT(server, instanceId);
    if(!edit) {
        res = UA_STATUSCODE_BADNODEIDUNKNOWN;
        goto cleanup;
    }
    res = checkMethodFinish(server, edit, NULL);
    if(res == UA_STATUSCODE_GOOD)
        res = resolveInputs(server, &props.method->head, lists[0], 0, NULL,
                            &edit->methodNode);
    if(res == UA_STATUSCODE_GOOD) {
        edit->methodNode.outputArguments = lists[1].args;
        edit->methodNode.outputArgumentsSize = lists[1].size;
        for(size_t i = 0; i < 2; i++) {
            values[i].value.data = NULL;
            values[i].value.arrayLength = 0;
        }
    }
    UA_NODESTORE_RELEASE(server, edit);

 cleanup:
    UA_DataValue_clear(&values[0]);
    UA_DataValue_clear(&values[1]);
    releaseArgumentProperties(&props);
    return res;
}

UA_StatusCode
finishMethodNode(UA_Server *server, const UA_MethodNode *method,
                 const UA_NodeId *declarationId) {
    if(method->head.constructed && method->inputArguments)
        return UA_STATUSCODE_GOOD;
    if(!declarationId)
        return addMethodNodeEx_finish(server, method->head.nodeId, NULL);
    /* UA_Node_copy already copied a frozen signature. */
    if(!method->inputArguments) {
        UA_StatusCode res = copyPropertySignature(server, declarationId, &method->head.nodeId);
        if(res != UA_STATUSCODE_GOOD)
            return res;
    }
    UA_StatusCode res = copyChildren(server, declarationId, &method->head.nodeId,
                                     instantiateMethodChild);
    if(res != UA_STATUSCODE_GOOD)
        return res;
    return recursiveCallConstructors(server, &method->head.nodeId, NULL);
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

static UA_StatusCode
prepareInputArguments(UA_Server *server, const UA_MethodNode *method,
                      size_t argsSize, const UA_Variant **args,
                      UA_Variant *adjusted, UA_CallMethodResult *result) {
    if(argsSize > method->inputArgumentsSize || argsSize > UA_MAX_METHOD_ARGUMENTS)
        return UA_STATUSCODE_BADTOOMANYARGUMENTS;
    if(argsSize < method->requiredInputArgumentsSize)
        return UA_STATUSCODE_BADARGUMENTSMISSING;

    for(size_t i = 0; i < argsSize; ++i) {
        const UA_Variant *arg = &(*args)[i];
        const UA_Argument *definition = &method->inputArguments[i];
        const UA_DataType *type = method->inputArgumentTypes[i];
        /* A custom type may have been registered after Method finish. */
        if(UA_UNLIKELY(!type))
            type = UA_Server_findDataType(server, &definition->dataType);
        const UA_Variant *checked =
            typeCheckValue(server, definition, type, arg, &adjusted[i], NULL);
        if(checked == arg)
            continue;
        if(checked) {
            /* The first conversion filled adjusted[i]. Copy the other
             * headers once. Further conversions adjust them in place. */
            memcpy(adjusted, *args, i * sizeof(UA_Variant));
            memcpy(adjusted + i + 1, arg + 1, (argsSize - i - 1) * sizeof(UA_Variant));
            *args = adjusted;
            continue;
        }

        /* UA_Array_new initializes the other entries to Good. */
        if(!result->inputArgumentResults) {
            result->inputArgumentResults = (UA_StatusCode*)
                UA_Array_new(argsSize, &UA_TYPES[UA_TYPES_STATUSCODE]);
            if(!result->inputArgumentResults)
                return UA_STATUSCODE_BADOUTOFMEMORY;
            result->inputArgumentResultsSize = argsSize;
        }
        result->inputArgumentResults[i] = UA_STATUSCODE_BADTYPEMISMATCH;
    }
    return result->inputArgumentResults ?
        UA_STATUSCODE_BADINVALIDARGUMENT : UA_STATUSCODE_GOOD;
}

static UA_StatusCode
preparePropertyArguments(UA_Server *server, const UA_NodeId *methodId,
                         size_t argsSize, const UA_Variant **args, UA_Variant *adjusted,
                         UA_CallMethodResult *result, size_t *outputSize) {
    struct ArgumentProperties props = {server, false, NULL, {NULL, NULL}};
    UA_DataValue value;
    UA_DataValue_init(&value);
    UA_StatusCode res = findArgumentProperties(&props, methodId);
    if(res != UA_STATUSCODE_GOOD)
        goto cleanup;

    /* The temporary signature borrows the input definitions until validation. */
    UA_MethodNode signature = {0};
    const UA_DataType *types[UA_MAX_METHOD_ARGUMENTS] = {NULL};
    if(props.nodes[0]) {
        ArgumentList input;
        res = readArgumentProperty(server, props.nodes[0], &value, &input);
        if(res != UA_STATUSCODE_GOOD)
            goto cleanup;
        res = resolveInputs(server, &props.method->head, input, argsSize, types, &signature);
        if(res != UA_STATUSCODE_GOOD)
            goto cleanup;
    }
    res = prepareInputArguments(server, &signature, argsSize, args, adjusted, result);
    ArgumentList output = {NULL, 0};
    if(res == UA_STATUSCODE_GOOD && props.nodes[1]) {
        UA_DataValue_clear(&value);
        res = readArgumentProperty(server, props.nodes[1], &value, &output);
    }
    *outputSize = output.size;

 cleanup:
    UA_DataValue_clear(&value);
    releaseArgumentProperties(&props);
    return res;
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
    if(!resolvedMethod->method)
        return UA_STATUSCODE_BADINTERNALERROR;
    if(!resolvedMethod->executable)
        return UA_STATUSCODE_BADNOTEXECUTABLE;

    /* Verify access rights */
    UA_Session *session = currentSession(server);
    if(session != &server->adminSession) {
        UA_Boolean executable;
        UA_SESSION_CALLBACK(server,
            executable = server->config.accessControl.
                getUserExecutableOnObject(server, &server->config.accessControl,
                                          &session->sessionId, session->context,
                                          &resolvedMethod->head.nodeId,
                                          resolvedMethod->head.context,
                                          &request->objectId,
                                          callContext->head.context));
        if(!executable)
            return UA_STATUSCODE_BADUSERACCESSDENIED;
    }

    const UA_Variant *inputs = request->inputArguments;
    UA_Variant adjusted[UA_MAX_METHOD_ARGUMENTS];
    size_t outputArgsSize = resolvedMethod->outputArgumentsSize;
    UA_StatusCode res;
    if(UA_UNLIKELY(!resolvedMethod->inputArguments))
        res = preparePropertyArguments(server, &resolvedMethod->head.nodeId,
                                       request->inputArgumentsSize, &inputs, adjusted,
                                       result, &outputArgsSize);
    else
        res = prepareInputArguments(server, resolvedMethod, request->inputArgumentsSize,
                                    &inputs, adjusted, result);
    if(res != UA_STATUSCODE_GOOD)
        return res;

    /* Even calls without outputs need a unique key for async completion. */
    result->outputArguments = (UA_Variant*)
        UA_Array_new(UA_MAX(outputArgsSize, 1), &UA_TYPES[UA_TYPES_VARIANT]);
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
                                     request->inputArgumentsSize, inputs,
                                     result->outputArgumentsSize, result->outputArguments));

    /* TODO: Verify Output matches the argument definition */

#ifdef UA_ENABLE_AUDITING
    /* Async output remains application-owned; only audit synchronous calls. */
    if(res != UA_STATUSCODE_GOODCOMPLETESASYNCHRONOUSLY &&
       server->config.auditingEnabled && server->config.auditMethodUpdateEnabled) {
        auditMethodUpdateEvent(server, session->channel, session, (res == UA_STATUSCODE_GOOD),
                               &callContext->head.nodeId, &resolvedMethod->head.nodeId,
                               res, request->inputArgumentsSize, inputs,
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
                                       UA_NODEATTRIBUTESMASK_NODEID |
                                       UA_NODEATTRIBUTESMASK_NODECLASS |
                                       UA_NODEATTRIBUTESMASK_EXECUTABLE,
                                       UA_REFERENCETYPESET_NONE,
                                       UA_BROWSEDIRECTION_INVALID);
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
                                   UA_NODEATTRIBUTESMASK_NODEID | UA_NODEATTRIBUTESMASK_NODECLASS |
                                   UA_NODEATTRIBUTESMASK_BROWSENAME |
                                   UA_NODEATTRIBUTESMASK_EXECUTABLE,
                                   UA_REFERENCETYPESET_NONE,
                                   UA_BROWSEDIRECTION_INVALID);
    if(!method) {
        result->statusCode = UA_STATUSCODE_BADMETHODINVALID;
        return true;
    }

    /* Fetch the Object for the NodeClass check and callback context. */
    const UA_Node *object =
        UA_NODESTORE_GET_SELECTIVE(server, &request->objectId,
                                   UA_NODEATTRIBUTESMASK_NODEID | UA_NODEATTRIBUTESMASK_NODECLASS,
                                   UA_REFERENCETYPESET_NONE,
                                   UA_BROWSEDIRECTION_INVALID);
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
