/* This work is licensed under a Creative Commons CCZero 1.0 Universal License.
 * See http://creativecommons.org/publicdomain/zero/1.0/ for more information.
 *
 *    Copyright 2020 (c) Wind River Systems, Inc.
 *    Copyright 2020 (c) basysKom GmbH
 *    Copyright 2024 (c) Fraunhofer IOSB (Author: Noel Graf)
 *    Copyright 2024 (c) Siemens AG (Authors: Tin Raic, Thomas Zeschg)
 */

#include <open62541/util.h>
#include <open62541/plugin/certificategroup_default.h>

#if defined(UA_ENABLE_ENCRYPTION_OPENSSL) || defined(UA_ENABLE_ENCRYPTION_LIBRESSL)
#include <openssl/err.h>
#include <openssl/x509.h>
#include <openssl/x509_vfy.h>
#include <openssl/x509v3.h>
#include <openssl/pem.h>

#include "libc_time.h"
#include "securitypolicy_common.h"
#include "utf8.h"

#define SHA1_DIGEST_LENGTH 20

/* Configuration parameters */

#define MEMORYCERTSTORE_PARAMETERSSIZE 2
#define MEMORYCERTSTORE_PARAMINDEX_MAXTRUSTLISTSIZE 0
#define MEMORYCERTSTORE_PARAMINDEX_MAXREJECTEDLISTSIZE 1

/* The deprecated names of the parameters follow the current names. They are the
 * names this backend used before it was aligned with the documentation and the
 * mbedTLS backend. */
#define MEMORYCERTSTORE_DEPRECATEDOFFSET MEMORYCERTSTORE_PARAMETERSSIZE

static const UA_KeyValueRestriction
MemoryCertStoreParameters[2 * MEMORYCERTSTORE_PARAMETERSSIZE] = {
    {{0, UA_STRING_STATIC("max-trust-listsize")}, &UA_TYPES[UA_TYPES_UINT32], false, true, false},
    {{0, UA_STRING_STATIC("max-rejected-listsize")}, &UA_TYPES[UA_TYPES_UINT32], false, true, false},
    {{0, UA_STRING_STATIC("maxTrustListSize")}, &UA_TYPES[UA_TYPES_UINT32], false, true, false},
    {{0, UA_STRING_STATIC("maxRejectedListSize")}, &UA_TYPES[UA_TYPES_UINT32], false, true, false}
};

struct MemoryCertStore;
typedef struct MemoryCertStore MemoryCertStore;

struct MemoryCertStore {
    UA_TrustListDataType trustList;
    size_t rejectedCertificatesSize;
    UA_ByteString *rejectedCertificates;

    UA_UInt32 maxTrustListSize;
    UA_UInt32 maxRejectedListSize;

    UA_Boolean reloadRequired;

    STACK_OF(X509) *trustedCertificates;
    STACK_OF(X509) *issuerCertificates;
    STACK_OF(X509_CRL) *crls;
};

static UA_Boolean
openSSLCheckCA(X509 *cert);

static UA_StatusCode
MemoryCertStore_removeFromTrustList(UA_CertificateGroup *certGroup, const UA_TrustListDataType *trustList) {
    /* Check parameter */
    if(certGroup == NULL || trustList == NULL) {
        return UA_STATUSCODE_BADINTERNALERROR;
    }

    MemoryCertStore *context = (MemoryCertStore *)certGroup->context;
    context->reloadRequired = true;
    return UA_TrustListDataType_remove(trustList, &context->trustList);
}

static UA_StatusCode
MemoryCertStore_getTrustList(UA_CertificateGroup *certGroup, UA_TrustListDataType *trustList) {
    /* Check parameter */
    if(certGroup == NULL || trustList == NULL) {
        return UA_STATUSCODE_BADINTERNALERROR;
    }

    MemoryCertStore *context = (MemoryCertStore *)certGroup->context;
    UA_TrustListDataType masked = context->trustList;
    masked.specifiedLists = trustList->specifiedLists & UA_TRUSTLISTMASKS_ALL;
    if(!(masked.specifiedLists & UA_TRUSTLISTMASKS_TRUSTEDCERTIFICATES)) {
        masked.trustedCertificatesSize = 0;
        masked.trustedCertificates = NULL;
    }
    if(!(masked.specifiedLists & UA_TRUSTLISTMASKS_TRUSTEDCRLS)) {
        masked.trustedCrlsSize = 0;
        masked.trustedCrls = NULL;
    }
    if(!(masked.specifiedLists & UA_TRUSTLISTMASKS_ISSUERCERTIFICATES)) {
        masked.issuerCertificatesSize = 0;
        masked.issuerCertificates = NULL;
    }
    if(!(masked.specifiedLists & UA_TRUSTLISTMASKS_ISSUERCRLS)) {
        masked.issuerCrlsSize = 0;
        masked.issuerCrls = NULL;
    }
    return UA_TrustListDataType_copy(&masked, trustList);
}

static UA_StatusCode
MemoryCertStore_setTrustList(UA_CertificateGroup *certGroup, const UA_TrustListDataType *trustList) {
    /* Check parameter */
    if(certGroup == NULL || trustList == NULL) {
        return UA_STATUSCODE_BADINTERNALERROR;
    }

    MemoryCertStore *context = (MemoryCertStore *)certGroup->context;
    if(context->maxTrustListSize != 0 && UA_TrustListDataType_getSize(trustList) > context->maxTrustListSize) {
        return UA_STATUSCODE_BADINTERNALERROR;
    }
    context->reloadRequired = true;
    /* Remove the section of the trust list that needs to be reset, while keeping the remaining parts intact */
    return UA_TrustListDataType_set(trustList, &context->trustList);
}

static UA_StatusCode
MemoryCertStore_addToTrustList(UA_CertificateGroup *certGroup, const UA_TrustListDataType *trustList) {
    /* Check parameter */
    if(certGroup == NULL || trustList == NULL) {
        return UA_STATUSCODE_BADINTERNALERROR;
    }

    MemoryCertStore *context = (MemoryCertStore *)certGroup->context;
    if(context->maxTrustListSize != 0 && UA_TrustListDataType_getSize(&context->trustList) + UA_TrustListDataType_getSize(trustList) > context->maxTrustListSize) {
        return UA_STATUSCODE_BADINTERNALERROR;
    }
    context->reloadRequired = true;
    return UA_TrustListDataType_add(trustList, &context->trustList);
}

static UA_StatusCode
MemoryCertStore_getRejectedList(UA_CertificateGroup *certGroup, UA_ByteString **rejectedList, size_t *rejectedListSize) {
    /* Check parameter */
    if(certGroup == NULL || rejectedList == NULL || rejectedListSize == NULL) {
        return UA_STATUSCODE_BADINTERNALERROR;
    }

    MemoryCertStore *context = (MemoryCertStore *)certGroup->context;
    UA_StatusCode retval = UA_Array_copy(context->rejectedCertificates, context->rejectedCertificatesSize,
                                         (void**)rejectedList, &UA_TYPES[UA_TYPES_BYTESTRING]);

    if(retval == UA_STATUSCODE_GOOD)
        *rejectedListSize = context->rejectedCertificatesSize;

    return retval;
}

static UA_StatusCode
openSSLCheckCrlMatch(X509 *cert, X509_CRL *crl) {
    const X509_NAME *certSubject = X509_get_subject_name(cert);
    if(!certSubject)
        return UA_STATUSCODE_BADINTERNALERROR;

    const X509_NAME *crlIssuer = X509_CRL_get_issuer(crl);
    if(!crlIssuer) {
        return UA_STATUSCODE_BADINTERNALERROR;
    }

    if(X509_NAME_cmp(certSubject, crlIssuer) == 0)
        return UA_STATUSCODE_GOOD;

    return UA_STATUSCODE_BADNOMATCH;
}

static UA_StatusCode
openSSLFindCrls(UA_CertificateGroup *certGroup, const UA_ByteString *certificate,
                const UA_ByteString *crlList, const size_t crlListSize,
                UA_ByteString **crls, size_t *crlsSize) {
    UA_StatusCode retval = UA_STATUSCODE_GOOD;

    X509 *cert = UA_OpenSSL_LoadCertificate(certificate, EVP_PKEY_NONE);
    if(!cert)
        return UA_STATUSCODE_BADINTERNALERROR;

    /* Check if the certificate is a CA certificate.
     * Only a CA certificate can have a CRL. */
    if(!openSSLCheckCA(cert)) {
        UA_LOG_WARNING(certGroup->logging, UA_LOGCATEGORY_SECURITYPOLICY,
                       "The certificate is not a CA certificate and therefore does not have a CRL.");
        X509_free(cert);
        return UA_STATUSCODE_GOOD;
    }

    UA_Boolean foundMatch = false;
    for(size_t i = 0; i < crlListSize; i++) {
        X509_CRL *crl = UA_OpenSSL_LoadCrl(&crlList[i]);
        if(!crl) {
            X509_free(cert);
            return UA_STATUSCODE_BADINTERNALERROR;
        }

        retval = openSSLCheckCrlMatch(cert, crl);
        X509_CRL_free(crl);
        if(retval != UA_STATUSCODE_GOOD) {
            continue;
        }

        /* Continue the search, as a certificate may be associated with multiple CRLs. */
        foundMatch = true;
        retval = UA_Array_appendCopy((void **)crls, crlsSize, &crlList[i],
                                 &UA_TYPES[UA_TYPES_BYTESTRING]);
        if(retval != UA_STATUSCODE_GOOD) {
            X509_free(cert);
            return retval;
        }
    }
    X509_free(cert);
    if(!foundMatch)
        return UA_STATUSCODE_BADNOMATCH;

    return UA_STATUSCODE_GOOD;
}

