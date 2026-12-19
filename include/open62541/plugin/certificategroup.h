/* This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/.
 *
 *    Copyright 2018 (c) Mark Giraud, Fraunhofer IOSB
 *    Copyright 2024 (c) Fraunhofer IOSB (Author: Noel Graf)
 */

#ifndef UA_PLUGIN_CERTIFICATEGROUP_H
#define UA_PLUGIN_CERTIFICATEGROUP_H

#include <open62541/types.h>
#include <open62541/plugin/log.h>

_UA_BEGIN_DECLS

struct UA_CertificateGroup;
typedef struct UA_CertificateGroup UA_CertificateGroup;

/**
 * CertificateGroup Plugin API
 * ---------------------------
 *
 * This plugin verifies that the origin of the certificate is trusted. It does
 * not assign any access rights/roles to the holder of the certificate.
 *
 * Usually, implementations of the CertificateGroup plugin provide an
 * initialization method that takes a trust-list and a revocation-list as input.
 * This initialization method takes a pointer to the plugin location and therein
 * calls the ``clear`` method if valid, before attempting to initialize it anew.
 * The lifecycle of the plugin is attached to a server or client config. The
 * ``clear`` method is called automatically when the config is destroyed. */

struct UA_CertificateGroup {
    /* The NodeId of the certificate group this pki store is associated with */
    UA_NodeId certificateGroupId;

    /* Context-pointer to be set by the CertificateGroup plugin implementation */
    void *context;

    /* Pointer to logging pointer in the server/client configuration. If the
     * logging pointer is changed outside of the plugin, the new logger is used
     * automatically. */
    const UA_Logger *logging;

    /* Copies the lists selected by trustList->specifiedLists. The other lists
     * stay empty. On return, specifiedLists names the lists that were copied.
     * Set specifiedLists to UA_TRUSTLISTMASKS_ALL to get all lists. */
    UA_StatusCode (*getTrustList)(UA_CertificateGroup *certGroup,
                                  UA_TrustListDataType *trustList);

    UA_StatusCode (*setTrustList)(UA_CertificateGroup *certGroup,
                                  const UA_TrustListDataType *trustList);

    UA_StatusCode (*addToTrustList)(UA_CertificateGroup *certGroup,
                                    const UA_TrustListDataType *trustList);

    UA_StatusCode (*removeFromTrustList)(UA_CertificateGroup *certGroup,
                                         const UA_TrustListDataType *trustList);

    UA_StatusCode (*getRejectedList)(UA_CertificateGroup *certGroup,
                                     UA_ByteString **rejectedList,
                                     size_t *rejectedListSize);

    /* Provides all associated CRLs for a CA certificate. */
    UA_StatusCode (*getCertificateCrls)(UA_CertificateGroup *certGroup,
                                        const UA_ByteString *certificate,
                                        const UA_Boolean isTrusted,
                                        UA_ByteString **crls,
                                        size_t *crlsSize);

    /* NULL accepts all certificates (see UA_CertificateGroup_AcceptAll) */
    UA_StatusCode (*verifyCertificate)(UA_CertificateGroup *certGroup,
                                       const UA_ByteString *certificate);

    void (*clear)(UA_CertificateGroup *certGroup);
};

/* Verify that the certificate has the applicationURI in the subject name. */
UA_EXPORT UA_StatusCode
UA_CertificateUtils_verifyApplicationUri(const UA_ByteString *certificate,
                                         const UA_String *applicationUri);

/**
 * Returns the ApplicationUri of the certificate, the URI in its
 * subjectAltName extension. The certificate is DER or PEM encoded.
 *
 * Returns ``UA_STATUSCODE_BADCERTIFICATEURIINVALID`` unless the
 * subjectAltName has exactly one URI and the URI is not empty (Part 6
 * §6.2.2), ``UA_STATUSCODE_BADCERTIFICATEINVALID`` if the certificate cannot
 * be decoded, ``UA_STATUSCODE_BADINVALIDARGUMENT`` for a NULL argument or an
 * empty certificate, ``UA_STATUSCODE_BADOUTOFMEMORY`` if an allocation fails
 * and ``UA_STATUSCODE_BADNOTSUPPORTED`` without encryption support.
 *
 * On success, the caller owns the newly allocated ApplicationUri and clears
 * it. On error, the ApplicationUri is a null string. The function keeps no
 * state and is thread-safe. */
