/* This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/.
 *
 *    Copyright 2014-2018 (c) Fraunhofer IOSB (Author: Julius Pfrommer)
 *    Copyright 2015-2016 (c) Sten Grüner
 *    Copyright 2014-2017 (c) Florian Palm
 *    Copyright 2015 (c) Christian Fimmers
 *    Copyright 2015-2016 (c) Chris Iatrou
 *    Copyright 2015-2016 (c) Oleksiy Vasylyev
 *    Copyright 2015 (c) wuyangtang
 *    Copyright 2017 (c) Stefan Profanter, fortiss GmbH
 *    Copyright 2016 (c) Lorenz Haas
 *    Copyright 2017 (c) frax2222
 *    Copyright 2017 (c) Thomas Bender
 *    Copyright 2017 (c) Julian Grothoff
 *    Copyright 2017-2020 (c) HMS Industrial Networks AB (Author: Jonas Green)
 *    Copyright 2017 (c) Henrik Norrman
 *    Copyright 2020 (c) Christian von Arnim, ISW University of Stuttgart  (for VDW and umati)
 *    Copyright 2026 (c) o6 Automation GmbH (Author: Julius Pfrommer)
 *    Copyright 2026 (c) o6 Automation GmbH (Author: Andreas Ebner)
 *    Copyright 2026 (c) Precitec GmbH & Co. KG (Author: Eric Supernok)
 */

#include "ua_server_internal.h"
#include "ua_services.h"

#ifdef UA_ENABLE_RBAC
#include "ua_server_rbac.h"
#endif

#ifdef UA_ENABLE_HISTORIZING
#include <open62541/plugin/historydatabase.h>
#endif

/* Indexed by the AttributeId, which starts at 1 */
static const UA_NodeAttributesMask attr2mask[28] = {
    UA_NODEATTRIBUTESMASK_NONE,
    UA_NODEATTRIBUTESMASK_NODEID,
    UA_NODEATTRIBUTESMASK_NODECLASS,
    UA_NODEATTRIBUTESMASK_BROWSENAME,
    UA_NODEATTRIBUTESMASK_DISPLAYNAME,
    UA_NODEATTRIBUTESMASK_DESCRIPTION,
    UA_NODEATTRIBUTESMASK_WRITEMASK,
    UA_NODEATTRIBUTESMASK_USERWRITEMASK,
    UA_NODEATTRIBUTESMASK_ISABSTRACT,
    UA_NODEATTRIBUTESMASK_SYMMETRIC,
    UA_NODEATTRIBUTESMASK_INVERSENAME,
    UA_NODEATTRIBUTESMASK_CONTAINSNOLOOPS,
    UA_NODEATTRIBUTESMASK_EVENTNOTIFIER,
    UA_NODEATTRIBUTESMASK_VALUE,
    UA_NODEATTRIBUTESMASK_DATATYPE,
    UA_NODEATTRIBUTESMASK_VALUERANK,
    UA_NODEATTRIBUTESMASK_ARRAYDIMENSIONS,
    UA_NODEATTRIBUTESMASK_ACCESSLEVEL,
    UA_NODEATTRIBUTESMASK_USERACCESSLEVEL,
    UA_NODEATTRIBUTESMASK_MINIMUMSAMPLINGINTERVAL,
    UA_NODEATTRIBUTESMASK_HISTORIZING,
    UA_NODEATTRIBUTESMASK_EXECUTABLE,
    UA_NODEATTRIBUTESMASK_USEREXECUTABLE,
    UA_NODEATTRIBUTESMASK_DATATYPEDEFINITION,
    UA_NODEATTRIBUTESMASK_ROLEPERMISSIONS,
    UA_NODEATTRIBUTESMASK_ROLEPERMISSIONS,
    UA_NODEATTRIBUTESMASK_ACCESSRESTRICTIONS,
    UA_NODEATTRIBUTESMASK_ACCESSLEVEL
};

static UA_UInt32
attributeId2AttributeMask(UA_AttributeId id) {
    /* The enum may be signed. The unsigned cast also rejects values that
     * became negative when converting the wire-level UInt32. */
    if(UA_UNLIKELY((UA_UInt32)id > UA_ATTRIBUTEID_ACCESSLEVELEX))
        return UA_NODEATTRIBUTESMASK_NONE;
    return attr2mask[id];
}

/******************/
/* Access Control */
/******************/

static UA_UInt32
getUserWriteMask(UA_Server *server, const UA_NodeHead *head) {
    const UA_Session *session = currentSession(server);
    if(session == &server->adminSession)
        return 0xFFFFFFFF; /* the local admin user has all rights */
    UA_UInt32 rights = head->writeMask;
    UA_SESSION_CALLBACK(server,
        rights &= server->config.accessControl.
            getUserRightsMask(server, &server->config.accessControl,
                              &session->sessionId, session->context,
                              &head->nodeId, head->context));
    return rights;
}

static UA_Byte
getAccessLevel(UA_Server *server, const UA_VariableNode *node) {
    const UA_Session *session = currentSession(server);
    if(session == &server->adminSession)
        return 0xFF; /* the local admin user has all rights */
    return node->accessLevel;
}

static UA_Byte
getUserAccessLevel(UA_Server *server, const UA_VariableNode *node) {
    const UA_Session *session = currentSession(server);
    if(session == &server->adminSession)
        return 0xFF; /* the local admin user has all rights */
    /* The plugin cannot override this */
    if(!isNodeValueAccessible(server, &node->head))
        return 0;
    UA_Byte rights = node->accessLevel;
    UA_SESSION_CALLBACK(server,
        rights &= server->config.accessControl.
            getUserAccessLevel(server, &server->config.accessControl,
                               &session->sessionId, session->context,
                               &node->head.nodeId, node->head.context));
    return rights;
}

#ifdef UA_ENABLE_PUBSUB
/* Check a target mapping without writing a probe value to the node. */
static UA_StatusCode
checkPubSubTargetAccess(UA_Server *server, const UA_FieldTargetDataType *target) {
    UA_StatusCode res = UA_STATUSCODE_GOOD;
    const UA_Node *node = UA_NODESTORE_GET(server, &target->targetNodeId);
    if(!node)
        return UA_STATUSCODE_BADNODEIDUNKNOWN;
    if(node->head.nodeClass != UA_NODECLASS_VARIABLE) {
        res = UA_STATUSCODE_BADNODECLASSINVALID;
    } else if(target->attributeId == UA_ATTRIBUTEID_VALUE) {
        if(!(getUserAccessLevel(server, &node->variableNode) & UA_ACCESSLEVELMASK_WRITE))
            res = UA_STATUSCODE_BADUSERACCESSDENIED;
    } else {
        UA_UInt32 mask = (target->attributeId == UA_ATTRIBUTEID_ACCESSLEVELEX) ?
            UA_WRITEMASK_ACCESSLEVELEX :
            attributeId2AttributeMask((UA_AttributeId)target->attributeId);
        if(!(getUserWriteMask(server, &node->head) & mask))
            res = UA_STATUSCODE_BADUSERACCESSDENIED;
    }
    UA_NODESTORE_RELEASE(server, node);
    return res;
}

UA_StatusCode
checkTargetVariables(UA_Server *server, const UA_TargetVariablesDataType *targets) {
    if(targets->targetVariablesSize && !targets->targetVariables)
        return UA_STATUSCODE_BADINVALIDARGUMENT;
    if(currentSession(server) == &server->adminSession)
        return UA_STATUSCODE_GOOD;
    UA_StatusCode res;
    if(!getServiceSession(server, &res))
        return res;
    for(size_t i = 0; i < targets->targetVariablesSize; i++) {
        res = checkPubSubTargetAccess(server, &targets->targetVariables[i]);
        if(res != UA_STATUSCODE_GOOD)
            return res;
    }
    return UA_STATUSCODE_GOOD;
}
#endif

static UA_Boolean
getUserExecutable(UA_Server *server, const UA_MethodNode *node) {
    const UA_Session *session = currentSession(server);
    if(session == &server->adminSession)
        return true; /* the local admin user has all rights */
    UA_Boolean rights = node->executable;
    UA_SESSION_CALLBACK(server,
        rights &= server->config.accessControl.
            getUserExecutable(server, &server->config.accessControl,
                              &session->sessionId, session->context,
                              &node->head.nodeId, node->head.context));
    return rights;
}

/****************/
/* Read Service */
/****************/

#ifdef UA_ENABLE_RBAC
static UA_StatusCode
readRolePermissions(UA_Server *server,
                    const UA_Node *node, UA_DataValue *v) {
    UA_Session *session = currentSession(server);
    if(session != &server->adminSession &&
       !(computeEffectivePermissions(server, node, session) & UA_PERMISSIONTYPE_READROLEPERMISSIONS))
        return UA_STATUSCODE_BADUSERACCESSDENIED;

    if(node->head.permissionIndex == UA_PERMISSION_INDEX_INVALID ||
       node->head.permissionIndex >= server->rolePermissionsSize) {
        UA_Variant_setArray(&v->value, NULL, 0,
                           &UA_TYPES[UA_TYPES_ROLEPERMISSIONTYPE]);
        return UA_STATUSCODE_GOOD;
    }

    const UA_RolePermissionEntry *rp =
        &server->rolePermissions[node->head.permissionIndex];

    /* If no entries -> return empty array */
    if(rp->rolePermissionsSize == 0 || !rp->rolePermissions) {
        UA_Variant_setArray(&v->value, NULL, 0,
                           &UA_TYPES[UA_TYPES_ROLEPERMISSIONTYPE]);
        return UA_STATUSCODE_GOOD;
    }

    UA_RolePermissionType *permissions = (UA_RolePermissionType*)
        UA_Array_new(rp->rolePermissionsSize, &UA_TYPES[UA_TYPES_ROLEPERMISSIONTYPE]);
    if(!permissions)
        return UA_STATUSCODE_BADOUTOFMEMORY;

    UA_StatusCode retval = UA_STATUSCODE_GOOD;
    for(size_t i = 0; i < rp->rolePermissionsSize; i++) {
        retval = UA_NodeId_copy(&rp->rolePermissions[i].roleId, &permissions[i].roleId);
        if(retval != UA_STATUSCODE_GOOD) {
            UA_Array_delete(permissions, i, &UA_TYPES[UA_TYPES_ROLEPERMISSIONTYPE]);
            return retval;
        }
        permissions[i].permissions = rp->rolePermissions[i].permissions;
    }

    UA_Variant_setArray(&v->value, permissions, rp->rolePermissionsSize,
                       &UA_TYPES[UA_TYPES_ROLEPERMISSIONTYPE]);
    return UA_STATUSCODE_GOOD;
}

static UA_StatusCode
readUserRolePermissions(UA_Server *server,
                        const UA_Node *node, UA_DataValue *v) {
    UA_Session *session = currentSession(server);
    /* Return only the roles that the current session has been granted */
    size_t entriesSize = 0;
    UA_RolePermissionType *entries = NULL;

    UA_StatusCode retval = getUserRolePermissions(server, session, node, &entriesSize, &entries);

    if(retval != UA_STATUSCODE_GOOD)
        return retval;

    UA_Variant_setArray(&v->value, entries, entriesSize,
                       &UA_TYPES[UA_TYPES_ROLEPERMISSIONTYPE]);
    return UA_STATUSCODE_GOOD;
}
#endif /* UA_ENABLE_RBAC */

static UA_StatusCode
readIsAbstractAttribute(const UA_Node *node, UA_Variant *v) {
    const UA_Boolean *isAbstract;
    switch(node->head.nodeClass) {
    case UA_NODECLASS_REFERENCETYPE:
        isAbstract = &node->referenceTypeNode.isAbstract;
        break;
    case UA_NODECLASS_OBJECTTYPE:
        isAbstract = &node->objectTypeNode.isAbstract;
        break;
    case UA_NODECLASS_VARIABLETYPE:
        isAbstract = &node->variableTypeNode.isAbstract;
        break;
    case UA_NODECLASS_DATATYPE:
        isAbstract = &node->dataTypeNode.isAbstract;
        break;
    default:
        return UA_STATUSCODE_BADATTRIBUTEIDINVALID;
    }

    return UA_Variant_setScalarCopy(v, isAbstract, &UA_TYPES[UA_TYPES_BOOLEAN]);
}

static UA_StatusCode
readInternalValueAttribute(UA_Server *server,
                           const UA_VariableNode *vn, UA_DataValue *v,
                           UA_NumericRange *rangeptr) {
    UA_Session *session = currentSession(server);

    /* Update the value by the user callback */
    if(vn->valueSource.internal.notifications.onRead) {
        UA_SESSION_CALLBACK(server,
            vn->valueSource.internal.notifications.
                onRead(server, &session->sessionId, session->context, &vn->head.nodeId,
                       vn->head.context, rangeptr, &vn->valueSource.internal.value));
        vn = (const UA_VariableNode*)
            UA_NODESTORE_GET_SELECTIVE(server, &vn->head.nodeId,
                                       UA_NODEATTRIBUTESMASK_VALUE,
                                       UA_REFERENCETYPESET_NONE,
                                       UA_BROWSEDIRECTION_INVALID);
        if(!vn)
            return UA_STATUSCODE_BADNODEIDUNKNOWN;
    }

    /* Set the result */
    UA_StatusCode retval = (!rangeptr) ?
        UA_DataValue_copy(&vn->valueSource.internal.value, v) :
        UA_DataValue_copyRange(&vn->valueSource.internal.value, v, *rangeptr);

    /* Clean up */
    if(vn->valueSource.internal.notifications.onRead)
        UA_NODESTORE_RELEASE(server, (const UA_Node *)vn);
    return retval;
}

static UA_StatusCode
readExternalValueAttribute(UA_Server *server,
                           const UA_VariableNode *vn, UA_DataValue *v,
                           UA_NumericRange *rangeptr) {
    UA_Session *session = currentSession(server);

    /* Update the value by the user callback */
    if(vn->valueSource.external.notifications.onRead)
        UA_SESSION_CALLBACK(server,
            vn->valueSource.external.notifications.
                onRead(server, &session->sessionId, session->context, &vn->head.nodeId,
                       vn->head.context, rangeptr, *vn->valueSource.external.value));

    /* Reload the value pointer */
    const UA_DataValue *val = UA_atomic_load(vn->valueSource.external.value);

    /* Set the result */
    return (!rangeptr) ? UA_DataValue_copy(val, v) : UA_DataValue_copyRange(val, v, *rangeptr);
}

static UA_StatusCode
readCallbackValueAttribute(UA_Server *server,
                           const UA_VariableNode *vn, UA_DataValue *v,
                           UA_TimestampsToReturn timestamps,
                           UA_NumericRange *rangeptr) {
    UA_Session *session = currentSession(server);

    if(!vn->valueSource.callback.read)
        return UA_STATUSCODE_BADINTERNALERROR;
    UA_Boolean sourceTimeStamp = (timestamps == UA_TIMESTAMPSTORETURN_SOURCE ||
                                  timestamps == UA_TIMESTAMPSTORETURN_BOTH);
    UA_StatusCode retval;
    UA_SESSION_CALLBACK(server,
        retval = vn->valueSource.callback.
            read(server,
                 &session->sessionId, session->context,
                 &vn->head.nodeId, vn->head.context,
                 sourceTimeStamp, rangeptr, v));
    if(retval == UA_STATUSCODE_GOOD && v->hasValue &&
       v->value.storageType == UA_VARIANT_DATA_NODELETE) {
        UA_DataValue v2;
        retval = UA_DataValue_copy(v, &v2);
        *v = v2;
    }
    return retval;
}

/* OPC UA Part 6: Non-nullable built-in types are Boolean and the 
 * numeric types (SByte..Double), StatusCode and Enumerations.
 * All remaining built-in types are nullable. */
static bool
isNullableDataType(UA_Server *server, const UA_NodeId *dataType) {
    const UA_DataType *type = UA_Server_findDataType(server, dataType);
    if(!type)
        return true; /* Unknown type */
    if(UA_DataType_isNumeric(type))
        return false;
    switch(type->typeKind) {
        case UA_DATATYPEKIND_BOOLEAN:
        case UA_DATATYPEKIND_STATUSCODE:
        case UA_DATATYPEKIND_ENUM:
            return false;
        default:
            return true;
    }
}

static UA_StatusCode
readValueAttributeComplete(UA_Server *server,
                           const UA_VariableNode *vn, UA_TimestampsToReturn timestamps,
                           const UA_String *indexRange, UA_DataValue *v) {
    UA_EventLoop *el = server->config.eventLoop;

    /* Parse the index range */
    UA_NumericRange range;
    UA_NumericRange *rangeptr = NULL;
    UA_StatusCode retval = UA_STATUSCODE_GOOD;
    if(indexRange && indexRange->length > 0) {
        retval = UA_NumericRange_parse(&range, *indexRange);
        if(retval != UA_STATUSCODE_GOOD)
            return retval;
        rangeptr = &range;
    }

    /* Read from the value source */
    switch(vn->valueSourceType) {
    case UA_VALUESOURCETYPE_INTERNAL:
        retval = readInternalValueAttribute(server, vn, v, rangeptr);
        break;
    case UA_VALUESOURCETYPE_EXTERNAL:
        retval = readExternalValueAttribute(server, vn, v, rangeptr);
        break;
    case UA_VALUESOURCETYPE_CALLBACK:
        retval = readCallbackValueAttribute(server, vn, v, timestamps, rangeptr);
        break;
    default:
        retval = UA_STATUSCODE_BADINTERNALERROR;
        break;
    }

    /* If not defined return a source timestamp of "now".
     * Static nodes always have the current time as source-time. */
    if(retval != UA_STATUSCODE_GOODCOMPLETESASYNCHRONOUSLY &&
       !v->hasSourceTimestamp) {
        v->sourceTimestamp = el->dateTime_now(el);
        v->hasSourceTimestamp = true;
    }

    /* Clean up */
    if(rangeptr)
        UA_free(range.dimensions);
    return retval;
}

