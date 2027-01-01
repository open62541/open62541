/* This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/.
 *
 *    Copyright 2014-2019 (c) Fraunhofer IOSB (Author: Julius Pfrommer)
 *    Copyright 2014-2017 (c) Florian Palm
 *    Copyright 2015-2016 (c) Sten Grüner
 *    Copyright 2015 (c) LEvertz
 *    Copyright 2015 (c) Chris Iatrou
 *    Copyright 2015 (c) Ecosmos
 *    Copyright 2015-2016 (c) Oleksiy Vasylyev
 *    Copyright 2017 (c) Stefan Profanter, fortiss GmbH
 *    Copyright 2016 (c) Lorenz Haas
 *    Copyright 2017 (c) pschoppe
 *    Copyright 2017 (c) Julian Grothoff
 *    Copyright 2017 (c) Henrik Norrman
 */

#include "ua_server_internal.h"
#include "ua_services.h"
#include "ziptree.h"

#define UA_MAX_TREE_RECURSE 50 /* How deep up/down the tree do we recurse at most? */

static UA_UInt32
resultMask2AttributesMask(UA_UInt32 resultMask) {
    UA_UInt32 result = UA_NODEATTRIBUTESMASK_NODEID;
    if(resultMask & (UA_BROWSERESULTMASK_NODECLASS | UA_BROWSERESULTMASK_TYPEDEFINITION))
        result |= UA_NODEATTRIBUTESMASK_NODECLASS;
    if(resultMask & UA_BROWSERESULTMASK_BROWSENAME)
        result |= UA_NODEATTRIBUTESMASK_BROWSENAME;
    if(resultMask & UA_BROWSERESULTMASK_DISPLAYNAME)
        result |= UA_NODEATTRIBUTESMASK_DISPLAYNAME;
    return result;
}

UA_StatusCode
referenceTypeIndices(UA_Server *server, const UA_NodeId *refType,
                     UA_ReferenceTypeSet *indices, UA_Boolean includeSubtypes) {
    if(UA_NodeId_isNull(refType)) {
        *indices = UA_REFERENCETYPESET_ALL;
        return UA_STATUSCODE_GOOD;
    }

    UA_ReferenceTypeSet_init(indices);

    /* Get the node with only the NodeClass attribute. If it is a
     * ReferenceTypeNode, then the indices are always included, as this is an
     * open62541 specific field (not selectable via the attribute id). */
    const UA_Node *refNode =
        UA_NODESTORE_GET_SELECTIVE(server, refType,
                                   UA_NODEATTRIBUTESMASK_NODECLASS,
                                   UA_REFERENCETYPESET_NONE,
                                   UA_BROWSEDIRECTION_INVALID);

    if(!refNode)
        return UA_STATUSCODE_BADREFERENCETYPEIDINVALID;

    if(refNode->head.nodeClass != UA_NODECLASS_REFERENCETYPE) {
        UA_NODESTORE_RELEASE(server, refNode);
        return UA_STATUSCODE_BADREFERENCETYPEIDINVALID;
    }

    if(!includeSubtypes)
        *indices = UA_REFTYPESET(refNode->referenceTypeNode.referenceTypeIndex);
    else
        *indices = refNode->referenceTypeNode.subTypes;

    UA_NODESTORE_RELEASE(server, refNode);
    return UA_STATUSCODE_GOOD;
}

static UA_Boolean
matchClassMask(const UA_Node *node, UA_UInt32 nodeClassMask) {
    if(nodeClassMask != UA_NODECLASS_UNSPECIFIED &&
       (node->head.nodeClass & nodeClassMask) == 0)
        return false;
    return true;
}

/***********************/
/* Reference traversal */
/***********************/

static UA_Boolean
matchesKind(const UA_NodeReferenceKind *rk, const UA_ReferenceTypeSet *types,
            UA_BrowseDirection direction) {
    return (direction == UA_BROWSEDIRECTION_BOTH ||
            rk->isInverse == (direction == UA_BROWSEDIRECTION_INVERSE)) &&
        UA_ReferenceTypeSet_contains(types, rk->referenceTypeIndex);
}

/* Paged Browse resumes inside a kind. Other users visit complete kinds. */
static UA_NodeReferenceKind *
nextStoredKind(const UA_NodeHead *head, const UA_ReferenceTypeSet *types,
               UA_BrowseDirection direction, size_t *index) {
    while(*index < head->referencesSize) {
        UA_NodeReferenceKind *rk = &head->references[(*index)++];
        if(matchesKind(rk, types, direction))
            return rk;
    }
    return NULL;
}

/* BrowseNext retains the token between pages. Internal queries consume
 * chunks until the visitor stops or the nodestore returns a zero token. */
typedef struct {
    UA_ReferenceTarget targets[32];
    UA_NodeReferenceKind kind;
} ReferenceChunk;

static void
clearChunk(ReferenceChunk *chunk) {
    for(size_t i = 0; i < chunk->kind.targetsSize; ++i)
        UA_NodePointer_clear(&chunk->targets[i].targetId);
}

static UA_StatusCode
nextChunk(UA_Nodestore *ns, const UA_NodeId *id, const UA_ReferenceTypeSet *types,
          UA_BrowseDirection direction, UA_Guid *token, size_t limit,
          ReferenceChunk *chunk) {
    size_t capacity = UA_MIN(limit, sizeof(chunk->targets) / sizeof(chunk->targets[0]));
    memset(chunk, 0, sizeof(*chunk));
    UA_NodeReferenceKind *rk = &chunk->kind;
    rk->targets.array = chunk->targets;
    UA_StatusCode res = ns->getAdditionalReferences(ns, id, types, direction,
                                                    token, capacity, rk);
    if(res != UA_STATUSCODE_GOOD)
        return res; /* The nodestore clears partial output on error. */
    if(rk->hasRefTree || rk->targets.array != chunk->targets ||
       rk->targetsSize > capacity ||
       (!rk->targetsSize && !UA_Guid_equal(token, &UA_GUID_NULL)) ||
       (rk->targetsSize && !matchesKind(rk, types, direction))) {
        rk->targetsSize = UA_MIN(rk->targetsSize, capacity);
        clearChunk(chunk);
        return UA_STATUSCODE_BADINTERNALERROR;
    }
    return UA_STATUSCODE_GOOD;
}

static void *
uniqueNameMatch(void *context, UA_ReferenceTargetTreeElem *elem) {
    UA_ReferenceTarget **match = (UA_ReferenceTarget**)context;
    if(*match)
        return elem; /* A duplicate name or hash collision */
    *match = &elem->target;
    return NULL;
}

struct NameVisitor {
    const UA_UInt32 *hash;
    UA_NodeReferenceKind_iterateCallback callback;
    void *context;
};

static void *
visitNameMatch(void *context, UA_ReferenceTarget *target) {
    struct NameVisitor *visitor = (struct NameVisitor*)context;
    if(target->targetNameHash != *visitor->hash)
        return NULL;
    return visitor->callback(visitor->context, target);
}

static UA_INLINE void *
iterateTargets(UA_NodeReferenceKind *rk, const UA_UInt32 *nameHash,
               UA_NodeReferenceKind_iterateCallback callback, void *context) {
    if(!nameHash)
        return UA_NodeReferenceKind_iterate(rk, callback, context);
    if(rk->hasRefTree) {
        UA_ReferenceTarget key;
        key.targetNameHash = *nameHash;
        UA_ReferenceTarget *match = NULL;
        if(!ZIP_ITER_KEY(UA_ReferenceNameTree,
                         (UA_ReferenceNameTree*)&rk->targets.tree.nameRoot,
                         &key, uniqueNameMatch, &match))
            return match ? callback(context, match) : NULL;

        /* Several matches. Preserve the order of the stored targets for
         * callers selecting the first child, including Method overrides. */
        struct NameVisitor visitor = {nameHash, callback, context};
        return UA_NodeReferenceKind_iterate(rk, visitNameMatch, &visitor);
    }
    for(size_t i = 0; i < rk->targetsSize; i++) {
        UA_ReferenceTarget *target = &rk->targets.array[i];
        if(target->targetNameHash != *nameHash)
            continue;
        void *stop = callback(context, target);
        if(stop)
            return stop;
    }
    return NULL;
}

/* Keep the chunk buffer off the common path. Nested queries have independent
 * tokens and may borrow targets from the enclosing query. */
UA_StatusCode
iterateAdditionalReferences(UA_Nodestore *ns, const UA_NodeId *id,
                            const UA_ReferenceTypeSet *types, UA_BrowseDirection direction,
                            ReferenceChunkCallback callback, void *context) {
    UA_Guid token = UA_GUID_NULL;
    do {
        ReferenceChunk chunk;
        UA_StatusCode res = nextChunk(ns, id, types, direction, &token, SIZE_MAX, &chunk);
        if(res != UA_STATUSCODE_GOOD)
            return res;
        UA_Boolean stop = callback(context, &chunk.kind);
        clearChunk(&chunk);
        if(stop)
            break;
    } while(!UA_Guid_equal(&token, &UA_GUID_NULL));
    return UA_STATUSCODE_GOOD;
}

static UA_Boolean
visitAdditionalTargets(void *context, UA_NodeReferenceKind *kind) {
    struct NameVisitor *visitor = (struct NameVisitor*)context;
    return iterateTargets(kind, visitor->hash, visitor->callback, visitor->context) != NULL;
}

static UA_StatusCode
iterateReferencesFrom(UA_Server *server, const UA_NodeHead *head, size_t index,
                      const UA_ReferenceTypeSet *types, UA_BrowseDirection direction,
                      const UA_UInt32 *nameHash,
                      UA_NodeReferenceKind_iterateCallback callback, void *context) {
    UA_NodeReferenceKind *rk;
    while((rk = nextStoredKind(head, types, direction, &index))) {
        if(iterateTargets(rk, nameHash, callback, context))
            return UA_STATUSCODE_GOOD;
    }
    UA_Nodestore *ns = server->config.nodestore;
    if(!ns->getAdditionalReferences)
        return UA_STATUSCODE_GOOD;
    struct NameVisitor visitor = {nameHash, callback, context};
    return iterateAdditionalReferences(ns, &head->nodeId, types, direction,
                                       visitAdditionalTargets, &visitor);
}

UA_StatusCode
iterateReferences(UA_Server *server, const UA_NodeHead *head,
                  const UA_ReferenceTypeSet *types, UA_BrowseDirection direction,
                  const UA_UInt32 *nameHash,
                  UA_NodeReferenceKind_iterateCallback callback, void *context) {
    return iterateReferencesFrom(server, head, 0, types, direction, nameHash,
                                 callback, context);
}

/****************/
/* IsNodeInTree */
/****************/

