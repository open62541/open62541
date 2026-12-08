/* This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/.
 *
 *    Copyright 2024 (c) Fraunhofer IOSB (Author: Noel Graf)
 *    Copyright 2026 (c) o6 Automation GmbH (Author: Julius Pfrommer)
 */

#include "gds_receiver_internal.h"
#include <open62541/plugin/nodestore.h>

/* For the SecureChannel of a Session, which the public API does not show */
#include "../../src/server/ua_server_internal.h"

#include <stddef.h>

#ifdef UA_ENABLE_DRIVER_GDS_RECEIVER

#define GDS_ARRAY_SIZE(a) (sizeof(a) / sizeof((a)[0]))

/* OutputArguments metadata is resolved dynamically and may have changed. */
static UA_StatusCode
checkGDSMethodOutputArguments(size_t outputSize, size_t expectedOutputSize) {
    if(outputSize < expectedOutputSize)
        return UA_STATUSCODE_BADARGUMENTSMISSING;
    if(outputSize > expectedOutputSize)
        return UA_STATUSCODE_BADTOOMANYARGUMENTS;
    return UA_STATUSCODE_GOOD;
}

UA_StatusCode
UA_GDSReceiver_checkSecurityMode(UA_Server *server, const UA_NodeId *sessionId) {
    /* The Method callbacks also run without the server lock, for example
     * from the file transfer driver. The lock is recursive. */
    lockServer(server);
    UA_Session *session = getSessionByIdOrAdmin(server, sessionId);
    UA_StatusCode res = UA_STATUSCODE_BADSECURITYMODEINSUFFICIENT;
    if(session == &server->adminSession ||
       (session && session->channel &&
        session->channel->securityMode == UA_MESSAGESECURITYMODE_SIGNANDENCRYPT))
        res = UA_STATUSCODE_GOOD;
    unlockServer(server);
    return res;
}

UA_StatusCode
checkGDSMethodArguments(size_t inputSize, size_t expectedInputSize,
                        size_t outputSize, size_t expectedOutputSize) {
    if(inputSize != expectedInputSize)
        return UA_STATUSCODE_BADTYPEMISMATCH;
    return checkGDSMethodOutputArguments(outputSize, expectedOutputSize);
}

/* The CertificateGroups of the ServerConfiguration, the
 * DefaultApplicationGroup first. Each holds the UA_CertificateGroup of the
 * server config at the offset. The optional Properties of the TrustLists have
 * standard NodeIds. The Namespace Zero nodeset leaves them out, so the
 * receiver adds them with these NodeIds. */
static const struct {
    UA_String browseName;
    UA_UInt32 purposeId; /* 0 for no Purpose */
    size_t certGroupOffset;
    UA_UInt32 groupId;
    UA_UInt32 trustListId;
    UA_UInt32 lastUpdateTimeId;
    UA_UInt32 lastModifiedTimeId;
    UA_UInt32 maxByteStringLengthId;
    UA_UInt32 activityTimeoutId;
} serverCertificateGroupNodes[UA_GDSRECEIVER_SERVERTRUSTLISTS] = {
    {UA_STRING_STATIC("DefaultApplicationGroup"),
     UA_NS0ID_APPLICATIONCERTIFICATETYPE,
     offsetof(UA_ServerConfig, secureChannelPKI),
     UA_NS0ID_SERVERCONFIGURATION_CERTIFICATEGROUPS_DEFAULTAPPLICATIONGROUP,
     UA_NS0ID_SERVERCONFIGURATION_CERTIFICATEGROUPS_DEFAULTAPPLICATIONGROUP_TRUSTLIST,
     UA_NS0ID_SERVERCONFIGURATION_CERTIFICATEGROUPS_DEFAULTAPPLICATIONGROUP_TRUSTLIST_LASTUPDATETIME,
     UA_NS0ID_SERVERCONFIGURATION_CERTIFICATEGROUPS_DEFAULTAPPLICATIONGROUP_TRUSTLIST_LASTMODIFIEDTIME,
     UA_NS0ID_SERVERCONFIGURATION_CERTIFICATEGROUPS_DEFAULTAPPLICATIONGROUP_TRUSTLIST_MAXBYTESTRINGLENGTH,
     UA_NS0ID_SERVERCONFIGURATION_CERTIFICATEGROUPS_DEFAULTAPPLICATIONGROUP_TRUSTLIST_ACTIVITYTIMEOUT},
    {UA_STRING_STATIC("DefaultUserTokenGroup"),
     0,
     offsetof(UA_ServerConfig, sessionPKI),
     UA_NS0ID_SERVERCONFIGURATION_CERTIFICATEGROUPS_DEFAULTUSERTOKENGROUP,
     UA_NS0ID_SERVERCONFIGURATION_CERTIFICATEGROUPS_DEFAULTUSERTOKENGROUP_TRUSTLIST,
     UA_NS0ID_SERVERCONFIGURATION_CERTIFICATEGROUPS_DEFAULTUSERTOKENGROUP_TRUSTLIST_LASTUPDATETIME,
     UA_NS0ID_SERVERCONFIGURATION_CERTIFICATEGROUPS_DEFAULTUSERTOKENGROUP_TRUSTLIST_LASTMODIFIEDTIME,
     UA_NS0ID_SERVERCONFIGURATION_CERTIFICATEGROUPS_DEFAULTUSERTOKENGROUP_TRUSTLIST_MAXBYTESTRINGLENGTH,
     UA_NS0ID_SERVERCONFIGURATION_CERTIFICATEGROUPS_DEFAULTUSERTOKENGROUP_TRUSTLIST_ACTIVITYTIMEOUT}
};

UA_CertificateGroup*
getCertGroup(UA_Server *server, const UA_NodeId *objectId) {
    for(size_t i = 0; i < UA_GDSRECEIVER_SERVERTRUSTLISTS; i++) {
        const UA_NodeId groupId =
            UA_NODEID_NUMERIC(0, serverCertificateGroupNodes[i].groupId);
        const UA_NodeId trustListId =
            UA_NODEID_NUMERIC(0, serverCertificateGroupNodes[i].trustListId);
        if(!UA_NodeId_equal(objectId, &groupId) &&
           !UA_NodeId_equal(objectId, &trustListId))
            continue;
        UA_Byte *config = (UA_Byte*)UA_Server_getConfig(server);
        return (UA_CertificateGroup*)(void*)
            (config + serverCertificateGroupNodes[i].certGroupOffset);
    }
    return NULL;
}

