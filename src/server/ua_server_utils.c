/* This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/.
 *
 *    Copyright 2016-2017 (c) Fraunhofer IOSB (Author: Julius Pfrommer)
 *    Copyright 2016 (c) Lorenz Haas
 *    Copyright 2017 (c) frax2222
 *    Copyright 2017 (c) Florian Palm
 *    Copyright 2017-2018 (c) Stefan Profanter, fortiss GmbH
 *    Copyright 2017 (c) Julian Grothoff
 *    Copyright 2026 (c) o6 Automation GmbH (Author: Julius Pfrommer)
 */

#include "ua_server_internal.h"

/**************************/
/* Discovery URL Handling */
/**************************/

UA_Boolean
addServerDiscoveryUrl(UA_Server *server, const UA_String *url) {
    UA_ApplicationDescription *ad = &server->config.applicationDescription;
    for(size_t i = 0; i < ad->discoveryUrlsSize; i++) {
        if(UA_String_equal(url, &ad->discoveryUrls[i]))
            return false;
    }

    UA_StatusCode res =
        UA_Array_appendCopy((void **)&ad->discoveryUrls, &ad->discoveryUrlsSize,
                            url, &UA_TYPES[UA_TYPES_STRING]);
    if(res != UA_STATUSCODE_GOOD) {
        UA_LOG_WARNING(server->config.logging, UA_LOGCATEGORY_SERVER,
                       "Could not register DiscoveryUrl -- out of memory");
        return false;
    }
    UA_LOG_INFO(server->config.logging, UA_LOGCATEGORY_SERVER,
                "New DiscoveryUrl added: %S", *url);
    return true;
}

void
removeServerDiscoveryUrl(UA_Server *server, const UA_String *url) {
    UA_ApplicationDescription *ad = &server->config.applicationDescription;
    for(size_t i = 0; i < ad->discoveryUrlsSize; i++) {
        if(!UA_String_equal(url, &ad->discoveryUrls[i]))
            continue;
        UA_String_clear(&ad->discoveryUrls[i]);
        ad->discoveryUrlsSize--;
        if(i < ad->discoveryUrlsSize)
            memmove(&ad->discoveryUrls[i], &ad->discoveryUrls[i + 1],
                    (ad->discoveryUrlsSize - i) * sizeof(UA_String));
        if(ad->discoveryUrlsSize == 0) {
            UA_free(ad->discoveryUrls);
            ad->discoveryUrls = NULL;
        }
        return;
    }
}

UA_Boolean
getHttpUrlSecurity(const UA_String *url, UA_Boolean *secure) {
    static const UA_String schemes[2] = {
        UA_STRING_STATIC("opc.http://"), UA_STRING_STATIC("opc.https://")};
    for(size_t i = 0; i < 2; i++) {
        if(url->length < schemes[i].length ||
           memcmp(url->data, schemes[i].data, schemes[i].length) != 0)
            continue;
        if(secure)
            *secure = (i == 1);
        return true;
    }
    return false;
}

UA_ConnectionManager *
findConnectionManager(UA_EventLoop *eventLoop, const UA_String *protocol) {
    if(!eventLoop)
        return NULL;
    for(UA_EventSource *es = eventLoop->eventSources; es; es = es->next) {
        if(es->eventSourceType != UA_EVENTSOURCETYPE_CONNECTIONMANAGER)
            continue;
        UA_ConnectionManager *cm = (UA_ConnectionManager *)es;
        if(UA_String_equal(&cm->protocol, protocol))
            return cm;
    }
    return NULL;
}

/****************************/
/* Custom DataType Handling */
/****************************/

const UA_DataTypeArray *
serverCustomTypes(UA_Server *server) {
    if(server->customTypes_internalSize == 0)
        return server->config.customDataTypes;
    server->customTypes_internal[server->customTypes_internalSize-1].next = server->config.customDataTypes;
    return server->customTypes_internal;
}

const UA_DataTypeArray *
UA_Server_getDataTypes(UA_Server *server) {
    lockServer(server);
    const UA_DataTypeArray * out = serverCustomTypes(server);
    unlockServer(server);
    return out;
}

const UA_DataType *
UA_Server_findDataType(UA_Server *server, const UA_NodeId *typeId) {
    return UA_findDataTypeWithCustom(typeId, serverCustomTypes(server));
}

/* DataTypes need a stable pointer. So we allocate an array of 64 datatypes.
 * When that is full we move the server->customTypes_internal into a
 * heap-structure that gets cleaned up with the server lifecycle. */
static UA_StatusCode
addDataType(UA_Server *server, UA_DataType *dt) {
    /* Allocate the space for the new DataType */
#define TYPES_LIST_SIZE 64
    UA_DataTypeArray *current = NULL;
    if(server->customTypes_internalSize > 0)
        current = &server->customTypes_internal[server->customTypes_internalSize-1];
    if(!current || current->typesSize == TYPES_LIST_SIZE) {
        /* Increase the list-of-lists size */
        UA_DataTypeArray *lol = (UA_DataTypeArray*)
            UA_realloc(server->customTypes_internal,
                       sizeof(UA_DataTypeArray) * (server->customTypes_internalSize+1));
        if(!lol)
            return UA_STATUSCODE_BADOUTOFMEMORY;
        memset(&lol[server->customTypes_internalSize], 0, sizeof(UA_DataTypeArray));
        server->customTypes_internal = lol;
        server->customTypes_internalSize++;

        /* Update the next-pointers for the internal DataTypeArray */
        for(size_t i = 0; i < server->customTypes_internalSize-1; i++)
            lol[i].next = &lol[i+1];

        /* Add a new types list. With the space for the datatypes already appended */
        current = &server->customTypes_internal[server->customTypes_internalSize-1];
        current->types = (UA_DataType*)UA_calloc(TYPES_LIST_SIZE, sizeof(UA_DataType));
        current->typesSize = 0;
        if(!current->types) {
            server->customTypes_internalSize--;
            return UA_STATUSCODE_BADOUTOFMEMORY;
        }
    }

    /* Move the datatype into the stable location in the server. Repair
     * self-referential members because their source pointer is about to go
     * out of scope. */
    UA_DataType *target = (UA_DataType*)(uintptr_t)&current->types[current->typesSize];
    *target = *dt;
    UA_DataTypeMember *members = (UA_DataTypeMember*)(uintptr_t)target->members;
    for(size_t i = 0; i < target->membersSize; i++) {
        if(members[i].memberType == dt)
            members[i].memberType = target;
    }
    current->typesSize++;
    return UA_STATUSCODE_GOOD;
}

UA_StatusCode
UA_Server_addDataType(UA_Server *server, const UA_NodeId parentNodeId,
                      const UA_DataType *type) {
    /* Check that the type does not already exist. We do not allow changes to
     * DataTypes once they are set. */
    if(UA_Server_findDataType(server, &type->typeId))
        return UA_STATUSCODE_BADNODEIDEXISTS;

    /* Make a copy of the UA_DataType */
    UA_DataType dt2;
    UA_StatusCode res = UA_DataType_copy(type, &dt2);
    if(res != UA_STATUSCODE_GOOD)
        return res;

    /* Add the UA_DataType to the server */
    res = addDataType(server, &dt2);
    if(res != UA_STATUSCODE_GOOD)
        UA_DataType_clear(&dt2);
    return res;
}

