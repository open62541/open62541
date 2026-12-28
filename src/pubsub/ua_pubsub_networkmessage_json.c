/* This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/.
 *
 * Copyright (c) 2019 Fraunhofer IOSB (Author: Lukas Meling)
 *    Copyright 2026 (c) o6 Automation GmbH (Author: Julius Pfrommer)
 */

#include <open62541/types.h>
#include <open62541/server_pubsub.h>

#include "ua_pubsub_networkmessage.h"
#include "../util/ua_util_internal.h"

/* JSON keys for the NetworkMessage */
static const char * UA_DECODEKEY_MESSAGES = "Messages";
static const char * UA_DECODEKEY_MESSAGETYPE = "MessageType";
static const char * UA_DECODEKEY_MESSAGEID = "MessageId";
static const char * UA_DECODEKEY_PUBLISHERID = "PublisherId";
static const char * UA_DECODEKEY_DATASETCLASSID = "DataSetClassId";

/* JSON keys for the DataSetMessage */
static const char * UA_DECODEKEY_DATASETWRITERID = "DataSetWriterId";
static const char * UA_DECODEKEY_SEQUENCENUMBER = "SequenceNumber";
static const char * UA_DECODEKEY_METADATAVERSION = "MetaDataVersion";
static const char * UA_DECODEKEY_TIMESTAMP = "Timestamp";
static const char * UA_DECODEKEY_DSM_STATUS = "Status";
static const char * UA_DECODEKEY_PAYLOAD = "Payload";

/* -- json encoding/decoding -- */
static UA_StatusCode writeJsonKey_UA_String(CtxJson *ctx, const UA_String *in) {
    char stackOut[256];
    char *out = stackOut;
    if(in->length >= sizeof(stackOut)) {
        if(in->length == SIZE_MAX)
            return UA_STATUSCODE_BADOUTOFMEMORY;
        out = (char*)UA_malloc(in->length + 1);
        if(!out)
            return UA_STATUSCODE_BADOUTOFMEMORY;
    }
    if(in->length)
        memcpy(out, in->data, in->length);
    out[in->length] = 0;
    UA_StatusCode res = writeJsonKey(ctx, out);
    if(out != stackOut)
        UA_free(out);
    return res;
}

static UA_StatusCode
UA_DataSetMessage_encodeJson_internal(CtxJson *ctx,
                                      const UA_DataSetMessage_EncodingMetaData *emd,
                                      const UA_DataSetMessage *src) {
    status rv = writeJsonObjStart(ctx);

    /* DataSetWriterId */
    rv |= writeJsonObjElm(ctx, UA_DECODEKEY_DATASETWRITERID,
                          &emd->dataSetWriterId, &UA_TYPES[UA_TYPES_UINT16]);
    if(rv != UA_STATUSCODE_GOOD)
        return rv;

    /* TODO: Encode DataSetWriterName */

    /* TODO: Encode PublisherId (omitted if in the NetworkMessage header) */

    /* TODO: Encode WriterGroupName (omitted if in the NetworkMessage header) */

    /* DataSetMessageSequenceNr */
    if(src->header.dataSetMessageSequenceNrEnabled) {
        UA_UInt32 sequenceNumber = src->header.dataSetMessageSequenceNr;
        rv |= writeJsonObjElm(ctx, UA_DECODEKEY_SEQUENCENUMBER,
                              &sequenceNumber,
                              &UA_TYPES[UA_TYPES_UINT32]);
        if(rv != UA_STATUSCODE_GOOD)
            return rv;
    }

    /* MetaDataVersion */
    if(src->header.configVersionMajorVersionEnabled ||
       src->header.configVersionMinorVersionEnabled) {
        UA_ConfigurationVersionDataType cvd;
        cvd.majorVersion = src->header.configVersionMajorVersion;
        cvd.minorVersion = src->header.configVersionMinorVersion;
        rv |= writeJsonObjElm(ctx, UA_DECODEKEY_METADATAVERSION, &cvd,
                              &UA_TYPES[UA_TYPES_CONFIGURATIONVERSIONDATATYPE]);
        if(rv != UA_STATUSCODE_GOOD)
            return rv;
    }

    /* TODO: MinorVersion (omitted if the MetaDataVersion is sent) */

    /* Timestamp */
    if(src->header.timestampEnabled) {
        rv |= writeJsonObjElm(ctx, UA_DECODEKEY_TIMESTAMP, &src->header.timestamp,
                              &UA_TYPES[UA_TYPES_DATETIME]);
        if(rv != UA_STATUSCODE_GOOD)
            return rv;
    }

    /* Status */
    if(src->header.statusEnabled) {
        UA_StatusCode statusCode = src->header.status;
        rv |= writeJsonObjElm(ctx, UA_DECODEKEY_DSM_STATUS,
                              &statusCode, &UA_TYPES[UA_TYPES_STATUSCODE]);
        if(rv != UA_STATUSCODE_GOOD)
            return rv;
    }

    /* A JSON keep-alive has no Payload member (Part 14, 7.2.5.4.1). */
    if(src->header.dataSetMessageType == UA_DATASETMESSAGE_KEEPALIVE) {
        UA_String s = UA_STRING("ua-keepalive");
        rv |= writeJsonObjElm(ctx, UA_DECODEKEY_MESSAGETYPE, &s, &UA_TYPES[UA_TYPES_STRING]);
        return rv | writeJsonObjEnd(ctx);
    }

    /* MessageType */
    if(src->header.dataSetMessageType == UA_DATASETMESSAGE_DATAKEYFRAME) {
        UA_String s = UA_STRING("ua-keyframe");
        rv |= writeJsonObjElm(ctx, UA_DECODEKEY_MESSAGETYPE,
                              &s, &UA_TYPES[UA_TYPES_STRING]);
    } else {
        /* TODO: Support other message types */
        return UA_STATUSCODE_BADNOTSUPPORTED;
    }

    rv |= writeJsonKey(ctx, UA_DECODEKEY_PAYLOAD);
    rv |= writeJsonObjStart(ctx);

    if(src->header.fieldEncoding == UA_FIELDENCODING_VARIANT) {
        /* Variant */
        for(UA_UInt16 i = 0; i < src->fieldCount; i++) {
            const UA_FieldMetaData *fmd = getFieldMetaData(emd, i);
            if(fmd)
                rv |= writeJsonKey_UA_String(ctx, &fmd->name);
            else
                rv |= writeJsonKey(ctx, "");
            rv |= encodeJsonJumpTable[UA_DATATYPEKIND_VARIANT]
                (ctx, &src->data.keyFrameFields[i].value, NULL);
            if(rv != UA_STATUSCODE_GOOD)
                return rv;
        }
    } else if(src->header.fieldEncoding == UA_FIELDENCODING_DATAVALUE) {
        /* DataValue */
        for(UA_UInt16 i = 0; i < src->fieldCount; i++) {
            const UA_FieldMetaData *fmd = getFieldMetaData(emd, i);
            if(fmd)
                rv |= writeJsonKey_UA_String(ctx, &fmd->name);
            else
                rv |= writeJsonKey(ctx, "");
            rv |= encodeJsonJumpTable[UA_DATATYPEKIND_DATAVALUE]
                (ctx, &src->data.keyFrameFields[i], NULL);
            if(rv != UA_STATUSCODE_GOOD)
                return rv;
        }
    } else {
        /* RawData */
        return UA_STATUSCODE_BADNOTIMPLEMENTED;
    }
    rv |= writeJsonObjEnd(ctx); /* Payload */
    rv |= writeJsonObjEnd(ctx); /* DataSetMessage */
    return rv;
}

