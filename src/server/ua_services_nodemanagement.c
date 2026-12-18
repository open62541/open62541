/* This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/.
 *
 *    Copyright 2014-2017 (c) Fraunhofer IOSB (Author: Julius Pfrommer)
 *    Copyright 2014-2017 (c) Florian Palm
 *    Copyright 2015-2016 (c) Sten Grüner
 *    Copyright 2015-2016 (c) Chris Iatrou
 *    Copyright 2015-2016 (c) Oleksiy Vasylyev
 *    Copyright 2017 (c) Julian Grothoff
 *    Copyright 2016 (c) LEvertz
 *    Copyright 2016 (c) Lorenz Haas
 *    Copyright 2017 (c) frax2222
 *    Copyright 2017-2018 (c) Stefan Profanter, fortiss GmbH
 *    Copyright 2017 (c) Christian von Arnim
 *    Copyright 2021 (c) Christian von Arnim, ISW University of Stuttgart  (for VDW and umati)
 *    Copyright 2017 (c) Henrik Norrman
 *    Copyright 2021 (c) Fraunhofer IOSB (Author: Andreas Ebner)
 *    Copyright 2026 (c) o6 Automation GmbH (Author: Andreas Ebner)
 */

#include "ua_server_internal.h"
#include "ua_services.h"

#ifdef UA_ENABLE_RBAC
#include "ua_server_rbac.h"
#endif

/*********************/
/* Edit Node Context */
/*********************/

UA_StatusCode
UA_Server_getNodeContext(UA_Server *server, UA_NodeId nodeId,
                         void **nodeContext) {
    lockServer(server);
    UA_StatusCode retval = getNodeContext(server, nodeId, nodeContext);
    unlockServer(server);
    return retval;
}

UA_StatusCode
getNodeContext(UA_Server *server, UA_NodeId nodeId,
               void **nodeContext) {
    const UA_Node *node =
        UA_NODESTORE_GET_SELECTIVE(server, &nodeId, 0, UA_REFERENCETYPESET_NONE,
                                   UA_BROWSEDIRECTION_INVALID);
    if(!node)
        return UA_STATUSCODE_BADNODEIDUNKNOWN;
    *nodeContext = node->head.context;
    UA_NODESTORE_RELEASE(server, node);
    return UA_STATUSCODE_GOOD;
}

static UA_StatusCode
validateNodeLocks(UA_NodeClass nodeClass, UA_NodeLockMask locks) {
    if(locks & ~(UA_NODELOCK_CONTEXT | UA_NODELOCK_CALLBACKS | UA_NODELOCK_DELETE))
        return UA_STATUSCODE_BADINVALIDARGUMENT;
    if((locks & UA_NODELOCK_CALLBACKS) &&
       !(nodeClass & (UA_NODECLASS_METHOD | UA_NODECLASS_VARIABLE |
                      UA_NODECLASS_OBJECTTYPE | UA_NODECLASS_VARIABLETYPE)))
        return UA_STATUSCODE_BADNODECLASSINVALID;
    return UA_STATUSCODE_GOOD;
}

UA_StatusCode
UA_Server_setNodeLocks(UA_Server *server, UA_NodeId nodeId, UA_NodeLockMask locks) {
    if(!server)
        return UA_STATUSCODE_BADINVALIDARGUMENT;
    lockServer(server);
    UA_Node *node = UA_NODESTORE_GET_EDIT_SELECTIVE(server, &nodeId, UA_NODEATTRIBUTESMASK_NODECLASS,
                                                    UA_REFERENCETYPESET_NONE,
                                                    UA_BROWSEDIRECTION_INVALID);
    UA_StatusCode res = UA_STATUSCODE_BADNODEIDUNKNOWN;
    if(node) {
        res = UA_STATUSCODE_BADINVALIDSTATE;
        if(node->head.ownerIndex == server->currentOwner) {
            res = validateNodeLocks(node->head.nodeClass, locks);
            if(res == UA_STATUSCODE_GOOD)
                node->head.lockMask = locks;
        }
        UA_NODESTORE_RELEASE(server, node);
    }
    unlockServer(server);
    return res;
}

static UA_StatusCode
getNodeLocks(UA_Server *server, const UA_NodeId *id, UA_NodeLockMask *outLocks) {
    const UA_Node *node = UA_NODESTORE_GET_SELECTIVE(server, id, UA_NODEATTRIBUTESMASK_NONE,
                                                     UA_REFERENCETYPESET_NONE,
                                                     UA_BROWSEDIRECTION_INVALID);
    if(!node)
        return UA_STATUSCODE_BADNODEIDUNKNOWN;
    *outLocks = node->head.lockMask;
    UA_NODESTORE_RELEASE(server, node);
    return UA_STATUSCODE_GOOD;
}

UA_StatusCode
UA_Server_getNodeLocks(UA_Server *server, UA_NodeId nodeId, UA_NodeLockMask *outLocks) {
    if(!server || !outLocks)
        return UA_STATUSCODE_BADINVALIDARGUMENT;
    lockServer(server);
    UA_StatusCode res = getNodeLocks(server, &nodeId, outLocks);
    unlockServer(server);
    return res;
}

static UA_StatusCode
getNodeOwnerIndex(UA_Server *server, const UA_NodeId *id, UA_Byte *index) {
    const UA_Node *node = UA_NODESTORE_GET_SELECTIVE(server, id, UA_NODEATTRIBUTESMASK_NONE,
                                                     UA_REFERENCETYPESET_NONE,
                                                     UA_BROWSEDIRECTION_INVALID);
    if(!node)
        return UA_STATUSCODE_BADNODEIDUNKNOWN;
    *index = node->head.ownerIndex;
    UA_NODESTORE_RELEASE(server, node);
    return UA_STATUSCODE_GOOD;
}

static UA_StatusCode
insertNode(UA_Server *server, UA_Node *node, UA_NodeId *addedNodeId) {
    UA_Byte index = node->head.ownerIndex;
    if(!server->nodeOwners[index].registered) {
        UA_NODESTORE_DELETE(server, node);
        return UA_STATUSCODE_BADINVALIDSTATE;
    }
    retainNodeOwner(server, index);
    UA_Nodestore *ns = server->config.nodestore;
    UA_StatusCode res = ns->insertNode(ns, node, addedNodeId);
    if(res != UA_STATUSCODE_GOOD)
        releaseNodeOwner(server, index);
    return res;
}

UA_StatusCode
UA_Server_getNodeOwner(UA_Server *server, UA_NodeId nodeId, const void **outOwner) {
    if(!server || !outOwner)
        return UA_STATUSCODE_BADINVALIDARGUMENT;
    lockServer(server);
    UA_Byte index;
    UA_StatusCode res = getNodeOwnerIndex(server, &nodeId, &index);
    *outOwner = (res == UA_STATUSCODE_GOOD) ? nodeOwnerPointer(server, index) : NULL;
    unlockServer(server);
    return res;
}

UA_StatusCode
UA_Server_transferNodeOwnership(UA_Server *server, UA_NodeId nodeId,
                                const void *expectedOwner) {
    if(!server)
        return UA_STATUSCODE_BADINVALIDARGUMENT;
    lockServer(server);
    UA_Node *node = UA_NODESTORE_GET_EDIT_SELECTIVE(server, &nodeId, UA_NODEATTRIBUTESMASK_NONE,
                                                    UA_REFERENCETYPESET_NONE,
                                                    UA_BROWSEDIRECTION_INVALID);
    UA_StatusCode res = UA_STATUSCODE_BADNODEIDUNKNOWN;
    if(node) {
        res = UA_STATUSCODE_BADINVALIDSTATE;
        UA_Byte old = node->head.ownerIndex;
        UA_Byte next = server->currentOwner;
        if(nodeOwnerPointer(server, old) == expectedOwner &&
           (old == next || server->nodeOwners[next].registered)) {
            retainNodeOwner(server, next);
            releaseNodeOwner(server, old);
            node->head.ownerIndex = next;
            res = UA_STATUSCODE_GOOD;
        }
        UA_NODESTORE_RELEASE(server, node);
    }
    unlockServer(server);
    return res;
}

static UA_StatusCode
setDeconstructedNode(UA_Node *node, void *owner) {
    if(node->head.ownerIndex == *(UA_Byte*)owner)
        node->head.constructed = false;
    return UA_STATUSCODE_GOOD;
}

static UA_StatusCode
setConstructedNodeContext(UA_Node *node, void *context /* nodeContext */) {
    if(nodeHasAnyLock(&node->head, UA_NODELOCK_CONTEXT) && node->head.context != context)
        return UA_STATUSCODE_BADNOTWRITABLE;
    node->head.context = context;
    node->head.constructed = true;
    return UA_STATUSCODE_GOOD;
}

UA_StatusCode
setNodeContext(UA_Server *server, UA_NodeId nodeId, void *nodeContext) {
    UA_Node *node =
        UA_NODESTORE_GET_EDIT_SELECTIVE(server, &nodeId, UA_NODEATTRIBUTESMASK_NONE,
                                        UA_REFERENCETYPESET_NONE,
                                        UA_BROWSEDIRECTION_INVALID);
    if(!node)
        return UA_STATUSCODE_BADNODEIDINVALID;
    if(nodeHasAnyLock(&node->head, UA_NODELOCK_CONTEXT)) {
        UA_NODESTORE_RELEASE(server, node);
        return UA_STATUSCODE_BADNOTWRITABLE;
    }
    node->head.context = nodeContext;
    UA_NODESTORE_RELEASE(server, node);
    return UA_STATUSCODE_GOOD;
}

UA_StatusCode
UA_Server_setNodeContext(UA_Server *server, UA_NodeId nodeId,
                         void *nodeContext) {
    lockServer(server);
    UA_StatusCode retval = setNodeContext(server, nodeId, nodeContext);
    unlockServer(server);
    return retval;
}

/* Get the NodeClass and optionally the context of a node. Only the NodeClass
 * attribute is requested from the Nodestore. */
static UA_StatusCode
getNodeClass(UA_Server *server, const UA_NodeId *nodeId,
             UA_NodeClass *nodeClass, void **nodeContext) {
    const UA_Node *node =
        UA_NODESTORE_GET_SELECTIVE(server, nodeId, UA_NODEATTRIBUTESMASK_NODECLASS,
                                   UA_REFERENCETYPESET_NONE, UA_BROWSEDIRECTION_INVALID);
    if(!node)
        return UA_STATUSCODE_BADNODEIDUNKNOWN;
    *nodeClass = node->head.nodeClass;
    if(nodeContext)
        *nodeContext = node->head.context;
    UA_NODESTORE_RELEASE(server, node);
    return UA_STATUSCODE_GOOD;
}

/* Run the first lifecycle phase once the raw node and its defining references
 * are available, but before automatic child instantiation. */
UA_StatusCode
callEarlyConstructors(UA_Server *server, const UA_NodeId *nodeId) {
    UA_Session *session = currentSession(server);
    void *context = NULL;
    UA_NodeClass nodeClass;
    UA_StatusCode res = getNodeClass(server, nodeId, &nodeClass, &context);
    if(res != UA_STATUSCODE_GOOD)
        return res;

    UA_Boolean called = false;
    UA_GlobalNodeLifecycle *global = server->config.nodeLifecycle;
    if(global && global->earlyConstructor) {
        called = true;
        UA_StatusCode retval;
        UA_SESSION_CALLBACK(server,
            retval = global->earlyConstructor(server, &session->sessionId,
                                         session->context, nodeId, &context));
        if(retval != UA_STATUSCODE_GOOD)
            return retval;
    }

    /* Resolve the type after the global callback. It may have changed the
     * defining references. A missing type is allowed here: addNode_begin also
     * supports nodes whose references are completed manually before _finish. */
    if(nodeClass == UA_NODECLASS_OBJECT ||
       nodeClass == UA_NODECLASS_VARIABLE) {
        /* getNodeType follows the HasTypeDefinition reference of the node */
        const UA_Node *node =
            UA_NODESTORE_GET_SELECTIVE(server, nodeId, UA_NODEATTRIBUTESMASK_NODECLASS,
                                       UA_REFTYPESET(UA_REFERENCETYPEINDEX_HASTYPEDEFINITION),
                                       UA_BROWSEDIRECTION_FORWARD);
        if(!node)
            return UA_STATUSCODE_BADNODEIDUNKNOWN;
        if(node->head.nodeClass != nodeClass) {
            UA_NODESTORE_RELEASE(server, node);
            return UA_STATUSCODE_BADNODECLASSINVALID;
        }
        /* The callback receives the type NodeId and context. */
        const UA_Node *type =
            getNodeType(server, &node->head, UA_NODEATTRIBUTESMASK_NODECLASS | UA_NODEATTRIBUTESMASK_NODEID,
                        UA_REFERENCETYPESET_NONE, UA_BROWSEDIRECTION_INVALID);
        UA_NODESTORE_RELEASE(server, node);

        if(type) {
            UA_NodeClass expectedTypeClass =
                (nodeClass == UA_NODECLASS_OBJECT) ?
                UA_NODECLASS_OBJECTTYPE : UA_NODECLASS_VARIABLETYPE;
            if(type->head.nodeClass != expectedTypeClass) {
                UA_NODESTORE_RELEASE(server, type);
                return UA_STATUSCODE_BADTYPEDEFINITIONINVALID;
            }
            const UA_NodeTypeLifecycle *lifecycle =
                (nodeClass == UA_NODECLASS_OBJECT) ?
                &type->objectTypeNode.lifecycle :
                &type->variableTypeNode.lifecycle;
            if(lifecycle->earlyConstructor) {
                called = true;
                UA_StatusCode retval;
                UA_SESSION_CALLBACK(server,
                    retval = lifecycle->earlyConstructor(
                        server, &session->sessionId, session->context,
                        &type->head.nodeId, type->head.context, nodeId, &context));
                UA_NODESTORE_RELEASE(server, type);
                if(retval != UA_STATUSCODE_GOOD)
                    return retval;
            } else {
                UA_NODESTORE_RELEASE(server, type);
            }
        }
    }

    if(!called)
        return UA_STATUSCODE_GOOD;

    /* A lifecycle callback may re-enter the server. Do not apply the context to
     * a replacement node of a different class. */
    UA_NodeClass currentNodeClass;
    void *currentContext;
    res = getNodeClass(server, nodeId, &currentNodeClass, &currentContext);
    if(res != UA_STATUSCODE_GOOD)
        return res;
    if(currentNodeClass != nodeClass)
        return UA_STATUSCODE_BADNODECLASSINVALID;
    if(currentContext == context)
        return UA_STATUSCODE_GOOD;
    return setNodeContext(server, *nodeId, context);
}

static UA_StatusCode
checkSetIsDynamicVariable(UA_Server *server, const UA_NodeId *nodeId);

/**********************/
/* Consistency Checks */
/**********************/

#define UA_PARENT_REFERENCES_COUNT 2

static const UA_NodeId parentReferences[UA_PARENT_REFERENCES_COUNT] = {
    {0, UA_NODEIDTYPE_NUMERIC, {UA_NS0ID_HASSUBTYPE}},
    {0, UA_NODEIDTYPE_NUMERIC, {UA_NS0ID_HIERARCHICALREFERENCES}}
};

static void
logAddNode(UA_Server *server, const UA_NodeId *nodeId, const char *msg) {
    UA_LOG_INFO_SESSION(server->config.logging, currentSession(server),
                        "AddNode (%N): %s", *nodeId, msg);
}

/* Check if the requested parent node exists, has the right node class and is
 * referenced with an allowed (hierarchical) reference type. For "type" nodes,
 * only hasSubType references are allowed. */
static UA_StatusCode
checkParentReference(UA_Server *server, const UA_NodeHead *head,
                     const UA_NodeId *parentNodeId, const UA_NodeId *referenceTypeId) {
    UA_Session *session = currentSession(server);
    UA_Boolean noParent = UA_NodeId_isNull(parentNodeId) &&
                          UA_NodeId_isNull(referenceTypeId);

    /* Objects do not need a parent (e.g. mandatory/optional modellingrules).
     * Also, there are some variables which do not have parents, e.g.
     * EnumStrings, EnumValues */
    if((head->nodeClass == UA_NODECLASS_OBJECT ||
        head->nodeClass == UA_NODECLASS_VARIABLE) &&
       noParent)
        return UA_STATUSCODE_GOOD;

    /* Part 3 requires Methods to be the target of a HasComponent reference.
     * Accept detached Methods for compatibility with legacy NodeSets. */
    if(head->nodeClass == UA_NODECLASS_METHOD && noParent) {
        UA_RuleHandling rule = server->config.allowUnattachedMethods;
        if(rule == UA_RULEHANDLING_ABORT)
            return UA_STATUSCODE_BADPARENTNODEIDINVALID;
        if(rule != UA_RULEHANDLING_ACCEPT)
            UA_LOG_WARNING_SESSION(server->config.logging, session,
                                   "AddNode (%N): The Method is detached (has no parent)",
                                   head->nodeId);
        return UA_STATUSCODE_GOOD;
    }

    /* See if the parent exists. Only its NodeClass is used. */
    UA_NodeClass parentNodeClass;
    if(getNodeClass(server, parentNodeId, &parentNodeClass, NULL) != UA_STATUSCODE_GOOD) {
        UA_LOG_INFO_SESSION(server->config.logging, session,
                            "AddNode (%N): Parent node %N not found",
                            head->nodeId, *parentNodeId);
        return UA_STATUSCODE_BADPARENTNODEIDINVALID;
    }

    /* Check the referencetype exists. NodeClass, IsAbstract and the
     * reference type index are used. */
    const UA_Node *referenceType =
        UA_NODESTORE_GET_SELECTIVE(server, referenceTypeId,
                                   UA_NODEATTRIBUTESMASK_NODECLASS | UA_NODEATTRIBUTESMASK_ISABSTRACT,
                                   UA_REFERENCETYPESET_NONE, UA_BROWSEDIRECTION_INVALID);
    if(!referenceType) {
        UA_LOG_INFO_SESSION(server->config.logging, session,
                            "AddNode (%N): Reference type %N to the parent not found",
                            head->nodeId, *referenceTypeId);
        return UA_STATUSCODE_BADREFERENCETYPEIDINVALID;
    }

    /* Check if the referencetype is a reference type node */
    if(referenceType->head.nodeClass != UA_NODECLASS_REFERENCETYPE) {
        UA_LOG_INFO_SESSION(server->config.logging, session,
                            "AddNode (%N): Reference type %N to the parent is "
                            "not a ReferenceTypeNode", head->nodeId, *referenceTypeId);
        UA_NODESTORE_RELEASE(server, referenceType);
        return UA_STATUSCODE_BADREFERENCETYPEIDINVALID;
    }

    /* Read the attributes used below before releasing the node */
    UA_Boolean referenceTypeIsAbstract = referenceType->referenceTypeNode.isAbstract;
    UA_Byte refTypeIndex = referenceType->referenceTypeNode.referenceTypeIndex;
    UA_NODESTORE_RELEASE(server, referenceType);
    if(referenceTypeIsAbstract == true) {
        UA_LOG_INFO_SESSION(server->config.logging, session,
                            "AddNode (%N): Reference type %N to the parent is abstract",
                            head->nodeId, *referenceTypeId);
        return UA_STATUSCODE_BADREFERENCENOTALLOWED;
    }

    /* Check hassubtype relation for type nodes */
    if(head->nodeClass == UA_NODECLASS_DATATYPE ||
       head->nodeClass == UA_NODECLASS_VARIABLETYPE ||
       head->nodeClass == UA_NODECLASS_OBJECTTYPE ||
       head->nodeClass == UA_NODECLASS_REFERENCETYPE) {
        /* Type needs hassubtype reference to the supertype */
        if(refTypeIndex != UA_REFERENCETYPEINDEX_HASSUBTYPE) {
            logAddNode(server, &head->nodeId,
                       "Type nodes need to have a HasSubType reference to the parent");
            return UA_STATUSCODE_BADREFERENCENOTALLOWED;
        }
        /* Supertype needs to be of the same node type  */
        if(parentNodeClass != head->nodeClass) {
            logAddNode(server, &head->nodeId,
                       "Type nodes needs to be of the same node "
                       "type as their parent");
            return UA_STATUSCODE_BADPARENTNODEIDINVALID;
        }
        return UA_STATUSCODE_GOOD;
    }

    /* Test if the referencetype is hierarchical */
    const UA_NodeId hierarchRefs = UA_NS0ID(HIERARCHICALREFERENCES);
    if(!isNodeInTree_singleRef(server, referenceTypeId, &hierarchRefs,
                               UA_REFERENCETYPEINDEX_HASSUBTYPE)) {
        logAddNode(server, &head->nodeId,
                   "Reference type to the parent is not hierarchical");
        return UA_STATUSCODE_BADREFERENCETYPEIDINVALID;
    }

    return UA_STATUSCODE_GOOD;
}