/* Keep exact lookups distinct from resolving a simple subtype's storage.
 * In particular, an unregistered structure must never inherit its parent's
 * layout implicitly: it may introduce additional fields or encodings. */
const UA_DataType *
resolveDataTypeRepresentation(UA_Server *server, const UA_NodeId *typeId) {
    lockServer(server);
    const UA_DataType *type = UA_Server_findDataType(server, typeId);
    if(type) {
        unlockServer(server);
        return type;
    }

    RefTree visited;
    if(RefTree_init(&visited) != UA_STATUSCODE_GOOD) {
        unlockServer(server);
        return NULL;
    }

    const UA_Node *node = UA_NODESTORE_GET_SELECTIVE(
        server, typeId, UA_NODEATTRIBUTESMASK_NODEID | UA_NODEATTRIBUTESMASK_NODECLASS,
        UA_REFTYPESET(UA_REFERENCETYPEINDEX_HASSUBTYPE),
        UA_BROWSEDIRECTION_INVERSE);
    while(node) {
        UA_Boolean duplicate = false;
        UA_StatusCode res = RefTree_addNodeId(&visited, &node->head.nodeId, &duplicate);
        if(res != UA_STATUSCODE_GOOD || duplicate ||
           node->head.nodeClass != UA_NODECLASS_DATATYPE) {
            UA_NODESTORE_RELEASE(server, node);
            break;
        }

        const UA_DataType *candidate =
            UA_Server_findDataType(server, &node->head.nodeId);
        if(candidate) {
            if(candidate->typeKind <= UA_DATATYPEKIND_DIAGNOSTICINFO &&
               candidate->typeKind != UA_DATATYPEKIND_EXTENSIONOBJECT)
                type = candidate;
            UA_NODESTORE_RELEASE(server, node);
            break;
        }
        const UA_Node *parent;
        res = getNodeType(server, &node->head,
                          UA_NODEATTRIBUTESMASK_NODEID | UA_NODEATTRIBUTESMASK_NODECLASS,
                          UA_REFTYPESET(UA_REFERENCETYPEINDEX_HASSUBTYPE),
                          UA_BROWSEDIRECTION_INVERSE, &parent);
        UA_NODESTORE_RELEASE(server, node);
        if(res != UA_STATUSCODE_GOOD)
            break;
        node = parent;
    }
    RefTree_clear(&visited);
    unlockServer(server);
    return type;
}

#ifdef UA_TYPES_STRUCTUREDESCRIPTION
/* Replace an alias NodeId with the concrete datatype that defines its layout. */
static UA_StatusCode
normalizeDataTypeId(UA_Server *server, UA_NodeId *typeId) {
    if(UA_NodeId_isNull(typeId))
        return UA_STATUSCODE_GOOD;
    if(UA_Server_findDataType(server, typeId))
        return UA_STATUSCODE_GOOD;
    const UA_DataType *representation =
        resolveDataTypeRepresentation(server, typeId);
    if(!representation)
        return UA_STATUSCODE_BADNOTFOUND;
    UA_NodeId_clear(typeId);
    return UA_NodeId_copy(&representation->typeId, typeId);
}

#endif

static UA_StatusCode
copyDataTypeEncodingId(UA_NodeId *dst, const UA_NodeId *src,
                       const UA_NamespaceMapping *mapping) {
    if(!src)
        return UA_STATUSCODE_GOOD;
    UA_NodeId_clear(dst);
    UA_StatusCode res = UA_NodeId_copy(src, dst);
    if(res == UA_STATUSCODE_GOOD && mapping && !UA_NodeId_isNull(src))
        dst->namespaceIndex =
            UA_NamespaceMapping_local2Remote(mapping, src->namespaceIndex);
    return res;
}

static UA_StatusCode
addDataTypeFromDescription(UA_Server *server,
                           const UA_ExtensionObject *description,
                           const UA_AddDataTypeFromDescriptionOptions *options) {
#ifdef UA_TYPES_STRUCTUREDESCRIPTION
    UA_Boolean isStructure = UA_ExtensionObject_hasDecodedType(
        description, &UA_TYPES[UA_TYPES_STRUCTUREDESCRIPTION]);
    UA_Boolean isSimple = UA_ExtensionObject_hasDecodedType(
        description, &UA_TYPES[UA_TYPES_SIMPLETYPEDESCRIPTION]);
    if(!isStructure && !isSimple && !UA_ExtensionObject_hasDecodedType(
           description, &UA_TYPES[UA_TYPES_ENUMDESCRIPTION]))
        return UA_STATUSCODE_BADINVALIDARGUMENT;

    /* Map namespaces and normalize aliases in an owned description. */
    UA_ExtensionObject layoutDescription;
    UA_StatusCode res = UA_ExtensionObject_copy(description, &layoutDescription);
    if(res != UA_STATUSCODE_GOOD)
        return res;
    if(options && options->namespaceMapping) {
        const UA_NamespaceMapping *mapping = options->namespaceMapping;
        UA_DataTypeDescription *base =
            (UA_DataTypeDescription*)layoutDescription.content.decoded.data;
        base->dataTypeId.namespaceIndex =
            UA_NamespaceMapping_local2Remote(mapping, base->dataTypeId.namespaceIndex);
        base->name.namespaceIndex =
            UA_NamespaceMapping_local2Remote(mapping, base->name.namespaceIndex);
        if(isStructure) {
            UA_StructureDefinition *def =
                &((UA_StructureDescription*)base)->structureDefinition;
            def->baseDataType.namespaceIndex =
                UA_NamespaceMapping_local2Remote(mapping, def->baseDataType.namespaceIndex);
            def->defaultEncodingId.namespaceIndex =
                UA_NamespaceMapping_local2Remote(mapping, def->defaultEncodingId.namespaceIndex);
            for(size_t i = 0; i < def->fieldsSize; i++)
                def->fields[i].dataType.namespaceIndex = UA_NamespaceMapping_local2Remote(
                    mapping, def->fields[i].dataType.namespaceIndex);
        } else if(isSimple) {
            UA_SimpleTypeDescription *simple = (UA_SimpleTypeDescription*)base;
            simple->baseDataType.namespaceIndex = UA_NamespaceMapping_local2Remote(
                mapping, simple->baseDataType.namespaceIndex);
        }
    }
    if(isStructure) {
        UA_StructureDescription *structureDescription =
            (UA_StructureDescription*)layoutDescription.content.decoded.data;
        UA_StructureDefinition *definition =
            &structureDescription->structureDefinition;
        for(size_t i = 0; res == UA_STATUSCODE_GOOD &&
                        i < definition->fieldsSize; i++) {
            if(UA_NodeId_equal(&definition->fields[i].dataType,
                               &structureDescription->dataTypeId))
                continue;
            res = normalizeDataTypeId(server, &definition->fields[i].dataType);
        }
    }
    if(res != UA_STATUSCODE_GOOD) {
        UA_ExtensionObject_clear(&layoutDescription);
        return res;
    }

    /* Translate into a new UA_DataType */
    UA_DataType dt;
    res = UA_DataType_fromDescription(&dt, &layoutDescription,
                                      serverCustomTypes(server));
    UA_ExtensionObject_clear(&layoutDescription);
    if(res != UA_STATUSCODE_GOOD)
        return res;

#else
    UA_DataType dt;
    UA_StatusCode res = UA_DataType_fromDescription(&dt, description,
                                                    serverCustomTypes(server));
    if(res != UA_STATUSCODE_GOOD)
        return res;

#endif

    /* Check that the type does not already exist. We do not allow changes to
     * DataTypes once they are set. */
    if(UA_Server_findDataType(server, &dt.typeId)) {
        UA_DataType_clear(&dt);
        return UA_STATUSCODE_BADNODEIDEXISTS;
    }

    /* Complete both encodings before publishing the datatype to the server. */
    if(options) {
        res = copyDataTypeEncodingId(&dt.binaryEncodingId,
                                    options->binaryEncodingId, options->namespaceMapping);
        if(res == UA_STATUSCODE_GOOD)
            res = copyDataTypeEncodingId(&dt.xmlEncodingId,
                                        options->xmlEncodingId, options->namespaceMapping);
        if(res != UA_STATUSCODE_GOOD) {
            UA_DataType_clear(&dt);
            return res;
        }
    }

    /* Add the UA_DataType to the server */
    res = addDataType(server, &dt);
    if(res != UA_STATUSCODE_GOOD)
        UA_DataType_clear(&dt);
    return res;
}

