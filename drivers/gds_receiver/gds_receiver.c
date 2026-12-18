/* This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/.
 *
 *    Copyright 2024 (c) Fraunhofer IOSB (Author: Noel Graf)
 *    Copyright 2026 (c) o6 Automation GmbH (Author: Julius Pfrommer)
 */

#include <open62541/plugin/certificategroup_default.h>
#include "gds_receiver_internal.h"
#include "../gds_common/gds_common.h"

#ifdef UA_ENABLE_DRIVER_GDS_RECEIVER

#include <open62541/driver/file_transfer.h>

#define UA_SHA1_LENGTH 20
#define STATIC_NS0ID(ID) {0, UA_NODEIDTYPE_NUMERIC, {UA_NS0ID_##ID}}

static const UA_NodeId defaultApplicationGroup =
    STATIC_NS0ID(SERVERCONFIGURATION_CERTIFICATEGROUPS_DEFAULTAPPLICATIONGROUP);

typedef enum UA_GDSTransactionChanges {
    UA_GDSTRANSACTIONCHANGES_NOTHING = 0,
    UA_GDSTRANSACTIONCHANGES_TRUSTLIST,
    UA_GDSTRANSACTIONCHANGES_CERTIFICATE,
    UA_GDSTRANSACTIONCHANGES_BOTH,
} UA_GDSTransactionChanges;

static UA_StatusCode
applyChanges(UA_GDSReceiverContext *ctx);

/* AddCertificate and RemoveCertificate cannot be called while the TrustList is
 * open (Part 12, 7.8.2.6 and 7.8.2.7) */
static UA_StatusCode
checkTrustListClosed(UA_GDSTrustList *tl) {
    UA_GDSTrustListHandle *h;
    LIST_FOREACH(h, &tl->handles, entry) {
        if(h->mode == (UA_OPENFILEMODE_WRITE | UA_OPENFILEMODE_ERASEEXISTING))
            return UA_STATUSCODE_BADINVALIDSTATE;
    }
    if(!LIST_EMPTY(&tl->handles))
        return UA_STATUSCODE_BADNOTWRITABLE;
    return UA_STATUSCODE_GOOD;
}

UA_Boolean
UA_GDSReceiver_hasTrustList(const UA_CertificateGroup *certGroup) {
    return certGroup->getTrustList && certGroup->setTrustList &&
        certGroup->addToTrustList && certGroup->removeFromTrustList &&
        certGroup->getCertificateCrls;
}

UA_StatusCode
UA_GDSCertificateGroupInfo_getTrustList(const UA_GDSCertificateGroupInfo *info,
                                        UA_Server *server,
                                        UA_TrustListDataType *trustList) {
    if(!info->hasTrustList)
        return UA_STATUSCODE_BADNOTSUPPORTED;
    if(info->certGroup)
        return info->certGroup->getTrustList(info->certGroup, trustList);
    return UA_GDSManagedApplication_getTrustList(server, info->application,
                                                 &info->group, trustList);
}

/********************/
/* GDS Transaction  */
/********************/

UA_StatusCode
UA_GDSTransaction_init(UA_GDSTransaction *transaction,
                       const UA_NodeId sessionId,
                       const UA_NodeId *configurationId) {
    if(!transaction || !configurationId)
        return UA_STATUSCODE_BADINTERNALERROR;

    memset(transaction, 0, sizeof(UA_GDSTransaction));

    UA_StatusCode res = UA_NodeId_copy(&sessionId, &transaction->sessionId);
    if(res == UA_STATUSCODE_GOOD)
        res = UA_NodeId_copy(configurationId, &transaction->configurationId);
    if(res != UA_STATUSCODE_GOOD) {
        UA_NodeId_clear(&transaction->sessionId);
        return res;
    }
    transaction->state = UA_GDSTRANSACTIONSTATE_PENDING;
    transaction->applyChangesQueued = false;

    return UA_STATUSCODE_GOOD;
}

/* Returns the CertificateGroup from the transaction or NULL if the transaction
 * does not have it */
static UA_CertificateGroup*
UA_GDSTransaction_findCertificateGroup(UA_GDSTransaction *transaction,
                                       const UA_NodeId *certificateGroupId) {
    for(size_t i = 0; i < transaction->certGroupSize; i++) {
        UA_CertificateGroup *group = &transaction->certGroups[i];
        if(UA_NodeId_equal(&group->certificateGroupId, certificateGroupId))
            return group;
    }
    return NULL;
}

/* Returns the staged CertificateGroup from the transaction. If absent,
 * it is created with a copy of the current TrustList. */
static UA_CertificateGroup*
UA_GDSTransaction_getCertificateGroup(UA_GDSTransaction *transaction,
                                      UA_Server *server,
                                      const UA_NodeId *certificateGroupId,
                                      const UA_GDSCertificateGroupInfo *info) {
    if(!transaction || !info->hasTrustList)
        return NULL;

    /* Check if transaction was initialized */
    if(transaction->state != UA_GDSTRANSACTIONSTATE_PENDING)
        return NULL;

    UA_CertificateGroup *group =
        UA_GDSTransaction_findCertificateGroup(transaction, certificateGroupId);
    if(group)
        return group;

    /* If the certGroup does not exist, create a new one */
    UA_CertificateGroup *newGroups = (UA_CertificateGroup*)
        UA_realloc(transaction->certGroups,
                   (transaction->certGroupSize + 1) * sizeof(UA_CertificateGroup));
    if(!newGroups)
        return NULL;
    transaction->certGroups = newGroups;

    transaction->certGroupSize++;

    UA_CertificateGroup* newGroup = (UA_CertificateGroup*)
        &transaction->certGroups[transaction->certGroupSize-1];
    memset(newGroup, 0, sizeof(UA_CertificateGroup));

    UA_TrustListDataType trustList;
    UA_TrustListDataType_init(&trustList);
    trustList.specifiedLists = UA_TRUSTLISTMASKS_ALL;
    UA_StatusCode res =
        UA_GDSCertificateGroupInfo_getTrustList(info, server, &trustList);
    if(res != UA_STATUSCODE_GOOD) {
        UA_TrustListDataType_clear(&trustList);
        transaction->certGroupSize--;
        return NULL;
    }

    /* Set up the parameters */
    UA_KeyValuePair params[1] = {{{0, UA_STRING_STATIC("max-trust-listsize")}, {0}}};
    UA_KeyValueMap paramsMap = {1, params};
    UA_UInt32 maxSize = info->maxTrustListSize;
    UA_Variant_setScalar(&params[0].value, &maxSize, &UA_TYPES[UA_TYPES_UINT32]);

    /* Initialize the CertificateGroup */
    res = UA_CertificateGroup_Memorystore(
        newGroup, (UA_NodeId*)(uintptr_t)certificateGroupId, &trustList,
        UA_Server_getConfig(server)->logging, &paramsMap);

    UA_TrustListDataType_clear(&trustList);
    if(res != UA_STATUSCODE_GOOD) {
        transaction->certGroupSize--;
        return NULL;
    }
    return newGroup;
}

static void
UA_GDSCertificateInfo_clear(UA_GDSCertificateInfo *info) {
    UA_ByteString_clear(&info->certificate);
    UA_Array_delete(info->issuerCertificates, info->issuerCertificatesSize,
                    &UA_TYPES[UA_TYPES_BYTESTRING]);
    UA_String_clear(&info->privateKeyFormat);
    UA_ByteString_memZero(&info->privateKey);
    UA_ByteString_clear(&info->privateKey);
    UA_NodeId_clear(&info->certificateGroup);
    UA_NodeId_clear(&info->certificateType);
    memset(info, 0, sizeof(UA_GDSCertificateInfo));
}

/* Stage a copy of the certificate in the pending transaction. It replaces
 * the staged certificate of the same CertificateGroup and CertificateType. */
static UA_StatusCode
UA_GDSTransaction_addCertificateInfo(UA_GDSTransaction *transaction,
                                     const UA_GDSCertificateInfo *info) {
    if(!transaction || !info)
        return UA_STATUSCODE_BADINTERNALERROR;

    /* Check if transaction was initialized */
    if(transaction->state != UA_GDSTRANSACTIONSTATE_PENDING)
        return UA_STATUSCODE_BADINVALIDSTATE;

    UA_GDSCertificateInfo staged;
    memset(&staged, 0, sizeof(UA_GDSCertificateInfo));
    UA_StatusCode res = UA_ByteString_copy(&info->certificate, &staged.certificate);
    res |= UA_Array_copy(info->issuerCertificates, info->issuerCertificatesSize,
                         (void**)&staged.issuerCertificates,
                         &UA_TYPES[UA_TYPES_BYTESTRING]);
    if(res == UA_STATUSCODE_GOOD)
        staged.issuerCertificatesSize = info->issuerCertificatesSize;
    res |= UA_String_copy(&info->privateKeyFormat, &staged.privateKeyFormat);
    res |= UA_ByteString_copy(&info->privateKey, &staged.privateKey);
    res |= UA_NodeId_copy(&info->certificateGroup, &staged.certificateGroup);
    res |= UA_NodeId_copy(&info->certificateType, &staged.certificateType);
    if(res != UA_STATUSCODE_GOOD) {
        UA_GDSCertificateInfo_clear(&staged);
        return UA_STATUSCODE_BADOUTOFMEMORY;
    }

    /* Replace the entry with the same certificateGroupId and certificateTypeId */
    for(size_t i = 0; i < transaction->certificateInfosSize; i++) {
        UA_GDSCertificateInfo *certInfo = &transaction->certificateInfos[i];
        if(!UA_NodeId_equal(&certInfo->certificateGroup, &staged.certificateGroup) ||
           !UA_NodeId_equal(&certInfo->certificateType, &staged.certificateType))
            continue;
        UA_GDSCertificateInfo_clear(certInfo);
        *certInfo = staged;
        return UA_STATUSCODE_GOOD;
    }

    UA_GDSCertificateInfo *newCertInfos = (UA_GDSCertificateInfo *)
        UA_realloc(transaction->certificateInfos,
                   (transaction->certificateInfosSize + 1) * sizeof(UA_GDSCertificateInfo));
    if(!newCertInfos) {
        UA_GDSCertificateInfo_clear(&staged);
        return UA_STATUSCODE_BADOUTOFMEMORY;
    }
    transaction->certificateInfos = newCertInfos;
    transaction->certificateInfos[transaction->certificateInfosSize] = staged;
    transaction->certificateInfosSize++;
    return UA_STATUSCODE_GOOD;
}

void
UA_GDSTransaction_clear(UA_GDSTransaction *transaction) {
    if(!transaction)
        return;

    transaction->state = UA_GDSTRANSACTIONSTATE_FRESH;
    UA_NodeId_clear(&transaction->sessionId);
    UA_NodeId_clear(&transaction->configurationId);

    if(transaction->certGroups) {
        for(size_t i = 0; i < transaction->certGroupSize; i++) {
            transaction->certGroups[i].clear(&transaction->certGroups[i]);
        }
        UA_free(transaction->certGroups);
        transaction->certGroupSize = 0;
        transaction->certGroups = NULL;
    }

    if(transaction->certificateInfos) {
        for(size_t i = 0; i < transaction->certificateInfosSize; i++)
            UA_GDSCertificateInfo_clear(&transaction->certificateInfos[i]);
        UA_free(transaction->certificateInfos);
        transaction->certificateInfosSize = 0;
        transaction->certificateInfos = NULL;
    }
}

/********************/
/*   GDS Manager    */
/********************/

static UA_Boolean
transactionPending(UA_GDSReceiverContext *ctx) {
    return ctx->transaction.state != UA_GDSTRANSACTIONSTATE_FRESH;
}

UA_StatusCode
UA_GDSReceiver_applyChangesForSession(UA_GDSReceiverContext *ctx,
                                     const UA_NodeId *configurationId,
                                     const UA_NodeId *sessionId) {
    UA_GDSTransaction *transaction = &ctx->transaction;
    /* A fresh transaction has no owning session. Check the state first, so
     * that the session comparison does not hide Bad_NothingToDo. The
     * transaction of another Object has no changes for this Object. */
    if(transaction->state == UA_GDSTRANSACTIONSTATE_FRESH ||
       !UA_NodeId_equal(&transaction->configurationId, configurationId))
        return UA_STATUSCODE_BADNOTHINGTODO;
    if(!UA_NodeId_equal(&transaction->sessionId, sessionId))
        return UA_STATUSCODE_BADUSERACCESSDENIED;
    return applyChanges(ctx);
}

/* Is the result of the validation process of Part 4 accepted for a certificate
 * that is put into the TrustList or that the Server uses? */
static UA_Boolean
verificationAccepted(UA_StatusCode res) {
    /* Bad_CertificateUntrusted: The chain is complete, but no certificate in
     * it is trusted. Adding the certificate makes it trusted. The Server does
     * not need to trust its own certificate. The issuer CAs of a TrustList are
     * not trusted (Part 4, 6.1.3).
     *
     * Bad_Certificate(Issuer)TimeInvalid: Suppressible errors are ignored. The
     * validity period is checked after all other steps, so the other steps
     * passed. */
    return res == UA_STATUSCODE_GOOD ||
        res == UA_STATUSCODE_BADCERTIFICATEUNTRUSTED ||
        res == UA_STATUSCODE_BADCERTIFICATETIMEINVALID ||
        res == UA_STATUSCODE_BADCERTIFICATEISSUERTIMEINVALID;
}