/* Internal method to check if a node is already upwards from a leaf node */

static enum ZIP_CMP
cmpRefTarget(const void *a, const void *b) {
    const UA_ReferenceTarget *aa = (const UA_ReferenceTarget*)a;
    const UA_ReferenceTarget *bb = (const UA_ReferenceTarget*)b;
    return (enum ZIP_CMP)UA_NodePointer_order(aa->targetId, bb->targetId);
}

typedef ZIP_HEAD(UA_ParentRefsTree, UA_ReferenceTargetTreeElem) UA_ParentRefsTree;
ZIP_FUNCTIONS(UA_ParentRefsTree, UA_ReferenceTargetTreeElem, idTreeEntry,
              UA_NodePointer, target, cmpRefTarget)

struct IsNodeInTreeContext {
    UA_Server *server;
    UA_NodePointer nodeToFind;
    UA_ParentRefsTree parents;
    UA_Boolean found;
    UA_StatusCode status;
    UA_ReferenceTypeSet relevantRefs;
    UA_UInt16 depth;
};

static void *
isNodeInTreeIterateCallback(void *context, UA_ReferenceTarget *t) {
    struct IsNodeInTreeContext *tc =
        (struct IsNodeInTreeContext*)context;

    /* Don't follow remote targets */
    if(!UA_NodePointer_isLocal(t->targetId))
        return NULL;

    /* Found the node? -> return non-NULL */
    if(UA_NodePointer_equal(tc->nodeToFind, t->targetId)) {
        tc->found = true;
        return tc;
    }

    /* Prevent endless loop */
    if(ZIP_FIND(UA_ParentRefsTree, &tc->parents, &t->targetId))
        return NULL;

    /* Prevent pathological recursion depth */
    if(tc->depth >= UA_MAX_TREE_RECURSE)
        return NULL;

    /* The nodestore needs the source id for additional references. */
    const UA_Node *node =
        UA_NODESTORE_GETFROMREF_SELECTIVE(tc->server, t->targetId,
                                          UA_NODEATTRIBUTESMASK_NODEID,
                                          tc->relevantRefs,
                                          UA_BROWSEDIRECTION_INVERSE);
    if(!node)
        return NULL;

    /* Add current NodeId to parents tree */
    UA_ReferenceTargetTreeElem stackElem;
    stackElem.target = *t;
    ZIP_INSERT(UA_ParentRefsTree, &tc->parents, &stackElem);

    /* Recurse into appropriate references starting from this tree */
    tc->depth++;
    UA_StatusCode res =
        iterateReferences(tc->server, &node->head, &tc->relevantRefs,
                          UA_BROWSEDIRECTION_INVERSE, NULL, isNodeInTreeIterateCallback, tc);
    tc->depth--;

    /* Clean up */
    UA_NODESTORE_RELEASE(tc->server, node);
    ZIP_REMOVE(UA_ParentRefsTree, &tc->parents, &stackElem);
    if(res != UA_STATUSCODE_GOOD)
        tc->status = res;
    return (tc->found || tc->status != UA_STATUSCODE_GOOD) ? tc : NULL;
}

UA_Boolean
isNodeInTree(UA_Server *server, const UA_NodeId *leafNode,
             const UA_NodeId *nodeToFind,
             const UA_ReferenceTypeSet *relevantRefs) {
    struct IsNodeInTreeContext ctx;
    memset(&ctx, 0, sizeof(struct IsNodeInTreeContext));
    ctx.server = server;
    ctx.nodeToFind = UA_NodePointer_fromNodeId(nodeToFind);
    ctx.relevantRefs = *relevantRefs;
    UA_ReferenceTarget tmpTarget;
    memset(&tmpTarget, 0, sizeof(UA_ReferenceTarget));
    tmpTarget.targetId = UA_NodePointer_fromNodeId(leafNode);
    isNodeInTreeIterateCallback(&ctx, &tmpTarget);
    return ctx.found;
}

UA_Boolean
isNodeInTree_singleRef(UA_Server *server, const UA_NodeId *leafNode,
                       const UA_NodeId *nodeToFind, const UA_Byte relevantRefTypeIndex) {
    UA_ReferenceTypeSet reftypes = UA_REFTYPESET(relevantRefTypeIndex);
    return isNodeInTree(server, leafNode, nodeToFind, &reftypes);
}

static enum ZIP_CMP
cmpTarget(const void *a, const void *b) {
    const RefEntry *aa = (const RefEntry*)a;
    const RefEntry *bb = (const RefEntry*)b;
    if(aa->targetHash < bb->targetHash)
        return ZIP_CMP_LESS;
    if(aa->targetHash > bb->targetHash)
        return ZIP_CMP_MORE;
    return (enum ZIP_CMP)UA_ExpandedNodeId_order(aa->target, bb->target);
}

ZIP_FUNCTIONS(RefHead, RefEntry, zipfields, RefEntry, zipfields, cmpTarget)

UA_StatusCode
RefTree_init(RefTree *rt) {
    rt->size = 0;
    rt->capacity = 0;
    ZIP_INIT(&rt->head);
    size_t space = (sizeof(UA_ExpandedNodeId) + sizeof(RefEntry)) * UA_REFTREE_INITIAL_SIZE;
    rt->targets = (UA_ExpandedNodeId*)UA_malloc(space);
    if(!rt->targets)
        return UA_STATUSCODE_BADOUTOFMEMORY;
    rt->capacity = UA_REFTREE_INITIAL_SIZE;
    return UA_STATUSCODE_GOOD;
}

void
RefTree_clear(RefTree *rt) {
    for(size_t i = 0; i < rt->size; i++)
        UA_ExpandedNodeId_clear(&rt->targets[i]);
    if(rt->targets)
        UA_free(rt->targets);
}

/* Double the capacity of the reftree */
static UA_StatusCode UA_INTERNAL_FUNC_ATTR_WARN_UNUSED_RESULT
RefTree_double(RefTree *rt) {
    size_t capacity = rt->capacity * 2;
    UA_assert(capacity > 0);
    size_t space = (sizeof(UA_ExpandedNodeId) + sizeof(RefEntry)) * capacity;
    UA_ExpandedNodeId *newTargets = (UA_ExpandedNodeId*)UA_realloc(rt->targets, space);
    if(!newTargets)
        return UA_STATUSCODE_BADOUTOFMEMORY;

    /* Move the entries to the new location  */
    RefEntry *reArray = (RefEntry*)
        ((uintptr_t)newTargets + (capacity * sizeof(UA_ExpandedNodeId)));
    RefEntry *oldReArray = (RefEntry*)
        ((uintptr_t)newTargets + (rt->capacity * sizeof(UA_ExpandedNodeId)));
    memmove(reArray, oldReArray, rt->size * sizeof(RefEntry));

    /* Reinsert all entries into the tree. The new pointer location has changed
     * their ziptree rank. */
    rt->head.root = NULL;
    for(size_t i = 0; i < rt->size; i++) {
        reArray[i].target = &newTargets[i];
        ZIP_INSERT(RefHead, &rt->head, &reArray[i]);
    }

    rt->capacity = capacity;
    rt->targets = newTargets;
    return UA_STATUSCODE_GOOD;
}

static UA_StatusCode
RefTree_add(RefTree *rt, UA_NodePointer target, UA_Boolean *duplicate) {
    UA_ExpandedNodeId en = UA_NodePointer_toExpandedNodeId(target);

    /* Is the target already in the tree? */
    RefEntry dummy;
    memset(&dummy, 0, sizeof(RefEntry));
    dummy.target = &en;
    dummy.targetHash = UA_ExpandedNodeId_hash(&en);
    if(ZIP_FIND(RefHead, &rt->head, &dummy)) {
        if(duplicate)
            *duplicate = true;
        return UA_STATUSCODE_GOOD;
    }

    UA_StatusCode s = UA_STATUSCODE_GOOD;
    if(rt->capacity <= rt->size) {
        s = RefTree_double(rt);
        if(s != UA_STATUSCODE_GOOD)
            return s;
    }
    s = UA_ExpandedNodeId_copy(&en, &rt->targets[rt->size]);
    if(s != UA_STATUSCODE_GOOD)
        return s;
    RefEntry *re = (RefEntry*)((uintptr_t)rt->targets +
                               (sizeof(UA_ExpandedNodeId) * rt->capacity) +
                               (sizeof(RefEntry) * rt->size));
    re->target = &rt->targets[rt->size];
    re->targetHash = dummy.targetHash;
    ZIP_INSERT(RefHead, &rt->head, re);
    rt->size++;
    return UA_STATUSCODE_GOOD;
}

UA_StatusCode
RefTree_addNodeId(RefTree *rt, const UA_NodeId *target,
                  UA_Boolean *duplicate) {
    return RefTree_add(rt, UA_NodePointer_fromNodeId(target), duplicate);
}

UA_Boolean
RefTree_contains(RefTree *rt, const UA_ExpandedNodeId *target) {
    RefEntry dummy;
    dummy.target = target;
    dummy.targetHash = UA_ExpandedNodeId_hash(target);
    return !!ZIP_FIND(RefHead, &rt->head, &dummy);
}

UA_Boolean
RefTree_containsNodeId(RefTree *rt, const UA_NodeId *target) {
    UA_ExpandedNodeId en;
    en.nodeId = *target;
    en.namespaceUri = UA_STRING_NULL;
    en.serverIndex = 0;
    return RefTree_contains(rt, &en);
}

/********************/
/* Browse Recursive */
/********************/

UA_Boolean
canBrowseNode(UA_Server *server, const UA_Node *node) {
    UA_Session *session = currentSession(server);
    if(session == &server->nullSession)
        return false;
    if(session == &server->adminSession)
        return true;
    /* The plugin cannot override this */
    if(!isNodeVisible(server, &node->head))
        return false;
    UA_Boolean allowed;
    UA_SESSION_CALLBACK(server,
        allowed = server->config.accessControl.allowBrowseNode(server, &server->config.accessControl,
                                                         &session->sessionId, session->context,
                                                         &node->head.nodeId, node->head.context));
    return allowed;
}

struct BrowseRecursiveContext {
    UA_Server *server;
    UA_Boolean checkAccess;
    RefTree *rt;
    UA_UInt16 depth;
    UA_BrowseDirection browseDirection;
    UA_ReferenceTypeSet refTypes;
    UA_UInt32 nodeClassMask;
    UA_StatusCode status;
    UA_Boolean includeStartNodes;
};