UA_StatusCode
UA_NetworkMessage_encodeJsonInternal(PubSubEncodeJsonCtx *ctx,
                                     const UA_NetworkMessage *src) {
    /* currently only ua-data is supported, no discovery message implemented */
    if(src->networkMessageType != UA_NETWORKMESSAGE_DATASET)
        return UA_STATUSCODE_BADNOTIMPLEMENTED;

    status rv = writeJsonObjStart(&ctx->ctx);

    /* Table 91 – JSON NetworkMessage Definition
     * MessageId | String | A globally unique identifier for the message.
     * This value is mandatory. But we don't check uniqueness in the
     * encoding layer. */
    rv |= writeJsonObjElm(&ctx->ctx, UA_DECODEKEY_MESSAGEID,
                          &src->messageId, &UA_TYPES[UA_TYPES_STRING]);

    /* MessageType */
    UA_String s = UA_STRING("ua-data");
    rv |= writeJsonObjElm(&ctx->ctx, UA_DECODEKEY_MESSAGETYPE,
                          &s, &UA_TYPES[UA_TYPES_STRING]);

    /* Part 14 encodes PublisherId as a JSON string. Encode string identifiers
     * directly and convert numeric identifiers to their character form. */
    if(src->publisherIdEnabled) {
        rv |= writeJsonKey(&ctx->ctx, UA_DECODEKEY_PUBLISHERID);
        if(src->publisherId.idType == UA_PUBLISHERIDTYPE_STRING) {
            rv |= encodeJsonJumpTable[UA_DATATYPEKIND_STRING]
                (&ctx->ctx, &src->publisherId.id.string, NULL);
        } else {
            /* Encode numeric types as a JSON string */
            UA_Byte buf[64];
            UA_ByteString bs = {sizeof(buf), buf};
            UA_Variant v;
            UA_PublisherId_toVariant(&src->publisherId, &v);
            rv |= UA_encodeJson(v.data, v.type, &bs, NULL);
            if(rv == UA_STATUSCODE_GOOD) {
                UA_String s;
                s.data = bs.data;
                s.length = bs.length;
                /* The reversible JSON encoder already quotes UInt64 values.
                 * PublisherId itself is then written as a JSON string, so
                 * remove that one pair of quotes to avoid double encoding. */
                if(s.length >= 2 && s.data[0] == '"' &&
                   s.data[s.length - 1] == '"') {
                    s.data++;
                    s.length -= 2;
                }
                rv |= encodeJsonJumpTable[UA_DATATYPEKIND_STRING](&ctx->ctx, &s, NULL);
            }
        }
    }
    if(rv != UA_STATUSCODE_GOOD)
        return rv;

    /* TODO: Encode WriterGroupName */

    /* DataSetClassId */
    if(src->dataSetClassIdEnabled) {
        rv |= writeJsonObjElm(&ctx->ctx, UA_DECODEKEY_DATASETCLASSID,
                              &src->dataSetClassId, &UA_TYPES[UA_TYPES_GUID]);
        if(rv != UA_STATUSCODE_GOOD)
            return rv;
    }

    /* Encode Messages as a single object or an array. The single-object
     * layout requires exactly one DataSetMessage. */
    size_t count = src->messageCount;
    if(src->jsonSingleDataSetMessage && count != 1)
        return UA_STATUSCODE_BADENCODINGERROR;
    if(count > 0) {
        rv |= writeJsonKey(&ctx->ctx, UA_DECODEKEY_MESSAGES);
        if(!src->jsonSingleDataSetMessage)
            rv |= writeJsonArrStart(&ctx->ctx); /* start array */
        const UA_DataSetMessage *dsm = src->payload.dataSetMessages;
        for(size_t i = 0; i < count; i++) {
            const UA_DataSetMessage_EncodingMetaData *emd =
                findEncodingMetaData(&ctx->eo, src, i);
            if(!src->jsonSingleDataSetMessage)
                rv |= writeJsonBeforeElement(&ctx->ctx, true);
            rv |= UA_DataSetMessage_encodeJson_internal(&ctx->ctx, emd, &dsm[i]);
            if(rv != UA_STATUSCODE_GOOD)
                return rv;
            /* comma is needed if more dsm are present */
            ctx->ctx.commaNeeded[ctx->ctx.depth] = true;
        }

        if(!src->jsonSingleDataSetMessage)
            rv |= writeJsonArrEnd(&ctx->ctx, NULL); /* end array */
    }

    rv |= writeJsonObjEnd(&ctx->ctx);
    return rv;
}

