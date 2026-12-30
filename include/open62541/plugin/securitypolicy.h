/* This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/.
 *
 *    Copyright 2017-2018 (c) Mark Giraud, Fraunhofer IOSB
 *    Copyright 2017 (c) Fraunhofer IOSB (Author: Julius Pfrommer)
 *    Copyright 2017 (c) Stefan Profanter, fortiss GmbH
 *    Copyright 2025 (c) o6 Automation GmbH (Author: Julius Pfrommer)
 *    Copyright 2026 (c) o6 Automation GmbH (Author: Andreas Ebner)
 */

#ifndef UA_PLUGIN_SECURITYPOLICY_H_
#define UA_PLUGIN_SECURITYPOLICY_H_

#include <open62541/util.h>
#include <open62541/plugin/log.h>
#include <open62541/plugin/certificategroup.h>

_UA_BEGIN_DECLS

#define UA_SECURITYPOLICY_URI_NONE \
    "http://opcfoundation.org/UA/SecurityPolicy#None"
#define UA_SECURITYPOLICY_URI_BASIC128RSA15 \
    "http://opcfoundation.org/UA/SecurityPolicy#Basic128Rsa15"
#define UA_SECURITYPOLICY_URI_BASIC256 \
    "http://opcfoundation.org/UA/SecurityPolicy#Basic256"
#define UA_SECURITYPOLICY_URI_BASIC256SHA256 \
    "http://opcfoundation.org/UA/SecurityPolicy#Basic256Sha256"
#define UA_SECURITYPOLICY_URI_AES128_SHA256_RSAOAEP \
    "http://opcfoundation.org/UA/SecurityPolicy#Aes128_Sha256_RsaOaep"
#define UA_SECURITYPOLICY_URI_AES256_SHA256_RSAPSS \
    "http://opcfoundation.org/UA/SecurityPolicy#Aes256_Sha256_RsaPss"
#define UA_SECURITYPOLICY_URI_ECC_NISTP256 \
    "http://opcfoundation.org/UA/SecurityPolicy#ECC_nistP256"
#define UA_SECURITYPOLICY_URI_ECC_NISTP384 \
    "http://opcfoundation.org/UA/SecurityPolicy#ECC_nistP384"
#define UA_SECURITYPOLICY_URI_ECC_BRAINPOOLP256R1 \
    "http://opcfoundation.org/UA/SecurityPolicy#ECC_brainpoolP256r1"
#define UA_SECURITYPOLICY_URI_ECC_BRAINPOOLP384R1 \
    "http://opcfoundation.org/UA/SecurityPolicy#ECC_brainpoolP384r1"
#define UA_SECURITYPOLICY_URI_ECC_CURVE25519 \
    "http://opcfoundation.org/UA/SecurityPolicy#ECC_curve25519"
#define UA_SECURITYPOLICY_URI_ECC_CURVE448 \
    "http://opcfoundation.org/UA/SecurityPolicy#ECC_curve448"
#define UA_SECURITYPOLICY_URI_ECC_NISTP256_AESGCM \
    "http://opcfoundation.org/UA/SecurityPolicy#ECC_nistP256_AesGcm"
#define UA_SECURITYPOLICY_URI_ECC_NISTP256_CHACHAPOLY \
    "http://opcfoundation.org/UA/SecurityPolicy#ECC_nistP256_ChaChaPoly"
#define UA_SECURITYPOLICY_URI_PUBSUB_AES128_CTR \
    "http://opcfoundation.org/UA/SecurityPolicy#PubSub-Aes128-CTR"
#define UA_SECURITYPOLICY_URI_PUBSUB_AES256_CTR \
    "http://opcfoundation.org/UA/SecurityPolicy#PubSub-Aes256-CTR"

extern UA_EXPORT const UA_String UA_SECURITY_POLICY_NONE_URI;

struct UA_SecurityPolicy;
typedef struct UA_SecurityPolicy UA_SecurityPolicy;

