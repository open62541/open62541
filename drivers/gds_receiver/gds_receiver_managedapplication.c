/* This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/.
 *
 *    Copyright 2026 (c) o6 Automation GmbH (Author: Bastian Engel)
 */

#include "gds_receiver_internal.h"

#ifdef UA_ENABLE_DRIVER_GDS_RECEIVER

static void
ManagedCertificateGroup_clear(UA_ManagedCertificateGroup *group) {
    UA_QualifiedName_clear(&group->browseName);
    UA_NodeId_clear(&group->purpose);
    UA_Array_delete(group->certificateTypes, group->certificateTypesSize,
                    &UA_TYPES[UA_TYPES_NODEID]);
    memset(group, 0, sizeof(UA_ManagedCertificateGroup));
}

static void
deleteCertificateGroups(UA_ManagedCertificateGroup *groups, size_t size) {
    for(size_t i = 0; i < size; i++)
        ManagedCertificateGroup_clear(&groups[i]);
    UA_free(groups);
}

static void
ManagedApplication_clear(UA_ManagedApplication *app) {
    UA_NodeId_clear(&app->nodeId);
    UA_QualifiedName_clear(&app->browseName);
    UA_String_clear(&app->applicationUri);
    UA_String_clear(&app->productUri);
    UA_Array_delete(app->applicationNames, app->applicationNamesSize,
                    &UA_TYPES[UA_TYPES_LOCALIZEDTEXT]);
    UA_Array_delete(app->serverCapabilities, app->serverCapabilitiesSize,
                    &UA_TYPES[UA_TYPES_STRING]);
    UA_Array_delete(app->supportedPrivateKeyFormats,
                    app->supportedPrivateKeyFormatsSize,
                    &UA_TYPES[UA_TYPES_STRING]);
    UA_Array_delete(app->defaultApplicationGroupCertificateTypes,
                    app->defaultApplicationGroupCertificateTypesSize,
                    &UA_TYPES[UA_TYPES_NODEID]);
    deleteCertificateGroups(app->additionalCertificateGroups,
                            app->additionalCertificateGroupsSize);
    memset(app, 0, sizeof(UA_ManagedApplication));
}

/* Sets the size only after a successful copy, so that
 * ManagedApplication_clear can free a partial copy */
static UA_StatusCode
copyArray(const void *src, size_t size, void **dst, size_t *dstSize,
          const UA_DataType *type) {
    UA_StatusCode res = UA_Array_copy(src, size, dst, type);
    if(res == UA_STATUSCODE_GOOD)
        *dstSize = size;
    return res;
}

static UA_StatusCode
ManagedCertificateGroup_copy(const UA_ManagedCertificateGroup *src,
                             UA_ManagedCertificateGroup *dst) {
    memset(dst, 0, sizeof(UA_ManagedCertificateGroup));
    UA_StatusCode res = UA_QualifiedName_copy(&src->browseName, &dst->browseName);
    res |= UA_NodeId_copy(&src->purpose, &dst->purpose);
    res |= copyArray(src->certificateTypes, src->certificateTypesSize,
                     (void**)&dst->certificateTypes, &dst->certificateTypesSize,
                     &UA_TYPES[UA_TYPES_NODEID]);
    if(res != UA_STATUSCODE_GOOD) {
        ManagedCertificateGroup_clear(dst);
        return UA_STATUSCODE_BADOUTOFMEMORY;
    }
    return UA_STATUSCODE_GOOD;
}

/* Like copyArray, sets the size only after a successful copy */
static UA_StatusCode
copyCertificateGroups(const UA_ManagedCertificateGroup *src, size_t size,
                      UA_ManagedCertificateGroup **dst, size_t *dstSize) {
    if(size == 0)
        return UA_STATUSCODE_GOOD;
    UA_ManagedCertificateGroup *groups = (UA_ManagedCertificateGroup*)
        UA_calloc(size, sizeof(UA_ManagedCertificateGroup));
    if(!groups)
        return UA_STATUSCODE_BADOUTOFMEMORY;
    for(size_t i = 0; i < size; i++) {
        UA_StatusCode res = ManagedCertificateGroup_copy(&src[i], &groups[i]);
        if(res != UA_STATUSCODE_GOOD) {
            deleteCertificateGroups(groups, i);
            return res;
        }
    }
    *dst = groups;
    *dstSize = size;
    return UA_STATUSCODE_GOOD;
}

static UA_StatusCode
ManagedApplication_copy(const UA_ManagedApplication *src,
                        UA_ManagedApplication *dst) {
    memset(dst, 0, sizeof(UA_ManagedApplication));
    dst->applicationType = src->applicationType;
    dst->enabled = src->enabled;
    dst->isNonUaApplication = src->isNonUaApplication;
    dst->maxTrustListSize = src->maxTrustListSize;
    dst->multicastDnsEnabled = src->multicastDnsEnabled;
    dst->context = src->context;
    dst->getTrustList = src->getTrustList;
    dst->getRejectedList = src->getRejectedList;
    dst->getCertificates = src->getCertificates;
    dst->createSigningRequest = src->createSigningRequest;
    dst->applyChanges = src->applyChanges;

    UA_StatusCode res = UA_NodeId_copy(&src->nodeId, &dst->nodeId);
    res |= UA_QualifiedName_copy(&src->browseName, &dst->browseName);
    res |= UA_String_copy(&src->applicationUri, &dst->applicationUri);
    res |= UA_String_copy(&src->productUri, &dst->productUri);
    res |= copyArray(src->applicationNames, src->applicationNamesSize,
                     (void**)&dst->applicationNames, &dst->applicationNamesSize,
                     &UA_TYPES[UA_TYPES_LOCALIZEDTEXT]);
    res |= copyArray(src->serverCapabilities, src->serverCapabilitiesSize,
                     (void**)&dst->serverCapabilities,
                     &dst->serverCapabilitiesSize, &UA_TYPES[UA_TYPES_STRING]);
    res |= copyArray(src->supportedPrivateKeyFormats,
                     src->supportedPrivateKeyFormatsSize,
                     (void**)&dst->supportedPrivateKeyFormats,
                     &dst->supportedPrivateKeyFormatsSize,
                     &UA_TYPES[UA_TYPES_STRING]);
    res |= copyArray(src->defaultApplicationGroupCertificateTypes,
                     src->defaultApplicationGroupCertificateTypesSize,
                     (void**)&dst->defaultApplicationGroupCertificateTypes,
                     &dst->defaultApplicationGroupCertificateTypesSize,
                     &UA_TYPES[UA_TYPES_NODEID]);
    res |= copyCertificateGroups(src->additionalCertificateGroups,
                                 src->additionalCertificateGroupsSize,
                                 &dst->additionalCertificateGroups,
                                 &dst->additionalCertificateGroupsSize);
    if(res != UA_STATUSCODE_GOOD) {
        ManagedApplication_clear(dst);
        return UA_STATUSCODE_BADOUTOFMEMORY;
    }
    return UA_STATUSCODE_GOOD;
}

/* An array with a size needs data */
static UA_Boolean
ManagedApplication_arraysValid(const UA_ManagedApplication *app) {
    if((app->applicationNamesSize > 0 && !app->applicationNames) ||
       (app->serverCapabilitiesSize > 0 && !app->serverCapabilities) ||
       (app->supportedPrivateKeyFormatsSize > 0 &&
        !app->supportedPrivateKeyFormats) ||
       (app->defaultApplicationGroupCertificateTypesSize > 0 &&
        !app->defaultApplicationGroupCertificateTypes) ||
       (app->additionalCertificateGroupsSize > 0 &&
        !app->additionalCertificateGroups))
        return false;
    for(size_t i = 0; i < app->additionalCertificateGroupsSize; i++) {
        const UA_ManagedCertificateGroup *group =
            &app->additionalCertificateGroups[i];
        if(group->certificateTypesSize > 0 && !group->certificateTypes)
            return false;
    }
    return true;
}

/* The standard CertificateGroups of the CertificateGroupFolderType (Part 12,
 * 7.8.3.3). Their Names are reserved for namespace 0. */
typedef enum {
    CERTIFICATEGROUP_DEFAULTAPPLICATION,
    CERTIFICATEGROUP_DEFAULTHTTPS,
    CERTIFICATEGROUP_DEFAULTUSERTOKEN,
    CERTIFICATEGROUP_ADDITIONAL
} CertificateGroupKind;

static const UA_String standardGroupNames[CERTIFICATEGROUP_ADDITIONAL] = {
    UA_STRING_STATIC("DefaultApplicationGroup"),
    UA_STRING_STATIC("DefaultHttpsGroup"),
    UA_STRING_STATIC("DefaultUserTokenGroup")
};

/* The kind of a CertificateGroup by its Name, regardless of the namespace */
static CertificateGroupKind
certificateGroupKind(const UA_QualifiedName *browseName) {
    int kind = 0;
    while(kind < CERTIFICATEGROUP_ADDITIONAL &&
          !UA_String_equal(&browseName->name, &standardGroupNames[kind]))
        kind++;
    return (CertificateGroupKind)kind;
}

/* The CertificateGroups of an application, including the
 * DefaultApplicationGroup */
static size_t
certificateGroupsSize(const UA_ManagedApplication *app) {
    return 1 + app->additionalCertificateGroupsSize;
}

/* The CertificateGroup at the index. Index 0 is the DefaultApplicationGroup
 * with the CertificateTypes of the application, the others are the additional
 * CertificateGroups. The result points into the description. */
static UA_ManagedCertificateGroup
getManagedCertificateGroup(const UA_ManagedApplication *app, size_t index) {
    if(index > 0)
        return app->additionalCertificateGroups[index - 1];
    UA_ManagedCertificateGroup group;
    memset(&group, 0, sizeof(UA_ManagedCertificateGroup));
    group.browseName.name =
        standardGroupNames[CERTIFICATEGROUP_DEFAULTAPPLICATION];
    group.certificateTypesSize =
        app->defaultApplicationGroupCertificateTypesSize;
    group.certificateTypes = app->defaultApplicationGroupCertificateTypes;
    return group;
}

/* The conditions of the CertificateGroups that need no server (Part 12,
 * 7.8.3.3): The Names are unique within the CertificateGroups Folder, so no
 * additional CertificateGroup is called DefaultApplicationGroup. The Names of
 * the standard CertificateGroups are in namespace 0. The
 * DefaultApplicationGroup and the DefaultHttpsGroup have CertificateTypes and
 * the DefaultUserTokenGroup has none. */