UA_StatusCode
UA_NetworkMessage_encodeJson(const UA_NetworkMessage *src,
                             UA_ByteString *outBuf,
                             const UA_NetworkMessage_EncodingOptions *eo,
                             const UA_EncodeJsonOptions *jo) {
    UA_Boolean alloced = (outBuf->length == 0);
    UA_StatusCode ret = UA_STATUSCODE_GOOD;
    if(alloced) {
        size_t length = UA_NetworkMessage_calcSizeJson(src, eo, jo);
        if(length == 0)
            return UA_STATUSCODE_BADENCODINGERROR;
        ret = UA_ByteString_allocBuffer(outBuf, length);
        if(ret != UA_STATUSCODE_GOOD)
            return ret;
    }

    /* Set up the context */
    PubSubEncodeJsonCtx ctx;
    memset(&ctx, 0, sizeof(ctx));
    ctx.ctx.pos = outBuf->data;
    ctx.ctx.end = outBuf->data + outBuf->length;
    ctx.ctx.calcOnly = false;
    if(eo)
        ctx.eo = *eo;
    if(jo) {
        ctx.ctx.namespaceMapping = jo->namespaceMapping;
        ctx.ctx.serverUrisSize = jo->serverUrisSize;
        ctx.ctx.serverUris = jo->serverUris;
        ctx.ctx.useCompactEncoding = jo->useCompactEncoding;
        ctx.ctx.prettyPrint = jo->prettyPrint;
        ctx.ctx.unquotedKeys = jo->unquotedKeys;
    }

    ret = UA_NetworkMessage_encodeJsonInternal(&ctx, src);

    /* In case the buffer was supplied externally and is longer than the encoded
     * string */
    if(UA_LIKELY(ret == UA_STATUSCODE_GOOD))
        outBuf->length = (size_t)((uintptr_t)ctx.ctx.pos - (uintptr_t)outBuf->data);

    if(alloced && ret != UA_STATUSCODE_GOOD)
        UA_String_clear(outBuf);
    return ret;
}

size_t
UA_NetworkMessage_calcSizeJson(const UA_NetworkMessage *src,
                               const UA_NetworkMessage_EncodingOptions *eo,
                               const UA_EncodeJsonOptions *jo) {
    /* Set up the context */
    PubSubEncodeJsonCtx ctx;
    memset(&ctx, 0, sizeof(ctx));
    ctx.ctx.pos = (UA_Byte*)0x01;
    ctx.ctx.end = (const UA_Byte*)(uintptr_t)SIZE_MAX;
    ctx.ctx.calcOnly = true;
    if(eo)
        ctx.eo = *eo;
    if(jo) {
        ctx.ctx.namespaceMapping = jo->namespaceMapping;
        ctx.ctx.serverUrisSize = jo->serverUrisSize;
        ctx.ctx.serverUris = jo->serverUris;
        ctx.ctx.useCompactEncoding = jo->useCompactEncoding;
        ctx.ctx.prettyPrint = jo->prettyPrint;
        ctx.ctx.unquotedKeys = jo->unquotedKeys;
    }

    status ret = UA_NetworkMessage_encodeJsonInternal(&ctx, src);
    if(ret != UA_STATUSCODE_GOOD)
        return 0;

    return (size_t)ctx.ctx.pos - 1u;
}

/* decode json */
static status
MetaDataVersion_decodeJsonInternal(ParseCtx *ctx, void* cvd, const UA_DataType *_) {
    return decodeJsonJumpTable[UA_DATATYPEKIND_STRUCTURE]
        (ctx, cvd, &UA_TYPES[UA_TYPES_CONFIGURATIONVERSIONDATATYPE]);
}