static const UA_UInt32 groupVariables[] = {
    UA_NS0ID_SERVERCONFIGURATION_SUPPORTEDPRIVATEKEYFORMATS,
    UA_NS0ID_SERVERCONFIGURATION_CERTIFICATEGROUPS_DEFAULTAPPLICATIONGROUP_CERTIFICATETYPES,
    UA_NS0ID_SERVERCONFIGURATION_CERTIFICATEGROUPS_DEFAULTAPPLICATIONGROUP_TRUSTLIST_LASTUPDATETIME,
    UA_NS0ID_SERVERCONFIGURATION_CERTIFICATEGROUPS_DEFAULTUSERTOKENGROUP_TRUSTLIST_LASTUPDATETIME
};

UA_StatusCode
writeLastUpdateVariable(UA_GDSReceiverContext *ctx, UA_GDSTrustList *tl) {
    UA_Variant value;
    UA_Variant_setScalar(&value, &tl->lastUpdateTime, &UA_TYPES[UA_TYPES_UTCTIME]);
    return UA_Server_writeValue(ctx->drv.server, tl->propertyIds.lastUpdateTime, value);
}

/* Leave deleted or transferred Variables alone. */
UA_StatusCode
returnServerVariable(UA_GDSReceiverContext *ctx, UA_NodeId id, UA_Variant value) {
    UA_Server *server = ctx->drv.server;
    const void *owner;
    UA_StatusCode res = UA_Server_getNodeOwner(server, id, &owner);
    if(res == UA_STATUSCODE_BADNODEIDUNKNOWN)
        return UA_STATUSCODE_GOOD;
    if(res != UA_STATUSCODE_GOOD || owner != &ctx->drv)
        return res;
    res = UA_Server_writeValue(server, id, value);
    if(res == UA_STATUSCODE_GOOD)
        res = UA_Server_transferNodeOwnership(server, id, &ctx->drv);
    return res;
}

UA_StatusCode
UA_GDSReceiver_addProperty(UA_Server *server, const UA_NodeId *objectId,
                           UA_NodeId *id, char *name, const UA_Variant *value,
                           UA_Boolean *created) {
    if(created)
        *created = false;
    UA_NodeClass nodeClass;
    if(UA_Server_readNodeClass(server, *id, &nodeClass) == UA_STATUSCODE_GOOD)
        return UA_STATUSCODE_GOOD;
    UA_UInt32 arrayDimensions = 0;
    UA_VariableAttributes attr = UA_VariableAttributes_default;
    attr.displayName = UA_LOCALIZEDTEXT("", name);
    attr.value = *value;
    attr.dataType = value->type->typeId;
    attr.accessLevel = UA_ACCESSLEVELMASK_READ;
    if(!UA_Variant_isScalar(value)) {
        attr.valueRank = UA_VALUERANK_ONE_DIMENSION;
        attr.arrayDimensionsSize = 1;
        attr.arrayDimensions = &arrayDimensions;
    }
    UA_NodeId newId;
    UA_StatusCode res =
        UA_Server_addVariableNode(server, *id, *objectId, UA_NS0ID(HASPROPERTY),
                                  UA_QUALIFIEDNAME(0, name), UA_NS0ID(PROPERTYTYPE),
                                  attr, NULL, &newId);
    if(res != UA_STATUSCODE_GOOD)
        return res;
    UA_NodeId_clear(id);
    *id = newId;
    if(created)
        *created = true;
    UA_AccessRestrictionType restrictions = 0;
    if(UA_Server_readAccessRestrictions(server, *objectId, &restrictions) ==
       UA_STATUSCODE_GOOD && restrictions != 0)
        res = UA_Server_writeAccessRestrictions(server, *id, restrictions);
    return res;
}

static void
clearServerCertificateGroups(UA_GDSReceiverContext *ctx) {
    for(size_t i = 0; i < UA_GDSRECEIVER_SERVERTRUSTLISTS; i++) {
        UA_GDSServerCertificateGroup *g = &ctx->serverCertificateGroups[i];
        UA_Array_delete(g->group.certificateTypes, g->group.certificateTypesSize,
                        &UA_TYPES[UA_TYPES_NODEID]);
        memset(g, 0, sizeof(UA_GDSServerCertificateGroup));
    }
}

/* Describe the CertificateGroups of the ServerConfiguration like the
 * CertificateGroups of a managed application. The DefaultApplicationGroup
 * has the CertificateTypes that can be updated: the permitted types for
 * UpdateCertificate and CreateSigningRequest. The DefaultUserTokenGroup has
 * none. The BrowseNames are static. */
static UA_StatusCode
describeServerCertificateGroups(UA_GDSReceiverContext *ctx) {
    UA_ServerConfig *config = UA_Server_getConfig(ctx->drv.server);
    const UA_NodeId knownCertificateTypes[2] = {
        UA_NODEID_NUMERIC(0, UA_NS0ID_RSAMINAPPLICATIONCERTIFICATETYPE),
        UA_NODEID_NUMERIC(0, UA_NS0ID_RSASHA256APPLICATIONCERTIFICATETYPE)
    };
    UA_NodeId certificateTypes[2];
    size_t certificateTypesSize = 0;
    for(size_t i = 0; i < 2; i++) {
        if(UA_GDSReceiver_certificateTypeSupported(config, &knownCertificateTypes[i]))
            certificateTypes[certificateTypesSize++] = knownCertificateTypes[i];
    }

    clearServerCertificateGroups(ctx);
    UA_GDSServerCertificateGroup *groups = ctx->serverCertificateGroups;
    for(size_t i = 0; i < UA_GDSRECEIVER_SERVERTRUSTLISTS; i++) {
        groups[i].certificateGroupId =
            UA_NODEID_NUMERIC(0, serverCertificateGroupNodes[i].groupId);
        groups[i].group.browseName.name = serverCertificateGroupNodes[i].browseName;
        if(serverCertificateGroupNodes[i].purposeId != 0)
            groups[i].group.purpose =
                UA_NODEID_NUMERIC(0, serverCertificateGroupNodes[i].purposeId);
    }
    UA_StatusCode res =
        UA_Array_copy(certificateTypes, certificateTypesSize,
                      (void**)&groups[0].group.certificateTypes,
                      &UA_TYPES[UA_TYPES_NODEID]);
    if(res == UA_STATUSCODE_GOOD)
        groups[0].group.certificateTypesSize = certificateTypesSize;
    return res;
}