/* Evaluate the result of the validation process of Part 4 for a certificate
 * that is put into the TrustList or that the Server uses */
static UA_StatusCode
checkVerificationResult(UA_ServerConfig *sc, UA_StatusCode res, const char *method) {
    if(res == UA_STATUSCODE_BADCERTIFICATETIMEINVALID ||
       res == UA_STATUSCODE_BADCERTIFICATEISSUERTIMEINVALID)
        UA_LOG_WARNING(sc->logging, UA_LOGCATEGORY_SERVER,
                       "%s: Ignoring the suppressible error %s",
                       method, UA_StatusCode_name(res));
    if(verificationAccepted(res))
        return UA_STATUSCODE_GOOD;
    UA_LOG_ERROR(sc->logging, UA_LOGCATEGORY_SERVER,
                 "%s: The certificate is not valid (%s)",
                 method, UA_StatusCode_name(res));
    return res;
}

/* Check the KeyUsage of an application certificate of a CertificateGroup
 * with the Purpose ApplicationCertificateType (Part 6, 6.2.2). The validation
 * rules of other Purposes are not defined (Part 12, 7.8.2.5). Part 4, 6.1.3
 * allows to suppress the Certificate Usage error unless the certificate
 * indicates that the usage is mandatory. The KeyUsage required by Part 6
 * counts as mandatory, so the error is not suppressed, also if the extension
 * is not critical. Called after the validation of Part 4 to keep the order of
 * its steps. */
static UA_StatusCode
checkApplicationKeyUsage(UA_ServerConfig *sc, const UA_ByteString *certificate,
                         const char *method) {
    UA_StatusCode res = UA_CertificateUtils_checkApplicationKeyUsage(certificate);
    if(res != UA_STATUSCODE_GOOD)
        UA_LOG_ERROR(sc->logging, UA_LOGCATEGORY_SERVER,
                     "%s: The KeyUsage of the certificate does not meet the "
                     "requirements of an application certificate (%s)",
                     method, UA_StatusCode_name(res));
    return res;
}

/* The TrustList that applies after ApplyChanges: the TrustList in the
 * transaction or the current TrustList */
static UA_StatusCode
getStagedTrustList(UA_GDSReceiverContext *ctx,
                   const UA_NodeId *certificateGroupId,
                   const UA_GDSCertificateGroupInfo *info,
                   UA_TrustListDataType *trustList) {
    UA_TrustListDataType_init(trustList);
    trustList->specifiedLists = UA_TRUSTLISTMASKS_ALL;
    UA_CertificateGroup *staged =
        UA_GDSTransaction_findCertificateGroup(&ctx->transaction,
                                               certificateGroupId);
    if(staged)
        return staged->getTrustList(staged, trustList);
    return UA_GDSCertificateGroupInfo_getTrustList(info, ctx->drv.server,
                                                   trustList);
}

/* Verify every certificate of the TrustList after the update with the
 * validation process of Part 4 (Part 12, 7.8.2.5). The update replaces the
 * specified lists of the staged or the current TrustList. */
static UA_StatusCode
verifyTrustListUpdate(UA_GDSReceiverContext *ctx,
                      const UA_NodeId *certificateGroupId,
                      const UA_GDSCertificateGroupInfo *info,
                      const UA_TrustListDataType *update) {
    UA_ServerConfig *sc = UA_Server_getConfig(ctx->drv.server);
    UA_TrustListDataType trustList;
    UA_StatusCode res =
        getStagedTrustList(ctx, certificateGroupId, info, &trustList);
    if(res == UA_STATUSCODE_GOOD)
        res = UA_TrustListDataType_set(update, &trustList);

    /* The issuer list contains CA certificates only (Part 12, 7.8.2.8) */
    for(size_t i = 0; i < trustList.issuerCertificatesSize &&
            res == UA_STATUSCODE_GOOD; i++) {
        if(UA_CertificateUtils_checkCA(&trustList.issuerCertificates[i]) !=
           UA_STATUSCODE_GOOD) {
            UA_LOG_ERROR(sc->logging, UA_LOGCATEGORY_SERVER,
                         "CloseAndUpdate: An issuer certificate is not a CA");
            res = UA_STATUSCODE_BADCERTIFICATEINVALID;
        }
    }

    const UA_ByteString *certificates[2] =
        {trustList.trustedCertificates, trustList.issuerCertificates};
    size_t certificatesSize[2] =
        {trustList.trustedCertificatesSize, trustList.issuerCertificatesSize};
    for(size_t i = 0; i < 2 && res == UA_STATUSCODE_GOOD; i++) {
        for(size_t j = 0; j < certificatesSize[i] && res == UA_STATUSCODE_GOOD; j++) {
            const UA_ByteString *cert = &certificates[i][j];
            res = UA_CertificateUtils_verifyTrustListCertificate(
                &trustList, cert, sc->logging);
            res = checkVerificationResult(sc, res, "CloseAndUpdate");

            /* The trusted list contains application and CA certificates. The
             * issuer list contains CA certificates only. */
            if(res == UA_STATUSCODE_GOOD && i == 0 &&
               UA_CertificateUtils_checkCA(cert) != UA_STATUSCODE_GOOD)
                res = checkApplicationKeyUsage(sc, cert, "CloseAndUpdate");
        }
    }
    UA_TrustListDataType_clear(&trustList);
    return res;
}

UA_StatusCode
UA_GDSReceiver_closeAndUpdateTrustList(UA_GDSReceiverContext *ctx,
                                      UA_GDSTrustList *tl,
                                      const UA_NodeId *sessionId,
                                      UA_UInt32 fileHandle,
                                      UA_Variant *output) {
    if(!tl->driver)
        return UA_STATUSCODE_BADINVALIDSTATE;
    UA_Byte mode = 0;
    UA_UInt32 backendHandle = 0;
    UA_StatusCode retval =
        UA_FileTransferDriver_getHandleInfo(tl->driver, tl->objectId, sessionId,
                                            fileHandle, &mode, &backendHandle);
    if(retval != UA_STATUSCODE_GOOD)
        return retval;
    if(mode != (UA_OPENFILEMODE_WRITE | UA_OPENFILEMODE_ERASEEXISTING))
        return UA_STATUSCODE_BADINVALIDSTATE;
    /* A write handle belongs to the transaction of its Session */
    if(ctx->transaction.state != UA_GDSTRANSACTIONSTATE_PENDING ||
       !UA_NodeId_equal(&ctx->transaction.sessionId, sessionId))
        return UA_STATUSCODE_BADINVALIDSTATE;
    UA_GDSTrustListHandle *h = UA_GDSTrustList_findHandle(tl, backendHandle);
    if(!h)
        return UA_STATUSCODE_BADINTERNALERROR;
    UA_GDSCertificateGroupInfo info;
    retval = UA_GDSTrustList_getCertificateGroupInfo(tl, &info);
    if(retval != UA_STATUSCODE_GOOD)
        return retval;

    /* Decode first, a failure stages nothing in the transaction */
    UA_TrustListDataType trustList;
    retval = UA_decodeBinary(&h->data, &trustList,
                             &UA_TYPES[UA_TYPES_TRUSTLISTDATATYPE], NULL);
    if(retval != UA_STATUSCODE_GOOD) {
        UA_TrustListDataType_clear(&trustList);
        return UA_STATUSCODE_BADDECODINGERROR;
    }

    /* Verify the new TrustList before it is staged. The validation rules of
     * Purposes other than the ApplicationCertificateType are not defined
     * (Part 12, 7.8.2.5). */
    if(UA_GDSCertificateGroupInfo_hasApplicationPurpose(&info, ctx->drv.server)) {
        retval = verifyTrustListUpdate(ctx, &tl->certificateGroupId, &info,
                                       &trustList);
        if(retval != UA_STATUSCODE_GOOD) {
            UA_TrustListDataType_clear(&trustList);
            return retval;
        }
    }

    UA_CertificateGroup *transactionCertGroup =
        UA_GDSTransaction_getCertificateGroup(&ctx->transaction, ctx->drv.server,
                                              &tl->certificateGroupId, &info);
    if(!transactionCertGroup) {
        UA_TrustListDataType_clear(&trustList);
        return UA_STATUSCODE_BADINTERNALERROR;
    }

    retval = transactionCertGroup->setTrustList(transactionCertGroup, &trustList);
    UA_TrustListDataType_clear(&trustList);
    if(retval != UA_STATUSCODE_GOOD)
        return retval;

    /* The staged TrustList keeps the transaction when the handle closes */
    retval = UA_FileTransferDriver_closeHandle(tl->driver, tl->objectId,
                                               sessionId, fileHandle);
    if(retval != UA_STATUSCODE_GOOD)
        return retval;

    /* Output arg, indicates that the ApplyChanges Method shall be called before
     * the new trust list will be used. */
    UA_Boolean applyChangesRequired = true;
    return UA_Variant_setScalarCopy(output, &applyChangesRequired,
                                    &UA_TYPES[UA_TYPES_BOOLEAN]);
}

/* Verify the certificate in a new CertificateGroup with the TrustList. The
 * new CertificateGroup keeps failed certificates out of the rejected list of
 * the CertificateGroup. */
static UA_StatusCode
verifyWithTrustList(const UA_NodeId *certificateGroupId,
                    const UA_TrustListDataType *trustList,
                    const UA_Logger *logging,
                    const UA_ByteString *certificate) {
    UA_CertificateGroup copy;
    memset(&copy, 0, sizeof(UA_CertificateGroup));
    UA_StatusCode res =
        UA_CertificateGroup_Memorystore(&copy,
                                        (UA_NodeId*)(uintptr_t)certificateGroupId,
                                        trustList, logging, NULL);
    if(res != UA_STATUSCODE_GOOD)
        return res;
    res = copy.verifyCertificate(&copy, certificate);
    copy.clear(&copy);
    return res;
}

/* Verify the certificate in a copy of the CertificateGroup */
static UA_StatusCode
verifyInTrustListCopy(UA_CertificateGroup *certGroup, const UA_Logger *logging,
                      const UA_ByteString *certificate) {
    /* Without a TrustList, the CertificateGroup verifies the certificate
     * itself. UA_CertificateGroup_AcceptAll accepts every certificate. */
    if(!certGroup->getTrustList)
        /* If `certGroup->verifyCertificate` is unset, accept. */
        return certGroup->verifyCertificate ? certGroup->verifyCertificate(certGroup, certificate) : UA_STATUSCODE_GOOD;

    UA_TrustListDataType trustList;
    UA_TrustListDataType_init(&trustList);
    trustList.specifiedLists = UA_TRUSTLISTMASKS_ALL;
    UA_StatusCode res = certGroup->getTrustList(certGroup, &trustList);
    if(res == UA_STATUSCODE_GOOD)
        res = verifyWithTrustList(&certGroup->certificateGroupId, &trustList,
                                  logging, certificate);
    UA_TrustListDataType_clear(&trustList);
    return res;
}

/* Verify the certificate with the current TrustList of the CertificateGroup.
 * A CertificateGroup of the Server without a TrustList verifies the
 * certificate itself. */
static UA_StatusCode
verifyWithCurrentTrustList(UA_Server *server,
                           const UA_NodeId *certificateGroupId,
                           const UA_GDSCertificateGroupInfo *info,
                           const UA_ByteString *certificate) {
    const UA_Logger *logging = UA_Server_getConfig(server)->logging;
    if(info->certGroup)
        return verifyInTrustListCopy(info->certGroup, logging, certificate);
    UA_TrustListDataType trustList;
    UA_TrustListDataType_init(&trustList);
    trustList.specifiedLists = UA_TRUSTLISTMASKS_ALL;
    UA_StatusCode res =
        UA_GDSCertificateGroupInfo_getTrustList(info, server, &trustList);
    if(res == UA_STATUSCODE_GOOD)
        res = verifyWithTrustList(certificateGroupId, &trustList, logging,
                                  certificate);
    UA_TrustListDataType_clear(&trustList);
    return res;
}

/* Evaluate the validation process of Part 4 for an AIC that is added to the
 * TrustList or that the Server uses. Its issuers must already be in the
 * TrustList (Part 12, 7.8.2.6 and 7.10.5). Otherwise building the chain fails
 * with Bad_CertificateChainIncomplete. The KeyUsage is checked for the
 * Purpose ApplicationCertificateType. */
static UA_StatusCode
checkIssuedCertificate(UA_ServerConfig *sc, UA_StatusCode verification,
                       UA_Boolean applicationPurpose,
                       const UA_ByteString *certificate, const char *method) {
    UA_StatusCode res = checkVerificationResult(sc, verification, method);
    if(res == UA_STATUSCODE_GOOD && applicationPurpose)
        res = checkApplicationKeyUsage(sc, certificate, method);
    return res;
}