static void *
browseRecursiveCallback(void *context, UA_ReferenceTarget *t) {
    struct BrowseRecursiveContext *brc =
        (struct BrowseRecursiveContext*)context;

    /* Have we reached the max recursion depth? */
    if(brc->depth >= UA_MAX_TREE_RECURSE)
        return NULL;

    /* Is this a non-local reference? If yes include it in the returned set. */
    if(!UA_NodePointer_isLocal(t->targetId)) {
        brc->status = RefTree_add(brc->rt, t->targetId, NULL);
        return (brc->status == UA_STATUSCODE_GOOD) ? NULL : (void*)0x01;
    }

    /* We only look at the NodeClass attribute and a subset of the references.
     * Get a node with only these elements if the NodeStore supports that. */
    const UA_Node *node =
        UA_NODESTORE_GETFROMREF_SELECTIVE(brc->server, t->targetId,
                                          UA_NODEATTRIBUTESMASK_NODEID |
                                          UA_NODEATTRIBUTESMASK_NODECLASS,
                                          brc->refTypes, brc->browseDirection);
    if(!node)
        return NULL;

    if(brc->checkAccess && !canBrowseNode(brc->server, node)) {
        UA_NODESTORE_RELEASE(brc->server, node);
        if(brc->depth > 0)
            return NULL;
        brc->status = UA_STATUSCODE_BADUSERACCESSDENIED;
        return (void*)0x01;
    }

    /* Add the current node if we don't want to skip it as a start node and it
     * matches the nodeClassMask filter. Recurse into the children in any
     * case. */
    const UA_NodeHead *head = &node->head;
    if((brc->includeStartNodes || brc->depth > 0)  &&
       matchClassMask(node, brc->nodeClassMask)) {
        UA_Boolean duplicate = false;
        brc->status = RefTree_addNodeId(brc->rt, &head->nodeId, &duplicate);
        if(duplicate || brc->status != UA_STATUSCODE_GOOD)
            goto cleanup;
    }

    /* Recurse */
    brc->depth++;
    UA_StatusCode res = iterateReferences(brc->server, head, &brc->refTypes,
                                           brc->browseDirection, NULL,
                                           browseRecursiveCallback, brc);
    if(res != UA_STATUSCODE_GOOD)
        brc->status = res;
    brc->depth--;

 cleanup:
    UA_NODESTORE_RELEASE(brc->server, node);
    return (brc->status == UA_STATUSCODE_GOOD) ? NULL : (void*)0x01;
}

/* Walk each direction separately so a path cannot turn back at a child. */
static void
browseRecursiveFrom(struct BrowseRecursiveContext *brc, UA_NodePointer start,
                    UA_BrowseDirection direction) {
    UA_ReferenceTarget target = {start, 0};
    if(direction == UA_BROWSEDIRECTION_FORWARD || direction == UA_BROWSEDIRECTION_BOTH) {
        brc->browseDirection = UA_BROWSEDIRECTION_FORWARD;
        if(browseRecursiveCallback(brc, &target))
            return;
    }
    if(direction == UA_BROWSEDIRECTION_INVERSE || direction == UA_BROWSEDIRECTION_BOTH) {
        brc->browseDirection = UA_BROWSEDIRECTION_INVERSE;
        browseRecursiveCallback(brc, &target);
    }
}

UA_StatusCode
browseRecursiveInternal(UA_Server *server, UA_Boolean checkAccess,
                        size_t startNodesSize, const UA_NodeId *startNodes,
                        UA_BrowseDirection browseDirection, const UA_ReferenceTypeSet *refTypes,
                        UA_UInt32 nodeClassMask, UA_Boolean includeStartNodes,
                        size_t *resultsSize, UA_ExpandedNodeId **results) {
    RefTree rt;
    UA_StatusCode retval = RefTree_init(&rt);
    if(retval != UA_STATUSCODE_GOOD)
        return retval;

    struct BrowseRecursiveContext brc = {0};
    brc.server = server;
    brc.rt = &rt;
    brc.refTypes = *refTypes;
    brc.nodeClassMask = nodeClassMask;
    brc.checkAccess = checkAccess;
    brc.includeStartNodes = includeStartNodes;
    for(size_t i = 0; i < startNodesSize && brc.status == UA_STATUSCODE_GOOD; i++)
        browseRecursiveFrom(&brc, UA_NodePointer_fromNodeId(&startNodes[i]), browseDirection);

    if(rt.size > 0 && brc.status == UA_STATUSCODE_GOOD) {
        *results = rt.targets;
        *resultsSize = rt.size;
    } else {
        RefTree_clear(&rt);
    }
    return brc.status;
}

UA_StatusCode
browseRecursive(UA_Server *server, size_t startNodesSize, const UA_NodeId *startNodes,
                UA_BrowseDirection browseDirection, const UA_ReferenceTypeSet *refTypes,
                UA_UInt32 nodeClassMask, UA_Boolean includeStartNodes,
                size_t *resultsSize, UA_ExpandedNodeId **results) {
    return browseRecursiveInternal(server, false, startNodesSize, startNodes, browseDirection,
                                   refTypes, nodeClassMask, includeStartNodes, resultsSize, results);
}

UA_StatusCode
browseRecursiveRefTree(UA_Server *server, RefTree *rt, UA_BrowseDirection browseDirection,
                       const UA_ReferenceTypeSet *refTypes, UA_UInt32 nodeClassMask) {
    struct BrowseRecursiveContext brc = {0};
    brc.server = server;
    brc.rt = rt;
    brc.refTypes = *refTypes;
    brc.nodeClassMask = nodeClassMask;
    for(size_t i = 0; i < rt->size && brc.status == UA_STATUSCODE_GOOD; i++) {
        /* Traversal can reallocate rt->targets. */
        UA_ExpandedNodeId current = rt->targets[i];
        browseRecursiveFrom(&brc, UA_NodePointer_fromExpandedNodeId(&current), browseDirection);
    }
    return brc.status;
}

UA_StatusCode
UA_Server_browseRecursive(UA_Server *server, const UA_BrowseDescription *bd,
                          size_t *resultsSize, UA_ExpandedNodeId **results) {
    lockServer(server);

    /* Set the list of relevant reference types */
    UA_ReferenceTypeSet refTypes;
    UA_StatusCode retval = referenceTypeIndices(server, &bd->referenceTypeId,
                                                &refTypes, bd->includeSubtypes);
    if(retval != UA_STATUSCODE_GOOD) {
        unlockServer(server);
        return retval;
    }

    /* Browse */
    if(getServiceSession(server, &retval))
        retval = browseRecursiveInternal(server, true, 1, &bd->nodeId, bd->browseDirection,
                                         &refTypes, bd->nodeClassMask, false, resultsSize, results);

    unlockServer(server);
    return retval;
}

/**********/
/* Browse */
/**********/

typedef struct {
    size_t size;
    size_t capacity;
    UA_ReferenceDescription *descr;
} RefResult;

static UA_StatusCode UA_INTERNAL_FUNC_ATTR_WARN_UNUSED_RESULT
RefResult_init(RefResult *rr) {
    memset(rr, 0, sizeof(RefResult));
    rr->descr = (UA_ReferenceDescription*)
        UA_Array_new(UA_REFTREE_INITIAL_SIZE, &UA_TYPES[UA_TYPES_REFERENCEDESCRIPTION]);
    if(!rr->descr)
        return UA_STATUSCODE_BADOUTOFMEMORY;
    rr->capacity = UA_REFTREE_INITIAL_SIZE;
    rr->size = 0;
    return UA_STATUSCODE_GOOD;
}

static UA_StatusCode UA_INTERNAL_FUNC_ATTR_WARN_UNUSED_RESULT
RefResult_double(RefResult *rr) {
    size_t newSize = rr->capacity * 2;
    UA_ReferenceDescription *rd = (UA_ReferenceDescription*)
        UA_realloc(rr->descr, newSize * sizeof(UA_ReferenceDescription));
    if(!rd)
        return UA_STATUSCODE_BADOUTOFMEMORY;
    memset(&rd[rr->size], 0, sizeof(UA_ReferenceDescription) * (newSize - rr->size));
    rr->descr = rd;
    rr->capacity = newSize;
    return UA_STATUSCODE_GOOD;
}

static void
RefResult_clear(RefResult *rr) {
    UA_assert(rr->descr != NULL);
    for(size_t i = 0; i < rr->size; i++)
        UA_ReferenceDescription_clear(&rr->descr[i]);
    UA_free(rr->descr);
}

struct ContinuationPoint {
    TAILQ_ENTRY(ContinuationPoint) pointers;
    UA_ByteString identifier;

    /* Parameters of the Browse Request */
    UA_BrowseDescription browseDescription;
    size_t maxReferences;
    UA_ReferenceTypeSet relevantReferences;

    /* The last reference target that was transmitted to the client. The results
     * list may be incomplete if the last target is removed or references added
     * between the calls to Browse/BrowseNext. */
    UA_NodePointer lastTarget;
    UA_Byte lastRefKindIndex;
    UA_Boolean lastRefInverse;

    /* The nodestore phase can start on the next page with an empty token. */
    UA_Boolean nodeReferencesDone;
    UA_Guid nodestoreContinuationPoint;
};

static void
ContinuationPoint_clear(ContinuationPoint *cp) {
    UA_ByteString_clear(&cp->identifier);
    UA_BrowseDescription_clear(&cp->browseDescription);
    UA_NodePointer_clear(&cp->lastTarget);
}

void
ContinuationPointQueue_clear(ContinuationPointQueue *queue) {
    ContinuationPoint *cp;
    while((cp = TAILQ_FIRST(queue))) {
        TAILQ_REMOVE(queue, cp, pointers);
        UA_assert(cp != TAILQ_FIRST(queue));
        ContinuationPoint_clear(cp);
        UA_free(cp);
    }
}

struct BrowseContext {
    /* Context */
    ContinuationPoint *cp;
    UA_Server *server;
    UA_NodeReferenceKind *rk;
    UA_Boolean activeCP; /* true during "forwarding" to the position of the last
                          * reference target */

    /* Results */
    RefResult rr;
    UA_StatusCode status;
    UA_Boolean done;
};