static UA_Boolean
certificateGroupsValid(const UA_ManagedApplication *app) {
    size_t groupsSize = certificateGroupsSize(app);
    for(size_t i = 0; i < groupsSize; i++) {
        UA_ManagedCertificateGroup group = getManagedCertificateGroup(app, i);
        for(size_t j = 0; j < i; j++) {
            UA_ManagedCertificateGroup other =
                getManagedCertificateGroup(app, j);
            if(UA_String_equal(&group.browseName.name, &other.browseName.name))
                return false;
        }
        CertificateGroupKind kind = certificateGroupKind(&group.browseName);
        if(kind != CERTIFICATEGROUP_ADDITIONAL &&
           group.browseName.namespaceIndex != 0)
            return false;
        if((kind == CERTIFICATEGROUP_DEFAULTAPPLICATION ||
            kind == CERTIFICATEGROUP_DEFAULTHTTPS) &&
           group.certificateTypesSize == 0)
            return false;
        if(kind == CERTIFICATEGROUP_DEFAULTUSERTOKEN &&
           group.certificateTypesSize > 0)
            return false;
    }
    return true;
}

static const UA_String capabilityNA = UA_STRING_STATIC("NA");
static const UA_String capabilityLDS = UA_STRING_STATIC("LDS");
static const UA_String clientCapabilities[2] = {
    UA_STRING_STATIC("NA"), UA_STRING_STATIC("RCP")
};

static UA_Boolean
hasCapability(const UA_ManagedApplication *app, const UA_String *capability) {
    for(size_t i = 0; i < app->serverCapabilitiesSize; i++) {
        if(UA_String_equal(&app->serverCapabilities[i], capability))
            return true;
    }
    return false;
}

/* At least one ServerCapability, and each is one of the allowed */
static UA_Boolean
hasOnlyCapabilities(const UA_ManagedApplication *app,
                    const UA_String *allowed, size_t allowedSize) {
    if(app->serverCapabilitiesSize == 0)
        return false;
    for(size_t i = 0; i < app->serverCapabilitiesSize; i++) {
        size_t j = 0;
        while(j < allowedSize &&
              !UA_String_equal(&app->serverCapabilities[i], &allowed[j]))
            j++;
        if(j == allowedSize)
            return false;
    }
    return true;
}

/* The conditions of the ApplicationConfigurationType (Part 12, 7.10.14,
 * Table 98 and 99) and of its CertificateGroups (Part 12, 7.8.3.3) that need
 * no server. certificateTypesValid checks the CertificateTypes and the
 * Purposes with the server. */
static UA_Boolean
ManagedApplication_valid(const UA_ManagedApplication *app) {
    if(!certificateGroupsValid(app))
        return false;

    /* NA cannot be combined with other capabilities (Part 12, Annex D) */
    if(hasCapability(app, &capabilityNA) &&
       !hasOnlyCapabilities(app, &capabilityNA, 1))
        return false;

    if(app->isNonUaApplication)
        return app->applicationType == UA_APPLICATIONTYPE_CLIENT &&
            app->applicationNamesSize == 0 &&
            !app->multicastDnsEnabled &&
            hasOnlyCapabilities(app, &capabilityNA, 1);

    if(app->applicationUri.length == 0)
        return false;
    switch(app->applicationType) {
    case UA_APPLICATIONTYPE_CLIENT:
        return app->applicationNamesSize == 0 &&
            hasOnlyCapabilities(app, clientCapabilities, 2);
    case UA_APPLICATIONTYPE_SERVER:
    case UA_APPLICATIONTYPE_CLIENTANDSERVER:
        /* LDS is only used by a DiscoveryServer (Part 12, Annex D) */
        return app->applicationNamesSize > 0 &&
            app->serverCapabilitiesSize > 0 &&
            !hasCapability(app, &capabilityLDS);
    case UA_APPLICATIONTYPE_DISCOVERYSERVER:
        return app->applicationNamesSize == 0 &&
            hasOnlyCapabilities(app, &capabilityLDS, 1);
    default:
        return false;
    }
}

/* The supertype of a type. Fails without exactly one supertype. */
static UA_StatusCode
getSupertype(UA_Server *server, const UA_NodeId *typeId,
             UA_NodeId *supertypeId) {
    UA_BrowseDescription bd;
    UA_BrowseDescription_init(&bd);
    bd.nodeId = *typeId;
    bd.browseDirection = UA_BROWSEDIRECTION_INVERSE;
    bd.referenceTypeId = UA_NS0ID(HASSUBTYPE);
    bd.resultMask = UA_BROWSERESULTMASK_NONE;
    UA_BrowseResult br = UA_Server_browse(server, 2, &bd);
    UA_StatusCode res = br.statusCode;
    if(res == UA_STATUSCODE_GOOD && br.referencesSize != 1)
        res = UA_STATUSCODE_BADNOTFOUND;
    if(res == UA_STATUSCODE_GOOD)
        res = UA_NodeId_copy(&br.references[0].nodeId.nodeId, supertypeId);
    UA_BrowseResult_clear(&br);
    return res;
}

/* The number of supertypes that getPurpose follows at most */
#define CERTIFICATETYPE_MAXDEPTH 16

/* The direct subtype of the CertificateType that is the type itself or its
 * supertype. This is the Purpose of the CertificateGroups that can contain the
 * type (Part 12, 7.8.3.1). Fails for the CertificateType itself and for nodes
 * that are no subtypes of the CertificateType. */
static UA_Boolean
getPurpose(UA_Server *server, const UA_NodeId *typeId, UA_NodeId *purpose) {
    const UA_NodeId certificateType = UA_NS0ID(CERTIFICATETYPE);
    UA_NodeId current;
    if(UA_NodeId_copy(typeId, &current) != UA_STATUSCODE_GOOD)
        return false;
    for(size_t depth = 0; depth < CERTIFICATETYPE_MAXDEPTH; depth++) {
        UA_NodeId supertype;
        if(getSupertype(server, &current, &supertype) != UA_STATUSCODE_GOOD)
            break;
        if(UA_NodeId_equal(&supertype, &certificateType)) {
            UA_NodeId_clear(&supertype);
            *purpose = current;
            return true;
        }
        UA_NodeId_clear(&current);
        current = supertype;
    }
    UA_NodeId_clear(&current);
    return false;
}

/* The condition of a standard CertificateGroup for one of its CertificateTypes
 * with the given Purpose (Part 12, 7.8.3.3) */
static UA_Boolean
certificateTypeAllowed(const UA_ManagedApplication *app,
                       const UA_ManagedCertificateGroup *group,
                       const UA_NodeId *typeId, const UA_NodeId *purpose) {
    const UA_NodeId applicationType = UA_NS0ID(APPLICATIONCERTIFICATETYPE);
    const UA_NodeId httpsType = UA_NS0ID(HTTPSCERTIFICATETYPE);
    switch(certificateGroupKind(&group->browseName)) {
    case CERTIFICATEGROUP_DEFAULTAPPLICATION:
        /* A subtype of the ApplicationCertificateType. A NonUaApplication can
         * use any subtype of the CertificateType. */
        return app->isNonUaApplication ||
            (UA_NodeId_equal(purpose, &applicationType) &&
             !UA_NodeId_equal(typeId, &applicationType));
    case CERTIFICATEGROUP_DEFAULTHTTPS:
        /* The HttpsCertificateType as the only entry or its subtypes */
        return UA_NodeId_equal(purpose, &httpsType) &&
            (!UA_NodeId_equal(typeId, &httpsType) ||
             group->certificateTypesSize == 1);
    default:
        return true;
    }
}

/* The Purpose of the CertificateGroup: the Purpose of the description, or
 * else the Purpose of its first CertificateType. Null without both. */
static UA_Boolean
getGroupPurpose(UA_Server *server, const UA_ManagedCertificateGroup *group,
                UA_NodeId *purpose) {
    *purpose = UA_NODEID_NULL;
    if(!UA_NodeId_isNull(&group->purpose))
        return UA_NodeId_copy(&group->purpose, purpose) == UA_STATUSCODE_GOOD;
    return group->certificateTypesSize == 0 ||
        getPurpose(server, &group->certificateTypes[0], purpose);
}

/* The Purpose of the description is a direct subtype of the CertificateType.
 * The CertificateTypes of the CertificateGroup have the Purpose of the
 * CertificateGroup (Part 12, 7.8.3.1). The standard CertificateGroups restrict
 * the CertificateTypes further (Part 12, 7.8.3.3). */
static UA_Boolean
certificateGroupTypesValid(UA_Server *server, const UA_ManagedApplication *app,
                           const UA_ManagedCertificateGroup *group) {
    if(!UA_NodeId_isNull(&group->purpose)) {
        const UA_NodeId certificateType = UA_NS0ID(CERTIFICATETYPE);
        UA_NodeId supertype = UA_NODEID_NULL;
        UA_Boolean direct =
            getSupertype(server, &group->purpose, &supertype) ==
            UA_STATUSCODE_GOOD && UA_NodeId_equal(&supertype, &certificateType);
        UA_NodeId_clear(&supertype);
        if(!direct)
            return false;
    }

    UA_NodeId groupPurpose;
    if(!getGroupPurpose(server, group, &groupPurpose))
        return false;
    UA_Boolean valid = true;
    for(size_t i = 0; valid && i < group->certificateTypesSize; i++) {
        const UA_NodeId *typeId = &group->certificateTypes[i];
        UA_NodeId purpose = UA_NODEID_NULL;
        valid = getPurpose(server, typeId, &purpose) &&
            UA_NodeId_equal(&purpose, &groupPurpose) &&
            certificateTypeAllowed(app, group, typeId, &purpose);
        UA_NodeId_clear(&purpose);
    }
    UA_NodeId_clear(&groupPurpose);
    return valid;
}

static UA_Boolean
certificateTypesValid(UA_Server *server, const UA_ManagedApplication *app) {
    size_t groupsSize = certificateGroupsSize(app);
    for(size_t i = 0; i < groupsSize; i++) {
        UA_ManagedCertificateGroup group = getManagedCertificateGroup(app, i);
        if(!certificateGroupTypesValid(server, app, &group))
            return false;
    }
    return true;
}

static UA_GDSManagedApplication *
findManagedApplication(UA_GDSReceiverContext *ctx, const UA_NodeId *nodeId) {
    UA_GDSManagedApplication *ma;
    LIST_FOREACH(ma, &ctx->managedApplications, pointers) {
        if(UA_NodeId_equal(&ma->app.nodeId, nodeId))
            return ma;
    }
    return NULL;
}

/* The application of the Object of a Method call. The start leaves out the
 * Object of an application if another node has its NodeId. That node can be
 * an Object of the type with the same Methods. */
static UA_GDSManagedApplication *
findServedManagedApplication(UA_GDSReceiverContext *ctx,
                             const UA_NodeId *objectId) {
    UA_GDSManagedApplication *ma = findManagedApplication(ctx, objectId);
    return (ma && ma->nodeAdded) ? ma : NULL;
}