/* Verify an AIC for the DefaultApplicationGroup of the Server or its copy in
 * the transaction. Its Purpose is the ApplicationCertificateType. */
static UA_StatusCode
verifyIssuedCertificate(UA_ServerConfig *sc, UA_CertificateGroup *certGroup,
                        const UA_ByteString *certificate, const char *method) {
    return checkIssuedCertificate(sc, verifyInTrustListCopy(certGroup, sc->logging,
                                                            certificate),
                                  true, certificate, method);
}

/* The certificate must decode and its key must fit the certificate type (Part
 * 12, 7.8.4). Otherwise every handshake of the SecurityPolicies with that type
 * fails after the update. If the crypto backend cannot check the type, the
 * certificate is only decoded. */
static UA_StatusCode
checkCertificateType(const UA_NodeId *certificateTypeId,
                     UA_ByteString *certificate) {
    UA_StatusCode res =
        UA_CertificateUtils_checkCertificateType(certificate, certificateTypeId);
    if(res == UA_STATUSCODE_GOOD)
        return UA_STATUSCODE_GOOD;
    if(res != UA_STATUSCODE_BADNOTSUPPORTED)
        return UA_STATUSCODE_BADCERTIFICATEINVALID;
    size_t keySize = 0;
    if(UA_CertificateUtils_getKeySize(certificate, &keySize) != UA_STATUSCODE_GOOD)
        return UA_STATUSCODE_BADCERTIFICATEINVALID;
    return UA_STATUSCODE_GOOD;
}

static UA_GDSPendingCsr *
findPendingCsr(UA_GDSReceiverContext *ctx, const UA_NodeId *certificateTypeId) {
    UA_GDSPendingCsr *pc;
    LIST_FOREACH(pc, &ctx->pendingCsrs, pointers) {
        if(UA_NodeId_equal(&pc->certificateTypeId, certificateTypeId))
            return pc;
    }
    return NULL;
}

static void
deletePendingCsr(UA_GDSPendingCsr *pc) {
    UA_NodeId_clear(&pc->certificateTypeId);
    UA_ByteString_clear(&pc->csr);
    UA_Array_delete(pc->policyUris, pc->policyUrisSize, &UA_TYPES[UA_TYPES_STRING]);
    UA_free(pc);
}

static void
removePendingCsr(UA_GDSReceiverContext *ctx, const UA_NodeId *certificateTypeId) {
    UA_GDSPendingCsr **link = &ctx->pendingCsrs.lh_first;
    while(*link) {
        UA_GDSPendingCsr *pc = *link;
        if(!UA_NodeId_equal(&pc->certificateTypeId, certificateTypeId)) {
            link = &pc->pointers.le_next;
            continue;
        }

        *link = pc->pointers.le_next;
        if(*link)
            (*link)->pointers.le_prev = link;
        deletePendingCsr(pc);
        return;
    }
}

static UA_Boolean
csrHasPolicy(const UA_GDSPendingCsr *pc, const UA_SecurityPolicy *sp) {
    for(size_t i = 0; i < pc->policyUrisSize; i++) {
        if(UA_String_equal(&pc->policyUris[i], &sp->policyUri))
            return true;
    }
    return false;
}

static UA_SecurityPolicy *
getSecPolicyByUri(UA_ServerConfig *sc, const UA_String *securityPolicyUri) {
    for(size_t i = 0; i < sc->securityPoliciesSize; i++) {
        UA_SecurityPolicy *sp = &sc->securityPolicies[i];
        if(UA_String_equal(securityPolicyUri, &sp->policyUri))
            return sp;
    }
    return NULL;
}

/* Only endpoint policies in the DefaultApplicationGroup participate in
 * certificate updates and signing requests. */
static UA_Boolean
policyUsesCertificate(const UA_SecurityPolicy *sp, const UA_NodeId *typeId) {
    return sp->policyType != UA_SECURITYPOLICYTYPE_NONE &&
        UA_NodeId_equal(&sp->certificateGroupId, &defaultApplicationGroup) &&
        UA_NodeId_equal(&sp->certificateTypeId, typeId);
}

/* Each matching endpoint policy must have the current key or have received
 * the regenerated key of the matching CSR. Policies of the same type can
 * have different keys, and the set of endpoints can change. */
static UA_StatusCode
checkKeylessCertificate(UA_GDSReceiverContext *ctx, UA_ServerConfig *sc,
                        const UA_NodeId *certificateTypeId,
                        const UA_ByteString *certificate, const char *method) {
    UA_GDSPendingCsr *pc = findPendingCsr(ctx, certificateTypeId);
    if(pc && UA_CertificateUtils_comparePublicKeys(certificate, &pc->csr) !=
       UA_STATUSCODE_GOOD)
        pc = NULL;

    for(size_t i = 0; i < sc->endpointsSize; i++) {
        UA_SecurityPolicy *sp =
            getSecPolicyByUri(sc, &sc->endpoints[i].securityPolicyUri);
        if(!sp)
            return UA_STATUSCODE_BADINTERNALERROR;
        if(!policyUsesCertificate(sp, certificateTypeId) ||
           (pc && csrHasPolicy(pc, sp)))
            continue;
        if(UA_CertificateUtils_comparePublicKeys(certificate, &sp->localCertificate) !=
           UA_STATUSCODE_GOOD) {
            UA_LOG_ERROR(sc->logging, UA_LOGCATEGORY_SERVER,
                         "%s: The certificate matches neither the current key "
                         "of %S nor the key of the last CSR", method, sp->policyUri);
            return UA_STATUSCODE_BADCERTIFICATEINVALID;
        }
    }
    return UA_STATUSCODE_GOOD;
}

/* Check the key of a certificate after it was verified. A certificate with
 * changed bytes, for example in its public key, can still parse. Then only the
 * signature check of the verification finds the change and returns
 * Bad_CertificateInvalid.
 *
 * Bad_NotSupported is for a PrivateKey that is invalid by itself (Part 12,
 * 7.10.5): It does not decode, it is encrypted (UpdateCertificate has no
 * password), or its components do not form a key pair. The PrivateKey is
 * checked by itself before it is compared with the certificate. A changed
 * private component keeps the public key, so the PrivateKey still matches the
 * certificate. A valid PrivateKey of another key pair does not belong to the
 * certificate. This returns Bad_CertificateInvalid.
 *
 * Without a PrivateKey, the certificate must match a key of the Server. */
static UA_StatusCode
checkCertificateKey(UA_GDSReceiverContext *ctx, UA_ServerConfig *sc,
                    const UA_NodeId *certificateTypeId,
                    const UA_ByteString *certificate,
                    const UA_ByteString *privateKey) {
    if(!privateKey)
        return checkKeylessCertificate(ctx, sc, certificateTypeId, certificate,
                                       "UpdateCertificate");
    if(UA_CertificateUtils_checkPrivateKey(privateKey) != UA_STATUSCODE_GOOD) {
        UA_LOG_ERROR(sc->logging, UA_LOGCATEGORY_SERVER,
                     "UpdateCertificate: The PrivateKey is invalid or encrypted");
        return UA_STATUSCODE_BADNOTSUPPORTED;
    }
    if(UA_CertificateUtils_checkKeyPair(certificate, privateKey) !=
       UA_STATUSCODE_GOOD) {
        UA_LOG_ERROR(sc->logging, UA_LOGCATEGORY_SERVER,
                     "UpdateCertificate: The PrivateKey does not match the "
                     "certificate");
        return UA_STATUSCODE_BADCERTIFICATEINVALID;
    }
    return UA_STATUSCODE_GOOD;
}

/* The SecurityPolicies use the key of the CSR for a certificate without a
 * PrivateKey that matches the CSR. Then the CSR is no longer pending. */
static void
consumePendingCsr(UA_GDSReceiverContext *ctx, const UA_NodeId *certificateTypeId,
                  const UA_ByteString *certificate, const UA_ByteString *privateKey) {
    if(privateKey->length > 0)
        return;
    UA_GDSPendingCsr *pc = findPendingCsr(ctx, certificateTypeId);
    if(pc && UA_CertificateUtils_comparePublicKeys(certificate, &pc->csr) ==
       UA_STATUSCODE_GOOD)
        removePendingCsr(ctx, certificateTypeId);
}

/* A TrustList of a managed application is changed by applying a transaction
 * with the change right away. The application gets the complete new
 * TrustList. */
static UA_StatusCode
applyManagedTrustListChange(UA_GDSReceiverContext *ctx, UA_GDSTrustList *tl,
                            const UA_GDSCertificateGroupInfo *info,
                            const UA_NodeId *sessionId,
                            const UA_TrustListDataType *add) {
    UA_GDSTransaction *transaction = &ctx->transaction;
    UA_StatusCode res = UA_GDSTransaction_init(transaction, *sessionId,
                                               &tl->configurationId);
    if(res != UA_STATUSCODE_GOOD)
        return res;
    UA_CertificateGroup *staged =
        UA_GDSTransaction_getCertificateGroup(transaction, ctx->drv.server,
                                              &tl->certificateGroupId, info);
    res = staged ? staged->addToTrustList(staged, add) :
        UA_STATUSCODE_BADINTERNALERROR;
    if(res == UA_STATUSCODE_GOOD)
        res = applyChanges(ctx);
    if(transaction->state != UA_GDSTRANSACTIONSTATE_FRESH)
        UA_GDSTransaction_clear(transaction);
    return res;
}

/* TODO: Handle isTrustedCertificate */
UA_StatusCode
UA_GDSReceiver_addCertificate(UA_GDSReceiverContext *ctx, UA_GDSTrustList *tl,
                             const UA_NodeId *sessionId,
                             UA_ByteString *certificate,
                             const UA_Boolean *isTrustedCertificate) {
    UA_GDSCertificateGroupInfo info;
    UA_StatusCode res = UA_GDSTrustList_getCertificateGroupInfo(tl, &info);
    if(res != UA_STATUSCODE_GOOD)
        return res;
    if(!info.hasTrustList)
        return UA_STATUSCODE_BADNOTSUPPORTED;
    if(!info.writable)
        return UA_STATUSCODE_BADNOTWRITABLE;
    UA_Server *server = ctx->drv.server;
    UA_ServerConfig *sc = UA_Server_getConfig(server);

    /* This method cannot be called if the containing TrustList Object is open */
    res = checkTrustListClosed(tl);
    if(res != UA_STATUSCODE_GOOD)
        return res;

    if(transactionPending(ctx))
        return UA_STATUSCODE_BADTRANSACTIONPENDING;

    /* `certificate` might contain its own issuer as a concatenated DER or PEM
     * certificate. This breaks the assumption that after a successful call,
     * `certificate` will become trusted. Only the leaf is verified and added. */
    UA_ByteString leafCertificate = UA_GDSReceiver_getLeafCertificate(*certificate);
    if(leafCertificate.length == 0)
        return UA_STATUSCODE_BADCERTIFICATEINVALID;

    /* CA certificates cannot be added using this method because it does not
     * support adding CRLs */
    if(UA_CertificateUtils_checkCA(&leafCertificate) == UA_STATUSCODE_GOOD) {
        UA_LOG_ERROR(sc->logging, UA_LOGCATEGORY_SERVER,
                     "The certificate could not be added because it is a CA certificate. "
                     "CA certificates must be added using the FileType methods.");
        return UA_STATUSCODE_BADINVALIDARGUMENT;
    }

    res = verifyWithCurrentTrustList(server, &tl->certificateGroupId, &info,
                                     &leafCertificate);
    res = checkIssuedCertificate(sc, res,
                                 UA_GDSCertificateGroupInfo_hasApplicationPurpose(&info, server),
                                 &leafCertificate, "AddCertificate");
    if(res != UA_STATUSCODE_GOOD)
        return res;

    UA_TrustListDataType trustList;
    UA_TrustListDataType_init(&trustList);
    trustList.specifiedLists = UA_TRUSTLISTMASKS_TRUSTEDCERTIFICATES;
    trustList.trustedCertificates = &leafCertificate;
    trustList.trustedCertificatesSize = 1;

    /* A managed application applies a transaction with the change. Its
     * ApplyChanges sets LastUpdateTime. The Server changes its
     * CertificateGroup right away. */
    if(info.application)
        return applyManagedTrustListChange(ctx, tl, &info, sessionId, &trustList);
    res = info.certGroup->addToTrustList(info.certGroup, &trustList);
    if(res != UA_STATUSCODE_GOOD)
        return res;

    /* Updating LastUpdateTime Variable in the information model */
    tl->lastUpdateTime = UA_DateTime_now();
    writeLastUpdateVariable(ctx, tl);
    return UA_STATUSCODE_GOOD;
}

/* Read the private-key-formats parameter. Without it, all known formats are
 * accepted. An empty array accepts none, so a PrivateKey cannot be pushed. */