/* curr is NULL for a reference to a remote target. */
static UA_StatusCode
addReferenceDescription(struct BrowseContext *bc, UA_NodePointer nodeP,
                        const UA_Node *curr) {
    UA_BrowseDescription *bd = &bc->cp->browseDescription;

    /* Ensure capacity is left */
    UA_StatusCode res = UA_STATUSCODE_GOOD;
    if(bc->rr.size >= bc->rr.capacity) {
        res = RefResult_double(&bc->rr);
        if(res != UA_STATUSCODE_GOOD)
           return res;
    }

    UA_ReferenceDescription *descr = &bc->rr.descr[bc->rr.size];

    /* Fields without access to the actual node */
    UA_ExpandedNodeId en = UA_NodePointer_toExpandedNodeId(nodeP);
    res = UA_ExpandedNodeId_copy(&en, &descr->nodeId);
    if(bd->resultMask & UA_BROWSERESULTMASK_REFERENCETYPEID) {
        const UA_NodeId *refTypeId =
            UA_NODESTORE_GETREFERENCETYPEID(bc->server, bc->rk->referenceTypeIndex);
        if(UA_LIKELY(refTypeId != NULL))
            res |= UA_NodeId_copy(refTypeId, &descr->referenceTypeId);
        else
            res |= UA_STATUSCODE_BADINTERNALERROR;
    }
    if(bd->resultMask & UA_BROWSERESULTMASK_ISFORWARD)
        descr->isForward = !bc->rk->isInverse;

    /* Create fields that require access to the actual node */
    if(curr && (bd->resultMask & UA_BROWSERESULTMASK_NODECLASS))
        descr->nodeClass = curr->head.nodeClass;

    if(curr && (bd->resultMask & UA_BROWSERESULTMASK_BROWSENAME))
        res |= UA_QualifiedName_copy(&curr->head.browseName,
                                     &descr->browseName);

    if(curr && (bd->resultMask & UA_BROWSERESULTMASK_DISPLAYNAME)) {
        UA_LocalizedText displayname =
            UA_Session_getNodeDisplayName(currentSession(bc->server), &curr->head);
        res |= UA_LocalizedText_copy(&displayname, &descr->displayName);
    }

    if(curr && (bd->resultMask & UA_BROWSERESULTMASK_TYPEDEFINITION)) {
        if(curr->head.nodeClass == UA_NODECLASS_OBJECT ||
           curr->head.nodeClass == UA_NODECLASS_VARIABLE) {
            UA_StatusCode typeRes =
                getNodeTypeId(bc->server, &curr->head, &descr->typeDefinition.nodeId);
            if(typeRes != UA_STATUSCODE_BADNOTFOUND)
                res |= typeRes;
        }
    }

    /* Clean up and return */
    if(res != UA_STATUSCODE_GOOD) {
        UA_ReferenceDescription_clear(descr);
        return res;
    }
    bc->rr.size++;
    return UA_STATUSCODE_GOOD;
}

static const UA_Node *
getBrowseTarget(struct BrowseContext *bc, UA_NodePointer targetId) {
    const UA_BrowseDescription *bd = &bc->cp->browseDescription;
    /* Only the TypeDefinition result field needs the target's references. */
    UA_BrowseDirection direction = UA_BROWSEDIRECTION_INVALID;
    UA_ReferenceTypeSet refs = UA_REFERENCETYPESET_NONE;
    if(bd->resultMask & UA_BROWSERESULTMASK_TYPEDEFINITION) {
        direction = UA_BROWSEDIRECTION_FORWARD;
        UA_ReferenceTypeSet_add(&refs, UA_REFERENCETYPEINDEX_HASTYPEDEFINITION);
    }

    UA_UInt32 attributeMask = resultMask2AttributesMask(bd->resultMask);
    if(bd->nodeClassMask)
        attributeMask |= UA_NODEATTRIBUTESMASK_NODECLASS;
    return UA_NODESTORE_GETFROMREF_SELECTIVE(bc->server, targetId,
                                             attributeMask, refs, direction);
}

static void *
browseReferenceTargetCallback(void *context, UA_ReferenceTarget *t) {
    struct BrowseContext *bc = (struct BrowseContext*)context;
    ContinuationPoint *cp = bc->cp;
    const UA_Node *target = NULL;
    if(UA_NodePointer_isLocal(t->targetId)) {
        target = getBrowseTarget(bc, t->targetId);
        if(!target)
            return NULL;
        if(!matchClassMask(target, cp->browseDescription.nodeClassMask)) {
            UA_NODESTORE_RELEASE(bc->server, target);
            return NULL;
        }
        /* Hide targets the Session may not browse, as TranslateBrowsePaths
         * does. They do not count towards the page limit. */
        if(!canBrowseNode(bc->server, target)) {
            UA_NODESTORE_RELEASE(bc->server, target);
            return NULL;
        }
    }
    /* The attributes of a remote target are unknown. Return it regardless of
     * the nodeClassMask with only the ExpandedNodeId and the reference. */

    /* A matching target beyond the page limit is left for BrowseNext. */
    UA_Boolean full = (bc->rr.size >= cp->maxReferences);
    if(!full)
        bc->status = addReferenceDescription(bc, t->targetId, target);
    if(target)
        UA_NODESTORE_RELEASE(bc->server, target);
    if(full)
        return (void*)0x01;
    if(bc->status != UA_STATUSCODE_GOOD) {
        UA_NodePointer_init(&cp->lastTarget);
        return (void*)0x01;
    }

    /* Native iteration resumes after this target. Additional references use
     * the plugin's GUID. */
    if(!cp->nodeReferencesDone) {
        cp->lastTarget = t->targetId;
        cp->lastRefKindIndex = bc->rk->referenceTypeIndex;
        cp->lastRefInverse = bc->rk->isInverse;
    }
    return NULL;
}

/* Consume native references up to the page limit. */
static void
browseWithNode(struct BrowseContext *bc, const UA_NodeHead *head ) {
    ContinuationPoint *cp = bc->cp;
    const UA_BrowseDescription *bd = &cp->browseDescription;

    size_t index = 0;
    UA_NodeReferenceKind *rk;
    while((rk = nextStoredKind(head, &cp->relevantReferences, bd->browseDirection, &index))) {

        /* If the continuation point was previously used, skip forward to the
         * last ReferenceType that was transmitted */
        if(bc->activeCP && rk->referenceTypeIndex != cp->lastRefKindIndex)
            continue;
        if(bc->activeCP && rk->isInverse != cp->lastRefInverse)
            continue;

        /* Skip ahead to the target where the last continuation point stopped.
         * This temporarily modifies rk. */
        UA_ReferenceIdTree left = {NULL}, right = {NULL};
        size_t nextTargetIndex = 0;
        if(bc->activeCP) {
            if(rk->hasRefTree) {
                /* Unzip the tree until the continuation point. All NodeIds
                 * larger than the last target are guaranteed to sit on the
                 * right-hand side. */
                UA_ExpandedNodeId lastEn =
                    UA_NodePointer_toExpandedNodeId(cp->lastTarget);
                UA_ReferenceTargetTreeElem key;
                key.target.targetId = cp->lastTarget;
                key.targetIdHash = UA_ExpandedNodeId_hash(&lastEn);
                ZIP_UNZIP(UA_ReferenceIdTree,
                          (UA_ReferenceIdTree*)&rk->targets.tree.idRoot,
                          &key, &left, &right);
                rk->targets.tree.idRoot = right.root;
            } else {
                /* Iterate over the array to find the match */
                for(; nextTargetIndex < rk->targetsSize; nextTargetIndex++) {
                    UA_ReferenceTarget *t = &rk->targets.array[nextTargetIndex];
                    if(UA_NodePointer_equal(cp->lastTarget, t->targetId))
                        break;
                }
                if(nextTargetIndex == rk->targetsSize) {
                    /* Not found - assume that this reference kind is done */
                    bc->activeCP = false;
                    continue;
                }
                nextTargetIndex++; /* From the last index to the next index */
                rk->targets.array = &rk->targets.array[nextTargetIndex];
                rk->targetsSize -= nextTargetIndex;
            }

            /* Clear cp->lastTarget before it gets overwritten in the following
             * browse steps. */
            UA_NodePointer_clear(&cp->lastTarget);
        }

        /* Iterate over all reference targets */
        bc->rk = rk;
        void *res = UA_NodeReferenceKind_iterate(rk, browseReferenceTargetCallback, bc);

        /* Undo the "skipping ahead" for the continuation point */
        if(bc->activeCP) {
            if(rk->hasRefTree) {
                rk->targets.tree.idRoot =
                    ZIP_ZIP(UA_ReferenceIdTree, left.root, right.root);
            } else {
                /* rk->targets.array = rk->targets.array[-nextTargetIndex]; */
                rk->targets.array = rk->targets.array - nextTargetIndex;
                rk->targetsSize += nextTargetIndex;
                UA_assert(rk->targetsSize > 0);
            }
            bc->activeCP = false;
        }

        /* The iteration was aborted */
        if(res != NULL) {
            /* Aborted with status code good -> the maximum number of browse
             * results was reached. Make a deep copy of the last target for the
             * continuation point. */
            if(bc->status == UA_STATUSCODE_GOOD)
                bc->status = UA_NodePointer_copy(cp->lastTarget, &cp->lastTarget);
            return;
        }
    }

    /* Reset last-target to prevent clearing it up */
    UA_NodePointer_init(&cp->lastTarget);

    /* Browsing the node is done */
    cp->nodeReferencesDone = true;
}

/* Results for a single browsedescription. This is the inner loop for both
 * Browse and BrowseNext. The ContinuationPoint contains all the data used.
 * Including the BrowseDescription. Returns whether there are remaining
 * references. */
static void
browseResolvedNode(struct BrowseContext *bc, const UA_Node *node) {
    /* Is the browsedirection valid? */
    struct ContinuationPoint *cp = bc->cp;
    const UA_BrowseDescription *descr = &cp->browseDescription;
    if(descr->browseDirection != UA_BROWSEDIRECTION_BOTH &&
       descr->browseDirection != UA_BROWSEDIRECTION_FORWARD &&
       descr->browseDirection != UA_BROWSEDIRECTION_INVERSE) {
        bc->status = UA_STATUSCODE_BADBROWSEDIRECTIONINVALID;
        return;
    }

    UA_assert(UA_NodeId_equal(&node->head.nodeId, &descr->nodeId));

    /* Don't reveal that the node exists */
    if(!isNodeVisible(bc->server, &node->head)) {
        bc->status = UA_STATUSCODE_BADNODEIDUNKNOWN;
        return;
    }

    /* Check AccessControl rights */
    if(!canBrowseNode(bc->server, node)) {
        bc->status = UA_STATUSCODE_BADUSERACCESSDENIED;
        return;
    }

    /* BrowseNext still checks source access after the node phase ends. */
    if(cp->nodeReferencesDone)
        return;
    browseWithNode(bc, &node->head);

    /* Is the reference type valid? This is very infrequent. So we only test
     * this if browsing came up empty. If the node has references of that type,
     * we know the reftype to be good. */
    if(bc->rr.size == 0 && !UA_NodeId_isNull(&descr->referenceTypeId)) {
        const UA_Node *reftype =
            UA_NODESTORE_GET_SELECTIVE(bc->server, &descr->referenceTypeId,
                                       UA_NODEATTRIBUTESMASK_NODECLASS,
                                       UA_REFERENCETYPESET_NONE,
                                       UA_BROWSEDIRECTION_INVALID);
        if(!reftype) {
            bc->status = UA_STATUSCODE_BADREFERENCETYPEIDINVALID;
            return;
        }

        UA_Boolean isRef = (reftype->head.nodeClass == UA_NODECLASS_REFERENCETYPE);
        UA_NODESTORE_RELEASE(bc->server, reftype);

        if(!isRef) {
            bc->status = UA_STATUSCODE_BADREFERENCETYPEIDINVALID;
            return;
        }
    }
}