UA_StatusCode
UA_GDSReceiver_getServerCertificateGroupInfo(UA_GDSReceiverContext *ctx,
                                             const UA_NodeId *certificateGroupId,
                                             UA_GDSCertificateGroupInfo *info) {
    UA_Server *server = ctx->drv.server;
    for(size_t i = 0; i < UA_GDSRECEIVER_SERVERTRUSTLISTS; i++) {
        const UA_GDSServerCertificateGroup *g = &ctx->serverCertificateGroups[i];
        if(!UA_NodeId_equal(&g->certificateGroupId, certificateGroupId))
            continue;
        UA_CertificateGroup *certGroup = getCertGroup(server, certificateGroupId);
        if(!certGroup)
            return UA_STATUSCODE_BADINTERNALERROR;
        info->group = g->group;
        info->writable = true;
        info->receiverHoldsKeys = true;
        info->maxTrustListSize = UA_Server_getConfig(server)->maxTrustListSize;
        info->privateKeyFormatsSize = ctx->configuredPrivateKeyFormatsSize;
        info->privateKeyFormats = ctx->configuredPrivateKeyFormats;
        info->hasTrustList = UA_GDSReceiver_hasTrustList(certGroup);
        info->certGroup = certGroup;
        return UA_STATUSCODE_GOOD;
    }
    return UA_STATUSCODE_BADINTERNALERROR;
}

UA_StatusCode
UA_GDSReceiver_startTrustLists(UA_GDSReceiverContext *ctx) {
    /* The NodeIds of the ServerConfiguration are numeric and need no copy.
     * First retry the delete of TrustLists that a failed stop left. */
    const UA_NodeId serverConfigurationId = UA_NS0ID(SERVERCONFIGURATION);
    UA_StatusCode res = UA_GDSReceiver_deleteTrustLists(ctx, &serverConfigurationId);
    if(res == UA_STATUSCODE_GOOD)
        res = UA_GDSReceiver_setActivityTimeout(ctx);
    if(res != UA_STATUSCODE_GOOD)
        return res;

    for(size_t i = 0; i < UA_GDSRECEIVER_SERVERTRUSTLISTS &&
            res == UA_STATUSCODE_GOOD; i++) {
        const UA_NodeId groupId =
            UA_NODEID_NUMERIC(0, serverCertificateGroupNodes[i].groupId);
        UA_GDSTrustList *tl =
            UA_GDSReceiver_newTrustList(ctx, &serverConfigurationId, &groupId);
        if(!tl) {
            res = UA_STATUSCODE_BADOUTOFMEMORY;
            break;
        }
        tl->lastUpdateTime = ctx->serverLastUpdateTimes[i];
        tl->objectId =
            UA_NODEID_NUMERIC(0, serverCertificateGroupNodes[i].trustListId);
        tl->propertyIds.lastUpdateTime =
            UA_NODEID_NUMERIC(0, serverCertificateGroupNodes[i].lastUpdateTimeId);
        tl->propertyIds.lastModifiedTime =
            UA_NODEID_NUMERIC(0, serverCertificateGroupNodes[i].lastModifiedTimeId);
        tl->propertyIds.maxByteStringLength =
            UA_NODEID_NUMERIC(0, serverCertificateGroupNodes[i].maxByteStringLengthId);
        tl->propertyIds.activityTimeout =
            UA_NODEID_NUMERIC(0, serverCertificateGroupNodes[i].activityTimeoutId);
        res = writeLastUpdateVariable(ctx, tl);
        if(res == UA_STATUSCODE_GOOD)
            res = UA_GDSTrustList_start(tl, ctx->activityTimeout);
    }
    if(res != UA_STATUSCODE_GOOD)
        UA_GDSReceiver_stopTrustLists(ctx);
    return res;
}

UA_StatusCode
UA_GDSReceiver_stopTrustLists(UA_GDSReceiverContext *ctx) {
    /* Keep LastUpdateTime for the next start. Only a served TrustList can
     * have changed it. */
    const UA_NodeId serverConfigurationId = UA_NS0ID(SERVERCONFIGURATION);
    for(size_t i = 0; i < UA_GDSRECEIVER_SERVERTRUSTLISTS; i++) {
        const UA_NodeId groupId =
            UA_NODEID_NUMERIC(0, serverCertificateGroupNodes[i].groupId);
        UA_GDSTrustList *tl =
            UA_GDSReceiver_findTrustList(ctx, &serverConfigurationId, &groupId);
        if(tl)
            ctx->serverLastUpdateTimes[i] = tl->lastUpdateTime;
    }
    return UA_GDSReceiver_deleteTrustLists(ctx, &serverConfigurationId);
}

/* Advertise the PrivateKey formats and the CertificateTypes that can be
 * updated. Without a receiver the arrays are empty and both timestamps
 * unknown. */