static UA_StatusCode
readPrivateKeyFormats(UA_GDSReceiverContext *ctx) {
    ctx->privateKeyFormats = (UA_Byte)((1u << UA_GDSRECEIVER_PRIVATEKEYFORMATS) - 1);
    const UA_Variant *param =
        UA_KeyValueMap_get(&ctx->drv.params,
                           UA_QUALIFIEDNAME(0, "private-key-formats"));
    if(!param) {
        ctx->configuredPrivateKeyFormatsSize =
            UA_GDSReceiver_getPrivateKeyFormats(ctx, ctx->configuredPrivateKeyFormats);
        return UA_STATUSCODE_GOOD;
    }
    if(param->type != &UA_TYPES[UA_TYPES_STRING] || UA_Variant_isScalar(param))
        return UA_STATUSCODE_BADINVALIDARGUMENT;
    UA_Byte formats = 0;
    const UA_String *names = (const UA_String*)param->data;
    for(size_t i = 0; i < param->arrayLength; i++) {
        size_t j = 0;
        for(; j < UA_GDSRECEIVER_PRIVATEKEYFORMATS; j++) {
            if(UA_String_equal(&names[i], &UA_GDSReceiver_privateKeyFormats[j]))
                break;
        }
        if(j == UA_GDSRECEIVER_PRIVATEKEYFORMATS)
            return UA_STATUSCODE_BADINVALIDARGUMENT;
        formats |= (UA_Byte)(1u << j);
    }
    ctx->privateKeyFormats = formats;
    ctx->configuredPrivateKeyFormatsSize =
        UA_GDSReceiver_getPrivateKeyFormats(ctx, ctx->configuredPrivateKeyFormats);
    return UA_STATUSCODE_GOOD;
}

size_t
UA_GDSReceiver_getPrivateKeyFormats(const UA_GDSReceiverContext *ctx,
                                    UA_String *formats) {
    size_t formatsSize = 0;
    for(size_t i = 0; i < UA_GDSRECEIVER_PRIVATEKEYFORMATS; i++) {
        if(ctx->privateKeyFormats & (1u << i))
            formats[formatsSize++] = UA_GDSReceiver_privateKeyFormats[i];
    }
    return formatsSize;
}

/* Is the key a PEM-encoded PKCS #8 PrivateKeyInfo. */
static UA_Boolean
isPkcs8Pem(const UA_ByteString *key) {
    static const char header[] = "-----BEGIN PRIVATE KEY-----";
    const size_t headerLength = sizeof(header) - 1;
    return key->length >= headerLength &&
        memcmp(key->data, header, headerLength) == 0;
}

/* Is the key a DER-encoded PKCS #8 PrivateKeyInfo (RFC 5958, 2). */
static UA_Boolean
isPkcs8Der(const UA_ByteString *key) {
    if(key->length < 2 || key->data[0] != 0x30)
        return false;
    /* In the long form, the low bits are the number of length bytes */
    size_t pos = 2;
    if(key->data[1] & 0x80)
        pos += key->data[1] & 0x7f;
    return pos + 4 <= key->length &&
        key->data[pos] == 0x02 && key->data[pos + 1] == 0x01 && /* version */
        key->data[pos + 3] == 0x30; /* privateKeyAlgorithm */
}

/* The crypto backends detect the encoding of a key and ignore the declared
 * format. So the key is compared with the (supported) format here. */
static UA_Boolean
privateKeyHasFormat(const UA_ByteString *key, const UA_String *format) {
    static const UA_String pem = UA_STRING_STATIC("PEM");
    return UA_String_equal(format, &pem) ? isPkcs8Pem(key) : isPkcs8Der(key);
}

/* A PrivateKey that the receiver can decode and compare with the
 * certificate */
const UA_String
UA_GDSReceiver_privateKeyFormats[UA_GDSRECEIVER_PRIVATEKEYFORMATS] = {
    UA_STRING_STATIC("PEM"), UA_STRING_STATIC("PKCS8")
};

static UA_Boolean
containsString(size_t stringsSize, const UA_String *strings,
               const UA_String *s) {
    for(size_t i = 0; i < stringsSize; i++) {
        if(UA_String_equal(&strings[i], s))
            return true;
    }
    return false;
}

static UA_Boolean
privateKeyDecodable(const UA_String *privateKeyFormat) {
    return containsString(UA_GDSRECEIVER_PRIVATEKEYFORMATS,
                          UA_GDSReceiver_privateKeyFormats, privateKeyFormat);
}

/* Verify the certificate with the TrustList of the CertificateGroup that
 * applies after ApplyChanges: the TrustList in the transaction or the current
 * TrustList */
static UA_StatusCode
verifyWithStagedTrustList(UA_GDSReceiverContext *ctx,
                          const UA_NodeId *certificateGroupId,
                          const UA_GDSCertificateGroupInfo *info,
                          const UA_ByteString *certificate) {
    UA_CertificateGroup *staged =
        UA_GDSTransaction_findCertificateGroup(&ctx->transaction,
                                               certificateGroupId);
    if(staged) {
        UA_ServerConfig *sc = UA_Server_getConfig(ctx->drv.server);
        return verifyInTrustListCopy(staged, sc->logging, certificate);
    }
    return verifyWithCurrentTrustList(ctx->drv.server, certificateGroupId,
                                      info, certificate);
}

UA_StatusCode
UA_GDSReceiver_stageCertificateUpdate(UA_GDSReceiverContext *ctx,
                                      UA_GDSTrustList *tl,
                                      const UA_NodeId *sessionId,
                                      const UA_NodeId *certificateTypeId,
                                      const UA_ByteString *certificate,
                                      size_t issuerCertificatesSize,
                                      const UA_ByteString *issuerCertificates,
                                      const UA_String *privateKeyFormat,
                                      const UA_ByteString *privateKey) {
    UA_GDSCertificateGroupInfo groupInfo;
    UA_StatusCode res = UA_GDSTrustList_getCertificateGroupInfo(tl, &groupInfo);
    if(res != UA_STATUSCODE_GOOD)
        return res;

    /* The certificate type must be one of the CertificateTypes of the group */
    if(!UA_GDSReceiver_hasCertificateType(&groupInfo.group, certificateTypeId))
        return UA_STATUSCODE_BADINVALIDARGUMENT;

    /* A managed application applies the certificate with its applyChanges
     * callback */
    if(!groupInfo.writable)
        return UA_STATUSCODE_BADNOTSUPPORTED;

    /* `certificate` might contain its issuers as concatenated DER or PEM
     * certificates. Only the leaf is checked and staged. The issuers come
     * from the IssuerCertificates. A certificate that does not parse or whose
     * key does not fit the certificate type is invalid. Reject it before the
     * state of the transaction is checked. */
    UA_ByteString leafCertificate = UA_GDSReceiver_getLeafCertificate(*certificate);
    if(leafCertificate.length == 0)
        return UA_STATUSCODE_BADCERTIFICATEINVALID;
    res = checkCertificateType(certificateTypeId, &leafCertificate);
    if(res != UA_STATUSCODE_GOOD)
        return res;

    /* The PrivateKey must be in one of the SupportedPrivateKeyFormats of the
     * Object of the CertificateGroup */
    const UA_Boolean hasPrivateKey = (privateKey->length > 0);
    if(hasPrivateKey &&
       !containsString(groupInfo.privateKeyFormatsSize,
                       groupInfo.privateKeyFormats, privateKeyFormat))
        return UA_STATUSCODE_BADNOTSUPPORTED;
    if(hasPrivateKey && privateKeyDecodable(privateKeyFormat) &&
       !privateKeyHasFormat(privateKey, privateKeyFormat))
        return UA_STATUSCODE_BADNOTSUPPORTED;

    /* The transaction is discarded once the queued ApplyChanges has run.
     * Refuse new changes instead of silently dropping them. The transaction
     * must belong to the Session and to the Object of the CertificateGroup. */
    UA_GDSTransaction *transaction = &ctx->transaction;
    if(transaction->applyChangesQueued)
        return UA_STATUSCODE_BADTRANSACTIONPENDING;
    if(transaction->state != UA_GDSTRANSACTIONSTATE_FRESH &&
       (!UA_NodeId_equal(&transaction->sessionId, sessionId) ||
        !UA_NodeId_equal(&transaction->configurationId, &tl->configurationId)))
        return UA_STATUSCODE_BADTRANSACTIONPENDING;

    /* Verify the certificate with the TrustList of its CertificateGroup that
     * applies after ApplyChanges (Part 12, 7.10.5). The transaction is
     * started only for a valid certificate. The validation rules of other
     * Purposes than the ApplicationCertificateType are not defined (Part 12,
     * 7.8.2.5). */
    UA_ServerConfig *sc = UA_Server_getConfig(ctx->drv.server);
    if(UA_GDSCertificateGroupInfo_hasApplicationPurpose(&groupInfo,
                                                        ctx->drv.server)) {
        res = verifyWithStagedTrustList(ctx, &tl->certificateGroupId,
                                        &groupInfo, &leafCertificate);
        if(res == UA_STATUSCODE_BADNOTSUPPORTED)
            return res;
        res = checkIssuedCertificate(sc, res, true, &leafCertificate,
                                     "UpdateCertificate");
        if(res != UA_STATUSCODE_GOOD)
            return res;
    }

    /* Without a PrivateKey, the certificate must match a key of the Server.
     * A managed application keeps the private key of a CSR, so its
     * certificate without a PrivateKey is not checked. The application checks
     * a PrivateKey in a format that the receiver cannot decode. */
    UA_Boolean checkKey = hasPrivateKey ?
        privateKeyDecodable(privateKeyFormat) : groupInfo.receiverHoldsKeys;
    if(checkKey) {
        res = checkCertificateKey(ctx, sc, certificateTypeId, &leafCertificate,
                                  hasPrivateKey ? privateKey : NULL);
        if(res != UA_STATUSCODE_GOOD)
            return res;
    }

    if(transaction->state == UA_GDSTRANSACTIONSTATE_FRESH) {
        res = UA_GDSTransaction_init(transaction, *sessionId,
                                     &tl->configurationId);
        if(res != UA_STATUSCODE_GOOD)
            return res;
    }

    UA_GDSCertificateInfo info;
    memset(&info, 0, sizeof(UA_GDSCertificateInfo));
    info.certificate = leafCertificate;
    info.issuerCertificatesSize = issuerCertificatesSize;
    info.issuerCertificates = (UA_ByteString*)(uintptr_t)issuerCertificates;
    if(hasPrivateKey) {
        info.privateKeyFormat = *privateKeyFormat;
        info.privateKey = *privateKey;
    }
    info.certificateGroup = tl->certificateGroupId;
    info.certificateType = *certificateTypeId;
    return UA_GDSTransaction_addCertificateInfo(transaction, &info);
}

/* TODO: Expose implementation in core open62541 */

static UA_Byte
lc(UA_Byte c) {
    if(c >= 'A' && c <= 'Z')
        return (UA_Byte)(c | 32);
    return c;
}
/* The strings are length-defined and can contain zero bytes. Compare the full
 * length instead of stopping at the first zero byte. */
static int
case_cmp(const UA_Byte *l, const UA_Byte *r, size_t n) {
    for(size_t i = 0; i < n; i++) {
        int diff = lc(l[i]) - lc(r[i]);
        if(diff != 0)
            return diff;
    }
    return 0;
}
static UA_Boolean
String_equal_ignorecase(const UA_String *s1, const UA_String *s2) {
    if(s1->length != s2->length)
        return false;
    if(s1->length == 0)
        return true;
    if(s2->data == NULL)
        return false;
    return case_cmp(s1->data, s2->data, s1->length) == 0;
}

/* RemoveCertificate fails if the removed certificate is needed to validate
 * another certificate of the TrustList (Part 12, 7.8.2.7). */
static UA_StatusCode
verifyTrustListRemoval(UA_ServerConfig *sc, const UA_TrustListDataType *before,
                       const UA_TrustListDataType *after) {
    const UA_ByteString *certificates[2] =
        {after->trustedCertificates, after->issuerCertificates};
    size_t certificatesSize[2] =
        {after->trustedCertificatesSize, after->issuerCertificatesSize};
    for(size_t i = 0; i < 2; i++) {
        for(size_t j = 0; j < certificatesSize[i]; j++) {
            const UA_ByteString *cert = &certificates[i][j];
            UA_StatusCode res =
                UA_CertificateUtils_verifyTrustListCertificate(after, cert, sc->logging);
            if(verificationAccepted(res))
                continue;
            if(!verificationAccepted(UA_CertificateUtils_verifyTrustListCertificate(
                   before, cert, sc->logging)))
                continue;
            UA_LOG_ERROR(sc->logging, UA_LOGCATEGORY_SERVER,
                         "RemoveCertificate: The certificate is needed to validate "
                         "another certificate of the TrustList (%s)",
                         UA_StatusCode_name(res));
            return UA_STATUSCODE_BADCERTIFICATECHAININCOMPLETE;
        }
    }
    return UA_STATUSCODE_GOOD;
}