/**
 * SecurityPolicy Plugin API
 * ========================= */

typedef struct {
    UA_String uri;

    /* Verifies the signature of the message using the provided keys in the
     * context.
     *
     * @param policy The SecurityPolicy to which the callback belongs.
     * @param channelContext The channelContext that contains the key to verify
     *        the supplied message with.
     * @param message The message to which the signature is supposed to belong.
     * @param signature The signature of the message, that should be verified. */
    UA_StatusCode (*verify)(const UA_SecurityPolicy *policy,
                            void *channelContext, const UA_ByteString *message,
                            const UA_ByteString *signature);

    /* Signs the given message using this policy's signing algorithm and the
     * provided keys in the context.
     *
     * @param policy The SecurityPolicy to which the callback belongs.
     * @param channelContext The channelContext that contains the key to sign
     *        the supplied message with.
     * @param message The message to sign.
     * @param signature An output buffer to which the signature is written. The
     *        buffer needs to be allocated by the caller. The necessary size can
     *        be acquired with the signatureSize attribute of this module. */
    UA_StatusCode (*sign)(const UA_SecurityPolicy *policy,
                          void *channelContext, const UA_ByteString *message,
                          UA_ByteString *signature);

    /* Gets the signature size that depends on the local (private) key.
     *
     * @param policy The SecurityPolicy to which the callback belongs.
     * @param channelContext The channelContext that contains the
     *        certificate/key.
     * @return The size of the local signature. Returns 0 if no local
     *         certificate was set. */
    size_t (*getLocalSignatureSize)(const UA_SecurityPolicy *policy,
                                    const void *channelContext);

    /* Gets the signature size that depends on the remote (public) key.
     *
     * @param policy The SecurityPolicy to which the callback belongs.
     * @param channelContext The context to retrieve data from.
     * @return The size of the remote signature. Returns 0 if no
     *         remote certificate was set previously. */
    size_t (*getRemoteSignatureSize)(const UA_SecurityPolicy *policy,
                                     const void *channelContext);

    /* Gets the local signing key length.
     *
     * @param policy The SecurityPolicy to which the callback belongs.
     * @param channelContext The context to retrieve data from.
     * @return The length of the signing key in bytes. Returns 0 if no length
     *         can be found. */
    size_t (*getLocalKeyLength)(const UA_SecurityPolicy *policy,
                                const void *channelContext);

    /* Gets the local signing key length.
     *
     * @param policy The SecurityPolicy to which the callback belongs.
     * @param channelContext The context to retrieve data from.
     * @return The length of the signing key in bytes. Returns 0 if no length
     *         can be found. */
    size_t (*getRemoteKeyLength)(const UA_SecurityPolicy *policy,
                                 const void *channelContext);
} UA_SecurityPolicySignatureAlgorithm;