static UA_StatusCode
setGroupVariables(UA_GDSReceiverContext *ctx, UA_Boolean install) {
    UA_Server *server = ctx->drv.server;
    const UA_ManagedCertificateGroup *appGroup =
        &ctx->serverCertificateGroups[0].group;
    void *formats = install && ctx->configuredPrivateKeyFormatsSize > 0 ?
        ctx->configuredPrivateKeyFormats : UA_EMPTY_ARRAY_SENTINEL;
    size_t formatsSize = install ? ctx->configuredPrivateKeyFormatsSize : 0;
    void *types = UA_EMPTY_ARRAY_SENTINEL;
    size_t typesSize = 0;
    if(install) {
        if(appGroup->certificateTypesSize > 0) {
            types = appGroup->certificateTypes;
            typesSize = appGroup->certificateTypesSize;
        }
    }
    UA_Variant values[2 + UA_GDSRECEIVER_SERVERTRUSTLISTS];
    UA_Variant_setArray(&values[0], formats, formatsSize, &UA_TYPES[UA_TYPES_STRING]);
    UA_Variant_setArray(&values[1], types, typesSize, &UA_TYPES[UA_TYPES_NODEID]);
    UA_UtcTime zero = 0;
    for(size_t i = 0; i < UA_GDSRECEIVER_SERVERTRUSTLISTS; i++)
        UA_Variant_setScalar(&values[2 + i],
                             install ? &ctx->serverLastUpdateTimes[i] : &zero,
                             &UA_TYPES[UA_TYPES_UTCTIME]);

    size_t count = install ? GDS_ARRAY_SIZE(groupVariables) : ctx->ownedVariables;
    for(size_t i = 0; i < count; i++) {
        UA_NodeId id = UA_NODEID_NUMERIC(0, groupVariables[i]);
        UA_StatusCode res;
        if(install) {
            res = UA_Server_transferNodeOwnership(server, id, server);
            if(res != UA_STATUSCODE_GOOD)
                return res;
            ctx->ownedVariables++;
            res = UA_Server_writeValue(server, id, values[i]);
        } else {
            res = returnServerVariable(ctx, id, values[i]);
        }
        if(res != UA_STATUSCODE_GOOD)
            return res;
    }
    if(!install)
        ctx->ownedVariables = 0;
    return UA_STATUSCODE_GOOD;
}

static UA_StatusCode
updateCertificateAction(UA_Server *server,
                        const UA_NodeId *sessionId, void *sessionHandle,
                        const UA_NodeId *methodId, void *methodContext,
                        const UA_NodeId *objectId, void *objectContext,
                        size_t inputSize, const UA_Variant *input,
                        size_t outputSize, UA_Variant *output) {
    UA_StatusCode res = UA_GDSReceiver_checkSecurityMode(server, sessionId);
    if(res != UA_STATUSCODE_GOOD)
        return res;
    res = checkGDSMethodArguments(inputSize, 6, outputSize, 1);
    if(res != UA_STATUSCODE_GOOD)
        return res;

    /* Check for input types */
    if(!UA_Variant_hasScalarType(&input[0], &UA_TYPES[UA_TYPES_NODEID]) || /*CertificateGroupId*/
       !UA_Variant_hasScalarType(&input[1], &UA_TYPES[UA_TYPES_NODEID]) || /*CertificateTypeId*/
       !UA_Variant_hasScalarType(&input[2], &UA_TYPES[UA_TYPES_BYTESTRING]) || /*Certificate*/
       !UA_Variant_hasArrayType(&input[3], &UA_TYPES[UA_TYPES_BYTESTRING]) || /*IssuerCertificates*/
       !UA_Variant_hasScalarType(&input[4], &UA_TYPES[UA_TYPES_STRING]) || /*PrivateKeyFormat*/
       !UA_Variant_hasScalarType(&input[5], &UA_TYPES[UA_TYPES_BYTESTRING])) /*PrivateKey*/
        return UA_STATUSCODE_BADTYPEMISMATCH;

    const UA_NodeId *certificateGroupId = (const UA_NodeId *)input[0].data;
    const UA_NodeId *certificateTypeId = (const UA_NodeId *)input[1].data;

    /* The TrustList of the CertificateGroup of the ServerConfiguration. A
     * null CertificateGroupId selects the DefaultApplicationGroup (Part 12,
     * 7.10.5). */
    const UA_NodeId defaultApplicationGroup =
        UA_NODEID_NUMERIC(0, serverCertificateGroupNodes[0].groupId);
    if(UA_NodeId_isNull(certificateGroupId))
        certificateGroupId = &defaultApplicationGroup;
    UA_GDSReceiverContext *ctx = (UA_GDSReceiverContext*)methodContext;
    UA_GDSTrustList *tl =
        UA_GDSReceiver_findTrustList(ctx, objectId, certificateGroupId);
    if(!tl)
        return UA_STATUSCODE_BADINVALIDARGUMENT;

    res = UA_GDSReceiver_stageCertificateUpdate(
        ctx, tl, sessionId, certificateTypeId,
        (const UA_ByteString*)input[2].data, input[3].arrayLength,
        (const UA_ByteString*)input[3].data, (const UA_String*)input[4].data,
        (const UA_ByteString*)input[5].data);
    if(res != UA_STATUSCODE_GOOD)
        return res;

    /* Output arg, indicates that the ApplyChanges Method shall be called before
     * the new Certificate will be used. */
    UA_Boolean applyChangesRequired = true;
    return UA_Variant_setScalarCopy(output, &applyChangesRequired,
                                    &UA_TYPES[UA_TYPES_BOOLEAN]);
}

static UA_StatusCode
createSigningRequestAction(UA_Server *server,
                           const UA_NodeId *sessionId, void *sessionHandle,
                           const UA_NodeId *methodId, void *methodContext,
                           const UA_NodeId *objectId, void *objectContext,
                           size_t inputSize, const UA_Variant *input,
                           size_t outputSize, UA_Variant *output) {
    UA_StatusCode res = UA_GDSReceiver_checkSecurityMode(server, sessionId);
    if(res != UA_STATUSCODE_GOOD)
        return res;
    res = checkGDSMethodArguments(inputSize, 5, outputSize, 1);
    if(res != UA_STATUSCODE_GOOD)
        return res;

    if(!UA_Variant_hasScalarType(&input[0], &UA_TYPES[UA_TYPES_NODEID]) || /*CertificateGroupId*/
       !UA_Variant_hasScalarType(&input[1], &UA_TYPES[UA_TYPES_NODEID]) || /*CertificateTypeId*/
       !UA_Variant_hasScalarType(&input[2], &UA_TYPES[UA_TYPES_STRING]) || /*SubjectName*/
       !UA_Variant_hasScalarType(&input[3], &UA_TYPES[UA_TYPES_BOOLEAN]) || /*RegeneratePrivateKey*/
       !UA_Variant_hasScalarType(&input[4], &UA_TYPES[UA_TYPES_BYTESTRING]))  /*Nonce*/
        return UA_STATUSCODE_BADTYPEMISMATCH;

    UA_NodeId *certificateGroupId = (UA_NodeId *)input[0].data;
    UA_NodeId *certificateTypeId = (UA_NodeId *)input[1].data;
    UA_String *subjectName = (UA_String *)input[2].data;
    UA_Boolean *regenerateKey = ((UA_Boolean *)input[3].data);
    UA_ByteString *nonce = (UA_ByteString *)input[4].data;

    /* The Nonce has at least 32 bytes if a new private key is created (Part
     * 12, 7.10.10) */
    if(*regenerateKey && nonce->length < 32)
        return UA_STATUSCODE_BADINVALIDARGUMENT;

    UA_ByteString *csr = UA_ByteString_new();
    if(!csr)
        return UA_STATUSCODE_BADOUTOFMEMORY;

    UA_GDSReceiver *receiver = (UA_GDSReceiver*)methodContext;
    UA_StatusCode retval =
        UA_GDSReceiver_createSigningRequestForSession(receiver, sessionId,
                                                      *certificateGroupId,
                                                      *certificateTypeId, subjectName,
                                                      regenerateKey, nonce, csr);

    if(retval != UA_STATUSCODE_GOOD) {
        UA_ByteString_delete(csr);
        return retval;
    }

    /* Output arg, the PKCS #10 DER encoded Certificate Request (CSR) */
    UA_Variant_setScalar(output, csr, &UA_TYPES[UA_TYPES_BYTESTRING]);
    return UA_STATUSCODE_GOOD;
}