UA_StatusCode
UA_GDSReceiver_removeCertificate(UA_GDSReceiverContext *ctx,
                                UA_GDSTrustList *tl,
                                const UA_NodeId *sessionId,
                                const UA_String *thumbprint,
                                const UA_Boolean *isTrustedCertificate) {
    UA_GDSCertificateGroupInfo info;
    UA_StatusCode retval = UA_GDSTrustList_getCertificateGroupInfo(tl, &info);
    if(retval != UA_STATUSCODE_GOOD)
        return retval;
    if(!info.hasTrustList)
        return UA_STATUSCODE_BADNOTSUPPORTED;
    if(!info.writable)
        return UA_STATUSCODE_BADNOTWRITABLE;
    UA_Server *server = ctx->drv.server;
    UA_ServerConfig *sc = UA_Server_getConfig(server);

    /* This Method cannot be called if the containing TrustList Object is open */
    retval = checkTrustListClosed(tl);
    if(retval != UA_STATUSCODE_GOOD)
        return retval;

    UA_GDSTransaction *transaction = &ctx->transaction;
    if(transaction->state != UA_GDSTRANSACTIONSTATE_FRESH)
        return UA_STATUSCODE_BADTRANSACTIONPENDING;

    /* When a certificate is removed, a transaction is created which is then
     * executed directly. No apply changes is required */
    retval = UA_GDSTransaction_init(transaction, *sessionId,
                                    &tl->configurationId);
    if(retval != UA_STATUSCODE_GOOD)
        return retval;

    UA_CertificateGroup *transactionCG =
        UA_GDSTransaction_getCertificateGroup(transaction, server,
                                              &tl->certificateGroupId, &info);
    if(!transactionCG) {
        UA_GDSTransaction_clear(transaction);
        return UA_STATUSCODE_BADINTERNALERROR;
    }

    /* The certificate and its CRLs are looked up in the copy of the current
     * TrustList in the transaction */
    UA_TrustListDataType trustList;
    UA_TrustListDataType_init(&trustList);
    trustList.specifiedLists = UA_TRUSTLISTMASKS_ALL;

    UA_ByteString *certificates;
    size_t certificatesSize = 0;
    retval = transactionCG->getTrustList(transactionCG, &trustList);
    if(retval != UA_STATUSCODE_GOOD) {
        UA_TrustListDataType_clear(&trustList);
        UA_GDSTransaction_clear(transaction);
        return retval;
    }

    if(*isTrustedCertificate) {
        certificates = trustList.trustedCertificates;
        certificatesSize = trustList.trustedCertificatesSize;
    } else {
        certificates = trustList.issuerCertificates;
        certificatesSize = trustList.issuerCertificatesSize;
    }

    UA_TrustListDataType list;
    UA_TrustListDataType_init(&list);

    UA_ByteString *crls = NULL;
    size_t crlsSize = 0;
    UA_ByteString certificate = UA_BYTESTRING_NULL;

    UA_Byte buf[UA_SHA1_LENGTH * 2];
    UA_String thumbpr = {UA_SHA1_LENGTH * 2, buf};
    for(size_t i = 0; i < certificatesSize; i++) {
        /* Compare thumbprint */
        certificate = certificates[i];
        retval = UA_CertificateUtils_getThumbprint(&certificate, &thumbpr);
        if(retval != UA_STATUSCODE_GOOD)
            goto cleanup;
        if(!String_equal_ignorecase(thumbprint, &thumbpr))
            continue;

        retval = transactionCG->getCertificateCrls(transactionCG, &certificate,
                                                   *isTrustedCertificate,
                                                   &crls, &crlsSize);

        /* Tolerate "Bad_NoMatch" to support removing CA certificates that do
         * not have an associated CRL. */
        if(retval != UA_STATUSCODE_GOOD && retval != UA_STATUSCODE_BADNOMATCH)
            goto cleanup;

        if(*isTrustedCertificate) {
            list.specifiedLists =
                UA_TRUSTLISTMASKS_TRUSTEDCERTIFICATES | UA_TRUSTLISTMASKS_TRUSTEDCRLS;
            list.trustedCertificates = &certificate;
            list.trustedCertificatesSize = 1;
            list.trustedCrls = crls;
            list.trustedCrlsSize = crlsSize;
        } else {
            list.specifiedLists =
                UA_TRUSTLISTMASKS_ISSUERCERTIFICATES | UA_TRUSTLISTMASKS_ISSUERCRLS;
            list.issuerCertificates = &certificate;
            list.issuerCertificatesSize = 1;
            list.issuerCrls = crls;
            list.issuerCrlsSize = crlsSize;
        }
        break;
    }

    /* Thumbprint not found */
    if(list.specifiedLists == UA_TRUSTLISTMASKS_NONE) {
        UA_LOG_INFO(sc->logging, UA_LOGCATEGORY_SERVER,
                    "The certificate to remove was not found");
        retval = UA_STATUSCODE_BADINVALIDARGUMENT;
        goto cleanup;
    }

    /* Add to the transaction */
    retval = transactionCG->removeFromTrustList(transactionCG, &list);
    if(retval != UA_STATUSCODE_GOOD)
        goto cleanup;

    /* Only a CA can be needed to validate another certificate */
    if(UA_CertificateUtils_checkCA(&certificate) == UA_STATUSCODE_GOOD) {
        UA_TrustListDataType after;
        UA_TrustListDataType_init(&after);
        after.specifiedLists = UA_TRUSTLISTMASKS_ALL;
        retval = transactionCG->getTrustList(transactionCG, &after);
        if(retval == UA_STATUSCODE_GOOD)
            retval = verifyTrustListRemoval(sc, &trustList, &after);
        UA_TrustListDataType_clear(&after);
        if(retval != UA_STATUSCODE_GOOD)
            goto cleanup;
    }

    /* Apply */
    retval = applyChanges(ctx);

cleanup:
    UA_TrustListDataType_clear(&trustList);
    UA_Array_delete(crls, crlsSize, &UA_TYPES[UA_TYPES_BYTESTRING]);
    if(retval != UA_STATUSCODE_GOOD)
        UA_GDSTransaction_clear(transaction);
    return retval;
}

UA_StatusCode
UA_GDSReceiver_getRejectedList(UA_GDSReceiverContext *ctx, size_t outputSize,
                              UA_Variant *output) {
    if(outputSize < 1)
        return UA_STATUSCODE_BADARGUMENTSMISSING;
    if(outputSize > 1)
        return UA_STATUSCODE_BADTOOMANYARGUMENTS;

    UA_Server *server = ctx->drv.server;
    UA_ServerConfig *sc = UA_Server_getConfig(server);

    size_t rejectedListSize = 0;

    /* A CertificateGroup without a rejected list, e.g.
     * UA_CertificateGroup_AcceptAll, rejects no certificates */

    /* DefaultApplicationGroup */
    UA_CertificateGroup *certGroup = &sc->secureChannelPKI;
    UA_ByteString *rejectedListSecureChannel = NULL;
    size_t rejectedListSecureChannelSize = 0;
    UA_StatusCode res = !certGroup->getRejectedList ? UA_STATUSCODE_GOOD :
        certGroup->getRejectedList(certGroup, &rejectedListSecureChannel,
                                   &rejectedListSecureChannelSize);
    if(res != UA_STATUSCODE_GOOD) {
        UA_Array_delete(rejectedListSecureChannel,
                        rejectedListSecureChannelSize,
                        &UA_TYPES[UA_TYPES_BYTESTRING]);
        return res;
    }
    rejectedListSize += rejectedListSecureChannelSize;

    /* DefaultUserTokenGroup */
    certGroup = &sc->sessionPKI;
    UA_ByteString *rejectedListSession = NULL;
    size_t rejectedListSessionSize = 0;
    res = !certGroup->getRejectedList ? UA_STATUSCODE_GOOD :
        certGroup->getRejectedList(certGroup, &rejectedListSession,
                                   &rejectedListSessionSize);
    if(res != UA_STATUSCODE_GOOD) {
        UA_Array_delete(rejectedListSecureChannel,
                        rejectedListSecureChannelSize,
                        &UA_TYPES[UA_TYPES_BYTESTRING]);
        UA_Array_delete(rejectedListSession, rejectedListSessionSize,
                        &UA_TYPES[UA_TYPES_BYTESTRING]);
        return res;
    }
    rejectedListSize += rejectedListSessionSize;

    if(rejectedListSize == 0) {
        UA_Variant_setArray(&output[0], NULL, 0, &UA_TYPES[UA_TYPES_BYTESTRING]);
        UA_Array_delete(rejectedListSecureChannel,
                        rejectedListSecureChannelSize,
                        &UA_TYPES[UA_TYPES_BYTESTRING]);
        UA_Array_delete(rejectedListSession, rejectedListSessionSize,
                        &UA_TYPES[UA_TYPES_BYTESTRING]);
        return UA_STATUSCODE_GOOD;
    }

    /* Create a temp array (shallow) */
    UA_ByteString *rejectedList = (UA_ByteString*)
        UA_Array_new(rejectedListSize, &UA_TYPES[UA_TYPES_BYTESTRING]);
    if(!rejectedList) {
        UA_Array_delete(rejectedListSecureChannel,
                        rejectedListSecureChannelSize,
                        &UA_TYPES[UA_TYPES_BYTESTRING]);
        UA_Array_delete(rejectedListSession,
                        rejectedListSessionSize,
                        &UA_TYPES[UA_TYPES_BYTESTRING]);
        return UA_STATUSCODE_BADOUTOFMEMORY;
    }
    /* One of the lists can be NULL if its CertificateGroup has no rejected
     * list. memcpy with a NULL source is undefined even for zero length. */
    if(rejectedListSecureChannelSize > 0)
        memcpy(rejectedList, rejectedListSecureChannel,
               rejectedListSecureChannelSize * sizeof(UA_ByteString));
    if(rejectedListSessionSize > 0)
        memcpy(rejectedList + rejectedListSecureChannelSize, rejectedListSession,
               rejectedListSessionSize * sizeof(UA_ByteString));

    /* Set the array in the output */
    res = UA_Variant_setArrayCopy(&output[0], rejectedList, rejectedListSize,
                                  &UA_TYPES[UA_TYPES_BYTESTRING]);

    /* Clean up */
    UA_Array_delete(rejectedListSecureChannel, rejectedListSecureChannelSize,
                    &UA_TYPES[UA_TYPES_BYTESTRING]);
    UA_Array_delete(rejectedListSession, rejectedListSessionSize,
                    &UA_TYPES[UA_TYPES_BYTESTRING]);
    UA_free(rejectedList);
    return res;
}

static void
secureChannel_delayedClose(void *application, void *context) {
    UA_GDSReceiverContext *ctx = (UA_GDSReceiverContext*)context;
    UA_Server *server = ctx->drv.server;
    UA_ServerConfig *sc = UA_Server_getConfig(server);
    UA_GDSTransactionChanges *changes = (UA_GDSTransactionChanges*)application;
    UA_Boolean trustListUpdated =
        (*changes == UA_GDSTRANSACTIONCHANGES_TRUSTLIST ||
         *changes == UA_GDSTRANSACTIONCHANGES_BOTH);

    /* Shutdown SecureChannels that use an updated certificate type. If the
     * TrustList was updated, re-verify the remote certificates of the other
     * SecureChannels. Close the SecureChannel on failure. */
    ChannelMetadata *cm;
    UA_CertificateGroup *certGroup = &sc->secureChannelPKI;
    LIST_FOREACH(cm, &ctx->secureChannels, pointers) {
        UA_Boolean closeChannel = false;
        for(size_t i = 0; i < ctx->transaction.certificateInfosSize; i++) {
            UA_GDSCertificateInfo *certInfo =
                &ctx->transaction.certificateInfos[i];
            if(UA_NodeId_equal(&cm->certificateTypeId,
                               &certInfo->certificateType)) {
                closeChannel = true;
                break;
            }
        }
        /* A CertificateGroup without verification accepts all certificates */
        if(!closeChannel && trustListUpdated && certGroup->verifyCertificate) {
            UA_StatusCode res =
                certGroup->verifyCertificate(certGroup, &cm->certificate);
            closeChannel = (res != UA_STATUSCODE_GOOD);
        }
        if(closeChannel)
            UA_Server_closeSecureChannel(server, cm->channelId,
                                         UA_SHUTDOWNREASON_CLOSE);
    }

    UA_free(changes);
    ctx->transaction.applyChangesQueued = false;
    UA_GDSTransaction_clear(&ctx->transaction);
    UA_assert(ctx->pendingDelayedCallbacks > 0);
    ctx->pendingDelayedCallbacks--;
    if(ctx->pendingDelayedCallbacks == 0 &&
       ctx->drv.state == UA_LIFECYCLESTATE_STOPPING)
        ctx->drv.state = UA_LIFECYCLESTATE_STOPPED;
}

UA_Boolean
UA_GDSReceiver_certificateTypeSupported(UA_ServerConfig *sc,
                                        const UA_NodeId *certificateTypeId) {
    if(UA_NodeId_isNull(certificateTypeId))
        return false;

    for(size_t i = 0; i < sc->endpointsSize; i++) {
        UA_SecurityPolicy *sp =
            getSecPolicyByUri(sc, &sc->endpoints[i].securityPolicyUri);
        if(sp && policyUsesCertificate(sp, certificateTypeId))
            return true;
    }
    return false;
}