typedef struct {
    UA_String uri;

    /* Encrypt the given data in place. For asymmetric encryption, the block
     * size for plaintext and cypher depend on the remote key (certificate).
     *
     * @param policy The SecurityPolicy to which the callback belongs.
     * @param channelContext The channelContext which contains information about
     *        the keys to encrypt data.
     * @param data The data that is encrypted. The encrypted data will overwrite
     *        the data that was supplied. */
    UA_StatusCode (*encrypt)(const UA_SecurityPolicy *policy,
                             void *channelContext, UA_ByteString *data);

    /* Decrypts the given ciphertext in place. For asymmetric encryption, the
     * block size for plaintext and cypher depend on the local private key.
     *
     * @param policy The SecurityPolicy to which the callback belongs.
     * @param channelContext The channelContext which contains information about
     *        the keys needed to decrypt the message.
     * @param data The data to decrypt. The decryption is done in place. */
    UA_StatusCode (*decrypt)(const UA_SecurityPolicy *policy,
                             void *channelContext, UA_ByteString *data);

    /* Returns the length of the key used to encrypt messages in bits. For
     * asymmetric encryption the key length is for the local private key.
     *
     * @param policy The SecurityPolicy to which the callback belongs.
     * @param channelContext The context to retrieve data from.
     * @return The length of the local key. Returns 0 if no
     *         key length is known. */
    size_t (*getLocalKeyLength)(const UA_SecurityPolicy *policy,
                                const void *channelContext);

    /* Returns the length of the key to encrypt messages in bits. Depends on the
     * key (certificate) from the remote side.
     *
     * @param policy The SecurityPolicy to which the callback belongs.
     * @param channelContext The context to retrieve data from.
     * @return The length of the remote key. Returns 0 if no
     *         key length is known. */
    size_t (*getRemoteKeyLength)(const UA_SecurityPolicy *policy,
                                 const void *channelContext);

    /* Returns the size of encrypted blocks for sending. For asymmetric
     * encryption this depends on the remote key (certificate). For symmetric
     * encryption the local and remote encrypted block size are identical.
     *
     * @param policy The SecurityPolicy to which the callback belongs.
     * @param channelContext The context to retrieve data from.
     * @return The size of encrypted blocks in bytes. Returns 0 if no key length
     *         is known. */
    size_t (*getRemoteBlockSize)(const UA_SecurityPolicy *policy,
                                 const void *channelContext);

    /* Returns the size of plaintext blocks for sending. For asymmetric
     * encryption this depends on the remote key (certificate). For symmetric
     * encryption the local and remote plaintext block size are identical.
     *
     * @param policy The SecurityPolicy to which the callback belongs.
     * @param channelContext The context to retrieve data from.
     * @return The size of plaintext blocks in bytes. Returns 0 if no key length
     *         is known. */
    size_t (*getRemotePlainTextBlockSize)(const UA_SecurityPolicy *policy,
                                          const void *channelContext);

    /* Returns the IV (initialization vector) length for symmetric encryption.
     * For AEAD ciphers (e.g. ChaCha20-Poly1305) the IV length differs from the
     * block size. If NULL, the block size is used as the IV length (which is
     * correct for traditional block ciphers like AES-CBC).
     *
     * @param policy The SecurityPolicy to which the callback belongs.
     * @param channelContext The context to retrieve data from.
     * @return The IV length in bytes. */
    size_t (*getLocalIvLength)(const UA_SecurityPolicy *policy,
                               const void *channelContext);
} UA_SecurityPolicyEncryptionAlgorithm;

/* Direction relative to this endpoint, independently of its client/server role. */
typedef enum {
    UA_KEYDERIVATION_LOCAL,  /* Keys for messages sent by this endpoint */
    UA_KEYDERIVATION_REMOTE  /* Keys for messages received by this endpoint */
} UA_KeyDerivationDirection;

typedef enum {
    UA_SECURITYPOLICYTYPE_NONE = 0,
    UA_SECURITYPOLICYTYPE_RSA = 1,
    UA_SECURITYPOLICYTYPE_ECC = 2,
    UA_SECURITYPOLICYTYPE_ECC_AEAD = 3
} UA_SecurityPolicyType;

struct UA_SecurityPolicy {
    void *policyContext;     /* Context data */
    const UA_Logger *logger; /* Logger to be used by the plugin */
    UA_String policyUri;     /* SecurityPolicyUri */

    /* Value indicating the crypto strength of the policy, with zero for
     * deprecated or none */
    UA_Byte securityLevel;

    /* For special handling of SecurityPolicies using ECC (Elliptic Curve
     * Cryptography) */
    UA_SecurityPolicyType policyType;

    /* The local certificate is specific for each SecurityPolicy since it
     * depends on the used key length. */
    UA_ByteString localCertificate;

    UA_NodeId certificateGroupId;
    UA_NodeId certificateTypeId;