/* Accept the reversible StatusCode object and the raw UInt32 form. */
static status
StatusCode_decodeJsonInternal(ParseCtx *ctx, void *statusCode,
                              const UA_DataType *_) {
    if(currentTokenType(ctx) == CJ5_TOKEN_NUMBER)
        return decodeJsonJumpTable[UA_DATATYPEKIND_UINT32]
            (ctx, statusCode, &UA_TYPES[UA_TYPES_UINT32]);
    return decodeJsonJumpTable[UA_DATATYPEKIND_STATUSCODE]
        (ctx, statusCode, &UA_TYPES[UA_TYPES_STATUSCODE]);
}

static size_t
decodingFieldIndex(const UA_DataSetMessage_EncodingMetaData *emd,
                   UA_String name, size_t origIndex) {
    if(!emd)
        return origIndex;
    for(size_t i = 0; i < emd->fieldsSize; i++) {
        if(UA_String_equal(&name, &emd->fields[i].name))
            return i;
    }
    return emd->fieldsSize;
}

static status
decodeRawFieldElement(ParseCtx *ctx, void *dst, const UA_DataType *type) {
    if(type->typeKind == UA_DATATYPEKIND_LOCALIZEDTEXT &&
       currentTokenType(ctx) == CJ5_TOKEN_STRING)
        return decodeJsonJumpTable[UA_DATATYPEKIND_STRING]
            (ctx, &((UA_LocalizedText*)dst)->text, &UA_TYPES[UA_TYPES_STRING]);
    return decodeJsonJumpTable[type->typeKind](ctx, dst, type);
}

static status
decodeRawDataSetField(ParseCtx *ctx, UA_DataValue *dst,
                      const UA_FieldMetaData *field, const UA_DataType *type) {
    UA_Boolean array = currentTokenType(ctx) == CJ5_TOKEN_ARRAY;
    if((array && field->valueRank == UA_VALUERANK_SCALAR) ||
       (!array && field->valueRank >= UA_VALUERANK_ONE_OR_MORE_DIMENSIONS))
        return UA_STATUSCODE_BADDECODINGERROR;
    size_t length = array ? (size_t)ctx->tokens[ctx->index++].size : 1;
    void *data = UA_Array_new(length, type);
    if(!data)
        return UA_STATUSCODE_BADOUTOFMEMORY;
    if(array)
        UA_Variant_setArray(&dst->value, data, length, type);
    else
        UA_Variant_setScalar(&dst->value, data, type);
    dst->hasValue = true;
    for(size_t i = 0; i < length; i++) {
        status ret = decodeRawFieldElement(ctx, (UA_Byte*)data + i * type->memSize, type);
        UA_CHECK_STATUS(ret, return ret);
    }
    return UA_STATUSCODE_GOOD;
}

typedef struct {
    UA_DataValue *value;
    const UA_FieldMetaData *field;
    const UA_DataType *type;
} DataSetFieldValue;

static status
DataSetFieldValue_decodeJson(ParseCtx *ctx, void *dst, const UA_DataType *_) {
    DataSetFieldValue *fieldValue = (DataSetFieldValue*)dst;
    if(currentTokenType(ctx) == CJ5_TOKEN_NULL) {
        ctx->index++;
        return UA_STATUSCODE_GOOD;
    }
    return decodeRawDataSetField(ctx, fieldValue->value,
                                 fieldValue->field, fieldValue->type);
}

static status
decodeVerboseDataSetField(ParseCtx *ctx, UA_DataValue *dst,
                          const UA_FieldMetaData *field, const UA_DataType *type) {
    DataSetFieldValue fieldValue = {dst, field, type};
    DecodeEntry entries[6] = {
        {"Value", &fieldValue, DataSetFieldValue_decodeJson, false, NULL},
        {"Status", &dst->status, StatusCode_decodeJsonInternal, false, NULL},
        {"SourceTimestamp", &dst->sourceTimestamp, NULL, false, &UA_TYPES[UA_TYPES_DATETIME]},
        {"SourcePicoseconds", &dst->sourcePicoseconds, NULL, false, &UA_TYPES[UA_TYPES_UINT16]},
        {"ServerTimestamp", &dst->serverTimestamp, NULL, false, &UA_TYPES[UA_TYPES_DATETIME]},
        {"ServerPicoseconds", &dst->serverPicoseconds, NULL, false, &UA_TYPES[UA_TYPES_UINT16]}
    };
    status ret = decodeFields(ctx, entries, 6);
    dst->hasStatus = entries[1].found;
    dst->hasSourceTimestamp = entries[2].found;
    dst->hasSourcePicoseconds = entries[3].found;
    dst->hasServerTimestamp = entries[4].found;
    dst->hasServerPicoseconds = entries[5].found;
    return ret;
}

static UA_Boolean
isVerboseDataValue(ParseCtx *ctx, const UA_DataType *type) {
    if(currentTokenType(ctx) != CJ5_TOKEN_OBJECT)
        return false;

    /* A structure may itself have a member called Value. The other
     * DataValue members identify the wrapper regardless of field type. */
    UA_Boolean structure = (type->typeKind == UA_DATATYPEKIND_STRUCTURE ||
                            type->typeKind == UA_DATATYPEKIND_OPTSTRUCT ||
                            type->typeKind == UA_DATATYPEKIND_UNION);
    static const char *const members[] = {
        "Value", "Status", "SourceTimestamp", "SourcePicoseconds",
        "ServerTimestamp", "ServerPicoseconds"
    };
    size_t valueIndex;
    for(size_t i = structure ? 1 : 0; i < sizeof(members) / sizeof(members[0]); i++) {
        if(lookAheadForKey(ctx, members[i], &valueIndex) == UA_STATUSCODE_GOOD)
            return true;
    }
    return false;
}

