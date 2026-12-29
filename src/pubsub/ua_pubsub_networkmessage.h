/* This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/.
 *
 * Copyright (c) 2017-2018 Fraunhofer IOSB (Author: Tino Bischoff)
 * Copyright (c) 2017-2019 Fraunhofer IOSB (Author: Andreas Ebner)
 * Copyright (c) 2025 Fraunhofer IOSB (Author: Julius Pfrommer)
 * Copyright 2025 (c) o6 Automation GmbH (Author: Julius Pfrommer)
 */

#ifndef UA_PUBSUB_NETWORKMESSAGE_H_
#define UA_PUBSUB_NETWORKMESSAGE_H_

#include <open62541/types.h>
#include <open62541/types_generated.h>
#include <open62541/plugin/securitypolicy.h>
#include <open62541/pubsub.h>

#include "../ua_types_encoding.h"

#ifdef UA_ENABLE_PUBSUB

_UA_BEGIN_DECLS

typedef struct {
    Ctx ctx;
    UA_NetworkMessage_EncodingOptions eo;
    UA_PubSubOffsetTable *ot;
    const UA_Byte *begin; /* The DataSetOffset counts from here */
    const UA_DataSetMessage_EncodingMetaData *oversized; /* Last message replaced by zeros */
} PubSubEncodeCtx;

typedef struct {
    Ctx ctx;
    UA_NetworkMessage_EncodingOptions eo;
    UA_Byte *begin; /* The DataSetOffset counts from here */
    UA_Boolean skipUnmatched; /* ReaderGroup supplies the selected layouts */
    UA_StatusCode dropped; /* First error of a message that was left out */
} PubSubDecodeCtx;

#ifdef UA_ENABLE_JSON_ENCODING
typedef struct {
    CtxJson ctx;
    UA_NetworkMessage_EncodingOptions eo;
} PubSubEncodeJsonCtx;

typedef struct {
    ParseCtx ctx;
    UA_NetworkMessage_EncodingOptions eo;
    UA_Boolean skipUnmatched; /* ReaderGroup supplies the selected layouts */
    UA_Boolean requireWriterId; /* An omitted DataSetWriterId is ambiguous */
    UA_StatusCode dropped; /* First error of a message that was left out */
    cj5_token tokens[UA_JSON_MAXTOKENCOUNT];
} PubSubDecodeJsonCtx;

/* Decode the envelope first so callers can select metadata before decoding
 * Messages, regardless of the order of the JSON object members. */
UA_StatusCode
UA_NetworkMessage_decodeJsonHeaders(PubSubDecodeJsonCtx *ctx,
                                    const UA_ByteString *src, UA_NetworkMessage *nm);

UA_StatusCode
UA_NetworkMessage_decodeJsonPayload(PubSubDecodeJsonCtx *ctx, UA_NetworkMessage *nm);

static UA_INLINE void
PubSubDecodeJsonCtx_clear(PubSubDecodeJsonCtx *ctx) {
    if(ctx->ctx.tokens != ctx->tokens)
        UA_free((void*)(uintptr_t)ctx->ctx.tokens);
}
#endif

/* Keep component-count-dependent encoding metadata off the stack for large
 * groups. Metadata borrows its field arrays, so only this array is freed. */
#define UA_PUBSUB_METADATA_STACK_CAPACITY 16

static UA_INLINE void
freeEncodingMetaData(UA_DataSetMessage_EncodingMetaData *metadata,
                     UA_DataSetMessage_EncodingMetaData *stack) {
    if(metadata != stack)
        UA_free(metadata);
}

/* A selected slot can lack a unique layout. Self-describing messages
 * still decode in that case, whereas RawData requires metadata. */
typedef struct {
    UA_Boolean selected;
    const UA_DataSetMessage_EncodingMetaData *metadata;
} UA_PubSubDecodeSlot;

UA_PubSubDecodeSlot
resolveDecodeSlot(const UA_NetworkMessage_EncodingOptions *eo,
                  const UA_NetworkMessage *nm, size_t index);

const UA_FieldMetaData *
getFieldMetaData(const UA_DataSetMessage_EncodingMetaData *emd,
                 size_t index);

const UA_DataSetMessage_EncodingMetaData *
findEncodingMetaData(const UA_NetworkMessage_EncodingOptions *eo,
                     const UA_NetworkMessage *nm, size_t index);

/******************/
/* DataSetMessage */
/******************/

/* The publisher and the reader offset table must describe the same
 * wire layout. Only absent settings imply defaults. A zero mask is valid. */
static UA_INLINE UA_FieldEncoding
fieldEncoding(UA_DataSetFieldContentMask mask) {
    if(mask & UA_DATASETFIELDCONTENTMASK_RAWDATA)
        return UA_FIELDENCODING_RAWDATA;
    if(mask & (UA_DATASETFIELDCONTENTMASK_SOURCETIMESTAMP |
               UA_DATASETFIELDCONTENTMASK_SERVERTIMESTAMP |
               UA_DATASETFIELDCONTENTMASK_SERVERPICOSECONDS |
               UA_DATASETFIELDCONTENTMASK_SOURCEPICOSECONDS |
               UA_DATASETFIELDCONTENTMASK_STATUSCODE))
        return UA_FIELDENCODING_DATAVALUE;
    return UA_FIELDENCODING_VARIANT;
}

