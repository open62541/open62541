/* This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/.
 *
 *    Copyright 2026 (c) o6 Automation GmbH (Author: Bastian Engel)
 */

#include "gds_receiver_internal.h"

#ifdef UA_ENABLE_DRIVER_GDS_RECEIVER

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
    UA_Array_delete(app->certificateTypes, app->certificateTypesSize,
                    &UA_TYPES[UA_TYPES_NODEID]);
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
    res |= copyArray(src->certificateTypes, src->certificateTypesSize,
                     (void**)&dst->certificateTypes, &dst->certificateTypesSize,
                     &UA_TYPES[UA_TYPES_NODEID]);
    if(res != UA_STATUSCODE_GOOD) {
        ManagedApplication_clear(dst);
        return UA_STATUSCODE_BADOUTOFMEMORY;
    }
    return UA_STATUSCODE_GOOD;
}

/* An array with a size needs data */
static UA_Boolean
ManagedApplication_arraysValid(const UA_ManagedApplication *app) {
    return (app->applicationNamesSize == 0 || app->applicationNames) &&
        (app->serverCapabilitiesSize == 0 || app->serverCapabilities) &&
        (app->supportedPrivateKeyFormatsSize == 0 ||
         app->supportedPrivateKeyFormats) &&
        (app->certificateTypesSize == 0 || app->certificateTypes);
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
 * Table 98 and 99) and of its DefaultApplicationGroup (Part 12, 7.8.3.3) that
 * need no server. addManagedApplicationNode checks the CertificateTypes. */