/* Only BaseDataType can have empty values. Generate a default value. */
static UA_StatusCode
setDefaultValue(UA_Server *server, const UA_VariableNode *node) {
    /* Get the DataType */
    UA_StatusCode res = UA_STATUSCODE_GOOD;
    const UA_DataType *type = UA_Server_findDataType(server, &node->dataType);
    if(!type) {
        /* No description for the DataType found. It is possible that an
         * abstract DataType is used, e.g. UInteger. Browse to see if there is a
         * non-abstract subtype that can be used for the default value.
         *
         * Look up and downwards in the hierarchy. Some data types (e.g.
         * UtcTime) are derived from a non-abstract data type. This is then used
         * for the actual value, Use the first match. */
        UA_ReferenceTypeSet refs = UA_REFTYPESET(UA_REFERENCETYPEINDEX_HASSUBTYPE);
        UA_ExpandedNodeId *typeCandidates = NULL;
        size_t typeCandidatesSize = 0;
        res = browseRecursive(server, 1, &node->dataType,
                              UA_BROWSEDIRECTION_BOTH, &refs,
                              UA_NODECLASS_DATATYPE, false,
                              &typeCandidatesSize, &typeCandidates);
        if(res != UA_STATUSCODE_GOOD)
            return res;

        for(size_t i = 0; i < typeCandidatesSize; i++) {
            /* Skip BaseDataType (Variant). This is the root of the DataType
             * hierarchy. Variables of BaseDataType can be empty. */
            if(UA_NodeId_equal(&UA_TYPES[UA_TYPES_VARIANT].typeId,
                               &typeCandidates[i].nodeId))
                continue;

            /* Skip ExtensionObject. Even though we can encode the type it is
             * abstract and nodes should not contain them as value. */
            if(UA_NodeId_equal(&UA_TYPES[UA_TYPES_EXTENSIONOBJECT].typeId,
                               &typeCandidates[i].nodeId))
                continue;

            /* Get the type encoding information */
            type = UA_Server_findDataType(server, &typeCandidates[i].nodeId);
            if(type)
                break;
        }

        UA_Array_delete(typeCandidates, typeCandidatesSize,
                        &UA_TYPES[UA_TYPES_EXPANDEDNODEID]);
        if(!type)
            return UA_STATUSCODE_BADTYPEMISMATCH;
    }

    /* Set up the value with the default content */
    UA_Variant val;
    UA_Variant_init(&val);
    if(node->valueRank < 0) {
        /* Set a scalar */
        void *data = UA_new(type);
        if(!data)
            return UA_STATUSCODE_BADOUTOFMEMORY;
        UA_Variant_setScalar(&val, data, type);
    } else {
        /* Set an array
         *
         * https://reference.opcfoundation.org/v104/Core/docs/Part3/5.6.2/#Table13
         * specifies ArrayDimensions as follows: This Attribute specifies the
         * maximum supported length of each dimension. If the maximum is unknown
         * the value shall be 0. The number of elements shall be equal to the
         * value of the ValueRank Attribute. This Attribute shall be null if
         * ValueRank <= 0.
         *
         * The (variant) values themselves cannot have ArrayDimensions with a
         * dimension length of zero. We however consider that empty arrays
         * (null-array or length zero) have implicit array dimensions [0,0,...].
         * With the appropriate number of dimensions. So they always match.
         *
         * We automatically create a null array during the node creation when
         * required for the type-checking..
         *
         * Also see the method 'compatibleValueArrayDimensions' where the
         * compatibility of the ArrayDimensions is checked. */
        UA_Variant_setArray(&val, NULL, 0, type);
    }

    /* Write the value */
    res = writeAttribute(server, &node->head.nodeId, UA_ATTRIBUTEID_VALUE,
                         &val, &UA_TYPES[UA_TYPES_VARIANT], UA_WRITE_ADDNODE);

    /* Clean up */
    UA_Variant_clear(&val);
    return res;
}

/* valueDeferred: The value source answered asynchronously when it was read in
 * useVariableTypeAttributes. The value is then not available for checking. */
static UA_StatusCode
typeCheckVariableNode(UA_Server *server,
                      const UA_VariableNode *node,
                      const UA_VariableTypeNode *vt,
                      UA_Boolean valueDeferred) {
    UA_Session *session = currentSession(server);
    /* Check the datatype against the vt */
    if(!compatibleDataTypes(server, &node->dataType, &vt->dataType)) {
        logAddNode(server, &node->head.nodeId,
                   "The value of is incompatible with "
                   "the datatype of the VariableType");
        return UA_STATUSCODE_BADTYPEMISMATCH;
    }

    /* Check valueRank against array dimensions */
    if(!compatibleValueRankArrayDimensions(server, node->valueRank,
                                           node->arrayDimensionsSize)) {
        logAddNode(server, &node->head.nodeId,
                   "The value rank of is incompatible with its array dimensions");
        return UA_STATUSCODE_BADTYPEMISMATCH;
    }

    /* Check valueRank against the vt */
    if(!compatibleValueRanks(node->valueRank, vt->valueRank)) {
        logAddNode(server, &node->head.nodeId,
                   "The value rank is incompatible "
                   "with the value rank of the VariableType");
        return UA_STATUSCODE_BADTYPEMISMATCH;
    }

    /* Check array dimensions against the vt */
    if(!compatibleArrayDimensions(vt->arrayDimensionsSize, vt->arrayDimensions,
                                  node->arrayDimensionsSize, node->arrayDimensions)) {
        logAddNode(server, &node->head.nodeId,
                   "The array dimensions are incompatible with the "
                   "array dimensions of the VariableType");
        return UA_STATUSCODE_BADTYPEMISMATCH;
    }

    /* Typecheck the value. Less strict for NS0 -- we adjust nodes after loading
     * the generated definitions. */
    if(server->bootstrapNS0)
        return UA_STATUSCODE_GOOD;

    /* Do not read the value source a second time. Values from a callback
     * value source are produced when read, so there is no stored value to
     * check. */
    if(valueDeferred)
        return UA_STATUSCODE_GOOD;

    /* The value might come from a datasource, so we perform a
     * regular read. */
    UA_DataValue value;
    UA_DataValue_init(&value);
    UA_StatusCode retval = readValueAttribute(server, node, &value);
    if(retval != UA_STATUSCODE_GOOD)
        return retval;

    /* We have a value. Write it back to perform checks and adjustments. */
    const char *reason;
    if(node->valueSourceType == UA_VALUESOURCETYPE_INTERNAL && value.hasValue) {
        if(!compatibleValue(server, &node->dataType, node->valueRank,
                            node->arrayDimensionsSize, node->arrayDimensions,
                            &value.value, NULL, &reason)) {
            /* This completes the AddNodes operation after its access check.
             * The write path first adjusts equivalent wire types such as
             * Int32 to an enum and then performs the final type check. Do not
             * apply the new node's own write permissions while it is still
             * being initialized. */
            retval = writeAttribute(server, &node->head.nodeId, UA_ATTRIBUTEID_VALUE,
                                    &value.value, &UA_TYPES[UA_TYPES_VARIANT], UA_WRITE_ADDNODE);
        }
        UA_DataValue_clear(&value);
        return retval;
    }

    /* Only BaseDataType (Variant) can have empty values */
    if(!value.hasValue &&
       !UA_NodeId_equal(&node->dataType, &UA_TYPES[UA_TYPES_VARIANT].typeId)) {
        /* Warn if that is configured */
        if(server->config.allowEmptyVariables != UA_RULEHANDLING_ACCEPT)
            UA_LOG_DEBUG_SESSION(server->config.logging, session,
                                 "AddNode (%N): The value is empty. "
                                 "But this is only allowed for BaseDataType. "
                                 "Create a matching default value.",
                                 node->head.nodeId);

        /* Abort if that is configured */
        if(server->config.allowEmptyVariables == UA_RULEHANDLING_ABORT)
            retval = UA_STATUSCODE_BADTYPEMISMATCH;

        /* Try to generate and write a default value */
        if(server->config.allowEmptyVariables == UA_RULEHANDLING_DEFAULT) {
            retval = setDefaultValue(server, node);
            if(retval != UA_STATUSCODE_GOOD) {
                UA_LOG_INFO_SESSION(server->config.logging, session,
                                    "AddNode (%N): Could not create a default value "
                                    "with StatusCode %s", node->head.nodeId,
                                    UA_StatusCode_name(retval));
            }
        }
        return retval;
    }

    /* Type-check the value */
    UA_Boolean compatible =
        compatibleValue(server, &node->dataType,
            node->valueRank, node->arrayDimensionsSize,
            node->arrayDimensions, &value.value, NULL, &reason);
    if(!compatible) {
        UA_LOG_INFO_SESSION(server->config.logging, session,
                            "AddNode (%N): The VariableNode value has "
                            "failed the type check with reason %s. ",
                            node->head.nodeId, reason);
        retval = UA_STATUSCODE_BADINTERNALERROR;
    }

    UA_DataValue_clear(&value);
    return retval;
}

/********************/
/* Instantiate Node */
/********************/

static const UA_NodeId baseDataVariableType =
    {0, UA_NODEIDTYPE_NUMERIC, {UA_NS0ID_BASEDATAVARIABLETYPE}};
static const UA_NodeId baseObjectType =
    {0, UA_NODEIDTYPE_NUMERIC, {UA_NS0ID_BASEOBJECTTYPE}};
static const UA_NodeId hasTypeDefinition =
    {0, UA_NODEIDTYPE_NUMERIC, {UA_NS0ID_HASTYPEDEFINITION}};

static UA_Boolean
compatibleVariableTypeValue(UA_Server *server,
                            const UA_VariableNode *node,
                            const UA_VariableTypeNode *vt,
                            const UA_Variant *value) {
    const UA_NodeId *dataType = &node->dataType;
    if(UA_NodeId_isNull(dataType))
        dataType = &vt->dataType;

    size_t arrayDimensionsSize = node->arrayDimensionsSize;
    const UA_UInt32 *arrayDimensions = node->arrayDimensions;
    if(arrayDimensionsSize == 0 && vt->arrayDimensionsSize > 0) {
        arrayDimensionsSize = vt->arrayDimensionsSize;
        arrayDimensions = vt->arrayDimensions;
    }

    const char *reason;
    return compatibleValue(server, dataType, node->valueRank,
                           arrayDimensionsSize, arrayDimensions, value,
                           NULL, &reason);
}

/* Enums arrive as Int32 on the wire. For this input adjustValueType only
 * changes the type pointer, so it can also be used on an owned variant. */
static UA_Boolean
adjustInitialEnumValue(UA_Server *server, UA_Variant *value, const UA_NodeId *dataType) {
    if(value->type != &UA_TYPES[UA_TYPES_INT32])
        return false;
    adjustValueType(server, value, dataType);
    return value->type != &UA_TYPES[UA_TYPES_INT32];
}

/* Use attributes from the variable type wherever required. Reload the node if
 * changes were made. valueDeferred is set if a callback value source answers
 * the read asynchronously. */
static UA_StatusCode
useVariableTypeAttributes(UA_Server *server,
                          const UA_VariableNode *node,
                          const UA_VariableTypeNode *vt,
                          UA_Boolean *valueDeferred) {
    /* If no value is set, see if the vt provides one and copy it. This needs to
     * be done before copying the datatype from the vt, as setting the datatype
     * triggers a typecheck. */
    UA_DataValue origDv;
    UA_DataValue_init(&origDv);
    UA_StatusCode retval = readValueAttribute(server, node, &origDv);

    /* A callback value source may complete the read asynchronously. AddNodes
     * cannot wait for the result. The application still completes the read
     * with UA_Server_setAsyncReadResult; the result is then discarded. Keep
     * the value source as the value and skip the default value of the vt. */
    *valueDeferred = (retval == UA_STATUSCODE_BADWAITINGFORRESPONSE &&
                      node->valueSourceType == UA_VALUESOURCETYPE_CALLBACK);
    if(*valueDeferred) {
        logAddNode(server, &node->head.nodeId,
                   "The value source completes asynchronously. "
                   "The value is not type-checked.");
        UA_DataValue_clear(&origDv);
        retval = UA_STATUSCODE_GOOD;
    } else if(retval != UA_STATUSCODE_GOOD) {
        return retval;
    } else if(origDv.hasValue && origDv.value.type) {
        /* An omitted DataType is first known here. Adjust the initial value
         * before the inherited DataType is checked against it. */
        if(node->valueSourceType == UA_VALUESOURCETYPE_INTERNAL &&
           UA_NodeId_isNull(&node->dataType) &&
           adjustInitialEnumValue(server, &origDv.value, &vt->dataType))
            retval = writeAttribute(server, &node->head.nodeId, UA_ATTRIBUTEID_VALUE,
                                    &origDv, &UA_TYPES[UA_TYPES_DATAVALUE], UA_WRITE_ADDNODE);
        UA_DataValue_clear(&origDv);
        if(retval != UA_STATUSCODE_GOOD)
            return retval;
    } else {
        UA_DataValue_clear(&origDv);
        UA_DataValue v;
        UA_DataValue_init(&v);
        retval = readValueAttribute(server, (const UA_VariableNode*)vt, &v);
        if(retval == UA_STATUSCODE_GOOD && v.hasValue &&
           compatibleVariableTypeValue(server, node, vt, &v.value)) {
            /* Let the write path adjust equivalent wire types before it
             * performs the final compatibility check. */
            retval = writeAttribute(server, &node->head.nodeId, UA_ATTRIBUTEID_VALUE,
                                    &v.value, &UA_TYPES[UA_TYPES_VARIANT], UA_WRITE_ADDNODE);
        }
        UA_DataValue_clear(&v);

        if(retval != UA_STATUSCODE_GOOD) {
            logAddNode(server, &node->head.nodeId,
                       "The default content of the VariableType could "
                       "not be used. This may happen if the VariableNode "
                       "makes additional restrictions.");
            retval = UA_STATUSCODE_GOOD;
        }
    }

    /* If no datatype is given, use the datatype of the vt */
    if(UA_NodeId_isNull(&node->dataType)) {
        logAddNode(server, &node->head.nodeId,
                   "No datatype given; Copy the datatype attribute "
                   "from the TypeDefinition");
        retval = writeAttribute(server, &node->head.nodeId, UA_ATTRIBUTEID_DATATYPE,
                                &vt->dataType, &UA_TYPES[UA_TYPES_NODEID], UA_WRITE_ADDNODE);
        if(retval != UA_STATUSCODE_GOOD)
            return retval;
    }

    /* Use the ArrayDimensions of the vt */
    if(node->arrayDimensionsSize == 0 && vt->arrayDimensionsSize > 0) {
        UA_Variant v;
        UA_Variant_init(&v);
        UA_Variant_setArray(&v, vt->arrayDimensions, vt->arrayDimensionsSize,
                            &UA_TYPES[UA_TYPES_UINT32]);
        retval = writeAttribute(server, &node->head.nodeId, UA_ATTRIBUTEID_ARRAYDIMENSIONS,
                                &v, &UA_TYPES[UA_TYPES_VARIANT], UA_WRITE_ADDNODE);
    }

    return retval;
}

struct findChildContext {
    UA_Server *server;
    UA_QualifiedName browseName;
    UA_UInt32 browseNameHash;
    UA_NodeClass nodeClassMask;
    UA_NodeId *outInstanceNodeId;
};

static void *
findChildCallback(void *context, UA_ReferenceTarget *t) {
    struct findChildContext *ctx = (struct findChildContext*)context;

    /* No ExpandedNodeId pointing to another server */
    if(!UA_NodePointer_isLocal(t->targetId))
        return NULL;

    /* Compare the hash (fast) */
    if(t->targetNameHash != ctx->browseNameHash)
        return NULL;

    /* Get the node to compare the full attributes */
    const UA_Node *refTarget =
        UA_NODESTORE_GETFROMREF_SELECTIVE(ctx->server, t->targetId,
                                          UA_NODEATTRIBUTESMASK_BROWSENAME,
                                          UA_REFERENCETYPESET_NONE,
                                          UA_BROWSEDIRECTION_INVALID);
    if(!refTarget)
        return NULL;

    /* Compare NodeClass and BrowseName */
    if(!(refTarget->head.nodeClass & ctx->nodeClassMask) ||
       !UA_QualifiedName_equal(&ctx->browseName, &refTarget->head.browseName)) {
        UA_NODESTORE_RELEASE(ctx->server, refTarget);
        return NULL;
    }

    UA_NODESTORE_RELEASE(ctx->server, refTarget);

    /* Copy the child NodeId and return a sentinel value */
    UA_NodeId origId = UA_NodePointer_toNodeId(t->targetId);
    UA_StatusCode res = UA_NodeId_copy(&origId, ctx->outInstanceNodeId);
    return (res == UA_STATUSCODE_GOOD) ? (void*)0x01 : (void*)0x02;
}

UA_StatusCode
findChildByBrowsename(UA_Server *server, const UA_NodeId parentId,
                      UA_NodeClass nodeClassMask,
                      const UA_Byte refType, const UA_NodeId refTypeId,
                      const UA_QualifiedName *browseName,
                      UA_NodeId *outChildNodeId) {
    /* Begin with HasComponent references only. This is the most common case as
     * a "fast path". If this fails also look for subtypes of HasComponent. */
    UA_Boolean subTypes = false;
    UA_ReferenceTypeSet refTypes = UA_REFTYPESET(refType);

    /* Setup the context */
    struct findChildContext ctx;
    ctx.server = server;
    ctx.browseName = *browseName;
    ctx.browseNameHash = UA_QualifiedName_hash(browseName);
    ctx.nodeClassMask = nodeClassMask;
    ctx.outInstanceNodeId = outChildNodeId;

    /* Get the parent node */
    void *found = NULL;
    const UA_Node *parent;
 get_parent:
    parent = UA_NODESTORE_GET_SELECTIVE(server, &parentId,
                                        UA_NODEATTRIBUTESMASK_NONE,
                                        refTypes, UA_BROWSEDIRECTION_FORWARD);
    if(!parent)
        return UA_STATUSCODE_BADNODEIDUNKNOWN;

    /* Loop over the references to find a match */
    for(size_t i = 0; i < parent->head.referencesSize; i++) {
        UA_NodeReferenceKind *rk = &parent->head.references[i];
        if(rk->isInverse)
            continue;
        if(!UA_ReferenceTypeSet_contains(&refTypes, rk->referenceTypeIndex))
            continue;
        found = UA_NodeReferenceKind_iterate(rk, findChildCallback, &ctx);
        if(found)
            break;
    }

    UA_NODESTORE_RELEASE(server, parent);

    /* Also consider subtypes of for references*/
    if(!found && !subTypes) {
        UA_StatusCode res =
            referenceTypeIndices(server, &refTypeId, &refTypes, true);
        if(res != UA_STATUSCODE_GOOD)
            return res;
        subTypes = true;
        goto get_parent;
    }

    /* Error */
    if(found == (void *)0x02)
        return UA_STATUSCODE_BADOUTOFMEMORY;

    /* Done */
    return (found) ? UA_STATUSCODE_GOOD : UA_STATUSCODE_BADNOTFOUND;
}

static const UA_ExpandedNodeId mandatoryId =
    {{0, UA_NODEIDTYPE_NUMERIC, {UA_NS0ID_MODELLINGRULE_MANDATORY}}, {0, NULL}, 0};

static UA_Boolean
isMandatoryChild(UA_Server *server, const UA_NodeId *childNodeId) {
    /* Get the child with its forward HasModellingRule references */
    const UA_Node *child =
        UA_NODESTORE_GET_SELECTIVE(server, childNodeId, 0,
                                   UA_REFTYPESET(UA_REFERENCETYPEINDEX_HASMODELLINGRULE),
                                   UA_BROWSEDIRECTION_FORWARD);
    if(!child)
        return false;

    /* Look for the reference making the child mandatory */
    UA_Boolean found = false;
    for(size_t i = 0; i < child->head.referencesSize; ++i) {
        UA_NodeReferenceKind *rk = &child->head.references[i];
        if(rk->referenceTypeIndex != UA_REFERENCETYPEINDEX_HASMODELLINGRULE)
            continue;
        if(rk->isInverse)
            continue;

        if(UA_NodeReferenceKind_findTarget(rk, &mandatoryId)) {
            found = true;
            break;
        }
    }

    UA_NODESTORE_RELEASE(server, child);
    return found;
}

#define UA_MAX_NODE_INSTANTIATION_DEPTH 64