/* The SecurityPolicies and endpoints that a certificate update changes */
typedef struct {
    size_t policiesSize;
    UA_SecurityPolicy **policies;
    size_t endpointsSize;
    UA_ByteString *endpointCertificates; /* Empty for unchanged endpoints */
} CertificateUpdate;

static void
CertificateUpdate_clear(CertificateUpdate *update) {
    if(update->endpointCertificates) {
        for(size_t i = 0; i < update->endpointsSize; i++)
            UA_ByteString_clear(&update->endpointCertificates[i]);
    }
    UA_free(update->endpointCertificates);
    UA_free(update->policies);
    memset(update, 0, sizeof(CertificateUpdate));
}

/* Is the SecurityPolicy changed by one of the updates? */
static UA_Boolean
policyInUpdates(const CertificateUpdate *updates, size_t updatesSize,
                const UA_SecurityPolicy *sp) {
    for(size_t i = 0; i < updatesSize; i++) {
        for(size_t j = 0; j < updates[i].policiesSize; j++) {
            if(updates[i].policies[j] == sp)
                return true;
        }
    }
    return false;
}

/* Resolve every SecurityPolicy and endpoint that uses the certificate type and
 * allocate the replacement endpoint certificates. Nothing is changed, so
 * configuration and allocation errors are reported before any live policy is
 * changed. A SecurityPolicy referenced by multiple endpoints is updated only
 * once. A SecurityPolicy#None that an earlier update of the same ApplyChanges
 * changes is left to that update. The update is cleared by the caller, also
 * after an error. */
static UA_StatusCode
prepareCertificateUpdate(UA_ServerConfig *sc,
                         const UA_NodeId *certificateTypeId,
                         const UA_ByteString *certificate,
                         const CertificateUpdate *earlier, size_t earlierSize,
                         CertificateUpdate *update) {
    memset(update, 0, sizeof(CertificateUpdate));

    /* No endpoint uses the certificate type */
    if(sc->endpointsSize == 0)
        return UA_STATUSCODE_BADINVALIDARGUMENT;

    update->policies = (UA_SecurityPolicy**)
        UA_calloc(sc->endpointsSize, sizeof(UA_SecurityPolicy*));
    update->endpointCertificates = (UA_ByteString*)
        UA_calloc(sc->endpointsSize, sizeof(UA_ByteString));
    if(!update->policies || !update->endpointCertificates)
        return UA_STATUSCODE_BADOUTOFMEMORY;
    update->endpointsSize = sc->endpointsSize;

    UA_StatusCode res = UA_STATUSCODE_GOOD;
    for(size_t i = 0; i < sc->endpointsSize; i++) {
        UA_EndpointDescription *ed = &sc->endpoints[i];
        UA_SecurityPolicy *sp = getSecPolicyByUri(sc, &ed->securityPolicyUri);
        if(!sp)
            return UA_STATUSCODE_BADINTERNALERROR;
        if(!policyUsesCertificate(sp, certificateTypeId))
            continue;

        res = UA_ByteString_copy(certificate, &update->endpointCertificates[i]);
        if(res != UA_STATUSCODE_GOOD)
            return res;

        size_t j = 0;
        for(; j < update->policiesSize; j++) {
            if(update->policies[j] == sp)
                break;
        }
        if(j == update->policiesSize)
            update->policies[update->policiesSize++] = sp;
    }

    /* No endpoint uses the certificate type. The update would have no
     * effect. */
    if(update->policiesSize == 0)
        return UA_STATUSCODE_BADINVALIDARGUMENT;

    /* A SecurityPolicy#None endpoint presents the certificate of the None
     * SecurityPolicy, which is usually the replaced certificate. Update it as
     * well, so that all endpoints present the same certificate. */
    for(size_t i = 0; i < sc->endpointsSize; i++) {
        if(update->endpointCertificates[i].length > 0)
            continue;
        UA_SecurityPolicy *sp =
            getSecPolicyByUri(sc, &sc->endpoints[i].securityPolicyUri);
        if(!sp || sp->policyType != UA_SECURITYPOLICYTYPE_NONE ||
           (!UA_NodeId_isNull(&sp->certificateGroupId) &&
            !UA_NodeId_equal(&sp->certificateGroupId, &defaultApplicationGroup)) ||
           sp->localCertificate.length == 0 ||
           policyInUpdates(earlier, earlierSize, sp))
            continue;

        UA_Boolean replaced = false;
        size_t j = 0;
        for(; j < update->policiesSize; j++) {
            if(update->policies[j] == sp)
                break;
            if(UA_ByteString_equal(&sp->localCertificate,
                                   &update->policies[j]->localCertificate))
                replaced = true;
        }
        if(j == update->policiesSize && !replaced)
            continue;

        res = UA_ByteString_copy(certificate, &update->endpointCertificates[i]);
        if(res != UA_STATUSCODE_GOOD)
            return res;
        if(j == update->policiesSize)
            update->policies[update->policiesSize++] = sp;
    }
    return UA_STATUSCODE_GOOD;
}

/* Update the SecurityPolicies and commit the prepared endpoint certificates.
 * SecurityPolicy implementations update their private state directly and do
 * not expose the previous private key for rollback. An unexpected failure from
 * a policy after an earlier policy succeeded is therefore logged explicitly. */
static UA_StatusCode
commitCertificateUpdate(UA_ServerConfig *sc, CertificateUpdate *update,
                        const UA_ByteString certificate,
                        const UA_ByteString privateKey) {
    for(size_t i = 0; i < update->policiesSize; i++) {
        UA_StatusCode res =
            update->policies[i]->updateCertificate(update->policies[i],
                                                   certificate, privateKey);
        if(res != UA_STATUSCODE_GOOD) {
            UA_LOG_ERROR(sc->logging, UA_LOGCATEGORY_SECURITYPOLICY,
                         "Updating the certificate failed after %u of %u "
                         "SecurityPolicies were updated",
                         (unsigned)i, (unsigned)update->policiesSize);
            return res;
        }
    }

    /* Commit the preallocated endpoint certificates without further errors */
    for(size_t i = 0; i < update->endpointsSize; i++) {
        if(update->endpointCertificates[i].length == 0)
            continue;
        UA_ByteString_clear(&sc->endpoints[i].serverCertificate);
        sc->endpoints[i].serverCertificate = update->endpointCertificates[i];
        UA_ByteString_init(&update->endpointCertificates[i]);
    }
    return UA_STATUSCODE_GOOD;
}

/* Update every SecurityPolicy and endpoint that uses the certificate type */
static UA_StatusCode
applyCertificateToPolicies(UA_ServerConfig *sc,
                           const UA_NodeId *certificateTypeId,
                           const UA_ByteString certificate,
                           const UA_ByteString privateKey) {
    CertificateUpdate update;
    UA_StatusCode res = prepareCertificateUpdate(sc, certificateTypeId,
                                                 &certificate, NULL, 0, &update);
    if(res == UA_STATUSCODE_GOOD)
        res = commitCertificateUpdate(sc, &update, certificate, privateKey);
    CertificateUpdate_clear(&update);
    return res;
}

typedef struct {
    UA_DelayedCallback dc;
    UA_GDSReceiverContext *ctx;
    UA_NodeId certificateTypeId;
} CloseChannelsCallback;

static void
closeChannelsAfterCertificateUpdate(void *application, void *context) {
    CloseChannelsCallback *ccb = (CloseChannelsCallback*)context;
    UA_GDSReceiverContext *ctx = ccb->ctx;
    ChannelMetadata *cm, *cmTmp;
    LIST_FOREACH_SAFE(cm, &ctx->secureChannels, pointers, cmTmp) {
        if(!UA_NodeId_equal(&cm->certificateTypeId, &ccb->certificateTypeId))
            continue;
        UA_Server_closeSecureChannel(ctx->drv.server, cm->channelId,
                                     UA_SHUTDOWNREASON_CLOSE);
    }
    UA_assert(ctx->pendingDelayedCallbacks > 0);
    ctx->pendingDelayedCallbacks--;
    if(ctx->pendingDelayedCallbacks == 0 &&
       ctx->drv.state == UA_LIFECYCLESTATE_STOPPING)
        ctx->drv.state = UA_LIFECYCLESTATE_STOPPED;
    UA_NodeId_clear(&ccb->certificateTypeId);
    UA_free(ccb);
}

static UA_StatusCode
updateCertificateLocked(UA_GDSReceiver *receiver,
                        const UA_NodeId certificateGroupId,
                        const UA_NodeId certificateTypeId,
                        const UA_ByteString certificate,
                        const UA_ByteString *privateKey) {
    UA_GDSReceiverContext *ctx = (UA_GDSReceiverContext*)receiver;
    if(ctx->drv.state != UA_LIFECYCLESTATE_STARTED)
        return UA_STATUSCODE_BADINVALIDSTATE;
    if(ctx->transaction.state == UA_GDSTRANSACTIONSTATE_PENDING)
        return UA_STATUSCODE_BADTRANSACTIONPENDING;

    UA_NodeId certGroupId = certificateGroupId;
    if(UA_NodeId_isNull(&certGroupId))
        certGroupId = defaultApplicationGroup;
    if(!UA_NodeId_equal(&certGroupId, &defaultApplicationGroup))
        return UA_STATUSCODE_BADINVALIDARGUMENT;

    UA_Server *server = receiver->drv.server;
    UA_ServerConfig *sc = UA_Server_getConfig(server);
    if(!UA_GDSReceiver_certificateTypeSupported(sc, &certificateTypeId))
        return UA_STATUSCODE_BADINVALIDARGUMENT;

    /* The Server uses the leaf only. Issuers appended to the certificate are
     * not used to verify it. */
    UA_ByteString leafCertificate = UA_GDSReceiver_getLeafCertificate(certificate);
    if(leafCertificate.length == 0)
        return UA_STATUSCODE_BADCERTIFICATEINVALID;

    /* A certificate that does not parse or whose key does not fit the
     * certificate type is invalid */
    UA_StatusCode res = checkCertificateType(&certificateTypeId, &leafCertificate);
    if(res != UA_STATUSCODE_GOOD)
        return res;

    UA_CertificateGroup *certGroup = getCertGroup(server, &certGroupId);
    if(!certGroup)
        return UA_STATUSCODE_BADINTERNALERROR;
    res = verifyIssuedCertificate(sc, certGroup, &leafCertificate,
                                  "UpdateCertificate");
    if(res != UA_STATUSCODE_GOOD)
        return res;
    res = checkCertificateKey(ctx, sc, &certificateTypeId, &leafCertificate,
                              privateKey);
    if(res != UA_STATUSCODE_GOOD)
        return res;
    UA_ByteString newPrivateKey = privateKey ? *privateKey : UA_BYTESTRING_NULL;

    CloseChannelsCallback *ccb =
        (CloseChannelsCallback*)UA_calloc(1, sizeof(CloseChannelsCallback));
    if(!ccb)
        return UA_STATUSCODE_BADOUTOFMEMORY;
    ccb->ctx = ctx;
    res = UA_NodeId_copy(&certificateTypeId, &ccb->certificateTypeId);
    if(res != UA_STATUSCODE_GOOD) {
        UA_free(ccb);
        return res;
    }

    res = applyCertificateToPolicies(sc, &certificateTypeId, leafCertificate,
                                     newPrivateKey);
    if(res != UA_STATUSCODE_GOOD) {
        UA_NodeId_clear(&ccb->certificateTypeId);
        UA_free(ccb);
        return res;
    }
    consumePendingCsr(ctx, &certificateTypeId, &leafCertificate, &newPrivateKey);

    ccb->dc.callback = closeChannelsAfterCertificateUpdate;
    ccb->dc.context = ccb;
    ctx->pendingDelayedCallbacks++;
    sc->eventLoop->addDelayedCallback(sc->eventLoop, &ccb->dc);
    return UA_STATUSCODE_GOOD;
}

UA_StatusCode
UA_GDSReceiver_updateCertificate(UA_GDSReceiver *receiver,
                                 const UA_NodeId certificateGroupId,
                                 const UA_NodeId certificateTypeId,
                                 const UA_ByteString certificate,
                                 const UA_ByteString *privateKey) {
    if(!receiver || certificate.length == 0)
        return UA_STATUSCODE_BADINVALIDARGUMENT;
    if(!receiver->drv.server)
        return UA_STATUSCODE_BADINVALIDSTATE;

    UA_ServerConfig *sc = UA_Server_getConfig(receiver->drv.server);
    sc->eventLoop->lock(sc->eventLoop);
    UA_StatusCode res = updateCertificateLocked(receiver, certificateGroupId,
                                                certificateTypeId, certificate,
                                                privateKey);
    sc->eventLoop->unlock(sc->eventLoop);
    return res;
}

