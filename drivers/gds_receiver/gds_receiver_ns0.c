/* This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/.
 *
 *    Copyright 2024 (c) Fraunhofer IOSB (Author: Noel Graf)
 *    Copyright 2026 (c) o6 Automation GmbH (Author: Julius Pfrommer)
 */

#include "gds_receiver_internal.h"
#include <open62541/plugin/nodestore.h>

#ifdef UA_ENABLE_DRIVER_GDS_RECEIVER

#define STATIC_NS0ID(ID) {0, UA_NODEIDTYPE_NUMERIC, {UA_NS0ID_##ID}}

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
checkGDSMethodArguments(size_t inputSize, size_t expectedInputSize,
                        size_t outputSize, size_t expectedOutputSize) {
    if(inputSize != expectedInputSize)
        return UA_STATUSCODE_BADTYPEMISMATCH;
    return checkGDSMethodOutputArguments(outputSize, expectedOutputSize);
}

UA_CertificateGroup*
getCertGroup(UA_Server *server, const UA_NodeId *objectId) {
    UA_ServerConfig *sc = UA_Server_getConfig(server);

    static UA_NodeId defaultApplicationTrustList =
        STATIC_NS0ID(SERVERCONFIGURATION_CERTIFICATEGROUPS_DEFAULTAPPLICATIONGROUP_TRUSTLIST);
    static UA_NodeId defaultUserTokenTrustList =
        STATIC_NS0ID(SERVERCONFIGURATION_CERTIFICATEGROUPS_DEFAULTUSERTOKENGROUP_TRUSTLIST);
    static UA_NodeId defaultApplicationGroup =
        STATIC_NS0ID(SERVERCONFIGURATION_CERTIFICATEGROUPS_DEFAULTAPPLICATIONGROUP);
    static UA_NodeId defaultUserTokenGroup =
        STATIC_NS0ID(SERVERCONFIGURATION_CERTIFICATEGROUPS_DEFAULTUSERTOKENGROUP);

    if(UA_NodeId_equal(objectId, &defaultApplicationGroup) ||
       UA_NodeId_equal(objectId, &defaultApplicationTrustList)) {
        return &sc->secureChannelPKI;
    }

    if(UA_NodeId_equal(objectId, &defaultUserTokenGroup) ||
       UA_NodeId_equal(objectId, &defaultUserTokenTrustList)) {
        return &sc->sessionPKI;
    }

    return NULL;
}

static UA_StatusCode
writeGDSNs0VariableArray(UA_Server *server, const UA_NodeId id, void *v,
                         size_t length, const UA_DataType *type) {
    UA_Variant var;
    UA_Variant_init(&var);
    UA_Variant_setArray(&var, v, length, type);
    return UA_Server_writeValue(server, id, var);
}

static UA_StatusCode
writeGDSNs0Variable(UA_Server *server, const UA_NodeId id,
                    void *v, const UA_DataType *type) {
    UA_Variant var;
    UA_Variant_init(&var);
    UA_Variant_setScalar(&var, v, type);
    return UA_Server_writeValue(server, id, var);
}