UA_StatusCode
readValueAttributeRaw(UA_Server *server,
                      const UA_VariableNode *vn, UA_DataValue *v) {
    if(currentSession(server) == &server->nullSession)
        return UA_STATUSCODE_BADUSERACCESSDENIED;
    return readValueAttributeComplete(server, vn,
                                      UA_TIMESTAMPSTORETURN_NEITHER, NULL, v);
}

static const UA_String binEncoding = {sizeof("Default Binary")-1, (UA_Byte*)"Default Binary"};
static const UA_String xmlEncoding = {sizeof("Default XML")-1, (UA_Byte*)"Default XML"};
static const UA_String jsonEncoding = {sizeof("Default JSON")-1, (UA_Byte*)"Default JSON"};

#define CHECK_NODECLASS(CLASS)                                  \
    if(!(node->head.nodeClass & (CLASS))) {                     \
        retval = UA_STATUSCODE_BADATTRIBUTEIDINVALID;           \
        break;                                                  \
    }

static void
addMissingTimestamps(UA_Server *server, UA_DataValue *v,
              UA_TimestampsToReturn timestampsToReturn,
              UA_UInt32 attributeId) {
    /* Always use the current time as the server-timestamp */
    if(timestampsToReturn == UA_TIMESTAMPSTORETURN_SERVER ||
       timestampsToReturn == UA_TIMESTAMPSTORETURN_BOTH) {
        UA_EventLoop *el = server->config.eventLoop;
        v->serverTimestamp = el->dateTime_now(el);
        v->hasServerTimestamp = true;
        v->hasServerPicoseconds = false;
    } else {
        v->hasServerTimestamp = false;
        v->hasServerPicoseconds = false;
    }

    /* Remove source timestamps when not required */
    if(timestampsToReturn == UA_TIMESTAMPSTORETURN_SERVER ||
       timestampsToReturn == UA_TIMESTAMPSTORETURN_NEITHER) {
        v->hasSourceTimestamp = false;
        v->hasSourcePicoseconds = false;
    } else if(timestampsToReturn == UA_TIMESTAMPSTORETURN_SOURCE ||
              timestampsToReturn == UA_TIMESTAMPSTORETURN_BOTH) {
        /* Optional behavior and not required by the specification: Always
         * set a SourceTimestamp for the value attribute, even if the value
         * source didn't return one. */
        if(!v->hasSourceTimestamp && attributeId == UA_ATTRIBUTEID_VALUE) {
            UA_EventLoop *el = server->config.eventLoop;
            v->sourceTimestamp = el->dateTime_now(el);
            v->hasSourceTimestamp = true;
            v->hasSourcePicoseconds = false;
        }
    }
}

void
Operation_Read_complete(UA_Server *server, UA_DataValue *value,
                        UA_TimestampsToReturn ttr, UA_UInt32 attributeId,
                        UA_Boolean nonNullable) {
    /* A Good empty Value is not valid for non-nullable data types. Apply the
     * same normalization to synchronous and acknowledged async results. */
    if(nonNullable && (!value->hasValue || UA_Variant_isEmpty(&value->value)) &&
       (!value->hasStatus || !UA_StatusCode_isBad(value->status))) {
        value->hasValue = false;
        value->hasStatus = true;
        value->status = UA_STATUSCODE_BADWAITINGFORINITIALDATA;
    }
    addMissingTimestamps(server, value, ttr, attributeId);
}

#ifdef UA_ENABLE_TYPEDESCRIPTION
/* Status codes meaning the optional property is absent: fall through to the
 * next candidate instead of failing. */
static UA_Boolean
enumPropertyMissing(UA_StatusCode s) {
    return s == UA_STATUSCODE_BADNOMATCH ||
           s == UA_STATUSCODE_BADNOTFOUND ||
           s == UA_STATUSCODE_BADNODEIDUNKNOWN;
}

/* Build the EnumDefinition of a member-less Enumeration DataType from its
 * EnumValues or EnumStrings property (OPC UA Part 3 v1.05, 5.8.3). BadNotFound
 * if neither exists. */
static UA_StatusCode
buildEnumDefinitionFromProperties(UA_Server *server, const UA_NodeId *dataTypeId,
                                  UA_EnumDefinition *def) {
    UA_LOCK_ASSERT(&server->serviceMutex);
    UA_EnumDefinition_init(def);

    UA_StatusCode res = UA_STATUSCODE_GOOD;
    UA_Variant v;
    UA_Variant_init(&v);

    /* Prefer the EnumValues property (explicit values) */
    UA_StatusCode found =
        readObjectProperty(server, *dataTypeId,
                           UA_QUALIFIEDNAME(0, "EnumValues"), &v);
    if(!enumPropertyMissing(found) && found != UA_STATUSCODE_GOOD) {
        res = found; /* Genuine read error, propagate */
        goto out;
    }
    if(UA_Variant_hasArrayType(&v, &UA_TYPES[UA_TYPES_ENUMVALUETYPE]) &&
       v.arrayLength > 0) {
        def->fields = (UA_EnumField*)
            UA_Array_new(v.arrayLength, &UA_TYPES[UA_TYPES_ENUMFIELD]);
        if(!def->fields) {
            res = UA_STATUSCODE_BADOUTOFMEMORY;
            goto out;
        }
        def->fieldsSize = v.arrayLength;
        const UA_EnumValueType *ev = (const UA_EnumValueType*)v.data;
        for(size_t i = 0; i < v.arrayLength && res == UA_STATUSCODE_GOOD; i++) {
            UA_EnumField *f = &def->fields[i];
            f->value = ev[i].value;
            res = UA_String_copy(&ev[i].displayName.text, &f->name);
            if(res == UA_STATUSCODE_GOOD)
                res = UA_LocalizedText_copy(&ev[i].displayName, &f->displayName);
            if(res == UA_STATUSCODE_GOOD)
                res = UA_LocalizedText_copy(&ev[i].description, &f->description);
        }
        goto out;
    }

    /* Fall back to the EnumStrings property (implicit values 0..n-1) */
    UA_Variant_clear(&v);
    found = readObjectProperty(server, *dataTypeId,
                           UA_QUALIFIEDNAME(0, "EnumStrings"), &v);
    if(!enumPropertyMissing(found) && found != UA_STATUSCODE_GOOD) {
        res = found; /* Genuine read error, propagate */
        goto out;
    }
    if(UA_Variant_hasArrayType(&v, &UA_TYPES[UA_TYPES_LOCALIZEDTEXT]) &&
       v.arrayLength > 0) {
        def->fields = (UA_EnumField*)
            UA_Array_new(v.arrayLength, &UA_TYPES[UA_TYPES_ENUMFIELD]);
        if(!def->fields) {
            res = UA_STATUSCODE_BADOUTOFMEMORY;
            goto out;
        }
        def->fieldsSize = v.arrayLength;
        const UA_LocalizedText *lt = (const UA_LocalizedText*)v.data;
        for(size_t i = 0; i < v.arrayLength && res == UA_STATUSCODE_GOOD; i++) {
            UA_EnumField *f = &def->fields[i];
            f->value = (UA_Int64)i;
            res = UA_String_copy(&lt[i].text, &f->name);
            if(res == UA_STATUSCODE_GOOD)
                res = UA_LocalizedText_copy(&lt[i], &f->displayName);
        }
        goto out;
    }

    res = UA_STATUSCODE_BADNOTFOUND; /* Neither property present */

 out:
    UA_Variant_clear(&v);
    if(res != UA_STATUSCODE_GOOD)
        UA_EnumDefinition_clear(def);
    return res;
}

/* Replace the NodeId with the direct supertype of the DataType, the target of
 * its inverse HasSubtype reference. Keep the NodeId if there is no
 * supertype. */
static UA_StatusCode
readDataTypeSupertype(UA_Server *server, const UA_NodeId *dataTypeId,
                      UA_NodeId *supertypeId) {
    UA_LOCK_ASSERT(&server->serviceMutex);
    const UA_Node *node =
        UA_NODESTORE_GET_SELECTIVE(server, dataTypeId,
                                   UA_NODEATTRIBUTESMASK_NODEID | UA_NODEATTRIBUTESMASK_NODECLASS,
                                   UA_REFTYPESET(UA_REFERENCETYPEINDEX_HASSUBTYPE),
                                   UA_BROWSEDIRECTION_INVERSE);
    if(!node)
        return UA_STATUSCODE_GOOD;
    const UA_Node *supertype;
    UA_StatusCode res = getNodeType(server, &node->head, UA_NODEATTRIBUTESMASK_NODEID,
                                    UA_REFERENCETYPESET_NONE, UA_BROWSEDIRECTION_INVALID,
                                    &supertype);
    UA_NODESTORE_RELEASE(server, node);
    if(res != UA_STATUSCODE_GOOD || !supertype)
        return res;
    UA_NodeId id;
    res = UA_NodeId_copy(&supertype->head.nodeId, &id);
    UA_NODESTORE_RELEASE(server, supertype);
    if(res != UA_STATUSCODE_GOOD)
        return res;
    UA_NodeId_clear(supertypeId);
    *supertypeId = id;
    return UA_STATUSCODE_GOOD;
}

/* Build the EnumDefinition of a UInteger-based OptionSet DataType from its
 * OptionSetValues property (OPC UA Part 3 v1.05, 5.8.3). The array index is
 * the bit number, which is the value of the EnumField (8.52). Undefined bits
 * have a null LocalizedText and are skipped. BadNotFound if no bit is
 * defined. */
static UA_StatusCode
buildEnumDefinitionFromOptionSetValues(UA_Server *server, const UA_NodeId *dataTypeId,
                                       UA_EnumDefinition *def) {
    UA_LOCK_ASSERT(&server->serviceMutex);
    UA_EnumDefinition_init(def);

    size_t defined = 0;
    const UA_LocalizedText *lt;
    UA_EnumField *f;
    UA_Variant v;
    UA_Variant_init(&v);
    UA_StatusCode res =
        readObjectProperty(server, *dataTypeId,
                           UA_QUALIFIEDNAME(0, "OptionSetValues"), &v);
    if(res != UA_STATUSCODE_GOOD) {
        if(enumPropertyMissing(res))
            res = UA_STATUSCODE_BADNOTFOUND;
        goto out;
    }

    /* Count the defined bits */
    lt = (const UA_LocalizedText*)v.data;
    if(UA_Variant_hasArrayType(&v, &UA_TYPES[UA_TYPES_LOCALIZEDTEXT])) {
        for(size_t i = 0; i < v.arrayLength; i++) {
            if(lt[i].text.length > 0)
                defined++;
        }
    }
    if(defined == 0) {
        res = UA_STATUSCODE_BADNOTFOUND;
        goto out;
    }

    def->fields = (UA_EnumField*)
        UA_Array_new(defined, &UA_TYPES[UA_TYPES_ENUMFIELD]);
    if(!def->fields) {
        res = UA_STATUSCODE_BADOUTOFMEMORY;
        goto out;
    }
    def->fieldsSize = defined;

    f = def->fields;
    for(size_t i = 0; i < v.arrayLength && res == UA_STATUSCODE_GOOD; i++) {
        if(lt[i].text.length == 0)
            continue;
        f->value = (UA_Int64)i;
        res = UA_String_copy(&lt[i].text, &f->name);
        if(res == UA_STATUSCODE_GOOD)
            res = UA_LocalizedText_copy(&lt[i], &f->displayName);
        f++;
    }

 out:
    UA_Variant_clear(&v);
    if(res != UA_STATUSCODE_GOOD)
        UA_EnumDefinition_clear(def);
    return res;
}
#endif

/* Returns whether the operation is done or an async operation has been
 * triggered. */