UA_StatusCode
UA_Server_addDataTypeFromDescriptionEx(
    UA_Server *server, const UA_ExtensionObject *description,
    const UA_AddDataTypeFromDescriptionOptions *options) {
    lockServer(server);
    UA_StatusCode res = addDataTypeFromDescription(server, description, options);
    unlockServer(server);
    return res;
}

UA_StatusCode
UA_Server_addDataTypeFromDescription(UA_Server *server,
                                     const UA_ExtensionObject *description) {
    return UA_Server_addDataTypeFromDescriptionEx(server, description, NULL);
}

/********************************/
/* Information Model Operations */
/********************************/

static UA_Boolean
isTypeNode(const UA_NodeHead *head) {
    return (head->nodeClass & (UA_NODECLASS_OBJECTTYPE | UA_NODECLASS_VARIABLETYPE |
                               UA_NODECLASS_REFERENCETYPE | UA_NODECLASS_DATATYPE)) != 0;
}

/* Instances point forward to a type definition, types back to a supertype. */
static UA_StatusCode
iterateType(UA_Server *server, const UA_NodeHead *head,
            UA_NodeReferenceKind_iterateCallback callback, void *context) {
    UA_Boolean inverse = isTypeNode(head);
    UA_ReferenceTypeSet types = UA_REFTYPESET(inverse ? UA_REFERENCETYPEINDEX_HASSUBTYPE :
                                               UA_REFERENCETYPEINDEX_HASTYPEDEFINITION);
    return iterateReferences(server, head, &types, inverse ? UA_BROWSEDIRECTION_INVERSE :
                             UA_BROWSEDIRECTION_FORWARD, NULL, callback, context);
}

struct ReturnTypeContext {
    UA_Server *server;
    UA_UInt32 attributeMask;
    UA_ReferenceTypeSet references;
    UA_BrowseDirection referenceDirections;
    const UA_Node *type;
};

static void *
returnFirstType(void *context, UA_ReferenceTarget *t) {
    struct ReturnTypeContext *ctx = (struct ReturnTypeContext*)context;
    if(!UA_NodePointer_isLocal(t->targetId))
        return NULL;
    ctx->type = UA_NODESTORE_GETFROMREF_SELECTIVE(ctx->server, t->targetId,
        ctx->attributeMask, ctx->references, ctx->referenceDirections);
    return ctx->type ? ctx : NULL;
}

UA_StatusCode
getNodeType(UA_Server *server, const UA_NodeHead *head,
            UA_UInt32 attributeMask, UA_ReferenceTypeSet references,
            UA_BrowseDirection referenceDirections, const UA_Node **type) {
    *type = NULL;
    if(head->nodeClass != UA_NODECLASS_OBJECT && head->nodeClass != UA_NODECLASS_VARIABLE &&
       !isTypeNode(head))
        return UA_STATUSCODE_GOOD;
    struct ReturnTypeContext ctx = {server, attributeMask, references,
                                    referenceDirections, NULL};
    UA_StatusCode res = iterateType(server, head, returnFirstType, &ctx);
    *type = ctx.type;
    return res;
}

struct CopyTypeContext {
    UA_NodeId *out;
    UA_StatusCode res;
};

static void *
copyFirstType(void *context, UA_ReferenceTarget *t) {
    struct CopyTypeContext *ctx = (struct CopyTypeContext*)context;
    if(!UA_NodePointer_isLocal(t->targetId))
        return NULL;
    UA_NodeId id = UA_NodePointer_toNodeId(t->targetId);
    ctx->res = UA_NodeId_copy(&id, ctx->out);
    return ctx;
}

UA_StatusCode
getNodeTypeId(UA_Server *server, const UA_NodeHead *head, UA_NodeId *outTypeId) {
    struct CopyTypeContext ctx = {outTypeId, UA_STATUSCODE_BADNOTFOUND};
    UA_StatusCode res = iterateType(server, head, copyFirstType, &ctx);
    return res == UA_STATUSCODE_GOOD ? ctx.res : res;
}

UA_StatusCode UA_EXPORT UA_THREADSAFE
UA_Server_getNodeType(UA_Server *server, const UA_NodeId nodeId,
                      UA_NodeId *outTypeId) {
    lockServer(server);

    UA_ReferenceTypeSet refs = UA_REFTYPESET(UA_REFERENCETYPEINDEX_HASTYPEDEFINITION);
    UA_ReferenceTypeSet_add(&refs, UA_REFERENCETYPEINDEX_HASSUBTYPE);

    const UA_Node *node =
        UA_NODESTORE_GET_SELECTIVE(server, &nodeId,
                                   UA_NODEATTRIBUTESMASK_NODEID | UA_NODEATTRIBUTESMASK_NODECLASS,
                                   refs, UA_BROWSEDIRECTION_BOTH);
    if(!node) {
        unlockServer(server);
        return UA_STATUSCODE_BADNODEIDUNKNOWN;
    }

    UA_StatusCode res = getNodeTypeId(server, &node->head, outTypeId);
    UA_NODESTORE_RELEASE(server, node);
    unlockServer(server);
    return res;
}