static void
browseNodestore(struct BrowseContext *bc) {
    ContinuationPoint *cp = bc->cp;
    RefResult *rr = &bc->rr;
    const UA_BrowseDescription *bd = &cp->browseDescription;
    UA_Nodestore *ns = bc->server->config.nodestore;

    while(rr->size < cp->maxReferences) {
        ReferenceChunk chunk;
        bc->status = nextChunk(ns, &bd->nodeId, &cp->relevantReferences,
                               bd->browseDirection, &cp->nodestoreContinuationPoint,
                               cp->maxReferences - rr->size, &chunk);
        if(bc->status != UA_STATUSCODE_GOOD)
            return;
        bc->done = UA_Guid_equal(&cp->nodestoreContinuationPoint, &UA_GUID_NULL);
        bc->rk = &chunk.kind;
        UA_NodeReferenceKind_iterate(bc->rk, browseReferenceTargetCallback, bc);
        clearChunk(&chunk);
        if(bc->done || bc->status != UA_STATUSCODE_GOOD)
            return;
    }
}

static void
browsePage(struct BrowseContext *bc, const UA_Node *node, UA_BrowseResult *result) {
    ContinuationPoint *cp = bc->cp;
    if(node) {
        browseResolvedNode(bc, node);
    } else {
        const UA_BrowseDescription *bd = &cp->browseDescription;
        if(cp->nodeReferencesDone) {
            node = UA_NODESTORE_GET_SELECTIVE(bc->server, &bd->nodeId,
                                              UA_NODEATTRIBUTESMASK_NODEID, UA_REFERENCETYPESET_NONE,
                                              UA_BROWSEDIRECTION_INVALID);
        } else {
            node = UA_NODESTORE_GET_SELECTIVE(bc->server, &bd->nodeId,
                                              resultMask2AttributesMask(bd->resultMask),
                                              cp->relevantReferences, bd->browseDirection);
        }
        if(node) {
            browseResolvedNode(bc, node);
            UA_NODESTORE_RELEASE(bc->server, node);
        } else {
            bc->status = UA_STATUSCODE_BADNODEIDUNKNOWN;
        }
    }

    if(bc->status == UA_STATUSCODE_GOOD && cp->nodeReferencesDone) {
        if(bc->server->config.nodestore->getAdditionalReferences)
            browseNodestore(bc);
        else
            bc->done = true;
    }

    result->statusCode = bc->status;
    if(bc->status == UA_STATUSCODE_GOOD && bc->rr.size > 0) {
        result->references = bc->rr.descr;
        result->referencesSize = bc->rr.size;
    } else {
        RefResult_clear(&bc->rr);
        result->references = (UA_ReferenceDescription*)UA_EMPTY_ARRAY_SENTINEL;
    }
}

typedef struct {
    size_t maxReferences;
    ContinuationPoint *lastPriorContinuationPoint;
} BrowseOperationContext;

/* Start to browse with no previous cp */
static void
Operation_BrowseWithContextAndNode(UA_Server *server,
                                   const UA_Node *node,
                                   const void *context_ /* BrowseOperationContext */,
                                   const void *request /* UA_BrowseDescription */,
                                   void *response /* UA_BrowseResult */) {
    UA_Session *session = currentSession(server);
    BrowseOperationContext *context =
        (BrowseOperationContext*)(uintptr_t)context_;
    const UA_BrowseDescription *descr = (const UA_BrowseDescription*)request;
    UA_BrowseResult *result = (UA_BrowseResult*)response;
    /* Stack-allocate a temporary cp */
    ContinuationPoint cp;
    memset(&cp, 0, sizeof(ContinuationPoint));
    cp.maxReferences = context->maxReferences;
    cp.browseDescription = *descr; /* Shallow copy. Deep-copy later if we persist the cp. */

    /* Get the list of relevant reference types */
    result->statusCode =
        referenceTypeIndices(server, &descr->referenceTypeId,
                             &cp.relevantReferences, descr->includeSubtypes);
    if(result->statusCode != UA_STATUSCODE_GOOD)
        return;

    /* Prepare the context */
    struct BrowseContext bc;
    bc.cp = &cp;
    bc.server = server;
    bc.status = UA_STATUSCODE_GOOD;
    bc.done = false;
    bc.activeCP = false;
    result->statusCode = RefResult_init(&bc.rr);
    if(result->statusCode != UA_STATUSCODE_GOOD)
        return;

    browsePage(&bc, node, result);
    if(bc.status != UA_STATUSCODE_GOOD || bc.done) {
        UA_NodePointer_clear(&cp.lastTarget);
        return;
    }

    /* Persist the continuation point */

    ContinuationPoint *cp2 = NULL;
    UA_Guid *ident = NULL;
    UA_StatusCode retval = UA_STATUSCODE_GOOD;

    /* Enough space for the continuation point? */
    if(session->continuationPointsSize >= UA_MAXCONTINUATIONPOINTS) {
        /* Reclaim the oldest continuation point from a prior Browse request.
         * Points created by other operations in this request are not eligible. */
        if(!context->lastPriorContinuationPoint) {
            retval = UA_STATUSCODE_BADNOCONTINUATIONPOINTS;
            goto cleanup;
        }

        ContinuationPoint *reclaimed =
            TAILQ_FIRST(&session->continuationPoints);
        if(reclaimed == context->lastPriorContinuationPoint)
            context->lastPriorContinuationPoint = NULL;
        TAILQ_REMOVE(&session->continuationPoints, reclaimed, pointers);
        ContinuationPoint_clear(reclaimed);
        UA_free(reclaimed);
        --session->continuationPointsSize;
    }

    /* Allocate and fill the data structure */
    cp2 = (ContinuationPoint*)UA_calloc(1, sizeof(ContinuationPoint));
    if(!cp2) {
        retval = UA_STATUSCODE_BADOUTOFMEMORY;
        goto cleanup;
    }

    /* The BrowseDescription is only a shallow copy so far */
    retval = UA_BrowseDescription_copy(descr, &cp2->browseDescription);
    if(retval != UA_STATUSCODE_GOOD)
        goto cleanup;
    cp2->maxReferences = cp.maxReferences;
    cp2->relevantReferences = cp.relevantReferences;
    cp2->lastTarget = cp.lastTarget; /* Move the (deep) copy */
    UA_NodePointer_init(&cp.lastTarget); /* No longer clear below (cleanup) */
    cp2->lastRefKindIndex = cp.lastRefKindIndex;
    cp2->lastRefInverse = cp.lastRefInverse;
    cp2->nodeReferencesDone = cp.nodeReferencesDone;
    cp2->nodestoreContinuationPoint = cp.nodestoreContinuationPoint;

    /* Create a random bytestring via a Guid */
    ident = UA_Guid_new();
    if(!ident) {
        retval = UA_STATUSCODE_BADOUTOFMEMORY;
        goto cleanup;
    }
    *ident = UA_Guid_random();
    cp2->identifier.data = (UA_Byte*)ident;
    cp2->identifier.length = sizeof(UA_Guid);

    /* Return the cp identifier */
    retval = UA_ByteString_copy(&cp2->identifier, &result->continuationPoint);
    if(retval != UA_STATUSCODE_GOOD)
        goto cleanup;

    /* Attach the cp to the session */
    TAILQ_INSERT_TAIL(&session->continuationPoints, cp2, pointers);
    ++session->continuationPointsSize;
    return;

 cleanup:
    if(cp2) {
        ContinuationPoint_clear(cp2);
        UA_free(cp2);
    }
    UA_NodePointer_clear(&cp.lastTarget);
    UA_BrowseResult_clear(result);
    result->statusCode = retval;
}

static void
Operation_BrowseWithContext(UA_Server *server,
                            const void *context /* BrowseOperationContext */,
                            const void *request /* UA_BrowseDescription */,
                            void *response /* UA_BrowseResult */) {
    Operation_BrowseWithContextAndNode(server, NULL, context, request, response);
}

/* Node management needs every match under the caller's access rights. */
UA_BrowseResult
browseAll(UA_Server *server, const UA_BrowseDescription *bd) {
    UA_LOCK_ASSERT(&server->serviceMutex);
    UA_BrowseResult result;
    UA_BrowseResult_init(&result);
    BrowseOperationContext context = {SIZE_MAX, NULL};
    Operation_BrowseWithContext(server, &context, bd, &result);
    return result;
}

/* Apply the server's page limit to public Browse operations. */
static BrowseOperationContext
browsePageContext(UA_Server *server, UA_UInt32 requested) {
    UA_Session *session = currentSession(server);
    UA_UInt32 limit = server->config.maxReferencesPerNode;
    if(limit != 0 && (requested == 0 || requested > limit))
        requested = limit;
    BrowseOperationContext context = {
        requested == 0 ? UA_INT32_MAX : requested,
        TAILQ_LAST(&session->continuationPoints, ContinuationPointQueue)};
    return context;
}

void
Operation_BrowseWithNode(UA_Server *server,
                         const UA_Node *node,
                         const void *context /* UA_UInt32 */,
                         const void *request /* UA_BrowseDescription */,
                         void *response /* UA_BrowseResult */) {
    UA_LOCK_ASSERT(&server->serviceMutex);
    const UA_UInt32 *maxrefs = (const UA_UInt32*)context;
    BrowseOperationContext browseContext = browsePageContext(server, *maxrefs);
    Operation_BrowseWithContextAndNode(server, node, &browseContext,
                                       request, response);
}

UA_Boolean
Service_Browse(UA_Server *server,
               const void *request_, void *response_) {
    const UA_BrowseRequest *request = (const UA_BrowseRequest*)request_;
    UA_BrowseResponse *response = (UA_BrowseResponse*)response_;
    UA_Session *session = getServiceSession(server, &response->responseHeader.serviceResult);
    if(!session)
        return true;
    UA_LOG_DEBUG_SESSION(server->config.logging, session, "Processing BrowseRequest");

    /* Test the number of operations in the request */
    if(server->config.maxNodesPerBrowse != 0 &&
       request->nodesToBrowseSize > server->config.maxNodesPerBrowse) {
        response->responseHeader.serviceResult = UA_STATUSCODE_BADTOOMANYOPERATIONS;
        return true;
    }

    /* No views supported at the moment */
    if(!UA_NodeId_isNull(&request->view.viewId)) {
        response->responseHeader.serviceResult = UA_STATUSCODE_BADVIEWIDUNKNOWN;
        return true;
    }

    BrowseOperationContext context =
        browsePageContext(server, request->requestedMaxReferencesPerNode);

    response->responseHeader.serviceResult =
        processServiceOperations(server,
                                 Operation_BrowseWithContext,
                                 &context,
                                 &request->nodesToBrowseSize,
                                 &UA_TYPES[UA_TYPES_BROWSEDESCRIPTION],
                                 &response->resultsSize,
                                 &UA_TYPES[UA_TYPES_BROWSERESULT]);
    return true;
}