static UA_StatusCode
createSigningRequestLocked(UA_GDSReceiver *receiver,
                           const UA_NodeId *sessionId,
                           const UA_NodeId certificateGroupId,
                           const UA_NodeId certificateTypeId,
                           const UA_String *subjectName,
                           const UA_Boolean *regenerateKey,
                           const UA_ByteString *nonce,
                           UA_ByteString *csr) {
    UA_GDSReceiverContext *ctx = (UA_GDSReceiverContext*)receiver;
    if(ctx->drv.state != UA_LIFECYCLESTATE_STARTED)
        return UA_STATUSCODE_BADINVALIDSTATE;

    UA_NodeId certGroupId = certificateGroupId;
    if(UA_NodeId_isNull(&certGroupId))
        certGroupId = defaultApplicationGroup;
    if(!UA_NodeId_equal(&certGroupId, &defaultApplicationGroup))
        return UA_STATUSCODE_BADINVALIDARGUMENT;

    /* Without a SecurityPolicy for the certificate type, no CSR would be
     * created */
    UA_ServerConfig *sc = UA_Server_getConfig(receiver->drv.server);
    if(!UA_GDSReceiver_certificateTypeSupported(sc, &certificateTypeId))
        return UA_STATUSCODE_BADINVALIDARGUMENT;

    if(!UA_NodeId_equal(&sc->secureChannelPKI.certificateGroupId,
                        &defaultApplicationGroup))
        return UA_STATUSCODE_BADINTERNALERROR;

    /* Bad_TransactionPending if a transaction is active for another Session. */
    UA_GDSTransaction *transaction = &ctx->transaction;
    if(transaction->applyChangesQueued)
        return UA_STATUSCODE_BADTRANSACTIONPENDING;
    if(transaction->state != UA_GDSTRANSACTIONSTATE_FRESH &&
       (!sessionId || !UA_NodeId_equal(&transaction->sessionId, sessionId)))
        return UA_STATUSCODE_BADTRANSACTIONPENDING;

    UA_StatusCode retval = UA_STATUSCODE_GOOD;
    UA_ByteString newKey = UA_BYTESTRING_NULL;
    UA_GDSPendingCsr *pending = NULL;
    if(regenerateKey && *regenerateKey) {
        pending = (UA_GDSPendingCsr*)UA_calloc(1, sizeof(UA_GDSPendingCsr));
        if(!pending)
            return UA_STATUSCODE_BADOUTOFMEMORY;
        retval = UA_NodeId_copy(&certificateTypeId, &pending->certificateTypeId);
        if(retval != UA_STATUSCODE_GOOD) {
            deletePendingCsr(pending);
            return retval;
        }
    }

    /* A new request discards the previous CSR key, even if a later policy
     * fails. Only a regenerated key is shared between policies. */
    removePendingCsr(ctx, &certificateTypeId);
    for(size_t i = 0; i < sc->endpointsSize; i++) {
        UA_SecurityPolicy *sp =
            getSecPolicyByUri(sc, &sc->endpoints[i].securityPolicyUri);
        if(!sp) {
            retval = UA_STATUSCODE_BADINTERNALERROR;
            goto cleanup;
        }
        if(!policyUsesCertificate(sp, &certificateTypeId) ||
           (pending && csrHasPolicy(pending, sp)))
            continue;

        retval = sp->createSigningRequest(sp, subjectName, nonce,
                                          &UA_KEYVALUEMAP_NULL, csr,
                                          pending ? &newKey : NULL);
        if(retval != UA_STATUSCODE_GOOD)
            goto cleanup;
        if(pending) {
            retval = UA_Array_appendCopy((void**)&pending->policyUris,
                                         &pending->policyUrisSize, &sp->policyUri,
                                         &UA_TYPES[UA_TYPES_STRING]);
            if(retval != UA_STATUSCODE_GOOD)
                goto cleanup;
        }
    }

    if(pending) {
        retval = UA_ByteString_copy(csr, &pending->csr);
        if(retval == UA_STATUSCODE_GOOD) {
            LIST_INSERT_HEAD(&ctx->pendingCsrs, pending, pointers);
            pending = NULL;
        }
    }

cleanup:
    if(pending)
        deletePendingCsr(pending);
    if(newKey.length > 0)
        UA_ByteString_memZero(&newKey);
    UA_ByteString_clear(&newKey);
    return retval;
}

UA_StatusCode
UA_GDSReceiver_createSigningRequestForSession(UA_GDSReceiver *receiver,
                                              const UA_NodeId *sessionId,
                                              const UA_NodeId certificateGroupId,
                                              const UA_NodeId certificateTypeId,
                                              const UA_String *subjectName,
                                              const UA_Boolean *regenerateKey,
                                              const UA_ByteString *nonce,
                                              UA_ByteString *csr) {
    if(!receiver || !csr)
        return UA_STATUSCODE_BADINVALIDARGUMENT;
    if(!receiver->drv.server)
        return UA_STATUSCODE_BADINVALIDSTATE;

    UA_ServerConfig *sc = UA_Server_getConfig(receiver->drv.server);
    sc->eventLoop->lock(sc->eventLoop);
    UA_StatusCode res = createSigningRequestLocked(
        receiver, sessionId, certificateGroupId, certificateTypeId, subjectName,
        regenerateKey, nonce, csr);
    sc->eventLoop->unlock(sc->eventLoop);
    return res;
}

UA_StatusCode
UA_GDSReceiver_createSigningRequest(UA_GDSReceiver *receiver,
                                    const UA_NodeId certificateGroupId,
                                    const UA_NodeId certificateTypeId,
                                    const UA_String *subjectName,
                                    const UA_Boolean *regenerateKey,
                                    const UA_ByteString *nonce,
                                    UA_ByteString *csr) {
    return UA_GDSReceiver_createSigningRequestForSession(
        receiver, NULL, certificateGroupId, certificateTypeId, subjectName,
        regenerateKey, nonce, csr);
}

/* Is the configuration Object the ServerConfiguration */
static UA_Boolean
isServerConfiguration(const UA_NodeId *configurationId) {
    const UA_NodeId serverConfigurationId = UA_NS0ID(SERVERCONFIGURATION);
    return UA_NodeId_equal(configurationId, &serverConfigurationId);
}

UA_StatusCode
UA_GDSReceiver_getCertificateGroupInfo(UA_GDSReceiverContext *ctx,
                                       const UA_NodeId *configurationId,
                                       const UA_NodeId *certificateGroupId,
                                       UA_GDSCertificateGroupInfo *info) {
    memset(info, 0, sizeof(UA_GDSCertificateGroupInfo));
    if(isServerConfiguration(configurationId))
        return UA_GDSReceiver_getServerCertificateGroupInfo(ctx, certificateGroupId,
                                                            info);
    return UA_GDSManagedApplication_getCertificateGroupInfo(ctx, configurationId,
                                                            certificateGroupId,
                                                            info);
}

static UA_StatusCode
applyChanges(UA_GDSReceiverContext *ctx) {
    UA_Server *server = ctx->drv.server;
    UA_ServerConfig *sc = UA_Server_getConfig(server);
    UA_GDSTransaction *transaction = &ctx->transaction;
    if(transaction->applyChangesQueued)
        return UA_STATUSCODE_BADINVALIDSTATE;

    /* Check if a TrustList is still open */
    for(size_t i = 0; i < transaction->certGroupSize; i++) {
        UA_CertificateGroup *certGroup = &transaction->certGroups[i];
        UA_GDSTrustList *tl =
            UA_GDSReceiver_getTrustList(ctx, &certGroup->certificateGroupId);
        if(!tl)
            return UA_STATUSCODE_BADINTERNALERROR;
        if(!LIST_EMPTY(&tl->handles))
            return UA_STATUSCODE_BADINVALIDSTATE;
    }

    /* No changes are applied while any TrustList is open for writing (Part 12
     * §7.10.9). The transaction may also hold a certificate update only. */
    if(UA_GDSReceiver_trustListOpenForWrite(ctx))
        return UA_STATUSCODE_BADINVALIDSTATE;

    /* A managed application applies the changes itself. No SecureChannel of
     * the Server is affected. */
    if(!isServerConfiguration(&transaction->configurationId))
        return UA_GDSManagedApplication_applyChanges(ctx);

    UA_StatusCode retval = UA_STATUSCODE_GOOD;
    UA_GDSTransactionChanges *changes = (UA_GDSTransactionChanges*)
        UA_calloc(1, sizeof(UA_GDSTransactionChanges));
    if(!changes)
        return UA_STATUSCODE_BADOUTOFMEMORY;

    size_t groupsSize = transaction->certGroupSize;
    UA_CertificateGroup **groups = NULL;
    UA_TrustListDataType *newTrustLists = NULL;
    UA_TrustListDataType *oldTrustLists = NULL;
    size_t updatesSize = transaction->certificateInfosSize;
    CertificateUpdate *updates = NULL;

    /* Check and prepare all certificate updates before anything is changed.
     * The SecurityPolicies cannot roll back a certificate update. A failing
     * certificate type would otherwise leave the types before it applied. */
    if(updatesSize > 0) {
        updates = (CertificateUpdate*)
            UA_calloc(updatesSize, sizeof(CertificateUpdate));
        if(!updates) {
            retval = UA_STATUSCODE_BADOUTOFMEMORY;
            goto cleanup;
        }
    }
    for(size_t i = 0; i < updatesSize; i++) {
        UA_GDSCertificateInfo *certInfo = &transaction->certificateInfos[i];
        /* A certificate without a PrivateKey was checked against the keys of
         * the Server when it was staged. A later CreateSigningRequest can
         * discard the key of the CSR it belongs to. */
        if(certInfo->privateKey.length == 0) {
            retval = checkKeylessCertificate(ctx, sc, &certInfo->certificateType,
                                             &certInfo->certificate,
                                             "ApplyChanges");
            if(retval != UA_STATUSCODE_GOOD)
                goto cleanup;
        }
        retval = prepareCertificateUpdate(sc, &certInfo->certificateType,
                                          &certInfo->certificate, updates, i,
                                          &updates[i]);
        if(retval != UA_STATUSCODE_GOOD)
            goto cleanup;
    }

    if(groupsSize > 0) {
        groups = (UA_CertificateGroup**)UA_calloc(groupsSize, sizeof(void*));
        newTrustLists = (UA_TrustListDataType*)
            UA_calloc(groupsSize, sizeof(UA_TrustListDataType));
        oldTrustLists = (UA_TrustListDataType*)
            UA_calloc(groupsSize, sizeof(UA_TrustListDataType));
        if(!groups || !newTrustLists || !oldTrustLists) {
            retval = UA_STATUSCODE_BADOUTOFMEMORY;
            goto cleanup;
        }
    }

    /* Resolve every live group and snapshot both the staged and current trust
     * lists before mutating configuration. The snapshots permit rolling back
     * all trust-list changes if any subsequent operation fails. */
    for(size_t i = 0; i < groupsSize; i++) {
        UA_CertificateGroup *stagedGroup = &transaction->certGroups[i];
        groups[i] = getCertGroup(server, &stagedGroup->certificateGroupId);
        if(!groups[i] || !UA_GDSReceiver_hasTrustList(groups[i])) {
            retval = UA_STATUSCODE_BADINTERNALERROR;
            goto cleanup;
        }
        newTrustLists[i].specifiedLists = UA_TRUSTLISTMASKS_ALL;
        oldTrustLists[i].specifiedLists = UA_TRUSTLISTMASKS_ALL;
        retval = stagedGroup->getTrustList(stagedGroup, &newTrustLists[i]);
        if(retval == UA_STATUSCODE_GOOD)
            retval = groups[i]->getTrustList(groups[i], &oldTrustLists[i]);
        if(retval != UA_STATUSCODE_GOOD)
            goto cleanup;
    }

    size_t appliedGroups = 0;
    for(size_t i = 0; i < groupsSize; i++) {
        /* Include the current group in rollback even if its plugin reports an
         * error after partially changing its internal state. */
        appliedGroups = i + 1;
        retval = groups[i]->setTrustList(groups[i], &newTrustLists[i]);
        if(retval != UA_STATUSCODE_GOOD)
            goto rollback;
    }

    /* Apply the prepared Server certificate changes */
    for(size_t i = 0; i < updatesSize; i++) {
        UA_GDSCertificateInfo *certInfo = &transaction->certificateInfos[i];
        retval = commitCertificateUpdate(sc, &updates[i], certInfo->certificate,
                                         certInfo->privateKey);
        if(retval != UA_STATUSCODE_GOOD) {
            if(i > 0)
                UA_LOG_ERROR(sc->logging, UA_LOGCATEGORY_SERVER,
                             "ApplyChanges: %u of %u certificates were updated "
                             "and cannot be rolled back", (unsigned)i,
                             (unsigned)updatesSize);
            goto rollback;
        }
        consumePendingCsr(ctx, &certInfo->certificateType, &certInfo->certificate,
                          &certInfo->privateKey);
    }

    if(groupsSize > 0 && transaction->certificateInfosSize > 0)
        *changes = UA_GDSTRANSACTIONCHANGES_BOTH;
    else if(groupsSize > 0)
        *changes = UA_GDSTRANSACTIONCHANGES_TRUSTLIST;
    else if(transaction->certificateInfosSize > 0)
        *changes = UA_GDSTRANSACTIONCHANGES_CERTIFICATE;

    /* Publish metadata only after the complete transaction has succeeded. */
    for(size_t i = 0; i < groupsSize; i++) {
        UA_GDSTrustList *tl =
            UA_GDSReceiver_getTrustList(ctx, &groups[i]->certificateGroupId);
        UA_assert(tl != NULL);
        tl->lastUpdateTime = UA_DateTime_now();
        writeLastUpdateVariable(ctx, tl);
    }

    /* Add to the delayed callback list. Will be cleaned up in the next
     * eventloop iteration. This is required so that the apply function can
     * return a statuscode before the SecureChannel is closed. */
    UA_DelayedCallback *dc = &transaction->dc;
    dc->callback = secureChannel_delayedClose;
    dc->application = changes;
    dc->context = ctx;

    UA_EventLoop *el = sc->eventLoop;
    transaction->applyChangesQueued = true;
    ctx->pendingDelayedCallbacks++;
    el->addDelayedCallback(el, dc);
    for(size_t i = 0; i < groupsSize; i++) {
        UA_TrustListDataType_clear(&newTrustLists[i]);
        UA_TrustListDataType_clear(&oldTrustLists[i]);
    }
    UA_free(groups);
    UA_free(newTrustLists);
    UA_free(oldTrustLists);
    for(size_t i = 0; i < updatesSize; i++)
        CertificateUpdate_clear(&updates[i]);
    UA_free(updates);
    return UA_STATUSCODE_GOOD;

rollback:
    while(appliedGroups > 0) {
        appliedGroups--;
        UA_StatusCode rollbackRes = groups[appliedGroups]->setTrustList(
            groups[appliedGroups], &oldTrustLists[appliedGroups]);
        if(rollbackRes != UA_STATUSCODE_GOOD)
            UA_LOG_ERROR(sc->logging, UA_LOGCATEGORY_SERVER,
                         "Could not roll back a GDS Receiver trust-list update");
    }

cleanup:
    if(newTrustLists) {
        for(size_t i = 0; i < groupsSize; i++)
            UA_TrustListDataType_clear(&newTrustLists[i]);
    }
    if(oldTrustLists) {
        for(size_t i = 0; i < groupsSize; i++)
            UA_TrustListDataType_clear(&oldTrustLists[i]);
    }
    UA_free(groups);
    UA_free(newTrustLists);
    UA_free(oldTrustLists);
    if(updates) {
        for(size_t i = 0; i < updatesSize; i++)
            CertificateUpdate_clear(&updates[i]);
        UA_free(updates);
    }
    UA_GDSTransaction_clear(transaction);
    UA_free(changes);
    return retval;
}