UA_Boolean
Operation_ReadWithNode(UA_Server *server, const UA_Node *node,
                       UA_TimestampsToReturn timestampsToReturn, const UA_ReadValueId *id,
                       UA_DataValue *v, UA_Boolean *nonNullable) {
    UA_Session *session = currentSession(server);
    UA_assert(node != NULL);
    UA_LOG_TRACE_SESSION(server->config.logging, session,
                         "Read attribute %"PRIi32 " of Node %N",
                         id->attributeId, node->head.nodeId);

    /* Don't reveal that the node exists. Same as for a missing node. */
    if(!isNodeVisible(server, &node->head)) {
        v->hasStatus = true;
        v->status = UA_STATUSCODE_BADNODEIDUNKNOWN;
        return true;
    }

    /* Only Binary Encoding is supported */
    if(id->dataEncoding.name.length > 0 &&
       !UA_String_equal(&binEncoding, &id->dataEncoding.name)) {
        if(UA_String_equal(&xmlEncoding, &id->dataEncoding.name) ||
           UA_String_equal(&jsonEncoding, &id->dataEncoding.name))
           v->status = UA_STATUSCODE_BADDATAENCODINGUNSUPPORTED;
        else
           v->status = UA_STATUSCODE_BADDATAENCODINGINVALID;
        v->hasStatus = true;
        addMissingTimestamps(server, v, timestampsToReturn, id->attributeId);
        return true;
    }

    /* Index range for an attribute other than value */
    if(id->indexRange.length > 0 && id->attributeId != UA_ATTRIBUTEID_VALUE) {
        v->hasStatus = true;
        v->status = UA_STATUSCODE_BADINDEXRANGENODATA;
        addMissingTimestamps(server, v, timestampsToReturn, id->attributeId);
        return true;
    }

    /* Browse permits reading every attribute except Value and
     * RolePermissions, which have dedicated permission bits. */
    if(session == &server->nullSession ||
       (id->attributeId != UA_ATTRIBUTEID_VALUE &&
        id->attributeId != UA_ATTRIBUTEID_ROLEPERMISSIONS && !canBrowseNode(server, node))) {
        v->hasStatus = true;
        v->status = UA_STATUSCODE_BADUSERACCESSDENIED;
        addMissingTimestamps(server, v, timestampsToReturn, id->attributeId);
        return true;
    }

    /* Read the attribute */
    UA_StatusCode retval = UA_STATUSCODE_GOOD;
    switch(id->attributeId) {
    case UA_ATTRIBUTEID_NODEID:
        retval = UA_Variant_setScalarCopy(&v->value, &node->head.nodeId,
                                          &UA_TYPES[UA_TYPES_NODEID]);
        break;
    case UA_ATTRIBUTEID_NODECLASS:
        retval = UA_Variant_setScalarCopy(&v->value, &node->head.nodeClass,
                                          &UA_TYPES[UA_TYPES_NODECLASS]);
        break;
    case UA_ATTRIBUTEID_BROWSENAME:
        retval = UA_Variant_setScalarCopy(&v->value, &node->head.browseName,
                                          &UA_TYPES[UA_TYPES_QUALIFIEDNAME]);
        break;
    case UA_ATTRIBUTEID_DISPLAYNAME: {
        UA_LocalizedText lt = UA_Session_getNodeDisplayName(session, &node->head);
        retval = UA_Variant_setScalarCopy(&v->value, &lt,
                                          &UA_TYPES[UA_TYPES_LOCALIZEDTEXT]);
        break;
    }
    case UA_ATTRIBUTEID_DESCRIPTION: {
        UA_LocalizedText lt = UA_Session_getNodeDescription(session, &node->head);
        retval = UA_Variant_setScalarCopy(&v->value, &lt,
                                          &UA_TYPES[UA_TYPES_LOCALIZEDTEXT]);
        break;
    }
    case UA_ATTRIBUTEID_WRITEMASK:
        retval = UA_Variant_setScalarCopy(&v->value, &node->head.writeMask,
                                          &UA_TYPES[UA_TYPES_UINT32]);
        break;
    case UA_ATTRIBUTEID_USERWRITEMASK: {
        UA_UInt32 userWriteMask = getUserWriteMask(server, &node->head);
        retval = UA_Variant_setScalarCopy(&v->value, &userWriteMask,
                                          &UA_TYPES[UA_TYPES_UINT32]);
        break;
    }
    case UA_ATTRIBUTEID_ISABSTRACT:
        retval = readIsAbstractAttribute(node, &v->value);
        break;
    case UA_ATTRIBUTEID_SYMMETRIC:
        CHECK_NODECLASS(UA_NODECLASS_REFERENCETYPE);
        retval = UA_Variant_setScalarCopy(&v->value, &node->referenceTypeNode.symmetric,
                                          &UA_TYPES[UA_TYPES_BOOLEAN]);
        break;
    case UA_ATTRIBUTEID_INVERSENAME:
        CHECK_NODECLASS(UA_NODECLASS_REFERENCETYPE);
        if(node->referenceTypeNode.symmetric) {
            /* Symmetric reference types don't have an inverse name */
            retval = UA_STATUSCODE_BADATTRIBUTEIDINVALID;
            break;
        }
        retval = UA_Variant_setScalarCopy(&v->value, &node->referenceTypeNode.inverseName,
                                          &UA_TYPES[UA_TYPES_LOCALIZEDTEXT]);
        break;
    case UA_ATTRIBUTEID_CONTAINSNOLOOPS:
        CHECK_NODECLASS(UA_NODECLASS_VIEW);
        retval = UA_Variant_setScalarCopy(&v->value, &node->viewNode.containsNoLoops,
                                          &UA_TYPES[UA_TYPES_BOOLEAN]);
        break;
    case UA_ATTRIBUTEID_EVENTNOTIFIER:
        CHECK_NODECLASS(UA_NODECLASS_VIEW | UA_NODECLASS_OBJECT);
        if(node->head.nodeClass == UA_NODECLASS_VIEW) {
            retval = UA_Variant_setScalarCopy(&v->value, &node->viewNode.eventNotifier,
                                              &UA_TYPES[UA_TYPES_BYTE]);
        } else {
            retval = UA_Variant_setScalarCopy(&v->value, &node->objectNode.eventNotifier,
                                              &UA_TYPES[UA_TYPES_BYTE]);
        }
        break;
    case UA_ATTRIBUTEID_VALUE: {
        CHECK_NODECLASS(UA_NODECLASS_VARIABLE | UA_NODECLASS_VARIABLETYPE);
        /* VariableTypes don't have the AccessLevel concept. Always allow
         * reading the value. */
        if(node->head.nodeClass == UA_NODECLASS_VARIABLE) {
            /* The access to a value variable is granted via the UserAccessLevel
             * attribute (masked with the AccessLevel attribute). Bad_NotReadable
             * if the AccessLevel itself does not allow reading. */
            UA_Byte accessLevel = getAccessLevel(server, &node->variableNode);
            if(!(accessLevel & (UA_ACCESSLEVELMASK_READ))) {
                retval = UA_STATUSCODE_BADNOTREADABLE;
                break;
            }
            accessLevel = getUserAccessLevel(server, &node->variableNode);
            if(!(accessLevel & (UA_ACCESSLEVELMASK_READ))) {
                retval = UA_STATUSCODE_BADUSERACCESSDENIED;
                break;
            }
        }
        retval = readValueAttributeComplete(server, &node->variableNode,
                                            timestampsToReturn, &id->indexRange, v);
        break;
    }
    case UA_ATTRIBUTEID_DATATYPE:
        CHECK_NODECLASS(UA_NODECLASS_VARIABLE | UA_NODECLASS_VARIABLETYPE);
        retval = UA_Variant_setScalarCopy(&v->value, &node->variableTypeNode.dataType,
                                          &UA_TYPES[UA_TYPES_NODEID]);
        break;
    case UA_ATTRIBUTEID_VALUERANK:
        CHECK_NODECLASS(UA_NODECLASS_VARIABLE | UA_NODECLASS_VARIABLETYPE);
        retval = UA_Variant_setScalarCopy(&v->value, &node->variableTypeNode.valueRank,
                                          &UA_TYPES[UA_TYPES_INT32]);
        break;
    case UA_ATTRIBUTEID_ARRAYDIMENSIONS:
        CHECK_NODECLASS(UA_NODECLASS_VARIABLE | UA_NODECLASS_VARIABLETYPE);
        retval = UA_Variant_setArrayCopy(&v->value, node->variableTypeNode.arrayDimensions,
                                         node->variableTypeNode.arrayDimensionsSize,
                                         &UA_TYPES[UA_TYPES_UINT32]);
        break;
    case UA_ATTRIBUTEID_ACCESSLEVEL:
        CHECK_NODECLASS(UA_NODECLASS_VARIABLE);
        retval = UA_Variant_setScalarCopy(&v->value, &node->variableNode.accessLevel,
                                          &UA_TYPES[UA_TYPES_BYTE]);
        break;
    case UA_ATTRIBUTEID_ACCESSLEVELEX: {
        CHECK_NODECLASS(UA_NODECLASS_VARIABLE);
        UA_UInt32 accessLevelEx = node->variableNode.accessLevelExFlags |
            node->variableNode.accessLevel;
        retval = UA_Variant_setScalarCopy(&v->value, &accessLevelEx,
                                          &UA_TYPES[UA_TYPES_UINT32]);

        break;
    }
    case UA_ATTRIBUTEID_USERACCESSLEVEL: {
        CHECK_NODECLASS(UA_NODECLASS_VARIABLE);
        UA_Byte userAccessLevel = getUserAccessLevel(server, &node->variableNode);
        retval = UA_Variant_setScalarCopy(&v->value, &userAccessLevel,
                                          &UA_TYPES[UA_TYPES_BYTE]);
        break;
    }
    case UA_ATTRIBUTEID_MINIMUMSAMPLINGINTERVAL:
        CHECK_NODECLASS(UA_NODECLASS_VARIABLE);
        retval = UA_Variant_setScalarCopy(&v->value,
                                          &node->variableNode.minimumSamplingInterval,
                                          &UA_TYPES[UA_TYPES_DOUBLE]);
        break;
    case UA_ATTRIBUTEID_HISTORIZING:
        CHECK_NODECLASS(UA_NODECLASS_VARIABLE);
        retval = UA_Variant_setScalarCopy(&v->value, &node->variableNode.historizing,
                                          &UA_TYPES[UA_TYPES_BOOLEAN]);
        break;
    case UA_ATTRIBUTEID_EXECUTABLE:
        CHECK_NODECLASS(UA_NODECLASS_METHOD);
        retval = UA_Variant_setScalarCopy(&v->value, &node->methodNode.executable,
                                          &UA_TYPES[UA_TYPES_BOOLEAN]);
        break;
    case UA_ATTRIBUTEID_USEREXECUTABLE: {
        CHECK_NODECLASS(UA_NODECLASS_METHOD);
        UA_Boolean userExecutable =
            getUserExecutable(server, &node->methodNode);
        retval = UA_Variant_setScalarCopy(&v->value, &userExecutable,
                                          &UA_TYPES[UA_TYPES_BOOLEAN]);
        break;
    }
    case UA_ATTRIBUTEID_DATATYPEDEFINITION: {
        CHECK_NODECLASS(UA_NODECLASS_DATATYPE);
#ifdef UA_ENABLE_TYPEDESCRIPTION
        /* Find the DataType */
        const UA_DataType *type =
            UA_findDataTypeWithCustom(&node->head.nodeId, serverCustomTypes(server));
        if(!type) {
            retval = UA_STATUSCODE_BADATTRIBUTEIDINVALID;
            break;
        }

        UA_ExtensionObject typeDescr;
        retval = UA_DataType_toDescription(type, &typeDescr);
        if(UA_STATUSCODE_GOOD != retval)
            break;

        if(typeDescr.content.decoded.type == &UA_TYPES[UA_TYPES_STRUCTUREDESCRIPTION]) {
            UA_StructureDescription *sd = (UA_StructureDescription*)
                typeDescr.content.decoded.data;
            UA_NodeId_clear(&sd->dataTypeId);
            UA_QualifiedName_clear(&sd->name);
            memmove(sd, &sd->structureDefinition, sizeof(UA_StructureDefinition));
            UA_Variant_setScalar(&v->value, sd, &UA_TYPES[UA_TYPES_STRUCTUREDEFINITION]);
            UA_ExtensionObject_init(&typeDescr); /* Ownership moved to the Variant */

            /* The type description only knows Structure or Union. But the
             * BaseDataType is the direct supertype (OPC UA Part 3 v1.05,
             * Section 8.48). */
            UA_StructureDefinition *def = (UA_StructureDefinition*)v->value.data;
            retval = readDataTypeSupertype(server, &node->head.nodeId,
                                           &def->baseDataType);
            if(retval != UA_STATUSCODE_GOOD)
                UA_Variant_clear(&v->value);
        } else if(typeDescr.content.decoded.type == &UA_TYPES[UA_TYPES_ENUMDESCRIPTION]) {
            if(type->membersSize > 0) {
                /* UaExpert doesn't fall back to the EnumStrings property if the DataTypeDefinition attribute
                   can be read but has no fields. This breaks its method call dialog for enum parameters. */

                UA_EnumDescription *ed = (UA_EnumDescription*)
                    typeDescr.content.decoded.data;
                UA_NodeId_clear(&ed->dataTypeId);
                UA_QualifiedName_clear(&ed->name);
                memmove(ed, &ed->enumDefinition, sizeof(UA_EnumDefinition));
                UA_Variant_setScalar(&v->value, ed, &UA_TYPES[UA_TYPES_ENUMDEFINITION]);
                UA_ExtensionObject_init(&typeDescr); /* Ownership moved to the Variant */
            } else {
                /* No compiled members: build from the EnumValues/EnumStrings
                 * property (OPC UA Part 3 v1.05, Section 5.8.3) */
                UA_ExtensionObject_clear(&typeDescr);
                UA_EnumDefinition *enumDef = UA_EnumDefinition_new();
                if(!enumDef) {
                    retval = UA_STATUSCODE_BADOUTOFMEMORY;
                    break;
                }
                UA_StatusCode res =
                    buildEnumDefinitionFromProperties(server, &node->head.nodeId,
                                                      enumDef);
                if(res != UA_STATUSCODE_GOOD) {
                    UA_EnumDefinition_delete(enumDef);
                    /* No property: BadAttributeIdInvalid; else propagate */
                    retval = (res == UA_STATUSCODE_BADNOTFOUND) ?
                        UA_STATUSCODE_BADATTRIBUTEIDINVALID : res;
                    break;
                }
                UA_Variant_setScalar(&v->value, enumDef,
                                     &UA_TYPES[UA_TYPES_ENUMDEFINITION]);
            }
        } else if(type->typeKind == UA_DATATYPEKIND_BYTE ||
                  type->typeKind == UA_DATATYPEKIND_UINT16 ||
                  type->typeKind == UA_DATATYPEKIND_UINT32 ||
                  type->typeKind == UA_DATATYPEKIND_UINT64) {
            /* A UInteger subtype with the OptionSetValues property represents
             * an OptionSet. Its DataTypeDefinition is an EnumDefinition (OPC
             * UA Part 3 v1.05, Section 5.8.3). */
            UA_ExtensionObject_clear(&typeDescr);
            UA_EnumDefinition *enumDef = UA_EnumDefinition_new();
            if(!enumDef) {
                retval = UA_STATUSCODE_BADOUTOFMEMORY;
                break;
            }
            UA_StatusCode res =
                buildEnumDefinitionFromOptionSetValues(server, &node->head.nodeId,
                                                       enumDef);
            if(res != UA_STATUSCODE_GOOD) {
                UA_EnumDefinition_delete(enumDef);
                /* Not an OptionSet: BadAttributeIdInvalid; else propagate */
                retval = (res == UA_STATUSCODE_BADNOTFOUND) ?
                    UA_STATUSCODE_BADATTRIBUTEIDINVALID : res;
                break;
            }
            UA_Variant_setScalar(&v->value, enumDef,
                                 &UA_TYPES[UA_TYPES_ENUMDEFINITION]);
        } else {
            /* E.g. SimpleTypeDescription: no DataTypeDefinition encoding */
            UA_ExtensionObject_clear(&typeDescr);
            retval = UA_STATUSCODE_BADATTRIBUTEIDINVALID;
        }
#else
        retval = UA_STATUSCODE_BADATTRIBUTEIDINVALID;
#endif
        break;
    }
    case UA_ATTRIBUTEID_ROLEPERMISSIONS:
#ifdef UA_ENABLE_RBAC
        retval = readRolePermissions(server, node, v);
#else
        retval = UA_STATUSCODE_BADATTRIBUTEIDINVALID;
#endif
        break;
    case UA_ATTRIBUTEID_USERROLEPERMISSIONS:
#ifdef UA_ENABLE_RBAC
        retval = readUserRolePermissions(server, node, v);
#else
        /* Without RBAC, return empty array */
        UA_Variant_setArray(&v->value, NULL, 0,
                           &UA_TYPES[UA_TYPES_ROLEPERMISSIONTYPE]);
        retval = UA_STATUSCODE_GOOD;
#endif
        break;
    case UA_ATTRIBUTEID_ACCESSRESTRICTIONS:
        /* TODO: Add support for AccessRestrictions from the 1.04 spec */
        retval = UA_STATUSCODE_BADATTRIBUTEIDINVALID;
        break;

    default:
        retval = UA_STATUSCODE_BADATTRIBUTEIDINVALID;
    }

    /* Snapshot type metadata for deferred completion. Short-circuit before
     * inspecting v when it belongs to a worker. Ordinary nonempty synchronous
     * reads do not need an extra datatype lookup. */
    UA_Boolean needsValue =
        (retval == UA_STATUSCODE_GOODCOMPLETESASYNCHRONOUSLY ||
         (retval == UA_STATUSCODE_GOOD && UA_Variant_isEmpty(&v->value))) &&
        id->attributeId == UA_ATTRIBUTEID_VALUE &&
        (node->head.nodeClass == UA_NODECLASS_VARIABLE ||
         node->head.nodeClass == UA_NODECLASS_VARIABLETYPE) &&
        !isNullableDataType(server, &node->variableNode.dataType);
    if(nonNullable)
        *nonNullable = needsValue;

    /* The worker owns the output until it calls the result setter. */
    if(retval == UA_STATUSCODE_GOODCOMPLETESASYNCHRONOUSLY)
        return false;

    /* Reading has failed? */
    if(retval == UA_STATUSCODE_GOOD) {
        v->hasValue = true;
    } else {
        /* Signal that reading has failed. */
        v->hasStatus = true;
        v->status = retval;
    }

    Operation_Read_complete(server, v, timestampsToReturn, id->attributeId, needsValue);

    return true;
}

UA_Boolean
Operation_Read(UA_Server *server, UA_TimestampsToReturn ttr,
               const UA_ReadValueId *rvi, UA_DataValue *dv, UA_Boolean *nonNullable) {
    /* Get the node (with only the selected attribute if the NodeStore supports that) */
    UA_UInt32 attrMask = attributeId2AttributeMask((UA_AttributeId)rvi->attributeId);
    const UA_Node *node =
        UA_NODESTORE_GET_SELECTIVE(server, &rvi->nodeId, attrMask,
                                   UA_REFERENCETYPESET_NONE, UA_BROWSEDIRECTION_INVALID);
    if(!node) {
        dv->hasStatus = true;
        dv->status = UA_STATUSCODE_BADNODEIDUNKNOWN;
        return true;
    }

    /* Perform the read operation */
    UA_Boolean done = Operation_ReadWithNode(server, node, ttr, rvi, dv, nonNullable);
    UA_NODESTORE_RELEASE(server, node);
    return done;
}

UA_StatusCode
readAttribute(UA_Server *server, const UA_NodeId *nodeId,
              const UA_AttributeId attributeId, void *v) {
    UA_LOCK_ASSERT(&server->serviceMutex);

    /* Call the read service */
    UA_ReadValueId item;
    UA_ReadValueId_init(&item);
    item.nodeId = *nodeId;
    item.attributeId = attributeId;
    UA_DataValue dv;
    UA_DataValue_init(&dv);
    readNoAsync(server, UA_TIMESTAMPSTORETURN_NEITHER, &item, &dv);

    /* Check the return value */
    UA_StatusCode retval = UA_STATUSCODE_GOOD;
    /* The status may be uncertain */
    if(dv.hasStatus && dv.status >= UA_STATUSCODE_BAD)
        retval = dv.status;
    else if(!dv.hasValue)
        retval = UA_STATUSCODE_BADUNEXPECTEDERROR;
    if(retval != UA_STATUSCODE_GOOD) {
        UA_DataValue_clear(&dv);
        return retval;
    }

    if(attributeId == UA_ATTRIBUTEID_VALUE ||
       attributeId == UA_ATTRIBUTEID_ARRAYDIMENSIONS ||
       attributeId == UA_ATTRIBUTEID_ROLEPERMISSIONS ||
       attributeId == UA_ATTRIBUTEID_USERROLEPERMISSIONS) {
        /* Return the entire variant */
        memcpy(v, &dv.value, sizeof(UA_Variant));
    } else {
        /* Return the variant content only */
        memcpy(v, dv.value.data, dv.value.type->memSize);
        UA_free(dv.value.data);
    }
    return retval;
}

/* Exposes the Read service to local users */
UA_DataValue
UA_Server_read(UA_Server *server, const UA_ReadValueId *item,
               UA_TimestampsToReturn timestamps) {
    lockServer(server);
    UA_DataValue dv;
    UA_DataValue_init(&dv);
    readNoAsync(server, timestamps, item, &dv);
    unlockServer(server);
    return dv;
}

/* Used in inline functions exposing the Read service with more syntactic sugar
 * for individual attributes */
static UA_StatusCode
__Server_read(UA_Server *server, const UA_NodeId *nodeId,
                 const UA_AttributeId attributeId, void *v) {
    lockServer(server);
    UA_StatusCode retval = readAttribute(server, nodeId, attributeId, v);
    unlockServer(server);
    return retval;
}

UA_StatusCode
UA_Server_readNodeId(UA_Server *server, const UA_NodeId nodeId, UA_NodeId *out) {
    return __Server_read(server, &nodeId, UA_ATTRIBUTEID_NODEID, out);
}