UA_BrowseResult
browse(UA_Server *server, UA_UInt32 maxReferences, const UA_BrowseDescription *bd) {
    UA_LOCK_ASSERT(&server->serviceMutex);
    UA_BrowseResult result;
    UA_BrowseResult_init(&result);
    if(getServiceSession(server, &result.statusCode))
        Operation_BrowseWithNode(server, NULL, &maxReferences, bd, &result);
    return result;
}

UA_BrowseResult
UA_Server_browse(UA_Server *server, UA_UInt32 maxReferences,
                 const UA_BrowseDescription *bd) {
    lockServer(server);
    UA_BrowseResult result = browse(server, maxReferences, bd);
    unlockServer(server);
    return result;
}

static void
Operation_BrowseNext(UA_Server *server,
                     const void *context /* UA_Boolean */,
                     const void *request /* UA_ByteString */,
                     void *response /* UA_BrowseResult */) {
    UA_Session *session = currentSession(server);
    const UA_Boolean *releaseContinuationPoints = (const UA_Boolean*)context;
    const UA_ByteString *continuationPoint = (const UA_ByteString*)request;
    UA_BrowseResult *result = (UA_BrowseResult*)response;
    /* Find the continuation point */
    ContinuationPoint *cp = NULL;
    TAILQ_FOREACH(cp, &session->continuationPoints, pointers) {
        if(UA_ByteString_equal(&cp->identifier, continuationPoint))
            break;
    }
    if(!cp) {
        result->statusCode = UA_STATUSCODE_BADCONTINUATIONPOINTINVALID;
        return;
    }

    if(*releaseContinuationPoints)
        goto remove_cp;

    /* Prepare the context */
    struct BrowseContext bc;
    bc.cp = cp;
    bc.server = server;
    bc.status = UA_STATUSCODE_GOOD;
    bc.done = false;
    bc.activeCP = true;
    result->statusCode = RefResult_init(&bc.rr);
    if(result->statusCode != UA_STATUSCODE_GOOD)
        return;

    browsePage(&bc, NULL, result);
    if(bc.status != UA_STATUSCODE_GOOD || bc.done)
        goto remove_cp;

    /* Return the cp identifier to signal that there are references left */
    bc.status = UA_ByteString_copy(&cp->identifier, &result->continuationPoint);
    if(bc.status != UA_STATUSCODE_GOOD) {
        UA_BrowseResult_clear(result);
        result->statusCode = bc.status;
        goto remove_cp;
    }
    return;

 remove_cp:
    /* Remove the cp */
    TAILQ_REMOVE(&session->continuationPoints, cp, pointers);
    ContinuationPoint_clear(cp);
    UA_free(cp);
    --session->continuationPointsSize;
}

UA_Boolean
Service_BrowseNext(UA_Server *server,
                   const void *request_, void *response_) {
    const UA_BrowseNextRequest *request = (const UA_BrowseNextRequest*)request_;
    UA_BrowseNextResponse *response = (UA_BrowseNextResponse*)response_;
    UA_Session *session = getServiceSession(server, &response->responseHeader.serviceResult);
    if(!session)
        return true;
    UA_LOG_DEBUG_SESSION(server->config.logging, session,
                         "Processing BrowseNextRequest");

    UA_Boolean releaseContinuationPoints =
        request->releaseContinuationPoints; /* request is const */
    response->responseHeader.serviceResult =
        processServiceOperations(server,
                                 Operation_BrowseNext,
                                 &releaseContinuationPoints,
                                 &request->continuationPointsSize,
                                 &UA_TYPES[UA_TYPES_BYTESTRING],
                                 &response->resultsSize,
                                 &UA_TYPES[UA_TYPES_BROWSERESULT]);
    return true;
}

UA_BrowseResult
UA_Server_browseNext(UA_Server *server, UA_Boolean releaseContinuationPoint,
                     const UA_ByteString *continuationPoint) {
    UA_BrowseResult result;
    UA_BrowseResult_init(&result);
    lockServer(server);
    if(getServiceSession(server, &result.statusCode))
        Operation_BrowseNext(server, &releaseContinuationPoint,
                             continuationPoint, &result);
    unlockServer(server);
    return result;
}

/***********************/
/* TranslateBrowsePath */
/***********************/

/* Add all entries for the hash. There are possible duplicates due to hash
 * collisions. The full browsename is checked afterwards. */
struct BrowsePathStep {
    RefTree *next;
    UA_StatusCode status;
};

static void *
addBrowseHashTarget(void *context, UA_ReferenceTarget *target) {
    struct BrowsePathStep *step = (struct BrowsePathStep*)context;
    step->status = RefTree_add(step->next, target->targetId, NULL);
    return (step->status == UA_STATUSCODE_GOOD) ? NULL : step;
}

static UA_StatusCode
walkBrowsePathElement(UA_Server *server,
                      const UA_RelativePath *path, const size_t pathIndex,
                      UA_UInt32 nodeClassMask, const UA_QualifiedName *lastBrowseName,
                      UA_BrowsePathResult *result, RefTree *current, RefTree *next,
                      const UA_Node *resolvedNode) {
    /* For the next level. Note the difference from lastBrowseName */
    const UA_RelativePathElement *elem = &path->elements[pathIndex];
    UA_UInt32 browseNameHash = UA_QualifiedName_hash(&elem->targetName);

    /* Get the relevant ReferenceTypes */
    UA_ReferenceTypeSet refTypes;
    UA_StatusCode res =
        referenceTypeIndices(server, &elem->referenceTypeId,
                             &refTypes, elem->includeSubtypes);
    if(res != UA_STATUSCODE_GOOD)
        return UA_STATUSCODE_BADNOMATCH;

    /* Loop over all Nodes in the current depth level */
    for(size_t i = 0; i < current->size; i++) {
        /* Remote Node. Immediately add to the results with the
         * RemainingPathIndex set. */
        if(!UA_ExpandedNodeId_isLocal(&current->targets[i])) {
            /* Increase the size of the results array */
            UA_BrowsePathTarget *tmpResults = (UA_BrowsePathTarget*)
                UA_realloc(result->targets, sizeof(UA_BrowsePathTarget) *
                           (result->targetsSize + 1));
            if(!tmpResults)
                return UA_STATUSCODE_BADOUTOFMEMORY;
            result->targets = tmpResults;

            /* Copy over the result */
            UA_BrowsePathTarget *newEntry = &result->targets[result->targetsSize];
            res = UA_ExpandedNodeId_copy(&current->targets[i], &newEntry->targetId);
            newEntry->remainingPathIndex = (UA_UInt32)pathIndex;
            result->targetsSize++;
            if(res != UA_STATUSCODE_GOOD)
                break;
            continue;
        }

        /* Local Node. Add to the tree of results at the next depth. Get only
         * the NodeClass + BrowseName attribute and the selected ReferenceTypes
         * if the nodestore supports that. */
        UA_Boolean releaseNode = true;
        const UA_Node *node = NULL;
        if(resolvedNode &&
           UA_NodeId_equal(&resolvedNode->head.nodeId,
                           &current->targets[i].nodeId)) {
            node = resolvedNode;
            releaseNode = false;
        } else {
            node = UA_NODESTORE_GET_SELECTIVE(
                server, &current->targets[i].nodeId,
                UA_NODEATTRIBUTESMASK_NODEID | UA_NODEATTRIBUTESMASK_NODECLASS |
                UA_NODEATTRIBUTESMASK_BROWSENAME,
                refTypes,
                elem->isInverse ? UA_BROWSEDIRECTION_INVERSE :
                                  UA_BROWSEDIRECTION_FORWARD);
        }
        if(!node)
            continue;

        /* Check intermediate nodes as well as the final target. */
        if(!canBrowseNode(server, node)) {
            if(releaseNode)
                UA_NODESTORE_RELEASE(server, node);
            continue;
        }

        /* Test whether the node fits the class mask */
        UA_Boolean skip = !matchClassMask(node, nodeClassMask);

        /* Does the BrowseName match for the current node (not the references
         * going out here) */
        skip |= (lastBrowseName &&
                 !UA_QualifiedName_equal(lastBrowseName, &node->head.browseName));

        if(skip) {
            if(releaseNode)
                UA_NODESTORE_RELEASE(server, node);
            continue;
        }

        struct BrowsePathStep step = {next, UA_STATUSCODE_GOOD};
        UA_BrowseDirection direction = elem->isInverse ?
            UA_BROWSEDIRECTION_INVERSE : UA_BROWSEDIRECTION_FORWARD;
        res = iterateReferences(server, &node->head, &refTypes, direction,
                                &browseNameHash, addBrowseHashTarget, &step);
        if(releaseNode)
            UA_NODESTORE_RELEASE(server, node);
        if(res != UA_STATUSCODE_GOOD)
            return res;
        if(step.status != UA_STATUSCODE_GOOD)
            return step.status;
    }
    return res;
}