static void
clearCertificateGroupIds(UA_GDSManagedApplication *ma) {
    if(!ma->certificateGroupIds)
        return;
    UA_Array_delete(ma->certificateGroupIds, certificateGroupsSize(&ma->app),
                    &UA_TYPES[UA_TYPES_NODEID]);
    ma->certificateGroupIds = NULL;
}

/* Stop and free the TrustLists of the CertificateGroups. The CertificateGroup
 * Objects are removed with the Object of the application. */
static void
clearCertificateGroups(UA_GDSReceiverContext *ctx,
                       UA_GDSManagedApplication *ma) {
    UA_GDSReceiver_deleteTrustLists(ctx, &ma->app.nodeId);
    clearCertificateGroupIds(ma);
}

/* The TrustLists are deleted with the Object of the application */
static void
freeManagedApplication(UA_GDSManagedApplication *ma) {
    clearCertificateGroupIds(ma);
    ManagedApplication_clear(&ma->app);
    UA_free(ma);
}

/* The NodeId of the child at the BrowsePath below the Object */
static UA_StatusCode
findChild(UA_Server *server, const UA_NodeId *nodeId, size_t pathSize,
          const UA_QualifiedName *path, UA_NodeId *childId) {
    UA_BrowsePathResult bpr =
        UA_Server_browseSimplifiedBrowsePath(server, *nodeId, pathSize, path);
    UA_StatusCode res = bpr.statusCode;
    if(res == UA_STATUSCODE_GOOD && bpr.targetsSize == 0)
        res = UA_STATUSCODE_BADNOTFOUND;
    if(res == UA_STATUSCODE_GOOD)
        res = UA_NodeId_copy(&bpr.targets[0].targetId.nodeId, childId);
    UA_BrowsePathResult_clear(&bpr);
    return res;
}

/* An empty array stays an array. A Variant without data would be empty. */
static void
setArrayValue(UA_Variant *value, void *data, size_t size,
              const UA_DataType *type) {
    UA_Variant_setArray(value, size > 0 ? data : UA_EMPTY_ARRAY_SENTINEL,
                        size, type);
}

static UA_StatusCode
writeScalarProperty(UA_Server *server, const UA_NodeId *nodeId, char *name,
                    const void *data, const UA_DataType *type) {
    return UA_Server_writeObjectProperty_scalar(server, *nodeId,
                                                UA_QUALIFIEDNAME(0, name),
                                                data, type);
}

static UA_StatusCode
writeArrayProperty(UA_Server *server, const UA_NodeId *nodeId, char *name,
                   void *data, size_t size, const UA_DataType *type) {
    UA_Variant value;
    setArrayValue(&value, data, size, type);
    return UA_Server_writeObjectProperty(server, *nodeId,
                                         UA_QUALIFIEDNAME(0, name), value);
}

/* Add an optional Property with a new NodeId in the namespace of the Object */
static UA_StatusCode
addProperty(UA_Server *server, const UA_NodeId *nodeId, char *name,
            const UA_Variant *value) {
    UA_NodeId propertyId = UA_NODEID_NUMERIC(nodeId->namespaceIndex, 0);
    UA_StatusCode res = UA_GDSReceiver_addProperty(server, nodeId, &propertyId,
                                                   name, value, NULL);
    UA_NodeId_clear(&propertyId);
    return res;
}

static UA_StatusCode
writeProperties(UA_Server *server, UA_ManagedApplication *app) {
    const UA_NodeId *id = &app->nodeId;

    /* Mandatory Properties of the ApplicationConfigurationType and the
     * ServerConfigurationType */
    UA_StatusCode res =
        writeScalarProperty(server, id, "ApplicationUri", &app->applicationUri,
                            &UA_TYPES[UA_TYPES_STRING]);
    if(res == UA_STATUSCODE_GOOD)
        res = writeScalarProperty(server, id, "ProductUri", &app->productUri,
                                  &UA_TYPES[UA_TYPES_STRING]);
    if(res == UA_STATUSCODE_GOOD)
        res = writeScalarProperty(server, id, "ApplicationType",
                                  &app->applicationType,
                                  &UA_TYPES[UA_TYPES_APPLICATIONTYPE]);
    if(res == UA_STATUSCODE_GOOD)
        res = writeScalarProperty(server, id, "Enabled", &app->enabled,
                                  &UA_TYPES[UA_TYPES_BOOLEAN]);
    if(res == UA_STATUSCODE_GOOD)
        res = writeArrayProperty(server, id, "ServerCapabilities",
                                 app->serverCapabilities,
                                 app->serverCapabilitiesSize,
                                 &UA_TYPES[UA_TYPES_STRING]);
    if(res == UA_STATUSCODE_GOOD)
        res = writeArrayProperty(server, id, "SupportedPrivateKeyFormats",
                                 app->supportedPrivateKeyFormats,
                                 app->supportedPrivateKeyFormatsSize,
                                 &UA_TYPES[UA_TYPES_STRING]);
    if(res == UA_STATUSCODE_GOOD)
        res = writeScalarProperty(server, id, "MaxTrustListSize",
                                  &app->maxTrustListSize,
                                  &UA_TYPES[UA_TYPES_UINT32]);
    if(res == UA_STATUSCODE_GOOD)
        res = writeScalarProperty(server, id, "MulticastDnsEnabled",
                                  &app->multicastDnsEnabled,
                                  &UA_TYPES[UA_TYPES_BOOLEAN]);
    if(res != UA_STATUSCODE_GOOD)
        return res;

    /* Optional Properties */
    UA_Variant value;
    if(app->applicationNamesSize > 0) {
        setArrayValue(&value, app->applicationNames, app->applicationNamesSize,
                      &UA_TYPES[UA_TYPES_LOCALIZEDTEXT]);
        res = addProperty(server, id, "ApplicationNames", &value);
        if(res != UA_STATUSCODE_GOOD)
            return res;
    }
    if(app->isNonUaApplication) {
        UA_Variant_setScalar(&value, &app->isNonUaApplication,
                             &UA_TYPES[UA_TYPES_BOOLEAN]);
        res = addProperty(server, id, "IsNonUaApplication", &value);
    }
    return res;
}

static const UA_QualifiedName certificateGroupsName =
    {0, UA_STRING_STATIC("CertificateGroups")};

/* Add the Object of a CertificateGroup to the CertificateGroups Folder. The
 * instantiation of the ApplicationConfigurationType adds the
 * DefaultApplicationGroup. The Folder has the other standard CertificateGroups
 * as components and organizes the additional CertificateGroups (Part 12,
 * 7.8.3.3). The new NodeIds are in the namespace of the application. */
static UA_StatusCode
addCertificateGroupNode(UA_Server *server, const UA_ManagedApplication *app,
                        const UA_NodeId *folderId,
                        const UA_ManagedCertificateGroup *group,
                        UA_NodeId *groupId) {
    CertificateGroupKind kind = certificateGroupKind(&group->browseName);
    if(kind == CERTIFICATEGROUP_DEFAULTAPPLICATION)
        return findChild(server, folderId, 1, &group->browseName, groupId);
    UA_ObjectAttributes attr = UA_ObjectAttributes_default;
    attr.displayName.text = group->browseName.name;
    return UA_Server_addObjectNode(server,
                                   UA_NODEID_NUMERIC(app->nodeId.namespaceIndex, 0),
                                   *folderId,
                                   kind == CERTIFICATEGROUP_ADDITIONAL ?
                                   UA_NS0ID(ORGANIZES) : UA_NS0ID(HASCOMPONENT),
                                   group->browseName,
                                   UA_NS0ID(CERTIFICATEGROUPTYPE), attr, NULL,
                                   groupId);
}

/* Write the CertificateTypes and add the optional Purpose */
static UA_StatusCode
writeCertificateGroupProperties(UA_Server *server, const UA_NodeId *groupId,
                                UA_ManagedCertificateGroup *group) {
    UA_StatusCode res =
        writeArrayProperty(server, groupId, "CertificateTypes",
                           group->certificateTypes, group->certificateTypesSize,
                           &UA_TYPES[UA_TYPES_NODEID]);
    if(res != UA_STATUSCODE_GOOD || UA_NodeId_isNull(&group->purpose))
        return res;
    UA_Variant value;
    UA_Variant_setScalar(&value, &group->purpose, &UA_TYPES[UA_TYPES_NODEID]);
    return addProperty(server, groupId, "Purpose", &value);
}

/* The Methods of the ServerConfigurationType and the TrustListType that the
 * receiver implements for the managed applications. By default, an Object
 * references the Method of the InstanceDeclaration in its type, which other
 * Objects share. With copyMethodsOnInstances, the Object has a copy that the
 * receiver owns. The callbacks find the application or the TrustList by the
 * Object.
 *
 * The instantiation leaves out an optional Method. If the Object does not
 * have it, the receiver adds a reference to the Method of the type
 * (optionalTypeMethodId). */
typedef struct {
    UA_QualifiedName browseName;
    UA_MethodCallback callback;
    UA_UInt32 optionalTypeMethodId;
} ManagedApplicationMethod;

static UA_GDSRECEIVER_METHODCALLBACK(managedAppUpdateCertificateAction);
static UA_GDSRECEIVER_METHODCALLBACK(managedAppCreateSigningRequestAction);
static UA_GDSRECEIVER_METHODCALLBACK(managedAppGetCertificatesAction);
static UA_GDSRECEIVER_METHODCALLBACK(managedAppApplyChangesAction);
static UA_GDSRECEIVER_METHODCALLBACK(managedAppGetRejectedListAction);

/* The Methods of the Object of the application */
static const ManagedApplicationMethod managedApplicationMethods[] = {
    {{0, UA_STRING_STATIC("UpdateCertificate")},
     managedAppUpdateCertificateAction, 0},
    {{0, UA_STRING_STATIC("CreateSigningRequest")},
     managedAppCreateSigningRequestAction, 0},
    {{0, UA_STRING_STATIC("GetCertificates")}, managedAppGetCertificatesAction,
     UA_NS0ID_SERVERCONFIGURATIONTYPE_GETCERTIFICATES},
    {{0, UA_STRING_STATIC("ApplyChanges")}, managedAppApplyChangesAction, 0},
    {{0, UA_STRING_STATIC("GetRejectedList")},
     managedAppGetRejectedListAction, 0}
};