static status
decodeDataSetField(ParseCtx *ctx, UA_DataValue *dst, const UA_FieldMetaData *field) {
    if(!field || (!field->builtInType && UA_NodeId_isNull(&field->dataType)) ||
       currentTokenType(ctx) == CJ5_TOKEN_NULL)
        return decodeJsonJumpTable[UA_DATATYPEKIND_DATAVALUE](ctx, dst, NULL);

    if(currentTokenType(ctx) == CJ5_TOKEN_OBJECT) {
        size_t typeIndex;
        /* Preserve empty and reversible DataValues without relying on metadata. */
        if(ctx->tokens[ctx->index].size == 0 ||
           lookAheadForKey(ctx, "UaType", &typeIndex) == UA_STATUSCODE_GOOD)
            return decodeJsonJumpTable[UA_DATATYPEKIND_DATAVALUE](ctx, dst, NULL);
    }

    const UA_DataType *type = UA_findDataTypeWithCustom(&field->dataType, ctx->customTypes);
    if(!type && field->builtInType > 0 && field->builtInType <= 25) {
        UA_NodeId typeId = UA_NODEID_NUMERIC(0, field->builtInType);
        type = UA_findDataType(&typeId);
    }
    if(!type)
        return UA_STATUSCODE_BADNOTSUPPORTED;
    if(field->valueRank > 1)
        return UA_STATUSCODE_BADNOTSUPPORTED;

    if(isVerboseDataValue(ctx, type))
        return decodeVerboseDataSetField(ctx, dst, field, type);
    return decodeRawDataSetField(ctx, dst, field, type);
}

struct PayloadData {
    const UA_DataSetMessage_EncodingMetaData *metadata;
    UA_NetworkMessage *nm;
    size_t dsmIndex;
};

static status
DataSetPayload_decodeJsonInternal(ParseCtx *ctx_, void *data, const UA_DataType *_) {
    PubSubDecodeJsonCtx *ctx = (PubSubDecodeJsonCtx*)ctx_;
    struct PayloadData *pd = (struct PayloadData*)data;
    UA_NetworkMessage *nm = pd->nm;
    UA_DataSetMessage *dsm = &nm->payload.dataSetMessages[pd->dsmIndex];

    dsm->header.dataSetMessageValid = true;

    if(currentTokenType(&ctx->ctx) == CJ5_TOKEN_NULL) {
        ctx->ctx.index++;
        return UA_STATUSCODE_GOOD;
    }

    if(currentTokenType(&ctx->ctx) != CJ5_TOKEN_OBJECT)
        return UA_STATUSCODE_BADDECODINGERROR;

    /* The number of key-value pairs */
    UA_assert(ctx->ctx.tokens[ctx->ctx.index].size % 2 == 0);
    size_t length = (size_t)(ctx->ctx.tokens[ctx->ctx.index].size) / 2;

    if(length > UA_UINT16_MAX)
        return UA_STATUSCODE_BADDECODINGERROR;

    const UA_DataSetMessage_EncodingMetaData *emd = pd->metadata;
    /* A wildcard with no field descriptions can still consume a
     * self-describing key frame in payload order. */
    UA_Boolean wildcard = emd && emd->dataSetWriterId == 0 &&
        nm->dataSetWriterIds[pd->dsmIndex] != 0;
    if(wildcard && !emd->fieldsSize)
        emd = NULL;
    size_t fieldsSize = emd ? emd->fieldsSize : length;
    if(fieldsSize > UA_UINT16_MAX || length > fieldsSize)
        return UA_STATUSCODE_BADDECODINGERROR;
    UA_Boolean delta = dsm->header.dataSetMessageType == UA_DATASETMESSAGE_DATADELTAFRAME;
    if((delta && !emd) || (!delta && length != fieldsSize))
        return UA_STATUSCODE_BADDECODINGERROR;
    if(delta) {
        dsm->data.deltaFrameFields = (UA_DataSetMessage_DeltaFrameField*)
            UA_calloc(length, sizeof(UA_DataSetMessage_DeltaFrameField));
        if(length && !dsm->data.deltaFrameFields)
            return UA_STATUSCODE_BADOUTOFMEMORY;
    } else {
        dsm->data.keyFrameFields = (UA_DataValue*)UA_Array_new(length, &UA_TYPES[UA_TYPES_DATAVALUE]);
        if(!dsm->data.keyFrameFields)
            return UA_STATUSCODE_BADOUTOFMEMORY;
    }
    dsm->fieldCount = (UA_UInt16)length;

    /* Iterate over the key/value pairs in the object. Keys are stored in fieldnames. */
    UA_Boolean stackSeen[64] = {false};
    UA_Boolean *seen = stackSeen;
    if(fieldsSize > sizeof(stackSeen) / sizeof(stackSeen[0])) {
        seen = (UA_Boolean*)UA_calloc(fieldsSize, sizeof(UA_Boolean));
        if(!seen)
            return UA_STATUSCODE_BADOUTOFMEMORY;
    }
    ctx->ctx.index++; /* Go to the first key */
    status ret = UA_STATUSCODE_GOOD;
    for(size_t i = 0; i < length; ++i) {
        UA_assert(currentTokenType(&ctx->ctx) == CJ5_TOKEN_STRING);
        UA_String fieldName = UA_STRING_NULL;
        ret = decodeJsonJumpTable[UA_DATATYPEKIND_STRING](&ctx->ctx, &fieldName, NULL);
        if(ret != UA_STATUSCODE_GOOD)
            break;

        size_t index = decodingFieldIndex(emd, fieldName, i);
        if(index == fieldsSize && wildcard && emd && !emd->fields[i].name.length)
            index = i; /* Unnamed fields retain their positional mapping */
        if(index >= fieldsSize || seen[index]) {
            UA_String_clear(&fieldName);
            ret = UA_STATUSCODE_BADDECODINGERROR;
            break;
        }
        seen[index] = true;
        UA_String_clear(&fieldName);
        UA_DataValue *value;
        if(delta) {
            dsm->data.deltaFrameFields[i].index = (UA_UInt16)index;
            value = &dsm->data.deltaFrameFields[i].value;
        } else {
            value = &dsm->data.keyFrameFields[index];
        }
        ret = decodeDataSetField(&ctx->ctx, value, emd ? &emd->fields[index] : NULL);
        if(ret != UA_STATUSCODE_GOOD)
            break;
    }

    if(seen != stackSeen)
        UA_free(seen);
    return ret;
}