static UA_StatusCode
getRejectedListAction(UA_Server *server,
                      const UA_NodeId *sessionId, void *sessionHandle,
                      const UA_NodeId *methodId, void *methodContext,
                      const UA_NodeId *objectId, void *objectContext,
                      size_t inputSize, const UA_Variant *input,
                      size_t outputSize, UA_Variant *output) {
    UA_StatusCode res = UA_GDSReceiver_checkSecurityMode(server, sessionId);
    if(res != UA_STATUSCODE_GOOD)
        return res;
    res = checkGDSMethodArguments(inputSize, 0, outputSize, 1);
    if(res != UA_STATUSCODE_GOOD)
        return res;

    UA_GDSReceiverContext *ctx = (UA_GDSReceiverContext*)methodContext;
    return UA_GDSReceiver_getRejectedList(ctx, outputSize, output);
}

static UA_StatusCode
applyChangesAction(UA_Server *server,
                   const UA_NodeId *sessionId, void *sessionHandle,
                   const UA_NodeId *methodId, void *methodContext,
                   const UA_NodeId *objectId, void *objectContext,
                   size_t inputSize, const UA_Variant *input,
                   size_t outputSize, UA_Variant *output) {
    UA_StatusCode res = UA_GDSReceiver_checkSecurityMode(server, sessionId);
    if(res != UA_STATUSCODE_GOOD)
        return res;
    res = checkGDSMethodArguments(inputSize, 0, outputSize, 0);
    if(res != UA_STATUSCODE_GOOD)
        return res;
    UA_GDSReceiverContext *ctx = (UA_GDSReceiverContext*)methodContext;
    const UA_NodeId serverConfigurationId = UA_NS0ID(SERVERCONFIGURATION);
    return UA_GDSReceiver_applyChangesForSession(ctx, &serverConfigurationId,
                                                 sessionId);
}

UA_GDSRECEIVER_METHODCALLBACK(UA_GDSReceiver_addCertificateAction) {
    UA_StatusCode res = UA_GDSReceiver_checkSecurityMode(server, sessionId);
    if(res != UA_STATUSCODE_GOOD)
        return res;
    res = checkGDSMethodArguments(inputSize, 2, outputSize, 0);
    if(res != UA_STATUSCODE_GOOD)
        return res;
    /* Check input types */
    if(!UA_Variant_hasScalarType(&input[0], &UA_TYPES[UA_TYPES_BYTESTRING]) || /* Certificate */
       !UA_Variant_hasScalarType(&input[1], &UA_TYPES[UA_TYPES_BOOLEAN]))      /* IsTrustedCertificate */
        return UA_STATUSCODE_BADTYPEMISMATCH;

    UA_ByteString *certificate = (UA_ByteString *)input[0].data;
    UA_Boolean *isTrustedCertificate = (UA_Boolean *)input[1].data;

    if(!*isTrustedCertificate || certificate->length == 0)
        return UA_STATUSCODE_BADCERTIFICATEINVALID;

    /* Another Object of the TrustListType that the receiver does not
     * serve */
    UA_GDSReceiverContext *ctx = (UA_GDSReceiverContext*)methodContext;
    UA_GDSTrustList *tl = UA_GDSReceiver_getTrustList(ctx, objectId);
    if(!tl)
        return UA_STATUSCODE_BADNOTIMPLEMENTED;
    return UA_GDSReceiver_addCertificate(ctx, tl, sessionId, certificate,
                                        isTrustedCertificate);
}

UA_GDSRECEIVER_METHODCALLBACK(UA_GDSReceiver_removeCertificateAction) {
    UA_StatusCode res = UA_GDSReceiver_checkSecurityMode(server, sessionId);
    if(res != UA_STATUSCODE_GOOD)
        return res;
    res = checkGDSMethodArguments(inputSize, 2, outputSize, 0);
    if(res != UA_STATUSCODE_GOOD)
        return res;
    /* Check input types */
    if(!UA_Variant_hasScalarType(&input[0], &UA_TYPES[UA_TYPES_STRING]) || /* Thumbprint */
       !UA_Variant_hasScalarType(&input[1], &UA_TYPES[UA_TYPES_BOOLEAN]))  /* IsTrustedCertificate */
        return UA_STATUSCODE_BADTYPEMISMATCH;

    UA_String *thumbprint = (UA_String *)input[0].data;
    UA_Boolean *isTrustedCertificate = (UA_Boolean *)input[1].data;

    /* Another Object of the TrustListType that the receiver does not
     * serve */
    UA_GDSReceiverContext *ctx = (UA_GDSReceiverContext*)methodContext;
    UA_GDSTrustList *tl = UA_GDSReceiver_getTrustList(ctx, objectId);
    if(!tl)
        return UA_STATUSCODE_BADNOTIMPLEMENTED;
    return UA_GDSReceiver_removeCertificate(ctx, tl, sessionId, thumbprint,
                                           isTrustedCertificate);
}