/* The Methods of the TrustLists of the application */
static const ManagedApplicationMethod trustListMethods[] = {
    {{0, UA_STRING_STATIC("OpenWithMasks")},
     UA_GDSReceiver_openWithMasksAction, 0},
    {{0, UA_STRING_STATIC("CloseAndUpdate")},
     UA_GDSReceiver_closeAndUpdateAction, 0},
    {{0, UA_STRING_STATIC("AddCertificate")},
     UA_GDSReceiver_addCertificateAction, 0},
    {{0, UA_STRING_STATIC("RemoveCertificate")},
     UA_GDSReceiver_removeCertificateAction, 0}
};

#define METHODS_SIZE(METHODS) (sizeof(METHODS) / sizeof(METHODS[0]))

/* The Methods of the types that the Objects reference: all of them without
 * copyMethodsOnInstances, and the optional GetCertificates that the
 * instantiation leaves out. Other instances of the types share them. The
 * receiver installs a Method for the first Object that references it and
 * restores the previous callback when it stops. */
static const UA_DriverMethod typeMethods[] = {
    {UA_NS0ID_SERVERCONFIGURATIONTYPE_UPDATECERTIFICATE,
     managedAppUpdateCertificateAction},
    {UA_NS0ID_SERVERCONFIGURATIONTYPE_CREATESIGNINGREQUEST,
     managedAppCreateSigningRequestAction},
    {UA_NS0ID_SERVERCONFIGURATIONTYPE_GETCERTIFICATES,
     managedAppGetCertificatesAction},
    {UA_NS0ID_SERVERCONFIGURATIONTYPE_APPLYCHANGES,
     managedAppApplyChangesAction},
    {UA_NS0ID_SERVERCONFIGURATIONTYPE_GETREJECTEDLIST,
     managedAppGetRejectedListAction},
    /* The DefaultApplicationGroup */
    {UA_NS0ID_SERVERCONFIGURATIONTYPE_CERTIFICATEGROUPS_DEFAULTAPPLICATIONGROUP_TRUSTLIST_OPENWITHMASKS,
     UA_GDSReceiver_openWithMasksAction},
    {UA_NS0ID_SERVERCONFIGURATIONTYPE_CERTIFICATEGROUPS_DEFAULTAPPLICATIONGROUP_TRUSTLIST_CLOSEANDUPDATE,
     UA_GDSReceiver_closeAndUpdateAction},
    {UA_NS0ID_SERVERCONFIGURATIONTYPE_CERTIFICATEGROUPS_DEFAULTAPPLICATIONGROUP_TRUSTLIST_ADDCERTIFICATE,
     UA_GDSReceiver_addCertificateAction},
    {UA_NS0ID_SERVERCONFIGURATIONTYPE_CERTIFICATEGROUPS_DEFAULTAPPLICATIONGROUP_TRUSTLIST_REMOVECERTIFICATE,
     UA_GDSReceiver_removeCertificateAction},
    /* The other CertificateGroups */
    {UA_NS0ID_CERTIFICATEGROUPTYPE_TRUSTLIST_OPENWITHMASKS,
     UA_GDSReceiver_openWithMasksAction},
    {UA_NS0ID_CERTIFICATEGROUPTYPE_TRUSTLIST_CLOSEANDUPDATE,
     UA_GDSReceiver_closeAndUpdateAction},
    {UA_NS0ID_CERTIFICATEGROUPTYPE_TRUSTLIST_ADDCERTIFICATE,
     UA_GDSReceiver_addCertificateAction},
    {UA_NS0ID_CERTIFICATEGROUPTYPE_TRUSTLIST_REMOVECERTIFICATE,
     UA_GDSReceiver_removeCertificateAction}
};

UA_STATIC_ASSERT(METHODS_SIZE(typeMethods) == UA_GDSRECEIVER_TYPEMETHODS,
                 type_method_count);

/* Each Method is a set of its own, so that the receiver installs only the
 * Methods that the Objects reference */
static UA_StatusCode
setTypeMethodCallback(UA_GDSReceiverContext *ctx, size_t index,
                      UA_Boolean install) {
    return driverSetMethods(ctx->drv.server, &typeMethods[index],
                            install ? 1 : 0, ctx,
                            &ctx->savedTypeMethods[index],
                            &ctx->installedTypeMethods[index]);
}

/* Restore all Methods. Returns the last failure. */
static UA_StatusCode
restoreTypeMethodCallbacks(UA_GDSReceiverContext *ctx) {
    UA_StatusCode res = UA_STATUSCODE_GOOD;
    for(size_t i = 0; i < UA_GDSRECEIVER_TYPEMETHODS; i++) {
        UA_StatusCode methodRes = setTypeMethodCallback(ctx, i, false);
        if(methodRes != UA_STATUSCODE_GOOD)
            res = methodRes;
    }
    return res;
}

/* The index in typeMethods or UA_GDSRECEIVER_TYPEMETHODS */
static size_t
findTypeMethod(const UA_NodeId *methodId) {
    size_t i = 0;
    if(methodId->namespaceIndex != 0 ||
       methodId->identifierType != UA_NODEIDTYPE_NUMERIC)
        return UA_GDSRECEIVER_TYPEMETHODS;
    while(i < UA_GDSRECEIVER_TYPEMETHODS &&
          typeMethods[i].id != methodId->identifier.numeric)
        i++;
    return i;
}

/* Set and lock the callback of a copy of copyMethodsOnInstances, as
 * driverSetMethods does for the Methods of the types. The receiver owns the
 * copy and deletes it with the Object. */
static UA_StatusCode
setCopiedMethodCallback(UA_GDSReceiverContext *ctx, const UA_NodeId *methodId,
                        UA_MethodCallback callback) {
    UA_Server *server = ctx->drv.server;
    const void *owner;
    UA_StatusCode res = UA_Server_getNodeOwner(server, *methodId, &owner);
    if(res != UA_STATUSCODE_GOOD)
        return res;
    if(owner != &ctx->drv) /* Shared, but not in typeMethods */
        return UA_STATUSCODE_BADINTERNALERROR;
    const UA_NodeLockMask fields = UA_NODELOCK_CONTEXT | UA_NODELOCK_CALLBACKS;
    UA_NodeLockMask locks;
    res = UA_Server_getNodeLocks(server, *methodId, &locks);
    if(res == UA_STATUSCODE_GOOD && (locks & fields))
        res = UA_STATUSCODE_BADNOTWRITABLE;
    if(res == UA_STATUSCODE_GOOD)
        res = UA_Server_setNodeContext(server, *methodId, ctx);
    if(res == UA_STATUSCODE_GOOD)
        res = UA_Server_setMethodNodeCallback(server, *methodId, callback);
    if(res == UA_STATUSCODE_GOOD)
        res = UA_Server_setNodeLocks(server, *methodId, locks | fields);
    return res;
}

/* The Method of the Object with the BrowseName. An optional Method that the
 * Object does not have yet is referenced. */
static UA_StatusCode
findMethod(UA_Server *server, const UA_NodeId *nodeId,
           const ManagedApplicationMethod *m, UA_NodeId *methodId) {
    UA_StatusCode res = findChild(server, nodeId, 1, &m->browseName, methodId);
    if(m->optionalTypeMethodId == 0 ||
       (res != UA_STATUSCODE_BADNOMATCH && res != UA_STATUSCODE_BADNOTFOUND))
        return res;
    UA_NodeId typeMethodId = UA_NODEID_NUMERIC(0, m->optionalTypeMethodId);
    res = UA_Server_addReference(server, *nodeId, UA_NS0ID(HASCOMPONENT),
                                 UA_EXPANDEDNODEID_NODEID(typeMethodId), true);
    if(res == UA_STATUSCODE_GOOD)
        *methodId = typeMethodId;
    return res;
}

/* Set the callbacks of the Methods that the Object references: the Methods of
 * the types or the copies of copyMethodsOnInstances. */
static UA_StatusCode
setManagedAppMethodCallbacks(UA_GDSReceiverContext *ctx,
                             const UA_NodeId *nodeId,
                             const ManagedApplicationMethod *methods,
                             size_t methodsSize) {
    UA_Server *server = ctx->drv.server;
    for(size_t i = 0; i < methodsSize; i++) {
        const ManagedApplicationMethod *m = &methods[i];
        UA_NodeId methodId;
        UA_StatusCode res = findMethod(server, nodeId, m, &methodId);
        if(res != UA_STATUSCODE_GOOD)
            return res;
        size_t index = findTypeMethod(&methodId);
        if(index == UA_GDSRECEIVER_TYPEMETHODS)
            res = setCopiedMethodCallback(ctx, &methodId, m->callback);
        else if(typeMethods[index].callback != m->callback)
            res = UA_STATUSCODE_BADINTERNALERROR;
        else
            res = setTypeMethodCallback(ctx, index, true);
        UA_NodeId_clear(&methodId);
        if(res != UA_STATUSCODE_GOOD)
            return res;
    }
    return UA_STATUSCODE_GOOD;
}

static const UA_QualifiedName trustListName =
    {0, UA_STRING_STATIC("TrustList")};
static const UA_QualifiedName lastUpdateTimeName =
    {0, UA_STRING_STATIC("LastUpdateTime")};

/* Serve the TrustList of the CertificateGroup Object. The instantiation of
 * the CertificateGroupType adds the TrustList with its LastUpdateTime. The
 * optional Properties of the TrustList get new NodeIds in the namespace of
 * the application. */
static UA_StatusCode
startTrustList(UA_GDSReceiverContext *ctx, UA_GDSTrustList *tl) {
    UA_Server *server = ctx->drv.server;
    UA_UInt16 nsIndex = tl->certificateGroupId.namespaceIndex;
    tl->propertyIds.lastModifiedTime = UA_NODEID_NUMERIC(nsIndex, 0);
    tl->propertyIds.maxByteStringLength = UA_NODEID_NUMERIC(nsIndex, 0);
    tl->propertyIds.activityTimeout = UA_NODEID_NUMERIC(nsIndex, 0);
    UA_StatusCode res = findChild(server, &tl->certificateGroupId, 1,
                                  &trustListName, &tl->objectId);
    if(res == UA_STATUSCODE_GOOD)
        res = findChild(server, &tl->objectId, 1, &lastUpdateTimeName,
                        &tl->propertyIds.lastUpdateTime);
    if(res != UA_STATUSCODE_GOOD)
        return res;
    res = writeLastUpdateVariable(ctx, tl);
    if(res == UA_STATUSCODE_GOOD)
        res = setManagedAppMethodCallbacks(ctx, &tl->objectId,
                                           trustListMethods,
                                           METHODS_SIZE(trustListMethods));
    if(res == UA_STATUSCODE_GOOD)
        res = UA_GDSTrustList_start(tl, ctx->activityTimeout);
    return res;
}

/* Add the CertificateGroups of the application and serve their TrustLists.
 * The caller stops the TrustLists and removes the Object if this fails. */