static UA_StatusCode
MemoryCertStore_getCertificateCrls(UA_CertificateGroup *certGroup, const UA_ByteString *certificate,
                                   const UA_Boolean isTrusted, UA_ByteString **crls,
                                   size_t *crlsSize) {
    /* Check parameter */
    if(certGroup == NULL || certificate == NULL || crls == NULL) {
        return UA_STATUSCODE_BADINTERNALERROR;
    }

    MemoryCertStore *context = (MemoryCertStore *)certGroup->context;

    if(isTrusted) {
        return openSSLFindCrls(certGroup, certificate,
                               context->trustList.trustedCrls,
                               context->trustList.trustedCrlsSize, crls,
                               crlsSize);
    }
    return openSSLFindCrls(certGroup, certificate,
                           context->trustList.issuerCrls,
                           context->trustList.issuerCrlsSize, crls,
                           crlsSize);
}

static UA_StatusCode
MemoryCertStore_addToRejectedList(UA_CertificateGroup *certGroup, const UA_ByteString *certificate) {
    /* Check parameter */
    if(certGroup == NULL || certificate == NULL) {
        return UA_STATUSCODE_BADINTERNALERROR;
    }

    MemoryCertStore *context = (MemoryCertStore *)certGroup->context;

    /* check duplicate certificate */
    for(size_t i = 0; i < context->rejectedCertificatesSize; i++) {
        if(UA_ByteString_equal(certificate, &context->rejectedCertificates[i]))
            return UA_STATUSCODE_GOOD; /* certificate already exist */
    }

    /* Store rejected certificate */
    if(context->maxRejectedListSize == 0 || context->rejectedCertificatesSize < context->maxRejectedListSize) {
        return UA_Array_appendCopy((void**)&context->rejectedCertificates, &context->rejectedCertificatesSize,
                                   certificate, &UA_TYPES[UA_TYPES_BYTESTRING]);
    }
    UA_Array_delete(context->rejectedCertificates, context->rejectedCertificatesSize, &UA_TYPES[UA_TYPES_BYTESTRING]);
    context->rejectedCertificates = NULL;
    context->rejectedCertificatesSize = 0;
    return UA_Array_appendCopy((void**)&context->rejectedCertificates, &context->rejectedCertificatesSize,
                               certificate, &UA_TYPES[UA_TYPES_BYTESTRING]);
}

static void
MemoryCertStore_clear(UA_CertificateGroup *certGroup) {
    /* check parameter */
    if(certGroup == NULL) {
        return;
    }

    UA_NodeId_clear(&certGroup->certificateGroupId);

    MemoryCertStore *context = (MemoryCertStore *)certGroup->context;
    if(context) {
        UA_TrustListDataType_clear(&context->trustList);

        UA_Array_delete(context->rejectedCertificates, context->rejectedCertificatesSize, &UA_TYPES[UA_TYPES_BYTESTRING]);
        context->rejectedCertificates = NULL;
        context->rejectedCertificatesSize = 0;

        sk_X509_pop_free(context->trustedCertificates, X509_free);
        sk_X509_pop_free(context->issuerCertificates, X509_free);
        sk_X509_CRL_pop_free(context->crls, X509_CRL_free);

        UA_free(context);
        certGroup->context = NULL;
    }
}

static UA_StatusCode
reloadCertificates(UA_CertificateGroup *certGroup) {
    /* Check parameter */
    if(certGroup == NULL) {
        return UA_STATUSCODE_BADINTERNALERROR;
    }

    MemoryCertStore *context = (MemoryCertStore *)certGroup->context;

    sk_X509_pop_free(context->trustedCertificates, X509_free);
    context->trustedCertificates = sk_X509_new_null();
    if(context->trustedCertificates == NULL) {
        return UA_STATUSCODE_BADOUTOFMEMORY;
    }
    for(size_t i = 0; i < context->trustList.trustedCertificatesSize; i++) {
        X509 *cert = UA_OpenSSL_LoadCertificate(&context->trustList.trustedCertificates[i], EVP_PKEY_NONE);
        if(cert == NULL)
            return UA_STATUSCODE_BADINTERNALERROR;
        sk_X509_push(context->trustedCertificates, cert);
    }

    sk_X509_pop_free(context->issuerCertificates, X509_free);
    context->issuerCertificates = sk_X509_new_null();
    if(context->issuerCertificates == NULL) {
        return UA_STATUSCODE_BADOUTOFMEMORY;
    }
    for(size_t i = 0; i < context->trustList.issuerCertificatesSize; i++) {
        X509 *cert = UA_OpenSSL_LoadCertificate(&context->trustList.issuerCertificates[i], EVP_PKEY_NONE);
        if(cert == NULL)
            return UA_STATUSCODE_BADINTERNALERROR;
        sk_X509_push(context->issuerCertificates, cert);
    }

    sk_X509_CRL_pop_free(context->crls, X509_CRL_free);
    context->crls = sk_X509_CRL_new_null();
    if(context->crls == NULL) {
        return UA_STATUSCODE_BADOUTOFMEMORY;
    }
    for(size_t i = 0; i < context->trustList.trustedCrlsSize; i++) {
        X509_CRL * crl = NULL;
        BIO * bio = NULL;

        bio = BIO_new_mem_buf((void *)context->trustList.trustedCrls[i].data,
                              (int)context->trustList.trustedCrls[i].length);
        /* Try to load DER encoded CRL */
        crl = d2i_X509_CRL_bio(bio, NULL);
        if(crl == NULL) {
            /* Try to load PEM encoded CRL */
            (void)BIO_reset(bio);
            crl = PEM_read_bio_X509_CRL(bio, NULL, NULL, NULL);
        }
        BIO_free(bio);

        if(crl == NULL)
            return UA_STATUSCODE_BADINTERNALERROR;
        sk_X509_CRL_push(context->crls, crl);
    }
    for(size_t i = 0; i < context->trustList.issuerCrlsSize; i++) {
        X509_CRL * crl = NULL;
        BIO * bio = NULL;

        bio = BIO_new_mem_buf((void *)context->trustList.issuerCrls[i].data,
                              (int)context->trustList.issuerCrls[i].length);
        /* Try to load DER encoded Issuer CRL */
        crl = d2i_X509_CRL_bio(bio, NULL);
        if(crl == NULL) {
            /* Try to load PEM encoded Issuer CRL */
            (void)BIO_reset(bio);
            crl = PEM_read_bio_X509_CRL(bio, NULL, NULL, NULL);
        }
        BIO_free(bio);

        if(crl == NULL)
            return UA_STATUSCODE_BADINTERNALERROR;
        sk_X509_CRL_push(context->crls, crl);
    }

    return UA_STATUSCODE_GOOD;
}

/* Find binary substring. Taken and adjusted from
 * http://tungchingkai.blogspot.com/2011/07/binary-strstr.html */

static const unsigned char *
UA_Bstrstr(const unsigned char *s1, size_t l1, const unsigned char *s2, size_t l2) {
    if(l2 == 0)
        return s1;
    if(l2 > l1)
        return NULL;
    size_t limit = l1 - l2 + 1;
    for(size_t i = 0; i < limit; i++) {
        if(s1[i] == s2[0] && memcmp(&s1[i], s2, l2) == 0)
            return &s1[i];
    }
    return NULL;
}

static const unsigned char openssl_PEM_PRE[28] = "-----BEGIN CERTIFICATE-----";

/* Extract the leaf certificate from a bytestring that may contain an entire chain */
static X509 *
openSSLLoadLeafCertificate(UA_ByteString cert, size_t *offset) {
    if(cert.length <= *offset)
        return NULL;
    cert.length -= *offset;
    cert.data += *offset;

    /* Detect DER encoding. Extract the encoding length and cut. */
    if(cert.length >= 4 && cert.data[0] == 0x30 && cert.data[1] == 0x82) {
        /* The certificate length is encoded after the magic bytes */
        size_t certLen = 4; /* Magic numbers + length bytes */
        certLen += (size_t)(((uint16_t)cert.data[2]) << 8);
        certLen += cert.data[3];
        if(certLen > cert.length)
            return NULL;
        cert.length = certLen;
        *offset += certLen;
        const UA_Byte *dataPtr = cert.data;
        return d2i_X509(NULL, &dataPtr, (long)cert.length);
    }

    /* Assume PEM encoding. Detect multiple certificates and cut. */
    if(cert.length > 27 * 4) {
        const unsigned char *match =
            UA_Bstrstr(&cert.data[27*2], cert.length - (27*2),
                       openssl_PEM_PRE, 27);
        if(match)
            cert.length = (uintptr_t)(match - cert.data);
    }
    *offset += cert.length;

    BIO *bio = BIO_new_mem_buf((void *) cert.data, (int)cert.length);
    X509 *result = PEM_read_bio_X509(bio, NULL, NULL, NULL);
    BIO_free(bio);
    return result;
}

