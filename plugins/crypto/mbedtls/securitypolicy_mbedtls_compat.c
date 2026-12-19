/* This work is licensed under a Creative Commons CCZero 1.0 Universal License.
 * See http://creativecommons.org/publicdomain/zero/1.0/ for more information. */

#include "securitypolicy_mbedtls_compat.h"

#if defined(UA_ENABLE_ENCRYPTION_MBEDTLS)

#include <mbedtls/md.h>
#include <mbedtls/platform_util.h>
#include <mbedtls/psa_util.h>
#include <mbedtls/version.h>
#if MBEDTLS_VERSION_NUMBER < 0x04000000
#include <mbedtls/ecp.h>
#include <mbedtls/rsa.h>
#endif
#include <psa/crypto.h>

/* A small, explicit compatibility boundary is preferable to exposing private
 * mbedTLS certificate fields throughout the validation implementation. */
#ifndef MBEDTLS_PRIVATE
#define MBEDTLS_PRIVATE(x) x
#endif

int
UA_mbedTLS_compat_parsePrivateKey(mbedtls_pk_context *target,
                                  const unsigned char *key, size_t keyLength,
                                  const unsigned char *password,
                                  size_t passwordLength) {
#if MBEDTLS_VERSION_NUMBER >= 0x04000000
    return mbedtls_pk_parse_key(target, key, keyLength, password, passwordLength);
#else
    return mbedtls_pk_parse_key(target, key, keyLength, password, passwordLength,
                                mbedtls_psa_get_random,
                                MBEDTLS_PSA_RANDOM_STATE);
#endif
}

/* mbedTLS 3 checks the key as its own public key. For RSA, it checks the key
 * with mbedtls_rsa_check_privkey: n = p*q, the exponents and the CRT values.
 * For ECC, it checks that the public point is d*G.
 *
 * mbedTLS 4 decodes an RSA private key only if mbedtls_rsa_check_privkey
 * accepts it. Its public key is always exported from the private key. PSA
 * keeps only the private value d of an ECC key. The public point of a SEC1 key
 * is decoded as it is and is not compared with d. Thus the public point is
 * exported from a PSA copy of the private key (this is d*G) and compared with
 * the stored public point. mbedtls_pk_check_pair of mbedTLS 4 only compares
 * the stored public keys and does not accept a key pair as the public key. */
int
UA_mbedTLS_compat_checkPrivateKey(const mbedtls_pk_context *key) {
#if MBEDTLS_VERSION_NUMBER >= 0x04000000
    if(UA_mbedTLS_compat_isRsaKeyPair(key))
        return 0; /* Checked when the key was decoded */
    psa_key_attributes_t attributes = PSA_KEY_ATTRIBUTES_INIT;
    psa_set_key_type(&attributes, mbedtls_pk_get_key_type(key));
    psa_set_key_usage_flags(&attributes, PSA_KEY_USAGE_EXPORT);
    mbedtls_svc_key_id_t keyId = MBEDTLS_SVC_KEY_ID_INIT;
    mbedtls_pk_context publicKey;
    mbedtls_pk_init(&publicKey);
    int ret = mbedtls_pk_import_into_psa(key, &attributes, &keyId);
    if(ret == 0)
        ret = mbedtls_pk_copy_public_from_psa(keyId, &publicKey);
    if(ret == 0)
        ret = mbedtls_pk_check_pair(&publicKey, key);
    mbedtls_pk_free(&publicKey);
    psa_destroy_key(keyId);
    psa_reset_key_attributes(&attributes);
    return ret;
#else
    return mbedtls_pk_check_pair(key, key, mbedtls_psa_get_random,
                                 MBEDTLS_PSA_RANDOM_STATE);
#endif
}

UA_Boolean
UA_mbedTLS_compat_isEccKeyPair(const mbedtls_pk_context *key) {
#if MBEDTLS_VERSION_NUMBER >= 0x04000000
    return key && PSA_KEY_TYPE_IS_ECC_KEY_PAIR(mbedtls_pk_get_key_type(key));
#else
    return key && mbedtls_pk_can_do(key, MBEDTLS_PK_ECKEY);
#endif
}

UA_Boolean
UA_mbedTLS_compat_isRsaKeyPair(const mbedtls_pk_context *key) {
#if MBEDTLS_VERSION_NUMBER >= 0x04000000
    return key && mbedtls_pk_get_key_type(key) == PSA_KEY_TYPE_RSA_KEY_PAIR;
#else
    return key && mbedtls_pk_can_do(key, MBEDTLS_PK_RSA);
#endif
}