static UA_StatusCode
addCertificateGroupNodes(UA_GDSReceiverContext *ctx,
                         UA_GDSManagedApplication *ma) {
    UA_Server *server = ctx->drv.server;
    UA_ManagedApplication *app = &ma->app;
    UA_NodeId folderId;
    UA_StatusCode res =
        findChild(server, &app->nodeId, 1, &certificateGroupsName, &folderId);
    if(res != UA_STATUSCODE_GOOD)
        return res;
    size_t groupsSize = certificateGroupsSize(app);
    ma->certificateGroupIds = (UA_NodeId*)
        UA_Array_new(groupsSize, &UA_TYPES[UA_TYPES_NODEID]);
    if(!ma->certificateGroupIds)
        res = UA_STATUSCODE_BADOUTOFMEMORY;
    for(size_t i = 0; res == UA_STATUSCODE_GOOD && i < groupsSize; i++) {
        UA_ManagedCertificateGroup group = getManagedCertificateGroup(app, i);
        UA_NodeId *groupId = &ma->certificateGroupIds[i];
        res = addCertificateGroupNode(server, app, &folderId, &group, groupId);
        if(res == UA_STATUSCODE_GOOD)
            res = writeCertificateGroupProperties(server, groupId, &group);
        UA_GDSTrustList *tl = NULL;
        if(res == UA_STATUSCODE_GOOD) {
            tl = UA_GDSReceiver_newTrustList(ctx, &app->nodeId, groupId);
            if(!tl)
                res = UA_STATUSCODE_BADOUTOFMEMORY;
        }
        if(res == UA_STATUSCODE_GOOD)
            res = startTrustList(ctx, tl);
    }
    UA_NodeId_clear(&folderId);
    return res;
}

/* The index of the CertificateGroup of the application with the NodeId (see
 * getManagedCertificateGroup). A null CertificateGroupId selects the
 * DefaultApplicationGroup (Part 12, 7.10.10). Returns false for another
 * NodeId. */
static UA_Boolean
findCertificateGroup(const UA_GDSManagedApplication *ma,
                     const UA_NodeId *certificateGroupId, size_t *index) {
    *index = 0;
    if(UA_NodeId_isNull(certificateGroupId))
        return true;
    if(!ma->certificateGroupIds)
        return false;
    size_t groupsSize = certificateGroupsSize(&ma->app);
    for(; *index < groupsSize; (*index)++) {
        if(UA_NodeId_equal(&ma->certificateGroupIds[*index], certificateGroupId))
            return true;
    }
    return false;
}

UA_StatusCode
UA_GDSManagedApplication_getCertificateGroupInfo(UA_GDSReceiverContext *ctx,
                                                 const UA_NodeId *configurationId,
                                                 const UA_NodeId *certificateGroupId,
                                                 UA_GDSCertificateGroupInfo *info) {
    UA_GDSManagedApplication *ma = findManagedApplication(ctx, configurationId);
    size_t groupIndex;
    if(!ma || UA_NodeId_isNull(certificateGroupId) ||
       !findCertificateGroup(ma, certificateGroupId, &groupIndex))
        return UA_STATUSCODE_BADINTERNALERROR;
    const UA_ManagedApplication *app = &ma->app;
    info->group = getManagedCertificateGroup(app, groupIndex);
    info->writable = (app->applyChanges != NULL);
    info->receiverHoldsKeys = false; /* The application keeps its keys */
    info->maxTrustListSize = app->maxTrustListSize;
    info->privateKeyFormatsSize = app->supportedPrivateKeyFormatsSize;
    info->privateKeyFormats = app->supportedPrivateKeyFormats;
    info->hasTrustList = (app->getTrustList != NULL);
    info->application = ma;
    return UA_STATUSCODE_GOOD;
}

/* The lists of a TrustListDataType with their masks */
#define TRUSTLIST_LISTS 4

static void
getLists(UA_TrustListDataType *trustList, UA_UInt32 masks[TRUSTLIST_LISTS],
         UA_ByteString **lists[TRUSTLIST_LISTS],
         size_t *sizes[TRUSTLIST_LISTS]) {
    masks[0] = UA_TRUSTLISTMASKS_TRUSTEDCERTIFICATES;
    lists[0] = &trustList->trustedCertificates;
    sizes[0] = &trustList->trustedCertificatesSize;
    masks[1] = UA_TRUSTLISTMASKS_TRUSTEDCRLS;
    lists[1] = &trustList->trustedCrls;
    sizes[1] = &trustList->trustedCrlsSize;
    masks[2] = UA_TRUSTLISTMASKS_ISSUERCERTIFICATES;
    lists[2] = &trustList->issuerCertificates;
    sizes[2] = &trustList->issuerCertificatesSize;
    masks[3] = UA_TRUSTLISTMASKS_ISSUERCRLS;
    lists[3] = &trustList->issuerCrls;
    sizes[3] = &trustList->issuerCrlsSize;
}

UA_StatusCode
UA_GDSManagedApplication_getTrustList(UA_Server *server,
                                      UA_GDSManagedApplication *ma,
                                      const UA_ManagedCertificateGroup *group,
                                      UA_TrustListDataType *trustList) {
    const UA_ManagedApplication *app = &ma->app;
    if(!app->getTrustList)
        return UA_STATUSCODE_BADNOTSUPPORTED;
    UA_UInt32 specifiedLists = trustList->specifiedLists;
    ma->callbacksRunning++;
    UA_StatusCode res = app->getTrustList(server, &app->nodeId, app->context,
                                          &group->browseName, trustList);
    ma->callbacksRunning--;
    if(res != UA_STATUSCODE_GOOD)
        return res;

    /* Remove the lists that were not requested (Part 12, 7.8.2.3) */
    UA_UInt32 masks[TRUSTLIST_LISTS];
    UA_ByteString **lists[TRUSTLIST_LISTS];
    size_t *sizes[TRUSTLIST_LISTS];
    getLists(trustList, masks, lists, sizes);
    for(size_t i = 0; i < TRUSTLIST_LISTS; i++) {
        if(specifiedLists & masks[i])
            continue;
        UA_Array_delete(*lists[i], *sizes[i], &UA_TYPES[UA_TYPES_BYTESTRING]);
        *lists[i] = NULL;
        *sizes[i] = 0;
    }
    trustList->specifiedLists &= specifiedLists;
    return UA_STATUSCODE_GOOD;
}

UA_Boolean
UA_GDSCertificateGroupInfo_hasApplicationPurpose(
    const UA_GDSCertificateGroupInfo *info, UA_Server *server) {
    const UA_NodeId applicationType = UA_NS0ID(APPLICATIONCERTIFICATETYPE);
    UA_NodeId purpose;
    if(!getGroupPurpose(server, &info->group, &purpose))
        return false;
    UA_Boolean result = UA_NodeId_equal(&purpose, &applicationType);
    UA_NodeId_clear(&purpose);
    return result;
}

UA_Boolean
UA_GDSReceiver_hasCertificateType(const UA_ManagedCertificateGroup *group,
                                  const UA_NodeId *certificateTypeId) {
    for(size_t i = 0; i < group->certificateTypesSize; i++) {
        if(UA_NodeId_equal(&group->certificateTypes[i], certificateTypeId))
            return true;
    }
    return false;
}

/* UpdateCertificate of a managed application (Part 12, 7.10.5). The
 * certificate is staged until ApplyChanges. */
static UA_GDSRECEIVER_METHODCALLBACK(managedAppUpdateCertificateAction) {
    UA_StatusCode res = UA_GDSReceiver_checkSecurityMode(server, sessionId);
    if(res != UA_STATUSCODE_GOOD)
        return res;
    res = checkGDSMethodArguments(inputSize, 6, outputSize, 1);
    if(res != UA_STATUSCODE_GOOD)
        return res;
    if(!UA_Variant_hasScalarType(&input[0], &UA_TYPES[UA_TYPES_NODEID]) ||
       !UA_Variant_hasScalarType(&input[1], &UA_TYPES[UA_TYPES_NODEID]) ||
       !UA_Variant_hasScalarType(&input[2], &UA_TYPES[UA_TYPES_BYTESTRING]) ||
       !UA_Variant_hasArrayType(&input[3], &UA_TYPES[UA_TYPES_BYTESTRING]) ||
       !UA_Variant_hasScalarType(&input[4], &UA_TYPES[UA_TYPES_STRING]) ||
       !UA_Variant_hasScalarType(&input[5], &UA_TYPES[UA_TYPES_BYTESTRING]))
        return UA_STATUSCODE_BADTYPEMISMATCH;
    const UA_NodeId *certificateGroupId = (const UA_NodeId*)input[0].data;
    const UA_NodeId *certificateTypeId = (const UA_NodeId*)input[1].data;

    /* Another Object of the type that the receiver does not manage */
    UA_GDSReceiverContext *ctx = (UA_GDSReceiverContext*)methodContext;
    UA_GDSManagedApplication *ma = findServedManagedApplication(ctx, objectId);
    if(!ma || !ma->certificateGroupIds)
        return UA_STATUSCODE_BADNOTIMPLEMENTED;

    /* The TrustList of the CertificateGroup of the application */
    size_t groupIndex;
    UA_GDSTrustList *tl = NULL;
    if(findCertificateGroup(ma, certificateGroupId, &groupIndex))
        tl = UA_GDSReceiver_findTrustList(ctx, objectId,
                                          &ma->certificateGroupIds[groupIndex]);
    if(!tl)
        return UA_STATUSCODE_BADINVALIDARGUMENT;

    res = UA_GDSReceiver_stageCertificateUpdate(
        ctx, tl, sessionId, certificateTypeId,
        (const UA_ByteString*)input[2].data, input[3].arrayLength,
        (const UA_ByteString*)input[3].data, (const UA_String*)input[4].data,
        (const UA_ByteString*)input[5].data);
    if(res != UA_STATUSCODE_GOOD)
        return res;

    /* ApplyChanges is required */
    UA_Boolean applyChangesRequired = true;
    return UA_Variant_setScalarCopy(output, &applyChangesRequired,
                                    &UA_TYPES[UA_TYPES_BOOLEAN]);
}