static status
DatasetMessage_Payload_decodeJsonInternal(PubSubDecodeJsonCtx *ctx, UA_NetworkMessage *nm,
                                          size_t dsmIndex) {
    UA_DataSetMessage *dsm = &nm->payload.dataSetMessages[dsmIndex];
    UA_ConfigurationVersionDataType cvd = {0};
    struct PayloadData pd;
    pd.nm = nm;
    pd.dsmIndex = dsmIndex;

    /* The payload needs its metadata even when the writer id follows it. */
    if(currentTokenType(&ctx->ctx) != CJ5_TOKEN_OBJECT)
        return UA_STATUSCODE_BADDECODINGERROR;
    size_t writerIndex;
    status ret = lookAheadForKey(&ctx->ctx, UA_DECODEKEY_DATASETWRITERID, &writerIndex);
    size_t objectIndex = ctx->ctx.index;
    if(ret == UA_STATUSCODE_GOOD) {
        ctx->ctx.index = writerIndex;
        ret = decodeJsonJumpTable[UA_DATATYPEKIND_UINT16]
            (&ctx->ctx, &nm->dataSetWriterIds[dsmIndex], &UA_TYPES[UA_TYPES_UINT16]);
        ctx->ctx.index = objectIndex;
        UA_CHECK_STATUS(ret, return ret);
    } else {
        /* An omitted writer id is unambiguous only for one message and reader. */
        if(ctx->requireWriterId || nm->messageCount != 1 || ctx->eo.metaDataSize != 1)
            return UA_STATUSCODE_BADDECODINGERROR;
        nm->dataSetWriterIds[dsmIndex] = ctx->eo.metaData[0].dataSetWriterId;
    }

    UA_PubSubDecodeSlot slot = resolveDecodeSlot(&ctx->eo, nm, dsmIndex);
    if(ctx->skipUnmatched && !slot.selected) {
        skipObject(&ctx->ctx);
        return UA_STATUSCODE_GOOD;
    }
    pd.metadata = slot.metadata;

    size_t messageTypeIndex;
    if(lookAheadForKey(&ctx->ctx, UA_DECODEKEY_MESSAGETYPE,
                       &messageTypeIndex) == UA_STATUSCODE_GOOD) {
        UA_String messageType = UA_STRING_NULL;
        ctx->ctx.index = messageTypeIndex;
        ret = decodeJsonJumpTable[UA_DATATYPEKIND_STRING](&ctx->ctx, &messageType, &UA_TYPES[UA_TYPES_STRING]);
        ctx->ctx.index = objectIndex;
        UA_String keyFrame = UA_STRING("ua-keyframe");
        UA_String deltaFrame = UA_STRING("ua-deltaframe");
        UA_String keepAlive = UA_STRING("ua-keepalive");
        if(ret == UA_STATUSCODE_GOOD && UA_String_equal(&messageType, &deltaFrame))
            dsm->header.dataSetMessageType = UA_DATASETMESSAGE_DATADELTAFRAME;
        else if(ret == UA_STATUSCODE_GOOD && UA_String_equal(&messageType, &keepAlive))
            dsm->header.dataSetMessageType = UA_DATASETMESSAGE_KEEPALIVE;
        else if(ret == UA_STATUSCODE_GOOD && !UA_String_equal(&messageType, &keyFrame))
            ret = UA_STATUSCODE_BADNOTSUPPORTED;
        UA_String_clear(&messageType);
        UA_CHECK_STATUS(ret, return ret);
    }

    /* JSON uses UInt32 SequenceNumber and StatusCode. */
    UA_UInt32 sequenceNumber = 0;
    UA_StatusCode statusCode = UA_STATUSCODE_GOOD;
    UA_Boolean keepAlive = dsm->header.dataSetMessageType == UA_DATASETMESSAGE_KEEPALIVE;
    DecodeEntry entries[7] = {
        {UA_DECODEKEY_DATASETWRITERID, &nm->dataSetWriterIds[dsmIndex], NULL, false, &UA_TYPES[UA_TYPES_UINT16]},
        {UA_DECODEKEY_SEQUENCENUMBER, &sequenceNumber, NULL, false, &UA_TYPES[UA_TYPES_UINT32]},
        {UA_DECODEKEY_METADATAVERSION, &cvd, &MetaDataVersion_decodeJsonInternal, false, NULL},
        {UA_DECODEKEY_TIMESTAMP, &dsm->header.timestamp, NULL, false, &UA_TYPES[UA_TYPES_DATETIME]},
        {UA_DECODEKEY_DSM_STATUS, &statusCode,
         &StatusCode_decodeJsonInternal, false, NULL},
        /* MessageType was validated before Payload, which can precede it. */
        {UA_DECODEKEY_MESSAGETYPE, NULL, NULL, false, NULL},
        {UA_DECODEKEY_PAYLOAD, &pd, keepAlive ? NULL : DataSetPayload_decodeJsonInternal, false, NULL}
    };
    ret = decodeFieldsAllowUnknown(&ctx->ctx, entries, 7);

    /* Keep-alives omit Payload. All other supported types require it. */
    if(ret != UA_STATUSCODE_GOOD || entries[6].found == keepAlive)
        return UA_STATUSCODE_BADDECODINGERROR;

    dsm->header.dataSetMessageSequenceNr = sequenceNumber;
    dsm->header.status = statusCode;

    dsm->header.fieldEncoding = UA_FIELDENCODING_DATAVALUE;
    dsm->header.dataSetMessageSequenceNrEnabled = entries[1].found;
    dsm->header.configVersionMajorVersion = cvd.majorVersion;
    dsm->header.configVersionMinorVersion = cvd.minorVersion;
    dsm->header.configVersionMajorVersionEnabled = entries[2].found;
    dsm->header.configVersionMinorVersionEnabled = entries[2].found;
    dsm->header.timestampEnabled = entries[3].found;
    dsm->header.statusEnabled = entries[4].found;

    dsm->header.picoSecondsIncluded = false;
    dsm->header.dataSetMessageValid = true;
    return UA_STATUSCODE_GOOD;
}