UA_mbedTLS_KeyAlgorithm
UA_mbedTLS_compat_getKeyAlgorithm(const mbedtls_pk_context *key) {
    if(!key)
        return UA_MBEDTLS_KEYALGORITHM_OTHER;
#if MBEDTLS_VERSION_NUMBER >= 0x04000000
    psa_key_type_t keyType = mbedtls_pk_get_key_type(key);
    if(PSA_KEY_TYPE_IS_RSA(keyType))
        return UA_MBEDTLS_KEYALGORITHM_RSA;
    if(!PSA_KEY_TYPE_IS_ECC(keyType))
        return UA_MBEDTLS_KEYALGORITHM_OTHER;
    psa_ecc_family_t family = PSA_KEY_TYPE_ECC_GET_FAMILY(keyType);
    size_t bits = mbedtls_pk_get_bitlen(key);
    if(family == PSA_ECC_FAMILY_SECP_R1 && bits == 256)
        return UA_MBEDTLS_KEYALGORITHM_ECC_SECP256R1;
    if(family == PSA_ECC_FAMILY_SECP_R1 && bits == 384)
        return UA_MBEDTLS_KEYALGORITHM_ECC_SECP384R1;
    if(family == PSA_ECC_FAMILY_BRAINPOOL_P_R1 && bits == 256)
        return UA_MBEDTLS_KEYALGORITHM_ECC_BP256R1;
    if(family == PSA_ECC_FAMILY_BRAINPOOL_P_R1 && bits == 384)
        return UA_MBEDTLS_KEYALGORITHM_ECC_BP384R1;
    return UA_MBEDTLS_KEYALGORITHM_ECC_OTHER;
#else
    if(mbedtls_pk_can_do(key, MBEDTLS_PK_RSA))
        return UA_MBEDTLS_KEYALGORITHM_RSA;
    if(!mbedtls_pk_can_do(key, MBEDTLS_PK_ECKEY))
        return UA_MBEDTLS_KEYALGORITHM_OTHER;
    const mbedtls_ecp_keypair *pair = mbedtls_pk_ec(*key);
    if(!pair)
        return UA_MBEDTLS_KEYALGORITHM_ECC_OTHER;
    switch(pair->MBEDTLS_PRIVATE(grp).id) {
    case MBEDTLS_ECP_DP_SECP256R1: return UA_MBEDTLS_KEYALGORITHM_ECC_SECP256R1;
    case MBEDTLS_ECP_DP_SECP384R1: return UA_MBEDTLS_KEYALGORITHM_ECC_SECP384R1;
    case MBEDTLS_ECP_DP_BP256R1:   return UA_MBEDTLS_KEYALGORITHM_ECC_BP256R1;
    case MBEDTLS_ECP_DP_BP384R1:   return UA_MBEDTLS_KEYALGORITHM_ECC_BP384R1;
    default:                       return UA_MBEDTLS_KEYALGORITHM_ECC_OTHER;
    }
#endif
}

UA_Boolean
UA_mbedTLS_compat_isRsaKey(const mbedtls_pk_context *key) {
#if MBEDTLS_VERSION_NUMBER >= 0x04000000
    return key && PSA_KEY_TYPE_IS_RSA(mbedtls_pk_get_key_type(key));
#else
    return key && mbedtls_pk_can_do(key, MBEDTLS_PK_RSA);
#endif
}

/* Certificates and CRLs carry the signature options only before mbedTLS 4.
 * mbedTLS 4 replaces mbedtls_pk_type_t with mbedtls_pk_sigalg_t for the
 * signature algorithm. */
#if MBEDTLS_VERSION_NUMBER >= 0x04000000
typedef mbedtls_pk_sigalg_t UA_mbedTLS_SigPk;
#define UA_MBEDTLS_SIG_OPTS(x509) NULL
#else
typedef mbedtls_pk_type_t UA_mbedTLS_SigPk;
#define UA_MBEDTLS_SIG_OPTS(x509) ((x509)->MBEDTLS_PRIVATE(sig_opts))
#endif

/* Verify the signature over the TBS part of a certificate or CRL */
static UA_Boolean
verifyTbsSignature(const mbedtls_x509_buf *tbs, const mbedtls_x509_buf *signature,
                   mbedtls_md_type_t md, UA_mbedTLS_SigPk sigPk,
                   const void *sigOpts, mbedtls_pk_context *issuerKey) {
    size_t hashLength;
    unsigned char hash[MBEDTLS_MD_MAX_SIZE];
#if !defined(MBEDTLS_USE_PSA_CRYPTO)
    const mbedtls_md_info_t *mdInfo = mbedtls_md_info_from_type(md);
    if(!mdInfo)
        return false;
    hashLength = mbedtls_md_get_size(mdInfo);
    if(mbedtls_md(mdInfo, tbs->p, tbs->len, hash) != 0)
        return false;
#else
    if(psa_hash_compute(mbedtls_md_psa_alg_from_type(md), tbs->p, tbs->len,
                        hash, sizeof(hash), &hashLength) != PSA_SUCCESS)
        return false;
#endif

#if MBEDTLS_VERSION_NUMBER >= 0x04000000
    (void)sigOpts;
    return mbedtls_pk_verify_ext(sigPk, issuerKey, md, hash, hashLength,
                                 signature->p, signature->len) == 0;
#else
    return mbedtls_pk_verify_ext(sigPk, sigOpts, issuerKey, md, hash, hashLength,
                                 signature->p, signature->len) == 0;
#endif
}