/* The bytestring might contain an entire certificate chain. The first
 * stack-element is the leaf certificate itself. The remaining ones are
 * potential issuer certificates. */
static STACK_OF(X509) *
openSSLLoadCertificateStack(const UA_ByteString cert) {
    size_t offset = 0;
    X509 *x509 = NULL;
    STACK_OF(X509) *result = sk_X509_new_null();
    if(!result)
        return NULL;
    while((x509 = openSSLLoadLeafCertificate(cert, &offset))) {
        sk_X509_push(result, x509);
    }
    return result;
}

/* Return the first matching issuer candidate AFTER prev */
static X509 *
openSSLFindNextIssuer(MemoryCertStore *ctx, STACK_OF(X509) *stack, X509 *x509, X509 *prev) {
    /* First check issuers from the stack - provided in the same bytestring as
     * the certificate. This can also return x509 itself. */
    const X509_NAME *in = X509_get_issuer_name(x509);
    do {
        int size = sk_X509_num(stack);
        for(int i = 0; i < size; i++) {
            X509 *candidate = sk_X509_value(stack, i);
            if(prev) {
                if(prev == candidate)
                    prev = NULL; /* This was the last issuer we tried to verify */
                continue;
            }
            /* This checks subject/issuer name and the key usage of the issuer.
             * It does not verify the validity period and if the issuer key was
             * used for the signature. We check that afterwards. */
            if(X509_NAME_cmp(in, X509_get_subject_name(candidate)) == 0)
                return candidate;
        }
        /* Switch from the stack that came with the cert to the issuer list and
         * then to the trust list. */
        if(stack == ctx->trustedCertificates)
            stack = NULL;
        else if(stack == ctx->issuerCertificates)
            stack = ctx->trustedCertificates;
        else
            stack = ctx->issuerCertificates;
    } while(stack);
    return NULL;
}

/* Is the certificate a CA? */
static UA_Boolean
openSSLCheckCA(X509 *cert) {
    uint32_t flags = X509_get_extension_flags(cert);
    /* The basic constraints must be set with the CA flag true */
    if(!(flags & EXFLAG_CA))
        return false;

    /* The Key Usage extension must be set */
    if(!(flags & EXFLAG_KUSAGE))
        return false;

    /* The Key Usage must include cert signing and CRL issuing */
    uint32_t usage = X509_get_key_usage(cert);
    if(!(usage & KU_KEY_CERT_SIGN) || !(usage & KU_CRL_SIGN))
        return false;

    return true;
}

/* Upper bound on the number of signature verifications while building the
 * chain, shared across the entire recursive search via chainVerifyOps. The
 * candidate stack can contain several certificates with the same
 * subject/issuer name (e.g. during a CA rollover), in which case the search
 * backtracks and tries each of them at every depth. Without a combined
 * limit, a peer-supplied stack with many same-named candidates makes the
 * number of signature verifications grow with the depth, not just the
 * candidate count. The signatures of the matching revocation lists are verified
 * for every candidate and count as well. */
#define UA_OPENSSL_MAX_CHAIN_VERIFY_OPS 1000

/* A revocation list is only used if it is signed by the issuer (RFC 5280,
 * 6.3.3). Otherwise it counts as not available. */
static UA_Boolean
openSSLCrlUsable(UA_CertificateGroup *cg, X509_CRL *crl, X509 *issuer) {
    if(X509_CRL_verify(crl, X509_get0_pubkey(issuer)) == 1)
        return true;
    UA_LOG_WARNING(cg->logging, UA_LOGCATEGORY_SECURITYPOLICY,
                   "Ignoring a revocation list that is not signed by the issuer");
    return false;
}

static UA_StatusCode
openSSLCheckRevoked(UA_CertificateGroup *cg, MemoryCertStore *ctx,
                    X509 *cert, X509 *issuer, size_t *chainVerifyOps) {
    const ASN1_INTEGER *sn = X509_get0_serialNumber(cert);
    const X509_NAME *in = X509_get_issuer_name(cert);
    int size = sk_X509_CRL_num(ctx->crls);

    if(size == 0) {
        UA_LOG_WARNING(cg->logging, UA_LOGCATEGORY_SECURITYPOLICY,
                       "Zero revocation lists have been loaded. "
                       "This seems intentional - omitting the check.");
        return UA_STATUSCODE_GOOD;
    }

    /* Loop over the crl and match the Issuer Name */
    UA_StatusCode res = UA_STATUSCODE_BADCERTIFICATEREVOCATIONUNKNOWN;
    for(int i = 0; i < size; i++) {
        /* The crl contains a list of serial numbers from the same issuer */
        X509_CRL *crl = sk_X509_CRL_value(ctx->crls, i);
        if(X509_NAME_cmp(in, X509_CRL_get_issuer(crl)) != 0)
            continue;
        if(++(*chainVerifyOps) > UA_OPENSSL_MAX_CHAIN_VERIFY_OPS)
            return UA_STATUSCODE_BADCERTIFICATEREVOCATIONUNKNOWN;
        if(!openSSLCrlUsable(cg, crl, issuer))
            continue;
        STACK_OF(X509_REVOKED) *rs = X509_CRL_get_REVOKED(crl);
        int rsize = sk_X509_REVOKED_num(rs);
        for(int j = 0; j < rsize; j++) {
            X509_REVOKED *r = sk_X509_REVOKED_value(rs, j);
            if(ASN1_INTEGER_cmp(sn, X509_REVOKED_get0_serialNumber(r)) == 0)
                return UA_STATUSCODE_BADCERTIFICATEREVOKED;
        }
        res = UA_STATUSCODE_GOOD; /* There was at least one crl that did not revoke (so far) */
    }
    return res;
}

#define UA_OPENSSL_MAX_CHAIN_LENGTH 10

static UA_StatusCode
openSSL_verifyChain(UA_CertificateGroup *cg, MemoryCertStore *ctx, STACK_OF(X509) *stack,
                    X509 **old_issuers, X509 *cert, int depth, size_t *chainVerifyOps) {
    /* Maximum chain length */
    if(depth == UA_OPENSSL_MAX_CHAIN_LENGTH)
        return UA_STATUSCODE_BADCERTIFICATECHAININCOMPLETE;

    /* Return the most specific error code. BADCERTIFICATECHAININCOMPLETE is
     * returned only if all possible chains are incomplete. */
    X509 *issuer = NULL;
    UA_StatusCode ret = UA_STATUSCODE_BADCERTIFICATECHAININCOMPLETE;
    while(ret != UA_STATUSCODE_GOOD) {
        /* Find the issuer. We jump back here to find a different path if a
         * subsequent check fails. */
        issuer = openSSLFindNextIssuer(ctx, stack, cert, issuer);
        if(!issuer)
            break;

        /* Bound the total backtracking effort for the whole chain search. */
        if(++(*chainVerifyOps) > UA_OPENSSL_MAX_CHAIN_VERIFY_OPS) {
            ret = UA_STATUSCODE_BADCERTIFICATECHAININCOMPLETE;
            break;
        }

        /* Verification Step: Certificate Usage
         * Can the issuer act as CA? Omit for self-signed leaf certificates. */
        if((depth > 0 || issuer != cert) && !openSSLCheckCA(issuer)) {
            ret = UA_STATUSCODE_BADCERTIFICATEISSUERUSENOTALLOWED;
            continue;
        }

        /* Verification Step: Signature */
        int opensslRet = X509_verify(cert, X509_get0_pubkey(issuer));
        if(opensslRet == -1) {
            return UA_STATUSCODE_BADCERTIFICATEINVALID; /* Ill-formed signature */
        } else if(opensslRet == 0) {
            ret = UA_STATUSCODE_BADCERTIFICATEINVALID;  /* Wrong issuer, try again */
            continue;
        }

        /* The certificate is self-signed. We have arrived at the top of the
         * chain. We check whether the certificate is trusted below. This is the
         * only place where we return UA_STATUSCODE_BADCERTIFICATEUNTRUSTED.
         * This signals that the chain is complete (but can be still
         * untrusted).
         *
         * Break here as we have reached the end of the chain. Omit the
         * Revocation Check for self-signed certificates. */
        if(cert == issuer || X509_cmp(cert, issuer) == 0) {
            ret = UA_STATUSCODE_BADCERTIFICATEUNTRUSTED;
            break;
        }

        /* Verification Step: Revocation Check */
        ret = openSSLCheckRevoked(cg, ctx, cert, issuer, chainVerifyOps);
        if(depth > 0) {
            if(ret == UA_STATUSCODE_BADCERTIFICATEREVOKED)
                ret = UA_STATUSCODE_BADCERTIFICATEISSUERREVOKED;
            if(ret == UA_STATUSCODE_BADCERTIFICATEREVOCATIONUNKNOWN)
                ret = UA_STATUSCODE_BADCERTIFICATEISSUERREVOCATIONUNKNOWN;
        }
        if(ret != UA_STATUSCODE_GOOD)
            continue;

        /* Detect (endless) loops of issuers. The last one can be skipped by the
         * check for self-signed just before. */
        for(int i = 0; i < depth; i++) {
            if(old_issuers[i] == issuer)
                return UA_STATUSCODE_BADCERTIFICATECHAININCOMPLETE;
        }
        old_issuers[depth] = issuer;

        /* We have found the issuer certificate used for the signature. Recurse
         * to the next certificate in the chain (verify the current issuer). */
        ret = openSSL_verifyChain(cg, ctx, stack, old_issuers, issuer, depth + 1,
                                   chainVerifyOps);
    }

    /* Is the certificate in the trust list? If yes, then we are done. */
    if(ret == UA_STATUSCODE_BADCERTIFICATEUNTRUSTED) {
        for(int i = 0; i < sk_X509_num(ctx->trustedCertificates); i++) {
            if(X509_cmp(cert, sk_X509_value(ctx->trustedCertificates, i)) == 0) {
                ret = UA_STATUSCODE_GOOD;
                break;
            }
        }
    }

    if (ret == UA_STATUSCODE_GOOD) {
        /* Verification Step: Validity Period */
        ASN1_TIME *notBefore = X509_get_notBefore(cert);
        ASN1_TIME *notAfter = X509_get_notAfter(cert);
        /* Valid if notBefore <= now < notAfter */
        time_t now = time(NULL);
        int nb = ASN1_TIME_cmp_time_t(notBefore, now);
        if(nb == 1 || nb == -2 || ASN1_TIME_cmp_time_t(notAfter, now) != 1)
            return (depth == 0) ? UA_STATUSCODE_BADCERTIFICATETIMEINVALID :
                UA_STATUSCODE_BADCERTIFICATEISSUERTIMEINVALID;
    }

    return ret;
}