/* CreateSigningRequest of a managed application (Part 12, 7.10.10) */
static UA_GDSRECEIVER_METHODCALLBACK(managedAppCreateSigningRequestAction) {
    UA_StatusCode res = UA_GDSReceiver_checkSecurityMode(server, sessionId);
    if(res != UA_STATUSCODE_GOOD)
        return res;
    res = checkGDSMethodArguments(inputSize, 5, outputSize, 1);
    if(res != UA_STATUSCODE_GOOD)
        return res;
    if(!UA_Variant_hasScalarType(&input[0], &UA_TYPES[UA_TYPES_NODEID]) ||
       !UA_Variant_hasScalarType(&input[1], &UA_TYPES[UA_TYPES_NODEID]) ||
       !UA_Variant_hasScalarType(&input[2], &UA_TYPES[UA_TYPES_STRING]) ||
       !UA_Variant_hasScalarType(&input[3], &UA_TYPES[UA_TYPES_BOOLEAN]) ||
       !UA_Variant_hasScalarType(&input[4], &UA_TYPES[UA_TYPES_BYTESTRING]))
        return UA_STATUSCODE_BADTYPEMISMATCH;
    const UA_NodeId *certificateGroupId = (const UA_NodeId*)input[0].data;
    const UA_NodeId *certificateTypeId = (const UA_NodeId*)input[1].data;
    const UA_String *subjectName = (const UA_String*)input[2].data;
    UA_Boolean regeneratePrivateKey = *(const UA_Boolean*)input[3].data;
    const UA_ByteString *nonce = (const UA_ByteString*)input[4].data;

    /* Another Object of the type that the receiver does not manage */
    UA_GDSReceiverContext *ctx = (UA_GDSReceiverContext*)methodContext;
    UA_GDSManagedApplication *ma = findServedManagedApplication(ctx, objectId);
    if(!ma)
        return UA_STATUSCODE_BADNOTIMPLEMENTED;
    UA_ManagedApplication *app = &ma->app;
    if(!app->createSigningRequest)
        return UA_STATUSCODE_BADNOTSUPPORTED;

    /* The CertificateType is one of the CertificateGroup. A CertificateGroup
     * without CertificateTypes has no certificates. */
    size_t groupIndex;
    if(!findCertificateGroup(ma, certificateGroupId, &groupIndex))
        return UA_STATUSCODE_BADINVALIDARGUMENT;
    UA_ManagedCertificateGroup group =
        getManagedCertificateGroup(app, groupIndex);
    if(!UA_GDSReceiver_hasCertificateType(&group, certificateTypeId))
        return UA_STATUSCODE_BADINVALIDARGUMENT;

    /* The Nonce has at least 32 bytes if a new private key is created. The
     * callback gets only a Nonce of at least 32 bytes. */
    if(regeneratePrivateKey && nonce->length < 32)
        return UA_STATUSCODE_BADINVALIDARGUMENT;

    /* Bad_TransactionPending if a transaction is active for another Session.
     * The transaction is shared with the ServerConfiguration and the other
     * applications. */
    UA_GDSTransaction *transaction = &ctx->transaction;
    if(transaction->applyChangesQueued)
        return UA_STATUSCODE_BADTRANSACTIONPENDING;
    if(transaction->state != UA_GDSTRANSACTIONSTATE_FRESH &&
       (!sessionId || !UA_NodeId_equal(&transaction->sessionId, sessionId)))
        return UA_STATUSCODE_BADTRANSACTIONPENDING;

    UA_ByteString *csr = UA_ByteString_new();
    if(!csr)
        return UA_STATUSCODE_BADOUTOFMEMORY;
    ma->callbacksRunning++;
    res = app->createSigningRequest(server, &app->nodeId, app->context,
                                    &group.browseName, certificateTypeId,
                                    subjectName->length > 0 ?
                                    subjectName : NULL,
                                    regeneratePrivateKey,
                                    nonce->length >= 32 ? nonce : NULL, csr);
    ma->callbacksRunning--;
    if(res != UA_STATUSCODE_GOOD) {
        UA_ByteString_delete(csr);
        return res;
    }
    UA_Variant_setScalar(output, csr, &UA_TYPES[UA_TYPES_BYTESTRING]);
    return UA_STATUSCODE_GOOD;
}

/* Remove the certificates of other CertificateTypes than the ones of the
 * CertificateGroup. Returns the number of the remaining certificates at the
 * start of the arrays. The other entries are empty. */
static size_t
keepGroupCertificates(const UA_ManagedCertificateGroup *group, size_t size,
                      UA_NodeId *certificateTypeIds,
                      UA_ByteString *certificates) {
    size_t kept = 0;
    for(size_t i = 0; i < size; i++) {
        if(!UA_GDSReceiver_hasCertificateType(group, &certificateTypeIds[i])) {
            UA_NodeId_clear(&certificateTypeIds[i]);
            UA_ByteString_clear(&certificates[i]);
            continue;
        }
        if(kept < i) {
            certificateTypeIds[kept] = certificateTypeIds[i];
            UA_NodeId_init(&certificateTypeIds[i]);
            certificates[kept] = certificates[i];
            UA_ByteString_init(&certificates[i]);
        }
        kept++;
    }
    return kept;
}

/* Move the array into the output. An empty array stays an array. */
static void
setArrayOutput(UA_Variant *output, void *data, size_t size,
               const UA_DataType *type) {
    if(size == 0) {
        UA_Array_delete(data, 0, type);
        data = UA_EMPTY_ARRAY_SENTINEL;
    }
    UA_Variant_setArray(output, data, size, type);
}

/* GetCertificates of a managed application (Part 12, 7.10.8). It returns
 * only the certificates of the CertificateTypes of the CertificateGroup. A
 * CertificateGroup without CertificateTypes has no certificates. */
static UA_GDSRECEIVER_METHODCALLBACK(managedAppGetCertificatesAction) {
    UA_StatusCode res = UA_GDSReceiver_checkSecurityMode(server, sessionId);
    if(res != UA_STATUSCODE_GOOD)
        return res;
    res = checkGDSMethodArguments(inputSize, 1, outputSize, 2);
    if(res != UA_STATUSCODE_GOOD)
        return res;
    if(!UA_Variant_hasScalarType(&input[0], &UA_TYPES[UA_TYPES_NODEID]))
        return UA_STATUSCODE_BADTYPEMISMATCH;
    const UA_NodeId *certificateGroupId = (const UA_NodeId*)input[0].data;

    /* Another Object of the type that the receiver does not manage */
    UA_GDSReceiverContext *ctx = (UA_GDSReceiverContext*)methodContext;
    UA_GDSManagedApplication *ma = findServedManagedApplication(ctx, objectId);
    if(!ma || !ma->certificateGroupIds)
        return UA_STATUSCODE_BADNOTIMPLEMENTED;
    UA_ManagedApplication *app = &ma->app;
    size_t groupIndex;
    if(!findCertificateGroup(ma, certificateGroupId, &groupIndex))
        return UA_STATUSCODE_BADINVALIDARGUMENT;
    UA_ManagedCertificateGroup group =
        getManagedCertificateGroup(app, groupIndex);

    size_t size = 0;
    UA_NodeId *certificateTypeIds = NULL;
    UA_ByteString *certificates = NULL;
    if(group.certificateTypesSize > 0) {
        if(!app->getCertificates)
            return UA_STATUSCODE_BADNOTSUPPORTED;
        ma->callbacksRunning++;
        res = app->getCertificates(server, &app->nodeId, app->context,
                                   &group.browseName, &size,
                                   &certificateTypeIds, &certificates);
        ma->callbacksRunning--;
        if(res == UA_STATUSCODE_GOOD && size > 0 &&
           (!certificateTypeIds || !certificates))
            res = UA_STATUSCODE_BADINTERNALERROR;
        if(res != UA_STATUSCODE_GOOD) {
            if(certificateTypeIds)
                UA_Array_delete(certificateTypeIds, size,
                                &UA_TYPES[UA_TYPES_NODEID]);
            if(certificates)
                UA_Array_delete(certificates, size,
                                &UA_TYPES[UA_TYPES_BYTESTRING]);
            return res;
        }
        size = keepGroupCertificates(&group, size, certificateTypeIds,
                                     certificates);
    }
    setArrayOutput(&output[0], certificateTypeIds, size,
                   &UA_TYPES[UA_TYPES_NODEID]);
    setArrayOutput(&output[1], certificates, size,
                   &UA_TYPES[UA_TYPES_BYTESTRING]);
    return UA_STATUSCODE_GOOD;
}

/* GetRejectedList of a managed application (Part 12, 7.10.12). The list is
 * empty without the getRejectedList callback. */
static UA_GDSRECEIVER_METHODCALLBACK(managedAppGetRejectedListAction) {
    UA_StatusCode res = UA_GDSReceiver_checkSecurityMode(server, sessionId);
    if(res != UA_STATUSCODE_GOOD)
        return res;
    res = checkGDSMethodArguments(inputSize, 0, outputSize, 1);
    if(res != UA_STATUSCODE_GOOD)
        return res;
    /* Another Object of the type that the receiver does not manage */
    UA_GDSReceiverContext *ctx = (UA_GDSReceiverContext*)methodContext;
    UA_GDSManagedApplication *ma = findServedManagedApplication(ctx, objectId);
    if(!ma)
        return UA_STATUSCODE_BADNOTIMPLEMENTED;
    UA_ManagedApplication *app = &ma->app;
    size_t size = 0;
    UA_ByteString *rejectedList = NULL;
    if(app->getRejectedList) {
        ma->callbacksRunning++;
        res = app->getRejectedList(server, &app->nodeId, app->context, &size,
                                   &rejectedList);
        ma->callbacksRunning--;
        if(res == UA_STATUSCODE_GOOD && size > 0 && !rejectedList)
            res = UA_STATUSCODE_BADINTERNALERROR;
        if(res != UA_STATUSCODE_GOOD) {
            if(rejectedList)
                UA_Array_delete(rejectedList, size,
                                &UA_TYPES[UA_TYPES_BYTESTRING]);
            return res;
        }
    }
    setArrayOutput(&output[0], rejectedList, size,
                   &UA_TYPES[UA_TYPES_BYTESTRING]);
    return UA_STATUSCODE_GOOD;
}

/* ApplyChanges of a managed application (Part 12, 7.10.9). It applies the
 * transaction of its Session if the transaction belongs to the Object. */
static UA_GDSRECEIVER_METHODCALLBACK(managedAppApplyChangesAction) {
    UA_StatusCode res = UA_GDSReceiver_checkSecurityMode(server, sessionId);
    if(res != UA_STATUSCODE_GOOD)
        return res;
    res = checkGDSMethodArguments(inputSize, 0, outputSize, 0);
    if(res != UA_STATUSCODE_GOOD)
        return res;
    /* Another Object of the type that the receiver does not manage */
    UA_GDSReceiverContext *ctx = (UA_GDSReceiverContext*)methodContext;
    UA_GDSManagedApplication *ma = findServedManagedApplication(ctx, objectId);
    if(!ma)
        return UA_STATUSCODE_BADNOTIMPLEMENTED;
    return UA_GDSReceiver_applyChangesForSession(ctx, &ma->app.nodeId,
                                                 sessionId);
}