UA_EXPORT UA_StatusCode
UA_CertificateUtils_getApplicationUri(const UA_ByteString *certificate,
                                      UA_String *applicationUri);

/* Get the expire date from certificate */
UA_EXPORT UA_StatusCode
UA_CertificateUtils_getExpirationDate(UA_ByteString *certificate,
                                      UA_DateTime *expiryDateTime);

UA_EXPORT UA_StatusCode
UA_CertificateUtils_getSubjectName(UA_ByteString *certificate,
                                   UA_String *subjectName);

/**
 * Returns the attributes of the Subject, or of the Issuer if ``issuer`` is
 * true, in the order of the certificate. The certificate is DER or PEM
 * encoded.
 *
 * The key of an attribute is its OID in dotted form, for example ``2.5.4.3``
 * for the CommonName. The value is a String in UTF-8. It is an empty Variant if
 * the attribute is not a string or not valid in its string type.
 *
 * Returns ``UA_STATUSCODE_BADCERTIFICATEINVALID`` if the certificate cannot
 * be decoded, ``UA_STATUSCODE_BADINVALIDARGUMENT`` for a NULL argument or an
 * empty certificate, ``UA_STATUSCODE_BADOUTOFMEMORY`` if an allocation fails
 * and ``UA_STATUSCODE_BADNOTSUPPORTED`` without encryption support.
 *
 * On success, the caller frees the attributes with ``UA_Array_delete``. On
 * error, there are no attributes. */
UA_EXPORT UA_StatusCode
UA_CertificateUtils_getNameAttributes(const UA_ByteString *certificate,
                                      UA_Boolean issuer,
                                      size_t *attributesSize,
                                      UA_KeyValuePair **attributes);

UA_EXPORT UA_StatusCode
UA_CertificateUtils_getThumbprint(UA_ByteString *certificate,
                                  UA_String *thumbprint);

UA_EXPORT UA_StatusCode
UA_CertificateUtils_getKeySize(UA_ByteString *certificate,
                               size_t *keySize);

/* Extended key usages are a set. A value of UA_CERTIFICATEEKU_NONE means that
 * the certificate does not contain an Extended Key Usage extension. The
 * UA_CERTIFICATEEKU_OTHER flag is set if the extension contains at least one
 * purpose that is not represented by the other flags. */
typedef enum {
    UA_CERTIFICATEEKU_NONE       = 0,
    UA_CERTIFICATEEKU_SERVERAUTH = 1 << 0,
    UA_CERTIFICATEEKU_CLIENTAUTH = 1 << 1,
    UA_CERTIFICATEEKU_ANY        = 1 << 2,
    UA_CERTIFICATEEKU_OTHER      = 1 << 3
} UA_CertificateEku;

UA_EXPORT UA_StatusCode
UA_CertificateUtils_getExtendedKeyUsage(const UA_ByteString *certificate,
                                        UA_CertificateEku *extendedKeyUsage);

/* Compares the public keys from two byte strings, which can represent either
 * certificates or Certificate Signing Requests (CSR). This function extracts
 * the public keys from the provided byte strings and compares them to determine
 * if they are identical.
 *
 * @param certificate1 Containing either a certificate or a CSR.
 * @param certificate2 Containing either a certificate or a CSR.
 * @return UA_STATUSCODE_GOOD if the public keys are identical,
 *         UA_STATUSCODE_BADNOMATCH if the public keys do not match,
 *         UA_STATUSCODE_BADINTERNALERROR if an error occurs. */
UA_EXPORT UA_StatusCode
UA_CertificateUtils_comparePublicKeys(const UA_ByteString *certificate1,
                                      const UA_ByteString *certificate2);

/* Checks that the public key of the private key matches the public key of the
 * certificate. Only the public components are compared. Use
 * UA_CertificateUtils_checkPrivateKey to check the private components.
 *
 * @return UA_STATUSCODE_GOOD if the public keys match,
 *         UA_STATUSCODE_BADSECURITYCHECKSFAILED if the private key does not
 *         decode or the public keys do not match. */
UA_EXPORT UA_StatusCode
UA_CertificateUtils_checkKeyPair(const UA_ByteString *certificate,
                                 const UA_ByteString *privateKey);

