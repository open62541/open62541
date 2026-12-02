/* This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/. */

#ifndef UA_PUBSUB_TPM_NONCE_H_
#define UA_PUBSUB_TPM_NONCE_H_

#include <open62541/types.h>

#include <string.h>

#define UA_PUBSUB_TPM_KEY_NONCE_LENGTH 4
#define UA_PUBSUB_TPM_MESSAGE_NONCE_LENGTH 8

typedef struct {
    UA_Byte keyNonce[UA_PUBSUB_TPM_KEY_NONCE_LENGTH];
    UA_Byte messageNonce[UA_PUBSUB_TPM_MESSAGE_NONCE_LENGTH];
} UA_PubSubTpmNonceState;

static inline UA_StatusCode
UA_PubSubTpmNonceState_setMessageNonce(UA_PubSubTpmNonceState *state,
                                       const UA_ByteString *nonce) {
    if(!state || !nonce ||
       nonce->length != UA_PUBSUB_TPM_MESSAGE_NONCE_LENGTH)
        return UA_STATUSCODE_BADSECURITYCHECKSFAILED;
    memcpy(state->messageNonce, nonce->data, nonce->length);
    return UA_STATUSCODE_GOOD;
}

static inline void
UA_PubSubTpmNonceState_setKeyNonce(UA_PubSubTpmNonceState *state,
                                   const UA_ByteString *nonce) {
    memcpy(state->keyNonce, nonce->data, UA_PUBSUB_TPM_KEY_NONCE_LENGTH);
}

static inline void
UA_PubSubTpmNonceState_buildCounterBlock(
    const UA_PubSubTpmNonceState *state, UA_Byte counterBlock[16]) {
    memcpy(counterBlock, state->keyNonce, UA_PUBSUB_TPM_KEY_NONCE_LENGTH);
    memcpy(counterBlock + UA_PUBSUB_TPM_KEY_NONCE_LENGTH,
           state->messageNonce, UA_PUBSUB_TPM_MESSAGE_NONCE_LENGTH);
    memset(counterBlock + UA_PUBSUB_TPM_KEY_NONCE_LENGTH +
           UA_PUBSUB_TPM_MESSAGE_NONCE_LENGTH, 0, 4);
}

#endif /* UA_PUBSUB_TPM_NONCE_H_ */