static UA_StatusCode
beginChildInstantiation(UA_Server *server,
                        const UA_NodeId *destinationNodeId,
                        const UA_NodeId *sourceNodeId) {
    UA_Session *session = currentSession(server);
    if(server->nodeInstantiationDepth >= UA_MAX_NODE_INSTANTIATION_DEPTH) {
        UA_LOG_WARNING_SESSION(server->config.logging, session,
                               "AddNode (%N): Recursive child instantiation "
                               "exceeded the maximum depth %u while copying %N",
                               *destinationNodeId,
                               UA_MAX_NODE_INSTANTIATION_DEPTH, *sourceNodeId);
        return UA_STATUSCODE_BADTYPEDEFINITIONINVALID;
    }

    server->nodeInstantiationDepth++;
    return UA_STATUSCODE_GOOD;
}

static void
endChildInstantiation(UA_Server *server) {
    UA_assert(server->nodeInstantiationDepth > 0);
    server->nodeInstantiationDepth--;
}

static UA_StatusCode
copyChildren(UA_Server *server,
             const UA_NodeId *source, UA_NodeClass sourceClass, const UA_NodeId *destination);

static void
addReferenceItem(UA_Server *server, UA_Session *session,
                 const UA_AddReferencesItem *item, UA_StatusCode *retval);

UA_StatusCode
addRefWithSession(UA_Server *server, UA_Session *session, const UA_NodeId *sourceId,
                  const UA_NodeId *referenceTypeId, const UA_NodeId *targetId,
                  UA_Boolean forward) {
    UA_AddReferencesItem ref_item;
    UA_AddReferencesItem_init(&ref_item);
    ref_item.sourceNodeId = *sourceId;
    ref_item.referenceTypeId = *referenceTypeId;
    ref_item.isForward = forward;
    ref_item.targetNodeId.nodeId = *targetId;

    UA_StatusCode retval = UA_STATUSCODE_GOOD;
    addReferenceItem(server, session, &ref_item, &retval);
    return retval;
}

UA_StatusCode
addRef(UA_Server *server, const UA_NodeId sourceId,
       const UA_NodeId referenceTypeId, const UA_NodeId targetId,
       UA_Boolean forward) {
    return addRefWithSession(server, &server->adminSession, &sourceId,
                             &referenceTypeId, &targetId, forward);
}

static UA_StatusCode
addInterfaceChildren(UA_Server *server, const UA_NodeId *nodeId) {
    /* Get the hierarchy of the type and all its supertypes */
    UA_NodeId *hierarchy = NULL;
    size_t hierarchySize = 0;
    UA_StatusCode retval = getAllInterfaces(server, nodeId, &hierarchy, &hierarchySize);
    if(retval != UA_STATUSCODE_GOOD)
        return retval;

    /* Copy members of the type and supertypes (and instantiate them) */
    for(size_t i = 0; i < hierarchySize; ++i) {
        retval = copyChildren(server, &hierarchy[i], UA_NODECLASS_OBJECTTYPE, nodeId);
        if(retval != UA_STATUSCODE_GOOD) {
            UA_Array_delete(hierarchy, hierarchySize, &UA_TYPES[UA_TYPES_NODEID]);
            return retval;
        }
    }

    for(size_t i = 0; i < hierarchySize; ++i) {
        UA_NodeId refId = UA_NS0ID(HASINTERFACE);
        retval = addRef(server, *nodeId, refId, hierarchy[i], true);

        /* Don't add the original HasInterface reference to ObjectType sub nodes */
        if(retval == UA_STATUSCODE_BADDUPLICATEREFERENCENOTALLOWED) {
            retval = UA_STATUSCODE_GOOD;
        } else if(retval != UA_STATUSCODE_GOOD) {
            break;
        }
    }

    UA_Array_delete(hierarchy, hierarchySize, &UA_TYPES[UA_TYPES_NODEID]);
    return retval;
}

typedef enum {
    DELETE_CHECK,    /* Validate without running destructors */
    DELETE_NORMAL,
    DELETE_ROLLBACK  /* Discard an unfinished root and skip locked children */
} DeleteMode;

static UA_StatusCode
deleteNodeInternal(UA_Server *server, UA_NodeId nodeId, UA_Boolean deleteReferences,
                   DeleteMode mode);

static UA_StatusCode
copyChildNode(UA_Server *server,
              const UA_NodeId *destinationNodeId,
              const UA_ReferenceDescription *rd) {
    UA_Session *session = currentSession(server);
    /* This creates a new logical node from an instance declaration. It is not
     * an editable replacement of the source node, so runtime associations such
     * as attached MonitoredItems must not be copied. */
    const UA_Node *source = UA_NODESTORE_GET(server, &rd->nodeId.nodeId);
    if(!source)
        return UA_STATUSCODE_BADNODEIDUNKNOWN;

    UA_Node *node = UA_NODESTORE_NEW(server, source->head.nodeClass);
    if(!node) {
        UA_NODESTORE_RELEASE(server, source);
        return UA_STATUSCODE_BADOUTOFMEMORY;
    }

    UA_StatusCode res = UA_Node_copy(source, node);
    UA_NODESTORE_RELEASE(server, source);
    if(res != UA_STATUSCODE_GOOD) {
        UA_NODESTORE_DELETE(server, node);
        return res;
    }

    /* Remove the context of the copied node */
    node->head.context = NULL;
    node->head.constructed = false;
    node->head.lockMask = 0; /* New instances start unlocked */
#ifdef UA_ENABLE_RBAC
    /* The new instance child starts without explicit RolePermissions (falls
     * back to the namespace defaults). Keeping the copied permissionIndex
     * would reference the shared entry without adjusting its refCount. */
    node->head.permissionIndex = UA_PERMISSION_INDEX_INVALID;
#endif

    /* The value source callbacks are copied by default. But we don't want
     * to keep it here. UA_Node_copy stores the value of an external source
     * as an internal value, which overwrites the external notifications. So
     * the internal notifications are cleared for both. */
    if(node->head.nodeClass == UA_NODECLASS_VARIABLE ||
       node->head.nodeClass == UA_NODECLASS_VARIABLETYPE) {
        if(node->variableNode.valueSourceType == UA_VALUESOURCETYPE_INTERNAL ||
           node->variableNode.valueSourceType == UA_VALUESOURCETYPE_EXTERNAL) {
            memset(&node->variableNode.valueSource.internal.notifications, 0,
                   sizeof(UA_ValueSourceNotifications));
        } else {
            memset(&node->variableNode.valueSource.callback, 0,
                   sizeof(UA_CallbackValueSource));

        }
        node->variableNode.valueSourceType = UA_VALUESOURCETYPE_INTERNAL;
    }

    /* Reset the NodeId (random numeric id will be assigned in the nodestore) */
    UA_NodeId_clear(&node->head.nodeId);
    node->head.nodeId.namespaceIndex = destinationNodeId->namespaceIndex;
    if(server->config.nodeLifecycle &&
       server->config.nodeLifecycle->generateChildNodeId) {
        UA_SESSION_CALLBACK(server,
            res = server->config.nodeLifecycle->
                generateChildNodeId(server, &session->sessionId, session->context,
                                    &rd->nodeId.nodeId, destinationNodeId,
                                    &rd->referenceTypeId, &node->head.nodeId));
        if(res != UA_STATUSCODE_GOOD) {
            UA_NODESTORE_DELETE(server, node);
            return res;
        }
    }

    /* Remove references, they are re-created from scratch in
     * addnode_finish. For now we keep all the modelling rule references and
     * delete all others. */

    /* TODO: Be more clever in removing references that are re-added during
     * addnode_finish. That way, we can call addnode_finish also on children
     * that were manually added by the user during addnode_begin and
     * addnode_finish. */
    const UA_NodeId nodeId_typesFolder = UA_NS0ID(TYPESFOLDER);
    const UA_ReferenceTypeSet reftypes_aggregates =
        UA_REFTYPESET(UA_REFERENCETYPEINDEX_AGGREGATES);
    UA_ReferenceTypeSet reftypes_skipped =
        UA_REFTYPESET(UA_REFERENCETYPEINDEX_HASINTERFACE);
    if(server->config.modellingRulesOnInstances ||
       isNodeInTree(server, destinationNodeId,
                    &nodeId_typesFolder, &reftypes_aggregates)) {
        /* hasModellingRule-reference is required (configured or node in an
         * instance declaration) */
        UA_ReferenceTypeSet_add(&reftypes_skipped,
                                UA_REFERENCETYPEINDEX_HASMODELLINGRULE);
    }
    UA_Node_deleteReferencesSubset(node, &reftypes_skipped);

    /* Add the node to the nodestore */
    res = getNodeOwnerIndex(server, destinationNodeId, &node->head.ownerIndex);
    if(res != UA_STATUSCODE_GOOD) {
        UA_NODESTORE_DELETE(server, node);
        return res;
    }

    UA_NodeId newNodeId = UA_NODEID_NULL;
    res = insertNode(server, node, &newNodeId);
    /* node = NULL; The pointer is no longer valid */
    if(res != UA_STATUSCODE_GOOD)
        return res;

    /* Add the node references */
    res = addNode_addRefs(server, &newNodeId, destinationNodeId,
                          &rd->referenceTypeId, &rd->typeDefinition.nodeId);
    if(res != UA_STATUSCODE_GOOD)
        goto errout;

    res = callEarlyConstructors(server, &newNodeId);
    if(res != UA_STATUSCODE_GOOD)
        goto errout;

    if(rd->nodeClass == UA_NODECLASS_VARIABLE) {
        res = checkSetIsDynamicVariable(server, &newNodeId);
        if(res != UA_STATUSCODE_GOOD)
            goto errout;
    }

    /* For the new child, recursively copy the members of the original. No
     * typechecking is performed here. Assuming that the original is
     * consistent. */
    res = copyChildren(server, &rd->nodeId.nodeId, rd->nodeClass, &newNodeId);
    if(res != UA_STATUSCODE_GOOD)
        goto errout;

    /* Check if its a dynamic variable, add all type and/or interface
     * children and call the constructor */
    res = addNode_finish(server, &newNodeId);
    if(res != UA_STATUSCODE_GOOD)
        goto errout;

 errout:
    /* Clean up */
    if(res != UA_STATUSCODE_GOOD)
        deleteNodeInternal(server, newNodeId, true, DELETE_ROLLBACK);
    UA_NodeId_clear(&newNodeId);
    return res;
}

static UA_StatusCode
instantiateNewChild(UA_Server *server, const UA_NodeId *parent,
                    const UA_ReferenceDescription *child) {
    UA_StatusCode res = beginChildInstantiation(server, parent, &child->nodeId.nodeId);
    if(res != UA_STATUSCODE_GOOD)
        return res;
    res = copyChildNode(server, parent, child);
    endChildInstantiation(server);
    return res;
}

static UA_StatusCode
instantiateDeclaredChild(UA_Server *server,
                         const UA_NodeId *destinationNodeId,
                         const UA_ReferenceDescription *rd) {
    UA_Session *session = currentSession(server);
    /* Is the child mandatory? If not, ask callback whether child should be instantiated.
     * If not, skip. */
    if(!isMandatoryChild(server, &rd->nodeId.nodeId)) {
        if(!server->config.nodeLifecycle ||
           !server->config.nodeLifecycle->createOptionalChild)
            return UA_STATUSCODE_GOOD;
        UA_Boolean createChild;
        UA_SESSION_CALLBACK(server,
            createChild = server->config.nodeLifecycle->
                createOptionalChild(server, &session->sessionId, session->context,
                                    &rd->nodeId.nodeId, destinationNodeId, &rd->referenceTypeId));
        if(!createChild)
            return UA_STATUSCODE_GOOD;
    }

    /* By default a Method instance is a reference to the ObjectType
     * declaration. Servers that need per-instance Method state can request a
     * native copy instead. */
    if(rd->nodeClass == UA_NODECLASS_METHOD &&
       !server->config.copyMethodsOnInstances) {
        UA_AddReferencesItem newItem;
        UA_AddReferencesItem_init(&newItem);
        newItem.sourceNodeId = *destinationNodeId;
        newItem.referenceTypeId = rd->referenceTypeId;
        newItem.isForward = true;
        newItem.targetNodeId = rd->nodeId;
        newItem.targetNodeClass = UA_NODECLASS_METHOD;
        UA_StatusCode retval;
        addReferenceItem(server, session, &newItem, &retval);
        return retval;
    }
    return instantiateNewChild(server, destinationNodeId, rd);
}

static UA_StatusCode
instantiateMethodChild(UA_Server *server, const UA_NodeId *parent,
                       const UA_ReferenceDescription *child) {
    if(child->nodeClass == UA_NODECLASS_VARIABLE) {
        const UA_NodeId hasProperty = UA_NS0ID(HASPROPERTY);
        if(UA_NodeId_equal(&child->referenceTypeId, &hasProperty)) {
            const UA_QualifiedName input = UA_QUALIFIEDNAME(0, "InputArguments");
            const UA_QualifiedName output = UA_QUALIFIEDNAME(0, "OutputArguments");
            /* The signature is copied even when it has no ModellingRule. */
            if(UA_QualifiedName_equal(&child->browseName, &input) ||
               UA_QualifiedName_equal(&child->browseName, &output))
                return instantiateNewChild(server, parent, child);

            /* Other properties are shared with the Method declaration. */
            return addRefWithSession(server, currentSession(server), parent, &child->referenceTypeId,
                                     &child->nodeId.nodeId, true);
        }

        /* Includes HasOptionalInputArgumentDescription and its subtypes. */
        const UA_NodeId description = UA_NS0ID(HASARGUMENTDESCRIPTION);
        if(isNodeInTree_singleRef(server, &child->referenceTypeId, &description,
                                  UA_REFERENCETYPEINDEX_HASSUBTYPE))
            return instantiateNewChild(server, parent, child);
    }
    return instantiateDeclaredChild(server, parent, child);
}

/* Instantiate missing children and complete those already present on the destination. */
static UA_StatusCode
copyChildren(UA_Server *server,
             const UA_NodeId *source, UA_NodeClass sourceClass, const UA_NodeId *destination) {
    /* Browse to get all children of the source */
    UA_BrowseDescription bd;
    UA_BrowseDescription_init(&bd);
    bd.nodeId = *source;
    bd.referenceTypeId = UA_NS0ID(AGGREGATES);
    bd.includeSubtypes = true;
    bd.browseDirection = UA_BROWSEDIRECTION_FORWARD;
    bd.nodeClassMask = UA_NODECLASS_OBJECT | UA_NODECLASS_VARIABLE | UA_NODECLASS_METHOD;
    bd.resultMask = UA_BROWSERESULTMASK_REFERENCETYPEID | UA_BROWSERESULTMASK_NODECLASS |
        UA_BROWSERESULTMASK_BROWSENAME | UA_BROWSERESULTMASK_TYPEDEFINITION;

    UA_BrowseResult br = browseAll(server, &bd);
    if(br.statusCode != UA_STATUSCODE_GOOD)
        return br.statusCode;

    UA_StatusCode retval = UA_STATUSCODE_GOOD;
    for(size_t i = 0; i < br.referencesSize; ++i) {
        UA_ReferenceDescription *rd = &br.references[i];
        UA_NodeId existing = UA_NODEID_NULL;
        retval = findChildByBrowsename(server, *destination,
                                       (UA_NodeClass)bd.nodeClassMask,
                                       UA_REFERENCETYPEINDEX_AGGREGATES, bd.referenceTypeId,
                                       &rd->browseName, &existing);
        if(retval == UA_STATUSCODE_BADNOTFOUND) {
            if(sourceClass == UA_NODECLASS_METHOD)
                retval = instantiateMethodChild(server, destination, rd);
            else
                retval = instantiateDeclaredChild(server, destination, rd);
        } else if(retval == UA_STATUSCODE_GOOD &&
                  (rd->nodeClass == UA_NODECLASS_VARIABLE ||
                   rd->nodeClass == UA_NODECLASS_OBJECT)) {
            retval = beginChildInstantiation(server, destination, &rd->nodeId.nodeId);
            if(retval == UA_STATUSCODE_GOOD) {
                retval = copyChildren(server, &rd->nodeId.nodeId, rd->nodeClass, &existing);
                endChildInstantiation(server);
            }
        }
        UA_NodeId_clear(&existing);
        if(retval != UA_STATUSCODE_GOOD)
            break;
    }

    UA_BrowseResult_clear(&br);
    return retval;
}

static UA_StatusCode
addTypeChildren(UA_Server *server,
                const UA_NodeId *nodeId, const UA_NodeId *typeId) {
    /* Get the hierarchy of the type and all its supertypes */
    UA_NodeId *hierarchy = NULL;
    size_t hierarchySize = 0;
    UA_StatusCode retval =
        getTypeAndInterfaceHierarchy(server, typeId, true,
                                     &hierarchy, &hierarchySize);
    if(retval != UA_STATUSCODE_GOOD)
        return retval;

    /* Copy members of the type and supertypes (and instantiate them) */
    for(size_t i = 0; i < hierarchySize; ++i) {
        /* The hierarchy contains type and interface declarations. */
        retval = copyChildren(server, &hierarchy[i], UA_NODECLASS_UNSPECIFIED, nodeId);
        if(retval != UA_STATUSCODE_GOOD)
            break;
    }

    UA_Array_delete(hierarchy, hierarchySize, &UA_TYPES[UA_TYPES_NODEID]);
    return retval;
}

/************/
/* Add Node */
/************/

static const UA_NodeId hasSubtype = {0, UA_NODEIDTYPE_NUMERIC, {UA_NS0ID_HASSUBTYPE}};