    /* Function pointers grouped into modules */
    UA_SecurityPolicySignatureAlgorithm asymSignatureAlgorithm;
    UA_SecurityPolicyEncryptionAlgorithm asymEncryptionAlgorithm;
    UA_SecurityPolicySignatureAlgorithm symSignatureAlgorithm;
    UA_SecurityPolicyEncryptionAlgorithm symEncryptionAlgorithm;
    UA_SecurityPolicySignatureAlgorithm certSignatureAlgorithm;

    /* Create a new channel context. The caller needs to call delete on the
     * received object to free allocated memory. Memory is only allocated if the
     * function succeeds so there is no need to manually free the memory pointed
     * to by *channelContext or to call delete in case of failure.
     *
     * @param policy The policy for which the channelContext is created.
     * @param remoteCertificate The remote certificate contains the remote
     *        asymmetric key. The certificate will be verified and then stored
     *        in the context so that its details may be accessed.
     * @param channelContext The initialized channelContext that is passed to
     *        functions that work on a context. */
    UA_StatusCode (*newChannelContext)(const UA_SecurityPolicy *policy,
                                const UA_ByteString *remoteCertificate,
                                void **channelContext);

    /* Deletes the the channel context. */
    void (*deleteChannelContext)(const UA_SecurityPolicy *policy,
                                 void *channelContext);

    /* Sets the local encrypting key in the supplied context.
     *
     * @param policy The SecurityPolicy to which the callback belongs.
     * @param channelContext The context to work on.
     * @param key The local encrypting key to store in the context. */
    UA_StatusCode (*setLocalSymEncryptingKey)(const UA_SecurityPolicy *policy,
                                              void *channelContext,
                                              const UA_ByteString *key);

    /* Sets the local signing key in the supplied context.
     *
     * @param policy The SecurityPolicy to which the callback belongs.
     * @param channelContext The context to work on.
     * @param key The local signing key to store in the context. */
    UA_StatusCode (*setLocalSymSigningKey)(const UA_SecurityPolicy *policy,
                                           void *channelContext,
                                           const UA_ByteString *key);

    /* Sets the local initialization vector in the supplied context.
     *
     * @param policy The SecurityPolicy to which the callback belongs.
     * @param channelContext The context to work on.
     * @param iv The local initialization vector to store in the context. */
    UA_StatusCode (*setLocalSymIv)(const UA_SecurityPolicy *policy,
                                   void *channelContext,
                                   const UA_ByteString *iv);

    /* Sets the remote encrypting key in the supplied context.
     *
     * @param policy The SecurityPolicy to which the callback belongs.
     * @param channelContext The context to work on.
     * @param key The remote encrypting key to store in the context. */
    UA_StatusCode (*setRemoteSymEncryptingKey)(const UA_SecurityPolicy *policy,
                                               void *channelContext,
                                               const UA_ByteString *key);

    /* Sets the remote signing key in the supplied context.
     *
     * @param policy The SecurityPolicy to which the callback belongs.
     * @param channelContext The context to work on.
     * @param key The remote signing key to store in the context. */
    UA_StatusCode (*setRemoteSymSigningKey)(const UA_SecurityPolicy *policy,
                                            void *channelContext,
                                            const UA_ByteString *key);

    /* Sets the remote initialization vector in the supplied context.
     *
     * @param policy The SecurityPolicy to which the callback belongs.
     * @param channelContext The context to work on.
     * @param iv The remote initialization vector to store in the context. */
    UA_StatusCode (*setRemoteSymIv)(const UA_SecurityPolicy *policy,
                                    void *channelContext,
                                    const UA_ByteString *iv);