static UA_INLINE void
applyFieldContentMask(UA_DataSetFieldContentMask mask, UA_DataValue *value) {
    if(!(mask & UA_DATASETFIELDCONTENTMASK_STATUSCODE))
        value->hasStatus = false;
    if(!(mask & UA_DATASETFIELDCONTENTMASK_SOURCETIMESTAMP))
        value->hasSourceTimestamp = false;
    if(!(mask & UA_DATASETFIELDCONTENTMASK_SOURCEPICOSECONDS))
        value->hasSourcePicoseconds = false;
    if(!(mask & UA_DATASETFIELDCONTENTMASK_SERVERTIMESTAMP))
        value->hasServerTimestamp = false;
    if(!(mask & UA_DATASETFIELDCONTENTMASK_SERVERPICOSECONDS))
        value->hasServerPicoseconds = false;
}

static UA_INLINE void
prepareUadpHeader(UA_DataSetMessageHeader *header, UA_UInt32 mask) {
    header->configVersionMajorVersionEnabled =
        (mask & UA_UADPDATASETMESSAGECONTENTMASK_MAJORVERSION) != 0;
    header->configVersionMinorVersionEnabled =
        (mask & UA_UADPDATASETMESSAGECONTENTMASK_MINORVERSION) != 0;
    header->dataSetMessageSequenceNrEnabled =
        (mask & UA_UADPDATASETMESSAGECONTENTMASK_SEQUENCENUMBER) != 0;
    header->timestampEnabled = (mask & UA_UADPDATASETMESSAGECONTENTMASK_TIMESTAMP) != 0;
    header->statusEnabled = (mask & UA_UADPDATASETMESSAGECONTENTMASK_STATUS) != 0;
    /* The clock has 100 ns resolution, so the remainder is zero. */
    header->picoSecondsIncluded = header->timestampEnabled &&
        (mask & UA_UADPDATASETMESSAGECONTENTMASK_PICOSECONDS) != 0;
}

UA_Boolean
UA_DataSetMessageHeader_DataSetFlags2Enabled(const UA_DataSetMessageHeader *src);

UA_StatusCode
UA_DataSetMessageHeader_encodeBinary(PubSubEncodeCtx *ctx,
                                     const UA_DataSetMessageHeader *src);

UA_StatusCode
UA_DataSetMessageHeader_decodeBinary(PubSubDecodeCtx *ctx,
                                     UA_DataSetMessageHeader *dst);

UA_StatusCode
UA_DataSetMessage_encodeBinary(PubSubEncodeCtx *ctx,
                               const UA_DataSetMessage_EncodingMetaData *emd,
                               const UA_DataSetMessage *src);

UA_StatusCode
UA_DataSetMessage_decodeBinary(PubSubDecodeCtx *ctx,
                               const UA_DataSetMessage_EncodingMetaData *em,
                               UA_DataSetMessage *dsm,
                               size_t dsmSize);

size_t
UA_DataSetMessage_calcSizeBinary(PubSubEncodeCtx *ctx,
                                 const UA_DataSetMessage_EncodingMetaData *em,
                                 const UA_DataSetMessage *src);

/******************/
/* NetworkMessage */
/******************/

UA_StatusCode
UA_NetworkMessage_calcSizeBinaryInternal(PubSubEncodeCtx *ctx,
                                         const UA_NetworkMessage *src, size_t *size);

UA_StatusCode
UA_NetworkMessage_encodeHeaders(PubSubEncodeCtx *ctx,
                                const UA_NetworkMessage *src);

UA_StatusCode
UA_NetworkMessage_encodePayload(PubSubEncodeCtx *ctx,
                                const UA_NetworkMessage *src);

UA_StatusCode
UA_NetworkMessage_encodeFooters(PubSubEncodeCtx *ctx,
                                const UA_NetworkMessage *src);

UA_StatusCode
UA_NetworkMessage_decodeHeaders(PubSubDecodeCtx *ctx,
                                UA_NetworkMessage *dst);

UA_StatusCode
UA_NetworkMessage_decodePayload(PubSubDecodeCtx *ctx,
                                UA_NetworkMessage *dst);

UA_StatusCode
UA_NetworkMessage_decodeFooters(PubSubDecodeCtx *ctx,
                                UA_NetworkMessage *dst);

UA_StatusCode
UA_NetworkMessage_makeSyntheticPayloadHeader(const UA_NetworkMessage_EncodingOptions *eo,
                                             UA_NetworkMessage *dst);

UA_StatusCode
UA_NetworkMessage_encodeBinaryWithEncryptStart(PubSubEncodeCtx *ctx,
                                               const UA_NetworkMessage *src,
                                               UA_Byte **dataToEncryptStart);

UA_StatusCode
UA_NetworkMessage_signEncrypt(UA_NetworkMessage *nm,
                              UA_MessageSecurityMode securityMode,
                              UA_PubSubSecurityPolicy *policy,
                              void *policyContext,
                              UA_Byte *messageStart,
                              UA_Byte *encryptStart,
                              UA_Byte *sigStart);

#ifdef UA_ENABLE_JSON_ENCODING
UA_StatusCode
UA_NetworkMessage_encodeJsonInternal(PubSubEncodeJsonCtx *ctx,
                                     const UA_NetworkMessage *src);
#endif

_UA_END_DECLS

#endif /* UA_ENABLE_PUBSUB */

#endif /* UA_PUBSUB_NETWORKMESSAGE_H_ */