UA_StatusCode
addNode_addRefs(UA_Server *server, const UA_NodeId *nodeId,
                const UA_NodeId *parentNodeId, const UA_NodeId *referenceTypeId,
                const UA_NodeId *typeDefinitionId) {
    UA_Session *session = currentSession(server);
    /* Parent validation and reference creation use the NodeClass and NodeId. */
    const UA_Node *type = NULL;
    const UA_Node *node =
        UA_NODESTORE_GET_SELECTIVE(server, nodeId,
                                   UA_NODEATTRIBUTESMASK_NODECLASS | UA_NODEATTRIBUTESMASK_NODEID,
                                   UA_REFERENCETYPESET_NONE, UA_BROWSEDIRECTION_INVALID);
    if(!node)
        return UA_STATUSCODE_BADNODEIDUNKNOWN;

    /* Use the typeDefinition as parent for type-nodes */
    const UA_NodeHead *head = &node->head;
    if(head->nodeClass == UA_NODECLASS_VARIABLETYPE ||
       head->nodeClass == UA_NODECLASS_OBJECTTYPE ||
       head->nodeClass == UA_NODECLASS_REFERENCETYPE ||
       head->nodeClass == UA_NODECLASS_DATATYPE) {
        if(UA_NodeId_equal(referenceTypeId, &UA_NODEID_NULL))
            referenceTypeId = &hasSubtype;
        UA_NodeClass parentNodeClass;
        if(getNodeClass(server, parentNodeId, &parentNodeClass, NULL) == UA_STATUSCODE_GOOD &&
           parentNodeClass == head->nodeClass)
            typeDefinitionId = parentNodeId;
    }

    UA_StatusCode retval;
    /* Make sure newly created node does not have itself as parent */
    if(UA_NodeId_equal(nodeId, parentNodeId)) {
        logAddNode(server, nodeId,
                   "A node cannot have itself as parent");
        retval = UA_STATUSCODE_BADINVALIDARGUMENT;
        goto cleanup;
    }


    /* Check parent reference. Objects may have no parent. */
    retval = checkParentReference(server, head, parentNodeId, referenceTypeId);
    if(retval != UA_STATUSCODE_GOOD) {
        logAddNode(server, nodeId,
                   "The parent reference is invalid");
        goto cleanup;
    }

    /* Replace empty typeDefinition with the most permissive default */
    if((head->nodeClass == UA_NODECLASS_VARIABLE ||
        head->nodeClass == UA_NODECLASS_OBJECT) &&
       UA_NodeId_isNull(typeDefinitionId)) {
        logAddNode(server, nodeId,
                   "No TypeDefinition. Use the default "
                   "TypeDefinition for the Variable/Object");
        if(head->nodeClass == UA_NODECLASS_VARIABLE)
            typeDefinitionId = &baseDataVariableType;
        else
            typeDefinitionId = &baseObjectType;
    }

    /* Get the node type. There must be a typedefinition for variables, objects
     * and type-nodes. See the above checks. */
    if(!UA_NodeId_isNull(typeDefinitionId)) {
        /* Get the type node */
        type = UA_NODESTORE_GET_SELECTIVE(server, typeDefinitionId,
                                         UA_NODEATTRIBUTESMASK_NODECLASS | UA_NODEATTRIBUTESMASK_ISABSTRACT,
                                         UA_REFERENCETYPESET_NONE, UA_BROWSEDIRECTION_INVALID);
        if(!type) {
            UA_LOG_INFO_SESSION(server->config.logging, session,
                                "AddNode (%N): Node type %N not found ",
                                *nodeId, *typeDefinitionId);
            retval = UA_STATUSCODE_BADTYPEDEFINITIONINVALID;
            goto cleanup;
        }

        UA_Boolean typeOk = false;
        const UA_NodeHead *typeHead = &type->head;
        switch(head->nodeClass) {
            case UA_NODECLASS_DATATYPE:
                typeOk = typeHead->nodeClass == UA_NODECLASS_DATATYPE;
                break;
            case UA_NODECLASS_METHOD:
                typeOk = typeHead->nodeClass == UA_NODECLASS_METHOD;
                break;
            case UA_NODECLASS_OBJECT:
            case UA_NODECLASS_OBJECTTYPE:
                typeOk = typeHead->nodeClass == UA_NODECLASS_OBJECTTYPE;
                break;
            case UA_NODECLASS_REFERENCETYPE:
                typeOk = typeHead->nodeClass == UA_NODECLASS_REFERENCETYPE;
                break;
            case UA_NODECLASS_VARIABLE:
            case UA_NODECLASS_VARIABLETYPE:
                typeOk = typeHead->nodeClass == UA_NODECLASS_VARIABLETYPE;
                break;
            case UA_NODECLASS_VIEW:
                typeOk = typeHead->nodeClass == UA_NODECLASS_VIEW;
                break;
            default:
                typeOk = false;
        }
        if(!typeOk) {
            logAddNode(server, nodeId,
                       "Type does not match the NodeClass");
            retval = UA_STATUSCODE_BADTYPEDEFINITIONINVALID;
            goto cleanup;
        }

        /* See if the type has the correct node class. For type-nodes, we know
         * that type has the same nodeClass from checkParentReference. */
        if(head->nodeClass == UA_NODECLASS_VARIABLE &&
           type->variableTypeNode.isAbstract) {
            /* Get subtypes of the parent reference types */
            UA_ReferenceTypeSet refTypes1, refTypes2;
            retval |= referenceTypeIndices(server, &parentReferences[0], &refTypes1, true);
            retval |= referenceTypeIndices(server, &parentReferences[1], &refTypes2, true);
            UA_ReferenceTypeSet refTypes = UA_ReferenceTypeSet_union(refTypes1, refTypes2);
            if(retval != UA_STATUSCODE_GOOD)
                goto cleanup;

            /* Abstract variable is allowed if parent is a children of a
             * base data variable. An abstract variable may be part of an
             * object type which again is below BaseObjectType.
             * When the parent is not set (e.g. generated namespace code where
             * the parent reference is non-hierarchical), we skip the check. */
            const UA_NodeId variableTypes = UA_NS0ID(BASEDATAVARIABLETYPE);
            const UA_NodeId objectTypes = UA_NS0ID(BASEOBJECTTYPE);
            if(!UA_NodeId_isNull(parentNodeId) &&
               !isNodeInTree(server, parentNodeId, &variableTypes, &refTypes) &&
               !isNodeInTree(server, parentNodeId, &objectTypes, &refTypes)) {
                logAddNode(server, nodeId,
                           "Type of variable node must be a "
                           "VariableType and cannot be abstract");
                retval = UA_STATUSCODE_BADTYPEDEFINITIONINVALID;
                goto cleanup;
            }
        }

        if(head->nodeClass == UA_NODECLASS_OBJECT &&
           type->objectTypeNode.isAbstract) {
            /* Get subtypes of the parent reference types */
            UA_ReferenceTypeSet refTypes1, refTypes2;
            retval |= referenceTypeIndices(server, &parentReferences[0], &refTypes1, true);
            retval |= referenceTypeIndices(server, &parentReferences[1], &refTypes2, true);
            UA_ReferenceTypeSet refTypes = UA_ReferenceTypeSet_union(refTypes1, refTypes2);
            if(retval != UA_STATUSCODE_GOOD)
                goto cleanup;


            /* Object node created of an abstract ObjectType. Only allowed if
             * within BaseObjectType folder, or if it's an event (subType of
             * BaseEventType), or if the parent is not set (e.g. generated
             * namespace code where the parent reference is
             * non-hierarchical). */
            const UA_NodeId objectTypes = UA_NS0ID(BASEOBJECTTYPE);
            UA_Boolean isInBaseObjectType =
                isNodeInTree(server, parentNodeId, &objectTypes, &refTypes);

            if(!isInBaseObjectType && !UA_NodeId_isNull(parentNodeId)) {
                logAddNode(server, nodeId,
                           "Type of ObjectNode must be ObjectType and not be abstract");
                retval = UA_STATUSCODE_BADTYPEDEFINITIONINVALID;
                goto cleanup;
            }
        }
    }

    /* Add reference to the parent */
    if(!UA_NodeId_isNull(parentNodeId)) {
        if(UA_NodeId_isNull(referenceTypeId)) {
            logAddNode(server, nodeId,
                       "Reference to parent cannot be null");
            retval = UA_STATUSCODE_BADTYPEDEFINITIONINVALID;
            goto cleanup;
        }

        retval = addRefWithSession(server, session, &head->nodeId, referenceTypeId,
                                   parentNodeId, false);
        if(retval != UA_STATUSCODE_GOOD) {
            logAddNode(server, nodeId,
                       "Adding reference to parent failed");
            goto cleanup;
        }
    }

    /* Add a hasTypeDefinition reference */
    if(head->nodeClass == UA_NODECLASS_VARIABLE ||
       head->nodeClass == UA_NODECLASS_OBJECT) {
        UA_assert(type != NULL); /* see above */
        retval = addRefWithSession(server, session, &head->nodeId, &hasTypeDefinition,
                                   typeDefinitionId, true);
        if(retval != UA_STATUSCODE_GOOD) {
            logAddNode(server, nodeId,
                       "Adding a reference to the type definition failed");
        }
    }

 cleanup:
    UA_NODESTORE_RELEASE(server, node);
    if(type)
        UA_NODESTORE_RELEASE(server, type);
    return retval;
}

/* Optional node-management hooks share the admin and null-session rules. */
#define CHECK_NODE_CHANGE(server, session, hook, item, allowed) do {             \
    (allowed) = ((session) != &(server)->nullSession);                          \
    if((allowed) && (session) != &(server)->adminSession &&                     \
       (server)->config.accessControl.hook)                                     \
        UA_SESSION_CALLBACK(server, (allowed) = (server)->config.accessControl. \
            hook(server, &(server)->config.accessControl, &(session)->sessionId,\
                 (session)->context, item));                                    \
} while(0)

/* Create the node and add it to the nodestore. But don't typecheck and add
 * references so far */
UA_StatusCode
addNode_raw(UA_Server *server, void *nodeContext,
            const UA_AddNodesItem *item, UA_NodeId *outNewNodeId) {
    UA_Session *session = currentSession(server);
    UA_LOCK_ASSERT(&server->serviceMutex);

    UA_Boolean allowed;
    CHECK_NODE_CHANGE(server, session, allowAddNode, item, allowed);
    if(!allowed) {
        return UA_STATUSCODE_BADUSERACCESSDENIED;
    }

    /* Check the NamespaceIndex */
    if(item->requestedNewNodeId.nodeId.namespaceIndex >= server->namespacesSize) {
        UA_LOG_INFO_SESSION(server->config.logging, session,
                            "AddNode (%N): Namespace invalid",
                            item->requestedNewNodeId.nodeId);
        return UA_STATUSCODE_BADNODEIDINVALID;
    }

    if(item->nodeAttributes.encoding != UA_EXTENSIONOBJECT_DECODED &&
       item->nodeAttributes.encoding != UA_EXTENSIONOBJECT_DECODED_NODELETE) {
        UA_LOG_INFO_SESSION(server->config.logging, session,
                            "AddNode (%N): Node attributes invalid",
                            item->requestedNewNodeId.nodeId);
        return UA_STATUSCODE_BADINTERNALERROR;
    }

    /* The NodeClass must be one of the defined classes. Otherwise the
     * nodestore cannot allocate the node and would report BadOutOfMemory. */
    switch(item->nodeClass) {
    case UA_NODECLASS_OBJECT:
    case UA_NODECLASS_VARIABLE:
    case UA_NODECLASS_METHOD:
    case UA_NODECLASS_OBJECTTYPE:
    case UA_NODECLASS_VARIABLETYPE:
    case UA_NODECLASS_REFERENCETYPE:
    case UA_NODECLASS_DATATYPE:
    case UA_NODECLASS_VIEW:
        break;
    default:
        UA_LOG_INFO_SESSION(server->config.logging, session,
                            "AddNode (%N): NodeClass invalid",
                            item->requestedNewNodeId.nodeId);
        return UA_STATUSCODE_BADNODECLASSINVALID;
    }

    /* Create a Node */
    UA_Node *node = UA_NODESTORE_NEW(server, item->nodeClass);
    if(!node) {
        UA_LOG_INFO_SESSION(server->config.logging, session,
                            "AddNode: Could not create a node "
                            "in the nodestore");
        return UA_STATUSCODE_BADOUTOFMEMORY;
    }

    UA_NodeId tmpOutId = UA_NODEID_NULL;

    /* Fill the node attributes. If an error occurs, the memory in the node is
     * cleaned up inside UA_NODESTORE_DELETE. */
    node->head.context = nodeContext;
    UA_StatusCode retval =
        UA_NodeId_copy(&item->requestedNewNodeId.nodeId, &node->head.nodeId);
    if(retval != UA_STATUSCODE_GOOD)
        goto create_error;

    retval = UA_QualifiedName_copy(&item->browseName, &node->head.browseName);
    if(retval != UA_STATUSCODE_GOOD)
        goto create_error;

    retval = UA_Node_setAttributes(node, item->nodeAttributes.content.decoded.data,
                                   item->nodeAttributes.content.decoded.type);
    if(retval != UA_STATUSCODE_GOOD)
        goto create_error;

    /* Store the initial value with its declared enum type. */
    if(node->head.nodeClass == UA_NODECLASS_VARIABLE ||
       node->head.nodeClass == UA_NODECLASS_VARIABLETYPE) {
        UA_VariableNode *vn = &node->variableNode;
        adjustInitialEnumValue(server, &vn->valueSource.internal.value.value, &vn->dataType);
    }

    /* Create a current source timestamp for values that don't have any */
    if(node->head.nodeClass == UA_NODECLASS_VARIABLE) {
        UA_VariableNode *vn = &node->variableNode;
        if(vn->valueSourceType == UA_VALUESOURCETYPE_INTERNAL &&
           !vn->valueSource.internal.value.hasSourceTimestamp) {
            UA_EventLoop *el = server->config.eventLoop;
            vn->valueSource.internal.value.sourceTimestamp = el->dateTime_now(el);
            vn->valueSource.internal.value.hasSourceTimestamp = true;
        }
    }

    node->head.ownerIndex = server->currentOwner;

    /* Add the node to the Nodestore */
    if(!outNewNodeId)
        outNewNodeId = &tmpOutId;
    retval = insertNode(server, node, outNewNodeId);
    if(retval != UA_STATUSCODE_GOOD) {
        UA_LOG_INFO_SESSION(server->config.logging, session,
                            "AddNode (%N): Could not add the new node "
                            "to the Nodestore with status %s",
                            item->requestedNewNodeId.nodeId,
                            UA_StatusCode_name(retval));
        return retval;
    }

    if(outNewNodeId == &tmpOutId)
        UA_NodeId_clear(&tmpOutId);

    return UA_STATUSCODE_GOOD;

create_error:
    UA_LOG_INFO_SESSION(server->config.logging, session,
                        "AddNode (%N): Could not create node "
                        "with status %s", node->head.nodeId,
                        UA_StatusCode_name(retval));
    UA_NODESTORE_DELETE(server, node);
    return retval;
}

/* Check if we got a valid browse name for the new node. For object nodes the
 * BrowseName may only be null if the parent type has a
 * 'DefaultInstanceBrowseName' property. */
static UA_StatusCode
checkSetBrowseName(UA_Server *server, UA_AddNodesItem *item) {
    /* If the object node already has a browse name we are done here. */
    if(!UA_QualifiedName_isNull(&item->browseName))
        return UA_STATUSCODE_GOOD;

    /* Nodes other than Objects must have a BrowseName */
    if(item->nodeClass != UA_NODECLASS_OBJECT)
        return UA_STATUSCODE_BADBROWSENAMEINVALID;

    /* At this point we have an object with an empty browse name. Check the type
     * node if it has a DefaultInstanceBrowseName property. */
    UA_Variant defaultBrowseName;
    UA_StatusCode retval =
        readObjectProperty(server, item->typeDefinition.nodeId,
                           UA_QUALIFIEDNAME(0, "DefaultInstanceBrowseName"), &defaultBrowseName);
    if(retval != UA_STATUSCODE_GOOD)
        return UA_STATUSCODE_BADBROWSENAMEINVALID;

    if(UA_Variant_hasScalarType(&defaultBrowseName, &UA_TYPES[UA_TYPES_QUALIFIEDNAME])) {
        item->browseName = *(UA_QualifiedName*)defaultBrowseName.data;
        UA_QualifiedName_init((UA_QualifiedName*)defaultBrowseName.data);
    } else {
        retval = UA_STATUSCODE_BADBROWSENAMEINVALID;
    }

    UA_Variant_clear(&defaultBrowseName);
    return retval;
}

/* Prepare the node, then add it to the nodestore */
static UA_StatusCode
Operation_addNode_begin(UA_Server *server, void *nodeContext,
                        const UA_AddNodesItem *item, const UA_NodeId *parentNodeId,
                        const UA_NodeId *referenceTypeId, UA_NodeId *outNewNodeId) {
    /* Create a temporary NodeId if none is returned */
    UA_NodeId newId;
    if(!outNewNodeId) {
        UA_NodeId_init(&newId);
        outNewNodeId = &newId;
    }

    /* Set the BrowsenName before adding to the Nodestore. The BrowseName is
     * immutable afterwards. */
    UA_Boolean noBrowseName = UA_QualifiedName_isNull(&item->browseName);
    UA_StatusCode retval =
        checkSetBrowseName(server, (UA_AddNodesItem*)(uintptr_t)item);
    if(retval != UA_STATUSCODE_GOOD)
        return retval;

    /* Create the node and add it to the nodestore */
    retval = addNode_raw(server, nodeContext, item, outNewNodeId);
    if(retval != UA_STATUSCODE_GOOD)
        goto cleanup;

    retval = addNode_prepare(server, outNewNodeId, parentNodeId,
                             referenceTypeId, &item->typeDefinition.nodeId);
    if(retval != UA_STATUSCODE_GOOD || outNewNodeId == &newId)
        UA_NodeId_clear(outNewNodeId);

 cleanup:
    if(noBrowseName)
        UA_QualifiedName_clear((UA_QualifiedName*)(uintptr_t)&item->browseName);
    return retval;
}

UA_StatusCode
addNode_prepare(UA_Server *server, const UA_NodeId *nodeId,
                const UA_NodeId *parentNodeId, const UA_NodeId *referenceTypeId,
                const UA_NodeId *typeDefinitionId) {
    UA_LOCK_ASSERT(&server->serviceMutex);
    UA_StatusCode retval = addNode_addRefs(server, nodeId, parentNodeId,
                                           referenceTypeId, typeDefinitionId);
    if(retval == UA_STATUSCODE_GOOD)
        retval = callEarlyConstructors(server, nodeId);
    if(retval != UA_STATUSCODE_GOOD)
        deleteNodeInternal(server, *nodeId, true, DELETE_ROLLBACK);
    return retval;
}

/* Construct children first */
static UA_StatusCode
recursiveCallConstructors(UA_Server *server,
                          const UA_NodeId *nodeId, const UA_Node *type) {
    UA_Session *session = currentSession(server);
    UA_LOCK_ASSERT(&server->serviceMutex);

    /* Browse the children */
    UA_BrowseDescription bd;
    UA_BrowseDescription_init(&bd);
    bd.nodeId = *nodeId;
    bd.referenceTypeId = UA_NS0ID(AGGREGATES);
    bd.includeSubtypes = true;
    bd.browseDirection = UA_BROWSEDIRECTION_FORWARD;

    UA_BrowseResult br = browseAll(server, &bd);
    if(br.statusCode != UA_STATUSCODE_GOOD)
        return br.statusCode;

    /* Call the constructor for every unconstructed child node */
    UA_StatusCode retval = UA_STATUSCODE_GOOD;
    for(size_t i = 0; i < br.referencesSize; ++i) {
        UA_ReferenceDescription *rd = &br.references[i];
        if(!UA_ExpandedNodeId_isLocal(&rd->nodeId))
            continue;
        /* The constructed flag, the NodeClass and the HasTypeDefinition
         * reference (for getNodeType) are used. */
        const UA_Node *target =
            UA_NODESTORE_GET_SELECTIVE(server, &rd->nodeId.nodeId, UA_NODEATTRIBUTESMASK_NODECLASS,
                                       UA_REFTYPESET(UA_REFERENCETYPEINDEX_HASTYPEDEFINITION),
                                       UA_BROWSEDIRECTION_FORWARD);
        if(!target)
            continue;
        if(target->head.constructed) {
            UA_NODESTORE_RELEASE(server, target);
            continue;
        }

        /* Only lifecycle state is used from the child type. */
        const UA_Node *targetType = NULL;
        if(target->head.nodeClass == UA_NODECLASS_VARIABLE ||
           target->head.nodeClass == UA_NODECLASS_OBJECT) {
            targetType = getNodeType(server, &target->head, UA_NODEATTRIBUTESMASK_NODEID,
                                     UA_REFERENCETYPESET_NONE,
                                     UA_BROWSEDIRECTION_INVALID);
            if(!targetType) {
                UA_NODESTORE_RELEASE(server, target);
                retval = UA_STATUSCODE_BADTYPEDEFINITIONINVALID;
                break;
            }
        }

        UA_NODESTORE_RELEASE(server, target);
        retval = recursiveCallConstructors(server, &rd->nodeId.nodeId, targetType);

        if(targetType)
            UA_NODESTORE_RELEASE(server, targetType);
        if(retval != UA_STATUSCODE_GOOD)
            break;
    }

    UA_BrowseResult_clear(&br);

    /* If a child could not be constructed or the node is already constructed */
    if(retval != UA_STATUSCODE_GOOD)
        return retval;

    /* Get the node context and class */
    void *context = NULL;
    UA_NodeClass nodeClass;
    retval = getNodeClass(server, nodeId, &nodeClass, &context);
    if(retval != UA_STATUSCODE_GOOD)
        return retval;

    /* Call the global constructor */
    if(server->config.nodeLifecycle &&
       server->config.nodeLifecycle->constructor) {
        UA_SESSION_CALLBACK(server,
            retval = server->config.nodeLifecycle->
                constructor(server, &session->sessionId,
                            session->context, nodeId, &context));
        if(retval != UA_STATUSCODE_GOOD)
            return retval;
    }

    /* Call the local (per-type) constructor */
    const UA_NodeTypeLifecycle *lifecycle = NULL;
    if(type && nodeClass == UA_NODECLASS_OBJECT)
        lifecycle = &type->objectTypeNode.lifecycle;
    else if(type && nodeClass == UA_NODECLASS_VARIABLE)
        lifecycle = &type->variableTypeNode.lifecycle;
    if(lifecycle && lifecycle->constructor) {
        UA_SESSION_CALLBACK(server,
            retval = lifecycle->constructor(server, &session->sessionId,
                                            session->context, &type->head.nodeId,
                                            type->head.context, nodeId, &context));
        if(retval != UA_STATUSCODE_GOOD)
            goto global_destructor;
    }

    /* Set the context *and* mark the node as constructed */
    retval = editNode(server, nodeId,
                      0, UA_REFERENCETYPESET_NONE, UA_BROWSEDIRECTION_INVALID,
                      setConstructedNodeContext, context);
    if(retval != UA_STATUSCODE_GOOD)
        goto local_destructor;

    /* All good, return */
    return retval;

    /* Fail. Call the destructors. */
  local_destructor:
    if(lifecycle && lifecycle->destructor) {
        UA_SESSION_CALLBACK(server,
            lifecycle->destructor(server, &session->sessionId, session->context,
                                  &type->head.nodeId, type->head.context, nodeId, &context));
    }

  global_destructor:
    if(server->config.nodeLifecycle && server->config.nodeLifecycle->destructor) {
        UA_SESSION_CALLBACK(server,
            server->config.nodeLifecycle->destructor(server, &session->sessionId,
                                                     session->context, nodeId, context));
    }
    return retval;
}