static void
receiverNotificationCallback(UA_Driver *drv,
                             UA_ApplicationNotificationType type,
                             const UA_KeyValueMap payload) {
    UA_GDSReceiverContext *ctx = (UA_GDSReceiverContext*)drv;
    if(type == UA_APPLICATIONNOTIFICATIONTYPE_SESSION_CLOSED) {
        /* A closed or abandoned Session discards its transaction (Part 12,
         * 7.10.9). The file transfer drivers close its TrustList handles. */
        const UA_NodeId *sessionId = (const UA_NodeId*)
            UA_KeyValueMap_getScalar(&payload, UA_QUALIFIEDNAME(0, "session-id"),
                                     &UA_TYPES[UA_TYPES_NODEID]);
        UA_GDSTransaction *transaction = &ctx->transaction;
        if(!sessionId || transaction->state != UA_GDSTRANSACTIONSTATE_PENDING ||
           transaction->applyChangesQueued ||
           !UA_NodeId_equal(&transaction->sessionId, sessionId))
            return;
        UA_ServerConfig *sc = UA_Server_getConfig(drv->server);
        UA_LOG_INFO(sc->logging, UA_LOGCATEGORY_SERVER,
                    "Session with an open transaction has ended. "
                    "The transaction has been discarded.");
        UA_GDSTransaction_clear(transaction);
    } else if(type == UA_APPLICATIONNOTIFICATIONTYPE_SECURECHANNEL_OPENED) {
        UA_UInt32 channelId = *(const UA_UInt32*)
            UA_KeyValueMap_getScalar(&payload,
                                     UA_QUALIFIEDNAME(0, "securechannel-id"),
                                     &UA_TYPES[UA_TYPES_UINT32]);
        UA_ByteString certificate = *(const UA_ByteString*)
            UA_KeyValueMap_getScalar(&payload,
                                     UA_QUALIFIEDNAME(0, "remote-certificate"),
                                     &UA_TYPES[UA_TYPES_BYTESTRING]);
        const UA_NodeId *certificateTypeId = (const UA_NodeId*)
            UA_KeyValueMap_getScalar(&payload,
                                     UA_QUALIFIEDNAME(0, "certificate-type-id"),
                                     &UA_TYPES[UA_TYPES_NODEID]);
        if(!certificateTypeId)
            return;

        ChannelMetadata *cm = (ChannelMetadata*)UA_calloc(1, sizeof(ChannelMetadata));
        if(!cm) {
            UA_ServerConfig *sc = UA_Server_getConfig(drv->server);
            UA_LOG_WARNING(sc->logging, UA_LOGCATEGORY_SERVER,
                           "Could not register SecureChannel (oom)");
            return;
        }
        cm->channelId = channelId;
        UA_StatusCode res = UA_NodeId_copy(certificateTypeId,
                                           &cm->certificateTypeId);
        res |= UA_ByteString_copy(&certificate, &cm->certificate);
        if(res != UA_STATUSCODE_GOOD) {
            UA_NodeId_clear(&cm->certificateTypeId);
            UA_ByteString_clear(&cm->certificate);
            UA_free(cm);
            return;
        }
        LIST_INSERT_HEAD(&ctx->secureChannels, cm, pointers);
    } else if(type == UA_APPLICATIONNOTIFICATIONTYPE_SECURECHANNEL_CLOSED) {
        UA_UInt32 channelId = *(const UA_UInt32*)
            UA_KeyValueMap_getScalar(&payload,
                                     UA_QUALIFIEDNAME(0, "securechannel-id"),
                                     &UA_TYPES[UA_TYPES_UINT32]);
        ChannelMetadata *cm;
        LIST_FOREACH(cm, &ctx->secureChannels, pointers) {
            if(cm->channelId != channelId)
                continue;
            LIST_REMOVE(cm, pointers);
            UA_NodeId_clear(&cm->certificateTypeId);
            UA_ByteString_clear(&cm->certificate);
            UA_free(cm);
            break;
        }
    }
}

static UA_StatusCode
gdsReceiverStart(UA_Driver *drv) {
    UA_GDSReceiverContext *ctx = (UA_GDSReceiverContext*)drv;

    /* Initialize ns0 entries only once */
    if(!ctx->initialized) {
        UA_StatusCode res = readPrivateKeyFormats(ctx);
        if(res != UA_STATUSCODE_GOOD) {
            UA_ServerConfig *sc = UA_Server_getConfig(drv->server);
            UA_LOG_ERROR(sc->logging, UA_LOGCATEGORY_SERVER,
                         "GDS Receiver: The private-key-formats parameter must "
                         "be a String array of PEM and PKCS8");
            return res;
        }
        res = initNS0PushManagement(ctx);
        if(res != UA_STATUSCODE_GOOD)
            return res;
        res = UA_GDSReceiver_startTrustLists(ctx);
        if(res != UA_STATUSCODE_GOOD) {
            clearNS0PushManagement(ctx);
            return res;
        }
        UA_GDSReceiver_addManagedApplicationNodes(ctx);
#ifdef UA_ENABLE_RBAC
        /* Restrict the GDS methods to the SecurityAdmin role. Runs after the
         * ns0 GDS nodes have been created so the permissions can be applied.
         * The AccessControl plugin can restrict the methods as well. So a
         * failure is only logged. */
        res = initGDSRolePermissions(drv->server);
        if(res != UA_STATUSCODE_GOOD) {
            UA_ServerConfig *sc = UA_Server_getConfig(drv->server);
            UA_LOG_WARNING(sc->logging, UA_LOGCATEGORY_SERVER,
                           "Could not restrict the PushManagement methods to "
                           "the SecurityAdmin role (%s). Only the AccessControl "
                           "restricts them.", UA_StatusCode_name(res));
        }
#endif
        ctx->initialized = true;
    }

    drv->state = UA_LIFECYCLESTATE_STARTED;

    return UA_STATUSCODE_GOOD;
}

static void
gdsReceiverStop(UA_Driver *drv) {
    UA_GDSReceiverContext *ctx = (UA_GDSReceiverContext*)drv;
    if(ctx->initialized) {
        UA_StatusCode res = UA_GDSReceiver_removeManagedApplicationNodes(ctx);
        if(res != UA_STATUSCODE_GOOD)
            UA_LOG_WARNING(UA_Server_getConfig(drv->server)->logging, UA_LOGCATEGORY_SERVER,
                           "GDS managed application cleanup deferred: %s",
                           UA_StatusCode_name(res));
        res = UA_GDSReceiver_stopTrustLists(ctx);
        if(res != UA_STATUSCODE_GOOD)
            UA_LOG_WARNING(UA_Server_getConfig(drv->server)->logging, UA_LOGCATEGORY_SERVER,
                           "GDS TrustList cleanup deferred: %s", UA_StatusCode_name(res));
        res = clearNS0PushManagement(ctx);
        if(res != UA_STATUSCODE_GOOD)
            UA_LOG_WARNING(UA_Server_getConfig(drv->server)->logging, UA_LOGCATEGORY_SERVER,
                           "GDS PushManagement cleanup deferred: %s", UA_StatusCode_name(res));
        ctx->initialized = false;
    }
    if(ctx->pendingDelayedCallbacks > 0)
        drv->state = UA_LIFECYCLESTATE_STOPPING;
    else
        drv->state = UA_LIFECYCLESTATE_STOPPED;
}

static UA_StatusCode
gdsReceiverFree(UA_Driver *drv) {
    if(drv->state != UA_LIFECYCLESTATE_STOPPED) {
        if(drv->server) {
            UA_ServerConfig *sc = UA_Server_getConfig(drv->server);
            UA_LOG_ERROR(sc->logging, UA_LOGCATEGORY_SERVER,
                         "Cannot delete the GDS Receiver driver because "
                         "it is not stopped");
        }
        return UA_STATUSCODE_BADINTERNALERROR;
    }

    UA_GDSReceiverContext *ctx = (UA_GDSReceiverContext*)drv;
    UA_StatusCode res = UA_GDSReceiver_deleteTrustLists(ctx, NULL);
    if(res != UA_STATUSCODE_GOOD)
        return res;
    res = clearNS0PushManagement(ctx);
    if(res != UA_STATUSCODE_GOOD)
        return res;
    res = UA_GDSReceiver_clearManagedApplications(ctx);
    if(res != UA_STATUSCODE_GOOD)
        return res;
    UA_GDSTransaction_clear(&ctx->transaction);
    UA_KeyValueMap_clear(&drv->params);

    /* Free SecureChannel Metadata */
    ChannelMetadata *cm, *cm_tmp;
    LIST_FOREACH_SAFE(cm, &ctx->secureChannels, pointers, cm_tmp) {
        LIST_REMOVE(cm, pointers);
        UA_NodeId_clear(&cm->certificateTypeId);
        UA_ByteString_clear(&cm->certificate);
        UA_free(cm);
    }

    UA_GDSPendingCsr *pc, *pc_tmp;
    LIST_FOREACH_SAFE(pc, &ctx->pendingCsrs, pointers, pc_tmp) {
        LIST_REMOVE(pc, pointers);
        deletePendingCsr(pc);
    }

    UA_free(drv);
    return UA_STATUSCODE_GOOD;
}

UA_GDSReceiver *
UA_GDSReceiver_new(void) {
    UA_GDSReceiverContext *ctx = (UA_GDSReceiverContext*)UA_calloc(1, sizeof(UA_GDSReceiverContext));
    if(!ctx)
        return NULL;

    ctx->drv.driverType = UA_DRIVERTYPE_GDS_RECEIVER;
    ctx->drv.name = UA_STRING("gds-receiver");
    ctx->drv.start = gdsReceiverStart;
    ctx->drv.stop = gdsReceiverStop;
    ctx->drv.free = gdsReceiverFree;

    ctx->drv.notificationCallback = receiverNotificationCallback;
    ctx->drv.notificationFilter = UA_APPLICATIONNOTIFICATIONTYPE_SECURECHANNEL |
        UA_APPLICATIONNOTIFICATIONTYPE_SESSION;
    LIST_INIT(&ctx->trustLists);
    UA_UtcTime now = UA_DateTime_now();
    for(size_t i = 0; i < UA_GDSRECEIVER_SERVERTRUSTLISTS; i++)
        ctx->serverLastUpdateTimes[i] = now;

    return (UA_GDSReceiver*)ctx;
}

#endif