UA_StatusCode
UA_NetworkMessage_decodeJsonPayload(PubSubDecodeJsonCtx *ctx, UA_NetworkMessage *nm) {
    /* Array or object */
    size_t length = 1;
    if(currentTokenType(&ctx->ctx) == CJ5_TOKEN_ARRAY) {
        length = (size_t)ctx->ctx.tokens[ctx->ctx.index].size;

        /* Go to the first array member */
        ctx->ctx.index++;

        /* Return early for empty arrays */
        if(length == 0)
            return UA_STATUSCODE_GOOD;
    } else if(currentTokenType(&ctx->ctx) != CJ5_TOKEN_OBJECT) {
        return UA_STATUSCODE_BADDECODINGERROR;
    }

    /* Decode array members */
    for(size_t i = 0; i < length; ++i) {
        size_t begin = ctx->ctx.index;
        status ret = DatasetMessage_Payload_decodeJsonInternal(ctx, nm, i);
        if(ret == UA_STATUSCODE_GOOD)
            continue;
        if(!ctx->skipUnmatched || ret == UA_STATUSCODE_BADOUTOFMEMORY)
            return ret;
        /* The tokens delimit each message. Drop only the invalid one. */
        UA_DataSetMessage_clear(&nm->payload.dataSetMessages[i]);
        if(ctx->dropped == UA_STATUSCODE_GOOD)
            ctx->dropped = ret;
        ctx->ctx.index = begin;
        skipObject(&ctx->ctx);
    }

    return UA_STATUSCODE_GOOD;
}

static status
decodePublisherIdJsonInternal(ParseCtx *ctx, void *UA_RESTRICT dst,
                              const UA_DataType *type) {
    UA_PublisherId *p = (UA_PublisherId*)dst;
    if(currentTokenType(ctx) == CJ5_TOKEN_NUMBER) {
        /* Store in biggest possible integer. The problem is that with a UInt64
         * is that a string is expected for it in JSON. Therefore, the maximum
         * value is set to UInt32. */
        p->idType = UA_PUBLISHERIDTYPE_UINT32;
        return decodeJsonJumpTable[UA_DATATYPEKIND_UINT32](ctx, &p->id.uint32, NULL);
    } else if(currentTokenType(ctx) == CJ5_TOKEN_STRING) {
        /* Part 14 encodes both numeric and string PublisherIds as JSON
         * strings. Recover numeric ids when the complete token is a UInt64;
         * non-numeric strings remain string PublisherIds. */
        size_t index = ctx->index;
        UA_UInt64 numeric = 0;
        status res = decodeJsonJumpTable[UA_DATATYPEKIND_UINT64]
            (ctx, &numeric, &UA_TYPES[UA_TYPES_UINT64]);
        if(res == UA_STATUSCODE_GOOD) {
            p->idType = UA_PUBLISHERIDTYPE_UINT64;
            p->id.uint64 = numeric;
            return UA_STATUSCODE_GOOD;
        }
        ctx->index = index;
        p->idType = UA_PUBLISHERIDTYPE_STRING;
        return decodeJsonJumpTable[UA_DATATYPEKIND_STRING](ctx, &p->id.string, NULL);
    }
    return UA_STATUSCODE_BADDECODINGERROR;
}