static void
Operation_TranslateBrowsePathToNodeIdsWithNode(
    UA_Server *server, const UA_Node *startingNode,
    const void *context /* UA_UInt32 */,
    const void *request /* UA_BrowsePath */,
    void *response /* UA_BrowsePathResult */) {
    const UA_UInt32 *nodeClassMask = (const UA_UInt32*)context;
    const UA_BrowsePath *path = (const UA_BrowsePath*)request;
    UA_BrowsePathResult *result = (UA_BrowsePathResult*)response;
    UA_LOCK_ASSERT(&server->serviceMutex);

    if(path->relativePath.elementsSize == 0) {
        result->statusCode = UA_STATUSCODE_BADNOTHINGTODO;
        return;
    }

    /* RelativePath elements must not have an empty targetName */
    for(size_t i = 0; i < path->relativePath.elementsSize; ++i) {
        if(UA_QualifiedName_isNull(&path->relativePath.elements[i].targetName)) {
            result->statusCode = UA_STATUSCODE_BADBROWSENAMEINVALID;
            return;
        }
    }

    /* Check if the starting node exists unless it is already resolved. */
    if(startingNode) {
        UA_assert(UA_NodeId_equal(&startingNode->head.nodeId,
                                  &path->startingNode));
    } else {
        const UA_Node *node =
            UA_NODESTORE_GET_SELECTIVE(server, &path->startingNode,
                                       UA_NODEATTRIBUTESMASK_NONE,
                                       UA_REFERENCETYPESET_NONE,
                                       UA_BROWSEDIRECTION_INVALID);
        if(!node) {
            result->statusCode = UA_STATUSCODE_BADNODEIDUNKNOWN;
            return;
        }
        /* Handle a hidden starting node like a missing node */
        UA_Boolean visible = isNodeVisible(server, &node->head);
        UA_NODESTORE_RELEASE(server, node);
        if(!visible) {
            result->statusCode = UA_STATUSCODE_BADNODEIDUNKNOWN;
            return;
        }
    }

    /* Create two RefTrees that are alternated between path elements */
    RefTree rt1;
    RefTree rt2;
    RefTree *current = &rt1;
    RefTree *next = &rt2;
    RefTree *tmp;
    result->statusCode |= RefTree_init(&rt1);
    result->statusCode |= RefTree_init(&rt2);
    UA_BrowsePathTarget *tmpResults = NULL;
    UA_QualifiedName *browseNameFilter = NULL;
    if(result->statusCode != UA_STATUSCODE_GOOD)
        goto cleanup;

    /* Copy the starting node into next */
    result->statusCode = RefTree_addNodeId(next, &path->startingNode, NULL);
    if(result->statusCode != UA_STATUSCODE_GOOD)
        goto cleanup;

    /* Walk the path elements. Retrieve the nodes only once from the NodeStore.
     * Hence the BrowseName is checked with one element "delay". */
    for(size_t i = 0; i < path->relativePath.elementsSize; i++) {
        /* Switch the trees */
        tmp = current;
        current = next;
        next = tmp;

        /* Clear up current, keep the capacity */
        for(size_t j = 0; j < next->size; j++)
            UA_ExpandedNodeId_clear(&next->targets[j]);
        next->size = 0;
        ZIP_INIT(&next->head);

        /* Do this check after next->size has been set to zero */
        if(current->size == 0)
            break;

        /* Walk element for all NodeIds in the "current" tree.
         * Puts new results in the "next" tree. */
        result->statusCode =
            walkBrowsePathElement(server, &path->relativePath, i,
                                  *nodeClassMask, browseNameFilter, result,
                                  current, next, i == 0 ? startingNode : NULL);
        if(result->statusCode != UA_STATUSCODE_GOOD)
            goto cleanup;

        browseNameFilter = &path->relativePath.elements[i].targetName;
    }

    /* Allocate space for the results array */
    tmpResults = (UA_BrowsePathTarget*)
        UA_realloc(result->targets, sizeof(UA_BrowsePathTarget) *
                   (result->targetsSize + next->size));
    if(!tmpResults && next->size > 0) {
        result->statusCode = UA_STATUSCODE_BADOUTOFMEMORY;
        goto cleanup;
    }
    result->targets = tmpResults;

    for(size_t k = 0; k < next->size; k++) {
        /* Never resolve a remote target using a coincident local NodeId. */
        if(!UA_ExpandedNodeId_isLocal(&next->targets[k]))
            continue;
        /* Check the BrowseName. It has been filtered only via its hash so far.
         * Get only the BrowseName attribute if the nodestore supports that. */
        const UA_Node *node =
            UA_NODESTORE_GET_SELECTIVE(server, &next->targets[k].nodeId,
                                       UA_NODEATTRIBUTESMASK_NODEID |
                                       UA_NODEATTRIBUTESMASK_BROWSENAME,
                                       UA_REFERENCETYPESET_NONE,
                                       UA_BROWSEDIRECTION_INVALID);
        if(!node)
            continue;

        if(!canBrowseNode(server, node)) {
            UA_NODESTORE_RELEASE(server, node);
            continue;
        }

        UA_Boolean match = UA_QualifiedName_equal(browseNameFilter, &node->head.browseName);
        UA_NODESTORE_RELEASE(server, node);
        if(!match)
            continue;

        /* Move the target to the results array */
        result->targets[result->targetsSize].targetId = next->targets[k];
        result->targets[result->targetsSize].remainingPathIndex = UA_UINT32_MAX;
        UA_ExpandedNodeId_init(&next->targets[k]);
        result->targetsSize++;
    }

    /* No results => BadNoMatch status code */
    if(result->targetsSize == 0 && result->statusCode == UA_STATUSCODE_GOOD)
        result->statusCode = UA_STATUSCODE_BADNOMATCH;

    /* Clean up the temporary arrays and the targets */
 cleanup:
    RefTree_clear(&rt1);
    RefTree_clear(&rt2);
    if(result->statusCode != UA_STATUSCODE_GOOD) {
        for(size_t i = 0; i < result->targetsSize; ++i)
            UA_BrowsePathTarget_clear(&result->targets[i]);
        if(result->targets)
            UA_free(result->targets);
        result->targets = NULL;
        result->targetsSize = 0;
    }
}

static void
Operation_TranslateBrowsePathToNodeIds(UA_Server *server,
                                       const void *context /* UA_UInt32 */,
                                       const void *request /* UA_BrowsePath */,
                                       void *response /* UA_BrowsePathResult */) {
    Operation_TranslateBrowsePathToNodeIdsWithNode(
        server, NULL, context, request, response);
}

static UA_BrowsePathResult
translateBrowsePath(UA_Server *server, const UA_Node *startingNode, UA_UInt32 nodeClassMask,
                    const UA_BrowsePath *path) {
    UA_BrowsePathResult result;
    UA_BrowsePathResult_init(&result);
    Operation_TranslateBrowsePathToNodeIdsWithNode(server, startingNode, &nodeClassMask,
                                                   path, &result);
    return result;
}

UA_BrowsePathResult
translateBrowsePathToNodeIds(UA_Server *server, const UA_BrowsePath *path) {
    return translateBrowsePath(server, NULL, 0, path);
}

/* A one-step lookup needs neither the two RefTrees of TranslateBrowsePaths
 * nor the descriptions of Browse. Keep the matching node borrowed. */
struct FindChild {
    UA_Server *server;
    const UA_QualifiedName *name;
    UA_UInt32 classMask;
    UA_Boolean checkAccess;
    const UA_Node *known;
    const UA_Node *match;
};

/* A held child already has the desired class and full name. */
static UA_INLINE UA_Boolean
matchKnownChild(struct FindChild *ctx, UA_ReferenceTarget *target) {
    if(!UA_NodePointer_equal(target->targetId,
                             UA_NodePointer_fromNodeId(&ctx->known->head.nodeId)))
        return false;
    ctx->match = ctx->known;
    return true;
}

static void *
matchChild(void *context, UA_ReferenceTarget *target) {
    struct FindChild *ctx = (struct FindChild*)context;
    if(!UA_NodePointer_isLocal(target->targetId))
        return NULL;

    if(ctx->known && matchKnownChild(ctx, target))
        return ctx;

    UA_UInt32 attrs = UA_NODEATTRIBUTESMASK_NODEID | UA_NODEATTRIBUTESMASK_NODECLASS |
        UA_NODEATTRIBUTESMASK_BROWSENAME;
    if(ctx->known)
        attrs |= UA_NODEATTRIBUTESMASK_EXECUTABLE;
    const UA_Node *child = UA_NODESTORE_GETFROMREF_SELECTIVE(
        ctx->server, target->targetId, attrs, UA_REFERENCETYPESET_NONE,
        UA_BROWSEDIRECTION_INVALID);
    if(!child)
        return NULL;
    if(matchClassMask(child, ctx->classMask) &&
       UA_QualifiedName_equal(ctx->name, &child->head.browseName) &&
       (!ctx->checkAccess || canBrowseNode(ctx->server, child))) {
        ctx->match = child;
        return ctx;
    }
    UA_NODESTORE_RELEASE(ctx->server, child);
    return NULL;
}

static UA_StatusCode
findChildFrom(struct FindChild *ctx, const UA_NodeHead *parent, size_t index,
              const UA_ReferenceTypeSet *types, UA_UInt32 hash) {
    return iterateReferencesFrom(ctx->server, parent, index, types,
                                 UA_BROWSEDIRECTION_FORWARD, &hash, matchChild, ctx);
}

/* Prefer the exact reference type. Only resolve its subtype bitset on a miss. */
static UA_StatusCode
findChildWithSubtypes(struct FindChild *ctx, const UA_NodeHead *parent,
                      UA_Byte refType) {
    UA_ReferenceTypeSet types = UA_REFTYPESET(refType);
    size_t index = 0;
    UA_NodeReferenceKind *rk =
        nextStoredKind(parent, &types, UA_BROWSEDIRECTION_FORWARD, &index);

    /* No earlier child can override the first array entry. Its NodeId
     * is enough to recognize the held child without hashing its name. */
    if(ctx->known && rk && !rk->hasRefTree && rk->targetsSize &&
       matchKnownChild(ctx, rk->targets.array))
        return UA_STATUSCODE_GOOD;
    UA_UInt32 hash = UA_QualifiedName_hash(ctx->name);
    if(rk && iterateTargets(rk, &hash, matchChild, ctx))
        return UA_STATUSCODE_GOOD;
    UA_StatusCode res = findChildFrom(ctx, parent, index, &types, hash);
    if(res != UA_STATUSCODE_GOOD || ctx->match)
        return res;

    const UA_NodeId *refTypeId = UA_NODESTORE_GETREFERENCETYPEID(ctx->server, refType);
    if(!refTypeId)
        return UA_STATUSCODE_BADREFERENCETYPEIDINVALID;
    res = referenceTypeIndices(ctx->server, refTypeId, &types, true);
    if(res != UA_STATUSCODE_GOOD)
        return res;
    /* Do not ask the nodestore twice for the same references. */
    types.bits[refType / 32] &= ~((UA_UInt32)1 << (refType % 32));
    if(memcmp(&types, &UA_REFERENCETYPESET_NONE, sizeof(types)) == 0)
        return UA_STATUSCODE_BADNOTFOUND;
    res = findChildFrom(ctx, parent, 0, &types, hash);
    return (res == UA_STATUSCODE_GOOD && !ctx->match) ? UA_STATUSCODE_BADNOTFOUND : res;
}

UA_StatusCode
resolveKnownChild(UA_Server *server, const UA_Node *parent, const UA_Node *child,
                  UA_Byte refType, const UA_Node **result) {
    struct FindChild ctx = {server, &child->head.browseName, child->head.nodeClass,
                            false, child, NULL};
    UA_StatusCode res = findChildWithSubtypes(&ctx, &parent->head, refType);
    *result = ctx.match;
    return res;
}