/* Add new ReferenceType to the subtypes bitfield */
static UA_StatusCode
addReferenceTypeSubtype(UA_Node *node, void *context) {
    node->referenceTypeNode.subTypes =
        UA_ReferenceTypeSet_union(node->referenceTypeNode.subTypes,
                                  *(UA_ReferenceTypeSet*)context);
    return UA_STATUSCODE_GOOD;
}

static UA_StatusCode
setReferenceTypeSubtypes(UA_Server *server, const UA_ReferenceTypeNode *node) {
    /* Get the ReferenceTypes upwards in the hierarchy */
    size_t parentsSize = 0;
    UA_ExpandedNodeId *parents = NULL;
    UA_ReferenceTypeSet reftypes_subtype = UA_REFTYPESET(UA_REFERENCETYPEINDEX_HASSUBTYPE);
    UA_StatusCode res =
        browseRecursive(server, 1, &node->head.nodeId, UA_BROWSEDIRECTION_INVERSE,
                        &reftypes_subtype, UA_NODECLASS_UNSPECIFIED,
                        false, &parentsSize, &parents);
    if(res != UA_STATUSCODE_GOOD)
        return res;

    /* Add the ReferenceTypeIndex of this node */
    const UA_ReferenceTypeSet *newRefSet = &node->subTypes;
    for(size_t i = 0; i < parentsSize; i++) {
        editNode(server, &parents[i].nodeId,
                 0, UA_REFERENCETYPESET_NONE, UA_BROWSEDIRECTION_INVALID,
                 addReferenceTypeSubtype, (void*)(uintptr_t)newRefSet);
    }

    UA_Array_delete(parents, parentsSize, &UA_TYPES[UA_TYPES_EXPANDEDNODEID]);
    return UA_STATUSCODE_GOOD;
}

static UA_StatusCode
setVariableNodeDynamic(UA_Server *server, const UA_NodeId *nodeId,
                       UA_Boolean isDynamic) {
    UA_Node *node =
        UA_NODESTORE_GET_EDIT_SELECTIVE(server, nodeId, UA_NODEATTRIBUTESMASK_NODECLASS,
                                        UA_REFERENCETYPESET_NONE,
                                        UA_BROWSEDIRECTION_INVALID);
    if(!node)
        return UA_STATUSCODE_BADNODEIDINVALID;
    UA_StatusCode res = UA_STATUSCODE_GOOD;
    if(node->head.nodeClass == UA_NODECLASS_VARIABLE)
        ((UA_VariableNode*)node)->isDynamic = isDynamic;
    else
        res = UA_STATUSCODE_BADINTERNALERROR;
    UA_NODESTORE_RELEASE(server, node);
    return res;
}

static UA_StatusCode
checkSetIsDynamicVariable(UA_Server *server, const UA_NodeId *nodeId) {
    /* Get all hierarchical reference types */
    UA_ReferenceTypeSet reftypes_hierarchical;
    UA_ReferenceTypeSet_init(&reftypes_hierarchical);
    UA_NodeId hierarchicalRefs = UA_NS0ID(HIERARCHICALREFERENCES);
    UA_StatusCode res =
        referenceTypeIndices(server, &hierarchicalRefs, &reftypes_hierarchical, true);
    if(res != UA_STATUSCODE_GOOD)
        return res;

    /* Is the variable under the server object? */
    UA_NodeId serverNodeId = UA_NS0ID(SERVER);
    if(isNodeInTree(server, nodeId, &serverNodeId, &reftypes_hierarchical))
        return UA_STATUSCODE_GOOD;

    /* Is the variable in the type hierarchy? */
    UA_NodeId typesNodeId = UA_NS0ID(TYPESFOLDER);
    if(isNodeInTree(server, nodeId, &typesNodeId, &reftypes_hierarchical))
        return UA_STATUSCODE_GOOD;

    /* Is the variable a property of a method node (InputArguments /
     * OutputArguments)? */
    UA_BrowseDescription bd;
    UA_BrowseDescription_init(&bd);
    bd.nodeId = *nodeId;
    bd.browseDirection = UA_BROWSEDIRECTION_INVERSE;
    bd.referenceTypeId = UA_NS0ID(HASPROPERTY);
    bd.includeSubtypes = false;
    bd.nodeClassMask = UA_NODECLASS_METHOD;
    UA_BrowseResult br = browseAll(server, &bd);
    UA_Boolean hasParentMethod = (br.referencesSize > 0);
    UA_BrowseResult_clear(&br);
    if(hasParentMethod)
        return UA_STATUSCODE_GOOD;

    /* Set the variable to "dynamic" */
    return setVariableNodeDynamic(server, nodeId, true);
}

UA_StatusCode
UA_Server_setVariableNodeDynamic(UA_Server *server, const UA_NodeId nodeId,
                                 UA_Boolean isDynamic) {
    lockServer(server);
    UA_StatusCode res = setVariableNodeDynamic(server, &nodeId, isDynamic);
    unlockServer(server);
    return res;
}

/* Children, references, type-checking, constructors. */
UA_StatusCode
addNode_finish(UA_Server *server, const UA_NodeId *nodeId) {
    UA_Session *session = currentSession(server);
    /* Get the node */
    const UA_Node *type = NULL;
    const UA_Node *node = UA_NODESTORE_GET(server, nodeId);
    if(!node)
        return UA_STATUSCODE_BADNODEIDUNKNOWN;

    /* Set the ReferenceTypesSet of subtypes in the ReferenceTypeNode */
    UA_StatusCode retval = UA_STATUSCODE_GOOD;
    if(node->head.nodeClass == UA_NODECLASS_REFERENCETYPE) {
        retval = setReferenceTypeSubtypes(server, &node->referenceTypeNode);
        if(retval != UA_STATUSCODE_GOOD)
            goto cleanup;
    }

    /* Check NodeClass for 'hasSubtype'. UA_NODECLASS_VARIABLE not allowed
     * to have subtype */
    if(node->head.nodeClass == UA_NODECLASS_VARIABLE) {
        for(size_t i = 0; i < node->head.referencesSize; i++) {
            if(node->head.references[i].referenceTypeIndex ==
               UA_REFERENCETYPEINDEX_HASSUBTYPE) {
                UA_LOG_INFO_SESSION(server->config.logging, session,
                                    "AddNode (%N): Variable not allowed "
                                    "to have HasSubType reference",
                                    node->head.nodeId);
                retval = UA_STATUSCODE_BADREFERENCENOTALLOWED;
                goto cleanup;
            }
        }
    }

    /* Set variables to dynamic (source and server timestamps are meaningful) if
     * they fulfill some conditions. (Do this before replacing the default value
     * in a VariableNode. So that the sourceTimestamp is set in the Write service.) */
    if(node->head.nodeClass == UA_NODECLASS_VARIABLE) {
        retval = checkSetIsDynamicVariable(server, nodeId);
        if(retval != UA_STATUSCODE_GOOD)
            goto cleanup;
    }

    /* Type checking and construction use attributes and lifecycle state.
     * Child instantiation browses the type independently. */
    if(node->head.nodeClass == UA_NODECLASS_VARIABLE ||
       node->head.nodeClass == UA_NODECLASS_VARIABLETYPE ||
       node->head.nodeClass == UA_NODECLASS_OBJECT) {
        type = getNodeType(server, &node->head, ~(UA_UInt32)0,
                           UA_REFERENCETYPESET_NONE, UA_BROWSEDIRECTION_INVALID);
        if(!type) {
            if(server->bootstrapNS0)
                goto constructor;
            logAddNode(server, &node->head.nodeId,
                       "Node type not found");
            retval = UA_STATUSCODE_BADTYPEDEFINITIONINVALID;
            goto cleanup;
        }
    }

    /* Initialize and typecheck the variable */
    if(node->head.nodeClass == UA_NODECLASS_VARIABLE ||
       node->head.nodeClass == UA_NODECLASS_VARIABLETYPE) {
        /* Use attributes from the type. The value and value constraints are the
         * same for the variable and variabletype attribute structs. */
        UA_Boolean valueDeferred = false;
        retval = useVariableTypeAttributes(server,
                                           &node->variableNode,
                                           &type->variableTypeNode,
                                           &valueDeferred);
        if(retval != UA_STATUSCODE_GOOD) {
            UA_LOG_INFO_SESSION(server->config.logging, session,
                                "AddNode (%N): Using attributes for from "
                                "the variable type failed with error code %s",
                                node->head.nodeId, UA_StatusCode_name(retval));
            goto cleanup;
        }

        /* Get a new pointer to the node. It might have been updated in the
         * background due to a 'Write' operation inside
         * useVariableTypeAttributes. */
        UA_NODESTORE_RELEASE(server, node);
        node = UA_NODESTORE_GET(server, nodeId);
        if(!node || (node->head.nodeClass != UA_NODECLASS_VARIABLE &&
                     node->head.nodeClass != UA_NODECLASS_VARIABLETYPE)) {
            retval = UA_STATUSCODE_BADINTERNALERROR;
            goto cleanup;
        }

        /* Check if all attributes hold the constraints of the type now. The initial
         * attributes must type-check. The constructor might change the attributes
         * again. Then, the changes are type-checked by the normal write service. */
        retval = typeCheckVariableNode(server, &node->variableNode,
                                       &type->variableTypeNode, valueDeferred);
        if(retval != UA_STATUSCODE_GOOD) {
            UA_LOG_INFO_SESSION(server->config.logging, session,
                                "AddNode (%N): Type-checking failed with error code %s",
                                node->head.nodeId, UA_StatusCode_name(retval));
            goto cleanup;
        }
    }

    /* Add (mandatory) child nodes from the type definition */
    if(node->head.nodeClass == UA_NODECLASS_VARIABLE ||
       node->head.nodeClass == UA_NODECLASS_OBJECT) {
        retval = addTypeChildren(server, nodeId, &type->head.nodeId);
        if(retval != UA_STATUSCODE_GOOD) {
            UA_LOG_INFO_SESSION(server->config.logging, session,
                                "AddNode (%N): Adding child nodes "
                                "failed with error code %s",
                                node->head.nodeId, UA_StatusCode_name(retval));
            goto cleanup;
        }
    }

    /* Add (mandatory) child nodes from the HasInterface references */
    if(node->head.nodeClass == UA_NODECLASS_OBJECT) {
        retval = addInterfaceChildren(server, nodeId);
        if(retval != UA_STATUSCODE_GOOD) {
            UA_LOG_INFO_SESSION(server->config.logging, session,
                                "AddNode (%N): Adding child nodes "
                                "interface failed with error code %s",
                                node->head.nodeId, UA_StatusCode_name(retval));
            goto cleanup;
        }
    }

    /* Call the constructor(s) */
 constructor:
    if(!node->head.constructed)
        retval = recursiveCallConstructors(server, nodeId, type);
    if(retval != UA_STATUSCODE_GOOD) {
        UA_LOG_INFO_SESSION(server->config.logging, session,
                            "AddNode (%N): Calling the node constructor(s) "
                            "failed with error code %s",
                            node->head.nodeId, UA_StatusCode_name(retval));
    }

 cleanup:
    UA_NODESTORE_RELEASE(server, node);
    if(type)
        UA_NODESTORE_RELEASE(server, type);
    return retval;
}

static void
Operation_addNode(UA_Server *server,
                  const void *context /* void *nodeContext */,
                  const void *request /* UA_AddNodesItem */,
                  void *response /* UA_AddNodesResult */) {
    void *nodeContext = (void*)(uintptr_t)context;
    const UA_AddNodesItem *item = (const UA_AddNodesItem*)request;
    UA_AddNodesResult *result = (UA_AddNodesResult*)response;
    beginModelChange(server);
    result->statusCode = Operation_addNode_begin(server, nodeContext, item,
                                                 &item->parentNodeId.nodeId,
                                                 &item->referenceTypeId,
                                                 &result->addedNodeId);
    if(result->statusCode == UA_STATUSCODE_GOOD) {
        result->statusCode = addNode_finish(server, &result->addedNodeId);
        if(result->statusCode == UA_STATUSCODE_GOOD)
            recordModelChangeEvent(server, &result->addedNodeId,
                                   UA_MODELCHANGESTRUCTUREVERBMASK_NODEADDED);
        else {
            deleteNodeInternal(server, result->addedNodeId, true, DELETE_ROLLBACK);
            UA_NodeId_clear(&result->addedNodeId);
        }
    }
    endModelChange(server);
}

UA_Boolean
Service_AddNodes(UA_Server *server,
                 const void *request_, void *response_) {
    const UA_AddNodesRequest *request = (const UA_AddNodesRequest*)request_;
    UA_AddNodesResponse *response = (UA_AddNodesResponse*)response_;
    UA_Session *session = getServiceSession(server, &response->responseHeader.serviceResult);
    if(!session)
        return true;
    UA_LOG_DEBUG_SESSION(server->config.logging, session, "Processing AddNodesRequest");

    if(server->config.maxNodesPerNodeManagement != 0 &&
       request->nodesToAddSize > server->config.maxNodesPerNodeManagement) {
        response->responseHeader.serviceResult = UA_STATUSCODE_BADTOOMANYOPERATIONS;
        return true;
    }

    response->responseHeader.serviceResult =
        processServiceOperations(server, Operation_addNode, NULL,
                                 &request->nodesToAddSize,
                                 &UA_TYPES[UA_TYPES_ADDNODESITEM],
                                 &response->resultsSize,
                                 &UA_TYPES[UA_TYPES_ADDNODESRESULT]);
#ifdef UA_ENABLE_AUDITING
    UA_Boolean done = (response->responseHeader.serviceResult == UA_STATUSCODE_GOOD);
    auditAddNodesEvent(server, session->channel, session, done,
                       request->nodesToAddSize, request->nodesToAdd);
#endif
    return true;
}

UA_StatusCode
addNode(UA_Server *server, const UA_NodeClass nodeClass, const UA_NodeId requestedNewNodeId,
        const UA_NodeId parentNodeId, const UA_NodeId referenceTypeId,
        const UA_QualifiedName browseName, const UA_NodeId typeDefinition,
        const void *attr, const UA_DataType *attributeType,
        void *nodeContext, UA_NodeId *outNewNodeId) {
    UA_LOCK_ASSERT(&server->serviceMutex);

    /* Create the AddNodesItem */
    UA_AddNodesItem item;
    UA_AddNodesItem_init(&item);
    item.nodeClass = nodeClass;
    item.requestedNewNodeId.nodeId = requestedNewNodeId;
    item.browseName = browseName;
    item.parentNodeId.nodeId = parentNodeId;
    item.referenceTypeId = referenceTypeId;
    item.typeDefinition.nodeId = typeDefinition;
    UA_ExtensionObject_setValueNoDelete(&item.nodeAttributes,
                                        (void*)(uintptr_t)attr, attributeType);

    /* Call the normal addnodes service */
    UA_AddNodesResult result;
    UA_AddNodesResult_init(&result);
    if(getServiceSession(server, &result.statusCode))
        Operation_addNode(server, nodeContext, &item, &result);
    if(outNewNodeId)
        *outNewNodeId = result.addedNodeId;
    else
        UA_NodeId_clear(&result.addedNodeId);
    return result.statusCode;
}

static UA_StatusCode
__Server_addNode(UA_Server *server, const UA_NodeClass nodeClass,
                    const UA_NodeId *requestedNewNodeId,
                    const UA_NodeId *parentNodeId,
                    const UA_NodeId *referenceTypeId,
                    const UA_QualifiedName browseName,
                    const UA_NodeId *typeDefinition,
                    const UA_NodeAttributes *attr,
                    const UA_DataType *attributeType,
                    void *nodeContext, UA_NodeId *outNewNodeId) {
    lockServer(server);
    UA_StatusCode reval =
        addNode(server, nodeClass, *requestedNewNodeId, *parentNodeId,
                *referenceTypeId, browseName, *typeDefinition, attr,
                attributeType, nodeContext, outNewNodeId);
    unlockServer(server);
    return reval;
}

UA_StatusCode
UA_Server_addVariableNode(UA_Server *server, const UA_NodeId requestedNewNodeId,
                          const UA_NodeId parentNodeId, const UA_NodeId referenceTypeId,
                          const UA_QualifiedName browseName, const UA_NodeId typeDefinition,
                          const UA_VariableAttributes attr, void *nodeContext,
                          UA_NodeId *outNewNodeId) {
    return __Server_addNode(server, UA_NODECLASS_VARIABLE, &requestedNewNodeId,
                            &parentNodeId, &referenceTypeId, browseName,
                            &typeDefinition, (const UA_NodeAttributes*)&attr,
                            &UA_TYPES[UA_TYPES_VARIABLEATTRIBUTES],
                            nodeContext, outNewNodeId);
}

UA_StatusCode
UA_Server_addVariableTypeNode(UA_Server *server, const UA_NodeId requestedNewNodeId,
                              const UA_NodeId parentNodeId, const UA_NodeId referenceTypeId,
                              const UA_QualifiedName browseName, const UA_NodeId typeDefinition,
                              const UA_VariableTypeAttributes attr, void *nodeContext,
                              UA_NodeId *outNewNodeId) {
    return __Server_addNode(server, UA_NODECLASS_VARIABLETYPE,
                            &requestedNewNodeId, &parentNodeId, &referenceTypeId,
                            browseName, &typeDefinition,
                            (const UA_NodeAttributes*)&attr,
                            &UA_TYPES[UA_TYPES_VARIABLETYPEATTRIBUTES],
                            nodeContext, outNewNodeId);
}

UA_StatusCode
UA_Server_addObjectNode(UA_Server *server, const UA_NodeId requestedNewNodeId,
                        const UA_NodeId parentNodeId, const UA_NodeId referenceTypeId,
                        const UA_QualifiedName browseName, const UA_NodeId typeDefinition,
                        const UA_ObjectAttributes attr, void *nodeContext,
                        UA_NodeId *outNewNodeId) {
    return __Server_addNode(server, UA_NODECLASS_OBJECT, &requestedNewNodeId,
                            &parentNodeId, &referenceTypeId, browseName,
                            &typeDefinition, (const UA_NodeAttributes*)&attr,
                            &UA_TYPES[UA_TYPES_OBJECTATTRIBUTES],
                            nodeContext, outNewNodeId);
}

UA_StatusCode
UA_Server_addObjectTypeNode(UA_Server *server, const UA_NodeId requestedNewNodeId,
                            const UA_NodeId parentNodeId, const UA_NodeId referenceTypeId,
                            const UA_QualifiedName browseName, const UA_ObjectTypeAttributes attr,
                            void *nodeContext, UA_NodeId *outNewNodeId) {
    return __Server_addNode(server, UA_NODECLASS_OBJECTTYPE, &requestedNewNodeId,
                            &parentNodeId, &referenceTypeId, browseName,
                            &UA_NODEID_NULL, (const UA_NodeAttributes*)&attr,
                            &UA_TYPES[UA_TYPES_OBJECTTYPEATTRIBUTES],
                            nodeContext, outNewNodeId);
}

UA_StatusCode
UA_Server_addViewNode(UA_Server *server, const UA_NodeId requestedNewNodeId,
                      const UA_NodeId parentNodeId, const UA_NodeId referenceTypeId,
                      const UA_QualifiedName browseName, const UA_ViewAttributes attr,
                      void *nodeContext, UA_NodeId *outNewNodeId) {
    return __Server_addNode(server, UA_NODECLASS_VIEW, &requestedNewNodeId,
                            &parentNodeId, &referenceTypeId, browseName,
                            &UA_NODEID_NULL, (const UA_NodeAttributes*)&attr,
                            &UA_TYPES[UA_TYPES_VIEWATTRIBUTES],
                            nodeContext, outNewNodeId);
}

UA_StatusCode
UA_Server_addReferenceTypeNode(UA_Server *server, const UA_NodeId requestedNewNodeId,
                               const UA_NodeId parentNodeId, const UA_NodeId referenceTypeId,
                               const UA_QualifiedName browseName,
                               const UA_ReferenceTypeAttributes attr, void *nodeContext,
                               UA_NodeId *outNewNodeId) {
    return __Server_addNode(server, UA_NODECLASS_REFERENCETYPE,
                            &requestedNewNodeId, &parentNodeId, &referenceTypeId,
                            browseName, &UA_NODEID_NULL,
                            (const UA_NodeAttributes*)&attr,
                            &UA_TYPES[UA_TYPES_REFERENCETYPEATTRIBUTES],
                            nodeContext, outNewNodeId);
}