UA_GDSRECEIVER_METHODCALLBACK(UA_GDSReceiver_openWithMasksAction) {
    UA_StatusCode res = UA_GDSReceiver_checkSecurityMode(server, sessionId);
    if(res != UA_STATUSCODE_GOOD)
        return res;
    res = checkGDSMethodArguments(inputSize, 1, outputSize, 1);
    if(res != UA_STATUSCODE_GOOD)
        return res;

    /* Check input */
    if(!UA_Variant_hasScalarType(&input[0], &UA_TYPES[UA_TYPES_UINT32])) /* Mask */
        return UA_STATUSCODE_BADTYPEMISMATCH;
    UA_UInt32 mask = *(UA_UInt32*)input[0].data;

    /* Another Object of the TrustListType that the receiver does not
     * serve */
    UA_GDSReceiverContext *ctx = (UA_GDSReceiverContext*)methodContext;
    UA_GDSTrustList *tl = UA_GDSReceiver_getTrustList(ctx, objectId);
    if(!tl)
        return UA_STATUSCODE_BADNOTIMPLEMENTED;
    return UA_GDSReceiver_openTrustListWithMask(ctx, tl, sessionId, sessionHandle,
                                               mask, output);
}

UA_GDSRECEIVER_METHODCALLBACK(UA_GDSReceiver_closeAndUpdateAction) {
    UA_StatusCode res = UA_GDSReceiver_checkSecurityMode(server, sessionId);
    if(res != UA_STATUSCODE_GOOD)
        return res;
    res = checkGDSMethodArguments(inputSize, 1, outputSize, 1);
    if(res != UA_STATUSCODE_GOOD)
        return res;

    /* Check input */
    if(!UA_Variant_hasScalarType(&input[0], &UA_TYPES[UA_TYPES_UINT32])) /* FileHandle */
        return UA_STATUSCODE_BADTYPEMISMATCH;
    UA_UInt32 fileHandle = *(UA_UInt32*)input[0].data;

    /* Another Object of the TrustListType that the receiver does not
     * serve */
    UA_GDSReceiverContext *ctx = (UA_GDSReceiverContext*)methodContext;
    UA_GDSTrustList *tl = UA_GDSReceiver_getTrustList(ctx, objectId);
    if(!tl)
        return UA_STATUSCODE_BADNOTIMPLEMENTED;
    return UA_GDSReceiver_closeAndUpdateTrustList(ctx, tl, sessionId,
                                                 fileHandle, output);
}

/* The Methods of the ServerConfiguration, then the Methods of the
 * TrustListType of its TrustLists. These find the TrustList by the Object. */
#define GDS_SERVERCONFIGURATION_METHODS 4
static const UA_DriverMethod receiverMethods[UA_GDSRECEIVER_METHODS] = {
    {UA_NS0ID_SERVERCONFIGURATION_UPDATECERTIFICATE,
     updateCertificateAction},
    {UA_NS0ID_SERVERCONFIGURATION_CREATESIGNINGREQUEST,
     createSigningRequestAction},
    {UA_NS0ID_SERVERCONFIGURATION_GETREJECTEDLIST,
     getRejectedListAction},
    {UA_NS0ID_SERVERCONFIGURATION_APPLYCHANGES,
     applyChangesAction},
    {UA_NS0ID_SERVERCONFIGURATION_CERTIFICATEGROUPS_DEFAULTAPPLICATIONGROUP_TRUSTLIST_ADDCERTIFICATE,
     UA_GDSReceiver_addCertificateAction},
    {UA_NS0ID_SERVERCONFIGURATION_CERTIFICATEGROUPS_DEFAULTUSERTOKENGROUP_TRUSTLIST_ADDCERTIFICATE,
     UA_GDSReceiver_addCertificateAction},
    {UA_NS0ID_SERVERCONFIGURATION_CERTIFICATEGROUPS_DEFAULTAPPLICATIONGROUP_TRUSTLIST_REMOVECERTIFICATE,
     UA_GDSReceiver_removeCertificateAction},
    {UA_NS0ID_SERVERCONFIGURATION_CERTIFICATEGROUPS_DEFAULTUSERTOKENGROUP_TRUSTLIST_REMOVECERTIFICATE,
     UA_GDSReceiver_removeCertificateAction},
    {UA_NS0ID_SERVERCONFIGURATION_CERTIFICATEGROUPS_DEFAULTAPPLICATIONGROUP_TRUSTLIST_OPENWITHMASKS,
     UA_GDSReceiver_openWithMasksAction},
    {UA_NS0ID_SERVERCONFIGURATION_CERTIFICATEGROUPS_DEFAULTUSERTOKENGROUP_TRUSTLIST_OPENWITHMASKS,
     UA_GDSReceiver_openWithMasksAction},
    {UA_NS0ID_SERVERCONFIGURATION_CERTIFICATEGROUPS_DEFAULTAPPLICATIONGROUP_TRUSTLIST_CLOSEANDUPDATE,
     UA_GDSReceiver_closeAndUpdateAction},
    {UA_NS0ID_SERVERCONFIGURATION_CERTIFICATEGROUPS_DEFAULTUSERTOKENGROUP_TRUSTLIST_CLOSEANDUPDATE,
     UA_GDSReceiver_closeAndUpdateAction},
};

UA_StatusCode
initNS0PushManagement(UA_GDSReceiverContext *ctx) {
    UA_StatusCode res = clearNS0PushManagement(ctx);
    if(res == UA_STATUSCODE_GOOD)
        res = describeServerCertificateGroups(ctx);
    if(res != UA_STATUSCODE_GOOD)
        return res;
    UA_DRIVER_WITH_OWNER(ctx->drv.server, &ctx->drv, res, setGroupVariables(ctx, true));
    if(res == UA_STATUSCODE_GOOD)
        res = driverSetMethods(ctx->drv.server, receiverMethods, UA_GDSRECEIVER_METHODS,
                               ctx, ctx->savedMethods, &ctx->installedMethods);
    if(res != UA_STATUSCODE_GOOD)
        clearNS0PushManagement(ctx);
    return res;
}