UA_Boolean
UA_mbedTLS_compat_verifyCertificateSignature(const mbedtls_x509_crt *certificate,
                                              mbedtls_x509_crt *issuer) {
    return verifyTbsSignature(&certificate->tbs, &certificate->MBEDTLS_PRIVATE(sig),
                              certificate->MBEDTLS_PRIVATE(sig_md),
                              certificate->MBEDTLS_PRIVATE(sig_pk),
                              UA_MBEDTLS_SIG_OPTS(certificate), &issuer->pk);
}

UA_Boolean
UA_mbedTLS_compat_verifyCrlSignature(const mbedtls_x509_crl *crl,
                                      mbedtls_x509_crt *issuer) {
    return verifyTbsSignature(&crl->tbs, &crl->MBEDTLS_PRIVATE(sig),
                              crl->MBEDTLS_PRIVATE(sig_md),
                              crl->MBEDTLS_PRIVATE(sig_pk),
                              UA_MBEDTLS_SIG_OPTS(crl), &issuer->pk);
}

int
UA_mbedTLS_compat_writeCertificateDer(mbedtls_x509write_cert *certificate,
                                      unsigned char *buffer,
                                      size_t bufferSize) {
#if MBEDTLS_VERSION_NUMBER >= 0x04000000
    return mbedtls_x509write_crt_der(certificate, buffer, bufferSize);
#else
    return mbedtls_x509write_crt_der(certificate, buffer, bufferSize,
                                     mbedtls_psa_get_random,
                                     MBEDTLS_PSA_RANDOM_STATE);
#endif
}

int
UA_mbedTLS_compat_writeCertificatePem(mbedtls_x509write_cert *certificate,
                                      unsigned char *buffer,
                                      size_t bufferSize) {
#if MBEDTLS_VERSION_NUMBER >= 0x04000000
    return mbedtls_x509write_crt_pem(certificate, buffer, bufferSize);
#else
    return mbedtls_x509write_crt_pem(certificate, buffer, bufferSize,
                                     mbedtls_psa_get_random,
                                     MBEDTLS_PSA_RANDOM_STATE);
#endif
}

UA_StatusCode
UA_mbedTLS_compat_generateCsrKey(const mbedtls_pk_context *templateKey,
                                 mbedtls_pk_context *generatedKey) {
    if(!templateKey || !generatedKey)
        return UA_STATUSCODE_BADINVALIDARGUMENT;
#if MBEDTLS_VERSION_NUMBER >= 0x04000000
    psa_key_type_t keyType = mbedtls_pk_get_key_type(templateKey);
    psa_key_attributes_t attributes = PSA_KEY_ATTRIBUTES_INIT;
    psa_set_key_type(&attributes, keyType);
    psa_set_key_bits(&attributes, mbedtls_pk_get_bitlen(templateKey));
    psa_set_key_usage_flags(&attributes,
                            PSA_KEY_USAGE_EXPORT | PSA_KEY_USAGE_SIGN_HASH);
    if(keyType == PSA_KEY_TYPE_RSA_KEY_PAIR)
        psa_set_key_algorithm(&attributes,
            PSA_ALG_RSA_PKCS1V15_SIGN(PSA_ALG_SHA_256));
    else if(PSA_KEY_TYPE_IS_ECC_KEY_PAIR(keyType))
        /* The CSR of a 384-bit curve is signed with SHA-384 */
        psa_set_key_algorithm(&attributes, PSA_ALG_ECDSA(PSA_ALG_ANY_HASH));
    else {
        psa_reset_key_attributes(&attributes);
        return UA_STATUSCODE_BADNOTSUPPORTED;
    }

    mbedtls_svc_key_id_t generated = MBEDTLS_SVC_KEY_ID_INIT;
    psa_status_t status = psa_generate_key(&attributes, &generated);
    psa_reset_key_attributes(&attributes);
    if(status != PSA_SUCCESS)
        return UA_STATUSCODE_BADSECURITYCHECKSFAILED;
    int err = mbedtls_pk_copy_from_psa(generated, generatedKey);
    (void)psa_destroy_key(generated);
    return err == 0 ? UA_STATUSCODE_GOOD : UA_STATUSCODE_BADINTERNALERROR;
#else
    if(mbedtls_pk_can_do(templateKey, MBEDTLS_PK_ECKEY)) {
        int err = mbedtls_pk_setup(
            generatedKey, mbedtls_pk_info_from_type(MBEDTLS_PK_ECKEY));
        if(err != 0)
            return UA_STATUSCODE_BADINTERNALERROR;
        const mbedtls_ecp_keypair *templatePair = mbedtls_pk_ec(*templateKey);
        mbedtls_ecp_keypair *generatedPair = mbedtls_pk_ec(*generatedKey);
        err = mbedtls_ecp_gen_key(templatePair->MBEDTLS_PRIVATE(grp).id,
                                  generatedPair, mbedtls_psa_get_random,
                                  MBEDTLS_PSA_RANDOM_STATE);
        return err == 0 ? UA_STATUSCODE_GOOD :
            UA_STATUSCODE_BADSECURITYCHECKSFAILED;
    }
    if(!mbedtls_pk_can_do(templateKey, MBEDTLS_PK_RSA))
        return UA_STATUSCODE_BADNOTSUPPORTED;
    int err = mbedtls_pk_setup(
        generatedKey, mbedtls_pk_info_from_type(MBEDTLS_PK_RSA));
    if(err != 0)
        return UA_STATUSCODE_BADINTERNALERROR;
    err = mbedtls_rsa_gen_key(mbedtls_pk_rsa(*generatedKey),
                              mbedtls_psa_get_random,
                              MBEDTLS_PSA_RANDOM_STATE,
                              (unsigned int)mbedtls_pk_get_bitlen(templateKey),
                              65537);
    return err == 0 ? UA_STATUSCODE_GOOD :
        UA_STATUSCODE_BADSECURITYCHECKSFAILED;
#endif
}