/* This follows Part 6, 6.1.3 Determining if a Certificate is trusted.
 * It defines a sequence of steps for certificate verification. */
static UA_StatusCode
verifyCertificate(UA_CertificateGroup *certGroup, const UA_ByteString *certificate,
                  UA_Boolean allowCa) {
    /* Check parameter */
    if(certGroup == NULL || certGroup->context == NULL)
        return UA_STATUSCODE_BADINTERNALERROR;

    UA_StatusCode ret = UA_STATUSCODE_GOOD;
    MemoryCertStore *context = (MemoryCertStore *)certGroup->context;
    if(context->reloadRequired) {
        ret = reloadCertificates(certGroup);
        if(ret != UA_STATUSCODE_GOOD)
            return ret;
        context->reloadRequired = false;
    }

    /* Verification Step: Certificate Structure */
    STACK_OF(X509) *stack = openSSLLoadCertificateStack(*certificate);
    if(!stack || sk_X509_num(stack) < 1) {
        sk_X509_pop_free(stack, X509_free);
        return UA_STATUSCODE_BADCERTIFICATEINVALID;
    }

    /* Verification Step: Certificate Usage
     * Check whether the certificate is a User certificate or a CA certificate.
     * Refer the test case CTT/Security/Security Certificate Validation/029.js
     * for more details. Only the certificates of a TrustList can be CA
     * certificates. */
    X509 *leaf = sk_X509_value(stack, 0);
    if(!allowCa && openSSLCheckCA(leaf)) {
        sk_X509_pop_free(stack, X509_free);
        return UA_STATUSCODE_BADCERTIFICATEUSENOTALLOWED;
    }

    /* These steps are performed outside of this method.
     * Because we need the server or client context.
     * - Security Policy
     * - Host Name
     * - URI */

    /* Verification Step: Build Certificate Chain
     * We perform the checks for each certificate inside. */
    X509 *old_issuers[UA_OPENSSL_MAX_CHAIN_LENGTH];
    size_t chainVerifyOps = 0;
    ret = openSSL_verifyChain(certGroup, context, stack, old_issuers, leaf, 0,
                               &chainVerifyOps);
    sk_X509_pop_free(stack, X509_free);
    return ret;
}

static UA_StatusCode
MemoryCertStore_verifyCertificate(UA_CertificateGroup *certGroup,
                                  const UA_ByteString *certificate) {
    /* Check parameter */
    if(certGroup == NULL || certificate == NULL) {
        return UA_STATUSCODE_BADINVALIDARGUMENT;
    }

    UA_StatusCode retval = verifyCertificate(certGroup, certificate, false);
    if(retval != UA_STATUSCODE_GOOD) {
        if(MemoryCertStore_addToRejectedList(certGroup, certificate) != UA_STATUSCODE_GOOD) {
            UA_LOG_WARNING(certGroup->logging, UA_LOGCATEGORY_SECURITYPOLICY,
                           "Could not append certificate to rejected list");
        }
    }
    return retval;
}

/* Keys in namespace zero are reserved for the plugin. An unknown key or a value
 * of the wrong type is an error instead of being silently ignored. */
static UA_StatusCode
MemoryCertStore_setParameters(MemoryCertStore *context, const UA_Logger *logger,
                              const UA_KeyValueMap *params) {
    UA_StatusCode res =
        UA_KeyValueMap_validate(params, MemoryCertStoreParameters,
                                2 * MEMORYCERTSTORE_PARAMETERSSIZE, true, logger,
                                UA_LOGCATEGORY_SECURITYPOLICY, "CertificateGroup");
    if(res != UA_STATUSCODE_GOOD)
        return res;

    UA_UInt32 *targets[MEMORYCERTSTORE_PARAMETERSSIZE];
    targets[MEMORYCERTSTORE_PARAMINDEX_MAXTRUSTLISTSIZE] = &context->maxTrustListSize;
    targets[MEMORYCERTSTORE_PARAMINDEX_MAXREJECTEDLISTSIZE] = &context->maxRejectedListSize;

    for(size_t i = 0; i < MEMORYCERTSTORE_PARAMETERSSIZE; i++) {
        const UA_QualifiedName *name = &MemoryCertStoreParameters[i].name;
        const UA_QualifiedName *oldName =
            &MemoryCertStoreParameters[MEMORYCERTSTORE_DEPRECATEDOFFSET + i].name;

        if(UA_KeyValueMap_contains(params, *oldName)) {
            UA_LOG_WARNING(logger, UA_LOGCATEGORY_SECURITYPOLICY,
                           "The CertificateGroup parameter 0:%.*s is deprecated, "
                           "use 0:%.*s instead",
                           (int)oldName->name.length, oldName->name.data,
                           (int)name->name.length, name->name.data);
        }

        /* The current name takes precedence if both are given */
        const UA_UInt32 *value = (const UA_UInt32*)
            UA_KeyValueMap_getScalar(params, *name, &UA_TYPES[UA_TYPES_UINT32]);
        if(!value)
            value = (const UA_UInt32*)
                UA_KeyValueMap_getScalar(params, *oldName, &UA_TYPES[UA_TYPES_UINT32]);
        if(value)
            *targets[i] = *value;
    }
    return UA_STATUSCODE_GOOD;
}

UA_StatusCode
UA_CertificateGroup_Memorystore(UA_CertificateGroup *certGroup,
                                UA_NodeId *certificateGroupId,
                                const UA_TrustListDataType *trustList,
                                const UA_Logger *logger,
                                const UA_KeyValueMap *params) {

    if(certGroup == NULL || certificateGroupId == NULL) {
        return UA_STATUSCODE_BADINTERNALERROR;
    }

    UA_StatusCode retval = UA_STATUSCODE_GOOD;

    /* Clear if the plugin is already initialized */
    if(certGroup->clear)
        certGroup->clear(certGroup);

    UA_NodeId_copy(certificateGroupId, &certGroup->certificateGroupId);
    certGroup->logging = logger;

    certGroup->getTrustList = MemoryCertStore_getTrustList;
    certGroup->setTrustList = MemoryCertStore_setTrustList;
    certGroup->addToTrustList = MemoryCertStore_addToTrustList;
    certGroup->removeFromTrustList = MemoryCertStore_removeFromTrustList;
    certGroup->getRejectedList = MemoryCertStore_getRejectedList;
    certGroup->getCertificateCrls = MemoryCertStore_getCertificateCrls;
    certGroup->verifyCertificate = MemoryCertStore_verifyCertificate;
    certGroup->clear = MemoryCertStore_clear;

    /* Set PKI Store context data */
    MemoryCertStore *context = (MemoryCertStore *)UA_calloc(1, sizeof(MemoryCertStore));
    if(!context) {
        retval = UA_STATUSCODE_BADOUTOFMEMORY;
        goto cleanup;
    }
    certGroup->context = context;
    /* Default values */
    context->maxTrustListSize = 65535;
    context->maxRejectedListSize = 100;

    if(params) {
        retval = MemoryCertStore_setParameters(context, logger, params);
        if(retval != UA_STATUSCODE_GOOD)
            goto cleanup;
    }

    UA_TrustListDataType_add(trustList, &context->trustList);
    reloadCertificates(certGroup);

    return UA_STATUSCODE_GOOD;

cleanup:
    certGroup->clear(certGroup);
    return retval;
}