static void *
matchReference(void *context, UA_ReferenceTarget *target) {
    UA_Boolean *found = (UA_Boolean*)context;
    *found = true;
    return found;
}

UA_StatusCode
hasReferenceOfKind(UA_Server *server, const UA_NodeHead *head, UA_Byte index,
                   UA_BrowseDirection direction, UA_Boolean *found) {
    UA_ReferenceTypeSet types = UA_REFTYPESET(index);
    *found = false;
    return iterateReferences(server, head, &types, direction, NULL, matchReference, found);
}

UA_StatusCode
hasSubTypeOrInstances(UA_Server *server, const UA_NodeHead *head, UA_Boolean *found) {
    /* Only type nodes can have subtypes or instances. In particular, do
     * not repeat a failed HasSubtype lookup when rolling back a Variable. */
    if(!isTypeNode(head)) {
        *found = false;
        return UA_STATUSCODE_GOOD;
    }
    UA_StatusCode res = hasReferenceOfKind(server, head, UA_REFERENCETYPEINDEX_HASSUBTYPE,
                                          UA_BROWSEDIRECTION_FORWARD, found);
    if(*found)
        return res;
    UA_StatusCode instances = hasReferenceOfKind(server, head,
        UA_REFERENCETYPEINDEX_HASTYPEDEFINITION, UA_BROWSEDIRECTION_INVERSE, found);
    return res == UA_STATUSCODE_GOOD ? instances : res;
}

struct NodeVersionPropertyContext {
    UA_Server *server;
    UA_NodeId *outPropertyId;
    UA_StatusCode res;
};

static void *
findNodeVersionProperty(void *context, UA_ReferenceTarget *target) {
    struct NodeVersionPropertyContext *ctx =
        (struct NodeVersionPropertyContext*)context;
    if(!UA_NodePointer_isLocal(target->targetId))
        return NULL;

    const UA_Node *property =
        UA_NODESTORE_GETFROMREF_SELECTIVE(ctx->server, target->targetId,
                                         UA_NODEATTRIBUTESMASK_NODECLASS |
                                         UA_NODEATTRIBUTESMASK_BROWSENAME |
                                         UA_NODEATTRIBUTESMASK_DATATYPE |
                                         UA_NODEATTRIBUTESMASK_VALUERANK,
                                         UA_REFERENCETYPESET_NONE,
                                         UA_BROWSEDIRECTION_INVALID);
    if(!property)
        return NULL;

    const UA_QualifiedName nodeVersionName = UA_QUALIFIEDNAME(0, "NodeVersion");
    UA_Boolean matches =
        property->head.nodeClass == UA_NODECLASS_VARIABLE &&
        UA_QualifiedName_equal(&property->head.browseName, &nodeVersionName) &&
        UA_NodeId_equal(&property->variableNode.dataType,
                        &UA_TYPES[UA_TYPES_STRING].typeId) &&
        property->variableNode.valueRank == UA_VALUERANK_SCALAR;
    if(matches) {
        UA_NodeId id = UA_NodePointer_toNodeId(target->targetId);
        ctx->res = UA_NodeId_copy(&id, ctx->outPropertyId);
    }
    UA_NODESTORE_RELEASE(ctx->server, property);
    return matches ? ctx : NULL;
}

UA_StatusCode
getNodeVersionProperty(UA_Server *server, const UA_NodeHead *head,
                       const UA_ReferenceTypeSet *propertyRefs, UA_NodeId *outPropertyId) {
    UA_LOCK_ASSERT(&server->serviceMutex);
    UA_NodeId_init(outPropertyId);

    const UA_QualifiedName nodeVersionName = UA_QUALIFIEDNAME(0, "NodeVersion");
    struct NodeVersionPropertyContext ctx = {server, outPropertyId, UA_STATUSCODE_BADNOTFOUND};
    UA_UInt32 hash = UA_QualifiedName_hash(&nodeVersionName);
    UA_StatusCode res = iterateReferences(server, head, propertyRefs, UA_BROWSEDIRECTION_FORWARD,
                                           &hash, findNodeVersionProperty, &ctx);
    return res == UA_STATUSCODE_GOOD ? ctx.res : res;
}

UA_StatusCode
getTypeAndInterfaceHierarchy(UA_Server *server, const UA_NodeId *leafNode,
                             UA_Boolean includeLeaf, UA_NodeId **typeHierarchy,
                             size_t *typeHierarchySize) {
    UA_ReferenceTypeSet hastype = UA_REFTYPESET(UA_REFERENCETYPEINDEX_HASTYPEDEFINITION);
    UA_ReferenceTypeSet hassubtype = UA_REFTYPESET(UA_REFERENCETYPEINDEX_HASSUBTYPE);
    UA_ReferenceTypeSet hasinterface = UA_REFTYPESET(UA_REFERENCETYPEINDEX_HASINTERFACE);

    /* Initialize the tree and add the leaf */
    RefTree rt;
    UA_StatusCode res = RefTree_init(&rt);
    if(res != UA_STATUSCODE_GOOD)
        return res;
    res = RefTree_addNodeId(&rt, leafNode, NULL);
    if(res != UA_STATUSCODE_GOOD)
        goto errout;

    /* Get all types */
    res = browseRecursiveRefTree(server, &rt, UA_BROWSEDIRECTION_FORWARD, &hastype,
                                 UA_NODECLASS_OBJECTTYPE | UA_NODECLASS_VARIABLETYPE);
    if(res != UA_STATUSCODE_GOOD)
        goto errout;

    /* Get all super types */
    res = browseRecursiveRefTree(server, &rt, UA_BROWSEDIRECTION_INVERSE, &hassubtype,
                                 UA_NODECLASS_OBJECTTYPE | UA_NODECLASS_VARIABLETYPE);
    if(res != UA_STATUSCODE_GOOD)
        goto errout;

    /* Get all interfaces */
    res = browseRecursiveRefTree(server, &rt, UA_BROWSEDIRECTION_FORWARD, &hasinterface,
                                 UA_NODECLASS_OBJECTTYPE | UA_NODECLASS_VARIABLETYPE);

 errout:
    if(res != UA_STATUSCODE_GOOD || rt.size == 0) {
        RefTree_clear(&rt);
        return res;
    }

    /* Make the array of ExpandedNodeId into an array of NodeId */
    UA_NodeId *outArray = (UA_NodeId*)rt.targets;
    size_t pos = 0;
    for(size_t i = 0; i < rt.size; i++) {
        UA_NodeId *n = &outArray[pos];
        UA_ExpandedNodeId *e = &rt.targets[i];
        if(!UA_ExpandedNodeId_isLocal(e)) {
            UA_ExpandedNodeId_clear(e);
            continue;
        }
        /* memmove: source and destination can overlap on 32-bit targets,
         * where sizeof(UA_ExpandedNodeId) < 2 * sizeof(UA_NodeId) */
        memmove(n, &e->nodeId, sizeof(UA_NodeId));
        UA_String_clear(&e->namespaceUri);
        pos++;
    }

    *typeHierarchySize = pos;
    *typeHierarchy = outArray;
    return UA_STATUSCODE_GOOD;
}