    /* Sets the message security parameters for AEAD nonce derivation.
     * Called before each symmetric encrypt/decrypt for ECC_AEAD policies.
     * Mandatory for ECC_AEAD policies (called without a NULL check). NULL for
     * non-AEAD policies.
     *
     * @param policy The SecurityPolicy to which the callback belongs.
     * @param channelContext The context to work on.
     * @param tokenId The SecurityToken ID for nonce masking.
     * @param previousSequenceNumber The previous sequence number for nonce masking.
     * @param additionalAuthData The header bytes used as AAD for AEAD. */
    UA_StatusCode (*setMessageSecurityParameters)(
        const UA_SecurityPolicy *policy,
        void *channelContext,
        UA_UInt32 tokenId,
        UA_UInt32 previousSequenceNumber,
        const UA_ByteString *additionalAuthData);

    /* Compares the supplied certificate with the remote certificate stored in
     * the channel context.
     *
     * @param policy The SecurityPolicy to which the callback belongs.
     * @param channelContext The channel context data that contains the
     *        certificate to compare to.
     * @param certificate The certificate to compare to the one stored in the context.
     * @return If the certificates match UA_STATUSCODE_GOOD is returned. If they
     *         don't match or an error occurred an error code is returned. */
    UA_StatusCode (*compareCertificate)(const UA_SecurityPolicy *policy,
                                        const void *channelContext,
                                        const UA_ByteString *certificate);

    /* Generate the keys for symmetric encryption. For information on what
     * parameters this function receives in what situation, refer to the OPC UA
     * specification Part 6, "Deriving keys".
     *
     * @param policy The SecurityPolicy to which the callback belongs.
     * @param channelContext The context of the SecureChannel
     * @param direction Whether to derive keys for sending or receiving.
     * @param localNonce This endpoint's nonce (ephemeral public key for ECC).
     * @param remoteNonce The peer's nonce (ephemeral public key for ECC).
     *        The nonce arguments keep this order for both directions.
     * @param ikmInOut Optional IKM chaining accumulator. NULL disables chaining.
     *        Otherwise the caller supplies a writable buffer of secretLength
     *        bytes containing the previous accumulator (all zero on the first
     *        OPN). On success it contains the accumulator XOR the new shared
     *        secret. The callback must not resize or take ownership of it.
     *        Its contents are unspecified on failure. Policies without
     *        SecureChannelEnhancements ignore this parameter. The nonces in
     *        localNonce and remoteNonce are never prefixed with accumulator data.
     * @param out An output to write the data to. The length defines the maximum
     *        number of output bytes that are produced. */
    UA_StatusCode (*generateKey)(const UA_SecurityPolicy *policy,
                                 void *channelContext,
                                 UA_KeyDerivationDirection direction,
                                 const UA_ByteString *localNonce,
                                 const UA_ByteString *remoteNonce,
                                 UA_ByteString *ikmInOut, UA_ByteString *out);

    /* Derive the symmetric key material [EncryptionKey | IV] of an
     * EccEncryptedSecret (OPC UA Part 4, 7.41.x) with the "opcua-secret"
     * label. NULL for policies without ephemeral key agreement.
     *
     * @param policy The SecurityPolicy to which the callback belongs.
     * @param channelContext The context that holds the local ephemeral key
     * @param receiverPublicKey The ephemeral public key of the server
     * @param senderPublicKey The ephemeral public key of the client
     * @param out An output to write the data to. The length defines the
     *        number of output bytes that are produced. */
    UA_StatusCode (*generateEncryptedSecretKey)(const UA_SecurityPolicy *policy,
                                                void *channelContext,
                                                const UA_ByteString *receiverPublicKey,
                                                const UA_ByteString *senderPublicKey,
                                                UA_ByteString *out);

    /* Random generator for generating nonces. Never generates a key pair.
     *
     * @param policy The SecurityPolicy to which the callback belongs.
     * @param channelContext The context of the SecureChannel
     * @param out Pointer to a buffer to store the nonce in. Needs to be
     *        allocated by the caller. The buffer is filled with random data. */
    UA_StatusCode (*generateNonce)(const UA_SecurityPolicy *policy,
                                   void *channelContext, UA_ByteString *out);