UA_StatusCode
UA_CertificateUtils_verifyApplicationUri(const UA_ByteString *certificate,
                                         const UA_String *applicationURI) {
    const unsigned char *pData = certificate->data;
    if(!pData)
        return UA_STATUSCODE_BADSECURITYCHECKSFAILED;

    X509 *certificateX509 = UA_OpenSSL_LoadCertificate(certificate, EVP_PKEY_NONE);
    if(!certificateX509)
        return UA_STATUSCODE_BADSECURITYCHECKSFAILED;

    GENERAL_NAMES *pNames = (GENERAL_NAMES *)
        X509_get_ext_d2i(certificateX509, NID_subject_alt_name, NULL, NULL);
    if(!pNames) {
        X509_free(certificateX509);
        return UA_STATUSCODE_BADSECURITYCHECKSFAILED;
    }

    UA_String subjectURI = UA_STRING_NULL;
    for(int i = 0; i < sk_GENERAL_NAME_num(pNames); i++) {
        GENERAL_NAME *value = sk_GENERAL_NAME_value(pNames, i);
        if(value->type == GEN_URI) {
            subjectURI.length = (size_t)ASN1_STRING_length(value->d.ia5);
            subjectURI.data = (UA_Byte*)UA_malloc(subjectURI.length);
            if(!subjectURI.data) {
                X509_free(certificateX509);
                sk_GENERAL_NAME_pop_free(pNames, GENERAL_NAME_free);
                return UA_STATUSCODE_BADSECURITYCHECKSFAILED;
            }
            (void)memcpy(subjectURI.data, ASN1_STRING_get0_data(value->d.ia5),
                         subjectURI.length);
            break;
        }
    }

    UA_StatusCode ret = UA_STATUSCODE_BADCERTIFICATEURIINVALID;
    if(subjectURI.length > 0 &&
       subjectURI.length == applicationURI->length &&
       memcmp(subjectURI.data, applicationURI->data, subjectURI.length) == 0)
        ret = UA_STATUSCODE_GOOD;

    X509_free(certificateX509);
    sk_GENERAL_NAME_pop_free(pNames, GENERAL_NAME_free);
    UA_String_clear(&subjectURI);
    return ret;
}

UA_StatusCode
UA_CertificateUtils_getApplicationUri(const UA_ByteString *certificate,
                                      UA_String *applicationUri) {
    if(applicationUri)
        *applicationUri = UA_STRING_NULL;
    if(!certificate || certificate->length == 0 || !certificate->data ||
       !applicationUri)
        return UA_STATUSCODE_BADINVALIDARGUMENT;
    X509 *x509 = UA_OpenSSL_LoadCertificate(certificate, EVP_PKEY_NONE);
    if(!x509)
        return UA_STATUSCODE_BADCERTIFICATEINVALID;

    /* NULL if the extension is missing or occurs more than once */
    GENERAL_NAMES *names = (GENERAL_NAMES *)
        X509_get_ext_d2i(x509, NID_subject_alt_name, NULL, NULL);
    X509_free(x509);
    if(!names)
        return UA_STATUSCODE_BADCERTIFICATEURIINVALID;

    /* The subjectAltName shall have exactly one URI (Part 6 §6.2.2) */
    const ASN1_IA5STRING *uri = NULL;
    size_t uriCount = 0;
    for(int i = 0; i < sk_GENERAL_NAME_num(names); i++) {
        const GENERAL_NAME *name = sk_GENERAL_NAME_value(names, i);
        if(name->type != GEN_URI)
            continue;
        uri = name->d.uniformResourceIdentifier;
        uriCount++;
    }

    UA_StatusCode res = UA_STATUSCODE_BADCERTIFICATEURIINVALID;
    if(uriCount == 1 && ASN1_STRING_length(uri) > 0) {
        size_t length = (size_t)ASN1_STRING_length(uri);
        applicationUri->data = (UA_Byte*)UA_malloc(length);
        if(applicationUri->data) {
            memcpy(applicationUri->data, ASN1_STRING_get0_data(uri), length);
            applicationUri->length = length;
            res = UA_STATUSCODE_GOOD;
        } else {
            res = UA_STATUSCODE_BADOUTOFMEMORY;
        }
    }
    sk_GENERAL_NAME_pop_free(names, GENERAL_NAME_free);
    return res;
}

UA_StatusCode
UA_CertificateUtils_getExpirationDate(UA_ByteString *certificate,
                                      UA_DateTime *expiryDateTime) {
    X509 *x509 = UA_OpenSSL_LoadCertificate(certificate, EVP_PKEY_NONE);
    if(!x509)
        return UA_STATUSCODE_BADSECURITYCHECKSFAILED;

    /* Get the certificate Expiry date */
    ASN1_TIME *not_after = X509_get_notAfter(x509);

    struct tm dtTime;
    ASN1_TIME_to_tm(not_after, &dtTime);
    X509_free(x509);

    struct musl_tm dateTime;
    memset(&dateTime, 0, sizeof(struct musl_tm));
    dateTime.tm_year = dtTime.tm_year;
    dateTime.tm_mon = dtTime.tm_mon;
    dateTime.tm_mday = dtTime.tm_mday;
    dateTime.tm_hour = dtTime.tm_hour;
    dateTime.tm_min = dtTime.tm_min;
    dateTime.tm_sec = dtTime.tm_sec;

    long long sec_epoch = musl_tm_to_secs(&dateTime);
    *expiryDateTime = UA_DATETIME_UNIX_EPOCH;
    *expiryDateTime += sec_epoch * UA_DATETIME_SEC;
    return UA_STATUSCODE_GOOD;
}

UA_StatusCode
UA_CertificateUtils_getSubjectName(UA_ByteString *certificate,
                                   UA_String *subjectName) {
    if(!certificate || (certificate->length > 0 && !certificate->data) ||
       !subjectName)
        return UA_STATUSCODE_BADINVALIDARGUMENT;
    const X509_NAME *sn = NULL;
    X509 *x509 = UA_OpenSSL_LoadCertificate(certificate, EVP_PKEY_NONE);
    X509_CRL *x509_crl = NULL;

    if(x509) {
        sn = X509_get_subject_name(x509);
    } else {
        x509_crl = UA_OpenSSL_LoadCrl(certificate);
        if(!x509_crl)
            return UA_STATUSCODE_BADSECURITYCHECKSFAILED;
        sn = X509_CRL_get_issuer(x509_crl);
    }

    char buf[1024];
    char *name = X509_NAME_oneline(sn, buf, sizeof(buf));
    UA_StatusCode retval = UA_STATUSCODE_BADINTERNALERROR;
    UA_String result = UA_STRING_NULL;
    if(name) {
        UA_String tmp = UA_STRING(name);
        retval = UA_String_copy(&tmp, &result);
    }

    if(x509)
        X509_free(x509);
    if(x509_crl)
        X509_CRL_free(x509_crl);
    if(retval == UA_STATUSCODE_GOOD)
        *subjectName = result;
    return retval;
}

/* The string types of names, as in the mbedTLS plugin. PrintableString and
 * IA5String are ASCII. OpenSSL would read other bytes as Latin-1. */
static UA_Boolean
x509NameStringType(const ASN1_STRING *value) {
    switch(ASN1_STRING_type(value)) {
    case V_ASN1_PRINTABLESTRING:
    case V_ASN1_IA5STRING: {
        const unsigned char *data = ASN1_STRING_get0_data(value);
        int length = ASN1_STRING_length(value);
        for(int i = 0; i < length; i++) {
            if(data[i] >= 0x80)
                return false;
        }
        return true;
    }
    case V_ASN1_UTF8STRING:
    case V_ASN1_T61STRING:       /* Read as Latin-1 */
    case V_ASN1_BMPSTRING:       /* UCS-2, without surrogate pairs */
    case V_ASN1_UNIVERSALSTRING: /* UCS-4 */
        return true;
    default:
        return false;
    }
}

/* Valid UTF-8 without the surrogates U+D800 to U+DFFF */
static UA_Boolean
x509NameValueUtf8(const UA_Byte *utf8, size_t length) {
    unsigned codepoint = 0;
    for(size_t i = 0; i < length;) {
        unsigned codepointLength =
            utf8_to_codepoint(&utf8[i], length - i, &codepoint);
        if(codepointLength == 0 ||
           (codepoint >= 0xd800 && codepoint <= 0xdfff))
            return false;
        i += codepointLength;
    }
    return true;
}

/* The OID in dotted form */
static UA_StatusCode
x509NameOid(const ASN1_OBJECT *oid, UA_QualifiedName *key) {
    int length = OBJ_obj2txt(NULL, 0, oid, 1);
    if(length <= 0)
        return UA_STATUSCODE_BADCERTIFICATEINVALID;
    key->name.data = (UA_Byte*)UA_malloc((size_t)length + 1);
    if(!key->name.data)
        return UA_STATUSCODE_BADOUTOFMEMORY;
    OBJ_obj2txt((char*)key->name.data, length + 1, oid, 1);
    key->name.length = (size_t)length;
    return UA_STATUSCODE_GOOD;
}

/* The value in UTF-8. Remains empty if it cannot be decoded. */
static UA_StatusCode
x509NameValue(const ASN1_STRING *data, UA_Variant *value) {
    if(!x509NameStringType(data))
        return UA_STATUSCODE_GOOD;
    unsigned char *utf8 = NULL;
    int length = ASN1_STRING_to_UTF8(&utf8, data);
    if(length < 0)
        return UA_STATUSCODE_GOOD;
    UA_StatusCode res = UA_STATUSCODE_GOOD;
    if(x509NameValueUtf8(utf8, (size_t)length)) {
        UA_String string = {(size_t)length, utf8};
        res = UA_Variant_setScalarCopy(value, &string, &UA_TYPES[UA_TYPES_STRING]);
    }
    OPENSSL_free(utf8);
    return res;
}