UA_StatusCode
clearNS0PushManagement(UA_GDSReceiverContext *ctx) {
    UA_StatusCode res = driverSetMethods(ctx->drv.server, receiverMethods, 0,
                                         ctx, ctx->savedMethods, &ctx->installedMethods);
    if(res == UA_STATUSCODE_GOOD && ctx->ownedVariables)
        UA_DRIVER_WITH_OWNER(ctx->drv.server, ctx->drv.server, res,
                             setGroupVariables(ctx, false));
    if(res == UA_STATUSCODE_GOOD)
        clearServerCertificateGroups(ctx);
    return res;
}

#ifdef UA_ENABLE_RBAC
/* A node of a type. All instances of the type share it: without
 * copyMethodsOnInstances, the instances reference the Methods of the type
 * with their InputArguments and OutputArguments. */
static UA_Boolean
isTypeNode(UA_Server *server, const UA_NodeId *nodeId,
           const UA_ReferenceTypeSet *hierarchicalRefs) {
    const UA_NodeId typesFolder = UA_NS0ID(TYPESFOLDER);
    lockServer(server);
    UA_Boolean res = isNodeInTree(server, nodeId, &typesFolder,
                                  hierarchicalRefs);
    unlockServer(server);
    return res;
}

/* Browse for everyone, and ReadRolePermissions for the SecurityAdmin */
static UA_StatusCode
setPublicVisible(UA_Server *server, const UA_NodeId *nodeId) {
    const UA_NodeId secAdmin =
        UA_NODEID_NUMERIC(0, UA_NS0ID_WELLKNOWNROLE_SECURITYADMIN);
    const UA_NodeId publicRoles[] = {
        UA_NODEID_NUMERIC(0, UA_NS0ID_WELLKNOWNROLE_ANONYMOUS),
        UA_NODEID_NUMERIC(0, UA_NS0ID_WELLKNOWNROLE_AUTHENTICATEDUSER)
    };

    /* StatusCodes are not bit flags, so they are checked individually
     * instead of OR-ed */
    UA_StatusCode res =
        UA_Server_addRolePermissions(server, *nodeId, secAdmin,
                                     UA_PERMISSIONTYPE_BROWSE |
                                     UA_PERMISSIONTYPE_READROLEPERMISSIONS,
                                     false, false);
    for(size_t i = 0; res == UA_STATUSCODE_GOOD &&
            i < sizeof(publicRoles) / sizeof(publicRoles[0]); i++)
        res = UA_Server_addRolePermissions(server, *nodeId, publicRoles[i],
                                           UA_PERMISSIONTYPE_BROWSE,
                                           false, false);
    return res;
}

/* Browse and Read for the SecurityAdmin only, for the node and its
 * hierarchical children. The nodes of the types and their children are left
 * out. Other instances share them, so they stay visible to everyone. */
static UA_StatusCode
protectSubtree(UA_Server *server, const UA_NodeId *nodeId,
               const UA_ReferenceTypeSet *hierarchicalRefs) {
    const UA_NodeId secAdmin =
        UA_NODEID_NUMERIC(0, UA_NS0ID_WELLKNOWNROLE_SECURITYADMIN);
    UA_StatusCode res =
        UA_Server_addRolePermissions(server, *nodeId, secAdmin,
                                     UA_PERMISSIONTYPE_BROWSE |
                                     UA_PERMISSIONTYPE_READ |
                                     UA_PERMISSIONTYPE_READROLEPERMISSIONS,
                                     false, false);
    if(res != UA_STATUSCODE_GOOD)
        return res;

    UA_BrowseDescription bd;
    UA_BrowseDescription_init(&bd);
    bd.nodeId = *nodeId;
    bd.browseDirection = UA_BROWSEDIRECTION_FORWARD;
    bd.referenceTypeId = UA_NS0ID(HIERARCHICALREFERENCES);
    bd.includeSubtypes = true;
    /* Browse all children, also those that the caller cannot browse */
    UA_BrowseResult br;
    UA_BrowseResult_init(&br);
    lockServer(server);
    br.statusCode = pushSession(server, &server->adminSession);
    if(br.statusCode == UA_STATUSCODE_GOOD) {
        br = browseAll(server, &bd);
        popSession(server);
    }
    unlockServer(server);
    res = br.statusCode;
    for(size_t i = 0; res == UA_STATUSCODE_GOOD && i < br.referencesSize; i++) {
        const UA_ExpandedNodeId *child = &br.references[i].nodeId;
        if(!UA_ExpandedNodeId_isLocal(child) ||
           isTypeNode(server, &child->nodeId, hierarchicalRefs))
            continue;
        res = protectSubtree(server, &child->nodeId, hierarchicalRefs);
    }
    UA_BrowseResult_clear(&br);
    return res;
}

/* OPC UA Part 12 v1.05 §7.2 and §7.10.4: PushManagement is restricted to
 * SecurityAdmin. The configuration Object and its immediate children stay
 * visible, the CertificateGroups children only to SecurityAdmin. The nodes of
 * the types stay visible to everyone. */