UA_StatusCode
UA_Server_addDataTypeNode(UA_Server *server, const UA_NodeId requestedNewNodeId,
                          const UA_NodeId parentNodeId, const UA_NodeId referenceTypeId,
                          const UA_QualifiedName browseName, const UA_DataTypeAttributes attr,
                          void *nodeContext, UA_NodeId *outNewNodeId) {
    return __Server_addNode(server, UA_NODECLASS_DATATYPE, &requestedNewNodeId,
                            &parentNodeId, &referenceTypeId, browseName,
                            &UA_NODEID_NULL, (const UA_NodeAttributes*)&attr,
                            &UA_TYPES[UA_TYPES_DATATYPEATTRIBUTES],
                            nodeContext, outNewNodeId);
}

UA_StatusCode
addNode_begin(UA_Server *server, const UA_NodeClass nodeClass,
              const UA_NodeId requestedNewNodeId, const UA_NodeId parentNodeId,
              const UA_NodeId referenceTypeId, const UA_QualifiedName browseName,
              const UA_NodeId typeDefinition, const void *attr,
              const UA_DataType *attributeType, void *nodeContext,
              UA_NodeId *outNewNodeId) {
    UA_AddNodesItem item;
    UA_AddNodesItem_init(&item);
    item.nodeClass = nodeClass;
    item.requestedNewNodeId.nodeId = requestedNewNodeId;
    item.browseName = browseName;
    item.typeDefinition.nodeId = typeDefinition;
    UA_ExtensionObject_setValueNoDelete(&item.nodeAttributes,
                                        (void*)(uintptr_t)attr, attributeType);
    UA_StatusCode res;
    if(!getServiceSession(server, &res))
        return res;
    return Operation_addNode_begin(server, nodeContext, &item,
                                   &parentNodeId, &referenceTypeId, outNewNodeId);
}

UA_StatusCode
UA_Server_addNode_begin(UA_Server *server, const UA_NodeClass nodeClass,
                        const UA_NodeId requestedNewNodeId, const UA_NodeId parentNodeId,
                        const UA_NodeId referenceTypeId, const UA_QualifiedName browseName,
                        const UA_NodeId typeDefinition, const void *attr,
                        const UA_DataType *attributeType, void *nodeContext,
                        UA_NodeId *outNewNodeId) {
    lockServer(server);
    UA_StatusCode res =
        addNode_begin(server, nodeClass, requestedNewNodeId, parentNodeId,
                      referenceTypeId, browseName, typeDefinition, attr,
                      attributeType, nodeContext, outNewNodeId);
    unlockServer(server);
    return res;
}

UA_StatusCode
UA_Server_addNode_finish(UA_Server *server, const UA_NodeId nodeId) {
    lockServer(server);
    beginModelChange(server);
    UA_StatusCode retval;
    if(getServiceSession(server, &retval))
        retval = addNode_finish(server, &nodeId);
    if(retval == UA_STATUSCODE_GOOD)
        recordModelChangeEvent(server, &nodeId,
                          UA_MODELCHANGESTRUCTUREVERBMASK_NODEADDED);
    endModelChange(server);
    unlockServer(server);
    return retval;
}

/****************/
/* Delete Nodes */
/****************/

static void
deleteReferenceItem(UA_Server *server, UA_Session *session,
                    const UA_DeleteReferencesItem *item, UA_StatusCode *retval,
                    UA_Boolean deletingNode);

struct RemoveIncomingContext {
    UA_Server *server;
    UA_Session *session;
    UA_DeleteReferencesItem *item;
};

static void *
removeIncomingReferencesCallback(void *context, UA_ReferenceTarget *t) {
    struct RemoveIncomingContext *ctx = (struct RemoveIncomingContext *)context;
    if(!UA_NodePointer_isLocal(t->targetId))
        return NULL;
    UA_StatusCode dummy;
    ctx->item->sourceNodeId = UA_NodePointer_toNodeId(t->targetId);
    deleteReferenceItem(ctx->server, ctx->session, ctx->item, &dummy, true);
    return NULL;
}

/* Remove references to this node (in the other nodes) */
static void
removeIncomingReferences(UA_Server *server, UA_Session *session,
                         const UA_NodeHead *head) {
    UA_DeleteReferencesItem item;
    UA_DeleteReferencesItem_init(&item);
    item.targetNodeId.nodeId = head->nodeId;
    item.deleteBidirectional = false;

    struct RemoveIncomingContext ctx;
    ctx.server = server;
    ctx.session = session;
    ctx.item = &item;

    for(size_t i = 0; i < head->referencesSize; ++i) {
        UA_NodeReferenceKind *rk = &head->references[i];
        item.isForward = rk->isInverse;
        item.referenceTypeId =
            *UA_NODESTORE_GETREFERENCETYPEID(server, rk->referenceTypeIndex);
        UA_NodeReferenceKind_iterate(rk, removeIncomingReferencesCallback, &ctx);
    }
}

static void
deconstructNodeSet(UA_Server *server, UA_Session *session,
                   UA_Byte owner, RefTree *refTree) {
    UA_LOCK_ASSERT(&server->serviceMutex);

    /* Deconstruct the nodes based on the RefTree entries, parent nodes first */
    for(size_t i = 0; i < refTree->size; i++) {
        /* The context, the NodeClass and the HasTypeDefinition reference (for
         * getNodeType) are used. */
        const UA_Node *member =
            UA_NODESTORE_GET_SELECTIVE(server, &refTree->targets[i].nodeId,
                                       UA_NODEATTRIBUTESMASK_NODECLASS,
                                       UA_REFTYPESET(UA_REFERENCETYPEINDEX_HASTYPEDEFINITION),
                                       UA_BROWSEDIRECTION_FORWARD);
        if(!member)
            continue;

        if(member->head.ownerIndex != owner) {
            UA_NODESTORE_RELEASE(server, member);
            continue;
        }

        recordModelChangeEvent(server, &refTree->targets[i].nodeId,
                               UA_MODELCHANGESTRUCTUREVERBMASK_NODEDELETED);

        /* The type-level destructor only needs lifecycle state. */
        void *context = member->head.context; /* No longer needed after this function */
        if(member->head.nodeClass == UA_NODECLASS_OBJECT ||
           member->head.nodeClass == UA_NODECLASS_VARIABLE) {
            const UA_Node *type =
                getNodeType(server, &member->head, UA_NODEATTRIBUTESMASK_NODEID,
                            UA_REFERENCETYPESET_NONE, UA_BROWSEDIRECTION_INVALID);
            if(type) {
               /* Get the lifecycle */
               const UA_NodeTypeLifecycle *lifecycle;
               if(member->head.nodeClass == UA_NODECLASS_OBJECT)
                  lifecycle = &type->objectTypeNode.lifecycle;
               else
                  lifecycle = &type->variableTypeNode.lifecycle;

               /* Call the destructor */
               if(lifecycle->destructor) {
                  UA_SESSION_CALLBACK(server,
                      lifecycle->destructor(server,
                                            &session->sessionId, session->context,
                                            &type->head.nodeId, type->head.context,
                                            &refTree->targets[i].nodeId, &context));
               }

               /* Release the type node */
               UA_NODESTORE_RELEASE(server, type);
            }
        }

        /* Call the global destructor */
        if(server->config.nodeLifecycle &&
           server->config.nodeLifecycle->destructor) {
            UA_SESSION_CALLBACK(server,
                server->config.nodeLifecycle->destructor(server, &session->sessionId,
                                                         session->context,
                                                         &refTree->targets[i].nodeId, context));
        }

        /* Release the node. Don't access the node context from here on. */
        UA_NODESTORE_RELEASE(server, member);

        /* Set the constructed flag to false */
        editNode(server, &refTree->targets[i].nodeId,
                 0, UA_REFERENCETYPESET_NONE, UA_BROWSEDIRECTION_INVALID,
                 setDeconstructedNode, &owner);
    }
}

struct DeleteChildrenContext {
    UA_Server *server;
    const UA_ReferenceTypeSet *hierarchRefsSet;
    RefTree *refTree;
    const UA_NodeId *excludedParent;
    UA_Byte owner;
    UA_Boolean rollback;
    UA_StatusCode res;
};

static void *
isSurvivingParent(void *context, UA_ReferenceTarget *t) {
    struct DeleteChildrenContext *ctx = (struct DeleteChildrenContext*)context;
    if(!UA_NodePointer_isLocal(t->targetId))
        return NULL;
    UA_NodeId id = UA_NodePointer_toNodeId(t->targetId);
    if((ctx->refTree && RefTree_containsNodeId(ctx->refTree, &id)) ||
       (ctx->excludedParent && UA_NodeId_equal(ctx->excludedParent, &id)))
        return NULL;
    UA_Byte owner;
    if(getNodeOwnerIndex(ctx->server, &id, &owner) == UA_STATUSCODE_GOOD && owner == ctx->owner)
        return ctx;
    return NULL;
}

static UA_Boolean
hasSurvivingParent(struct DeleteChildrenContext *ctx, const UA_NodeHead *child) {
    for(size_t i = 0; i < child->referencesSize; i++) {
        UA_NodeReferenceKind *rk = &child->references[i];
        if(rk->isInverse && UA_ReferenceTypeSet_contains(ctx->hierarchRefsSet, rk->referenceTypeIndex) &&
           UA_NodeReferenceKind_iterate(rk, isSurvivingParent, ctx))
            return true;
    }
    return false;
}

static void *
deleteChildrenCallback(void *context, UA_ReferenceTarget *t) {
    struct DeleteChildrenContext *ctx = (struct DeleteChildrenContext*)context;

    /* Get the child with its inverse hierarchical references (its parents) */
    const UA_Node *child =
        UA_NODESTORE_GETFROMREF_SELECTIVE(ctx->server, t->targetId, UA_NODEATTRIBUTESMASK_NODEID,
                                          *ctx->hierarchRefsSet,
                                          UA_BROWSEDIRECTION_INVERSE);
    if(!child)
        return NULL;

    if(!(ctx->rollback && nodeHasAnyLock(&child->head, UA_NODELOCK_DELETE)) &&
       child->head.ownerIndex == ctx->owner &&
       !hasSurvivingParent(ctx, &child->head))
        ctx->res = RefTree_addNodeId(ctx->refTree, &child->head.nodeId, NULL);

    UA_NODESTORE_RELEASE(ctx->server, child);
    return (ctx->res == UA_STATUSCODE_GOOD) ? NULL : ctx;
}

/* Add a child once all its same-owner parents are in the deletion set. */
static UA_StatusCode
autoDeleteChildren(struct DeleteChildrenContext *ctx, const UA_NodeHead *head) {
    for(size_t i = 0; i < head->referencesSize; ++i) {
        UA_NodeReferenceKind *rk = &head->references[i];
        if(rk->isInverse || !UA_ReferenceTypeSet_contains(ctx->hierarchRefsSet,
                                                         rk->referenceTypeIndex))
            continue;
        if(UA_NodeReferenceKind_iterate(rk, deleteChildrenCallback, ctx))
            return ctx->res;
    }
    return UA_STATUSCODE_GOOD;
}

static UA_StatusCode
deleteNodeSet(UA_Server *server, UA_Session *session,
              UA_Byte owner, UA_Boolean removeTargetRefs, RefTree *refTree) {
    UA_StatusCode res = UA_STATUSCODE_GOOD;
    /* Delete the nodes based on the RefTree entries */
    for(size_t i = refTree->size; i > 0; --i) {
        const UA_Node *member = UA_NODESTORE_GET(server, &refTree->targets[i-1].nodeId);
        if(!member)
            continue;
        if(member->head.ownerIndex != owner) {
            UA_NODESTORE_RELEASE(server, member);
            continue;
        }
#ifdef UA_ENABLE_RBAC
        /* Release the reference of the deleted node on its shared
         * role-permission entry */
        UA_PermissionIndex permissions = member->head.permissionIndex;
#endif
        /* Everything that dereferences member must happen before the node is
         * released; remove by the RefTree's own NodeId copy afterwards. */
        if(removeTargetRefs)
            removeIncomingReferences(server, session, &member->head);
        UA_NODESTORE_RELEASE(server, member);
        const UA_NodeId *id = &refTree->targets[i-1].nodeId;
        /* The access hook for incoming references can transfer the node. */
        if(removeTargetRefs && session != &server->adminSession &&
           server->config.accessControl.allowDeleteReference) {
            UA_Byte current;
            if(getNodeOwnerIndex(server, id, &current) != UA_STATUSCODE_GOOD || current != owner)
                continue;
        }
        UA_Nodestore *ns = server->config.nodestore;
        UA_StatusCode ret = ns->removeNode(ns, id);
        if(ret == UA_STATUSCODE_GOOD)
            releaseNodeOwner(server, owner);
#ifdef UA_ENABLE_RBAC
        if(ret == UA_STATUSCODE_GOOD)
            decrementRolePermissionsRefCount(server, permissions);
#endif
        if(res == UA_STATUSCODE_GOOD)
            res = ret;
    }
    return res;
}

/* Check the requested root and its descendants in the same traversal. The
 * RefTree grows as we discover children. A missing or transferred driver
 * root leaves the set empty. */
static UA_StatusCode
buildDeleteNodeSet(struct DeleteChildrenContext *ctx, UA_Session *session,
                   const UA_DeleteNodesItem *item, const UA_Driver *driver) {
    UA_Server *server = ctx->server;
    RefTree *tree = ctx->refTree;
    UA_ReferenceTypeSet refs = *ctx->hierarchRefsSet;
    UA_ReferenceTypeSet_add(&refs, UA_REFERENCETYPEINDEX_HASTYPEDEFINITION);
    UA_Boolean shutdown = session == &server->adminSession &&
        server->state == UA_LIFECYCLESTATE_STOPPING;

    UA_DeleteNodesItem current = *item;
    size_t pos = 0;
    do {
        if(pos > 0)
            current.nodeId = tree->targets[pos].nodeId;
        UA_Boolean allowed;
        CHECK_NODE_CHANGE(server, session, allowDeleteNode, &current, allowed);
        if(!allowed)
            return UA_STATUSCODE_BADUSERACCESSDENIED;
        const UA_Node *node = UA_NODESTORE_GET_SELECTIVE(server, &current.nodeId, 0,
                                                         refs, UA_BROWSEDIRECTION_BOTH);
        if(!node) {
            if(pos == 0 && !driver)
                return UA_STATUSCODE_BADNODEIDUNKNOWN;
            continue;
        }

        if(pos == 0) {
            if(driver && nodeOwnerPointer(server, node->head.ownerIndex) != driver) {
                UA_NODESTORE_RELEASE(server, node);
                return UA_STATUSCODE_GOOD;
            }
            /* Access hooks and destructors can detach the driver and remove
             * its last node. Pin the owner until the operation completes. */
            ctx->owner = node->head.ownerIndex;
            retainNodeOwner(server, ctx->owner);
            ctx->rollback = ctx->rollback && !node->head.constructed;
        } else if(node->head.ownerIndex != ctx->owner) {
            /* The access hook transferred the child. Do not follow it. */
            UA_NODESTORE_RELEASE(server, node);
            continue;
        }

        UA_StatusCode res = UA_STATUSCODE_GOOD;
        if(!ctx->rollback && !shutdown && nodeHasAnyLock(&node->head, UA_NODELOCK_DELETE)) {
            res = UA_STATUSCODE_BADNODELETERIGHTS;
        } else if(UA_Node_hasSubTypeOrInstances(&node->head)) {
            UA_LOG_INFO_SESSION(server->config.logging, session,
                                "DeleteNode (%N): Cannot delete a type node with "
                                "active instances or subtypes", current.nodeId);
            res = pos == 0 ? UA_STATUSCODE_BADINTERNALERROR : UA_STATUSCODE_BADINVALIDSTATE;
        } else {
            if(pos == 0)
                res = RefTree_addNodeId(tree, &current.nodeId, NULL);
            if(res == UA_STATUSCODE_GOOD)
                res = autoDeleteChildren(ctx, &node->head);
        }
        UA_NODESTORE_RELEASE(server, node);
        if(res != UA_STATUSCODE_GOOD)
            return res;
    } while(++pos < tree->size);
    return UA_STATUSCODE_GOOD;
}

static UA_StatusCode
deleteNodeOperation_inner(UA_Server *server, UA_Session *session,
                          const UA_DeleteNodesItem *item, DeleteMode mode,
                          const UA_Driver *driver) {
    UA_LOCK_ASSERT(&server->serviceMutex);
    UA_ReferenceTypeSet refs;
    UA_NodeId hr = UA_NS0ID(HIERARCHICALREFERENCES);
    UA_StatusCode res = referenceTypeIndices(server, &hr, &refs, true);
    if(res != UA_STATUSCODE_GOOD)
        return res;
    RefTree tree;
    res = RefTree_init(&tree);
    if(res != UA_STATUSCODE_GOOD)
        return res;

    struct DeleteChildrenContext ctx = {server, &refs, &tree, NULL, UA_NODEOWNER_APPLICATION,
                                        mode == DELETE_ROLLBACK, UA_STATUSCODE_GOOD};
    res = buildDeleteNodeSet(&ctx, session, item, driver);
    if(res == UA_STATUSCODE_GOOD && mode != DELETE_CHECK && tree.size > 0) {
        deconstructNodeSet(server, session, ctx.owner, &tree);
        res = deleteNodeSet(server, session, ctx.owner, item->deleteTargetReferences, &tree);
    }
    releaseNodeOwner(server, ctx.owner);
    RefTree_clear(&tree);
    return res;
}

UA_StatusCode
checkDeleteNode(UA_Server *server, UA_NodeId nodeId, UA_Boolean deleteReferences,
                const UA_Driver *driver) {
    UA_StatusCode res;
    UA_Session *session = getServiceSession(server, &res);
    if(!session)
        return res;
    UA_DeleteNodesItem item = {nodeId, deleteReferences};
    return deleteNodeOperation_inner(server, session, &item, DELETE_CHECK, driver);
}

UA_StatusCode
UA_Server_checkDeleteNode(UA_Server *server, UA_NodeId nodeId, UA_Boolean deleteReferences) {
    lockServer(server);
    UA_StatusCode res = checkDeleteNode(server, nodeId, deleteReferences, NULL);
    unlockServer(server);
    return res;
}

static void
deleteNodeOperation(UA_Server *server,
                    const void *context /* optional owning driver */,
                    const void *request /* UA_DeleteNodesItem */,
                    void *response /* UA_StatusCode */) {
    const UA_DeleteNodesItem *item = (const UA_DeleteNodesItem*)request;
    UA_StatusCode *result = (UA_StatusCode*)response;
    beginModelChange(server);
    *result = deleteNodeOperation_inner(server, currentSession(server), item,
                                        DELETE_NORMAL, (const UA_Driver*)context);
    endModelChange(server);
}

UA_Boolean
Service_DeleteNodes(UA_Server *server,
                    const void *request_, void *response_) {
    const UA_DeleteNodesRequest *request = (const UA_DeleteNodesRequest*)request_;
    UA_DeleteNodesResponse *response = (UA_DeleteNodesResponse*)response_;
    UA_Session *session = getServiceSession(server, &response->responseHeader.serviceResult);
    if(!session)
        return true;
    UA_LOG_DEBUG_SESSION(server->config.logging, session,
                         "Processing DeleteNodesRequest");

    if(server->config.maxNodesPerNodeManagement != 0 &&
       request->nodesToDeleteSize > server->config.maxNodesPerNodeManagement) {
        response->responseHeader.serviceResult = UA_STATUSCODE_BADTOOMANYOPERATIONS;
        return true;
    }

    response->responseHeader.serviceResult =
        processServiceOperations(server, deleteNodeOperation, NULL,
                                 &request->nodesToDeleteSize,
                                 &UA_TYPES[UA_TYPES_DELETENODESITEM],
                                 &response->resultsSize,
                                 &UA_TYPES[UA_TYPES_STATUSCODE]);

#ifdef UA_ENABLE_AUDITING
    UA_Boolean done = (response->responseHeader.serviceResult == UA_STATUSCODE_GOOD);
    auditDeleteNodesEvent(server, session->channel, session, done,
                          request->nodesToDeleteSize, request->nodesToDelete);
#endif
    return true;
}

UA_StatusCode
deleteNodeWithCurrentSession(UA_Server *server, UA_NodeId nodeId,
                             UA_Boolean deleteReferences, const UA_Driver *driver) {
    UA_LOCK_ASSERT(&server->serviceMutex);
    UA_DeleteNodesItem item = {nodeId, deleteReferences};
    UA_StatusCode retval;
    if(getServiceSession(server, &retval))
        deleteNodeOperation(server, driver, &item, &retval);
    return retval;
}