UA_StatusCode
findChildByBrowsename(UA_Server *server, const UA_NodeId parentId,
                      UA_NodeClass nodeClassMask, UA_Byte refType,
                      const UA_QualifiedName *browseName,
                      UA_NodeId *outChildNodeId) {
    const UA_Node *parent = UA_NODESTORE_GET_SELECTIVE(server, &parentId,
        UA_NODEATTRIBUTESMASK_NODEID, UA_REFERENCETYPESET_ALL, UA_BROWSEDIRECTION_FORWARD);
    if(!parent)
        return UA_STATUSCODE_BADNODEIDUNKNOWN;
    struct FindChild ctx = {server, browseName, nodeClassMask, false, NULL, NULL};
    UA_StatusCode res = findChildWithSubtypes(&ctx, &parent->head, refType);
    UA_NODESTORE_RELEASE(server, parent);
    if(res == UA_STATUSCODE_GOOD) {
        res = UA_NodeId_copy(&ctx.match->head.nodeId, outChildNodeId);
        UA_NODESTORE_RELEASE(server, ctx.match);
    }
    return res;
}

UA_StatusCode
browseSingleTarget(UA_Server *server, UA_NodeId origin, UA_NodeId referenceType,
                   UA_QualifiedName targetName, UA_NodeId *target) {
    if(UA_QualifiedName_isNull(&targetName))
        return UA_STATUSCODE_BADBROWSENAMEINVALID;
    UA_ReferenceTypeSet types;
    if(referenceTypeIndices(server, &referenceType, &types, false) != UA_STATUSCODE_GOOD)
        return UA_STATUSCODE_BADNOMATCH;
    const UA_Node *parent = UA_NODESTORE_GET_SELECTIVE(server, &origin,
        UA_NODEATTRIBUTESMASK_NODEID | UA_NODEATTRIBUTESMASK_NODECLASS,
        types, UA_BROWSEDIRECTION_FORWARD);
    if(!parent)
        return UA_STATUSCODE_BADNODEIDUNKNOWN;
    struct FindChild ctx = {server, &targetName, UA_NODECLASS_UNSPECIFIED, true, NULL, NULL};
    UA_StatusCode res = UA_STATUSCODE_BADNOMATCH;
    if(canBrowseNode(server, parent))
        res = findChildFrom(&ctx, &parent->head, 0, &types, UA_QualifiedName_hash(&targetName));
    UA_NODESTORE_RELEASE(server, parent);
    if(res != UA_STATUSCODE_GOOD)
        return res;
    if(!ctx.match)
        return UA_STATUSCODE_BADNOMATCH;
    res = UA_NodeId_copy(&ctx.match->head.nodeId, target);
    UA_NODESTORE_RELEASE(server, ctx.match);
    return res;
}

UA_BrowsePathResult
translateBrowsePathToNodeIdsWithNode(UA_Server *server, const UA_Node *node,
                                     const UA_BrowsePath *path) {
    return translateBrowsePath(server, node, 0, path);
}

UA_BrowsePathResult
UA_Server_translateBrowsePathToNodeIds(UA_Server *server,
                                       const UA_BrowsePath *browsePath) {
    lockServer(server);
    UA_BrowsePathResult result;
    UA_BrowsePathResult_init(&result);
    if(getServiceSession(server, &result.statusCode))
        result = translateBrowsePathToNodeIds(server, browsePath);
    unlockServer(server);
    return result;
}

UA_Boolean
Service_TranslateBrowsePathsToNodeIds(UA_Server *server,
                                      const void *request_, void *response_) {
    const UA_TranslateBrowsePathsToNodeIdsRequest *request =
        (const UA_TranslateBrowsePathsToNodeIdsRequest*)request_;
    UA_TranslateBrowsePathsToNodeIdsResponse *response =
        (UA_TranslateBrowsePathsToNodeIdsResponse*)response_;
    UA_Session *session = getServiceSession(server, &response->responseHeader.serviceResult);
    if(!session)
        return true;
    UA_LOG_DEBUG_SESSION(server->config.logging, session,
                         "Processing TranslateBrowsePathsToNodeIdsRequest");

    /* Test the number of operations in the request */
    if(server->config.maxNodesPerTranslateBrowsePathsToNodeIds != 0 &&
       request->browsePathsSize > server->config.maxNodesPerTranslateBrowsePathsToNodeIds) {
        response->responseHeader.serviceResult = UA_STATUSCODE_BADTOOMANYOPERATIONS;
        return true;
    }

    UA_UInt32 nodeClassMask = 0; /* All node classes */
    response->responseHeader.serviceResult =
        processServiceOperations(server,
                                 Operation_TranslateBrowsePathToNodeIds,
                                 &nodeClassMask, &request->browsePathsSize,
                                 &UA_TYPES[UA_TYPES_BROWSEPATH], &response->resultsSize,
                                 &UA_TYPES[UA_TYPES_BROWSEPATHRESULT]);
    return true;
}

UA_BrowsePathResult
browseSimplifiedBrowsePath(UA_Server *server, const UA_NodeId origin,
                           size_t browsePathSize, const UA_QualifiedName *browsePath) {
    UA_LOCK_ASSERT(&server->serviceMutex);

    UA_BrowsePathResult bpr;
    UA_BrowsePathResult_init(&bpr);
    if(browsePathSize > UA_MAX_TREE_RECURSE) {
        UA_LOG_WARNING(server->config.logging, UA_LOGCATEGORY_SERVER,
                       "Simplified Browse Path too long");
        bpr.statusCode = UA_STATUSCODE_BADINTERNALERROR;
        return bpr;
    }

    /* Construct the BrowsePath */
    UA_BrowsePath bp;
    UA_BrowsePath_init(&bp);
    bp.startingNode = origin;

    UA_RelativePathElement rpe[UA_MAX_TREE_RECURSE];
    memset(rpe, 0, sizeof(UA_RelativePathElement) * browsePathSize);
    for(size_t j = 0; j < browsePathSize; j++) {
        rpe[j].referenceTypeId = UA_NODEID_NUMERIC(0, UA_NS0ID_HIERARCHICALREFERENCES);
        rpe[j].includeSubtypes = true;
        rpe[j].targetName = browsePath[j];
    }
    bp.relativePath.elements = rpe;
    bp.relativePath.elementsSize = browsePathSize;

    /* Browse */
    UA_UInt32 nodeClassMask = UA_NODECLASS_OBJECT | UA_NODECLASS_VARIABLE | UA_NODECLASS_OBJECTTYPE;

    bpr = translateBrowsePath(server, NULL, nodeClassMask, &bp);

    /* Drop targets on another server. Their path is not resolved and the
     * callers of the simplified form use the target as a local NodeId, which
     * can address an unrelated local Node with the same identifier. A stored
     * reference to a remote target has the BrowseName hash zero, so it is
     * reached from any path element whose BrowseName hashes to zero.
     *
     * Keep the order of the remaining targets and move an entry only after a
     * remote target has been dropped before it. A result without remote
     * targets is left untouched. */
    if(bpr.targets) {
        size_t resolved = 0;
        for(size_t j = 0; j < bpr.targetsSize; j++) {
            if(!UA_ExpandedNodeId_isLocal(&bpr.targets[j].targetId)) {
                UA_BrowsePathTarget_clear(&bpr.targets[j]);
                continue;
            }
            if(resolved != j)
                bpr.targets[resolved] = bpr.targets[j];
            resolved++;
        }
        bpr.targetsSize = resolved;
    }
    if(bpr.targetsSize == 0 && bpr.statusCode == UA_STATUSCODE_GOOD)
        bpr.statusCode = UA_STATUSCODE_BADNOMATCH;
    return bpr;
}

UA_BrowsePathResult
UA_Server_browseSimplifiedBrowsePath(UA_Server *server, const UA_NodeId origin,
                           size_t browsePathSize, const UA_QualifiedName *browsePath) {
    lockServer(server);
    UA_BrowsePathResult bpr;
    UA_BrowsePathResult_init(&bpr);
    if(getServiceSession(server, &bpr.statusCode))
        bpr = browseSimplifiedBrowsePath(server, origin, browsePathSize, browsePath);
    unlockServer(server);
    return bpr;
}

/************/
/* Register */
/************/

UA_Boolean
Service_RegisterNodes(UA_Server *server,
                      const void *request_, void *response_) {
    const UA_RegisterNodesRequest *request = (const UA_RegisterNodesRequest*)request_;
    UA_RegisterNodesResponse *response = (UA_RegisterNodesResponse*)response_;
    UA_Session *session = getServiceSession(server, &response->responseHeader.serviceResult);
    if(!session)
        return true;
    UA_LOG_DEBUG_SESSION(server->config.logging, session,
                         "Processing RegisterNodesRequest");

    //TODO: hang the nodeids to the session if really needed
    if(request->nodesToRegisterSize == 0) {
        response->responseHeader.serviceResult = UA_STATUSCODE_BADNOTHINGTODO;
        return true;
    }

    /* Test the number of operations in the request */
    if(server->config.maxNodesPerRegisterNodes != 0 &&
       request->nodesToRegisterSize > server->config.maxNodesPerRegisterNodes) {
        response->responseHeader.serviceResult = UA_STATUSCODE_BADTOOMANYOPERATIONS;
        return true;
    }

    response->responseHeader.serviceResult =
        UA_Array_copy(request->nodesToRegister, request->nodesToRegisterSize,
                      (void**)&response->registeredNodeIds, &UA_TYPES[UA_TYPES_NODEID]);
    if(response->responseHeader.serviceResult == UA_STATUSCODE_GOOD)
        response->registeredNodeIdsSize = request->nodesToRegisterSize;

    return true;
}

UA_Boolean
Service_UnregisterNodes(UA_Server *server,
                        const void *request_, void *response_) {
    const UA_UnregisterNodesRequest *request = (const UA_UnregisterNodesRequest*)request_;
    UA_UnregisterNodesResponse *response = (UA_UnregisterNodesResponse*)response_;
    UA_Session *session = getServiceSession(server, &response->responseHeader.serviceResult);
    if(!session)
        return true;
    UA_LOG_DEBUG_SESSION(server->config.logging, session,
                         "Processing UnRegisterNodesRequest");

    if(request->nodesToUnregisterSize == 0) {
        response->responseHeader.serviceResult = UA_STATUSCODE_BADNOTHINGTODO;
    } else if(server->config.maxNodesPerRegisterNodes != 0 &&
              request->nodesToUnregisterSize > server->config.maxNodesPerRegisterNodes) {
        response->responseHeader.serviceResult = UA_STATUSCODE_BADTOOMANYOPERATIONS;
    }

    return true;
}
