/* This work is licensed under a Creative Commons CCZero 1.0 Universal License.
 * See http://creativecommons.org/publicdomain/zero/1.0/ for more information. */

#ifndef UA_SECURITYPOLICY_MBEDTLS_COMPAT_H_
#define UA_SECURITYPOLICY_MBEDTLS_COMPAT_H_

#include <open62541/types.h>

#if defined(UA_ENABLE_ENCRYPTION_MBEDTLS)

#include <mbedtls/pk.h>
#include <mbedtls/x509_crl.h>
#include <mbedtls/x509_crt.h>
#include <mbedtls/x509_csr.h>

int
UA_mbedTLS_compat_parsePrivateKey(mbedtls_pk_context *target,
                                  const unsigned char *key, size_t keyLength,
                                  const unsigned char *password,
                                  size_t passwordLength);

/* Checks that the components of a parsed private key form a key pair. Returns
 * 0 if they do. */
int
UA_mbedTLS_compat_checkPrivateKey(const mbedtls_pk_context *key);

UA_Boolean
UA_mbedTLS_compat_isEccKeyPair(const mbedtls_pk_context *key);

UA_Boolean
UA_mbedTLS_compat_isRsaKeyPair(const mbedtls_pk_context *key);

/* Also true for the public key of a certificate */
UA_Boolean
UA_mbedTLS_compat_isRsaKey(const mbedtls_pk_context *key);

/* The algorithm of a public or private key. ECC keys are distinguished by the
 * curve. */
typedef enum {
    UA_MBEDTLS_KEYALGORITHM_OTHER = 0,
    UA_MBEDTLS_KEYALGORITHM_RSA,
    UA_MBEDTLS_KEYALGORITHM_ECC_SECP256R1,
    UA_MBEDTLS_KEYALGORITHM_ECC_SECP384R1,
    UA_MBEDTLS_KEYALGORITHM_ECC_BP256R1,
    UA_MBEDTLS_KEYALGORITHM_ECC_BP384R1,
    UA_MBEDTLS_KEYALGORITHM_ECC_OTHER
} UA_mbedTLS_KeyAlgorithm;

UA_mbedTLS_KeyAlgorithm
UA_mbedTLS_compat_getKeyAlgorithm(const mbedtls_pk_context *key);

UA_Boolean
UA_mbedTLS_compat_verifyCertificateSignature(const mbedtls_x509_crt *certificate,
                                              mbedtls_x509_crt *issuer);

UA_Boolean
UA_mbedTLS_compat_verifyCrlSignature(const mbedtls_x509_crl *crl,
                                      mbedtls_x509_crt *issuer);

int
UA_mbedTLS_compat_writeCertificateDer(mbedtls_x509write_cert *certificate,
                                      unsigned char *buffer,
                                      size_t bufferSize);

int
UA_mbedTLS_compat_writeCertificatePem(mbedtls_x509write_cert *certificate,
                                      unsigned char *buffer,
                                      size_t bufferSize);

UA_StatusCode
UA_mbedTLS_compat_generateCsrKey(const mbedtls_pk_context *templateKey,
                                 mbedtls_pk_context *generatedKey);

UA_StatusCode
UA_mbedTLS_compat_configureCsrSigningKey(mbedtls_pk_context *key);

int
UA_mbedTLS_compat_writeCsrDer(mbedtls_x509write_csr *request,
                              unsigned char *buffer, size_t bufferSize);

/* AES-CBC with the key expanded once. PSA expands the key for every message.
 * Not available if only a PSA driver implements AES; then PSA is used. */
#if defined(MBEDTLS_AES_C) && defined(MBEDTLS_CIPHER_MODE_CBC) && \
    !defined(MBEDTLS_BLOCK_CIPHER_NO_DECRYPT)
#define UA_MBEDTLS_AES_CONTEXT
#if MBEDTLS_VERSION_NUMBER >= 0x04000000
#ifndef MBEDTLS_DECLARE_PRIVATE_IDENTIFIERS
#define MBEDTLS_DECLARE_PRIVATE_IDENTIFIERS
#endif
#include <mbedtls/private/aes.h>
#else
#include <mbedtls/aes.h>
#endif

void
UA_mbedTLS_compat_aesInit(mbedtls_aes_context *ctx);

void
UA_mbedTLS_compat_aesFree(mbedtls_aes_context *ctx);

int
UA_mbedTLS_compat_aesSetKey(mbedtls_aes_context *ctx, UA_Boolean encrypt,
                            const UA_ByteString *key);

/* In place. The IV is not changed. */
int
UA_mbedTLS_compat_aesCbc(mbedtls_aes_context *ctx, UA_Boolean encrypt,
                         const UA_Byte iv[16], UA_ByteString *data);

#if defined(MBEDTLS_CIPHER_MODE_CTR)
#define UA_MBEDTLS_AES_CTR_CONTEXT

/* In place, needs an encryption key. The counter block is not changed. */
int
UA_mbedTLS_compat_aesCtr(mbedtls_aes_context *ctx, const UA_Byte counter[16],
                         UA_ByteString *data);
#endif
#endif

#endif /* UA_ENABLE_ENCRYPTION_MBEDTLS */
#endif /* UA_SECURITYPOLICY_MBEDTLS_COMPAT_H_ */
