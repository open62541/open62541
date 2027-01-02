/* This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/. */

#include <open62541/plugin/securitypolicy_default.h>
#include <open62541/plugin/create_certificate.h>
#include <open62541/plugin/log_stdout.h>
#include <open62541/types.h>

#include <check.h>
#include <stdlib.h>
#include <string.h>

#include "ua_securechannel.h"

#include "certificates.h"
#include "test_helpers.h"

typedef UA_StatusCode (*PolicyInit)(UA_SecurityPolicy *policy,
                                    const UA_ByteString localCertificate,
                                    const UA_ByteString localPrivateKey,
                                    const UA_Logger *logger);

static UA_ByteString
makeCert(void) {
    UA_ByteString c;
    c.length = CERT_DER_LENGTH;
    c.data = CERT_DER_DATA;
    return c;
}

static UA_ByteString
makeKey(void) {
    UA_ByteString k;
    k.length = KEY_DER_LENGTH;
    k.data = KEY_DER_DATA;
    return k;
}

/* Exercise all crypto primitives of a single RSA SecurityPolicy using the
 * local certificate as the (self) remote certificate. This covers the sign /
 * verify / encrypt / decrypt callbacks plus the various size getters and the
 * thumbprint / nonce helpers - including a number of error branches. */
static void
exercisePolicy(PolicyInit init) {
    UA_ByteString cert = makeCert();
    UA_ByteString key = makeKey();

    UA_SecurityPolicy policy;
    UA_StatusCode rv = init(&policy, cert, key, UA_Log_Stdout);
    ck_assert_int_eq(rv, UA_STATUSCODE_GOOD);

    /* Failed updates must preserve the active certificate, thumbprint and
     * private key. */
    UA_ByteString originalCertificate = UA_BYTESTRING_NULL;
    rv = UA_ByteString_copy(&policy.localCertificate, &originalCertificate);
    ck_assert_int_eq(rv, UA_STATUSCODE_GOOD);

    /* Unparseable certificate */
    UA_ByteString invalidCertificate = UA_BYTESTRING("not a certificate");
    rv = policy.updateCertificate(&policy, invalidCertificate, key);
    ck_assert_int_ne(rv, UA_STATUSCODE_GOOD);
    ck_assert_ptr_ne(policy.policyContext, NULL);
    ck_assert(UA_ByteString_equal(&policy.localCertificate,
                                  &originalCertificate));

    /* Unparseable private key */
    UA_ByteString invalidKey = UA_BYTESTRING("not a private key");
    rv = policy.updateCertificate(&policy, cert, invalidKey);
    ck_assert_int_ne(rv, UA_STATUSCODE_GOOD);
    ck_assert_ptr_ne(policy.policyContext, NULL);
    ck_assert(UA_ByteString_equal(&policy.localCertificate,
                                  &originalCertificate));

    /* Valid certificate for a different key pair without a private key. */
    UA_ByteString foreignCertificate;
    foreignCertificate.length = APPLICATION_CERT_DER_LENGTH;
    foreignCertificate.data = APPLICATION_CERT_DER_DATA;
    rv = policy.updateCertificate(&policy, foreignCertificate, UA_BYTESTRING_NULL);
    ck_assert_int_ne(rv, UA_STATUSCODE_GOOD);
    ck_assert_ptr_ne(policy.policyContext, NULL);
    ck_assert(UA_ByteString_equal(&policy.localCertificate,
                                  &originalCertificate));

    /* An ECC certificate with its key does not fit an RSA policy */
    UA_ByteString eccCertificate = {CERT_P256_DER_LENGTH, CERT_P256_DER_DATA};
    UA_ByteString eccKey = {KEY_P256_DER_LENGTH, KEY_P256_DER_DATA};
    rv = policy.updateCertificate(&policy, eccCertificate, eccKey);
    ck_assert_int_eq(rv, UA_STATUSCODE_BADCERTIFICATEINVALID);
    ck_assert_ptr_ne(policy.policyContext, NULL);
    ck_assert(UA_ByteString_equal(&policy.localCertificate,
                                  &originalCertificate));
    UA_ByteString_clear(&originalCertificate);

    /* New channel context: remote certificate == local certificate */
    void *cc = NULL;
    rv = policy.newChannelContext(&policy, &cert, &cc);
    ck_assert_int_eq(rv, UA_STATUSCODE_GOOD);
    ck_assert_ptr_ne(cc, NULL);

    /* newChannelContext with an invalid certificate must fail */
    void *badcc = NULL;
    UA_ByteString badCert = UA_BYTESTRING("not a certificate");
    rv = policy.newChannelContext(&policy, &badCert, &badcc);
    ck_assert_int_ne(rv, UA_STATUSCODE_GOOD);

    /* compareCertificate */
    rv = policy.compareCertificate(&policy, cc, &cert);
    ck_assert_int_eq(rv, UA_STATUSCODE_GOOD);
    rv = policy.compareCertificate(&policy, cc, &badCert);
    ck_assert_int_ne(rv, UA_STATUSCODE_GOOD);

    /* ---- Asymmetric signature round trip ---- */
    const UA_SecurityPolicySignatureAlgorithm *asymSig =
        &policy.asymSignatureAlgorithm;
    UA_ByteString msg = UA_BYTESTRING("The quick brown fox jumps over the lazy dog");

    size_t localSigSize = asymSig->getLocalSignatureSize(&policy, cc);
    ck_assert_uint_gt(localSigSize, 0);
    size_t remoteSigSize = asymSig->getRemoteSignatureSize(&policy, cc);
    ck_assert_uint_eq(localSigSize, remoteSigSize);
    if(policy.asymEncryptionAlgorithm.getLocalKeyLength) {
        size_t localEncryptionKeySize =
            policy.asymEncryptionAlgorithm.getLocalKeyLength(&policy, cc);
        ck_assert_uint_eq(localEncryptionKeySize, localSigSize * 8);
        size_t remoteEncryptionKeySize =
            policy.asymEncryptionAlgorithm.getRemoteKeyLength(&policy, cc);
        ck_assert_uint_eq(remoteEncryptionKeySize, remoteSigSize * 8);
    }

    UA_ByteString asigBuf;
    rv = UA_ByteString_allocBuffer(&asigBuf, localSigSize);
    ck_assert_int_eq(rv, UA_STATUSCODE_GOOD);
    rv = asymSig->sign(&policy, cc, &msg, &asigBuf);
    ck_assert_int_eq(rv, UA_STATUSCODE_GOOD);
    rv = asymSig->verify(&policy, cc, &msg, &asigBuf);
    ck_assert_int_eq(rv, UA_STATUSCODE_GOOD);
    /* Corrupted signature must not verify */
    asigBuf.data[0] = (UA_Byte)(asigBuf.data[0] ^ 0xFF);
    rv = asymSig->verify(&policy, cc, &msg, &asigBuf);
    ck_assert_int_ne(rv, UA_STATUSCODE_GOOD);
    /* NULL arguments are rejected */
    rv = asymSig->sign(&policy, cc, NULL, &asigBuf);
    ck_assert_int_ne(rv, UA_STATUSCODE_GOOD);
    rv = asymSig->verify(&policy, cc, &msg, NULL);
    ck_assert_int_ne(rv, UA_STATUSCODE_GOOD);
    UA_ByteString_clear(&asigBuf);

    /* ---- Asymmetric encryption round trip ---- */
    const UA_SecurityPolicyEncryptionAlgorithm *asymEnc =
        &policy.asymEncryptionAlgorithm;
    size_t ptBlock = asymEnc->getRemotePlainTextBlockSize(&policy, cc);
    size_t ctBlock = asymEnc->getRemoteBlockSize(&policy, cc);
    ck_assert_uint_gt(ptBlock, 0);
    ck_assert_uint_ge(ctBlock, ptBlock);
    if(asymEnc->getRemoteKeyLength)
        ck_assert_uint_gt(asymEnc->getRemoteKeyLength(&policy, cc), 0);

    /* Buffer holds one cipher block; only one plaintext block is filled */
    UA_ByteString edata;
    rv = UA_ByteString_allocBuffer(&edata, ctBlock);
    ck_assert_int_eq(rv, UA_STATUSCODE_GOOD);
    memset(edata.data, 0x42, ptBlock);
    edata.length = ptBlock;
    rv = asymEnc->encrypt(&policy, cc, &edata);
    ck_assert_int_eq(rv, UA_STATUSCODE_GOOD);
    /* After encryption the buffer holds one cipher block */
    edata.length = ctBlock;
    rv = asymEnc->decrypt(&policy, cc, &edata);
    ck_assert_int_eq(rv, UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(edata.length, ptBlock);
    for(size_t i = 0; i < ptBlock; i++)
        ck_assert_uint_eq(edata.data[i], 0x42);
    UA_ByteString_clear(&edata);

    /* Decrypt of a non-block-aligned buffer must fail */
    UA_ByteString bad = UA_BYTESTRING("12345");
    rv = asymEnc->decrypt(&policy, cc, &bad);
    ck_assert_int_ne(rv, UA_STATUSCODE_GOOD);

    /* ---- Symmetric keys ---- */
    const UA_SecurityPolicySignatureAlgorithm *symSig =
        &policy.symSignatureAlgorithm;
    const UA_SecurityPolicyEncryptionAlgorithm *symEnc =
        &policy.symEncryptionAlgorithm;

    size_t symSignKeyLen = symSig->getLocalKeyLength(&policy, cc);
    size_t symEncKeyLen = symEnc->getLocalKeyLength(&policy, cc);
    size_t symBlock = symEnc->getRemoteBlockSize(&policy, cc);
    ck_assert_uint_gt(symSignKeyLen, 0);
    ck_assert_uint_gt(symEncKeyLen, 0);
    ck_assert_uint_gt(symBlock, 0);

    UA_ByteString signKey;
    UA_ByteString encKey;
    UA_ByteString iv;
    UA_ByteString_allocBuffer(&signKey, symSignKeyLen);
    UA_ByteString_allocBuffer(&encKey, symEncKeyLen);
    UA_ByteString_allocBuffer(&iv, symBlock);
    for(size_t i = 0; i < signKey.length; i++) signKey.data[i] = (UA_Byte)(i + 1);
    for(size_t i = 0; i < encKey.length; i++) encKey.data[i] = (UA_Byte)(i + 7);
    for(size_t i = 0; i < iv.length; i++) iv.data[i] = (UA_Byte)(i + 3);

    /* Use the same keys for local and remote so round trips succeed */
    ck_assert_int_eq(policy.setLocalSymSigningKey(&policy, cc, &signKey),
                     UA_STATUSCODE_GOOD);
    ck_assert_int_eq(policy.setRemoteSymSigningKey(&policy, cc, &signKey),
                     UA_STATUSCODE_GOOD);
    ck_assert_int_eq(policy.setLocalSymEncryptingKey(&policy, cc, &encKey),
                     UA_STATUSCODE_GOOD);
    ck_assert_int_eq(policy.setRemoteSymEncryptingKey(&policy, cc, &encKey),
                     UA_STATUSCODE_GOOD);
    ck_assert_int_eq(policy.setLocalSymIv(&policy, cc, &iv), UA_STATUSCODE_GOOD);
    ck_assert_int_eq(policy.setRemoteSymIv(&policy, cc, &iv), UA_STATUSCODE_GOOD);

    /* ---- Symmetric signature round trip ---- */
    size_t symSigSize = symSig->getLocalSignatureSize(&policy, cc);
    ck_assert_uint_gt(symSigSize, 0);
    UA_ByteString ssig;
    UA_ByteString_allocBuffer(&ssig, symSigSize);
    rv = symSig->sign(&policy, cc, &msg, &ssig);
    ck_assert_int_eq(rv, UA_STATUSCODE_GOOD);
    rv = symSig->verify(&policy, cc, &msg, &ssig);
    ck_assert_int_eq(rv, UA_STATUSCODE_GOOD);
    ssig.data[0] = (UA_Byte)(ssig.data[0] ^ 0xFF);
    rv = symSig->verify(&policy, cc, &msg, &ssig);
    ck_assert_int_ne(rv, UA_STATUSCODE_GOOD);
    UA_ByteString_clear(&ssig);

    /* ---- Symmetric encryption round trip ---- */
    size_t symPt = symEnc->getRemotePlainTextBlockSize(&policy, cc);
    ck_assert_uint_gt(symPt, 0);
    UA_ByteString sdata;
    UA_ByteString_allocBuffer(&sdata, symPt * 2);
    for(size_t i = 0; i < sdata.length; i++) sdata.data[i] = (UA_Byte)(i & 0xFF);
    UA_ByteString plain;
    UA_ByteString_copy(&sdata, &plain);
    rv = symEnc->encrypt(&policy, cc, &sdata);
    ck_assert_int_eq(rv, UA_STATUSCODE_GOOD);
    rv = symEnc->decrypt(&policy, cc, &sdata);
    ck_assert_int_eq(rv, UA_STATUSCODE_GOOD);
    ck_assert_int_eq(sdata.length, plain.length);
    ck_assert(memcmp(sdata.data, plain.data, plain.length) == 0);
    UA_ByteString_clear(&sdata);
    UA_ByteString_clear(&plain);

    UA_ByteString_clear(&signKey);
    UA_ByteString_clear(&encKey);
    UA_ByteString_clear(&iv);

    /* ---- generateKey ---- */
    UA_ByteString secret = UA_BYTESTRING("0123456789abcdef0123456789abcdef");
    UA_ByteString seed = UA_BYTESTRING("fedcba9876543210fedcba9876543210");
    UA_ByteString derived;
    UA_ByteString_allocBuffer(&derived, 64);
    rv = policy.generateKey(&policy, cc, UA_KEYDERIVATION_LOCAL, &seed, &secret, NULL, &derived);
    ck_assert_int_eq(rv, UA_STATUSCODE_GOOD);
    UA_ByteString_clear(&derived);

    /* ---- generateNonce ---- */
    if(policy.nonceLength > 0) {
        UA_ByteString nonce;
        UA_ByteString_allocBuffer(&nonce, policy.nonceLength);
        rv = policy.generateNonce(&policy, cc, &nonce);
        ck_assert_int_eq(rv, UA_STATUSCODE_GOOD);
        UA_ByteString_clear(&nonce);
    }

    /* ---- Thumbprint ---- */
    UA_ByteString thumb;
    UA_ByteString_allocBuffer(&thumb, 20);
    rv = policy.makeCertThumbprint(&policy, &cert, &thumb);
    ck_assert_int_eq(rv, UA_STATUSCODE_GOOD);
    rv = policy.compareCertThumbprint(&policy, &thumb);
    ck_assert_int_eq(rv, UA_STATUSCODE_GOOD);
    /* A different thumbprint must not match */
    thumb.data[0] = (UA_Byte)(thumb.data[0] ^ 0xFF);
    rv = policy.compareCertThumbprint(&policy, &thumb);
    ck_assert_int_ne(rv, UA_STATUSCODE_GOOD);
    UA_ByteString_clear(&thumb);

    policy.deleteChannelContext(&policy, cc);
    policy.clear(&policy);
}

START_TEST(securitypolicy_basic128rsa15) {
    exercisePolicy(UA_SecurityPolicy_Basic128Rsa15);
} END_TEST

START_TEST(securitypolicy_basic256) {
    exercisePolicy(UA_SecurityPolicy_Basic256);
} END_TEST

START_TEST(securitypolicy_basic256sha256) {
    exercisePolicy(UA_SecurityPolicy_Basic256Sha256);
} END_TEST

START_TEST(securitypolicy_aes128sha256rsaoaep) {
    exercisePolicy(UA_SecurityPolicy_Aes128Sha256RsaOaep);
} END_TEST

START_TEST(securitypolicy_aes256sha256rsapss) {
    exercisePolicy(UA_SecurityPolicy_Aes256Sha256RsaPss);
} END_TEST

/* The parameters of the current RSA policies, as the hand-written policies
 * declared them before the generic module. A loopback connection uses the same
 * row on both ends, so these values are invisible to the roundtrip tests. */
typedef struct {
    PolicyInit init;
    const char *policyUri;
    UA_Byte securityLevel;
    const char *asymSigUri;
    const char *certSigUri;
    const char *asymEncUri;
    const char *symEncUri;
    size_t rsaPaddingLength;
    size_t symEncryptionKeyLength;
} RsaPolicyRow;

static const RsaPolicyRow rsaPolicyRows[] = {
    {UA_SecurityPolicy_Basic256Sha256,
     "http://opcfoundation.org/UA/SecurityPolicy#Basic256Sha256", 20,
     "http://www.w3.org/2001/04/xmldsig-more#rsa-sha256",
     "http://www.w3.org/2001/04/xmldsig-more#rsa-sha256",
     "http://www.w3.org/2001/04/xmlenc#rsa-oaep",
     "http://www.w3.org/2001/04/xmlenc#aes256-cbc", 42, 32},
    {UA_SecurityPolicy_Aes128Sha256RsaOaep,
     "http://opcfoundation.org/UA/SecurityPolicy#Aes128_Sha256_RsaOaep", 10,
     "http://www.w3.org/2001/04/xmldsig-more#rsa-sha256",
     "http://www.w3.org/2001/04/xmldsig-more#rsa-sha256",
     "http://www.w3.org/2001/04/xmlenc#rsa-oaep",
     "http://www.w3.org/2001/04/xmlenc#aes128-cbc", 42, 16},
    {UA_SecurityPolicy_Aes256Sha256RsaPss,
     "http://opcfoundation.org/UA/SecurityPolicy#Aes256_Sha256_RsaPss", 30,
     "http://opcfoundation.org/UA/security/rsa-pss-sha2-256",
     "http://www.w3.org/2001/04/xmldsig-more#rsa-sha256", /* not PSS */
     "http://opcfoundation.org/UA/security/rsa-oaep-sha2-256",
     "http://www.w3.org/2001/04/xmlenc#aes256-cbc", 66, 32}
};

static void
assertUri(const UA_String *actual, const char *expected) {
    UA_String e = UA_STRING((char *)(uintptr_t)expected);
    ck_assert_msg(UA_String_equal(actual, &e), "unexpected URI %.*s, expected %s",
                  (int)actual->length, (const char *)actual->data, expected);
}

START_TEST(rsa_policies_declare_their_parameters) {
    const RsaPolicyRow *row = &rsaPolicyRows[_i];
    UA_ByteString cert = makeCert();
    UA_SecurityPolicy policy;
    ck_assert_uint_eq(row->init(&policy, cert, makeKey(), UA_Log_Stdout),
                      UA_STATUSCODE_GOOD);

    assertUri(&policy.policyUri, row->policyUri);
    ck_assert_uint_eq(policy.securityLevel, row->securityLevel);
    ck_assert_uint_eq(policy.policyType, UA_SECURITYPOLICYTYPE_RSA);
    ck_assert_uint_eq(policy.nonceLength, 32);
    ck_assert_uint_eq(policy.secretLength, 0);
    ck_assert(!policy.secureChannelEnhancements);
    assertUri(&policy.asymSignatureAlgorithm.uri, row->asymSigUri);
    assertUri(&policy.certSignatureAlgorithm.uri, row->certSigUri);
    assertUri(&policy.asymEncryptionAlgorithm.uri, row->asymEncUri);
    assertUri(&policy.symSignatureAlgorithm.uri,
              "http://www.w3.org/2000/09/xmldsig#hmac-sha2-256");
    assertUri(&policy.symEncryptionAlgorithm.uri, row->symEncUri);

    /* The sizes, against the 2048-bit test certificate as the remote one */
    void *cc = NULL;
    ck_assert_uint_eq(policy.newChannelContext(&policy, &cert, &cc),
                      UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(policy.asymSignatureAlgorithm.getRemoteSignatureSize(&policy, cc),
                      256);
    ck_assert_uint_eq(policy.asymEncryptionAlgorithm.getRemoteKeyLength(&policy, cc),
                      2048);
    ck_assert_uint_eq(policy.asymEncryptionAlgorithm.getRemotePlainTextBlockSize(&policy, cc),
                      256 - row->rsaPaddingLength);
    ck_assert_uint_eq(policy.symSignatureAlgorithm.getLocalSignatureSize(&policy, cc), 32);
    ck_assert_uint_eq(policy.symSignatureAlgorithm.getLocalKeyLength(&policy, cc), 32);
    ck_assert_uint_eq(policy.symEncryptionAlgorithm.getLocalKeyLength(&policy, cc),
                      row->symEncryptionKeyLength);
    ck_assert_uint_eq(policy.symEncryptionAlgorithm.getRemoteBlockSize(&policy, cc), 16);
    policy.deleteChannelContext(&policy, cc);
    policy.clear(&policy);
} END_TEST

START_TEST(basic128rsa15_reports_distinct_local_and_remote_key_sizes) {
    UA_SecurityPolicy policy;
    UA_StatusCode rv = UA_SecurityPolicy_Basic128Rsa15(
        &policy, makeCert(), makeKey(), UA_Log_Stdout);
    ck_assert_uint_eq(rv, UA_STATUSCODE_GOOD);

    UA_String subject[] = {
        UA_STRING_STATIC("C=DE"),
        UA_STRING_STATIC("O=open62541"),
        UA_STRING_STATIC("CN=Remote3072")
    };
    UA_String subjectAltName[] = {
        UA_STRING_STATIC("DNS:localhost"),
        UA_STRING_STATIC("URI:urn:open62541.test.remote3072")
    };
    UA_KeyValueMap *params = UA_KeyValueMap_new();
    ck_assert_ptr_ne(params, NULL);
    UA_UInt16 keyBits = 3072;
    rv = UA_KeyValueMap_setScalar(
        params, UA_QUALIFIEDNAME(0, "key-size-bits"), &keyBits,
        &UA_TYPES[UA_TYPES_UINT16]);
    ck_assert_uint_eq(rv, UA_STATUSCODE_GOOD);

    UA_ByteString remotePrivateKey = UA_BYTESTRING_NULL;
    UA_ByteString remoteCertificate = UA_BYTESTRING_NULL;
    rv = UA_CreateCertificate(
        UA_Log_Stdout, subject, 3, subjectAltName, 2,
        UA_CERTIFICATEFORMAT_DER, params,
        &remotePrivateKey, &remoteCertificate);
    UA_KeyValueMap_delete(params);
    ck_assert_uint_eq(rv, UA_STATUSCODE_GOOD);

    void *channelContext = NULL;
    rv = policy.newChannelContext(
        &policy, &remoteCertificate, &channelContext);
    ck_assert_uint_eq(rv, UA_STATUSCODE_GOOD);
    size_t localBits = policy.asymEncryptionAlgorithm.getLocalKeyLength(
        &policy, channelContext);
    size_t remoteBits = policy.asymEncryptionAlgorithm.getRemoteKeyLength(
        &policy, channelContext);
    ck_assert_uint_eq(localBits, 2048);
    ck_assert_uint_eq(remoteBits, 3072);

    policy.deleteChannelContext(&policy, channelContext);
    policy.clear(&policy);
    UA_ByteString_clear(&remoteCertificate);
    UA_ByteString_clear(&remotePrivateKey);
} END_TEST

#ifdef UA_ENABLE_MALLOC_SINGLETON

#ifdef UA_ENABLE_ENCRYPTION_OPENSSL
/* Chains the key material over the SecurityTokens */
static UA_StatusCode
initEccNistP256AesGcm(UA_SecurityPolicy *policy, const UA_ByteString certificate,
                      const UA_ByteString privateKey, const UA_Logger *logger) {
    (void)certificate;
    (void)privateKey;
    UA_ByteString eccCertificate = {CERT_P256_DER_LENGTH, CERT_P256_DER_DATA};
    UA_ByteString eccKey = {KEY_P256_DER_LENGTH, KEY_P256_DER_DATA};
    return UA_SecurityPolicy_EccNistP256AesGcm(policy, UA_APPLICATIONTYPE_SERVER,
                                               eccCertificate, eccKey, logger);
}
#endif

static const PolicyInit channelPolicies[] = {
    UA_SecurityPolicy_Basic128Rsa15,
    UA_SecurityPolicy_Basic256,
    UA_SecurityPolicy_Basic256Sha256,
    UA_SecurityPolicy_Aes128Sha256RsaOaep,
    UA_SecurityPolicy_Aes256Sha256RsaPss,
#ifdef UA_ENABLE_ENCRYPTION_OPENSSL
    initEccNistP256AesGcm,
#endif
};

/* Derive the keys of the next SecurityToken outside of the SecureChannel */
static void
trackDerivedKeys(const UA_SecureChannel *channel, UA_KeyDerivationDirection direction) {
    const UA_SecurityPolicy *sp = channel->securityPolicy;
    void *cc = channel->channelContext;
    UA_Byte keys[128];
    UA_Byte accumulator[128] = {0};
    const UA_SecurityPolicyEncryptionAlgorithm *ea = &sp->symEncryptionAlgorithm;
    size_t signingKeyLength =
        sp->symSignatureAlgorithm.getLocalKeyLength(sp, cc);
    size_t encryptingKeyLength = ea->getLocalKeyLength(sp, cc);
    size_t ivLength = ea->getLocalIvLength ?
        ea->getLocalIvLength(sp, cc) : ea->getRemoteBlockSize(sp, cc);
    UA_ByteString derived = {signingKeyLength + encryptingKeyLength + ivLength, keys};
    UA_ByteString ikm = {sp->secretLength, accumulator};
    ck_assert_uint_le(derived.length, sizeof(keys));
    ck_assert_uint_le(ikm.length, sizeof(accumulator));
    if(channel->nextIKM.length > 0)
        memcpy(ikm.data, channel->nextIKM.data, ikm.length);

    ck_assert_uint_eq(sp->generateKey(sp, cc, direction, &channel->localNonce,
                                      &channel->remoteNonce,
                                      channel->enhancedSecurity ? &ikm : NULL,
                                      &derived), UA_STATUSCODE_GOOD);
    if(signingKeyLength > 0)
        addTrackedSecret(keys, signingKeyLength);
    addTrackedSecret(&keys[signingKeyLength], encryptingKeyLength);
    if(channel->enhancedSecurity)
        addTrackedSecret(ikm.data, ikm.length);
}

/* No key of a SecureChannel is left in the released memory */
START_TEST(channel_wipes_secrets) {
    UA_ByteString cert = makeCert();
    UA_SecurityPolicy policy;
    ck_assert_uint_eq(channelPolicies[_i](&policy, cert, makeKey(), UA_Log_Stdout),
                      UA_STATUSCODE_GOOD);

    startTrackingSecrets();
    UA_SecureChannel channel, peer;
    UA_SecureChannel_init(&channel);
    UA_SecureChannel_init(&peer);
    ck_assert_uint_eq(UA_SecureChannel_setSecurityPolicy(
                          &channel, &policy, &policy.localCertificate),
                      UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(UA_SecureChannel_setSecurityPolicy(
                          &peer, &policy, &policy.localCertificate),
                      UA_STATUSCODE_GOOD);

    /* Open the channel and renew it twice */
    for(size_t i = 0; i < 3; i++) {
        ck_assert_uint_eq(UA_SecureChannel_generateLocalNonce(&channel),
                          UA_STATUSCODE_GOOD);
        ck_assert_uint_eq(UA_SecureChannel_generateLocalNonce(&peer),
                          UA_STATUSCODE_GOOD);
        UA_ByteString_clearSecret(&channel.remoteNonce);
        ck_assert_uint_eq(UA_ByteString_copy(&peer.localNonce, &channel.remoteNonce),
                          UA_STATUSCODE_GOOD);

        /* The nonces of the ECC policies are public keys */
        if(policy.policyType == UA_SECURITYPOLICYTYPE_RSA) {
            addTrackedSecret(channel.localNonce.data, channel.localNonce.length);
            addTrackedSecret(channel.remoteNonce.data, channel.remoteNonce.length);
        }
        trackDerivedKeys(&channel, UA_KEYDERIVATION_LOCAL);
        trackDerivedKeys(&channel, UA_KEYDERIVATION_REMOTE);

        ck_assert_uint_eq(UA_SecureChannel_generateLocalKeys(&channel),
                          UA_STATUSCODE_GOOD);
        ck_assert_uint_eq(generateRemoteKeys(&channel), UA_STATUSCODE_GOOD);
    }

    UA_SecureChannel_clear(&channel);
    UA_SecureChannel_clear(&peer);
    size_t released = stopTrackingSecrets();
    policy.clear(&policy);
    ck_assert_uint_eq(released, 0);
} END_TEST

#endif /* UA_ENABLE_MALLOC_SINGLETON */

static Suite *
testSuite_SecurityPolicyCrypto(void) {
    Suite *s = suite_create("SecurityPolicy Crypto");
    TCase *tc = tcase_create("crypto roundtrips");
    tcase_add_test(tc, securitypolicy_basic128rsa15);
    tcase_add_test(tc, securitypolicy_basic256);
    tcase_add_test(tc, securitypolicy_basic256sha256);
    tcase_add_test(tc, securitypolicy_aes128sha256rsaoaep);
    tcase_add_test(tc, securitypolicy_aes256sha256rsapss);
    tcase_add_test(tc,
                   basic128rsa15_reports_distinct_local_and_remote_key_sizes);
    tcase_add_loop_test(tc, rsa_policies_declare_their_parameters, 0,
                        sizeof(rsaPolicyRows) / sizeof(rsaPolicyRows[0]));
#ifdef UA_ENABLE_MALLOC_SINGLETON
    tcase_add_loop_test(tc, channel_wipes_secrets, 0,
                        sizeof(channelPolicies) / sizeof(channelPolicies[0]));
#endif
    suite_add_tcase(s, tc);
    return s;
}

int main(void) {
    Suite *s = testSuite_SecurityPolicyCrypto();
    SRunner *sr = srunner_create(s);
    srunner_set_fork_status(sr, CK_NOFORK);
    srunner_run_all(sr, CK_NORMAL);
    int number_failed = srunner_ntests_failed(sr);
    srunner_free(sr);
    return (number_failed == 0) ? EXIT_SUCCESS : EXIT_FAILURE;
}