static UA_SecureChannel *
findSecureChannel(UA_Server *server, UA_UInt32 channelId) {
    UA_SecureChannel *channel;
    TAILQ_FOREACH(channel, &server->channels, serverEntry) {
        if(channel->securityToken.channelId == channelId)
            return channel;
    }
    return NULL;
}

void
shutdownSecureChannel(UA_Server *server, UA_SecureChannel *channel,
                      UA_ShutdownReason reason) {
    UA_LOCK_ASSERT(&server->serviceMutex);
    switch(channel->transport) {
    case UA_SECURECHANNEL_TRANSPORT_UACP:
        UA_SecureChannel_shutdown(channel, reason);
        break;
    case UA_SECURECHANNEL_TRANSPORT_HTTP:
        shutdownHttpSecureChannel(server, channel, reason);
        break;
    default:
        UA_assert(false);
    }
}

UA_StatusCode
UA_Server_closeSecureChannel(UA_Server *server, UA_UInt32 channelId,
                             UA_ShutdownReason reason) {
    lockServer(server);
    UA_SecureChannel *channel = findSecureChannel(server, channelId);
    if(channel) {
        shutdownSecureChannel(server, channel, reason);
        unlockServer(server);
        return UA_STATUSCODE_GOOD;
    }
    unlockServer(server);
    return UA_STATUSCODE_BADNOTFOUND;
}

/* The one SecureChannel attribute key interpreted -- and the only ns0 key
 * writable -- by the server itself. See the doc comment on
 * UA_Server_setSecureChannelAttribute in server.h. */
static const UA_QualifiedName maxMessageSizeAttributeKey =
    {0, UA_STRING_STATIC("maxMessageSize")};

/* Namespace 0 is reserved for the server-defined SecureChannel attributes:
 * UA_SecureChannel_builtinAttributeKeys (read-only, computed on access from
 * the live channel state -- see UA_SecureChannel_getBuiltinAttribute) and
 * maxMessageSizeAttributeKey (the one writable key, stored in
 * channel->attributes). Any other ns0 key is rejected on both read and
 * write; applications get their own free-form key/value space by using a
 * non-zero namespace. */
static UA_Boolean
isWritableSecureChannelAttribute(const UA_QualifiedName *key) {
    return UA_QualifiedName_equal(key, &maxMessageSizeAttributeKey);
}

UA_StatusCode
UA_Server_getSecureChannelAttribute(UA_Server *server, UA_UInt32 channelId,
                                    const UA_QualifiedName key,
                                    UA_Variant *outValue) {
    if(!outValue)
        return UA_STATUSCODE_BADINTERNALERROR;
    lockServer(server);
    UA_SecureChannel *channel = findSecureChannel(server, channelId);
    if(!channel) {
        unlockServer(server);
        return UA_STATUSCODE_BADNOTFOUND;
    }
    if(UA_SecureChannel_getBuiltinAttribute(channel, &key, outValue)) {
        outValue->storageType = UA_VARIANT_DATA_NODELETE;
        unlockServer(server);
        return UA_STATUSCODE_GOOD;
    }
    if(key.namespaceIndex == 0 && !isWritableSecureChannelAttribute(&key)) {
        unlockServer(server);
        return UA_STATUSCODE_BADNOTFOUND;
    }
    const UA_Variant *attr = UA_KeyValueMap_get(&channel->attributes, key);
    if(!attr) {
        unlockServer(server);
        return UA_STATUSCODE_BADNOTFOUND;
    }
    *outValue = *attr;
    outValue->storageType = UA_VARIANT_DATA_NODELETE;
    unlockServer(server);
    return UA_STATUSCODE_GOOD;
}

UA_StatusCode
UA_Server_getSecureChannelAttributeCopy(UA_Server *server, UA_UInt32 channelId,
                                        const UA_QualifiedName key,
                                        UA_Variant *outValue) {
    if(!outValue)
        return UA_STATUSCODE_BADINTERNALERROR;
    lockServer(server);
    UA_SecureChannel *channel = findSecureChannel(server, channelId);
    if(!channel) {
        unlockServer(server);
        return UA_STATUSCODE_BADNOTFOUND;
    }
    UA_Variant builtin;
    if(UA_SecureChannel_getBuiltinAttribute(channel, &key, &builtin)) {
        UA_StatusCode res = UA_Variant_copy(&builtin, outValue);
        unlockServer(server);
        return res;
    }
    if(key.namespaceIndex == 0 && !isWritableSecureChannelAttribute(&key)) {
        unlockServer(server);
        return UA_STATUSCODE_BADNOTFOUND;
    }
    const UA_Variant *attr = UA_KeyValueMap_get(&channel->attributes, key);
    UA_StatusCode res = attr ?
        UA_Variant_copy(attr, outValue) : UA_STATUSCODE_BADNOTFOUND;
    unlockServer(server);
    return res;
}

UA_StatusCode
UA_Server_getSecureChannelAttribute_scalar(UA_Server *server,
                                           UA_UInt32 channelId,
                                           const UA_QualifiedName key,
                                           const UA_DataType *type,
                                           void *outValue) {
    lockServer(server);
    UA_SecureChannel *channel = findSecureChannel(server, channelId);
    if(!channel) {
        unlockServer(server);
        return UA_STATUSCODE_BADNOTFOUND;
    }
    UA_Variant builtin;
    if(UA_SecureChannel_getBuiltinAttribute(channel, &key, &builtin)) {
        if(!UA_Variant_hasScalarType(&builtin, type)) {
            unlockServer(server);
            return UA_STATUSCODE_BADNOTFOUND;
        }
        memcpy(outValue, builtin.data, type->memSize);
        unlockServer(server);
        return UA_STATUSCODE_GOOD;
    }
    if(key.namespaceIndex == 0 && !isWritableSecureChannelAttribute(&key)) {
        unlockServer(server);
        return UA_STATUSCODE_BADNOTFOUND;
    }
    const UA_Variant *attr = UA_KeyValueMap_get(&channel->attributes, key);
    if(!attr || !UA_Variant_hasScalarType(attr, type)) {
        unlockServer(server);
        return UA_STATUSCODE_BADNOTFOUND;
    }
    memcpy(outValue, attr->data, type->memSize);
    unlockServer(server);
    return UA_STATUSCODE_GOOD;
}