UA_StatusCode
UA_CertificateUtils_getNameAttributes(const UA_ByteString *certificate,
                                      UA_Boolean issuer,
                                      size_t *attributesSize,
                                      UA_KeyValuePair **attributes) {
    if(attributesSize)
        *attributesSize = 0;
    if(attributes)
        *attributes = NULL;
    if(!certificate || certificate->length == 0 || !certificate->data ||
       !attributesSize || !attributes)
        return UA_STATUSCODE_BADINVALIDARGUMENT;
    X509 *x509 = UA_OpenSSL_LoadCertificate(certificate, EVP_PKEY_NONE);
    if(!x509)
        return UA_STATUSCODE_BADCERTIFICATEINVALID;

    const X509_NAME *name =
        issuer ? X509_get_issuer_name(x509) : X509_get_subject_name(x509);
    int count = X509_NAME_entry_count(name);
    if(count <= 0) {
        X509_free(x509);
        return UA_STATUSCODE_GOOD;
    }
    UA_KeyValuePair *result = (UA_KeyValuePair*)
        UA_Array_new((size_t)count, &UA_TYPES[UA_TYPES_KEYVALUEPAIR]);
    if(!result) {
        X509_free(x509);
        return UA_STATUSCODE_BADOUTOFMEMORY;
    }
    UA_StatusCode res = UA_STATUSCODE_GOOD;
    for(int i = 0; res == UA_STATUSCODE_GOOD && i < count; i++) {
        const X509_NAME_ENTRY *entry = X509_NAME_get_entry(name, i);
        res = x509NameOid(X509_NAME_ENTRY_get_object(entry), &result[i].key);
        if(res == UA_STATUSCODE_GOOD)
            res = x509NameValue(X509_NAME_ENTRY_get_data(entry), &result[i].value);
    }
    X509_free(x509);

    if(res != UA_STATUSCODE_GOOD) {
        UA_Array_delete(result, (size_t)count, &UA_TYPES[UA_TYPES_KEYVALUEPAIR]);
        return res;
    }
    *attributesSize = (size_t)count;
    *attributes = result;
    return UA_STATUSCODE_GOOD;
}

UA_StatusCode
UA_CertificateUtils_getThumbprint(UA_ByteString *certificate,
                                  UA_String *thumbprint) {
    if(certificate == NULL || thumbprint->length != (SHA1_DIGEST_LENGTH * 2))
        return UA_STATUSCODE_BADINTERNALERROR;

    unsigned char digest[SHA1_DIGEST_LENGTH];
    unsigned int digestLen;

    X509 *cert = UA_OpenSSL_LoadCertificate(certificate, EVP_PKEY_NONE);
    if(cert) {
        if(X509_digest(cert, EVP_sha1(), digest, &digestLen) != 1) {
            X509_free(cert);
            return UA_STATUSCODE_BADINTERNALERROR;
        }
        X509_free(cert);
    } else {
        X509_CRL *crl = UA_OpenSSL_LoadCrl(certificate);
        if(!crl)
            return UA_STATUSCODE_BADSECURITYCHECKSFAILED;
        if(X509_CRL_digest(crl, EVP_sha1(), digest, &digestLen) != 1) {
            X509_CRL_free(crl);
            return UA_STATUSCODE_BADINTERNALERROR;
        }
        X509_CRL_free(crl);
    }

    UA_String thumb = UA_STRING_NULL;
    thumb.length = (SHA1_DIGEST_LENGTH * 2) + 1;
    thumb.data = (UA_Byte*)malloc(sizeof(UA_Byte) * thumb.length);

    /* Create a string containing a hex representation */
    char *p = (char*)thumb.data;
    for(size_t i = 0; i < digestLen; i++) {
        p += sprintf(p, "%.2X", digest[i]);
    }

    memcpy(thumbprint->data, thumb.data, thumbprint->length);
    free(thumb.data);

    return UA_STATUSCODE_GOOD;
}

UA_StatusCode
UA_CertificateUtils_getKeySize(UA_ByteString *certificate,
                               size_t *keySize){
    if(certificate == NULL)
        return UA_STATUSCODE_BADINTERNALERROR;

    X509 *cert = UA_OpenSSL_LoadCertificate(certificate, EVP_PKEY_NONE);
    if(!cert)
        return UA_STATUSCODE_BADSECURITYCHECKSFAILED;

    EVP_PKEY *pkey = X509_get_pubkey(cert);
    if(!pkey) {
        X509_free(cert);
        return UA_STATUSCODE_BADINTERNALERROR;
    }

    if(EVP_PKEY_base_id(pkey) == EVP_PKEY_RSA) {
#if (OPENSSL_VERSION_NUMBER >= 0x30000000L)
        *keySize = EVP_PKEY_get_size(pkey) * 8;
#else
        *keySize =  RSA_size(get_pkey_rsa(pkey)) * 8;
#endif
    } else if(EVP_PKEY_base_id(pkey) == EVP_PKEY_EC) {
#if (OPENSSL_VERSION_NUMBER >= 0x30000000L)
        *keySize = EVP_PKEY_get_size(pkey) * 8;
#else
        *keySize =  ECDSA_size(EVP_PKEY_get0_EC_KEY(pkey)) * 8;
#endif
    } else {
        EVP_PKEY_free(pkey);
        X509_free(cert);
        return UA_STATUSCODE_BADINTERNALERROR; /* Unsupported key type */
    }

    EVP_PKEY_free(pkey);
    X509_free(cert);

    return UA_STATUSCODE_GOOD;
}

UA_StatusCode
UA_CertificateUtils_getExtendedKeyUsage(const UA_ByteString *certificate,
                                        UA_CertificateEku *extendedKeyUsage) {
    if(!certificate || !extendedKeyUsage)
        return UA_STATUSCODE_BADINVALIDARGUMENT;

    *extendedKeyUsage = UA_CERTIFICATEEKU_NONE;
    X509 *cert = UA_OpenSSL_LoadCertificate(certificate, EVP_PKEY_NONE);
    if(!cert)
        return UA_STATUSCODE_BADSECURITYCHECKSFAILED;

    int critical = -1;
    EXTENDED_KEY_USAGE *eku = (EXTENDED_KEY_USAGE*)
        X509_get_ext_d2i(cert, NID_ext_key_usage, &critical, NULL);
    if(!eku) {
        X509_free(cert);
        /* -1 means that the extension is absent. Other values indicate an
         * invalid or duplicate extension. */
        return (critical == -1) ? UA_STATUSCODE_GOOD :
            UA_STATUSCODE_BADCERTIFICATEINVALID;
    }

    for(int i = 0; i < sk_ASN1_OBJECT_num(eku); i++) {
        ASN1_OBJECT *purpose = sk_ASN1_OBJECT_value(eku, i);
        switch(OBJ_obj2nid(purpose)) {
        case NID_server_auth:
            *extendedKeyUsage = (UA_CertificateEku)
                (*extendedKeyUsage | UA_CERTIFICATEEKU_SERVERAUTH);
            break;
        case NID_client_auth:
            *extendedKeyUsage = (UA_CertificateEku)
                (*extendedKeyUsage | UA_CERTIFICATEEKU_CLIENTAUTH);
            break;
        case NID_anyExtendedKeyUsage:
            *extendedKeyUsage = (UA_CertificateEku)
                (*extendedKeyUsage | UA_CERTIFICATEEKU_ANY);
            break;
        default:
            *extendedKeyUsage = (UA_CertificateEku)
                (*extendedKeyUsage | UA_CERTIFICATEEKU_OTHER);
            break;
        }
    }

    EXTENDED_KEY_USAGE_free(eku);
    X509_free(cert);
    return UA_STATUSCODE_GOOD;
}