UA_StatusCode
UA_mbedTLS_compat_configureCsrSigningKey(mbedtls_pk_context *key) {
    if(!key)
        return UA_STATUSCODE_BADINVALIDARGUMENT;
#if MBEDTLS_VERSION_NUMBER < 0x04000000
    if(mbedtls_pk_can_do(key, MBEDTLS_PK_RSA)) {
        mbedtls_rsa_set_padding(mbedtls_pk_rsa(*key),
                                MBEDTLS_RSA_PKCS_V15, MBEDTLS_MD_NONE);
    }
#endif
    return UA_STATUSCODE_GOOD;
}

int
UA_mbedTLS_compat_writeCsrDer(mbedtls_x509write_csr *request,
                              unsigned char *buffer, size_t bufferSize) {
#if MBEDTLS_VERSION_NUMBER >= 0x04000000
    return mbedtls_x509write_csr_der(request, buffer, bufferSize);
#else
    return mbedtls_x509write_csr_der(request, buffer, bufferSize,
                                     mbedtls_psa_get_random,
                                     MBEDTLS_PSA_RANDOM_STATE);
#endif
}

#if defined(UA_MBEDTLS_AES_CONTEXT)
void
UA_mbedTLS_compat_aesInit(mbedtls_aes_context *ctx) {
    mbedtls_aes_init(ctx);
}

void
UA_mbedTLS_compat_aesFree(mbedtls_aes_context *ctx) {
    mbedtls_aes_free(ctx);
}

int
UA_mbedTLS_compat_aesSetKey(mbedtls_aes_context *ctx, UA_Boolean encrypt,
                            const UA_ByteString *key) {
    const unsigned int bits = (unsigned int)key->length * 8;
    return encrypt ? mbedtls_aes_setkey_enc(ctx, key->data, bits) :
                     mbedtls_aes_setkey_dec(ctx, key->data, bits);
}

int
UA_mbedTLS_compat_aesCbc(mbedtls_aes_context *ctx, UA_Boolean encrypt,
                         const UA_Byte iv[16], UA_ByteString *data) {
    unsigned char ivCopy[16]; /* mbedtls_aes_crypt_cbc advances the IV */
    memcpy(ivCopy, iv, sizeof(ivCopy));
    return mbedtls_aes_crypt_cbc(ctx,
                                 encrypt ? MBEDTLS_AES_ENCRYPT : MBEDTLS_AES_DECRYPT,
                                 data->length, ivCopy, data->data, data->data);
}

#if defined(UA_MBEDTLS_AES_CTR_CONTEXT)
int
UA_mbedTLS_compat_aesCtr(mbedtls_aes_context *ctx, const UA_Byte counter[16],
                         UA_ByteString *data) {
    unsigned char counterCopy[16]; /* mbedtls_aes_crypt_ctr advances it */
    unsigned char streamBlock[16];
    size_t offset = 0;
    memcpy(counterCopy, counter, sizeof(counterCopy));
    int err = mbedtls_aes_crypt_ctr(ctx, data->length, &offset, counterCopy,
                                    streamBlock, data->data, data->data);
    mbedtls_platform_zeroize(streamBlock, sizeof(streamBlock));
    return err;
}
#endif
#endif

#endif