UA_StatusCode
UA_Server_setSecureChannelAttribute(UA_Server *server, UA_UInt32 channelId,
                                    const UA_QualifiedName key,
                                    const UA_Variant *value) {
    lockServer(server);
    UA_SecureChannel *channel = findSecureChannel(server, channelId);
    if(!channel) {
        unlockServer(server);
        return UA_STATUSCODE_BADNOTFOUND;
    }
    UA_Boolean isMaxMessageSize = isWritableSecureChannelAttribute(&key);
    if(key.namespaceIndex == 0 && !isMaxMessageSize) {
        unlockServer(server);
        return UA_STATUSCODE_BADNOTWRITABLE;
    }
    if(isMaxMessageSize &&
       (!value || !UA_Variant_hasScalarType(value, &UA_TYPES[UA_TYPES_UINT32]))) {
        unlockServer(server);
        return UA_STATUSCODE_BADTYPEMISMATCH;
    }
    UA_StatusCode res = UA_KeyValueMap_set(&channel->attributes, key, value);
    if(res == UA_STATUSCODE_GOOD && isMaxMessageSize)
        channel->maxMessageSizeOverride = *(const UA_UInt32*)value->data;
    unlockServer(server);
    return res;
}

UA_StatusCode
UA_Server_deleteSecureChannelAttribute(UA_Server *server, UA_UInt32 channelId,
                                       const UA_QualifiedName key) {
    lockServer(server);
    UA_SecureChannel *channel = findSecureChannel(server, channelId);
    if(!channel) {
        unlockServer(server);
        return UA_STATUSCODE_BADNOTFOUND;
    }
    UA_Boolean isMaxMessageSize = isWritableSecureChannelAttribute(&key);
    if(key.namespaceIndex == 0 && !isMaxMessageSize) {
        unlockServer(server);
        return UA_STATUSCODE_BADNOTWRITABLE;
    }
    UA_StatusCode res = UA_KeyValueMap_remove(&channel->attributes, key);
    if(res == UA_STATUSCODE_GOOD && isMaxMessageSize)
        channel->maxMessageSizeOverride = 0;
    unlockServer(server);
    return res;
}

UA_StatusCode
registerSecureChannel(UA_Server *server, UA_SecureChannel *channel) {
    UA_LOCK_ASSERT(&server->serviceMutex);
    UA_assert(channel->securityToken.channelId == 0);

    /* ChannelIds share one namespace across all transports. Skip zero and
     * identifiers that remain active after the counter wraps around. */
    UA_UInt32 start = server->nextChannelId;
    do {
        UA_UInt32 channelId = server->nextChannelId++;
        if(channelId != 0 && !findSecureChannel(server, channelId)) {
            channel->securityToken.channelId = channelId;
            TAILQ_INSERT_TAIL(&server->channels, channel, serverEntry);
            return UA_STATUSCODE_GOOD;
        }
    } while(server->nextChannelId != start);
    return UA_STATUSCODE_BADOUTOFMEMORY;
}

void
unregisterSecureChannel(UA_Server *server, UA_SecureChannel *channel) {
    UA_LOCK_ASSERT(&server->serviceMutex);
    TAILQ_REMOVE(&server->channels, channel, serverEntry);
}

UA_StatusCode
getAllInterfaces(UA_Server *server, const UA_NodeId *objectNode,
                 UA_NodeId **interfaceNodes, size_t *interfaceNodesSize) {
    UA_ReferenceTypeSet hastype = UA_REFTYPESET(UA_REFERENCETYPEINDEX_HASTYPEDEFINITION);
    UA_ReferenceTypeSet hassubtype = UA_REFTYPESET(UA_REFERENCETYPEINDEX_HASSUBTYPE);
    UA_ReferenceTypeSet hasinterface = UA_REFTYPESET(UA_REFERENCETYPEINDEX_HASINTERFACE);

    /* Initialize the tree and add the leaf */
    size_t beforeInterfaces = 0;
    RefTree rt;
    UA_StatusCode res = RefTree_init(&rt);
    if(res != UA_STATUSCODE_GOOD)
        return res;
    res = RefTree_addNodeId(&rt, objectNode, NULL);
    if(res != UA_STATUSCODE_GOOD)
        goto errout;

    /* Get all types */
    res = browseRecursiveRefTree(server, &rt, UA_BROWSEDIRECTION_FORWARD, &hastype,
                                 UA_NODECLASS_OBJECTTYPE | UA_NODECLASS_VARIABLETYPE);
    if(res != UA_STATUSCODE_GOOD)
        goto errout;

    /* Get all super types */
    res = browseRecursiveRefTree(server, &rt, UA_BROWSEDIRECTION_INVERSE, &hassubtype,
                                 UA_NODECLASS_OBJECTTYPE | UA_NODECLASS_VARIABLETYPE);
    if(res != UA_STATUSCODE_GOOD)
        goto errout;

    /* Get all interfaces */
    beforeInterfaces = rt.size; /* Return only the interfaces */
    res = browseRecursiveRefTree(server, &rt, UA_BROWSEDIRECTION_FORWARD, &hasinterface,
                                 UA_NODECLASS_OBJECTTYPE | UA_NODECLASS_VARIABLETYPE);

 errout:
    if(res != UA_STATUSCODE_GOOD || rt.size == 0) {
        RefTree_clear(&rt);
        return res;
    }

    /* Make the array of ExpandedNodeId into an array of NodeId */
    UA_NodeId *outArray = (UA_NodeId*)rt.targets;
    size_t pos = 0;
    for(size_t i = 0; i < rt.size; i++) {
        UA_NodeId *n = &outArray[pos];
        UA_ExpandedNodeId *e = &rt.targets[i];
        if(i < beforeInterfaces || !UA_ExpandedNodeId_isLocal(e)) {
            UA_ExpandedNodeId_clear(e);
            continue;
        }
        /* memmove, see getTypeAndInterfaceHierarchy */
        memmove(n, &e->nodeId, sizeof(UA_NodeId));
        UA_String_clear(&e->namespaceUri);
        pos++;
    }

    /* No interfaces found */
    if(pos == 0) {
        RefTree_clear(&rt);
        outArray = NULL;
    }

    *interfaceNodesSize = pos;
    *interfaceNodes = outArray;
    return UA_STATUSCODE_GOOD;
}

/* Get the node, make the changes and release */
UA_StatusCode
editNode(UA_Server *server, const UA_NodeId *nodeId,
         UA_UInt32 attributeMask, UA_ReferenceTypeSet references,
         UA_BrowseDirection referenceDirections,
         UA_EditNodeCallback callback, void *data) {
    UA_Node *node =
        UA_NODESTORE_GET_EDIT_SELECTIVE(server, nodeId, attributeMask,
                                        references, referenceDirections);
    if(!node)
        return UA_STATUSCODE_BADNODEIDUNKNOWN;
    UA_StatusCode retval = callback(node, data);
    UA_NODESTORE_RELEASE(server, node);
    return retval;
}