    /* Generate a fresh ephemeral key pair in channelContext, replacing the
     * previous key pair. The private key stays in the context; out receives the
     * public key. The caller supplies a writable buffer of nonceLength bytes.
     * The previous contents of out have no meaning. NULL for policies without
     * ephemeral key agreement; their SecureChannel nonces use generateNonce. */
    UA_StatusCode (*generateEphemeralKey)(const UA_SecurityPolicy *policy,
                                          void *channelContext, UA_ByteString *out);

    /* The length of the nonce used in the SecureChannel */
    size_t nonceLength;

    /* The length of the key-agreement shared secret (ECDH / XDH). This is also
     * the width of the OPC UA Part 6 v1.05.07 IKM accumulator that enhanced
     * policies chain across renewals. Zero for policies without key agreement.
     *
     * It is not derivable from nonceLength: for the Weierstrass curves the
     * nonce is the ephemeral public key X||Y, i.e. twice the secret, but for
     * X25519/X448 the nonce is the whole raw public key and equals the secret.
     * Each policy therefore states it explicitly. */
    size_t secretLength;

    /* The length of the certificate thumbprint that goes into the
     * channel-bound SignatureData of the enhanced policies: 32 for SHA-256, 48
     * for SHA-384 (OPC UA Part 6, CertificateThumbprintAlgorithm). Zero if the
     * policy has no certificate thumbprint algorithm. */
    size_t certThumbprintLength;

    /* Hash a leaf DER certificate for channel-bound CreateSession and
     * ActivateSession signatures. The core passes only the leaf certificate.
     * The callback selects the policy's CertificateThumbprintAlgorithm and
     * allocates hash (initialized empty by the caller) to certThumbprintLength
     * bytes. The caller clears it, including on error. Required for policies
     * with secureChannelEnhancements; otherwise may be NULL.
     * The OPN-header SHA-1 thumbprint is handled separately by makeCertThumbprint. */
    UA_StatusCode (*hashCertificateForSignature)(const UA_SecurityPolicy *policy,
                                                 const UA_ByteString *certificate,
                                                 UA_ByteString *hash);


    /* True if the policy uses the OPC UA Part 6 v1.05.07
     * SecureChannelEnhancements: the ChannelThumbprint in the OpenSecureChannel
     * response signature, IKM chaining on renewal, channel-bound
     * CreateSession/ActivateSession signatures, and an empty algorithm field in
     * SignatureData. */
    UA_Boolean secureChannelEnhancements;

    /* True for the legacy SequenceNumber handling: start at 1 and roll over
     * with the "< 1024" rule. False starts at 0 and wraps UA_UINT32_MAX to 0.
     * None and RSA policies use legacy handling; ECC policies do not. */
    UA_Boolean legacySequenceNumbers;

    /* Generates a thumbprint for the specified certificate.
     *
     * @param policy The policy that generates the thumbprint.
     * @param certificate The certificate to make a thumbprint of.
     * @param thumbprint an output buffer for the resulting thumbprint. */
    UA_StatusCode (*makeCertThumbprint)(const UA_SecurityPolicy *policy,
                                        const UA_ByteString *certificate,
                                        UA_ByteString *thumbprint);

    /* Compares the supplied certificate with the certificate in the
     * SecurityPolicy context.
     *
     * @param policy The policy data that contains the certificate
     *        to compare to.
     * @param thumbprint The certificate thumbprint to compare to the one stored
     *        in the context.
     * @return If the thumbprints match UA_STATUSCODE_GOOD is returned. If they
     *         don't match or an error occurred an error code is returned. */
    UA_StatusCode (*compareCertThumbprint)(const UA_SecurityPolicy *policy,
                                           const UA_ByteString *thumbprint);

    /* Updates the ApplicationInstanceCertificate and the corresponding private
     * key at runtime. This overwrites the localCertificate member of the
     * SecurityPolicy structure and updates the context internally. */
    UA_StatusCode (*updateCertificate)(UA_SecurityPolicy *policy,
                                       const UA_ByteString certificate,
                                       const UA_ByteString privateKey);