UA_StatusCode
writeLastUpdateVariable(UA_GDSReceiverContext *ctx, UA_GDSTrustList *tl) {
    UA_Server *server = ((UA_GDSReceiver*)ctx)->drv.server;
    return writeGDSNs0Variable(server, tl->propertyIds.lastUpdateTime,
                               &tl->lastUpdateTime, &UA_TYPES[UA_TYPES_UTCTIME]);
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

static UA_StatusCode
writeGroupVariables(UA_GDSReceiverContext *ctx) {
    UA_Server *server = ((UA_GDSReceiver*)ctx)->drv.server;
    UA_ServerConfig *config = UA_Server_getConfig(server);

    /* Advertise only the certificate types that can be updated. These are the
     * permitted types for UpdateCertificate and CreateSigningRequest. */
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

    UA_String supportedPrivateKeyFormats[2] =
        {UA_STRING("PEM"), UA_STRING("PKCS8")};
    size_t supportedPrivateKeyFormatsSize = 2;

    /* Set variables. The server writes the MaxTrustListSize of the config at
     * startup. Update savedVariableIds when more variables are written. */
    UA_StatusCode retval = UA_STATUSCODE_GOOD;
    retval |= writeGDSNs0VariableArray(server, UA_NS0ID(SERVERCONFIGURATION_SUPPORTEDPRIVATEKEYFORMATS),
                                       supportedPrivateKeyFormats, supportedPrivateKeyFormatsSize,
                                       &UA_TYPES[UA_TYPES_STRING]);

    retval |= writeGDSNs0VariableArray(server, UA_NS0ID(SERVERCONFIGURATION_CERTIFICATEGROUPS_DEFAULTAPPLICATIONGROUP_CERTIFICATETYPES),
                                       certificateTypes, certificateTypesSize,
                                       &UA_TYPES[UA_TYPES_NODEID]);

    /* The file transfer drivers serve OpenCount */
    for(size_t i = 0; i < UA_GDSRECEIVER_SERVERTRUSTLISTS; i++)
        retval |= writeLastUpdateVariable(ctx, &ctx->serverTrustLists[i]);
    return retval;
}

static UA_StatusCode
updateCertificateAction(UA_Server *server,
                        const UA_NodeId *sessionId, void *sessionHandle,
                        const UA_NodeId *methodId, void *methodContext,
                        const UA_NodeId *objectId, void *objectContext,
                        size_t inputSize, const UA_Variant *input,
                        size_t outputSize, UA_Variant *output) {
    UA_StatusCode res = checkGDSMethodArguments(inputSize, 6, outputSize, 1);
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

    UA_NodeId *certificateGroupId = (UA_NodeId *)input[0].data;
    UA_NodeId *certificateTypeId = (UA_NodeId *)input[1].data;
    UA_ByteString *certificate = (UA_ByteString *)input[2].data;
    /* TODO: Process issuer certificates */
    /* UA_ByteString *issuerCertificates = ((UA_ByteString *)input[3].data); */
    /* size_t issuerCertificatesSize = input[3].arrayLength; */
    UA_String *privateKeyFormat = (UA_String *)input[4].data;
    UA_ByteString *privateKey = (UA_ByteString *)input[5].data;

    UA_GDSReceiverContext *ctx = (UA_GDSReceiverContext*)methodContext;
    res =
        UA_GDSReceiver_stageCertificateUpdate(ctx, sessionId,
                                              certificateGroupId,
                                              certificateTypeId, certificate,
                                              privateKeyFormat, privateKey);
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
    UA_StatusCode res = checkGDSMethodArguments(inputSize, 5, outputSize, 1);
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
    UA_StatusCode res = checkGDSMethodArguments(inputSize, 0, outputSize, 1);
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
    UA_StatusCode res = checkGDSMethodArguments(inputSize, 0, outputSize, 0);
    if(res != UA_STATUSCODE_GOOD)
        return res;
    UA_GDSReceiverContext *ctx = (UA_GDSReceiverContext*)methodContext;
    return UA_GDSReceiver_applyChangesForSession(ctx, NULL, sessionId);
}

UA_GDSRECEIVER_METHODCALLBACK(UA_GDSReceiver_addCertificateAction) {
    UA_StatusCode res = checkGDSMethodArguments(inputSize, 2, outputSize, 0);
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
    UA_StatusCode res = checkGDSMethodArguments(inputSize, 2, outputSize, 0);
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
    UA_StatusCode res = checkGDSMethodArguments(inputSize, 1, outputSize, 1);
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
    UA_StatusCode res = checkGDSMethodArguments(inputSize, 1, outputSize, 1);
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

static UA_StatusCode
setMethodCallback(UA_GDSReceiverContext *ctx, UA_NodeId methodId,
                  UA_MethodCallback callback) {
    UA_Server *server = ((UA_GDSReceiver*)ctx)->drv.server;
    UA_StatusCode res = UA_Server_setNodeContext(server, methodId, ctx);
    if(res != UA_STATUSCODE_GOOD)
        return res;
    return UA_Server_setMethodNodeCallback(server, methodId, callback);
}

/* The ServerConfiguration Variables that writeGroupVariables and
 * writeLastUpdateVariable write. The server initializes them to the state
 * without the receiver (no updatable Certificates and PrivateKeys, unknown
 * LastUpdateTime). */
static const UA_UInt32 savedVariableIds[UA_GDSRECEIVER_SAVEDVARIABLES] = {
    UA_NS0ID_SERVERCONFIGURATION_SUPPORTEDPRIVATEKEYFORMATS,
    UA_NS0ID_SERVERCONFIGURATION_CERTIFICATEGROUPS_DEFAULTAPPLICATIONGROUP_CERTIFICATETYPES,
    UA_NS0ID_SERVERCONFIGURATION_CERTIFICATEGROUPS_DEFAULTAPPLICATIONGROUP_TRUSTLIST_LASTUPDATETIME,
    UA_NS0ID_SERVERCONFIGURATION_CERTIFICATEGROUPS_DEFAULTUSERTOKENGROUP_TRUSTLIST_LASTUPDATETIME
};

static void
saveVariables(UA_GDSReceiverContext *ctx) {
    UA_Server *server = ctx->drv.server;
    for(size_t i = 0; i < UA_GDSRECEIVER_SAVEDVARIABLES; i++) {
        UA_Variant *saved = &ctx->savedVariables[i];
        UA_Variant_clear(saved);
        if(UA_Server_readValue(server, UA_NODEID_NUMERIC(0, savedVariableIds[i]),
                               saved) != UA_STATUSCODE_GOOD)
            UA_Variant_clear(saved);
    }
}

static void
restoreVariables(UA_GDSReceiverContext *ctx) {
    UA_Server *server = ctx->drv.server;
    for(size_t i = 0; i < UA_GDSRECEIVER_SAVEDVARIABLES; i++) {
        UA_Variant *saved = &ctx->savedVariables[i];
        if(UA_Variant_isEmpty(saved))
            continue;
        UA_StatusCode res =
            UA_Server_writeValue(server, UA_NODEID_NUMERIC(0, savedVariableIds[i]), *saved);
        if(res != UA_STATUSCODE_GOOD) {
            UA_ServerConfig *sc = UA_Server_getConfig(server);
            UA_LOG_WARNING(sc->logging, UA_LOGCATEGORY_SERVER,
                           "Could not restore the ServerConfiguration variable "
                           "ns=0;i=%u (%s)", (unsigned)savedVariableIds[i],
                           UA_StatusCode_name(res));
        }
        UA_Variant_clear(saved);
    }
}

void
UA_GDSReceiver_clearSavedVariables(UA_GDSReceiverContext *ctx) {
    for(size_t i = 0; i < UA_GDSRECEIVER_SAVEDVARIABLES; i++)
        UA_Variant_clear(&ctx->savedVariables[i]);
}

UA_StatusCode
initNS0PushManagement(UA_GDSReceiverContext *ctx) {
    /* Set variables */
    saveVariables(ctx);
    UA_StatusCode retval = writeGroupVariables(ctx);

    /* Set method callbacks */
    retval |= setMethodCallback(ctx, UA_NS0ID(SERVERCONFIGURATION_UPDATECERTIFICATE), updateCertificateAction);
    retval |= setMethodCallback(ctx, UA_NS0ID(SERVERCONFIGURATION_CREATESIGNINGREQUEST), createSigningRequestAction);
    retval |= setMethodCallback(ctx, UA_NS0ID(SERVERCONFIGURATION_GETREJECTEDLIST), getRejectedListAction);
    retval |= setMethodCallback(ctx, UA_NS0ID(SERVERCONFIGURATION_APPLYCHANGES), applyChangesAction);
    retval |= setMethodCallback(ctx, UA_NS0ID(SERVERCONFIGURATION_CERTIFICATEGROUPS_DEFAULTAPPLICATIONGROUP_TRUSTLIST_ADDCERTIFICATE), UA_GDSReceiver_addCertificateAction);
    retval |= setMethodCallback(ctx, UA_NS0ID(SERVERCONFIGURATION_CERTIFICATEGROUPS_DEFAULTUSERTOKENGROUP_TRUSTLIST_ADDCERTIFICATE), UA_GDSReceiver_addCertificateAction);
    retval |= setMethodCallback(ctx, UA_NS0ID(SERVERCONFIGURATION_CERTIFICATEGROUPS_DEFAULTAPPLICATIONGROUP_TRUSTLIST_REMOVECERTIFICATE), UA_GDSReceiver_removeCertificateAction);
    retval |= setMethodCallback(ctx, UA_NS0ID(SERVERCONFIGURATION_CERTIFICATEGROUPS_DEFAULTUSERTOKENGROUP_TRUSTLIST_REMOVECERTIFICATE), UA_GDSReceiver_removeCertificateAction);
    retval |= setMethodCallback(ctx, UA_NS0ID(SERVERCONFIGURATION_CERTIFICATEGROUPS_DEFAULTAPPLICATIONGROUP_TRUSTLIST_OPENWITHMASKS), UA_GDSReceiver_openWithMasksAction);
    retval |= setMethodCallback(ctx, UA_NS0ID(SERVERCONFIGURATION_CERTIFICATEGROUPS_DEFAULTUSERTOKENGROUP_TRUSTLIST_OPENWITHMASKS), UA_GDSReceiver_openWithMasksAction);
    retval |= setMethodCallback(ctx, UA_NS0ID(SERVERCONFIGURATION_CERTIFICATEGROUPS_DEFAULTAPPLICATIONGROUP_TRUSTLIST_CLOSEANDUPDATE), UA_GDSReceiver_closeAndUpdateAction);
    retval |= setMethodCallback(ctx, UA_NS0ID(SERVERCONFIGURATION_CERTIFICATEGROUPS_DEFAULTUSERTOKENGROUP_TRUSTLIST_CLOSEANDUPDATE), UA_GDSReceiver_closeAndUpdateAction);
    if(retval != UA_STATUSCODE_GOOD)
        clearNS0PushManagement(ctx);
    return retval;
}

void
clearNS0PushManagement(UA_GDSReceiverContext *ctx) {
    UA_Server *server = ((UA_GDSReceiver*)ctx)->drv.server;
    static const UA_UInt32 methodIds[] = {
        UA_NS0ID_SERVERCONFIGURATION_UPDATECERTIFICATE,
        UA_NS0ID_SERVERCONFIGURATION_CREATESIGNINGREQUEST,
        UA_NS0ID_SERVERCONFIGURATION_GETREJECTEDLIST,
        UA_NS0ID_SERVERCONFIGURATION_APPLYCHANGES,
        UA_NS0ID_SERVERCONFIGURATION_CERTIFICATEGROUPS_DEFAULTAPPLICATIONGROUP_TRUSTLIST_ADDCERTIFICATE,
        UA_NS0ID_SERVERCONFIGURATION_CERTIFICATEGROUPS_DEFAULTUSERTOKENGROUP_TRUSTLIST_ADDCERTIFICATE,
        UA_NS0ID_SERVERCONFIGURATION_CERTIFICATEGROUPS_DEFAULTAPPLICATIONGROUP_TRUSTLIST_REMOVECERTIFICATE,
        UA_NS0ID_SERVERCONFIGURATION_CERTIFICATEGROUPS_DEFAULTUSERTOKENGROUP_TRUSTLIST_REMOVECERTIFICATE,
        UA_NS0ID_SERVERCONFIGURATION_CERTIFICATEGROUPS_DEFAULTAPPLICATIONGROUP_TRUSTLIST_OPENWITHMASKS,
        UA_NS0ID_SERVERCONFIGURATION_CERTIFICATEGROUPS_DEFAULTUSERTOKENGROUP_TRUSTLIST_OPENWITHMASKS,
        UA_NS0ID_SERVERCONFIGURATION_CERTIFICATEGROUPS_DEFAULTAPPLICATIONGROUP_TRUSTLIST_CLOSEANDUPDATE,
        UA_NS0ID_SERVERCONFIGURATION_CERTIFICATEGROUPS_DEFAULTUSERTOKENGROUP_TRUSTLIST_CLOSEANDUPDATE
    };

    for(size_t i = 0; i < sizeof(methodIds) / sizeof(methodIds[0]); i++) {
        UA_NodeId methodId = UA_NODEID_NUMERIC(0, methodIds[i]);
        UA_Server_setMethodNodeCallback(server, methodId, NULL);
        UA_Server_setNodeContext(server, methodId, NULL);
    }

    /* The FileType Properties of the TrustLists are restored by the file
     * transfer drivers */
    restoreVariables(ctx);
}

#ifdef UA_ENABLE_RBAC
/* OPC UA Part 12 v1.05 §7.2 and §7.10.4: PushManagement is restricted to
 * SecurityAdmin. The configuration Object and its immediate children stay
 * visible, the CertificateGroups children only to SecurityAdmin. */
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
    const UA_NodeId publicRoles[] = {
        UA_NODEID_NUMERIC(0, UA_NS0ID_WELLKNOWNROLE_ANONYMOUS),
        UA_NODEID_NUMERIC(0, UA_NS0ID_WELLKNOWNROLE_AUTHENTICATEDUSER)
    };

    /* Apply the permissions, aborting on the first failure. StatusCodes are
     * not bit flags, so they are checked individually instead of OR-ed. */
    UA_StatusCode retval = UA_STATUSCODE_GOOD;
    for(size_t i = 0; i < publicVisibleNodesSize; i++) {
        retval = UA_Server_addRolePermissions(server,
                                              publicVisibleNodes[i],
                                              secAdmin,
                                              UA_PERMISSIONTYPE_BROWSE |
                                              UA_PERMISSIONTYPE_READROLEPERMISSIONS,
                                              false, false);
        if(retval != UA_STATUSCODE_GOOD)
            return retval;
        for(size_t j = 0; j < sizeof(publicRoles) / sizeof(publicRoles[0]); j++) {
            retval = UA_Server_addRolePermissions(server,
                                                  publicVisibleNodes[i],
                                                  publicRoles[j],
                                                  UA_PERMISSIONTYPE_BROWSE,
                                                  false, false);
            if(retval != UA_STATUSCODE_GOOD)
                return retval;
        }
    }

    for(size_t i = 0; i < protectedSubtreesSize; i++) {
        retval = UA_Server_addRolePermissions(server,
                                              protectedSubtrees[i],
                                              secAdmin,
                                              UA_PERMISSIONTYPE_BROWSE |
                                              UA_PERMISSIONTYPE_READ |
                                              UA_PERMISSIONTYPE_READROLEPERMISSIONS,
                                              false, true);
        if(retval != UA_STATUSCODE_GOOD)
            return retval;
    }

    for(size_t i = 0; i < callObjectIdsSize; i++) {
        retval = UA_Server_addRolePermissions(server,
                                              callObjectIds[i],
                                              secAdmin,
                                              UA_PERMISSIONTYPE_CALL,
                                              false, false);
        if(retval != UA_STATUSCODE_GOOD)
            return retval;
    }

    for(size_t i = 0; i < methodIdsSize; i++) {
        retval = UA_Server_addRolePermissions(server,
                                              methodIds[i],
                                              secAdmin,
                                              UA_PERMISSIONTYPE_CALL,
                                              false, false);
        if(retval != UA_STATUSCODE_GOOD)
            return retval;
    }
    return retval;
}

#define GDS_ARRAY_SIZE(a) (sizeof(a) / sizeof((a)[0]))

static void
toNodeIds(const UA_UInt32 *ids, size_t size, UA_NodeId *nodeIds) {
    for(size_t i = 0; i < size; i++)
        nodeIds[i] = UA_NODEID_NUMERIC(0, ids[i]);
}

UA_StatusCode
initGDSRolePermissions(UA_Server *server) {
    const UA_UInt32 publicVisibleNodes[] = {
        UA_NS0ID_SERVERCONFIGURATION,
        UA_NS0ID_SERVERCONFIGURATION_UPDATECERTIFICATE,
        UA_NS0ID_SERVERCONFIGURATION_CREATESIGNINGREQUEST,
        UA_NS0ID_SERVERCONFIGURATION_GETREJECTEDLIST,
        UA_NS0ID_SERVERCONFIGURATION_APPLYCHANGES,
        UA_NS0ID_SERVERCONFIGURATION_CERTIFICATEGROUPS
    };

    const UA_UInt32 protectedSubtrees[] = {
        UA_NS0ID_SERVERCONFIGURATION_CERTIFICATEGROUPS_DEFAULTAPPLICATIONGROUP,
        UA_NS0ID_SERVERCONFIGURATION_CERTIFICATEGROUPS_DEFAULTUSERTOKENGROUP
    };

    const UA_UInt32 callObjectIds[] = {
        UA_NS0ID_SERVERCONFIGURATION,
        UA_NS0ID_SERVERCONFIGURATION_CERTIFICATEGROUPS_DEFAULTAPPLICATIONGROUP_TRUSTLIST,
        UA_NS0ID_SERVERCONFIGURATION_CERTIFICATEGROUPS_DEFAULTUSERTOKENGROUP_TRUSTLIST
    };

    const UA_UInt32 methodIds[] = {
        UA_NS0ID_SERVERCONFIGURATION_UPDATECERTIFICATE,
        UA_NS0ID_SERVERCONFIGURATION_CREATESIGNINGREQUEST,
        UA_NS0ID_SERVERCONFIGURATION_GETREJECTEDLIST,
        UA_NS0ID_SERVERCONFIGURATION_APPLYCHANGES,
        UA_NS0ID_SERVERCONFIGURATION_CERTIFICATEGROUPS_DEFAULTAPPLICATIONGROUP_TRUSTLIST_ADDCERTIFICATE,
        UA_NS0ID_SERVERCONFIGURATION_CERTIFICATEGROUPS_DEFAULTUSERTOKENGROUP_TRUSTLIST_ADDCERTIFICATE,
        UA_NS0ID_SERVERCONFIGURATION_CERTIFICATEGROUPS_DEFAULTAPPLICATIONGROUP_TRUSTLIST_REMOVECERTIFICATE,
        UA_NS0ID_SERVERCONFIGURATION_CERTIFICATEGROUPS_DEFAULTUSERTOKENGROUP_TRUSTLIST_REMOVECERTIFICATE,
        UA_NS0ID_SERVERCONFIGURATION_CERTIFICATEGROUPS_DEFAULTAPPLICATIONGROUP_TRUSTLIST_OPENWITHMASKS,
        UA_NS0ID_SERVERCONFIGURATION_CERTIFICATEGROUPS_DEFAULTUSERTOKENGROUP_TRUSTLIST_OPENWITHMASKS,
        UA_NS0ID_SERVERCONFIGURATION_CERTIFICATEGROUPS_DEFAULTAPPLICATIONGROUP_TRUSTLIST_CLOSEANDUPDATE,
        UA_NS0ID_SERVERCONFIGURATION_CERTIFICATEGROUPS_DEFAULTUSERTOKENGROUP_TRUSTLIST_CLOSEANDUPDATE,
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

    UA_NodeId publicVisible[GDS_ARRAY_SIZE(publicVisibleNodes)];
    UA_NodeId subtrees[GDS_ARRAY_SIZE(protectedSubtrees)];
    UA_NodeId callObjects[GDS_ARRAY_SIZE(callObjectIds)];
    UA_NodeId methods[GDS_ARRAY_SIZE(methodIds)];
    toNodeIds(publicVisibleNodes, GDS_ARRAY_SIZE(publicVisibleNodes),
              publicVisible);
    toNodeIds(protectedSubtrees, GDS_ARRAY_SIZE(protectedSubtrees), subtrees);
    toNodeIds(callObjectIds, GDS_ARRAY_SIZE(callObjectIds), callObjects);
    toNodeIds(methodIds, GDS_ARRAY_SIZE(methodIds), methods);
    return UA_GDSReceiver_setRolePermissions(
        server, GDS_ARRAY_SIZE(publicVisible), publicVisible,
        GDS_ARRAY_SIZE(subtrees), subtrees,
        GDS_ARRAY_SIZE(callObjects), callObjects,
        GDS_ARRAY_SIZE(methods), methods);
}
#endif

#endif