void
notifyApplication(UA_Server *server, UA_ApplicationNotificationType type,
                  const UA_KeyValueMap payload) {
    /* Notify the drivers */
    UA_UInt64 filter = type & 0xFFFFFFFF00000000ULL; /* Only the high 32bit */
    for(UA_Driver *drv = server->drivers; drv; drv = drv->next) {
        if((drv->notificationFilter & filter) != 0 && drv->notificationCallback)
            UA_SESSION_CALLBACK(server, drv->notificationCallback(drv, type, payload));
    }

    /* Keep the caller on the stack while callbacks run, even if a callback
     * closes its session. One slot is reserved for notification delivery. */
    UA_Byte depth = server->sessionStackDepth;
    if(currentSession(server) != &server->adminSession) {
        UA_assert(depth <= UA_SESSIONSTACK_MAX);
        server->sessionStack[++server->sessionStackDepth] = &server->adminSession;
    }

    /* Specialized application notification callbacks */
    UA_ServerConfig *config = &server->config;
    if((type & UA_APPLICATIONNOTIFICATIONTYPE_LIFECYCLE) != 0 &&
       config->lifecycleNotificationCallback)
        UA_SESSION_CALLBACK(server, config->lifecycleNotificationCallback(server, type, payload));
    if((type & UA_APPLICATIONNOTIFICATIONTYPE_SECURECHANNEL) != 0 &&
       config->secureChannelNotificationCallback)
        UA_SESSION_CALLBACK(server,
            config->secureChannelNotificationCallback(server, type, payload));
    if((type & UA_APPLICATIONNOTIFICATIONTYPE_SESSION) != 0 &&
       config->sessionNotificationCallback)
        UA_SESSION_CALLBACK(server, config->sessionNotificationCallback(server, type, payload));
    if((type & UA_APPLICATIONNOTIFICATIONTYPE_SERVICE) != 0 &&
       config->serviceNotificationCallback)
        UA_SESSION_CALLBACK(server, config->serviceNotificationCallback(server, type, payload));
    if((type & UA_APPLICATIONNOTIFICATIONTYPE_SUBSCRIPTION) != 0 &&
       config->subscriptionNotificationCallback)
        UA_SESSION_CALLBACK(server,
            config->subscriptionNotificationCallback(server, type, payload));
    if(type == UA_APPLICATIONNOTIFICATIONTYPE_DISCOVERY_SERVERONNETWORK &&
       config->discoveryNotificationCallback)
        UA_SESSION_CALLBACK(server, config->discoveryNotificationCallback(server, type, payload));
#ifdef UA_ENABLE_AUDITING
    if((type & UA_APPLICATIONNOTIFICATIONTYPE_AUDIT) != 0 &&
       config->auditNotificationCallback)
        UA_SESSION_CALLBACK(server, config->auditNotificationCallback(server, type, payload));
#endif

    /* Global application notification */
    if(config->globalNotificationCallback)
        UA_SESSION_CALLBACK(server, config->globalNotificationCallback(server, type, payload));

    server->sessionStackDepth = depth;
}

/**************************/
/* Certificate Validation */
/**************************/

#ifdef UA_ENABLE_AUDITING
/* Map the status code of the certificate validation to the audit event type. */
static UA_ApplicationNotificationType
certificateAuditType(UA_StatusCode res) {
    switch(res) {
    case UA_STATUSCODE_BADCERTIFICATEINVALID:
    case UA_STATUSCODE_BADCERTIFICATECHAININCOMPLETE:
    case UA_STATUSCODE_BADCERTIFICATEPOLICYCHECKFAILED:
        return UA_APPLICATIONNOTIFICATIONTYPE_AUDIT_SECURITY_CERTIFICATE_INVALID;
    case UA_STATUSCODE_BADCERTIFICATEUNTRUSTED:
        return UA_APPLICATIONNOTIFICATIONTYPE_AUDIT_SECURITY_CERTIFICATE_UNTRUSTED;
    case UA_STATUSCODE_BADCERTIFICATETIMEINVALID:
    case UA_STATUSCODE_BADCERTIFICATEISSUERTIMEINVALID:
        return UA_APPLICATIONNOTIFICATIONTYPE_AUDIT_SECURITY_CERTIFICATE_EXPIRED;
    case UA_STATUSCODE_BADCERTIFICATEHOSTNAMEINVALID:
    case UA_STATUSCODE_BADCERTIFICATEURIINVALID:
        return UA_APPLICATIONNOTIFICATIONTYPE_AUDIT_SECURITY_CERTIFICATE_DATAMISMATCH;
    case UA_STATUSCODE_BADCERTIFICATEUSENOTALLOWED:
    case UA_STATUSCODE_BADCERTIFICATEISSUERUSENOTALLOWED:
        return UA_APPLICATIONNOTIFICATIONTYPE_AUDIT_SECURITY_CERTIFICATE_MISMATCH;
    case UA_STATUSCODE_BADCERTIFICATEREVOCATIONUNKNOWN:
    case UA_STATUSCODE_BADCERTIFICATEISSUERREVOCATIONUNKNOWN:
    case UA_STATUSCODE_BADCERTIFICATEREVOKED:
    case UA_STATUSCODE_BADCERTIFICATEISSUERREVOKED:
        return UA_APPLICATIONNOTIFICATIONTYPE_AUDIT_SECURITY_CERTIFICATE_REVOKED;
    default:
        return UA_APPLICATIONNOTIFICATIONTYPE_AUDIT_SECURITY_CERTIFICATE;
    }
}
#endif