    /* Creates a PKCS #10 DER encoded certificate request signed with the
     * server's private key.
     *
     * @param policy The SecurityPolicy to work on.
     * @param subjectName The subject name to use in the Certificate Request. If
     *        not specified the SubjectName from the current Certificate is
     *        used.
     * @param nonce Additional entropy that the caller can provide. It shall be
     *        at least 32 bytes long.
     * @param params A KeyVaue list that can be used for additional parameters
     *        later.
     * @param csr Returns the created CSR. If the passed byte string is not
     *        empty, nothing is created.
     * @param newPrivateKey Returns the private key if a new one needs to be
     *        generated. Alternatively, an existing key can be provided, which
     *        will be used as the CSR key in the security policy. This is
     *        necessary if the CSR was created under a different security policy
     *        and the current one only requires an update. */
    UA_StatusCode (*createSigningRequest)(UA_SecurityPolicy *policy,
                                          const UA_String *subjectName,
                                          const UA_ByteString *nonce,
                                          const UA_KeyValueMap *params,
                                          UA_ByteString *csr,
                                          UA_ByteString *newPrivateKey);

    /* Deletes the dynamic content of the policy */
    void (*clear)(UA_SecurityPolicy *policy);
};

/**
 * PubSub SecurityPolicy
 * ---------------------
 *
 * For PubSub encryption, the message nonce is part of the (unencrypted)
 * SecurityHeader. The nonce is required for the de- and encryption and has to
 * be set in the group context before de/encrypting. */

struct UA_PubSubSecurityPolicy;
typedef struct UA_PubSubSecurityPolicy UA_PubSubSecurityPolicy;

struct UA_PubSubSecurityPolicy {
    void *policyContext;
    const UA_Logger *logger;

    UA_String policyUri; /* The policy uri that identifies the implemented
                          * algorithms */

    /* Create the context for the WriterGroup / ReaderGroup. The keys and nonce
     * can be NULL here. Then they have to be set before the first encryption or
     * signing operation. */
    UA_StatusCode (*newGroupContext)(UA_PubSubSecurityPolicy *policy,
                                     const UA_ByteString *signingKey,
                                     const UA_ByteString *encryptingKey,
                                     const UA_ByteString *keyNonce,
                                     void **gContext);

    /* Delete the WriterGroup / ReaderGroup SecurityPolicy context. */
    void (*deleteGroupContext)(UA_PubSubSecurityPolicy *policy, void *gContext);

    /* Verify a message signature using the keys in the group context. */
    UA_StatusCode (*verify)(const UA_PubSubSecurityPolicy *policy,
                            void *gContext, const UA_ByteString *message,
                            const UA_ByteString *signature);

    /* Sign a message using the keys in the group context. The caller allocates
     * the signature buffer with the size returned by getSignatureSize. */
    UA_StatusCode (*sign)(const UA_PubSubSecurityPolicy *policy,
                          void *gContext, const UA_ByteString *message,
                          UA_ByteString *signature);

    /* Return the signature size in bytes. */
    size_t (*getSignatureSize)(const UA_PubSubSecurityPolicy *policy,
                               const void *gContext);

    /* Return the signing-key length in bytes. The group context may be NULL
     * when querying the policy for SKS key-material processing. */
    size_t (*getSignatureKeyLength)(const UA_PubSubSecurityPolicy *policy,
                                    const void *gContext);

    /* Return the encryption-key length in bytes. The group context may be NULL
     * when querying the policy for SKS key-material processing. */
    size_t (*getEncryptionKeyLength)(const UA_PubSubSecurityPolicy *policy,
                                     const void *gContext);

    /* Encrypt the supplied buffer in place using the group keys and the
     * message nonce installed with setMessageNonce. */
    UA_StatusCode (*encrypt)(const UA_PubSubSecurityPolicy *policy,
                             void *gContext, UA_ByteString *data);