UA_StatusCode
UA_CertificateUtils_comparePublicKeys(const UA_ByteString *certificate1,
                                      const UA_ByteString *certificate2) {
    if(certificate1 == NULL || certificate2 == NULL)
        return UA_STATUSCODE_BADINTERNALERROR;

    BIO *dataBio1 = BIO_new_mem_buf(certificate1->data, certificate1->length);
    if(!dataBio1)
        return UA_STATUSCODE_BADINTERNALERROR;

    BIO *dataBio2 = BIO_new_mem_buf(certificate2->data, certificate2->length);
    if(!dataBio2) {
        BIO_free(dataBio1);
        return UA_STATUSCODE_BADINTERNALERROR;
    }

    X509 *cert1 = NULL;
    X509 *cert2 = NULL;
    X509_REQ *csr1 = NULL;
    X509_REQ *csr2 = NULL;
    /* Probing the encoding and object type can report errors even on a
     * successful match. Keep them out of the caller's error queue. */
    ERR_set_mark();
    /* Try to read the certificate as PEM first */
    cert1 = PEM_read_bio_X509(dataBio1, NULL, 0, NULL);
    if(!cert1) {
        /* If PEM read fails, reset BIO and try reading as DER */
        (void)BIO_reset(dataBio1);
        cert1 = d2i_X509_bio(dataBio1, NULL);
    }
    /* Try to read as a csr */
    if(!cert1) {
        (void)BIO_reset(dataBio1);
        csr1 = PEM_read_bio_X509_REQ(dataBio1, NULL, 0, NULL);
        if(!csr1) {
            (void)BIO_reset(dataBio1);
            csr1 = d2i_X509_REQ_bio(dataBio1, NULL);
        }
    }
    ERR_pop_to_mark();
    if(!cert1 && !csr1) {
        BIO_free(dataBio1);
        BIO_free(dataBio2);
        return UA_STATUSCODE_BADINTERNALERROR;
    }

    ERR_set_mark();
    cert2 = PEM_read_bio_X509(dataBio2, NULL, 0, NULL);
    if(!cert2) {
        /* If PEM read fails, reset BIO and try reading as DER */
        (void)BIO_reset(dataBio2);
        cert2 = d2i_X509_bio(dataBio2, NULL);
    }
    /* Try to load as a csr */
    if(!cert2) {
        (void)BIO_reset(dataBio2);
        csr2 = PEM_read_bio_X509_REQ(dataBio2, NULL, 0, NULL);
        if(!csr2) {
            (void)BIO_reset(dataBio2);
            csr2 = d2i_X509_REQ_bio(dataBio2, NULL);
        }
    }
    ERR_pop_to_mark();
    if(!cert2 && !csr2) {
        X509_free(cert1);
        X509_REQ_free(csr1);
        BIO_free(dataBio1);
        BIO_free(dataBio2);
        return UA_STATUSCODE_BADINTERNALERROR;
    }

    BIO_free(dataBio1);
    BIO_free(dataBio2);

    EVP_PKEY *pkey1 = cert1 ? X509_get_pubkey(cert1) : X509_REQ_get_pubkey(csr1);
    EVP_PKEY *pkey2 = cert2 ? X509_get_pubkey(cert2) : X509_REQ_get_pubkey(csr2);

    X509_free(cert1);
    X509_free(cert2);
    X509_REQ_free(csr1);
    X509_REQ_free(csr2);

    if(!pkey1 || !pkey2) {
        EVP_PKEY_free(pkey1);
        EVP_PKEY_free(pkey2);
        return UA_STATUSCODE_BADINTERNALERROR;
    }

    UA_StatusCode retval = UA_STATUSCODE_GOOD;
#if (OPENSSL_VERSION_NUMBER >= 0x30000000L)
    int isEqual = EVP_PKEY_eq(pkey1, pkey2);
    if(isEqual == 0)
        retval = UA_STATUSCODE_BADNOMATCH;
    if(isEqual < 0)
        retval = UA_STATUSCODE_BADINTERNALERROR;
#else
    int isEqual = EVP_PKEY_cmp(pkey1, pkey2);
    if(isEqual == 0)
        retval = UA_STATUSCODE_BADNOMATCH;
    if(isEqual < 0)
        retval = UA_STATUSCODE_BADINTERNALERROR;
#endif

    EVP_PKEY_free(pkey1);
    EVP_PKEY_free(pkey2);

    return retval;
}

UA_StatusCode
UA_CertificateUtils_checkKeyPair(const UA_ByteString *certificate,
                                 const UA_ByteString *privateKey) {
    if(certificate == NULL || privateKey == NULL)
        return UA_STATUSCODE_BADINTERNALERROR;

    X509 *cert = UA_OpenSSL_LoadCertificate(certificate, EVP_PKEY_NONE);
    if(!cert)
        return UA_STATUSCODE_BADSECURITYCHECKSFAILED;

    EVP_PKEY *pkey = UA_OpenSSL_LoadPrivateKey(privateKey);
    if(!pkey) {
        X509_free(cert);
        return UA_STATUSCODE_BADSECURITYCHECKSFAILED;
    }

    /* Verify if the private key matches the public key in the certificate */
    if(X509_check_private_key(cert, pkey) != 1) {
        X509_free(cert);
        EVP_PKEY_free(pkey);
        return UA_STATUSCODE_BADSECURITYCHECKSFAILED;
    }

    X509_free(cert);
    EVP_PKEY_free(pkey);

    return UA_STATUSCODE_GOOD;
}

/* Checks the public and the private components and that they form a key pair.
 * For RSA, this includes n = p*q, the exponents and the CRT values. OpenSSL
 * signs with the CRT values and recomputes a wrong result with d. So a
 * signature test does not find a changed component. */
#if defined(LIBRESSL_VERSION_NUMBER)
/* LibreSSL has no EVP_PKEY_check. RSA_check_key checks the same RSA components.
 * EC_KEY_check_key checks that the public point is d*G. LibreSSL decodes an
 * Ed25519 or X25519 key from the private value only and calculates the public
 * key from it. */
static UA_Boolean
openSSLCheckPrivateKey(EVP_PKEY *pkey) {
    switch(EVP_PKEY_base_id(pkey)) {
    case EVP_PKEY_RSA:
    case EVP_PKEY_RSA_PSS: {
        const RSA *rsa = EVP_PKEY_get0_RSA(pkey);
        return rsa && RSA_check_key(rsa) == 1;
    }
    case EVP_PKEY_EC: {
        const EC_KEY *ecKey = EVP_PKEY_get0_EC_KEY(pkey);
        return ecKey && EC_KEY_check_key(ecKey) == 1;
    }
    case EVP_PKEY_ED25519:
    case EVP_PKEY_X25519:
        return true;
    default:
        return false;
    }
}
#else
static UA_Boolean
openSSLCheckPrivateKey(EVP_PKEY *pkey) {
    EVP_PKEY_CTX *ctx = EVP_PKEY_CTX_new(pkey, NULL);
    UA_Boolean valid = (ctx && EVP_PKEY_check(ctx) == 1);
    EVP_PKEY_CTX_free(ctx);
    return valid;
}
#endif

UA_StatusCode
UA_CertificateUtils_checkPrivateKey(const UA_ByteString *privateKey) {
    if(privateKey == NULL)
        return UA_STATUSCODE_BADINTERNALERROR;

    EVP_PKEY *pkey = UA_OpenSSL_LoadPrivateKey(privateKey);
    if(!pkey)
        return UA_STATUSCODE_BADSECURITYCHECKSFAILED;

    UA_StatusCode retval = openSSLCheckPrivateKey(pkey) ?
        UA_STATUSCODE_GOOD : UA_STATUSCODE_BADSECURITYCHECKSFAILED;
    EVP_PKEY_free(pkey);
    return retval;
}

/* The public key required by an ApplicationCertificateType (Part 12, 7.8.4) */
static UA_Boolean
certificateTypeKey(const UA_NodeId *certificateTypeId,
                   int *keyType, int *curveNid) {
    if(certificateTypeId->namespaceIndex != 0 ||
       certificateTypeId->identifierType != UA_NODEIDTYPE_NUMERIC)
        return false;
    *curveNid = NID_undef;
    switch(certificateTypeId->identifier.numeric) {
    case UA_NS0ID_RSAMINAPPLICATIONCERTIFICATETYPE:
    case UA_NS0ID_RSASHA256APPLICATIONCERTIFICATETYPE:
        *keyType = EVP_PKEY_RSA;
        return true;
    case UA_NS0ID_ECCNISTP256APPLICATIONCERTIFICATETYPE:
        *keyType = EVP_PKEY_EC;
        *curveNid = NID_X9_62_prime256v1;
        return true;
    case UA_NS0ID_ECCNISTP384APPLICATIONCERTIFICATETYPE:
        *keyType = EVP_PKEY_EC;
        *curveNid = NID_secp384r1;
        return true;
    case UA_NS0ID_ECCBRAINPOOLP256R1APPLICATIONCERTIFICATETYPE:
        *keyType = EVP_PKEY_EC;
        *curveNid = NID_brainpoolP256r1;
        return true;
    case UA_NS0ID_ECCBRAINPOOLP384R1APPLICATIONCERTIFICATETYPE:
        *keyType = EVP_PKEY_EC;
        *curveNid = NID_brainpoolP384r1;
        return true;
#ifdef EVP_PKEY_ED25519
    case UA_NS0ID_ECCCURVE25519APPLICATIONCERTIFICATETYPE:
        *keyType = EVP_PKEY_ED25519;
        return true;
#endif
#ifdef EVP_PKEY_ED448
    case UA_NS0ID_ECCCURVE448APPLICATIONCERTIFICATETYPE:
        *keyType = EVP_PKEY_ED448;
        return true;
#endif
    default:
        return false;
    }
}

UA_StatusCode
UA_CertificateUtils_checkCertificateType(const UA_ByteString *certificate,
                                         const UA_NodeId *certificateTypeId) {
    if(!certificate || !certificateTypeId)
        return UA_STATUSCODE_BADINVALIDARGUMENT;

    int keyType = EVP_PKEY_NONE;
    int curveNid = NID_undef;
    if(!certificateTypeKey(certificateTypeId, &keyType, &curveNid))
        return UA_STATUSCODE_BADNOTSUPPORTED;

    X509 *cert = UA_OpenSSL_LoadCertificate(certificate, EVP_PKEY_NONE);
    if(!cert)
        return UA_STATUSCODE_BADCERTIFICATEINVALID;
    EVP_PKEY *pkey = X509_get_pubkey(cert);
    UA_Boolean matches = UA_OpenSSL_publicKeyMatches(pkey, keyType, curveNid);
    EVP_PKEY_free(pkey);
    X509_free(cert);
    return matches ? UA_STATUSCODE_GOOD : UA_STATUSCODE_BADCERTIFICATEINVALID;
}