UA_StatusCode
UA_GDSManagedApplication_applyChanges(UA_GDSReceiverContext *ctx) {
    UA_GDSTransaction *transaction = &ctx->transaction;
    UA_GDSManagedApplication *ma =
        findManagedApplication(ctx, &transaction->configurationId);
    UA_ManagedApplication *app = ma ? &ma->app : NULL;
    size_t trustListsSize = transaction->certGroupSize;
    size_t certificatesSize = transaction->certificateInfosSize;
    UA_ManagedApplicationTrustList *trustLists = NULL;
    UA_GDSTrustList **tls = NULL;
    UA_ManagedApplicationCertificate *certificates = NULL;
    UA_StatusCode res = UA_STATUSCODE_GOOD;
    if(!app) {
        res = UA_STATUSCODE_BADINTERNALERROR;
        goto cleanup;
    }
    if(!app->applyChanges) {
        res = UA_STATUSCODE_BADNOTSUPPORTED;
        goto cleanup;
    }
    if(trustListsSize > 0) {
        trustLists = (UA_ManagedApplicationTrustList*)
            UA_calloc(trustListsSize, sizeof(UA_ManagedApplicationTrustList));
        tls = (UA_GDSTrustList**)UA_calloc(trustListsSize, sizeof(void*));
        if(!trustLists || !tls) {
            res = UA_STATUSCODE_BADOUTOFMEMORY;
            goto cleanup;
        }
    }
    if(certificatesSize > 0) {
        certificates = (UA_ManagedApplicationCertificate*)
            UA_calloc(certificatesSize, sizeof(UA_ManagedApplicationCertificate));
        if(!certificates) {
            res = UA_STATUSCODE_BADOUTOFMEMORY;
            goto cleanup;
        }
    }

    /* The complete staged TrustList of each changed CertificateGroup. The
     * BrowseNames point into the description. */
    for(size_t i = 0; i < trustListsSize; i++) {
        UA_CertificateGroup *staged = &transaction->certGroups[i];
        tls[i] = UA_GDSReceiver_findTrustList(ctx, &transaction->configurationId,
                                              &staged->certificateGroupId);
        size_t groupIndex;
        if(!tls[i] ||
           !findCertificateGroup(ma, &staged->certificateGroupId, &groupIndex)) {
            res = UA_STATUSCODE_BADINTERNALERROR;
            goto cleanup;
        }
        trustLists[i].certificateGroup =
            getManagedCertificateGroup(app, groupIndex).browseName;
        trustLists[i].trustList.specifiedLists = UA_TRUSTLISTMASKS_ALL;
        res = staged->getTrustList(staged, &trustLists[i].trustList);
        if(res != UA_STATUSCODE_GOOD)
            goto cleanup;
    }

    /* The staged certificates. They point into the transaction. */
    for(size_t i = 0; i < certificatesSize; i++) {
        UA_GDSCertificateInfo *info = &transaction->certificateInfos[i];
        size_t groupIndex;
        if(!findCertificateGroup(ma, &info->certificateGroup, &groupIndex)) {
            res = UA_STATUSCODE_BADINTERNALERROR;
            goto cleanup;
        }
        UA_ManagedApplicationCertificate *c = &certificates[i];
        c->certificateGroup =
            getManagedCertificateGroup(app, groupIndex).browseName;
        c->certificateTypeId = info->certificateType;
        c->certificate = info->certificate;
        c->issuerCertificatesSize = info->issuerCertificatesSize;
        c->issuerCertificates = info->issuerCertificates;
        c->privateKeyFormat = info->privateKeyFormat;
        c->privateKey = info->privateKey;
    }

    UA_ManagedApplicationChanges changes;
    memset(&changes, 0, sizeof(UA_ManagedApplicationChanges));
    changes.trustListsSize = trustListsSize;
    changes.trustLists = trustLists;
    changes.certificatesSize = certificatesSize;
    changes.certificates = certificates;
    ma->callbacksRunning++;
    res = app->applyChanges(ctx->drv.server, &app->nodeId, app->context,
                            &changes);
    ma->callbacksRunning--;
    if(res == UA_STATUSCODE_GOOD) {
        UA_UtcTime now = UA_DateTime_now();
        for(size_t i = 0; i < trustListsSize; i++) {
            tls[i]->lastUpdateTime = now;
            writeLastUpdateVariable(ctx, tls[i]);
        }
    }

 cleanup:
    if(trustLists) {
        for(size_t i = 0; i < trustListsSize; i++)
            UA_TrustListDataType_clear(&trustLists[i].trustList);
    }
    UA_free(trustLists);
    UA_free(tls);
    UA_free(certificates);
    UA_GDSTransaction_clear(transaction);
    return res;
}

#ifdef UA_ENABLE_RBAC
/* The Methods of the FileType that the TrustLists reference */
static const UA_QualifiedName fileTypeMethodNames[] = {
    {0, UA_STRING_STATIC("Open")},
    {0, UA_STRING_STATIC("Close")},
    {0, UA_STRING_STATIC("Read")},
    {0, UA_STRING_STATIC("Write")},
    {0, UA_STRING_STATIC("GetPosition")},
    {0, UA_STRING_STATIC("SetPosition")}
};

/* Restrict the Object of the application like the ServerConfiguration (see
 * initGDSRolePermissions). The Methods are the ones that the Objects
 * reference: the shared Methods of the types, or their copies with
 * copyMethodsOnInstances. */
static UA_StatusCode
setRolePermissions(UA_GDSReceiverContext *ctx, UA_GDSManagedApplication *ma) {
    UA_Server *server = ctx->drv.server;
    const UA_NodeId *appId = &ma->app.nodeId;
    const size_t groupsSize = certificateGroupsSize(&ma->app);
    const size_t appMethodsSize = METHODS_SIZE(managedApplicationMethods);
    const size_t fileMethodsSize = METHODS_SIZE(fileTypeMethodNames);
    const size_t trustListMethodsSize =
        METHODS_SIZE(trustListMethods) + fileMethodsSize;

    /* The Object, its Methods and the CertificateGroups Folder */
    const size_t publicVisibleSize = appMethodsSize + 2;
    const size_t callObjectsSize = groupsSize + 1;
    const size_t methodsSize = appMethodsSize + groupsSize * trustListMethodsSize;
    const UA_DataType *type = &UA_TYPES[UA_TYPES_NODEID];
    UA_NodeId *publicVisible = (UA_NodeId*)UA_Array_new(publicVisibleSize, type);
    UA_NodeId *subtrees = (UA_NodeId*)UA_Array_new(groupsSize, type);
    UA_NodeId *callObjects = (UA_NodeId*)UA_Array_new(callObjectsSize, type);
    UA_NodeId *methods = (UA_NodeId*)UA_Array_new(methodsSize, type);
    UA_StatusCode res = UA_STATUSCODE_GOOD;
    if(!publicVisible || !subtrees || !callObjects || !methods)
        res = UA_STATUSCODE_BADOUTOFMEMORY;

    if(res == UA_STATUSCODE_GOOD)
        res = UA_NodeId_copy(appId, &publicVisible[0]);
    for(size_t i = 0; res == UA_STATUSCODE_GOOD && i < appMethodsSize; i++) {
        res = findChild(server, appId, 1, &managedApplicationMethods[i].browseName,
                        &publicVisible[1 + i]);
        if(res == UA_STATUSCODE_GOOD)
            res = UA_NodeId_copy(&publicVisible[1 + i], &methods[i]);
    }
    if(res == UA_STATUSCODE_GOOD)
        res = findChild(server, appId, 1, &certificateGroupsName,
                        &publicVisible[publicVisibleSize - 1]);

    /* The CertificateGroups, the TrustLists and their Methods */
    if(res == UA_STATUSCODE_GOOD)
        res = UA_NodeId_copy(appId, &callObjects[0]);
    UA_NodeId *method = &methods[appMethodsSize];
    for(size_t i = 0; res == UA_STATUSCODE_GOOD && i < groupsSize; i++) {
        const UA_NodeId *groupId = &ma->certificateGroupIds[i];
        UA_GDSTrustList *tl = UA_GDSReceiver_findTrustList(ctx, appId, groupId);
        if(!tl) {
            res = UA_STATUSCODE_BADINTERNALERROR;
            break;
        }
        res = UA_NodeId_copy(groupId, &subtrees[i]);
        if(res == UA_STATUSCODE_GOOD)
            res = UA_NodeId_copy(&tl->objectId, &callObjects[1 + i]);
        for(size_t j = 0; res == UA_STATUSCODE_GOOD &&
                j < METHODS_SIZE(trustListMethods); j++)
            res = findChild(server, &tl->objectId, 1,
                            &trustListMethods[j].browseName, method++);
        for(size_t j = 0; res == UA_STATUSCODE_GOOD && j < fileMethodsSize; j++)
            res = findChild(server, &tl->objectId, 1, &fileTypeMethodNames[j],
                            method++);
    }

    if(res == UA_STATUSCODE_GOOD)
        res = UA_GDSReceiver_setRolePermissions(server,
                                                publicVisibleSize, publicVisible,
                                                groupsSize, subtrees,
                                                callObjectsSize, callObjects,
                                                methodsSize, methods);

    UA_Array_delete(publicVisible, publicVisibleSize, type);
    UA_Array_delete(subtrees, groupsSize, type);
    UA_Array_delete(callObjects, callObjectsSize, type);
    UA_Array_delete(methods, methodsSize, type);
    return res;
}
#endif

/* Called with the receiver as current owner */
static UA_StatusCode
addManagedApplicationNodeOwned(UA_GDSReceiverContext *ctx,
                               UA_GDSManagedApplication *ma) {
    UA_Server *server = ctx->drv.server;
    UA_ManagedApplication *app = &ma->app;
    UA_ObjectAttributes attr = UA_ObjectAttributes_default;
    attr.displayName.text = app->browseName.name;
    UA_StatusCode res =
        UA_Server_addObjectNode(server, app->nodeId,
                                UA_NS0ID(MANAGEDAPPLICATIONS),
                                UA_NS0ID(ORGANIZES), app->browseName,
                                UA_NS0ID(APPLICATIONCONFIGURATIONTYPE), attr,
                                NULL, NULL);
    if(res != UA_STATUSCODE_GOOD)
        return res;

    res = writeProperties(server, app);
    if(res == UA_STATUSCODE_GOOD)
        res = addCertificateGroupNodes(ctx, ma);
    if(res == UA_STATUSCODE_GOOD)
        res = setManagedAppMethodCallbacks(
            ctx, &app->nodeId, managedApplicationMethods,
            METHODS_SIZE(managedApplicationMethods));
    if(res != UA_STATUSCODE_GOOD) {
        clearCertificateGroups(ctx, ma);
        UA_Server_deleteNode(server, app->nodeId, true);
    }
    return res;
}