UA_StatusCode
UA_Server_deleteNode(UA_Server *server, const UA_NodeId nodeId,
                     UA_Boolean deleteReferences) {
    lockServer(server);
    UA_StatusCode res = deleteNodeWithCurrentSession(server, nodeId, deleteReferences, NULL);
    unlockServer(server);
    return res;
}

static UA_StatusCode
deleteNodeInternal(UA_Server *server, UA_NodeId nodeId, UA_Boolean deleteReferences,
                   DeleteMode mode) {
    UA_LOCK_ASSERT(&server->serviceMutex);
    UA_DeleteNodesItem item = {nodeId, deleteReferences};
#ifdef UA_ENABLE_SUBSCRIPTIONS_EVENTS
    server->modelChangeSuppressionDepth++;
#endif
    UA_StatusCode retval =
        deleteNodeOperation_inner(server, &server->adminSession, &item, mode, NULL);
#ifdef UA_ENABLE_SUBSCRIPTIONS_EVENTS
    UA_assert(server->modelChangeSuppressionDepth > 0);
    server->modelChangeSuppressionDepth--;
#endif
    return retval;
}

UA_StatusCode
deleteNode(UA_Server *server, const UA_NodeId nodeId,
           UA_Boolean deleteReferences) {
    return deleteNodeInternal(server, nodeId, deleteReferences, DELETE_NORMAL);
}

/******************/
/* Add References */
/******************/

/* Add or delete one reference of a node. The optional nodestore callback
 * spares a nodestore that composes nodes on demand from building the complete
 * reference list. Otherwise use the editable node, restricted to the
 * ReferenceType and direction. */
static UA_StatusCode
editSingleReference(UA_Server *server, const UA_NodeId *nodeId, UA_Byte ri,
                    UA_Boolean forward, const UA_ExpandedNodeId *target,
                    UA_UInt32 nameHash, UA_Boolean add) {
    UA_Nodestore *ns = server->config.nodestore;
    if(ns->editReference) {
        UA_StatusCode res = ns->editReference(ns, nodeId, ri, forward, target,
                                             nameHash, add);
        if(res != UA_STATUSCODE_BADNOTSUPPORTED)
            return res;
    }
    UA_Node *node = UA_NODESTORE_GET_EDIT_SELECTIVE(server, nodeId, 0,
                         UA_REFTYPESET(ri), forward ? UA_BROWSEDIRECTION_FORWARD :
                                                    UA_BROWSEDIRECTION_INVERSE);
    if(!node)
        return UA_STATUSCODE_BADNODEIDUNKNOWN;
    UA_StatusCode res = add ? UA_Node_addReference(node, ri, forward, target, nameHash) :
                             UA_Node_deleteReference(node, ri, forward, target);
    UA_NODESTORE_RELEASE(server, node);
    return res;
}

static void
Operation_addReference_inner(UA_Server *server, UA_Session *session,
                             const UA_AddReferencesItem *item, UA_StatusCode *retval) {
    UA_assert(session);
    UA_LOCK_ASSERT(&server->serviceMutex);
    UA_Boolean firstChanged = false;
    UA_Boolean secondChanged = false;

    UA_Boolean allowed;
    CHECK_NODE_CHANGE(server, session, allowAddReference, item, allowed);
    if(!allowed) {
        *retval = UA_STATUSCODE_BADUSERACCESSDENIED;
        return;
    }

    /* TODO: Currently no expandednodeids are allowed */
    if(item->targetServerUri.length > 0) {
        *retval = UA_STATUSCODE_BADNOTIMPLEMENTED;
        return;
    }

    /* Check the ReferenceType and get the index */
    const UA_Node *refType =
        UA_NODESTORE_GET_SELECTIVE(server, &item->referenceTypeId,
                                   UA_NODEATTRIBUTESMASK_NODECLASS |
                                   UA_NODEATTRIBUTESMASK_ISABSTRACT,
                                   UA_REFERENCETYPESET_NONE, UA_BROWSEDIRECTION_INVALID);
    if(!refType) {
        UA_LOG_DEBUG_SESSION(server->config.logging, session,
                             "Cannot add reference - ReferenceType %N unknown",
                             item->referenceTypeId);
        *retval = UA_STATUSCODE_BADREFERENCETYPEIDINVALID;
        return;
    }
    if(refType->head.nodeClass != UA_NODECLASS_REFERENCETYPE) {
        UA_LOG_DEBUG_SESSION(server->config.logging, session,
                             "Cannot add reference - ReferenceType %N with wrong NodeClass",
                             item->referenceTypeId);
        UA_NODESTORE_RELEASE(server, refType);
        *retval = UA_STATUSCODE_BADREFERENCETYPEIDINVALID;
        return;
    }
    /* References with an abstract ReferenceType cannot be instantiated. */
    if(refType->referenceTypeNode.isAbstract) {
        UA_LOG_DEBUG_SESSION(server->config.logging, session,
                             "Cannot add reference - ReferenceType %N is abstract",
                             item->referenceTypeId);
        UA_NODESTORE_RELEASE(server, refType);
        *retval = UA_STATUSCODE_BADREFERENCENOTALLOWED;
        return;
    }
    UA_Byte refTypeIndex = refType->referenceTypeNode.referenceTypeIndex;
    UA_NODESTORE_RELEASE(server, refType);

    /* Read source/target metadata for validation and target-name hashes.
     * Reference mutation is dispatched separately. Remote targets have no
     * local inverse reference. */
    const UA_Node *targetNode = NULL;
    if(UA_ExpandedNodeId_isLocal(&item->targetNodeId)) {
        /* Local self-references are not supported. Check existence before
         * rejecting them. */
        if(UA_NodeId_equal(&item->targetNodeId.nodeId, &item->sourceNodeId)) {
            const UA_Node *node =
                UA_NODESTORE_GET_SELECTIVE(server, &item->sourceNodeId,
                                           UA_NODEATTRIBUTESMASK_NONE,
                                           UA_REFERENCETYPESET_NONE,
                                           UA_BROWSEDIRECTION_INVALID);
            if(!node) {
                UA_LOG_DEBUG_SESSION(server->config.logging, session,
                                     "Cannot add reference - source/target %N does not exist",
                                     item->sourceNodeId);
                *retval = UA_STATUSCODE_BADSOURCENODEIDINVALID;
                return;
            }
            UA_NODESTORE_RELEASE(server, node);
            UA_LOG_INFO_SESSION(server->config.logging, session,
                                "Cannot add reference - source and target %N are identical",
                                item->targetNodeId.nodeId);
            *retval = UA_STATUSCODE_BADINVALIDSELFREFERENCE;
            return;
        }
        targetNode =
            UA_NODESTORE_GET_SELECTIVE(server, &item->targetNodeId.nodeId,
                                       UA_NODEATTRIBUTESMASK_BROWSENAME |
                                       UA_NODEATTRIBUTESMASK_NODECLASS,
                                       UA_REFERENCETYPESET_NONE, UA_BROWSEDIRECTION_INVALID);
        if(!targetNode) {
            UA_LOG_DEBUG_SESSION(server->config.logging, session,
                                 "Cannot add reference - target %N does not exist",
                                 item->targetNodeId.nodeId);
            *retval = UA_STATUSCODE_BADTARGETNODEIDINVALID;
            return;
        }
        if(item->targetNodeClass != UA_NODECLASS_UNSPECIFIED &&
           item->targetNodeClass != targetNode->head.nodeClass) {
            UA_LOG_DEBUG_SESSION(server->config.logging, session,
                                 "Cannot add reference - target %N has NodeClass %u "
                                 "but request expects %u",
                                 item->targetNodeId.nodeId, (unsigned)targetNode->head.nodeClass,
                                 (unsigned)item->targetNodeClass);
            UA_NODESTORE_RELEASE(server, targetNode);
            *retval = UA_STATUSCODE_BADNODECLASSINVALID;
            return;
        }
    }

    const UA_Node *sourceNode =
        UA_NODESTORE_GET_SELECTIVE(server, &item->sourceNodeId,
                                   UA_NODEATTRIBUTESMASK_BROWSENAME,
                                   UA_REFERENCETYPESET_NONE, UA_BROWSEDIRECTION_INVALID);
    if(!sourceNode) {
        if(targetNode)
            UA_NODESTORE_RELEASE(server, targetNode);
        *retval = UA_STATUSCODE_BADSOURCENODEIDINVALID;
        return;
    }

    /* A cycle of same-driver parents could keep an entire subtree alive
     * after deletion of its last external parent. */
    if(targetNode && sourceNode->head.ownerIndex >= UA_NODEOWNER_FIRSTDRIVER &&
       sourceNode->head.ownerIndex == targetNode->head.ownerIndex) {
        UA_ReferenceTypeSet refs;
        UA_NodeId hr = UA_NS0ID(HIERARCHICALREFERENCES);
        *retval = referenceTypeIndices(server, &hr, &refs, true);
        if(*retval != UA_STATUSCODE_GOOD)
            goto cleanup;
        const UA_NodeId *source = &item->sourceNodeId, *target = &item->targetNodeId.nodeId;
        if(UA_ReferenceTypeSet_contains(&refs, refTypeIndex) &&
           isNodeInTree(server, item->isForward ? source : target,
                        item->isForward ? target : source, &refs)) {
            *retval = UA_STATUSCODE_BADREFERENCENOTALLOWED;
            goto cleanup;
        }
    }

    /* Add the first direction. Use hash 0 for non-local targets where
     * targetNode is NULL (their browse name is not available locally). */
    UA_UInt32 targetNameHash = targetNode ?
        UA_QualifiedName_hash(&targetNode->head.browseName) : 0;
    *retval = editSingleReference(server, &item->sourceNodeId, refTypeIndex, item->isForward,
                                   &item->targetNodeId, targetNameHash, true);
    UA_Boolean firstExisted = false;
    if(*retval == UA_STATUSCODE_BADDUPLICATEREFERENCENOTALLOWED) {
        *retval = UA_STATUSCODE_GOOD;
        firstExisted = true;
    }
    if(*retval != UA_STATUSCODE_GOOD)
        goto cleanup;
    firstChanged = !firstExisted;

    /* Add the second direction */
    if(targetNode) {
        UA_ExpandedNodeId expSourceId;
        UA_ExpandedNodeId_init(&expSourceId);
        expSourceId.nodeId = item->sourceNodeId;
        UA_UInt32 sourceNameHash = UA_QualifiedName_hash(&sourceNode->head.browseName);
        *retval = editSingleReference(server, &item->targetNodeId.nodeId, refTypeIndex, !item->isForward,
                                       &expSourceId, sourceNameHash, true);
        if(*retval == UA_STATUSCODE_GOOD)
            secondChanged = true;

        /* Second direction existed already */
        if(*retval == UA_STATUSCODE_BADDUPLICATEREFERENCENOTALLOWED) {
            /* Set bad result if BOTH directions already existed.
             * But don't delete the reference from source to target. */
            if(!firstExisted)
                *retval = UA_STATUSCODE_GOOD;
            goto cleanup;
        }

        /* Remove the first direction if the second direction failed. Only if
         * it was added here: a reference that existed before stays. */
        if(*retval != UA_STATUSCODE_GOOD && firstChanged) {
            (void)editSingleReference(server, &item->sourceNodeId, refTypeIndex,
                                      item->isForward, &item->targetNodeId, 0, false);
            firstChanged = false;
        }
    }

 cleanup:
    if(*retval == UA_STATUSCODE_GOOD) {
        if(firstChanged)
            recordModelChangeEvent(server, &item->sourceNodeId,
                              UA_MODELCHANGESTRUCTUREVERBMASK_REFERENCEADDED);
        if(secondChanged)
            recordModelChangeEvent(server, &item->targetNodeId.nodeId,
                              UA_MODELCHANGESTRUCTUREVERBMASK_REFERENCEADDED);
    }
    if(targetNode)
        UA_NODESTORE_RELEASE(server, targetNode);
    UA_NODESTORE_RELEASE(server, sourceNode);
}

static void
addReferenceItem(UA_Server *server, UA_Session *session,
                 const UA_AddReferencesItem *item, UA_StatusCode *retval) {
    beginModelChange(server);
    Operation_addReference_inner(server, session, item, retval);
    endModelChange(server);
}

static void
Operation_addReference(UA_Server *server, const void *context,
                       const void *request, void *response) {
    addReferenceItem(server, currentSession(server),
                     (const UA_AddReferencesItem*)request, (UA_StatusCode*)response);
}

UA_Boolean
Service_AddReferences(UA_Server *server,
                      const void *request_, void *response_) {
    const UA_AddReferencesRequest *request = (const UA_AddReferencesRequest*)request_;
    UA_AddReferencesResponse *response = (UA_AddReferencesResponse*)response_;
    UA_Session *session = getServiceSession(server, &response->responseHeader.serviceResult);
    if(!session)
        return true;
    UA_LOG_DEBUG_SESSION(server->config.logging, session,
                         "Processing AddReferencesRequest");

    if(server->config.maxNodesPerNodeManagement != 0 &&
       request->referencesToAddSize > server->config.maxNodesPerNodeManagement) {
        response->responseHeader.serviceResult = UA_STATUSCODE_BADTOOMANYOPERATIONS;
        return true;
    }

    response->responseHeader.serviceResult =
        processServiceOperations(server, Operation_addReference, NULL,
                                 &request->referencesToAddSize,
                                 &UA_TYPES[UA_TYPES_ADDREFERENCESITEM],
                                 &response->resultsSize,
                                 &UA_TYPES[UA_TYPES_STATUSCODE]);
#ifdef UA_ENABLE_AUDITING
    UA_Boolean done = (response->responseHeader.serviceResult == UA_STATUSCODE_GOOD);
    auditAddReferencesEvent(server, session->channel, session, done,
                            request->referencesToAddSize, request->referencesToAdd);
#endif
    return true;
}

UA_StatusCode
addReference(UA_Server *server, const UA_NodeId sourceId,
             const UA_NodeId refTypeId,
             const UA_ExpandedNodeId targetId,
             UA_Boolean isForward) {
    UA_LOCK_ASSERT(&server->serviceMutex);
    UA_AddReferencesItem item;
    UA_AddReferencesItem_init(&item);
    item.sourceNodeId = sourceId;
    item.referenceTypeId = refTypeId;
    item.isForward = isForward;
    item.targetNodeId = targetId;

    UA_StatusCode retval;
    UA_Session *session = getServiceSession(server, &retval);
    if(session)
        addReferenceItem(server, session, &item, &retval);
    return retval;
}

UA_StatusCode
UA_Server_addReference(UA_Server *server, const UA_NodeId sourceId,
                       const UA_NodeId refTypeId,
                       const UA_ExpandedNodeId targetId,
                       UA_Boolean isForward) {
    lockServer(server);
    UA_StatusCode res = addReference(server, sourceId, refTypeId, targetId, isForward);
    unlockServer(server);
    return res;
}

/*********************/
/* Delete References */
/*********************/

/* Driver cleanup follows hierarchical references. Allow reparenting, but
 * never leave a driver-owned child without a path from a driver parent. */
static UA_StatusCode
checkDriverReference(UA_Server *server, const UA_DeleteReferencesItem *item,
                     UA_Byte refTypeIndex) {
    if(!UA_ExpandedNodeId_isLocal(&item->targetNodeId))
        return UA_STATUSCODE_GOOD;
    const UA_NodeId *source = &item->sourceNodeId, *target = &item->targetNodeId.nodeId;
    const UA_NodeId *parent = item->isForward ? source : target;
    const UA_NodeId *child = item->isForward ? target : source;
    UA_Byte owner;
    if(getNodeOwnerIndex(server, parent, &owner) != UA_STATUSCODE_GOOD ||
       owner < UA_NODEOWNER_FIRSTDRIVER)
        return UA_STATUSCODE_GOOD;
    UA_NodeId hr = UA_NS0ID(HIERARCHICALREFERENCES);
    UA_ReferenceTypeSet refs;
    UA_StatusCode res = referenceTypeIndices(server, &hr, &refs, true);
    if(res != UA_STATUSCODE_GOOD || !UA_ReferenceTypeSet_contains(&refs, refTypeIndex))
        return res;
    const UA_Node *node = UA_NODESTORE_GET_SELECTIVE(server, child, 0, refs,
                                                     UA_BROWSEDIRECTION_INVERSE);
    if(!node)
        return UA_STATUSCODE_GOOD;
    if(node->head.ownerIndex == owner) {
        struct DeleteChildrenContext ctx = {server, &refs, NULL, parent, owner,
                                             false, UA_STATUSCODE_GOOD};
        if(!item->deleteBidirectional || !hasSurvivingParent(&ctx, &node->head))
            res = UA_STATUSCODE_BADREFERENCENOTALLOWED;
    }
    UA_NODESTORE_RELEASE(server, node);
    return res;
}

static void
Operation_deleteReference_inner(UA_Server *server, UA_Session *session,
                                const UA_DeleteReferencesItem *item,
                                UA_StatusCode *retval, UA_Boolean deletingNode) {
    UA_LOCK_ASSERT(&server->serviceMutex);

    UA_Boolean allowed;
    CHECK_NODE_CHANGE(server, session, allowDeleteReference, item, allowed);
    if(!allowed) {
        *retval = UA_STATUSCODE_BADUSERACCESSDENIED;
        return;
    }

    /* Check the ReferenceType and get the RefTypeIndex */
    const UA_Node *refType =
        UA_NODESTORE_GET_SELECTIVE(server, &item->referenceTypeId,
                                   UA_NODEATTRIBUTESMASK_NODECLASS,
                                   UA_REFERENCETYPESET_NONE, UA_BROWSEDIRECTION_INVALID);
    if(!refType) {
        *retval = UA_STATUSCODE_BADREFERENCETYPEIDINVALID;
        return;
    }

    if(refType->head.nodeClass != UA_NODECLASS_REFERENCETYPE) {
        UA_NODESTORE_RELEASE(server, refType);
        *retval = UA_STATUSCODE_BADREFERENCETYPEIDINVALID;
        return;
    }

    UA_Byte refTypeIndex = refType->referenceTypeNode.referenceTypeIndex;
    UA_NODESTORE_RELEASE(server, refType);

    // TODO: Check consistency constraints, remove the references.

    if(!deletingNode) {
        *retval = checkDriverReference(server, item, refTypeIndex);
        if(*retval != UA_STATUSCODE_GOOD)
            return;
    }

    /* Delete the reference in this direction */
    *retval = editSingleReference(server, &item->sourceNodeId, refTypeIndex,
                                   item->isForward, &item->targetNodeId, 0, false);
    if(*retval != UA_STATUSCODE_GOOD)
        return;
    recordModelChangeEvent(server, &item->sourceNodeId,
                      UA_MODELCHANGESTRUCTUREVERBMASK_REFERENCEDELETED);

    if(!item->deleteBidirectional || item->targetNodeId.serverIndex != 0)
        return;

    /* Remove the reference in the second direction */
    if(UA_ExpandedNodeId_isLocal(&item->targetNodeId)) {
        UA_ExpandedNodeId target2;
        UA_ExpandedNodeId_init(&target2);
        target2.nodeId = item->sourceNodeId;
        UA_StatusCode second = editSingleReference(server, &item->targetNodeId.nodeId,
                                                   refTypeIndex, !item->isForward,
                                                   &target2, 0, false);
        if(second != UA_STATUSCODE_BADNODEIDUNKNOWN) {
            *retval = second;
            if(second == UA_STATUSCODE_GOOD)
                recordModelChangeEvent(server, &item->targetNodeId.nodeId,
                                  UA_MODELCHANGESTRUCTUREVERBMASK_REFERENCEDELETED);
        }
    }
}

static void
deleteReferenceItem(UA_Server *server, UA_Session *session,
                    const UA_DeleteReferencesItem *item, UA_StatusCode *retval,
                    UA_Boolean deletingNode) {
    beginModelChange(server);
    Operation_deleteReference_inner(server, session, item, retval, deletingNode);
    endModelChange(server);
}

static void
Operation_deleteReference(UA_Server *server, const void *context,
                          const void *request, void *response) {
    deleteReferenceItem(server, currentSession(server),
                        (const UA_DeleteReferencesItem*)request, (UA_StatusCode*)response, false);
}