static UA_Boolean
ManagedApplication_valid(const UA_ManagedApplication *app) {
    if(app->certificateTypesSize == 0)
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

static UA_Boolean
isSubtypeOf(UA_Server *server, const UA_NodeId *typeId,
            const UA_NodeId baseTypeId) {
    UA_BrowseDescription bd;
    UA_BrowseDescription_init(&bd);
    bd.nodeId = *typeId;
    bd.browseDirection = UA_BROWSEDIRECTION_INVERSE;
    bd.referenceTypeId = UA_NS0ID(HASSUBTYPE);
    size_t resultsSize = 0;
    UA_ExpandedNodeId *results = NULL;
    UA_StatusCode res =
        UA_Server_browseRecursive(server, &bd, &resultsSize, &results);
    UA_Boolean found = false;
    for(size_t i = 0; res == UA_STATUSCODE_GOOD && i < resultsSize; i++) {
        if(UA_NodeId_equal(&results[i].nodeId, &baseTypeId)) {
            found = true;
            break;
        }
    }
    UA_Array_delete(results, resultsSize, &UA_TYPES[UA_TYPES_EXPANDEDNODEID]);
    return found;
}

/* The CertificateTypes are subtypes of the ApplicationCertificateType, for a
 * NonUaApplication of the CertificateType (Part 12, 7.8.3.3) */
static UA_Boolean
certificateTypesValid(UA_Server *server, const UA_ManagedApplication *app) {
    const UA_NodeId baseTypeId = app->isNonUaApplication ?
        UA_NS0ID(CERTIFICATETYPE) : UA_NS0ID(APPLICATIONCERTIFICATETYPE);
    for(size_t i = 0; i < app->certificateTypesSize; i++) {
        if(!isSubtypeOf(server, &app->certificateTypes[i], baseTypeId))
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

static void
freeManagedApplication(UA_GDSManagedApplication *ma) {
    ManagedApplication_clear(&ma->app);
    UA_free(ma);
}

/* Write the value of the child at the BrowsePath below the Object */
static UA_StatusCode
writeChildValue(UA_Server *server, const UA_NodeId *nodeId, size_t pathSize,
                const UA_QualifiedName *path, const UA_Variant *value) {
    UA_BrowsePathResult bpr =
        UA_Server_browseSimplifiedBrowsePath(server, *nodeId, pathSize, path);
    UA_StatusCode res = bpr.statusCode;
    if(res == UA_STATUSCODE_GOOD && bpr.targetsSize == 0)
        res = UA_STATUSCODE_BADNOTFOUND;
    if(res == UA_STATUSCODE_GOOD)
        res = UA_Server_writeValue(server, bpr.targets[0].targetId.nodeId,
                                   *value);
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
                    void *data, const UA_DataType *type) {
    UA_QualifiedName browseName = UA_QUALIFIEDNAME(0, name);
    UA_Variant value;
    UA_Variant_setScalar(&value, data, type);
    return writeChildValue(server, nodeId, 1, &browseName, &value);
}

static UA_StatusCode
writeArrayProperty(UA_Server *server, const UA_NodeId *nodeId, char *name,
                   void *data, size_t size, const UA_DataType *type) {
    UA_QualifiedName browseName = UA_QUALIFIEDNAME(0, name);
    UA_Variant value;
    setArrayValue(&value, data, size, type);
    return writeChildValue(server, nodeId, 1, &browseName, &value);
}

/* Add an optional Property that the instantiation leaves out */
static UA_StatusCode
addProperty(UA_Server *server, const UA_NodeId *nodeId, char *name,
            const UA_Variant *value, const UA_NodeId dataType,
            UA_Int32 valueRank) {
    UA_UInt32 arrayDimensions = 0;
    UA_VariableAttributes attr = UA_VariableAttributes_default;
    attr.displayName = UA_LOCALIZEDTEXT("", name);
    attr.value = *value;
    attr.dataType = dataType;
    attr.valueRank = valueRank;
    if(valueRank == UA_VALUERANK_ONE_DIMENSION) {
        attr.arrayDimensionsSize = 1;
        attr.arrayDimensions = &arrayDimensions;
    }
    attr.accessLevel = UA_ACCESSLEVELMASK_READ;
    attr.userAccessLevel = UA_ACCESSLEVELMASK_READ;
    return UA_Server_addVariableNode(server,
                                     UA_NODEID_NUMERIC(nodeId->namespaceIndex, 0),
                                     *nodeId, UA_NS0ID(HASPROPERTY),
                                     UA_QUALIFIEDNAME(0, name),
                                     UA_NS0ID(PROPERTYTYPE), attr, NULL, NULL);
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

    /* CertificateTypes of the DefaultApplicationGroup */
    UA_QualifiedName certificateTypesPath[3] = {
        UA_QUALIFIEDNAME(0, "CertificateGroups"),
        UA_QUALIFIEDNAME(0, "DefaultApplicationGroup"),
        UA_QUALIFIEDNAME(0, "CertificateTypes")
    };
    UA_Variant value;
    setArrayValue(&value, app->certificateTypes, app->certificateTypesSize,
                  &UA_TYPES[UA_TYPES_NODEID]);
    res = writeChildValue(server, id, 3, certificateTypesPath, &value);
    if(res != UA_STATUSCODE_GOOD)
        return res;

    /* Optional Properties */
    if(app->applicationNamesSize > 0) {
        setArrayValue(&value, app->applicationNames, app->applicationNamesSize,
                      &UA_TYPES[UA_TYPES_LOCALIZEDTEXT]);
        res = addProperty(server, id, "ApplicationNames", &value,
                          UA_NS0ID(LOCALIZEDTEXT), UA_VALUERANK_ONE_DIMENSION);
        if(res != UA_STATUSCODE_GOOD)
            return res;
    }
    if(app->isNonUaApplication) {
        UA_Variant_setScalar(&value, &app->isNonUaApplication,
                             &UA_TYPES[UA_TYPES_BOOLEAN]);
        res = addProperty(server, id, "IsNonUaApplication", &value,
                          UA_NS0ID(BOOLEAN), UA_VALUERANK_SCALAR);
    }
    return res;
}

/* Called with the receiver as current owner */
static UA_StatusCode
addManagedApplicationNodeOwned(UA_Server *server, UA_ManagedApplication *app) {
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
    if(res != UA_STATUSCODE_GOOD)
        UA_Server_deleteNode(server, app->nodeId, true);
    return res;
}

/* Add the Object of the application to the ManagedApplications Folder. The
 * receiver owns the Object and the children of its type. */
static UA_StatusCode
addManagedApplicationNode(UA_GDSReceiverContext *ctx,
                          UA_GDSManagedApplication *ma) {
    UA_Server *server = ctx->drv.server;
    UA_ManagedApplication *app = &ma->app;
    if(!certificateTypesValid(server, app))
        return UA_STATUSCODE_BADINVALIDARGUMENT;

    UA_StatusCode res;
    UA_DRIVER_WITH_OWNER(server, &ctx->drv, res,
                         addManagedApplicationNodeOwned(server, app));
    if(res != UA_STATUSCODE_GOOD)
        return res;
    ma->nodeAdded = true;
    return UA_STATUSCODE_GOOD;
}

/* Remove the Object if the receiver added it and still owns it */
static void
removeManagedApplicationNode(UA_GDSReceiverContext *ctx,
                             UA_GDSManagedApplication *ma) {
    if(!ma->nodeAdded)
        return;
    ma->nodeAdded = false;
    UA_Server *server = ctx->drv.server;
    UA_StatusCode res = driverDeleteNode(&ctx->drv, ma->app.nodeId);
    if(res != UA_STATUSCODE_GOOD) {
        UA_ServerConfig *sc = UA_Server_getConfig(server);
        UA_LOG_WARNING(sc->logging, UA_LOGCATEGORY_SERVER,
                       "Could not remove the managed application %N (%s)",
                       ma->app.nodeId, UA_StatusCode_name(res));
    }
}

UA_StatusCode
UA_GDSReceiver_addManagedApplicationNodes(UA_GDSReceiverContext *ctx) {
    UA_GDSManagedApplication *ma;
    LIST_FOREACH(ma, &ctx->managedApplications, pointers) {
        UA_StatusCode res = addManagedApplicationNode(ctx, ma);
        if(res != UA_STATUSCODE_GOOD) {
            UA_ServerConfig *sc = UA_Server_getConfig(ctx->drv.server);
            UA_LOG_ERROR(sc->logging, UA_LOGCATEGORY_SERVER,
                         "Could not add the managed application %N (%s)",
                         ma->app.nodeId, UA_StatusCode_name(res));
            UA_GDSReceiver_removeManagedApplicationNodes(ctx);
            return res;
        }
    }
    return UA_STATUSCODE_GOOD;
}

void
UA_GDSReceiver_removeManagedApplicationNodes(UA_GDSReceiverContext *ctx) {
    UA_GDSManagedApplication *ma;
    LIST_FOREACH(ma, &ctx->managedApplications, pointers)
        removeManagedApplicationNode(ctx, ma);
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
    UA_GDSManagedApplication *ma = (UA_GDSManagedApplication*)
        UA_calloc(1, sizeof(UA_GDSManagedApplication));
    if(!ma)
        return UA_STATUSCODE_BADOUTOFMEMORY;
    UA_StatusCode res = ManagedApplication_copy(app, &ma->app);
    if(res != UA_STATUSCODE_GOOD) {
        UA_free(ma);
        return res;
    }

    if(UA_NodeId_isNull(&ma->app.nodeId))
        ma->app.nodeId = UA_NODEID_GUID(1, UA_Guid_random());
    if(findManagedApplication(ctx, &ma->app.nodeId)) {
        freeManagedApplication(ma);
        return UA_STATUSCODE_BADNODEIDEXISTS;
    }

    /* The started receiver adds the Object right away */
    if(ctx->initialized) {
        res = addManagedApplicationNode(ctx, ma);
        if(res != UA_STATUSCODE_GOOD) {
            freeManagedApplication(ma);
            return res;
        }
    }

    if(outNodeId) {
        res = UA_NodeId_copy(&ma->app.nodeId, outNodeId);
        if(res != UA_STATUSCODE_GOOD) {
            removeManagedApplicationNode(ctx, ma);
            freeManagedApplication(ma);
            return res;
        }
    }

    LIST_INSERT_HEAD(&ctx->managedApplications, ma, pointers);
    return UA_STATUSCODE_GOOD;
}

UA_StatusCode
UA_GDSReceiver_addManagedApplication(UA_GDSReceiver *receiver,
                                     const UA_ManagedApplication *app,
                                     UA_NodeId *outNodeId) {
    if(!receiver || !app || !ManagedApplication_arraysValid(app))
        return UA_STATUSCODE_BADINVALIDARGUMENT;
    if(app->browseName.name.length == 0)
        return UA_STATUSCODE_BADBROWSENAMEINVALID;
    if(!ManagedApplication_valid(app))
        return UA_STATUSCODE_BADINVALIDARGUMENT;

    UA_EventLoop *el = lockReceiver(receiver);
    UA_StatusCode res =
        addManagedApplicationLocked((UA_GDSReceiverContext*)receiver, app,
                                    outNodeId);
    unlockReceiver(el);
    return res;
}

UA_StatusCode
UA_GDSReceiver_removeManagedApplication(UA_GDSReceiver *receiver,
                                        const UA_NodeId nodeId) {
    if(!receiver)
        return UA_STATUSCODE_BADINVALIDARGUMENT;

    UA_EventLoop *el = lockReceiver(receiver);
    UA_StatusCode res = UA_STATUSCODE_BADNODEIDUNKNOWN;
    UA_GDSManagedApplication *ma =
        findManagedApplication((UA_GDSReceiverContext*)receiver, &nodeId);
    if(ma) {
        LIST_REMOVE(ma, pointers);
        removeManagedApplicationNode((UA_GDSReceiverContext*)receiver, ma);
        freeManagedApplication(ma);
        res = UA_STATUSCODE_GOOD;
    }
    unlockReceiver(el);
    return res;
}

void
UA_GDSReceiver_clearManagedApplications(UA_GDSReceiverContext *ctx) {
    UA_GDSManagedApplication *ma, *ma_tmp;
    LIST_FOREACH_SAFE(ma, &ctx->managedApplications, pointers, ma_tmp) {
        LIST_REMOVE(ma, pointers);
        freeManagedApplication(ma);
    }
}

#endif /* UA_ENABLE_DRIVER_GDS_RECEIVER */