/* Checks the structure of a private key. The key must be properly DER or
 * PEM encoded and must not be encrypted. In addition, the private and public
 * components must form a valid key pair and the private components (for example
 * d or p of an RSA key) must fit together.
 *
 * @return UA_STATUSCODE_GOOD if the private key is valid,
 *         UA_STATUSCODE_BADSECURITYCHECKSFAILED if it does not decode or its
 *         components do not form a key pair. */
UA_EXPORT UA_StatusCode
UA_CertificateUtils_checkPrivateKey(const UA_ByteString *privateKey);

/* Check the public key of the certificate against an ApplicationCertificateType
 * (OPC UA Part 12, 7.8.4). RsaMinApplicationCertificateType and
 * RsaSha256ApplicationCertificateType require an RSA key. The key size and the
 * signature algorithm are not checked. The Ecc...ApplicationCertificateTypes
 * require a key on the named curve (nistP256, nistP384, brainpoolP256r1,
 * brainpoolP384r1, curve25519 or curve448).
 *
 * @return UA_STATUSCODE_GOOD if the key fits the certificate type,
 *         UA_STATUSCODE_BADCERTIFICATEINVALID if the certificate cannot be
 *         decoded or has a different key,
 *         UA_STATUSCODE_BADNOTSUPPORTED for abstract or unknown certificate
 *         types and for types the crypto backend does not support. */
UA_EXPORT UA_StatusCode
UA_CertificateUtils_checkCertificateType(const UA_ByteString *certificate,
                                         const UA_NodeId *certificateTypeId);

UA_EXPORT UA_StatusCode
UA_CertificateUtils_checkCA(const UA_ByteString *certificate);

/* Checks the KeyUsage of an ApplicationInstanceCertificate (Part 6, 6.2.2).
 * This check is independent of the KeyUsage criticality.
 *
 * @return UA_STATUSCODE_GOOD if the required usage bits are set,
 *         UA_STATUSCODE_BADCERTIFICATEUSENOTALLOWED if a bit or the extension
 *         is missing,
 *         UA_STATUSCODE_BADCERTIFICATEINVALID if the certificate does not
 *         parse. */
UA_EXPORT UA_StatusCode
UA_CertificateUtils_checkApplicationKeyUsage(const UA_ByteString *certificate);

/* Verify a Certificate of a TrustList against that TrustList with the
 * validation process of Part 4.
 *
 * @param trustList The TrustList with all lists.
 * @param certificate The Certificate to verify.
 * @param logger Optional logger.
 * @return The StatusCode of the first failed step, or
 *         UA_STATUSCODE_BADCERTIFICATEUNTRUSTED if no Certificate in the chain
 *         is trusted. */
UA_EXPORT UA_StatusCode
UA_CertificateUtils_verifyTrustListCertificate(const UA_TrustListDataType *trustList,
                                               const UA_ByteString *certificate,
                                               const UA_Logger *logger);

/* Decrypt a private key in PEM format using a password. The output is the key
 * in the binary DER format. Also succeeds if the PEM private key does not
 * require a password or is already in the DER format. The outDerKey memory is
 * allocated internally.
 *
 * Returns UA_STATUSCODE_BADSECURITYCHECKSFAILED if the password is wrong. */
UA_EXPORT UA_StatusCode
UA_CertificateUtils_decryptPrivateKey(const UA_ByteString privateKey,
                                      const UA_ByteString password,
                                      UA_ByteString *outDerKey);

/* OPC UA Part 6 defines requirements for Application Instance Certificates
 * and User Certificates:
 * https://reference.opcfoundation.org/Core/Part6/v105/docs/6.2.2
 * https://reference.opcfoundation.org/Core/Part6/v105/docs/6.2.3
 *
 * Application Instance certificate and User certificate types contain a subject
 * field, which is a distinguished name defined by RFC 5280:
 * https://www.ietf.org/rfc/rfc5280.txt
 *
 * According to the OPC UA specification, the Common Name (CN) attribute shall
 * be specified in the subject field for both Application Instance Certificates
 * and User Certificates.
 *
 * Other subject attributes may also be specified, so the Common Name must be
 * extracted as a single subject attribute instead of parsing all characters
 * after "CN=" from the subject string.
 */
UA_EXPORT UA_StatusCode
UA_CertificateUtils_getCertCommonName(const UA_ByteString *certificate,
                                      UA_String *commonName);
_UA_END_DECLS

#endif /* UA_PLUGIN_CERTIFICATEGROUP_H */