UA_StatusCode
UA_Server_readNodeClass(UA_Server *server, const UA_NodeId nodeId, UA_NodeClass *out) {
    return __Server_read(server, &nodeId, UA_ATTRIBUTEID_NODECLASS, out);
}

UA_StatusCode
UA_Server_readBrowseName(UA_Server *server, const UA_NodeId nodeId, UA_QualifiedName *out) {
    return __Server_read(server, &nodeId, UA_ATTRIBUTEID_BROWSENAME, out);
}

UA_StatusCode
UA_Server_readDisplayName(UA_Server *server, const UA_NodeId nodeId, UA_LocalizedText *out) {
    return __Server_read(server, &nodeId, UA_ATTRIBUTEID_DISPLAYNAME, out);
}

UA_StatusCode
UA_Server_readDescription(UA_Server *server, const UA_NodeId nodeId, UA_LocalizedText *out) {
    return __Server_read(server, &nodeId, UA_ATTRIBUTEID_DESCRIPTION, out);
}

UA_StatusCode
UA_Server_readWriteMask(UA_Server *server, const UA_NodeId nodeId, UA_UInt32 *out) {
    return __Server_read(server, &nodeId, UA_ATTRIBUTEID_WRITEMASK, out);
}

UA_StatusCode
UA_Server_readIsAbstract(UA_Server *server, const UA_NodeId nodeId, UA_Boolean *out) {
    return __Server_read(server, &nodeId, UA_ATTRIBUTEID_ISABSTRACT, out);
}

UA_StatusCode
UA_Server_readSymmetric(UA_Server *server, const UA_NodeId nodeId, UA_Boolean *out) {
    return __Server_read(server, &nodeId, UA_ATTRIBUTEID_SYMMETRIC, out);
}

UA_StatusCode
UA_Server_readInverseName(UA_Server *server, const UA_NodeId nodeId, UA_LocalizedText *out) {
    return __Server_read(server, &nodeId, UA_ATTRIBUTEID_INVERSENAME, out);
}

UA_StatusCode
UA_Server_readContainsNoLoops(UA_Server *server, const UA_NodeId nodeId, UA_Boolean *out) {
    return __Server_read(server, &nodeId, UA_ATTRIBUTEID_CONTAINSNOLOOPS, out);
}

UA_StatusCode
UA_Server_readEventNotifier(UA_Server *server, const UA_NodeId nodeId, UA_Byte *out) {
    return __Server_read(server, &nodeId, UA_ATTRIBUTEID_EVENTNOTIFIER, out);
}

UA_StatusCode
UA_Server_readValue(UA_Server *server, const UA_NodeId nodeId, UA_Variant *out) {
    return __Server_read(server, &nodeId, UA_ATTRIBUTEID_VALUE, out);
}

UA_StatusCode
UA_Server_readDataType(UA_Server *server, const UA_NodeId nodeId, UA_NodeId *out) {
    return __Server_read(server, &nodeId, UA_ATTRIBUTEID_DATATYPE, out);
}

UA_StatusCode
UA_Server_readValueRank(UA_Server *server, const UA_NodeId nodeId, UA_Int32 *out) {
    return __Server_read(server, &nodeId, UA_ATTRIBUTEID_VALUERANK, out);
}

UA_StatusCode
UA_Server_readArrayDimensions(UA_Server *server, const UA_NodeId nodeId, UA_Variant *out) {
    return __Server_read(server, &nodeId, UA_ATTRIBUTEID_ARRAYDIMENSIONS, out);
}

UA_StatusCode
UA_Server_readAccessLevel(UA_Server *server, const UA_NodeId nodeId, UA_Byte *out) {
    return __Server_read(server, &nodeId, UA_ATTRIBUTEID_ACCESSLEVEL, out);
}

UA_StatusCode
UA_Server_readAccessLevelEx(UA_Server *server, const UA_NodeId nodeId, UA_UInt32 *out) {
    return __Server_read(server, &nodeId, UA_ATTRIBUTEID_ACCESSLEVELEX, out);
}

UA_StatusCode
UA_Server_readMinimumSamplingInterval(UA_Server *server, const UA_NodeId nodeId, UA_Double *out) {
    return __Server_read(server, &nodeId, UA_ATTRIBUTEID_MINIMUMSAMPLINGINTERVAL, out);
}

UA_StatusCode
UA_Server_readHistorizing(UA_Server *server, const UA_NodeId nodeId, UA_Boolean *out) {
    return __Server_read(server, &nodeId, UA_ATTRIBUTEID_HISTORIZING, out);
}

UA_StatusCode
UA_Server_readExecutable(UA_Server *server, const UA_NodeId nodeId, UA_Boolean *out) {
    return __Server_read(server, &nodeId, UA_ATTRIBUTEID_EXECUTABLE, out);
}

UA_StatusCode
UA_Server_readRolePermissions(UA_Server *server, const UA_NodeId nodeId,
                              UA_Variant *out) {
    return __Server_read(server, &nodeId, UA_ATTRIBUTEID_ROLEPERMISSIONS, out);
}

UA_StatusCode
UA_Server_readUserRolePermissions(UA_Server *server, const UA_NodeId nodeId,
                                  UA_Variant *out) {
    return __Server_read(server, &nodeId, UA_ATTRIBUTEID_USERROLEPERMISSIONS, out);
}

UA_StatusCode
UA_Server_readAccessRestrictions(UA_Server *server, const UA_NodeId nodeId,
                                 UA_AccessRestrictionType *out) {
    return __Server_read(server, &nodeId, UA_ATTRIBUTEID_ACCESSRESTRICTIONS, out);
}

static UA_WriteValue
attributeWriteValue(const UA_NodeId *nodeId, UA_AttributeId attributeId,
                    const void *attr, const UA_DataType *attr_type) {
    UA_WriteValue wvalue;
    UA_WriteValue_init(&wvalue);
    wvalue.nodeId = *nodeId;
    wvalue.attributeId = attributeId;
    wvalue.value.hasValue = true;
    if(attr_type == &UA_TYPES[UA_TYPES_VARIANT]) {
        wvalue.value.value = *(const UA_Variant*)attr;
    } else if(attr_type == &UA_TYPES[UA_TYPES_DATAVALUE]) {
        wvalue.value = *(const UA_DataValue*)attr;
    } else {
        /* The write operation borrows the attribute value. */
        UA_Variant_setScalar(&wvalue.value.value,
                             (void*)(uintptr_t)attr, attr_type);
    }
    return wvalue;
}

UA_StatusCode
writeAttribute(UA_Server *server, const UA_NodeId *nodeId, UA_AttributeId attributeId,
               const void *value, const UA_DataType *type, UA_WriteOrigin origin) {
    UA_LOCK_ASSERT(&server->serviceMutex);
    UA_assert(origin != UA_WRITE_ADDNODE || attributeId == UA_ATTRIBUTEID_VALUE ||
              attributeId == UA_ATTRIBUTEID_DATATYPE || attributeId == UA_ATTRIBUTEID_ARRAYDIMENSIONS);
    UA_assert(origin != UA_WRITE_SERVER_PROPERTY || attributeId == UA_ATTRIBUTEID_VALUE ||
              attributeId == UA_ATTRIBUTEID_ACCESSLEVEL);
    UA_WriteValue wv = attributeWriteValue(nodeId, attributeId, value, type);
    return writeNoAsync(server, &wv, origin);
}

static UA_StatusCode
findObjectProperty(UA_Server *server, UA_NodeId objectId, UA_QualifiedName propertyName,
                   UA_NodeId *propertyId) {
    UA_StatusCode res;
    if(!getServiceSession(server, &res))
        return res;
    return browseSingleTarget(server, objectId, UA_NS0ID(HASPROPERTY), propertyName, propertyId);
}

UA_StatusCode
readObjectProperty(UA_Server *server, UA_NodeId objectId, UA_QualifiedName propertyName,
                   UA_Variant *value) {
    UA_NodeId id;
    UA_StatusCode res = findObjectProperty(server, objectId, propertyName, &id);
    if(res == UA_STATUSCODE_GOOD) {
        res = readAttribute(server, &id, UA_ATTRIBUTEID_VALUE, value);
        UA_NodeId_clear(&id);
    }
    return res;
}

UA_StatusCode
writeObjectProperty(UA_Server *server, UA_NodeId objectId, UA_QualifiedName propertyName,
                    const UA_Variant *value, UA_WriteOrigin origin) {
    UA_NodeId id;
    UA_StatusCode res = findObjectProperty(server, objectId, propertyName, &id);
    if(res == UA_STATUSCODE_GOOD) {
        res = writeAttribute(server, &id, UA_ATTRIBUTEID_VALUE, value,
                             &UA_TYPES[UA_TYPES_VARIANT], origin);
        UA_NodeId_clear(&id);
    }
    return res;
}

UA_StatusCode
UA_Server_readObjectProperty(UA_Server *server, const UA_NodeId objectId,
                             const UA_QualifiedName propertyName,
                             UA_Variant *value) {
    lockServer(server);
    UA_StatusCode retval = readObjectProperty(server, objectId, propertyName, value);
    unlockServer(server);
    return retval;
}

/*****************/
/* Type Checking */
/*****************/

static UA_Boolean
compatibleValueDataType(UA_Server *server, const UA_DataType *dataType,
                        const UA_NodeId *constraintDataType) {
    if(compatibleDataTypes(server, &dataType->typeId, constraintDataType))
        return true;

    /* For actual values, the constraint DataType may be a subtype of the
     * DataType of the value -- subtyping in the wrong direction. E.g. UtcTime
     * is a subtype of DateTime. But we allow the value to be encoded as a
     * DateTime value when transferred over the wire.
     *
     * Note that all structures are subtypes of ExtensionObject (== Structure in
     * the Node hierarchy). But we usually do not encounter ExtensionObjects
     * here. Because the values are typically unwrapped from the ExtensionObject
     * during the decoding. */
    return isNodeInTree_singleRef(server, constraintDataType, &dataType->typeId,
                                  UA_REFERENCETYPEINDEX_HASSUBTYPE);
}

UA_Boolean
compatibleDataTypes(UA_Server *server, const UA_NodeId *dataType,
                    const UA_NodeId *constraintDataType) {
    /* Do not allow empty datatypes */
    if(UA_NodeId_isNull(dataType))
       return false;

    /* No constraint or Variant / BaseDataType which allows any content */
    if(UA_NodeId_isNull(constraintDataType) ||
       UA_NodeId_equal(constraintDataType, &UA_TYPES[UA_TYPES_VARIANT].typeId))
        return true;

    /* Same datatypes */
    if(UA_NodeId_equal(dataType, constraintDataType))
        return true;

    /* Is the DataType a subtype of the constraint type? */
    if(isNodeInTree_singleRef(server, dataType, constraintDataType,
                              UA_REFERENCETYPEINDEX_HASSUBTYPE))
        return true;

    return false;
}

/* Test whether a ValueRank and the given arraydimensions are compatible.
 *
 * 5.6.2 Variable NodeClass: If the maximum is unknown the value shall be 0. The
 * number of elements shall be equal to the value of the ValueRank Attribute.
 * This Attribute shall be null if ValueRank <= 0. */
UA_Boolean
compatibleValueRankArrayDimensions(UA_Server *server,
                                   UA_Int32 valueRank, size_t arrayDimensionsSize) {
    UA_Session *session = currentSession(server);
    /* ValueRank invalid */
    if(valueRank < UA_VALUERANK_SCALAR_OR_ONE_DIMENSION) {
        UA_LOG_INFO_SESSION(server->config.logging, session,
                            "The ValueRank is invalid (< -3)");
        return false;
    }

    /* case -3, UA_VALUERANK_SCALAR_OR_ONE_DIMENSION: the value can be a scalar
     *   or a one dimensional array
     * case -2, UA_VALUERANK_ANY: the value can be a scalar or an array with any
     *   number of dimensions
     * case -1, UA_VALUERANK_SCALAR: the value is a scalar
     * case 0, UA_VALUERANK_ONE_OR_MORE_DIMENSIONS: the value is an array with
     *   one or more dimensions */
    if(valueRank <= UA_VALUERANK_ONE_OR_MORE_DIMENSIONS) {
        if(arrayDimensionsSize > 0) {
            UA_LOG_INFO_SESSION(server->config.logging, session,
                                "No ArrayDimensions can be defined for a ValueRank <= 0");
            return false;
        }
        return true;
    }

    /* case >= 1, UA_VALUERANK_ONE_DIMENSION: the value is an array with the
       specified number of dimensions */
    if(arrayDimensionsSize != (size_t)valueRank) {
        UA_LOG_INFO_SESSION(server->config.logging, session,
                            "The number of ArrayDimensions is not equal to "
                            "the (positive) ValueRank");
        return false;
    }
    return true;
}

UA_Boolean
compatibleValueRanks(UA_Int32 valueRank, UA_Int32 constraintValueRank) {
    switch(constraintValueRank) {
    case UA_VALUERANK_ANY:
        return true;
    case UA_VALUERANK_SCALAR_OR_ONE_DIMENSION:
        return valueRank == UA_VALUERANK_SCALAR_OR_ONE_DIMENSION ||
               valueRank == UA_VALUERANK_SCALAR || valueRank == UA_VALUERANK_ONE_DIMENSION;
    case UA_VALUERANK_ONE_OR_MORE_DIMENSIONS:
        return valueRank >= UA_VALUERANK_ONE_OR_MORE_DIMENSIONS;
    default:
        return valueRank == constraintValueRank;
    }
}

UA_Boolean
compatibleArrayDimensions(size_t constraintArrayDimensionsSize,
                          const UA_UInt32 *constraintArrayDimensions,
                          size_t testArrayDimensionsSize,
                          const UA_UInt32 *testArrayDimensions) {
    /* No array dimensions defined -> everything is permitted if the value rank fits */
    if(constraintArrayDimensionsSize == 0)
        return true;

    /* Dimension count must match */
    if(testArrayDimensionsSize != constraintArrayDimensionsSize)
        return false;

    /* Dimension lengths must not be larger than the constraint. Zero in the
     * constraint indicates a wildcard. */
    for(size_t i = 0; i < constraintArrayDimensionsSize; ++i) {
        if(constraintArrayDimensions[i] < testArrayDimensions[i] &&
           constraintArrayDimensions[i] != 0)
            return false;
    }
    return true;
}

/* Return the reason for a mismatch, or NULL. Infer a missing dimension
 * locally so the Variant never borrows a pointer into this stack frame. */
static const char *
checkValueShape(const UA_Variant *value, UA_Int32 targetRank,
                size_t boundsSize, const UA_UInt32 *bounds) {
    if(!boundsSize) {
        if(targetRank == UA_VALUERANK_ANY)
            return NULL;
        if(targetRank == UA_VALUERANK_SCALAR)
            return (!value->arrayDimensionsSize && UA_Variant_isScalar(value)) ?
                NULL : "ValueRank of the value is incompatible";
    }

    size_t dimsSize = value->arrayDimensionsSize;
    const UA_UInt32 *dims = value->arrayDimensions;
    UA_UInt32 length;
    if(!dimsSize && !UA_Variant_isScalar(value)) {
        dimsSize = 1;
        length = (UA_UInt32)value->arrayLength;
        dims = &length;
        /* Empty arrays without explicit dimensions fit any bounds. */
        if(!length)
            boundsSize = 0;
    }

    if(boundsSize && (!dims || !compatibleArrayDimensions(boundsSize, bounds,
                                                          dimsSize, dims)))
        return "ArrayDimensions of the value are incompatible";

    /* Null arrays have no fixed dimensions, but are never scalars. */
    if(!value->data && targetRank != UA_VALUERANK_SCALAR &&
       targetRank >= UA_VALUERANK_SCALAR_OR_ONE_DIMENSION)
        return NULL;
    UA_Int32 rank = dimsSize ? (UA_Int32)dimsSize : UA_VALUERANK_SCALAR;
    if(!compatibleValueRanks(rank, targetRank))
        return "ValueRank of the value is incompatible";
    return NULL;
}

static void
freeWrapperArray(void *app, void *context) {
    UA_free(context);
}

static void
unwrapEOArray(UA_Server *server, UA_Variant *value) {
    UA_assert(value->type == &UA_TYPES[UA_TYPES_EXTENSIONOBJECT] && value->arrayLength > 0);

    /* All eo need to be already decoded and have the same wrapped type */
    UA_ExtensionObject *eo = (UA_ExtensionObject*)value->data;
    const UA_DataType *innerType = eo[0].content.decoded.type;
    for(size_t i = 0; i < value->arrayLength; i++) {
        if(eo[i].encoding != UA_EXTENSIONOBJECT_DECODED &&
           eo[i].encoding != UA_EXTENSIONOBJECT_DECODED_NODELETE)
            return;
        if(eo[i].content.decoded.type != innerType)
            return;
    }

    /* Allocate the array for the unwrapped data. Since the adjusted value is
     * not cleaned up (only the original value), this memory is being cleaned up
     * by a delayed callback in the server after the method call has
     * finished. */
    UA_DelayedCallback *dc = (UA_DelayedCallback*)
        UA_malloc(sizeof(UA_DelayedCallback) + (value->arrayLength * innerType->memSize));
    if(!dc)
        return;

    /* Move the content */
    uintptr_t pos = ((uintptr_t)dc) + sizeof(UA_DelayedCallback);
    void *unwrappedArray = (void*)pos;
    for(size_t i = 0; i < value->arrayLength; i++) {
        memcpy((void*)pos, eo[i].content.decoded.data, innerType->memSize);
        pos += innerType->memSize;
    }

    /* Adjust the value */
    value->type = innerType;
    value->data = unwrappedArray;

    /* Add the delayed callback to free the memory of the unwrapped array */
    dc->callback = freeWrapperArray;
    dc->application = NULL;
    dc->context = dc;
    UA_EventLoop *el = server->config.eventLoop;
    el->addDelayedCallback(el, dc);
}