UA_StatusCode
UA_CertificateUtils_checkCA(const UA_ByteString *certificate) {
    if(certificate == NULL)
        return UA_STATUSCODE_BADINTERNALERROR;

    X509 *certificateX509 = UA_OpenSSL_LoadCertificate(certificate, EVP_PKEY_NONE);
    if(!certificateX509)
        return UA_STATUSCODE_BADSECURITYCHECKSFAILED;

    UA_StatusCode retval = openSSLCheckCA(certificateX509) ?
        UA_STATUSCODE_GOOD : UA_STATUSCODE_BADNOMATCH;
    X509_free(certificateX509);
    return retval;
}

/* Return `true` if the certificate is self-signed and valid. `X509_self_signed`
 * exists since OpenSSL 3.0,but LibreSSL and older OpenSSL versions only have
 * `X509_check_issued` which cannot be used here. */
static UA_Boolean
openSSLIsSelfSigned(X509 *cert) {
#if OPENSSL_VERSION_NUMBER >= 0x30000000L && !defined(LIBRESSL_VERSION_NUMBER)
    return X509_self_signed(cert, 1) == 1;
#else
    if(X509_NAME_cmp(X509_get_subject_name(cert), X509_get_issuer_name(cert)) != 0)
        return false;
    EVP_PKEY *key = X509_get0_pubkey(cert);
    return key && X509_verify(cert, key) == 1;
#endif
}

UA_StatusCode
UA_CertificateUtils_checkApplicationKeyUsage(const UA_ByteString *certificate) {
    if(!certificate || (certificate->length > 0 && !certificate->data))
        return UA_STATUSCODE_BADINVALIDARGUMENT;
    if(certificate->length == 0)
        return UA_STATUSCODE_BADCERTIFICATEINVALID;

    X509 *cert = UA_OpenSSL_LoadCertificate(certificate, EVP_PKEY_NONE);
    if(!cert)
        return UA_STATUSCODE_BADCERTIFICATEINVALID;

    UA_StatusCode retval = UA_STATUSCODE_BADCERTIFICATEINVALID;
    uint32_t flags = X509_get_extension_flags(cert);
    EVP_PKEY *key = X509_get0_pubkey(cert);
    if((flags & EXFLAG_INVALID) || !key)
        goto cleanup;

    /* The extension is required. Its critical flag is not evaluated. */
    retval = UA_STATUSCODE_BADCERTIFICATEUSENOTALLOWED;
    if(!(flags & EXFLAG_KUSAGE))
        goto cleanup;

    /* RSA keys also encrypt. Self-signed certificates sign themselves. */
    uint32_t required = KU_DIGITAL_SIGNATURE;
    if(EVP_PKEY_base_id(key) == EVP_PKEY_RSA)
        required |= KU_NON_REPUDIATION | KU_KEY_ENCIPHERMENT | KU_DATA_ENCIPHERMENT;
    if(openSSLIsSelfSigned(cert))
        required |= KU_KEY_CERT_SIGN;
    if((X509_get_key_usage(cert) & required) == required)
        retval = UA_STATUSCODE_GOOD;

cleanup:
    X509_free(cert);
    return retval;
}

/* Checks for a certificate of a TrustList that are not part of the validation
 * of a SecureChannel. Application and CA certificates are X.509 v3 (Part 6,
 * 6.2.2). The KeyUsage is checked with
 * UA_CertificateUtils_checkApplicationKeyUsage. */
static UA_StatusCode
openSSLCheckTrustListCertificate(const UA_ByteString *certificate) {
    X509 *cert = UA_OpenSSL_LoadCertificate(certificate, EVP_PKEY_NONE);
    if(!cert)
        return UA_STATUSCODE_BADCERTIFICATEINVALID;

    /* The version is zero-based */
    UA_StatusCode retval = (X509_get_version(cert) == 2) ?
        UA_STATUSCODE_GOOD : UA_STATUSCODE_BADCERTIFICATEINVALID;
    X509_free(cert);
    return retval;
}

UA_StatusCode
UA_CertificateUtils_verifyTrustListCertificate(const UA_TrustListDataType *trustList,
                                               const UA_ByteString *certificate,
                                               const UA_Logger *logger) {
    if(trustList == NULL || certificate == NULL)
        return UA_STATUSCODE_BADINVALIDARGUMENT;

    UA_StatusCode retval = openSSLCheckTrustListCertificate(certificate);
    if(retval != UA_STATUSCODE_GOOD)
        return retval;

    /* Load the TrustList into a temporary Memorystore */
    UA_NodeId certificateGroupId = UA_NODEID_NULL;
    UA_CertificateGroup certGroup;
    memset(&certGroup, 0, sizeof(UA_CertificateGroup));
    retval = UA_CertificateGroup_Memorystore(&certGroup, &certificateGroupId,
                                             trustList, logger, NULL);
    if(retval != UA_STATUSCODE_GOOD)
        return retval;

    /* The Memorystore ignores certificates and CRLs that cannot be loaded */
    retval = reloadCertificates(&certGroup);
    if(retval == UA_STATUSCODE_BADINTERNALERROR)
        retval = UA_STATUSCODE_BADCERTIFICATEINVALID;
    if(retval == UA_STATUSCODE_GOOD)
        retval = verifyCertificate(&certGroup, certificate, true);
    certGroup.clear(&certGroup);
    return retval;
}

static int
privateKeyPasswordCallback(char *buf, int size, int rwflag, void *userdata) {
    (void) rwflag;
    UA_ByteString *pw = (UA_ByteString*)userdata;
    if(pw->length <= (size_t)size)
        memcpy(buf, pw->data, pw->length);
    return (int)pw->length;
}

UA_StatusCode
UA_CertificateUtils_decryptPrivateKey(const UA_ByteString privateKey,
                                      const UA_ByteString password,
                                      UA_ByteString *outDerKey) {
    if(!outDerKey)
        return UA_STATUSCODE_BADINTERNALERROR;

    if(privateKey.length == 0) {
        *outDerKey = UA_BYTESTRING_NULL;
        return UA_STATUSCODE_BADINVALIDARGUMENT;
    }

    EVP_PKEY *pkey = NULL;
    const unsigned char * in = privateKey.data;

    /* Check if input is already in DER format */
    pkey = d2i_AutoPrivateKey(NULL, &in, privateKey.length);
    if(pkey != NULL) {
        EVP_PKEY_free(pkey);
        return UA_ByteString_copy(&privateKey, outDerKey);
    }

    /* Decrypt */
    BIO *bio = BIO_new_mem_buf((void*)privateKey.data, (int)privateKey.length);
    pkey = PEM_read_bio_PrivateKey(bio, NULL,
                                             privateKeyPasswordCallback,
                                             (void*)(uintptr_t)&password);
    BIO_free(bio);
    if(!pkey)
        return UA_STATUSCODE_BADSECURITYCHECKSFAILED;

    /* Write DER encoded, allocates the new memory */
    unsigned char *data = NULL;
    const int numBytes = i2d_PrivateKey(pkey, &data);
    EVP_PKEY_free(pkey);
    if(!data)
        return UA_STATUSCODE_BADOUTOFMEMORY;

    /* Copy to the data to outDerKey
     * Passing the data pointer directly causes a heap corruption on Windows
     * when outDerKey is cleared.
     */
    UA_ByteString temp = UA_BYTESTRING_NULL;
    temp.data = data;
    temp.length = (size_t)numBytes;
    const UA_StatusCode success = UA_ByteString_copy(&temp, outDerKey);
    /* OPENSSL_clear_free() is not supported by the LibreSSL version in the CI */
    OPENSSL_cleanse(data, numBytes);
    OPENSSL_free(data);
    return success;
}

UA_StatusCode
UA_CertificateUtils_getCertCommonName(const UA_ByteString *certificate, UA_String *commonName) {
	UA_StatusCode retval = UA_STATUSCODE_BADNOTFOUND;
    const unsigned char *p = NULL;
	X509 *x509;

	if(!certificate || !certificate->data || !commonName)
		return UA_STATUSCODE_BADINVALIDARGUMENT;
	p = certificate->data;

	x509 = d2i_X509(NULL, &p, (long)certificate->length);
	if(!x509)
		return UA_STATUSCODE_BADINTERNALERROR;

    UA_String result = UA_STRING_NULL;
    int idx = X509_NAME_get_index_by_NID(X509_get_subject_name(x509), NID_commonName, -1);
    if(idx >= 0) {
        const ASN1_STRING *cn =
            X509_NAME_ENTRY_get_data(X509_NAME_get_entry(X509_get_subject_name(x509), idx));
        UA_String tmp = {(size_t)ASN1_STRING_length(cn),
                         (UA_Byte*)(uintptr_t)ASN1_STRING_get0_data(cn)};
        retval = UA_String_copy(&tmp, &result);
    }
	X509_free(x509);

	if(retval == UA_STATUSCODE_GOOD)
		*commonName = result;
	return retval;
}

#endif