UA_StatusCode
UA_NetworkMessage_decodeJsonHeaders(PubSubDecodeJsonCtx *ctx,
                                    const UA_ByteString *src, UA_NetworkMessage *dst) {
    memset(dst, 0, sizeof(UA_NetworkMessage));
    ctx->ctx.tokens = ctx->tokens;
    status res = tokenize(&ctx->ctx, src, UA_JSON_MAXTOKENCOUNT, NULL);
    UA_CHECK_STATUS(res, return res);

    /* The NetworkMessage must be a JSON object */
    if(currentTokenType(&ctx->ctx) != CJ5_TOKEN_OBJECT)
        return UA_STATUSCODE_BADDECODINGERROR;

    /* Determine the number of DataSetMessages from Messages and remember
     * whether the sender used the single-object layout. */
    size_t searchResultMessages = 0;
    status found = lookAheadForKey(&ctx->ctx, UA_DECODEKEY_MESSAGES, &searchResultMessages);
    if(found != UA_STATUSCODE_GOOD)
        return UA_STATUSCODE_BADNOTIMPLEMENTED;
    const cj5_token *bodyToken = &ctx->ctx.tokens[searchResultMessages];
    size_t messageCount = 1;
    if(bodyToken->type == CJ5_TOKEN_ARRAY)
        messageCount = (size_t)bodyToken->size;
    dst->jsonSingleDataSetMessage = (bodyToken->type == CJ5_TOKEN_OBJECT);

    /* Too many DataSetMessages */
    if(messageCount > UA_NETWORKMESSAGE_MAXMESSAGECOUNT)
        return UA_STATUSCODE_BADDECODINGERROR;

    /* MessageType */
    UA_Boolean isUaData = true;
    size_t searchResultMessageType = 0;
    found = lookAheadForKey(&ctx->ctx, UA_DECODEKEY_MESSAGETYPE, &searchResultMessageType);
    if(found != UA_STATUSCODE_GOOD)
        return UA_STATUSCODE_BADDECODINGERROR;
    size_t size = getTokenLength(&ctx->ctx.tokens[searchResultMessageType]);
    const char* msgType = &ctx->ctx.json5[ctx->ctx.tokens[searchResultMessageType].start];
    if(size == 7) { /* ua-data */
        if(strncmp(msgType, "ua-data", size) != 0)
            return UA_STATUSCODE_BADDECODINGERROR;
        isUaData = true;
    } else if(size == 11) { /* ua-metadata */
        if(strncmp(msgType, "ua-metadata", size) != 0)
            return UA_STATUSCODE_BADDECODINGERROR;
        isUaData = false;
    } else {
        return UA_STATUSCODE_BADDECODINGERROR;
    }

    /* Reject metadata messages until their payload decoder is implemented. */
    if(!isUaData)
        return UA_STATUSCODE_BADNOTIMPLEMENTED;

    if(messageCount > 0) {
        dst->payload.dataSetMessages = (UA_DataSetMessage*)
            UA_calloc(messageCount, sizeof(UA_DataSetMessage));
        if(!dst->payload.dataSetMessages)
            return UA_STATUSCODE_BADOUTOFMEMORY;
    }
    dst->messageCount = (UA_Byte)messageCount;

    /* Network Message */
    UA_String messageType;
    DecodeEntry entries[5] = {
        {UA_DECODEKEY_MESSAGEID, &dst->messageId, NULL, false, &UA_TYPES[UA_TYPES_STRING]},
        {UA_DECODEKEY_MESSAGETYPE, &messageType, NULL, false, NULL},
        {UA_DECODEKEY_PUBLISHERID, &dst->publisherId, decodePublisherIdJsonInternal, false, NULL},
        {UA_DECODEKEY_DATASETCLASSID, &dst->dataSetClassId, NULL, false, &UA_TYPES[UA_TYPES_GUID]},
        {UA_DECODEKEY_MESSAGES, NULL, NULL, false, NULL}
    };

    status ret = decodeFieldsAllowUnknown(&ctx->ctx, entries, 5);
    /* Ensure cleanup owns an allocated string PublisherId even if a later
     * top-level member fails to decode. */
    dst->publisherIdEnabled = entries[2].found;
    if(ret != UA_STATUSCODE_GOOD)
        return ret;

    dst->messageIdEnabled = entries[0].found;
    dst->dataSetClassIdEnabled = entries[3].found;
    dst->payloadHeaderEnabled = true;
    ctx->ctx.index = searchResultMessages;

    return ret;
}

UA_StatusCode
UA_NetworkMessage_decodeJson(const UA_ByteString *src,
                             UA_NetworkMessage *dst,
                             const UA_NetworkMessage_EncodingOptions *eo,
                             const UA_DecodeJsonOptions *jo) {
    /* Set up the context */
    PubSubDecodeJsonCtx ctx = {0};
    if(eo)
        ctx.eo = *eo;
    if(jo) {
        ctx.ctx.namespaceMapping = jo->namespaceMapping;
        ctx.ctx.serverUrisSize = jo->serverUrisSize;
        ctx.ctx.serverUris = jo->serverUris;
        ctx.ctx.customTypes = jo->customTypes;
    }

    status ret = UA_NetworkMessage_decodeJsonHeaders(&ctx, src, dst);
    if(ret == UA_STATUSCODE_GOOD)
        ret = UA_NetworkMessage_decodeJsonPayload(&ctx, dst);
    PubSubDecodeJsonCtx_clear(&ctx);
    if(ret != UA_STATUSCODE_GOOD)
        UA_NetworkMessage_clear(dst);
    return ret;
}