const UA_Variant *
typeCheckValue(UA_Server *server, const UA_Argument *definition,
               const UA_DataType *type, const UA_Variant *value,
               UA_Variant *adjusted, const char **reason) {
    const UA_NodeId *targetId = &definition->dataType;
    const UA_Variant *candidate = value;
    UA_Variant tmp;
    const char *error;

    /* The usual method call needs only the shape check. */
    if(type && value->type == type)
        goto checkShape;

    /* Empty values and untyped arrays cannot satisfy a scalar definition. */
    if(definition->valueRank == UA_VALUERANK_SCALAR &&
       (!value->data || value->data == UA_EMPTY_ARRAY_SENTINEL))
        goto checkShape;

    if(UA_Variant_isEmpty(value)) {
        if(UA_NodeId_equal(targetId, &UA_TYPES[UA_TYPES_VARIANT].typeId) ||
           UA_NodeId_isNull(targetId) || server->bootstrapNS0 ||
           server->config.allowEmptyVariables == UA_RULEHANDLING_ACCEPT)
            return value;

        UA_Session *session = currentSession(server);
        UA_LOG_INFO_SESSION(server->config.logging, session,
                            "Only Variables with data type BaseDataType "
                            "can contain an empty value");
        if(server->config.allowEmptyVariables == UA_RULEHANDLING_WARN)
            return value;
        error = "Empty value only allowed for BaseDataType";
        goto fail;
    }

    /* Empty ExtensionObject arrays have no element type to check, but
     * the same rank and dimension constraints still apply. */
    if(value->type == &UA_TYPES[UA_TYPES_EXTENSIONOBJECT] &&
       value->arrayLength == 0 && !UA_Variant_isScalar(value))
        goto checkShape;

    /* Stage changes until the converted value has passed all checks. This
     * also permits adjusted to alias value. */
    if(adjusted) {
        tmp = *value;
        if(value->type == &UA_TYPES[UA_TYPES_EXTENSIONOBJECT] && value->arrayLength)
            unwrapEOArray(server, &tmp);
        adjustType(&tmp, type);
        if(tmp.type != value->type || tmp.data != value->data) {
            candidate = &tmp;
            if(tmp.type == type)
                goto checkShape;
        }
    }

    if(!compatibleValueDataType(server, candidate->type, targetId)) {
        error = "DataType of the value is incompatible";
        goto fail;
    }

 checkShape:
    error = checkValueShape(candidate, definition->valueRank,
                            definition->arrayDimensionsSize, definition->arrayDimensions);
    if(error)
        goto fail;
    if(candidate == value)
        return value;
    tmp.storageType = UA_VARIANT_DATA_NODELETE;
    *adjusted = tmp;
    return adjusted;

 fail:
    if(reason)
        *reason = error;
    return NULL;
}

/*****************/
/* Write Service */
/*****************/

/* A VariableType with instances or subtypes cannot change its constraints. */
static UA_StatusCode
checkVariableTypeChange(UA_Server *server, const UA_NodeHead *head) {
    if(head->nodeClass != UA_NODECLASS_VARIABLETYPE)
        return UA_STATUSCODE_GOOD;
    UA_Boolean used;
    UA_StatusCode res = hasSubTypeOrInstances(server, head, &used);
    if(res != UA_STATUSCODE_GOOD)
        return res;
    return used ? UA_STATUSCODE_BADINTERNALERROR : UA_STATUSCODE_GOOD;
}

static UA_StatusCode
writeArrayDimensionsAttribute(UA_Server *server,
                              UA_VariableNode *node, const UA_VariableTypeNode *type,
                              size_t arrayDimensionsSize, UA_UInt32 *arrayDimensions) {
    UA_assert(node != NULL);
    UA_assert(type != NULL);

    UA_StatusCode res = checkVariableTypeChange(server, &node->head);
    if(res != UA_STATUSCODE_GOOD)
        return res;

    /* Check that the array dimensions match with the valuerank */
    if(!compatibleValueRankArrayDimensions(server, node->valueRank,
                                           arrayDimensionsSize)) {
        UA_LOG_DEBUG(server->config.logging, UA_LOGCATEGORY_SERVER,
                     "Cannot write the ArrayDimensions. The ValueRank does not match.");
        return UA_STATUSCODE_BADTYPEMISMATCH;
    }

    /* Check if the array dimensions match with the wildcards in the
     * variabletype (dimension length 0) */
    if(type->arrayDimensions &&
       !compatibleArrayDimensions(type->arrayDimensionsSize, type->arrayDimensions,
                                  arrayDimensionsSize, arrayDimensions)) {
       UA_LOG_DEBUG(server->config.logging, UA_LOGCATEGORY_SERVER,
                    "Array dimensions in the variable type do not match");
       return UA_STATUSCODE_BADTYPEMISMATCH;
    }

    /* Check if the current value is compatible with the array dimensions */
    UA_DataValue value;
    UA_DataValue_init(&value);
    UA_StatusCode retval = readValueAttribute(server, node, &value);
    if(retval != UA_STATUSCODE_GOOD)
        return retval;
    if(value.hasValue) {
        if(checkValueShape(&value.value, UA_VALUERANK_ANY, arrayDimensionsSize,
                           arrayDimensions))
            retval = UA_STATUSCODE_BADTYPEMISMATCH;
        UA_DataValue_clear(&value);
        if(retval != UA_STATUSCODE_GOOD) {
            UA_LOG_DEBUG(server->config.logging, UA_LOGCATEGORY_SERVER,
                         "Array dimensions in the current value do not match");
            return retval;
        }
    }

    /* Ok, apply */
    UA_UInt32 *oldArrayDimensions = node->arrayDimensions;
    size_t oldArrayDimensionsSize = node->arrayDimensionsSize;
    retval = UA_Array_copy(arrayDimensions, arrayDimensionsSize,
                           (void**)&node->arrayDimensions,
                           &UA_TYPES[UA_TYPES_UINT32]);
    if(retval != UA_STATUSCODE_GOOD)
        return retval;
    UA_Array_delete(oldArrayDimensions, oldArrayDimensionsSize, &UA_TYPES[UA_TYPES_UINT32]);
    node->arrayDimensionsSize = arrayDimensionsSize;
    return UA_STATUSCODE_GOOD;
}

/* Stack layout: ... | node | type */
static UA_StatusCode
writeValueRank(UA_Server *server,
               UA_VariableNode *node, const UA_VariableTypeNode *type,
               UA_Int32 valueRank) {
    UA_assert(node != NULL);
    UA_assert(type != NULL);

    UA_Int32 constraintValueRank = type->valueRank;

    UA_StatusCode res = checkVariableTypeChange(server, &node->head);
    if(res != UA_STATUSCODE_GOOD)
        return res;

    /* Reject ValueRanks that are not defined by Part 3 (5.6.5): n > 0,
     * OneOrMoreDimensions (0), Scalar (-1), Any (-2), ScalarOrOneDimension
     * (-3). compatibleValueRankArrayDimensions checks this as well, but the
     * "no value" fast path below applies the ValueRank without calling it. */
    if(valueRank < UA_VALUERANK_SCALAR_OR_ONE_DIMENSION)
        return UA_STATUSCODE_BADTYPEMISMATCH;

    /* Check if the valuerank of the variabletype allows the change. */
    if(!compatibleValueRanks(valueRank, constraintValueRank))
        return UA_STATUSCODE_BADTYPEMISMATCH;

    /* Check if the new valuerank is compatible with the array dimensions. Use
     * the read service to handle data sources. */
    size_t arrayDims = node->arrayDimensionsSize;
    if(arrayDims == 0) {
        /* the value could be an array with no arrayDimensions defined.
           dimensions zero indicate a scalar for compatibleValueRankArrayDimensions. */
        UA_DataValue value;
        UA_DataValue_init(&value);
        UA_StatusCode retval = readValueAttribute(server, node, &value);
        if(retval != UA_STATUSCODE_GOOD)
            return retval;
        if(!value.hasValue || !value.value.type) {
            /* no value -> apply */
            node->valueRank = valueRank;
            return UA_STATUSCODE_GOOD;
        }
        if(!UA_Variant_isScalar(&value.value))
            arrayDims = 1;
        UA_DataValue_clear(&value);
    }
    if(!compatibleValueRankArrayDimensions(server, valueRank, arrayDims))
        return UA_STATUSCODE_BADTYPEMISMATCH;

    /* All good, apply the change */
    node->valueRank = valueRank;
    return UA_STATUSCODE_GOOD;
}

static UA_StatusCode
writeDataTypeAttribute(UA_Server *server,
                       UA_VariableNode *node, const UA_VariableTypeNode *type,
                       const UA_NodeId *dataType) {
    UA_assert(node != NULL);
    UA_assert(type != NULL);

    UA_StatusCode res = checkVariableTypeChange(server, &node->head);
    if(res != UA_STATUSCODE_GOOD)
        return res;

    /* Does the new type match the constraints of the variabletype? */
    if(!compatibleDataTypes(server, dataType, &type->dataType))
        return UA_STATUSCODE_BADTYPEMISMATCH;

    /* Check if the current value would match the new type */
    UA_DataValue value;
    UA_DataValue_init(&value);
    UA_StatusCode retval = readValueAttribute(server, node, &value);
    if(retval != UA_STATUSCODE_GOOD)
        return retval;
    if(value.hasValue) {
        UA_Argument def = variableValueDefinition(node, &value.value);
        def.dataType = *dataType;
        if(!typeCheckValue(server, &def, NULL, &value.value, NULL, NULL))
            retval = UA_STATUSCODE_BADTYPEMISMATCH;
        UA_DataValue_clear(&value);
        if(retval != UA_STATUSCODE_GOOD) {
            UA_LOG_DEBUG(server->config.logging, UA_LOGCATEGORY_SERVER,
                         "The current value does not match the new data type");
            return retval;
        }
    }

    /* Replace the datatype nodeid */
    UA_NodeId dtCopy = node->dataType;
    retval = UA_NodeId_copy(dataType, &node->dataType);
    if(retval != UA_STATUSCODE_GOOD) {
        node->dataType = dtCopy;
        return retval;
    }
    UA_NodeId_clear(&dtCopy);
    return UA_STATUSCODE_GOOD;
}

static UA_StatusCode
writeInternalValueAttribute(UA_DataValue *oldValue,
                            const UA_DataValue *value,
                            const UA_NumericRange *rangeptr) {
    /* Overwrite only a sub-range in the (multi-dimensional) array */
    if(rangeptr) {
        /* Value on both sides? */
        if(value->status != oldValue->status || !value->hasValue || !oldValue->hasValue)
            return UA_STATUSCODE_BADINDEXRANGEINVALID;

        /* Make scalar a one-entry array for range matching */
        UA_Variant editableValue;
        const UA_Variant *v = &value->value;
        if(UA_Variant_isScalar(&value->value)) {
            editableValue = value->value;
            editableValue.arrayLength = 1;
            v = &editableValue;
        }

        /* Check that the type is an exact match and not only "compatible" */
        if(!oldValue->value.type || !v->type ||
           !UA_NodeId_equal(&oldValue->value.type->typeId, &v->type->typeId))
            return UA_STATUSCODE_BADTYPEMISMATCH;

        /* Write the value */
        UA_StatusCode res =
            UA_Variant_setRangeCopy(&oldValue->value, v->data, v->arrayLength, *rangeptr);
        if(res != UA_STATUSCODE_GOOD)
            return res;

        /* Write the status and timestamps */
        oldValue->hasStatus = value->hasStatus;
        oldValue->status = value->status;
        oldValue->hasSourceTimestamp = value->hasSourceTimestamp;
        oldValue->sourceTimestamp = value->sourceTimestamp;
        oldValue->hasSourcePicoseconds = value->hasSourcePicoseconds;
        oldValue->sourcePicoseconds = value->sourcePicoseconds;
        return UA_STATUSCODE_GOOD;
    }

    return UA_replace(oldValue, value, &UA_TYPES[UA_TYPES_DATAVALUE]);
}

static UA_StatusCode
writeNodeValueAttribute(UA_Server *server,
                        UA_VariableNode *node, const UA_DataValue *value,
                        const UA_String *indexRange) {
    UA_Session *session = currentSession(server);
    UA_assert(node != NULL);
    UA_LOCK_ASSERT(&server->serviceMutex);

    /* Parse the range */
    UA_NumericRange range;
    range.dimensions = NULL;
    UA_NumericRange *rangeptr = NULL;
    UA_StatusCode retval = UA_STATUSCODE_GOOD;
    if(indexRange && indexRange->length > 0) {
        retval = UA_NumericRange_parse(&range, *indexRange);
        if(retval != UA_STATUSCODE_GOOD)
            return retval;
        rangeptr = &range;
    }

    /* Created a type-adjusted version */
    UA_DataValue adjustedValue = *value;

    /* Type checking. May change the type of adjustedValue */
    const char *reason;
    if(value->hasValue && value->value.type) {
        UA_Argument def = variableValueDefinition(node, &value->value);
        if(rangeptr) {
            /* The range write checks the slice against the stored value. */
            def.valueRank = UA_VALUERANK_ANY;
            def.arrayDimensionsSize = 0;
            def.arrayDimensions = NULL;
        }
        const UA_DataType *type = value->value.type;
        if(!UA_NodeId_equal(&type->typeId, &def.dataType))
            type = UA_Server_findDataType(server, &def.dataType);
        UA_Variant *v = &adjustedValue.value;
        if(!typeCheckValue(server, &def, type, v, v, &reason)) {
            if(session == &server->adminSession) {
                /* If the value is written via the local API, log a warning */
                UA_LOG_WARNING_SESSION(server->config.logging, session,
                               "Writing the value of Node %N failed with the "
                               "following reason: %s", node->head.nodeId, reason);
            } else {
                /* Don't spam the logs if writing from remote failed */
                UA_LOG_DEBUG_SESSION(server->config.logging, session,
                                     "Writing the value of Node %N failed with the "
                                     "following reason: %s", node->head.nodeId, reason);
            }
            if(rangeptr && rangeptr->dimensions != NULL)
                UA_free(rangeptr->dimensions);
            return UA_STATUSCODE_BADTYPEMISMATCH;
        }
    /* Reject writing a null/empty value for non-nullable data types.
     * OPC UA Part 6, Table 1 defines which built-in types are non-nullable
     * (Boolean, numeric, StatusCode, enumerations). Part 4, 7.11.5 states:
     * "the Severity shall be BAD if the value is NULL for a non-nullable
     * Datatype". Without this check the node is left in a state that returns
     * BadWaitingForInitialData on subsequent reads. */
    } else if(!isNullableDataType(server, &node->dataType) &&
              (!value->hasStatus || !UA_StatusCode_isBad(value->status))) {
        if(rangeptr && rangeptr->dimensions != NULL)
            UA_free(rangeptr->dimensions);
        return UA_STATUSCODE_BADTYPEMISMATCH;
    }

    /* If no source timestamp is defined create one here.
     * It should be created as close to the source as possible. */
    if(node->head.nodeClass == UA_NODECLASS_VARIABLE && !node->isDynamic) {
        adjustedValue.hasSourceTimestamp = false;
        adjustedValue.hasSourcePicoseconds = false;
    }

    /* Write into the different value source backends. */
    retval = UA_STATUSCODE_BADWRITENOTSUPPORTED; /* default */
    switch(node->valueSourceType) {
    case UA_VALUESOURCETYPE_EXTERNAL:
    case UA_VALUESOURCETYPE_INTERNAL: {
        UA_Boolean internal = (node->valueSourceType == UA_VALUESOURCETYPE_INTERNAL);
        UA_DataValue *oldValue = (internal) ?
            &node->valueSource.internal.value :
            UA_atomic_load(node->valueSource.external.value);
        const UA_ValueSourceNotifications *notifications = (internal) ?
            &node->valueSource.internal.notifications :
            &node->valueSource.external.notifications;
        retval = writeInternalValueAttribute(oldValue, &adjustedValue, rangeptr);
        if(retval == UA_STATUSCODE_GOOD && notifications->onWrite)
            UA_SESSION_CALLBACK(server,
                notifications->onWrite(server, &session->sessionId, session->context,
                                       &node->head.nodeId, node->head.context,
                                       rangeptr, &adjustedValue));
        break;
    }
    case UA_VALUESOURCETYPE_CALLBACK: {
        /* The value-pointer needs to be forwarded into the value-callback. The
         * pointer is used as the key to look up async operation entries. So we
         * make a temp copy and fill "adjustedvalue" into the value-memory. */
        UA_DataValue oldv = *value;
        UA_DataValue *editValue = (UA_DataValue*)(uintptr_t)value;
        *editValue = adjustedValue;
        if(node->valueSource.callback.write)
            UA_SESSION_CALLBACK(server,
                retval = node->valueSource.callback.
                    write(server, &session->sessionId, session->context,
                          &node->head.nodeId, node->head.context, rangeptr, value));
        *editValue = oldv; /* undo the above */
        break;
    }
    default:
        retval = UA_STATUSCODE_BADINTERNALERROR;
        break;
    }

    /* Write into the historical data backend. Not that the historical data
     * backend can be configured to "poll" data like a MonitoredItem also. */
#ifdef UA_ENABLE_HISTORIZING
    if(retval == UA_STATUSCODE_GOOD &&
       node->head.nodeClass == UA_NODECLASS_VARIABLE &&
       server->config.historyDatabase.setValue) {

        /* Some famous clients require the source timestamp to properly receive
         * historical data. If missing we insert the source timestamp here. */
        if(!adjustedValue.hasSourceTimestamp) {
            adjustedValue.hasSourceTimestamp = true;
            adjustedValue.sourceTimestamp = UA_DateTime_now();
        }

        /* Forward to the callback */
        UA_SESSION_CALLBACK(server,
            server->config.historyDatabase.
                setValue(server, server->config.historyDatabase.context,
                         &session->sessionId, session->context,
                         &node->head.nodeId, node->historizing, &adjustedValue));
    }
#endif

    /* Clean up */
    if(rangeptr && rangeptr->dimensions != NULL)
        UA_free(rangeptr->dimensions);
    return retval;
}