UA_Boolean
Service_DeleteReferences(UA_Server *server,
                         const void *request_, void *response_) {
    const UA_DeleteReferencesRequest *request = (const UA_DeleteReferencesRequest*)request_;
    UA_DeleteReferencesResponse *response = (UA_DeleteReferencesResponse*)response_;
    UA_Session *session = getServiceSession(server, &response->responseHeader.serviceResult);
    if(!session)
        return true;
    UA_LOG_DEBUG_SESSION(server->config.logging, session,
                         "Processing DeleteReferencesRequest");

    if(server->config.maxNodesPerNodeManagement != 0 &&
       request->referencesToDeleteSize > server->config.maxNodesPerNodeManagement) {
        response->responseHeader.serviceResult = UA_STATUSCODE_BADTOOMANYOPERATIONS;
        return true;
    }

    response->responseHeader.serviceResult =
        processServiceOperations(server, Operation_deleteReference, NULL,
                                 &request->referencesToDeleteSize,
                                 &UA_TYPES[UA_TYPES_DELETEREFERENCESITEM],
                                 &response->resultsSize,
                                 &UA_TYPES[UA_TYPES_STATUSCODE]);
#ifdef UA_ENABLE_AUDITING
    UA_Boolean done = (response->responseHeader.serviceResult == UA_STATUSCODE_GOOD);
    auditDeleteReferencesEvent(server, session->channel, session, done,
                               request->referencesToDeleteSize, request->referencesToDelete);
#endif
    return true;
}

UA_StatusCode
deleteReference(UA_Server *server, const UA_NodeId sourceNodeId,
                const UA_NodeId referenceTypeId, UA_Boolean isForward,
                const UA_ExpandedNodeId targetNodeId,
                UA_Boolean deleteBidirectional) {
    UA_DeleteReferencesItem item;
    item.sourceNodeId = sourceNodeId;
    item.referenceTypeId = referenceTypeId;
    item.isForward = isForward;
    item.targetNodeId = targetNodeId;
    item.deleteBidirectional = deleteBidirectional;

    UA_StatusCode retval;
    UA_Session *session = getServiceSession(server, &retval);
    if(session)
        deleteReferenceItem(server, session, &item, &retval, false);
    return retval;
}

UA_StatusCode
UA_Server_deleteReference(UA_Server *server, const UA_NodeId sourceNodeId,
                          const UA_NodeId referenceTypeId, UA_Boolean isForward,
                          const UA_ExpandedNodeId targetNodeId,
                          UA_Boolean deleteBidirectional) {
    lockServer(server);
    UA_StatusCode res = deleteReference(server, sourceNodeId, referenceTypeId,
                                        isForward, targetNodeId, deleteBidirectional);
    unlockServer(server);
    return res;
}

/****************************/
/* Node callback management */
/****************************/

/* Check and optionally lock the fields in the same edit as the callback
 * installation. The caller releases the editable node on success. */
static UA_StatusCode
getNodeForCallbackEdit(UA_Server *server, const UA_NodeId *id, UA_UInt32 classes,
                       UA_NodeLockMask fields, UA_Boolean lock, UA_Node **out) {
    UA_LOCK_ASSERT(&server->serviceMutex);
    UA_UInt32 attrs = UA_NODEATTRIBUTESMASK_NODECLASS;
    if(classes == UA_NODECLASS_VARIABLE)
        attrs |= UA_NODEATTRIBUTESMASK_VALUE;
    UA_Node *node = UA_NODESTORE_GET_EDIT_SELECTIVE(server, id, attrs,
                                                    UA_REFERENCETYPESET_NONE,
                                                    UA_BROWSEDIRECTION_INVALID);
    if(!node)
        return UA_STATUSCODE_BADNODEIDUNKNOWN;
    UA_StatusCode res;
    if(lock && node->head.ownerIndex != server->currentOwner)
        res = UA_STATUSCODE_BADINVALIDSTATE;
    else if(!(node->head.nodeClass & classes))
        res = UA_STATUSCODE_BADNODECLASSINVALID;
    else if(nodeHasAnyLock(&node->head, fields))
        res = UA_STATUSCODE_BADNOTWRITABLE;
    else {
        if(lock)
            node->head.lockMask |= fields;
        *out = node;
        return UA_STATUSCODE_GOOD;
    }
    UA_NODESTORE_RELEASE(server, node);
    return res;
}

UA_StatusCode
setVariableNode_internalValueSource(UA_Server *server, const UA_NodeId nodeId,
                                    const UA_DataValue *value,
                                    const UA_ValueSourceNotifications *notifications) {
    UA_Node *node;
    UA_StatusCode res = getNodeForCallbackEdit(server, &nodeId, UA_NODECLASS_VARIABLE,
                                              UA_NODELOCK_CALLBACKS, false, &node);
    if(res != UA_STATUSCODE_GOOD)
        return res;

    /* Keep an existing internal value when only changing notifications. */
    UA_VariableNode *vn = &node->variableNode;
    if(value) {
        UA_DataValue copy;
        res = UA_DataValue_copy(value, &copy);
        if(res != UA_STATUSCODE_GOOD) {
            UA_NODESTORE_RELEASE(server, node);
            return res;
        }
        if(vn->valueSourceType == UA_VALUESOURCETYPE_INTERNAL)
            UA_DataValue_clear(&vn->valueSource.internal.value);
        vn->valueSource.internal.value = copy;
    } else if(vn->valueSourceType != UA_VALUESOURCETYPE_INTERNAL) {
        UA_DataValue_init(&vn->valueSource.internal.value);
    }
    vn->valueSourceType = UA_VALUESOURCETYPE_INTERNAL;
    UA_ValueSourceNotifications empty = {0};
    vn->valueSource.internal.notifications = notifications ? *notifications : empty;
    UA_NODESTORE_RELEASE(server, node);
    return UA_STATUSCODE_GOOD;
}

UA_StatusCode
UA_Server_setVariableNode_internalValueSource(UA_Server *server, const UA_NodeId nodeId,
                                              const UA_DataValue *value,
                                              const UA_ValueSourceNotifications *notifications) {
    lockServer(server);
    UA_StatusCode res = setVariableNode_internalValueSource(server, nodeId, value, notifications);
    unlockServer(server);
    return res;
}

UA_StatusCode
UA_Server_setVariableNode_externalValueSource(UA_Server *server, const UA_NodeId nodeId,
                                              UA_DataValue** value,
                                              const UA_ValueSourceNotifications *notifications) {
    if(!server || !value || !*value)
        return UA_STATUSCODE_BADINVALIDARGUMENT;
    lockServer(server);
    UA_Node *node;
    UA_StatusCode res = getNodeForCallbackEdit(server, &nodeId, UA_NODECLASS_VARIABLE,
                                              UA_NODELOCK_CALLBACKS, false, &node);
    if(res == UA_STATUSCODE_GOOD) {
        UA_VariableNode *vn = &node->variableNode;
        if(vn->valueSourceType == UA_VALUESOURCETYPE_INTERNAL)
            UA_DataValue_clear(&vn->valueSource.internal.value);
        vn->valueSourceType = UA_VALUESOURCETYPE_EXTERNAL;
        vn->valueSource.external.value = (UA_atomic(UA_DataValue*)*)(uintptr_t)value;
        UA_ValueSourceNotifications empty = {0};
        vn->valueSource.external.notifications = notifications ? *notifications : empty;
        UA_NODESTORE_RELEASE(server, node);
    }
    unlockServer(server);
    return res;
}

UA_StatusCode
setVariableNode_callbackValueSourceEx(UA_Server *server, const UA_NodeId nodeId,
                                      UA_CallbackValueSource evs, void *nodeContext,
                                      UA_Boolean lock) {
    UA_NodeLockMask fields = UA_NODELOCK_CALLBACKS;
    if(nodeContext)
        fields |= UA_NODELOCK_CONTEXT;
    UA_Node *node;
    UA_StatusCode res = getNodeForCallbackEdit(server, &nodeId, UA_NODECLASS_VARIABLE,
                                              fields, lock, &node);
    if(res != UA_STATUSCODE_GOOD)
        return res;
    UA_VariableNode *vn = &node->variableNode;
    if(vn->valueSourceType == UA_VALUESOURCETYPE_INTERNAL)
        UA_DataValue_clear(&vn->valueSource.internal.value);
    vn->valueSourceType = UA_VALUESOURCETYPE_CALLBACK;
    vn->valueSource.callback = evs;
    if(nodeContext)
        node->head.context = nodeContext;
    UA_NODESTORE_RELEASE(server, node);
    return UA_STATUSCODE_GOOD;
}

UA_StatusCode
UA_Server_setVariableNode_callbackValueSource(UA_Server *server,
                                              const UA_NodeId nodeId,
                                              const UA_CallbackValueSource evs) {
    lockServer(server);
    UA_StatusCode res = setVariableNode_callbackValueSourceEx(server, nodeId, evs, NULL, false);
    unlockServer(server);
    return res;
}

UA_StatusCode
addCallbackValueSourceVariableNode(UA_Server *server, UA_Boolean lock,
                                   UA_NodeId requestedNewNodeId, UA_NodeId parentNodeId,
                                   UA_NodeId referenceTypeId, UA_QualifiedName browseName,
                                   UA_NodeId typeDefinition, const UA_VariableAttributes *attr,
                                   UA_CallbackValueSource evs, void *nodeContext,
                                   UA_NodeId *outNewNodeId) {
    UA_LOCK_ASSERT(&server->serviceMutex);
    UA_AddNodesItem item;
    UA_AddNodesItem_init(&item);
    item.nodeClass = UA_NODECLASS_VARIABLE;
    item.requestedNewNodeId.nodeId = requestedNewNodeId;
    item.browseName = browseName;
    UA_ExpandedNodeId typeDefinitionId;
    UA_ExpandedNodeId_init(&typeDefinitionId);
    typeDefinitionId.nodeId = typeDefinition;
    item.typeDefinition = typeDefinitionId;
    UA_ExtensionObject_setValueNoDelete(&item.nodeAttributes, (void*)(uintptr_t)attr,
                                        &UA_TYPES[UA_TYPES_VARIABLEATTRIBUTES]);
    UA_NodeId newNodeId;
    if(!outNewNodeId) {
        newNodeId = UA_NODEID_NULL;
        outNewNodeId = &newNodeId;
    }

    beginModelChange(server);

    /* Create the node and add it to the nodestore */
    UA_StatusCode retval;
    if(!getServiceSession(server, &retval))
        goto cleanup;
    retval = addNode_raw(server, nodeContext, &item, outNewNodeId);
    if(retval != UA_STATUSCODE_GOOD)
        goto cleanup;

    retval = setVariableNode_callbackValueSourceEx(server, *outNewNodeId, evs, nodeContext, lock);
    if(retval == UA_STATUSCODE_GOOD)
        retval = addNode_addRefs(server, outNewNodeId, &parentNodeId,
                                 &referenceTypeId, &typeDefinition);
    if(retval == UA_STATUSCODE_GOOD)
        retval = callEarlyConstructors(server, outNewNodeId);
    if(retval == UA_STATUSCODE_GOOD)
        retval = addNode_finish(server, outNewNodeId);
    if(retval == UA_STATUSCODE_GOOD)
        recordModelChangeEvent(server, outNewNodeId,
                               UA_MODELCHANGESTRUCTUREVERBMASK_NODEADDED);
    else
        deleteNodeInternal(server, *outNewNodeId, true, DELETE_ROLLBACK);

 cleanup:
    endModelChange(server);
    if(outNewNodeId == &newNodeId)
        UA_NodeId_clear(&newNodeId);

    return retval;
}

UA_StatusCode
UA_Server_addCallbackValueSourceVariableNode(UA_Server *server,
                                             const UA_NodeId requestedNewNodeId,
                                             const UA_NodeId parentNodeId,
                                             const UA_NodeId referenceTypeId,
                                             const UA_QualifiedName browseName,
                                             const UA_NodeId typeDefinition,
                                             const UA_VariableAttributes attr,
                                             const UA_CallbackValueSource evs,
                                             void *nodeContext, UA_NodeId *outNewNodeId) {
    lockServer(server);
    UA_StatusCode res =
        addCallbackValueSourceVariableNode(server, false, requestedNewNodeId, parentNodeId,
                                           referenceTypeId, browseName, typeDefinition,
                                           &attr, evs, nodeContext, outNewNodeId);
    unlockServer(server);
    return res;
}

/************************************/
/* Special Handling of Method Nodes */
/************************************/


static const UA_NodeId hasproperty = {0, UA_NODEIDTYPE_NUMERIC, {UA_NS0ID_HASPROPERTY}};
static const UA_NodeId propertytype = {0, UA_NODEIDTYPE_NUMERIC, {UA_NS0ID_PROPERTYTYPE}};

static UA_StatusCode
addArgumentProperty(UA_Server *server, UA_NodeId methodId, const char *name,
                    size_t size, const UA_Argument *arguments,
                    UA_NodeId requestedId, UA_NodeId *outId) {
    UA_Byte index;
    UA_StatusCode res = getNodeOwnerIndex(server, &methodId, &index);
    if(res != UA_STATUSCODE_GOOD)
        return res;
    UA_VariableAttributes attr = UA_VariableAttributes_default;
    attr.displayName = UA_LOCALIZEDTEXT("", (char*)(uintptr_t)name);
    attr.dataType = UA_TYPES[UA_TYPES_ARGUMENT].typeId;
    attr.valueRank = UA_VALUERANK_ONE_DIMENSION;
    UA_UInt32 dimension = (UA_UInt32)size;
    attr.arrayDimensions = &dimension;
    attr.arrayDimensionsSize = 1;
    UA_Variant_setArray(&attr.value, (void*)(uintptr_t)arguments,
                        size, &UA_TYPES[UA_TYPES_ARGUMENT]);
    UA_WITH_NODEOWNER(server, index,
        res = addNode(server, UA_NODECLASS_VARIABLE, requestedId, methodId,
                      hasproperty, UA_QUALIFIEDNAME(0, (char*)(uintptr_t)name),
                      propertytype, &attr, &UA_TYPES[UA_TYPES_VARIABLEATTRIBUTES],
                      NULL, outId));
    return res;
}

static UA_StatusCode
addMethodNodeEx_finish(UA_Server *server, const UA_NodeId nodeId, UA_Boolean lock,
                       UA_MethodCallback method,
                       const size_t inputArgumentsSize,
                       const UA_Argument *inputArguments,
                       const UA_NodeId inputArgumentsRequestedNewNodeId,
                       UA_NodeId *inputArgumentsOutNewNodeId,
                       const size_t outputArgumentsSize,
                       const UA_Argument *outputArguments,
                       const UA_NodeId outputArgumentsRequestedNewNodeId,
                       UA_NodeId *outputArgumentsOutNewNodeId) {
    /* Browse to see which argument nodes exist */
    UA_BrowseDescription bd;
    UA_BrowseDescription_init(&bd);
    bd.nodeId = nodeId;
    bd.referenceTypeId = UA_NS0ID(HASPROPERTY);
    bd.includeSubtypes = false;
    bd.browseDirection = UA_BROWSEDIRECTION_FORWARD;
    bd.nodeClassMask = UA_NODECLASS_VARIABLE;
    bd.resultMask = UA_BROWSERESULTMASK_BROWSENAME;

    UA_StatusCode retval;
    if(!getServiceSession(server, &retval))
        return retval;
    UA_BrowseResult br = browseAll(server, &bd);

    retval = br.statusCode;
    if(retval != UA_STATUSCODE_GOOD) {
        UA_BrowseResult_clear(&br);
        return retval;
    }

    /* Filter out the argument nodes */
    UA_NodeId newInputId = UA_NODEID_NULL, newOutputId = UA_NODEID_NULL;
    const UA_NodeId *inputArgsId = &newInputId, *outputArgsId = &newOutputId;
    const UA_QualifiedName inputArgsName = UA_QUALIFIEDNAME(0, "InputArguments");
    const UA_QualifiedName outputArgsName = UA_QUALIFIEDNAME(0, "OutputArguments");
    for(size_t i = 0; i < br.referencesSize; i++) {
        UA_ReferenceDescription *rd = &br.references[i];
        if(rd->browseName.namespaceIndex == 0 &&
           UA_String_equal(&rd->browseName.name, &inputArgsName.name))
            inputArgsId = &rd->nodeId.nodeId;
        else if(rd->browseName.namespaceIndex == 0 &&
                UA_String_equal(&rd->browseName.name, &outputArgsName.name))
            outputArgsId = &rd->nodeId.nodeId;
    }

    if(inputArgumentsSize > 0 && UA_NodeId_isNull(inputArgsId)) {
        retval = addArgumentProperty(server, nodeId, "InputArguments",
                                     inputArgumentsSize, inputArguments,
                                     inputArgumentsRequestedNewNodeId, &newInputId);
        if(retval != UA_STATUSCODE_GOOD)
            goto cleanup;
    }
    if(outputArgumentsSize > 0 && UA_NodeId_isNull(outputArgsId)) {
        retval = addArgumentProperty(server, nodeId, "OutputArguments",
                                     outputArgumentsSize, outputArguments,
                                     outputArgumentsRequestedNewNodeId, &newOutputId);
        if(retval != UA_STATUSCODE_GOOD)
            goto cleanup;
    }

    retval = setMethodNode_callbackEx(server, nodeId, method, lock);
    if(retval != UA_STATUSCODE_GOOD)
        goto cleanup;

    /* Call finish to add the parent reference */
    retval = addNode_finish(server, &nodeId);
    if(retval != UA_STATUSCODE_GOOD)
        goto cleanup;
    recordModelChangeEvent(server, &nodeId,
                           UA_MODELCHANGESTRUCTUREVERBMASK_NODEADDED);

    if(inputArgumentsOutNewNodeId != NULL) {
        UA_NodeId_copy(inputArgsId, inputArgumentsOutNewNodeId);
    }
    if(outputArgumentsOutNewNodeId != NULL) {
        UA_NodeId_copy(outputArgsId, outputArgumentsOutNewNodeId);
    }
 cleanup:
    if(retval != UA_STATUSCODE_GOOD) {
        if(!UA_NodeId_isNull(&newInputId))
            deleteNodeInternal(server, newInputId, true, DELETE_ROLLBACK);
        if(!UA_NodeId_isNull(&newOutputId))
            deleteNodeInternal(server, newOutputId, true, DELETE_ROLLBACK);
    }
    UA_NodeId_clear(&newInputId);
    UA_NodeId_clear(&newOutputId);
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
    /* Fail before creating any argument nodes. */
    UA_NodeLockMask locks;
    UA_StatusCode res = getNodeLocks(server, &nodeId, &locks);
    if(res == UA_STATUSCODE_GOOD && (locks & UA_NODELOCK_CALLBACKS))
        res = UA_STATUSCODE_BADNOTWRITABLE;
    if(res == UA_STATUSCODE_GOOD) {
        beginModelChange(server);
        res = addMethodNodeEx_finish(server, nodeId, false, method,
                                     inputArgumentsSize, inputArguments, UA_NODEID_NULL, NULL,
                                     outputArgumentsSize, outputArguments, UA_NODEID_NULL, NULL);
        endModelChange(server);
    }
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
        retval = addMethodNodeEx_finish(server, newId, lock,
                                        method, inputArgumentsSize, inputArguments,
                                        inputArgumentsRequestedNewNodeId, inputArgumentsOutNewNodeId,
                                        outputArgumentsSize, outputArguments,
                                        outputArgumentsRequestedNewNodeId, outputArgumentsOutNewNodeId);
        if(retval != UA_STATUSCODE_GOOD)
            deleteNodeInternal(server, newId, true, DELETE_ROLLBACK);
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
    return UA_Server_addMethodNodeEx(server, requestedNewNodeId,  parentNodeId,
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


/************************/
/* Lifecycle Management */
/************************/

UA_StatusCode
setNodeTypeLifecycle(UA_Server *server, UA_NodeId nodeId,
                     UA_NodeTypeLifecycle lifecycle) {
    UA_Node *node;
    UA_StatusCode res = getNodeForCallbackEdit(server, &nodeId,
                                              UA_NODECLASS_OBJECTTYPE | UA_NODECLASS_VARIABLETYPE,
                                              UA_NODELOCK_CALLBACKS, false, &node);
    if(res != UA_STATUSCODE_GOOD)
        return res;
    if(node->head.nodeClass == UA_NODECLASS_OBJECTTYPE)
        node->objectTypeNode.lifecycle = lifecycle;
    else
        node->variableTypeNode.lifecycle = lifecycle;
    UA_NODESTORE_RELEASE(server, node);
    return UA_STATUSCODE_GOOD;
}

UA_StatusCode
UA_Server_setNodeTypeLifecycle(UA_Server *server, UA_NodeId nodeId,
                               UA_NodeTypeLifecycle lifecycle) {
    lockServer(server);
    UA_StatusCode retval = setNodeTypeLifecycle(server, nodeId, lifecycle);
    unlockServer(server);
    return retval;
}