UA_StatusCode
UA_GDSReceiver_setRolePermissions(UA_Server *server,
                                  size_t publicVisibleNodesSize,
                                  const UA_NodeId *publicVisibleNodes,
                                  size_t protectedSubtreesSize,
                                  const UA_NodeId *protectedSubtrees,
                                  size_t callObjectIdsSize,
                                  const UA_NodeId *callObjectIds,
                                  size_t methodIdsSize,
                                  const UA_NodeId *methodIds) {
    const UA_NodeId secAdmin =
        UA_NODEID_NUMERIC(0, UA_NS0ID_WELLKNOWNROLE_SECURITYADMIN);
    const UA_NodeId hierarchicalRefsId = UA_NS0ID(HIERARCHICALREFERENCES);
    UA_ReferenceTypeSet hierarchicalRefs;
    lockServer(server);
    UA_StatusCode retval = referenceTypeIndices(server, &hierarchicalRefsId,
                                                &hierarchicalRefs, true);
    unlockServer(server);

    /* Apply the permissions, aborting on the first failure */
    for(size_t i = 0; retval == UA_STATUSCODE_GOOD &&
            i < publicVisibleNodesSize; i++)
        retval = setPublicVisible(server, &publicVisibleNodes[i]);

    for(size_t i = 0; retval == UA_STATUSCODE_GOOD &&
            i < protectedSubtreesSize; i++)
        retval = protectSubtree(server, &protectedSubtrees[i],
                                &hierarchicalRefs);

    for(size_t i = 0; retval == UA_STATUSCODE_GOOD && i < callObjectIdsSize; i++)
        retval = UA_Server_addRolePermissions(server, callObjectIds[i], secAdmin,
                                              UA_PERMISSIONTYPE_CALL,
                                              false, false);

    /* protectSubtree leaves out the Methods of the types. With the Call
     * permission, they get RolePermissions of their own. Thus they need the
     * Browse permission for everyone. */
    for(size_t i = 0; retval == UA_STATUSCODE_GOOD && i < methodIdsSize; i++) {
        retval = UA_Server_addRolePermissions(server, methodIds[i], secAdmin,
                                              UA_PERMISSIONTYPE_CALL,
                                              false, false);
        if(retval == UA_STATUSCODE_GOOD &&
           isTypeNode(server, &methodIds[i], &hierarchicalRefs))
            retval = setPublicVisible(server, &methodIds[i]);
    }
    return retval;
}

static void
toNodeIds(const UA_UInt32 *ids, size_t size, UA_NodeId *nodeIds) {
    for(size_t i = 0; i < size; i++)
        nodeIds[i] = UA_NODEID_NUMERIC(0, ids[i]);
}

UA_StatusCode
initGDSRolePermissions(UA_Server *server) {
    /* The FileType Methods of the TrustLists */
    const UA_UInt32 fileMethodIds[] = {
        UA_NS0ID_SERVERCONFIGURATION_CERTIFICATEGROUPS_DEFAULTAPPLICATIONGROUP_TRUSTLIST_OPEN,
        UA_NS0ID_SERVERCONFIGURATION_CERTIFICATEGROUPS_DEFAULTUSERTOKENGROUP_TRUSTLIST_OPEN,
        UA_NS0ID_SERVERCONFIGURATION_CERTIFICATEGROUPS_DEFAULTAPPLICATIONGROUP_TRUSTLIST_READ,
        UA_NS0ID_SERVERCONFIGURATION_CERTIFICATEGROUPS_DEFAULTUSERTOKENGROUP_TRUSTLIST_READ,
        UA_NS0ID_SERVERCONFIGURATION_CERTIFICATEGROUPS_DEFAULTAPPLICATIONGROUP_TRUSTLIST_WRITE,
        UA_NS0ID_SERVERCONFIGURATION_CERTIFICATEGROUPS_DEFAULTUSERTOKENGROUP_TRUSTLIST_WRITE,
        UA_NS0ID_SERVERCONFIGURATION_CERTIFICATEGROUPS_DEFAULTAPPLICATIONGROUP_TRUSTLIST_CLOSE,
        UA_NS0ID_SERVERCONFIGURATION_CERTIFICATEGROUPS_DEFAULTUSERTOKENGROUP_TRUSTLIST_CLOSE,
        UA_NS0ID_SERVERCONFIGURATION_CERTIFICATEGROUPS_DEFAULTAPPLICATIONGROUP_TRUSTLIST_GETPOSITION,
        UA_NS0ID_SERVERCONFIGURATION_CERTIFICATEGROUPS_DEFAULTUSERTOKENGROUP_TRUSTLIST_GETPOSITION,
        UA_NS0ID_SERVERCONFIGURATION_CERTIFICATEGROUPS_DEFAULTAPPLICATIONGROUP_TRUSTLIST_SETPOSITION,
        UA_NS0ID_SERVERCONFIGURATION_CERTIFICATEGROUPS_DEFAULTUSERTOKENGROUP_TRUSTLIST_SETPOSITION
    };
    const size_t configMethodsSize = GDS_SERVERCONFIGURATION_METHODS;

    /* The ServerConfiguration, its Methods and the CertificateGroups Folder */
    UA_NodeId publicVisible[GDS_SERVERCONFIGURATION_METHODS + 2];
    publicVisible[0] = UA_NS0ID(SERVERCONFIGURATION);
    for(size_t i = 0; i < configMethodsSize; i++)
        publicVisible[1 + i] = UA_NODEID_NUMERIC(0, receiverMethods[i].id);
    publicVisible[1 + configMethodsSize] =
        UA_NS0ID(SERVERCONFIGURATION_CERTIFICATEGROUPS);

    /* The CertificateGroups with all children, and the ServerConfiguration
     * and the TrustLists, whose Methods are called */
    UA_NodeId subtrees[UA_GDSRECEIVER_SERVERTRUSTLISTS];
    UA_NodeId callObjects[UA_GDSRECEIVER_SERVERTRUSTLISTS + 1];
    callObjects[0] = UA_NS0ID(SERVERCONFIGURATION);
    for(size_t i = 0; i < UA_GDSRECEIVER_SERVERTRUSTLISTS; i++) {
        subtrees[i] = UA_NODEID_NUMERIC(0, serverCertificateGroupNodes[i].groupId);
        callObjects[1 + i] =
            UA_NODEID_NUMERIC(0, serverCertificateGroupNodes[i].trustListId);
    }

    /* The Methods of the ServerConfiguration and of the TrustLists */
    UA_NodeId methods[UA_GDSRECEIVER_METHODS + GDS_ARRAY_SIZE(fileMethodIds)];
    UA_NodeId *method = methods;
    for(size_t i = 0; i < UA_GDSRECEIVER_METHODS; i++)
        *method++ = UA_NODEID_NUMERIC(0, receiverMethods[i].id);
    toNodeIds(fileMethodIds, GDS_ARRAY_SIZE(fileMethodIds), method);
    return UA_GDSReceiver_setRolePermissions(
        server, GDS_ARRAY_SIZE(publicVisible), publicVisible,
        GDS_ARRAY_SIZE(subtrees), subtrees,
        GDS_ARRAY_SIZE(callObjects), callObjects,
        GDS_ARRAY_SIZE(methods), methods);
}
#endif

#endif