/* Add the Object of the application to the ManagedApplications Folder. The
 * receiver owns the Object, its CertificateGroups and the children of their
 * types. */
static UA_StatusCode
addManagedApplicationNode(UA_GDSReceiverContext *ctx,
                          UA_GDSManagedApplication *ma) {
    UA_Server *server = ctx->drv.server;
    if(!certificateTypesValid(server, &ma->app))
        return UA_STATUSCODE_BADINVALIDARGUMENT;

    UA_StatusCode res;
    UA_DRIVER_WITH_OWNER(server, &ctx->drv, res,
                         addManagedApplicationNodeOwned(ctx, ma));
    if(res != UA_STATUSCODE_GOOD)
        return res;
#ifdef UA_ENABLE_RBAC
    /* Like for the ServerConfiguration, the AccessControl plugin can restrict
     * the methods as well. So a failure is only logged. */
    res = setRolePermissions(ctx, ma);
    if(res != UA_STATUSCODE_GOOD) {
        UA_ServerConfig *sc = UA_Server_getConfig(server);
        UA_LOG_WARNING(sc->logging, UA_LOGCATEGORY_SERVER,
                       "Could not restrict the PushManagement methods of the "
                       "managed application %N to the SecurityAdmin role "
                       "(%s). Only the AccessControl restricts them.",
                       ma->app.nodeId, UA_StatusCode_name(res));
    }
#endif
    ma->nodeAdded = true;
    return UA_STATUSCODE_GOOD;
}

/* Remove the Object with its CertificateGroups if the receiver added it and
 * still owns it. The file transfer drivers of the TrustLists are freed first.
 * The receiver gets the nodes that they used back. */
static void
removeManagedApplicationNode(UA_GDSReceiverContext *ctx,
                             UA_GDSManagedApplication *ma) {
    if(!ma->nodeAdded)
        return;
    ma->nodeAdded = false;
    /* The transaction of the application ends without changes */
    if(UA_NodeId_equal(&ctx->transaction.configurationId, &ma->app.nodeId))
        UA_GDSTransaction_clear(&ctx->transaction);
    clearCertificateGroups(ctx, ma);
    UA_Server *server = ctx->drv.server;
    UA_StatusCode res = driverDeleteNode(&ctx->drv, ma->app.nodeId);
    if(res != UA_STATUSCODE_GOOD) {
        UA_ServerConfig *sc = UA_Server_getConfig(server);
        UA_LOG_WARNING(sc->logging, UA_LOGCATEGORY_SERVER,
                       "Could not remove the managed application %N (%s)",
                       ma->app.nodeId, UA_StatusCode_name(res));
    }
}

/* An application added before the receiver was attached to a server has
 * unchecked CertificateTypes */
void
UA_GDSReceiver_addManagedApplicationNodes(UA_GDSReceiverContext *ctx) {
    UA_Server *server = ctx->drv.server;
    UA_GDSManagedApplication *ma;
    LIST_FOREACH(ma, &ctx->managedApplications, pointers) {
        UA_StatusCode res = UA_STATUSCODE_BADINVALIDARGUMENT;
        if(certificateTypesValid(server, &ma->app))
            res = addManagedApplicationNode(ctx, ma);
        if(res != UA_STATUSCODE_GOOD) {
            UA_ServerConfig *sc = UA_Server_getConfig(server);
            UA_LOG_ERROR(sc->logging, UA_LOGCATEGORY_SERVER,
                         "Could not add the managed application %N (%s). "
                         "It is left out until the next start.",
                         ma->app.nodeId, UA_StatusCode_name(res));
        }
    }
}

UA_StatusCode
UA_GDSReceiver_removeManagedApplicationNodes(UA_GDSReceiverContext *ctx) {
    UA_GDSManagedApplication *ma;
    LIST_FOREACH(ma, &ctx->managedApplications, pointers)
        removeManagedApplicationNode(ctx, ma);
    return restoreTypeMethodCallbacks(ctx);
}

/* A receiver that is not attached to a server is not shared yet and needs no
 * lock. Returns the locked EventLoop or NULL. */
static UA_EventLoop *
lockReceiver(UA_GDSReceiver *receiver) {
    if(!receiver->drv.server)
        return NULL;
    UA_EventLoop *el = UA_Server_getConfig(receiver->drv.server)->eventLoop;
    if(el)
        el->lock(el);
    return el;
}

static void
unlockReceiver(UA_EventLoop *el) {
    if(el)
        el->unlock(el);
}

static UA_StatusCode
addManagedApplicationLocked(UA_GDSReceiverContext *ctx,
                            const UA_ManagedApplication *app,
                            UA_NodeId *outNodeId) {
    /* The CertificateTypes need the type hierarchy of the server. Without a
     * server, the start checks them. */
    if(ctx->drv.server && !certificateTypesValid(ctx->drv.server, app))
        return UA_STATUSCODE_BADINVALIDARGUMENT;

    UA_GDSManagedApplication *ma = (UA_GDSManagedApplication*)
        UA_calloc(1, sizeof(UA_GDSManagedApplication));
    if(!ma)
        return UA_STATUSCODE_BADOUTOFMEMORY;
    UA_StatusCode res = ManagedApplication_copy(app, &ma->app);
    if(res != UA_STATUSCODE_GOOD) {
        UA_free(ma);
        return res;
    }

    /* The nodestore gives a new NodeId to a numeric NodeId with the identifier
     * 0 in each namespace. The receiver must know the NodeId of the Object, so
     * it sets a random NodeId first. A numeric NodeId keeps its namespace. */
    UA_NodeId *nodeId = &ma->app.nodeId;
    if(UA_NodeId_isNull(nodeId))
        *nodeId = UA_NODEID_GUID(1, UA_Guid_random());
    else if(nodeId->identifierType == UA_NODEIDTYPE_NUMERIC &&
            nodeId->identifier.numeric == 0)
        *nodeId = UA_NODEID_GUID(nodeId->namespaceIndex, UA_Guid_random());
    if(findManagedApplication(ctx, &ma->app.nodeId)) {
        freeManagedApplication(ma);
        return UA_STATUSCODE_BADNODEIDEXISTS;
    }

    /* The started receiver adds the Object right away. The TrustLists find
     * the application in the list when they start. */
    LIST_INSERT_HEAD(&ctx->managedApplications, ma, pointers);
    if(ctx->initialized)
        res = addManagedApplicationNode(ctx, ma);
    if(res == UA_STATUSCODE_GOOD && outNodeId) {
        res = UA_NodeId_copy(&ma->app.nodeId, outNodeId);
        if(res != UA_STATUSCODE_GOOD)
            removeManagedApplicationNode(ctx, ma);
    }
    if(res != UA_STATUSCODE_GOOD) {
        LIST_REMOVE(ma, pointers);
        freeManagedApplication(ma);
    }
    return res;
}

UA_StatusCode
UA_GDSReceiver_addManagedApplication(UA_GDSReceiver *receiver,
                                     const UA_ManagedApplication *app,
                                     UA_NodeId *outNodeId) {
    if(!receiver || !app || !ManagedApplication_arraysValid(app))
        return UA_STATUSCODE_BADINVALIDARGUMENT;
    if(app->browseName.name.length == 0)
        return UA_STATUSCODE_BADBROWSENAMEINVALID;
    for(size_t i = 0; i < app->additionalCertificateGroupsSize; i++) {
        if(app->additionalCertificateGroups[i].browseName.name.length == 0)
            return UA_STATUSCODE_BADBROWSENAMEINVALID;
    }
    if(!ManagedApplication_valid(app))
        return UA_STATUSCODE_BADINVALIDARGUMENT;

    UA_EventLoop *el = lockReceiver(receiver);
    UA_StatusCode res =
        addManagedApplicationLocked((UA_GDSReceiverContext*)receiver, app,
                                    outNodeId);
    unlockReceiver(el);
    return res;
}

/* Finishes the removal of an application that removed itself in a callback */
static void
delayedRemoveManagedApplication(void *application, void *context) {
    UA_GDSReceiverContext *ctx = (UA_GDSReceiverContext*)application;
    UA_GDSManagedApplication *ma = (UA_GDSManagedApplication*)context;
    removeManagedApplicationNode(ctx, ma);
    freeManagedApplication(ma);
    UA_assert(ctx->pendingDelayedCallbacks > 0);
    ctx->pendingDelayedCallbacks--;
    if(ctx->pendingDelayedCallbacks == 0 &&
       ctx->drv.state == UA_LIFECYCLESTATE_STOPPING)
        ctx->drv.state = UA_LIFECYCLESTATE_STOPPED;
}

UA_StatusCode
UA_GDSReceiver_removeManagedApplication(UA_GDSReceiver *receiver,
                                        const UA_NodeId nodeId) {
    if(!receiver)
        return UA_STATUSCODE_BADINVALIDARGUMENT;

    UA_GDSReceiverContext *ctx = (UA_GDSReceiverContext*)receiver;
    UA_EventLoop *el = lockReceiver(receiver);
    UA_GDSManagedApplication *ma = findManagedApplication(ctx, &nodeId);
    if(!ma) {
        unlockReceiver(el);
        return UA_STATUSCODE_BADNODEIDUNKNOWN;
    }
    LIST_REMOVE(ma, pointers);
    if(ma->callbacksRunning > 0) {
        /* The callers up the stack still use the application */
        UA_assert(el);
        ma->dc.callback = delayedRemoveManagedApplication;
        ma->dc.application = ctx;
        ma->dc.context = ma;
        ctx->pendingDelayedCallbacks++;
        el->addDelayedCallback(el, &ma->dc);
    } else {
        removeManagedApplicationNode(ctx, ma);
        freeManagedApplication(ma);
    }
    unlockReceiver(el);
    return UA_STATUSCODE_GOOD;
}

UA_StatusCode
UA_GDSReceiver_clearManagedApplications(UA_GDSReceiverContext *ctx) {
    /* The Methods of the types must not keep the receiver as context */
    UA_StatusCode res = restoreTypeMethodCallbacks(ctx);
    if(res != UA_STATUSCODE_GOOD)
        return res;
    UA_GDSManagedApplication *ma, *ma_tmp;
    LIST_FOREACH_SAFE(ma, &ctx->managedApplications, pointers, ma_tmp) {
        LIST_REMOVE(ma, pointers);
        freeManagedApplication(ma);
    }
    return UA_STATUSCODE_GOOD;
}

#endif /* UA_ENABLE_DRIVER_GDS_RECEIVER */