UA_StatusCode
validateCertificate(UA_Server *server, UA_CertificateGroup *cg,
                    const UA_SecurityPolicy *securityPolicy,
                    UA_SecureChannel *channel, UA_Session *session,
                    const char *logPrefix,
                    const UA_ApplicationDescription *ad,
                    const UA_ByteString certificate) {
    /* Verify the ApplicationUri */
    UA_StatusCode res = UA_STATUSCODE_GOOD;
    if(ad) {
        res = UA_CertificateUtils_verifyApplicationUri(&certificate, &ad->applicationUri);
        if(res != UA_STATUSCODE_GOOD) {
            if(server->config.allowAllCertificateUris <= UA_RULEHANDLING_WARN) {
                if(session) {
                    UA_LOG_ERROR_SESSION(server->config.logging, session,
                                         "%s: The client's ApplicationUri "
                                         "could not be verified against the "
                                         "ApplicationUri %S from the client's "
                                         "ApplicationDescription", logPrefix,
                                         ad->applicationUri);
                } else if(channel) {
                    UA_LOG_ERROR_CHANNEL(server->config.logging, channel,
                                         "%s: The client certificate's ApplicationUri "
                                         "could not be verified against the "
                                         "ApplicationUri %S from the client's "
                                         "ApplicationDescription", logPrefix,
                                         ad->applicationUri);
                } else {
                    UA_LOG_ERROR(server->config.logging, UA_LOGCATEGORY_SERVER,
                                 "%s: The server certificate's ApplicationUri "
                                 "could not be verified against the "
                                 "ApplicationUri %S from its "
                                 "ApplicationDescription", logPrefix,
                                 ad->applicationUri);
                }
            }

            /* Throw an audit event and abort */
            if(server->config.allowAllCertificateUris < UA_RULEHANDLING_WARN) {
#ifdef UA_ENABLE_AUDITING
                auditCertificateDataMismatchEvent(server, channel, session, logPrefix,
                                                  res, certificate, ad->applicationUri);
#endif
                return (res == UA_STATUSCODE_BADCERTIFICATEURIINVALID) ?
                    UA_STATUSCODE_BADCERTIFICATEURIINVALID :
                    UA_STATUSCODE_BADCERTIFICATEINVALID;
            }

            /* Ignore the bad result depending on the server configuration.
             * The res variable gets overwritten in all cases. */
        }
    }

    /* The server receives client application and user certificates. RSA
     * application certificates require clientAuth. For ECC application and user
     * certificates the extension is optional, but restrictive values apply. */
    if(securityPolicy && securityPolicy->policyType != UA_SECURITYPOLICYTYPE_NONE) {
        UA_Boolean applicationCertificate =
            (cg == &server->config.secureChannelPKI);
        UA_Boolean ekuRequired = applicationCertificate &&
            securityPolicy->policyType == UA_SECURITYPOLICYTYPE_RSA;
        res = UA_CertificateUtils_checkExtendedKeyUsage(
            &certificate, UA_CERTIFICATEEKU_CLIENTAUTH, ekuRequired);
        if(res == UA_STATUSCODE_BADCERTIFICATEUSENOTALLOWED) {
            if(server->config.certificateEkuRule <= UA_RULEHANDLING_WARN) {
                UA_LOG_WARNING(server->config.logging, UA_LOGCATEGORY_SECURITYPOLICY,
                               "%s: The client certificate does not permit clientAuth",
                               logPrefix);
            }
            if(server->config.certificateEkuRule == UA_RULEHANDLING_ABORT)
                goto errout;
        } else if(res != UA_STATUSCODE_GOOD) {
            goto errout;
        }
    }

    /* A CertificateGroup without verification accepts all certificates */
    if(!cg->verifyCertificate) {
        UA_LOG_WARNING(server->config.logging, UA_LOGCATEGORY_SERVER,
                       "%s: No certificate store configured. "
                       "Accepting the certificate.", logPrefix);
        res = UA_STATUSCODE_GOOD;
        goto errout;
    }

    /* Validate in the CertificateGroup */
    res = cg->verifyCertificate(cg, &certificate);
    if(res != UA_STATUSCODE_GOOD) {
        const char *descr = UA_StatusCode_name(res);
        if(session) {
            UA_LOG_ERROR_SESSION(server->config.logging, session,
                                 "%s: The client certificate failed the verification "
                                 "in the CertificateGroup with StatusCode %s",
                                 logPrefix, descr);
        } else if(channel) {
            UA_LOG_ERROR_CHANNEL(server->config.logging, channel,
                                 "%s: The client certificate failed the verification "
                                 "in the CertificateGroup with StatusCode %s",
                                 logPrefix, descr);
        } else {
            UA_LOG_ERROR(server->config.logging, UA_LOGCATEGORY_SERVER,
                         "%s: The client certificate failed the verification "
                         "in the CertificateGroup with StatusCode %s",
                         logPrefix, descr);
        }
    }

 errout:
#ifdef UA_ENABLE_AUDITING
    /* Create the audit event */
    auditCertificateEvent(server, certificateAuditType(res),
                          channel, session, logPrefix, res, certificate, UA_STRING(""));
#endif

    return res;
}

/*********************************/
/* Default attribute definitions */
/*********************************/

const UA_ObjectAttributes UA_ObjectAttributes_default = {
    0,                      /* specifiedAttributes */
    {{0, NULL}, {0, NULL}}, /* displayName */
    {{0, NULL}, {0, NULL}}, /* description */
    0, 0,                   /* writeMask (userWriteMask) */
    0                       /* eventNotifier */
};

const UA_VariableAttributes UA_VariableAttributes_default = {
    0,                           /* specifiedAttributes */
    {{0, NULL}, {0, NULL}},      /* displayName */
    {{0, NULL}, {0, NULL}},      /* description */
    0, 0,                        /* writeMask (userWriteMask) */
    {NULL, UA_VARIANT_DATA,
     0, NULL, 0, NULL},          /* value */
    {0, UA_NODEIDTYPE_NUMERIC,
     {UA_NS0ID_BASEDATATYPE}},   /* dataType */
    UA_VALUERANK_SCALAR,         /* valueRank */
    0, NULL,                     /* arrayDimensions */
    UA_ACCESSLEVELMASK_READ |    /* accessLevel */
    UA_ACCESSLEVELMASK_STATUSWRITE |
    UA_ACCESSLEVELMASK_TIMESTAMPWRITE,
    0,                           /* userAccessLevel */
    0.0,                         /* minimumSamplingInterval */
    false                        /* historizing */
};

const UA_MethodAttributes UA_MethodAttributes_default = {
    0,                      /* specifiedAttributes */
    {{0, NULL}, {0, NULL}}, /* displayName */
    {{0, NULL}, {0, NULL}}, /* description */
    0, 0,                   /* writeMask (userWriteMask) */
    true, true              /* executable (userExecutable) */
};

const UA_ObjectTypeAttributes UA_ObjectTypeAttributes_default = {
    0,                      /* specifiedAttributes */
    {{0, NULL}, {0, NULL}}, /* displayName */
    {{0, NULL}, {0, NULL}}, /* description */
    0, 0,                   /* writeMask (userWriteMask) */
    false                   /* isAbstract */
};

const UA_VariableTypeAttributes UA_VariableTypeAttributes_default = {
    0,                           /* specifiedAttributes */
    {{0, NULL}, {0, NULL}},      /* displayName */
    {{0, NULL}, {0, NULL}},      /* description */
    0, 0,                        /* writeMask (userWriteMask) */
    {NULL, UA_VARIANT_DATA,
     0, NULL, 0, NULL},          /* value */
    {0, UA_NODEIDTYPE_NUMERIC,
     {UA_NS0ID_BASEDATATYPE}},   /* dataType */
    UA_VALUERANK_SCALAR,         /* valueRank */
    0, NULL,                     /* arrayDimensions */
    false                        /* isAbstract */
};

const UA_ReferenceTypeAttributes UA_ReferenceTypeAttributes_default = {
    0,                      /* specifiedAttributes */
    {{0, NULL}, {0, NULL}}, /* displayName */
    {{0, NULL}, {0, NULL}}, /* description */
    0, 0,                   /* writeMask (userWriteMask) */
    false,                  /* isAbstract */
    false,                  /* symmetric */
    {{0, NULL}, {0, NULL}}  /* inverseName */
};

const UA_DataTypeAttributes UA_DataTypeAttributes_default = {
    0,                      /* specifiedAttributes */
    {{0, NULL}, {0, NULL}}, /* displayName */
    {{0, NULL}, {0, NULL}}, /* description */
    0, 0,                   /* writeMask (userWriteMask) */
    false                   /* isAbstract */
};

const UA_ViewAttributes UA_ViewAttributes_default = {
    0,                      /* specifiedAttributes */
    {{0, NULL}, {0, NULL}}, /* displayName */
    {{0, NULL}, {0, NULL}}, /* description */
    0, 0,                   /* writeMask (userWriteMask) */
    false,                  /* containsNoLoops */
    0                       /* eventNotifier */
};