static UA_StatusCode
writeIsAbstract(UA_Node *node, UA_Boolean value) {
    switch(node->head.nodeClass) {
    case UA_NODECLASS_OBJECTTYPE:
        node->objectTypeNode.isAbstract = value;
        break;
    case UA_NODECLASS_REFERENCETYPE:
        node->referenceTypeNode.isAbstract = value;
        break;
    case UA_NODECLASS_VARIABLETYPE:
        node->variableTypeNode.isAbstract = value;
        break;
    case UA_NODECLASS_DATATYPE:
        node->dataTypeNode.isAbstract = value;
        break;
    default:
        /* The NodeClass does not have the attribute (as for Read) */
        return UA_STATUSCODE_BADATTRIBUTEIDINVALID;
    }
    return UA_STATUSCODE_GOOD;
}

/*****************/
/* Write Service */
/*****************/

#define CHECK_DATATYPE_SCALAR(EXP_DT)                                   \
    if(!wvalue->value.hasValue ||                                       \
       &UA_TYPES[UA_TYPES_##EXP_DT] != wvalue->value.value.type ||      \
       !UA_Variant_isScalar(&wvalue->value.value)) {                    \
        retval = UA_STATUSCODE_BADTYPEMISMATCH;                         \
        break;                                                          \
    }

#define CHECK_DATATYPE_ARRAY(EXP_DT)                                    \
    if(!wvalue->value.hasValue ||                                       \
       &UA_TYPES[UA_TYPES_##EXP_DT] != wvalue->value.value.type ||      \
       UA_Variant_isScalar(&wvalue->value.value)) {                     \
        retval = UA_STATUSCODE_BADTYPEMISMATCH;                         \
        break;                                                          \
    }

/* The NodeClass does not have the attribute (as for Read) */
#define CHECK_NODECLASS_WRITE(CLASS)                                    \
    if((node->head.nodeClass & (CLASS)) == 0) {                         \
        retval = UA_STATUSCODE_BADATTRIBUTEIDINVALID;                   \
        break;                                                          \
    }

/* The WriteMask defines whether an attribute is writable at all
 * (Bad_NotWritable), the UserWriteMask whether the current user may write it
 * (Bad_UserAccessDenied). The local admin session (UA_Server_write) is not
 * restricted by the WriteMask. */
#define CHECK_USERWRITEMASK(mask)                                       \
    if(!initializing && session != &server->adminSession &&             \
       !(node->head.writeMask & (mask))) {                              \
        retval = UA_STATUSCODE_BADNOTWRITABLE;                          \
        break;                                                          \
    }                                                                   \
    if(!(userWriteMask & (mask))) {                                     \
        retval = UA_STATUSCODE_BADUSERACCESSDENIED;                     \
        break;                                                          \
    }

/* WriteMask bit of the attributes that cannot be written in open62541 */
static UA_UInt32
unsupportedAttributeWriteMask(UA_UInt32 attributeId) {
    switch(attributeId) {
    case UA_ATTRIBUTEID_NODEID: return UA_WRITEMASK_NODEID;
    case UA_ATTRIBUTEID_NODECLASS: return UA_WRITEMASK_NODECLASS;
    case UA_ATTRIBUTEID_BROWSENAME: return UA_WRITEMASK_BROWSENAME;
    case UA_ATTRIBUTEID_USERWRITEMASK: return UA_WRITEMASK_USERWRITEMASK;
    case UA_ATTRIBUTEID_USERACCESSLEVEL: return UA_WRITEMASK_USERACCESSLEVEL;
    case UA_ATTRIBUTEID_USEREXECUTABLE: return UA_WRITEMASK_USEREXECUTABLE;
    default: return 0;
    }
}

#define GET_NODETYPE                                                           \
    retval = getNodeType(server, &node->head, ~(UA_UInt32)0,                    \
                         UA_REFERENCETYPESET_NONE, UA_BROWSEDIRECTION_INVALID, \
                         &type);                                               \
    if(retval != UA_STATUSCODE_GOOD)                                           \
        break;                                                                 \
    if(!type) {                                                                \
        retval = UA_STATUSCODE_BADTYPEMISMATCH;                                \
        break;                                                                 \
    }

/* Update a localized text. Don't touch the target if copying fails
 * (maybe due to BadOutOfMemory). */
static UA_StatusCode
updateLocalizedText(const UA_LocalizedText *source, UA_LocalizedText *target) {
    UA_LocalizedText tmp;
    UA_StatusCode retval = UA_LocalizedText_copy(source, &tmp);
    if(retval != UA_STATUSCODE_GOOD)
        return retval;
    UA_LocalizedText_clear(target);
    *target = tmp;
    return UA_STATUSCODE_GOOD;
}

/* Trigger sampling if a MonitoredItem surveils the attribute with no sampling
 * interval. This is reached after a successful attribute update from the
 * network Write service, the UA_Server_write APIs and internal writeAttribute
 * calls. Async writes enter here when Operation_Write is resumed. */
#ifdef UA_ENABLE_SUBSCRIPTIONS
static void
triggerImmediateDataChange(UA_Server *server,
                           UA_Node *node, const UA_WriteValue *wvalue) {
    if(server->state != UA_LIFECYCLESTATE_STARTED)
        return;

    /* Snapshot and retain the zero-interval prefix before application code.
     * Callbacks can remove any listener or change the node's listener list. */
    size_t count = 0;
    UA_MonitoredItem *mon;
    for(mon = node->head.monitoredItems;
        mon && mon->parameters.samplingInterval == 0.0; mon = mon->nodeListNext)
        count++;
    if(count == 0)
        return;
    UA_MonitoredItem *localItems[16];
    UA_MonitoredItem **items = localItems;
    if(count > 16) {
        items = (UA_MonitoredItem**)UA_malloc(count * sizeof(*items));
        if(!items) {
            UA_LOG_WARNING(server->config.logging, UA_LOGCATEGORY_SERVER,
                           "Could not snapshot immediate sampling listeners");
            return;
        }
    }
    mon = node->head.monitoredItems;
    for(size_t i = 0; i < count; i++, mon = mon->nodeListNext) {
        items[i] = mon;
        mon->outstandingAsyncReads++;
    }

    /* Keep one read per listener, with its own range and timestamps. */
    for(size_t i = 0; i < count; i++) {
        mon = items[i];
        if(server->state != UA_LIFECYCLESTATE_STARTED ||
           UA_MonitoredItem_isDeleting(mon) || mon->parameters.samplingInterval != 0.0)
            continue;
        switch(mon->samplingType) {
        case UA_MONITOREDITEMSAMPLINGTYPE_EVENT:
            /* EVENT also covers OPC UA Event MonitoredItems. Those monitor
             * EventNotifier and are dispatched by the event subsystem. Here
             * we only sample zero-interval DataChange MonitoredItems. */
            if(mon->itemToMonitor.attributeId == UA_ATTRIBUTEID_EVENTNOTIFIER)
                continue;
            break;
        case UA_MONITOREDITEMSAMPLINGTYPE_DELETED:
        case UA_MONITOREDITEMSAMPLINGTYPE_NONE:
        case UA_MONITOREDITEMSAMPLINGTYPE_CYCLIC:
        case UA_MONITOREDITEMSAMPLINGTYPE_PUBLISH:
            continue;
        }
        if(mon->itemToMonitor.attributeId != wvalue->attributeId)
            continue;
        UA_MonitoredItem_sampleWithNode(server, mon, node);
    }
    for(size_t i = 0; i < count; i++)
        UA_MonitoredItem_release(server, items[i]);
    if(items != localItems)
        UA_free(items);
}
#endif

/* This function implements the main part of the write service. Note that
 * &wvalue->value is used as the key to find async operation entries when they
 * are registered. So that pointer needs to be stable. */
static UA_StatusCode
copyAttributeIntoNode(UA_Server *server, UA_Node *node, const UA_WriteValue *wvalue,
                      UA_Boolean initializing) {
    UA_Session *session = currentSession(server);
    const void *value = wvalue->value.value.data;
    UA_UInt32 userWriteMask = initializing ? UA_UINT32_MAX :
        getUserWriteMask(server, &node->head);
    UA_StatusCode retval = UA_STATUSCODE_GOOD;

    UA_LOG_TRACE_SESSION(server->config.logging, session,
                         "Write attribute %" PRIi32 " of Node %N",
                         wvalue->attributeId, node->head.nodeId);

    const UA_Node *type;

    switch(wvalue->attributeId) {
    case UA_ATTRIBUTEID_NODEID:
    case UA_ATTRIBUTEID_NODECLASS:
    case UA_ATTRIBUTEID_USERWRITEMASK:
    case UA_ATTRIBUTEID_USERACCESSLEVEL:
    case UA_ATTRIBUTEID_USEREXECUTABLE:
    case UA_ATTRIBUTEID_BROWSENAME: /* BrowseName is tracked in a binary tree
                                       for fast lookup */
        /* Bad_NotWritable if the WriteMask does not allow writing. Otherwise
         * the attribute is writable in principle, but not supported. */
        retval = (session != &server->adminSession &&
                  !(node->head.writeMask & unsupportedAttributeWriteMask(wvalue->attributeId))) ?
            UA_STATUSCODE_BADNOTWRITABLE : UA_STATUSCODE_BADWRITENOTSUPPORTED;
        break;
    case UA_ATTRIBUTEID_DISPLAYNAME:
        CHECK_USERWRITEMASK(UA_WRITEMASK_DISPLAYNAME);
        CHECK_DATATYPE_SCALAR(LOCALIZEDTEXT);
        retval = UA_Node_insertOrUpdateDisplayName(node,
                                                   (const UA_LocalizedText *)value);
        break;
    case UA_ATTRIBUTEID_DESCRIPTION:
        CHECK_USERWRITEMASK(UA_WRITEMASK_DESCRIPTION);
        CHECK_DATATYPE_SCALAR(LOCALIZEDTEXT);
        retval = UA_Node_insertOrUpdateDescription(node,
                                                   (const UA_LocalizedText *)value);
        break;
    case UA_ATTRIBUTEID_WRITEMASK:
        CHECK_USERWRITEMASK(UA_WRITEMASK_WRITEMASK);
        CHECK_DATATYPE_SCALAR(UINT32);
        node->head.writeMask = *(const UA_UInt32*)value;
        break;
    case UA_ATTRIBUTEID_ISABSTRACT:
        CHECK_USERWRITEMASK(UA_WRITEMASK_ISABSTRACT);
        CHECK_DATATYPE_SCALAR(BOOLEAN);
        retval = writeIsAbstract(node, *(const UA_Boolean*)value);
        break;
    case UA_ATTRIBUTEID_SYMMETRIC:
        CHECK_NODECLASS_WRITE(UA_NODECLASS_REFERENCETYPE);
        CHECK_USERWRITEMASK(UA_WRITEMASK_SYMMETRIC);
        CHECK_DATATYPE_SCALAR(BOOLEAN);
        node->referenceTypeNode.symmetric = *(const UA_Boolean*)value;
        break;
    case UA_ATTRIBUTEID_INVERSENAME:
        CHECK_NODECLASS_WRITE(UA_NODECLASS_REFERENCETYPE);
        CHECK_USERWRITEMASK(UA_WRITEMASK_INVERSENAME);
        CHECK_DATATYPE_SCALAR(LOCALIZEDTEXT);
        retval = updateLocalizedText((const UA_LocalizedText *)value,
                                     &node->referenceTypeNode.inverseName);
        break;
    case UA_ATTRIBUTEID_CONTAINSNOLOOPS:
        CHECK_NODECLASS_WRITE(UA_NODECLASS_VIEW);
        CHECK_USERWRITEMASK(UA_WRITEMASK_CONTAINSNOLOOPS);
        CHECK_DATATYPE_SCALAR(BOOLEAN);
        node->viewNode.containsNoLoops = *(const UA_Boolean*)value;
        break;
    case UA_ATTRIBUTEID_EVENTNOTIFIER:
        CHECK_NODECLASS_WRITE(UA_NODECLASS_VIEW | UA_NODECLASS_OBJECT);
        CHECK_USERWRITEMASK(UA_WRITEMASK_EVENTNOTIFIER);
        CHECK_DATATYPE_SCALAR(BYTE);
        if(node->head.nodeClass == UA_NODECLASS_VIEW) {
            node->viewNode.eventNotifier = *(const UA_Byte*)value;
        } else {
            node->objectNode.eventNotifier = *(const UA_Byte*)value;
        }
        break;
    case UA_ATTRIBUTEID_VALUE:
        CHECK_NODECLASS_WRITE(UA_NODECLASS_VARIABLE | UA_NODECLASS_VARIABLETYPE);
        UA_Boolean semanticChange = false;
        if(node->head.nodeClass == UA_NODECLASS_VARIABLE) {
            /* The access to a value variable is granted via the UserAccessLevel
             * attribute (masked with the AccessLevel attribute). Bad_NotWritable
             * if the AccessLevel itself does not allow writing. */
            UA_Byte accessLevel = initializing ? 0xff : getAccessLevel(server, &node->variableNode);
            if(!(accessLevel & (UA_ACCESSLEVELMASK_WRITE))) {
                retval = UA_STATUSCODE_BADNOTWRITABLE;
                break;
            }
            UA_Byte userAccessLevel = initializing ? 0xff :
                getUserAccessLevel(server, &node->variableNode);
            if(!(userAccessLevel & (UA_ACCESSLEVELMASK_WRITE))) {
                retval = UA_STATUSCODE_BADUSERACCESSDENIED;
                break;
            }

            /* Fast SemanticChange detection. For ordinary Value writes this
             * adds only an inline AccessLevel bit test. The more expensive
             * equality and HasProperty-owner checks are reached only for
             * explicitly marked Properties. */
            semanticChange =
                wvalue->value.hasValue &&
                (node->variableNode.accessLevel &
                 UA_ACCESSLEVELMASK_SEMANTICCHANGE) != 0;
            if(semanticChange && wvalue->indexRange.length == 0) {
                const UA_DataValue *oldValue = NULL;
                if(node->variableNode.valueSourceType ==
                   UA_VALUESOURCETYPE_INTERNAL)
                    oldValue = &node->variableNode.valueSource.internal.value;
                else if(node->variableNode.valueSourceType ==
                        UA_VALUESOURCETYPE_EXTERNAL)
                    oldValue = UA_atomic_load(
                        node->variableNode.valueSource.external.value);
                if(oldValue && oldValue->hasValue &&
                   UA_Variant_equal(&oldValue->value, &wvalue->value.value))
                    semanticChange = false;
            }
            /* Writing a StatusCode different to "Good" requires the
             * StatusWrite bit (see OPC specification 10000-3: AccessLevelType;
             * https://reference.opcfoundation.org/specs/OPC-10000-3/v1.05.06/8.57)
             */
            if(   (wvalue->value.hasStatus)
               && (wvalue->value.status != UA_STATUSCODE_GOOD)) {
                if(!(accessLevel & UA_ACCESSLEVELMASK_STATUSWRITE)) {
                    retval = UA_STATUSCODE_BADWRITENOTSUPPORTED;
                    break;
                }
                if(!(userAccessLevel & UA_ACCESSLEVELMASK_STATUSWRITE)) {
                    retval = UA_STATUSCODE_BADUSERACCESSDENIED;
                    break;
                }
            }
            /* Writing a SourceTimestamp different to NULL requires the
             * TimestampWrite bit (see OPC specification 10000-3:
             * AccessLevelType;
             * https://reference.opcfoundation.org/specs/OPC-10000-3/v1.05.06/8.57)
             */
            if(   (wvalue->value.hasSourceTimestamp)
               && (wvalue->value.sourceTimestamp != (UA_DateTime)(0))) {
                if(!(accessLevel & UA_ACCESSLEVELMASK_TIMESTAMPWRITE)) {
                    retval = UA_STATUSCODE_BADWRITENOTSUPPORTED;
                    break;
                }
                if(!(userAccessLevel & UA_ACCESSLEVELMASK_TIMESTAMPWRITE)) {
                    retval = UA_STATUSCODE_BADUSERACCESSDENIED;
                    break;
                }
            }
        } else { /* UA_NODECLASS_VARIABLETYPE */
            CHECK_USERWRITEMASK(UA_WRITEMASK_VALUEFORVARIABLETYPE);
        }
        retval = writeNodeValueAttribute(server, &node->variableNode,
                                         &wvalue->value, &wvalue->indexRange);
        if(retval == UA_STATUSCODE_GOOD && semanticChange)
            recordSemanticPropertyChange(server, &node->head);
        break;
    case UA_ATTRIBUTEID_DATATYPE:
        CHECK_NODECLASS_WRITE(UA_NODECLASS_VARIABLE | UA_NODECLASS_VARIABLETYPE);
        CHECK_USERWRITEMASK(UA_WRITEMASK_DATATYPE);
        CHECK_DATATYPE_SCALAR(NODEID);
        GET_NODETYPE;
        retval = writeDataTypeAttribute(server, &node->variableNode,
                                        &type->variableTypeNode, (const UA_NodeId*)value);
        UA_NODESTORE_RELEASE(server, type);
        break;
    case UA_ATTRIBUTEID_VALUERANK:
        CHECK_NODECLASS_WRITE(UA_NODECLASS_VARIABLE | UA_NODECLASS_VARIABLETYPE);
        CHECK_USERWRITEMASK(UA_WRITEMASK_VALUERANK);
        CHECK_DATATYPE_SCALAR(INT32);
        GET_NODETYPE;
        retval = writeValueRank(server, &node->variableNode,
                                &type->variableTypeNode, *(const UA_Int32*)value);
        UA_NODESTORE_RELEASE(server, type);
        break;
    case UA_ATTRIBUTEID_ARRAYDIMENSIONS:
        CHECK_NODECLASS_WRITE(UA_NODECLASS_VARIABLE | UA_NODECLASS_VARIABLETYPE);
        CHECK_USERWRITEMASK(UA_WRITEMASK_ARRAYDIMENSIONS);
        CHECK_DATATYPE_ARRAY(UINT32);
        GET_NODETYPE;
        retval = writeArrayDimensionsAttribute(server, &node->variableNode,
                                               &type->variableTypeNode,
                                               wvalue->value.value.arrayLength,
                                               (UA_UInt32 *)wvalue->value.value.data);
        UA_NODESTORE_RELEASE(server, type);
        break;
    case UA_ATTRIBUTEID_ACCESSLEVEL:
        CHECK_NODECLASS_WRITE(UA_NODECLASS_VARIABLE);
        CHECK_USERWRITEMASK(UA_WRITEMASK_ACCESSLEVEL);
        CHECK_DATATYPE_SCALAR(BYTE);
        node->variableNode.accessLevel = *(const UA_Byte*)value;
        break;
    case UA_ATTRIBUTEID_ACCESSLEVELEX:
        CHECK_NODECLASS_WRITE(UA_NODECLASS_VARIABLE);
        CHECK_USERWRITEMASK(UA_WRITEMASK_ACCESSLEVELEX);
        CHECK_DATATYPE_SCALAR(UINT32);
        node->variableNode.accessLevel = (UA_Byte)(*(const UA_UInt32*)value & 0xFF);
        node->variableNode.accessLevelExFlags = *(const UA_UInt32*)value & 0xFFFFFF00u;
        break;
    case UA_ATTRIBUTEID_MINIMUMSAMPLINGINTERVAL:
        CHECK_NODECLASS_WRITE(UA_NODECLASS_VARIABLE);
        CHECK_USERWRITEMASK(UA_WRITEMASK_MINIMUMSAMPLINGINTERVAL);
        CHECK_DATATYPE_SCALAR(DOUBLE);
        node->variableNode.minimumSamplingInterval = *(const UA_Double*)value;
        break;
    case UA_ATTRIBUTEID_HISTORIZING:
        CHECK_NODECLASS_WRITE(UA_NODECLASS_VARIABLE);
        CHECK_USERWRITEMASK(UA_WRITEMASK_HISTORIZING);
        CHECK_DATATYPE_SCALAR(BOOLEAN);
        node->variableNode.historizing = *(const UA_Boolean*)value;
        break;
    case UA_ATTRIBUTEID_EXECUTABLE:
        CHECK_NODECLASS_WRITE(UA_NODECLASS_METHOD);
        CHECK_USERWRITEMASK(UA_WRITEMASK_EXECUTABLE);
        CHECK_DATATYPE_SCALAR(BOOLEAN);
        node->methodNode.executable = *(const UA_Boolean*)value;
        break;
    case UA_ATTRIBUTEID_ROLEPERMISSIONS:
        /* Writing RolePermissions via the attribute service is not yet
         * supported. Use the RBAC C API to configure role permissions. */
        retval = UA_STATUSCODE_BADNOTWRITABLE;
        break;
    case UA_ATTRIBUTEID_USERROLEPERMISSIONS:
        /* UserRolePermissions is read-only, cannot be written */
        retval = UA_STATUSCODE_BADNOTWRITABLE;
        break;
    default:
        retval = UA_STATUSCODE_BADATTRIBUTEIDINVALID;
        break;
    }

    /* Check if writing succeeded */
    if(retval != UA_STATUSCODE_GOOD) {
        UA_LOG_INFO_SESSION(server->config.logging, session,
                            "WriteRequest returned status code %s",
                            UA_StatusCode_name(retval));
        return retval;
    }

    /* Trigger MonitoredItems with no SamplingInterval */
#ifdef UA_ENABLE_SUBSCRIPTIONS
    triggerImmediateDataChange(server, node, wvalue);
#endif

    return UA_STATUSCODE_GOOD;
}

static UA_Boolean
Operation_WriteWithNode(UA_Server *server, UA_Node *node,
                        const UA_WriteValue *wv, UA_StatusCode *result, UA_WriteOrigin origin) {
    UA_LOCK_ASSERT(&server->serviceMutex);
    UA_assert(node != NULL);
    UA_assert(UA_NodeId_equal(&node->head.nodeId, &wv->nodeId));
    beginModelChange(server);

    /* DataType is an inline attribute. Remember its previous value so a
     * same-value write does not produce a spurious DataTypeChanged event. */
    UA_Boolean dataTypeChanged = false;
    if(wv->attributeId == UA_ATTRIBUTEID_DATATYPE &&
       (node->head.nodeClass == UA_NODECLASS_VARIABLE ||
        node->head.nodeClass == UA_NODECLASS_VARIABLETYPE)) {
        const UA_NodeId *oldDataType =
            (node->head.nodeClass == UA_NODECLASS_VARIABLE) ?
            &node->variableNode.dataType : &node->variableTypeNode.dataType;
        if(wv->value.value.data &&
           UA_NodeId_equal(oldDataType,
                           (const UA_NodeId*)wv->value.value.data))
            dataTypeChanged = false;
        else
            dataTypeChanged = true;
    }

    /* Get the old value for the audit event */
#ifdef UA_ENABLE_AUDITING
    UA_DataValue oldValue;
    UA_DataValue_init(&oldValue);
    if(!server->preventAuditEventRecursion && server->config.auditingEnabled &&
       server->config.auditWriteUpdateEnabled) {
        server->preventAuditEventRecursion = true;
        UA_ReadValueId rvi;
        UA_ReadValueId_init(&rvi);
        rvi.nodeId = wv->nodeId;
        rvi.attributeId = wv->attributeId;
        rvi.indexRange = wv->indexRange;
        readNoAsyncWithNode(server, node, UA_TIMESTAMPSTORETURN_NEITHER, &rvi, &oldValue);
        server->preventAuditEventRecursion = false;
    }
#endif

    UA_Boolean initializing = origin == UA_WRITE_SERVER_PROPERTY ||
        (origin == UA_WRITE_ADDNODE && !node->head.constructed);
    *result = copyAttributeIntoNode(server, node, wv, initializing);
    UA_Boolean done = (*result != UA_STATUSCODE_GOODCOMPLETESASYNCHRONOUSLY);

    /* Only DataType changes are structural model changes. ValueRank and
     * ArrayDimensions changes do not use a ModelChange verb. SemanticChange
     * events are triggered separately by Value changes of Properties whose
     * AccessLevel has the SemanticChange bit set. */
    if(*result == UA_STATUSCODE_GOOD && dataTypeChanged) {
        recordModelChangeEvent(server, &wv->nodeId,
                          UA_MODELCHANGESTRUCTUREVERBMASK_DATATYPECHANGED);
    }

    /* Generate audit event for writing variables.
     * TODO: Audit events for async writes. */
#ifdef UA_ENABLE_AUDITING
    if(done && server->config.auditingEnabled && server->config.auditWriteUpdateEnabled) {
        UA_Session *session = currentSession(server);
        auditWriteUpdateEvent(server, session->channel, session,
                              (*result == UA_STATUSCODE_GOOD),
                              &wv->nodeId, wv->attributeId, wv->indexRange,
                              &wv->value.value, &oldValue.value);
    }
    UA_DataValue_clear(&oldValue);
#endif

    endModelChange(server);
    return done;
}

UA_Boolean
Operation_Write(UA_Server *server, const UA_WriteValue *wv, UA_StatusCode *result,
                UA_WriteOrigin origin) {
    if(currentSession(server) == &server->nullSession) {
        *result = UA_STATUSCODE_BADUSERACCESSDENIED;
        return true;
    }

    /* Validation uses attributes beyond the one being written. Changes to the
     * variable definition also check the type, its subtypes and its instances. */
    UA_ReferenceTypeSet refs = UA_REFERENCETYPESET_NONE;
    UA_BrowseDirection direction = UA_BROWSEDIRECTION_INVALID;
    if(wv->attributeId == UA_ATTRIBUTEID_DATATYPE ||
       wv->attributeId == UA_ATTRIBUTEID_VALUERANK ||
       wv->attributeId == UA_ATTRIBUTEID_ARRAYDIMENSIONS) {
        refs = UA_ReferenceTypeSet_union(UA_REFTYPESET(UA_REFERENCETYPEINDEX_HASTYPEDEFINITION),
                                         UA_REFTYPESET(UA_REFERENCETYPEINDEX_HASSUBTYPE));
        direction = UA_BROWSEDIRECTION_BOTH;
    }
#ifdef UA_ENABLE_SUBSCRIPTIONS_EVENTS
    /* Semantic changes on a Property follow its inverse HasProperty references,
     * including subtypes, to the owner. */
    if(wv->attributeId == UA_ATTRIBUTEID_VALUE) {
        refs = UA_REFERENCETYPESET_ALL;
        direction = UA_BROWSEDIRECTION_INVERSE;
    }
#endif
    UA_Node *node = UA_NODESTORE_GET_EDIT_SELECTIVE(server, &wv->nodeId, ~(UA_UInt32)0,
                                                    refs, direction);
    if(!node) {
        *result = UA_STATUSCODE_BADNODEIDUNKNOWN;
        return true;
    }

    /* Don't reveal that the node exists */
    if(!isNodeVisible(server, &node->head)) {
        UA_NODESTORE_RELEASE(server, node);
        *result = UA_STATUSCODE_BADNODEIDUNKNOWN;
        return true;
    }

    UA_Boolean done = Operation_WriteWithNode(server, node, wv, result, origin);
    UA_NODESTORE_RELEASE(server, node);
    return done;
}

UA_StatusCode
UA_Server_write(UA_Server *server, const UA_WriteValue *value) {
    lockServer(server);
    UA_StatusCode res = writeNoAsync(server, value, UA_WRITE_SERVICE);
    unlockServer(server);
    return res;
}

static UA_StatusCode
__Server_write(UA_Server *server, const UA_NodeId *nodeId, UA_AttributeId attributeId,
               const UA_DataType *attr_type, const void *attr) {
    lockServer(server);
    UA_StatusCode res = writeAttribute(server, nodeId, attributeId, attr, attr_type, UA_WRITE_SERVICE);
    unlockServer(server);
    return res;
}

UA_StatusCode
UA_Server_writeBrowseName(UA_Server *server, const UA_NodeId nodeId,
                          const UA_QualifiedName browseName) {
    return __Server_write(server, &nodeId, UA_ATTRIBUTEID_BROWSENAME,
                          &UA_TYPES[UA_TYPES_QUALIFIEDNAME], &browseName);
}

UA_StatusCode
UA_Server_writeDisplayName(UA_Server *server, const UA_NodeId nodeId,
                           const UA_LocalizedText displayName) {
    return __Server_write(server, &nodeId, UA_ATTRIBUTEID_DISPLAYNAME,
                          &UA_TYPES[UA_TYPES_LOCALIZEDTEXT], &displayName);
}

UA_StatusCode
UA_Server_writeDescription(UA_Server *server, const UA_NodeId nodeId,
                           const UA_LocalizedText description) {
    return __Server_write(server, &nodeId, UA_ATTRIBUTEID_DESCRIPTION,
                          &UA_TYPES[UA_TYPES_LOCALIZEDTEXT], &description);
}

UA_StatusCode
UA_Server_writeWriteMask(UA_Server *server, const UA_NodeId nodeId,
                         const UA_UInt32 writeMask) {
    return __Server_write(server, &nodeId, UA_ATTRIBUTEID_WRITEMASK,
                          &UA_TYPES[UA_TYPES_UINT32], &writeMask);
}

UA_StatusCode
UA_Server_writeIsAbstract(UA_Server *server, const UA_NodeId nodeId,
                          const UA_Boolean isAbstract) {
    return __Server_write(server, &nodeId, UA_ATTRIBUTEID_ISABSTRACT,
                          &UA_TYPES[UA_TYPES_BOOLEAN], &isAbstract);
}

UA_StatusCode
UA_Server_writeInverseName(UA_Server *server, const UA_NodeId nodeId,
                           const UA_LocalizedText inverseName) {
    return __Server_write(server, &nodeId, UA_ATTRIBUTEID_INVERSENAME,
                          &UA_TYPES[UA_TYPES_LOCALIZEDTEXT], &inverseName);
}

UA_StatusCode
UA_Server_writeEventNotifier(UA_Server *server, const UA_NodeId nodeId,
                             const UA_Byte eventNotifier) {
    return __Server_write(server, &nodeId, UA_ATTRIBUTEID_EVENTNOTIFIER,
                          &UA_TYPES[UA_TYPES_BYTE], &eventNotifier);
}

UA_StatusCode
UA_Server_writeValue(UA_Server *server, const UA_NodeId nodeId,
                     const UA_Variant value) {
    return __Server_write(server, &nodeId, UA_ATTRIBUTEID_VALUE,
                          &UA_TYPES[UA_TYPES_VARIANT], &value);
}

UA_StatusCode
UA_Server_writeDataValue(UA_Server *server, const UA_NodeId nodeId,
                     const UA_DataValue value) {
    return __Server_write(server, &nodeId, UA_ATTRIBUTEID_VALUE,
                          &UA_TYPES[UA_TYPES_DATAVALUE], &value);
}

UA_StatusCode
UA_Server_writeDataType(UA_Server *server, const UA_NodeId nodeId,
                        const UA_NodeId dataType) {
    return __Server_write(server, &nodeId, UA_ATTRIBUTEID_DATATYPE,
                          &UA_TYPES[UA_TYPES_NODEID], &dataType);
}

UA_StatusCode
UA_Server_writeValueRank(UA_Server *server, const UA_NodeId nodeId,
                         const UA_Int32 valueRank) {
    return __Server_write(server, &nodeId, UA_ATTRIBUTEID_VALUERANK,
                          &UA_TYPES[UA_TYPES_INT32], &valueRank);
}

UA_StatusCode
UA_Server_writeArrayDimensions(UA_Server *server, const UA_NodeId nodeId,
                               const UA_Variant arrayDimensions) {
    return __Server_write(server, &nodeId, UA_ATTRIBUTEID_ARRAYDIMENSIONS,
                          &UA_TYPES[UA_TYPES_VARIANT], &arrayDimensions);
}

UA_StatusCode
UA_Server_writeAccessLevel(UA_Server *server, const UA_NodeId nodeId,
                           const UA_Byte accessLevel) {
    return __Server_write(server, &nodeId, UA_ATTRIBUTEID_ACCESSLEVEL,
                          &UA_TYPES[UA_TYPES_BYTE], &accessLevel);
}

UA_StatusCode
UA_Server_writeAccessLevelEx(UA_Server *server, const UA_NodeId nodeId,
                             const UA_UInt32 accessLevelEx) {
    return __Server_write(server, &nodeId, UA_ATTRIBUTEID_ACCESSLEVELEX,
                          &UA_TYPES[UA_TYPES_UINT32], &accessLevelEx);
}

UA_StatusCode
UA_Server_writeMinimumSamplingInterval(UA_Server *server, const UA_NodeId nodeId,
                                       const UA_Double miniumSamplingInterval) {
    return __Server_write(server, &nodeId, UA_ATTRIBUTEID_MINIMUMSAMPLINGINTERVAL,
                          &UA_TYPES[UA_TYPES_DOUBLE], &miniumSamplingInterval);
}

UA_StatusCode
UA_Server_writeHistorizing(UA_Server *server, const UA_NodeId nodeId,
                          const UA_Boolean historizing) {
    return __Server_write(server, &nodeId, UA_ATTRIBUTEID_HISTORIZING,
                          &UA_TYPES[UA_TYPES_BOOLEAN], &historizing);
}

UA_StatusCode
UA_Server_writeExecutable(UA_Server *server, const UA_NodeId nodeId,
                          const UA_Boolean executable) {
    return __Server_write(server, &nodeId, UA_ATTRIBUTEID_EXECUTABLE,
                          &UA_TYPES[UA_TYPES_BOOLEAN], &executable);
}

UA_StatusCode
UA_Server_writeRolePermissions(UA_Server *server, const UA_NodeId nodeId,
                               const UA_Variant rolePermissions) {
    return __Server_write(server, &nodeId, UA_ATTRIBUTEID_ROLEPERMISSIONS,
                          &UA_TYPES[UA_TYPES_VARIANT], &rolePermissions);
}

UA_StatusCode
UA_Server_writeAccessRestrictions(UA_Server *server, const UA_NodeId nodeId,
                                  const UA_AccessRestrictionType accessRestrictions) {
    return __Server_write(server, &nodeId, UA_ATTRIBUTEID_ACCESSRESTRICTIONS,
                          &UA_TYPES[UA_TYPES_ACCESSRESTRICTIONTYPE],
                          &accessRestrictions);
}

#ifdef UA_ENABLE_HISTORIZING
/* Returns false for missing nodes. They are left to the history backend. */
static UA_Boolean
isNodeIdHidden(UA_Server *server, const UA_NodeId *id) {
    const UA_Node *node =
        UA_NODESTORE_GET_SELECTIVE(server, id, UA_NODEATTRIBUTESMASK_NONE,
                                   UA_REFERENCETYPESET_NONE,
                                   UA_BROWSEDIRECTION_INVALID);
    if(!node)
        return false;
    UA_Boolean hidden = !isNodeVisible(server, &node->head);
    UA_NODESTORE_RELEASE(server, node);
    return hidden;
}

/* The history backend decides about the StatusCode of missing nodes. So replace
 * hidden nodes with the null NodeId, which never exists. The members of the
 * returned array are not copied. *out is NULL if no node is hidden. */
static UA_StatusCode
maskHiddenHistoryNodes(UA_Server *server, const UA_HistoryReadRequest *request,
                       UA_HistoryReadValueId **out) {
    *out = NULL;
    for(size_t i = 0; i < request->nodesToReadSize; i++) {
        if(!isNodeIdHidden(server, &request->nodesToRead[i].nodeId))
            continue;
        /* Copy the array when the first hidden node is found. The request itself
         * must not be modified. */
        if(!*out) {
            size_t size = request->nodesToReadSize * sizeof(UA_HistoryReadValueId);
            *out = (UA_HistoryReadValueId*)UA_malloc(size);
            if(!*out)
                return UA_STATUSCODE_BADOUTOFMEMORY;
            memcpy(*out, request->nodesToRead, size);
        }
        UA_NodeId_init(&(*out)[i].nodeId);
    }
    return UA_STATUSCODE_GOOD;
}

UA_Boolean
Service_HistoryRead(UA_Server *server,
                    const void *request_, void *response_) {
    const UA_HistoryReadRequest *request = (const UA_HistoryReadRequest*)request_;
    UA_HistoryReadResponse *response = (UA_HistoryReadResponse*)response_;
    UA_Session *session = getServiceSession(server, &response->responseHeader.serviceResult);
    if(!session)
        return true;
    if(server->config.historyDatabase.context == NULL) {
        response->responseHeader.serviceResult = UA_STATUSCODE_BADNOTSUPPORTED;
        return true;
    }

    if(request->historyReadDetails.encoding != UA_EXTENSIONOBJECT_DECODED) {
        response->responseHeader.serviceResult = UA_STATUSCODE_BADNOTSUPPORTED;
        return true;
    }

    enum HistoryReadKind {
        HISTORYREAD_RAW,
        HISTORYREAD_MODIFIED,
        HISTORYREAD_EVENT,
        HISTORYREAD_PROCESSED,
        HISTORYREAD_ATTIME
    } readKind;
    const UA_DataType *historyDataType = &UA_TYPES[UA_TYPES_HISTORYDATA];
    if(request->historyReadDetails.content.decoded.type ==
       &UA_TYPES[UA_TYPES_READRAWMODIFIEDDETAILS]) {
        UA_ReadRawModifiedDetails *details = (UA_ReadRawModifiedDetails*)
            request->historyReadDetails.content.decoded.data;
        if(!details->isReadModified) {
            readKind = HISTORYREAD_RAW;
        } else {
            historyDataType = &UA_TYPES[UA_TYPES_HISTORYMODIFIEDDATA];
            readKind = HISTORYREAD_MODIFIED;
        }
    } else if(request->historyReadDetails.content.decoded.type ==
              &UA_TYPES[UA_TYPES_READEVENTDETAILS]) {
        historyDataType = &UA_TYPES[UA_TYPES_HISTORYEVENT];
        readKind = HISTORYREAD_EVENT;
    } else if(request->historyReadDetails.content.decoded.type ==
              &UA_TYPES[UA_TYPES_READPROCESSEDDETAILS]) {
        readKind = HISTORYREAD_PROCESSED;
    } else if(request->historyReadDetails.content.decoded.type ==
              &UA_TYPES[UA_TYPES_READATTIMEDETAILS]) {
        readKind = HISTORYREAD_ATTIME;
    } else {
        /* TODO handle more request->historyReadDetails.content.decoded.type types */
        response->responseHeader.serviceResult = UA_STATUSCODE_BADHISTORYOPERATIONUNSUPPORTED;
        return true;
    }

    /* Check if the configured History-Backend supports the requested history type */
    if((readKind == HISTORYREAD_RAW && !server->config.historyDatabase.readRaw) ||
       (readKind == HISTORYREAD_MODIFIED && !server->config.historyDatabase.readModified) ||
       (readKind == HISTORYREAD_EVENT && !server->config.historyDatabase.readEvent) ||
       (readKind == HISTORYREAD_PROCESSED && !server->config.historyDatabase.readProcessed) ||
       (readKind == HISTORYREAD_ATTIME && !server->config.historyDatabase.readAtTime)) {
        UA_LOG_INFO_SESSION(server->config.logging, session,
                            "The configured HistoryBackend does not support the selected history-type");
        response->responseHeader.serviceResult = UA_STATUSCODE_BADNOTSUPPORTED;
        return true;
    }

    /* Something to do? */
    if(request->nodesToReadSize == 0) {
        response->responseHeader.serviceResult = UA_STATUSCODE_BADNOTHINGTODO;
        return true;
    }

    /* Check if there are too many operations */
    if(server->config.maxNodesPerRead != 0 &&
       request->nodesToReadSize > server->config.maxNodesPerRead) {
        response->responseHeader.serviceResult = UA_STATUSCODE_BADTOOMANYOPERATIONS;
        return true;
    }

    /* Allocate a temporary array to forward the result pointers to the
     * backend */
    void **historyData = (void **)
        UA_calloc(request->nodesToReadSize, sizeof(void*));
    if(!historyData) {
        response->responseHeader.serviceResult = UA_STATUSCODE_BADOUTOFMEMORY;
        return true;
    }

    /* Allocate the results array */
    response->results = (UA_HistoryReadResult*)
        UA_Array_new(request->nodesToReadSize, &UA_TYPES[UA_TYPES_HISTORYREADRESULT]);
    if(!response->results) {
        UA_free(historyData);
        response->responseHeader.serviceResult = UA_STATUSCODE_BADOUTOFMEMORY;
        return true;
    }
    response->resultsSize = request->nodesToReadSize;

    for(size_t i = 0; i < response->resultsSize; ++i) {
        void * data = UA_new(historyDataType);
        if(!data) {
            UA_free(historyData);
            response->responseHeader.serviceResult = UA_STATUSCODE_BADOUTOFMEMORY;
            return true;
        }
        UA_ExtensionObject_setValue(&response->results[i].historyData,
                                    data, historyDataType);
        historyData[i] = data;
    }

    /* The backend gets all nodes in a single call. Hide the nodes that the
     * Session must not see. The results keep their position. */
    UA_HistoryReadValueId *masked;
    response->responseHeader.serviceResult =
        maskHiddenHistoryNodes(server, request, &masked);
    if(response->responseHeader.serviceResult != UA_STATUSCODE_GOOD) {
        UA_free(historyData);
        return true;
    }
    const UA_HistoryReadValueId *nodesToRead = masked ? masked : request->nodesToRead;

#define CALL_HISTORY_READ(FUNC, DETAILS, DATA)                               \
    UA_SESSION_CALLBACK(server,                                             \
    FUNC(server, server->config.historyDatabase.context,                    \
         &session->sessionId, session->context, &request->requestHeader,    \
         (const DETAILS*)request->historyReadDetails.content.decoded.data,  \
         request->timestampsToReturn, request->releaseContinuationPoints,   \
         request->nodesToReadSize, nodesToRead, response,                   \
         (DATA * const * const)historyData))

    switch(readKind) {
    case HISTORYREAD_RAW:
        CALL_HISTORY_READ(server->config.historyDatabase.readRaw,
                          UA_ReadRawModifiedDetails, UA_HistoryData);
        break;
    case HISTORYREAD_MODIFIED:
        CALL_HISTORY_READ(server->config.historyDatabase.readModified,
                          UA_ReadRawModifiedDetails, UA_HistoryModifiedData);
        break;
    case HISTORYREAD_EVENT:
        CALL_HISTORY_READ(server->config.historyDatabase.readEvent,
                          UA_ReadEventDetails, UA_HistoryEvent);
        break;
    case HISTORYREAD_PROCESSED:
        CALL_HISTORY_READ(server->config.historyDatabase.readProcessed,
                          UA_ReadProcessedDetails, UA_HistoryData);
        break;
    case HISTORYREAD_ATTIME:
        CALL_HISTORY_READ(server->config.historyDatabase.readAtTime,
                          UA_ReadAtTimeDetails, UA_HistoryData);
        break;
    }

#undef CALL_HISTORY_READ
    UA_free(masked);
    UA_free(historyData);

    return true;
}

UA_Boolean
Service_HistoryUpdate(UA_Server *server,
                      const void *request_, void *response_) {
    const UA_HistoryUpdateRequest *request = (const UA_HistoryUpdateRequest*)request_;
    UA_HistoryUpdateResponse *response = (UA_HistoryUpdateResponse*)response_;
    UA_Session *session = getServiceSession(server, &response->responseHeader.serviceResult);
    if(!session)
        return true;

    /* Nothing to do if the request carries no update details. UA_Array_new(0)
     * returns the non-NULL empty-array sentinel, so without this check the
     * service would answer Good with an empty result list. */
    if(request->historyUpdateDetailsSize == 0) {
        response->responseHeader.serviceResult = UA_STATUSCODE_BADNOTHINGTODO;
        return true;
    }

    response->resultsSize = request->historyUpdateDetailsSize;
    response->results = (UA_HistoryUpdateResult*)
        UA_Array_new(response->resultsSize, &UA_TYPES[UA_TYPES_HISTORYUPDATERESULT]);
    if(!response->results) {
        response->resultsSize = 0;
        response->responseHeader.serviceResult = UA_STATUSCODE_BADOUTOFMEMORY;
        return true;
    }

    for(size_t i = 0; i < request->historyUpdateDetailsSize; ++i) {
        UA_HistoryUpdateResult_init(&response->results[i]);
        if(request->historyUpdateDetails[i].encoding != UA_EXTENSIONOBJECT_DECODED) {
            response->results[i].statusCode = UA_STATUSCODE_BADNOTSUPPORTED;
            continue;
        }

        const UA_DataType *updateDetailsType =
            request->historyUpdateDetails[i].content.decoded.type;
        void *updateDetailsData = request->historyUpdateDetails[i].content.decoded.data;

        if(updateDetailsType == &UA_TYPES[UA_TYPES_UPDATEDATADETAILS]) {
            if(!server->config.historyDatabase.updateData) {
                response->results[i].statusCode = UA_STATUSCODE_BADNOTSUPPORTED;
                continue;
            }
            /* The backend gets a shallow copy without the NodeId if the node is
             * hidden. Otherwise it gets the details from the request. */
            UA_UpdateDataDetails masked;
            UA_UpdateDataDetails *details = (UA_UpdateDataDetails*)updateDetailsData;
            if(isNodeIdHidden(server, &details->nodeId)) {
                masked = *details;
                UA_NodeId_init(&masked.nodeId); /* Same as for a missing node */
                details = &masked;
            }
            UA_SESSION_CALLBACK(server,
                server->config.historyDatabase.
                    updateData(server, server->config.historyDatabase.context,
                               &session->sessionId, session->context,
                               &request->requestHeader,
                               details,
                               &response->results[i]));
            continue;
        }

        if(updateDetailsType == &UA_TYPES[UA_TYPES_DELETERAWMODIFIEDDETAILS]) {
            if(!server->config.historyDatabase.deleteRawModified) {
                response->results[i].statusCode = UA_STATUSCODE_BADNOTSUPPORTED;
                continue;
            }
            UA_DeleteRawModifiedDetails masked;
            UA_DeleteRawModifiedDetails *details = (UA_DeleteRawModifiedDetails*)updateDetailsData;
            if(isNodeIdHidden(server, &details->nodeId)) {
                masked = *details;
                UA_NodeId_init(&masked.nodeId); /* Same as for a missing node */
                details = &masked;
            }
            UA_SESSION_CALLBACK(server,
                server->config.historyDatabase.
                    deleteRawModified(server, server->config.historyDatabase.context,
                                      &session->sessionId, session->context,
                                      &request->requestHeader,
                                      details,
                                      &response->results[i]));
            continue;
        }

        if(updateDetailsType == &UA_TYPES[UA_TYPES_DELETEEVENTDETAILS]) {
            if(!server->config.historyDatabase.deleteEvent) {
                response->results[i].statusCode = UA_STATUSCODE_BADNOTSUPPORTED;
                continue;
            }
            UA_DeleteEventDetails masked;
            UA_DeleteEventDetails *details = (UA_DeleteEventDetails*)updateDetailsData;
            if(isNodeIdHidden(server, &details->nodeId)) {
                masked = *details;
                UA_NodeId_init(&masked.nodeId); /* Same as for a missing node */
                details = &masked;
            }
            UA_SESSION_CALLBACK(server,
                server->config.historyDatabase.
                    deleteEvent(server, server->config.historyDatabase.context,
                                &session->sessionId, session->context,
                                &request->requestHeader,
                                details,
                                &response->results[i]));
            continue;
        }

        response->results[i].statusCode = UA_STATUSCODE_BADNOTSUPPORTED;
    }

    return true;
}

#endif

UA_StatusCode
UA_Server_writeObjectProperty(UA_Server *server, const UA_NodeId objectId,
                              const UA_QualifiedName propertyName,
                              const UA_Variant value) {
    lockServer(server);
    UA_StatusCode retVal = writeObjectProperty(server, objectId, propertyName,
                                               &value, UA_WRITE_SERVICE);
    unlockServer(server);
    return retVal;
}

UA_StatusCode UA_EXPORT
UA_Server_writeObjectProperty_scalar(UA_Server *server, const UA_NodeId objectId,
                                     const UA_QualifiedName propertyName,
                                     const void *value, const UA_DataType *type) {
    UA_Variant v;
    UA_Variant_init(&v);
    UA_Variant_setScalar(&v, (void*)(uintptr_t)value, type);
    return UA_Server_writeObjectProperty(server, objectId, propertyName, v);
}

static UA_LocalizedText
getLocalizedForSession(const UA_Session *session,
                       const UA_LocalizedTextListEntry *root) {
    const UA_LocalizedTextListEntry *lt;
    UA_LocalizedText result;
    UA_LocalizedText_init(&result);

    /* Exact match? */
    for(size_t i = 0; i < session->localeIdsSize; ++i) {
        for(lt = root; lt != NULL; lt = lt->next) {
            if(UA_String_equal(&session->localeIds[i], &lt->localizedText.locale))
                return lt->localizedText;
        }
    }

    /* Partial match, e.g. de-DE instead of de-CH */
    for(size_t i = 0; i < session->localeIdsSize; ++i) {
        if(session->localeIds[i].length < 2 ||
           (session->localeIds[i].length > 2 &&
            session->localeIds[i].data[2] != '-'))
            continue;

        UA_String requestedPrefix;
        requestedPrefix.data = session->localeIds[i].data;
        requestedPrefix.length = 2;

        for(lt = root; lt != NULL; lt = lt->next) {
            if(lt->localizedText.locale.length < 2 ||
               (lt->localizedText.locale.length > 2 &&
                lt->localizedText.locale.data[2] != '-'))
                continue;

            UA_String currentPrefix;
            currentPrefix.data = lt->localizedText.locale.data;
            currentPrefix.length = 2;

            if(UA_String_equal(&requestedPrefix, &currentPrefix))
                return lt->localizedText;
        }
    }

    /* Not found. Return the first localized text that was added (last in the
     * linked list). Return an empty result if the list is empty. */
    if(!root)
        return result;
    while(root->next)
        root = root->next;
    return root->localizedText;
}

UA_LocalizedText
UA_Session_getNodeDisplayName(const UA_Session *session,
                              const UA_NodeHead *head) {
    return getLocalizedForSession(session, head->displayName);
}

UA_LocalizedText
UA_Session_getNodeDescription(const UA_Session *session,
                              const UA_NodeHead *head) {
    return getLocalizedForSession(session, head->description);
}