    /* Decrypt the supplied buffer in place using the group keys and the
     * message nonce installed with setMessageNonce. */
    UA_StatusCode (*decrypt)(const UA_PubSubSecurityPolicy *policy,
                             void *gContext, UA_ByteString *data);

    /* Set the keys and key nonce for a WriterGroup / ReaderGroup. These are
     * returned by GetSecurityKeys on a Security Key Service (SKS), or supplied
     * manually via out-of-band transmission. */
    UA_StatusCode (*setSecurityKeys)(UA_PubSubSecurityPolicy *policy,
                                     void *gContext,
                                     const UA_ByteString *signingKey,
                                     const UA_ByteString *encryptingKey,
                                     const UA_ByteString *keyNonce);

    /* Generate the keys for symmetric encryption.
     *
     * @param policy The SecurityPolicy to which the callback belongs.
     * @param gContext The group context.
     * @param secret Secret input for the policy-specific key derivation.
     * @param seed Seed input for the policy-specific key derivation.
     * @param out An output to write the data to. The length defines the maximum
     *        number of output bytes that are produced. */
    UA_StatusCode (*generateKey)(UA_PubSubSecurityPolicy *policy,
                                 void *gContext,
                                 const UA_ByteString *secret,
                                 const UA_ByteString *seed,
                                 UA_ByteString *out);

    /* Random generator for generating nonces.
     *
     * @param policy The SecurityPolicy to which the callback belongs.
     * @param gContext The group context, or NULL for policy-level generation.
     * @param out Pointer to a buffer to store the nonce in. Needs to be
     *        allocated by the caller. The buffer is filled with random data. */
    UA_StatusCode (*generateNonce)(UA_PubSubSecurityPolicy *policy,
                                   void *gContext, UA_ByteString *out);

    /* Total length in bytes of one SKS key-material item. For the CTR policies
     * this is signing key + encryption key + key nonce. */
    size_t keyMaterialLength;

    /* Length of the per-NetworkMessage nonce passed to setMessageNonce. */
    size_t messageNonceLength;

    /* The nonce is contained in the NetworkMessage SecurityHeader. Set before
     * each en-/decryption step. */
    UA_StatusCode (*setMessageNonce)(UA_PubSubSecurityPolicy *policy,
                                     void *gContext,
                                     const UA_ByteString *nonce);

    /* Deletes the dynamic content of the policy */
    void (*clear)(UA_PubSubSecurityPolicy *policy);
};

#ifdef UA_ENABLE_KEYLOG

/**
 * Key Logging
 * -----------
 * Export symmetric keys of SecureChannels to decrypt and analyuze captured
 * traffic, for example in Wireshark. **/

/* The keys for one direction of a SecureChannel under one SecurityToken */
typedef struct {
    UA_UInt32 channelId;
    UA_UInt32 tokenId;
    UA_Boolean fromClient; /* The keys secure the messages sent by the client
                            * (true) or by the server (false) */
    UA_String securityPolicyUri;
    UA_ByteString encryptingKey;
    UA_ByteString iv;
    size_t signatureSize;  /* Length of the symmetric signature in bytes */
} UA_KeyLogEntry;

typedef struct {
    void *context;

    /* Called when new symmetric keys are put in place for a SecureChannel with
     * the SecurityMode SignAndEncrypt. This happens for each direction and for
     * each SecurityToken.
     *
     * The entry and the memory it points to are only valid during the callback.
     * The callback is made from within the server/client. It must not call into
     * the API of the server/client. */
    void (*log)(void *context, const UA_KeyLogEntry *entry);

    /* Clean up the context. Can be NULL. */
    void (*clear)(void *context);
} UA_KeyLog;

#endif /* UA_ENABLE_KEYLOG */

_UA_END_DECLS

#endif /* UA_PLUGIN_SECURITYPOLICY_H_ */
