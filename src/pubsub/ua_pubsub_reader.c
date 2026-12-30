/* This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/.
 *
 * Copyright (c) 2017-2025 Fraunhofer IOSB (Author: Andreas Ebner)
 * Copyright (c) 2019 Fraunhofer IOSB (Author: Julius Pfrommer)
 * Copyright (c) 2019 Kalycito Infotech Private Limited
 * Copyright (c) 2021 Fraunhofer IOSB (Author: Jan Hermes)
 * Copyright (c) 2022 Siemens AG (Author: Thomas Fischer)
 * Copyright (c) 2022 Fraunhofer IOSB (Author: Noel Graf)
 * Copyright 2025 (c) o6 Automation GmbH (Author: Andreas Ebner)
 * Copyright 2025 (c) o6 Automation GmbH (Author: Julius Pfrommer)
 */

#include "ua_pubsub_internal.h"

#ifdef UA_ENABLE_PUBSUB /* conditional compilation */

#include "ua_pubsub_networkmessage.h"

/* Forward declaration — used in setPubSubState to start the timeout timer on
 * Operational transition, before the function is defined below. */
static void
UA_DataSetReader_handleMessageReceiveTimeout(void *application, void *context);

static UA_Boolean
numericPublisherId(const UA_PublisherId *id, UA_UInt64 *value) {
    switch(id->idType) {
    case UA_PUBLISHERIDTYPE_BYTE:   *value = id->id.byte;   break;
    case UA_PUBLISHERIDTYPE_UINT16: *value = id->id.uint16; break;
    case UA_PUBLISHERIDTYPE_UINT32: *value = id->id.uint32; break;
    case UA_PUBLISHERIDTYPE_UINT64: *value = id->id.uint64; break;
    default: return false;
    }
    return true;
}

static UA_Boolean
publisherIdIsMatching(UA_NetworkMessage *msg, const UA_DataSetReaderConfig *config,
                      UA_Boolean allowNumericWidthMismatch) {
    if(!msg->publisherIdEnabled || !UA_DataSetReader_hasPublisherIdFilter(config))
        return true;
    const UA_PublisherId *idB = &config->publisherId;
    UA_PublisherId *idA = &msg->publisherId;

    /* JSON represents every numeric PublisherId as a string and therefore
     * cannot retain its original integer width. Compare numeric ids by value,
     * while keeping the string and numeric domains distinct. */
    if(allowNumericWidthMismatch &&
       idA->idType != UA_PUBLISHERIDTYPE_STRING &&
       idB->idType != UA_PUBLISHERIDTYPE_STRING) {
        UA_UInt64 a, b;
        return numericPublisherId(idA, &a) && numericPublisherId(idB, &b) && a == b;
    }
    return UA_PublisherId_equal(idA, idB);
}

#if UA_LOGLEVEL <= 200
static void
printPublisherId(char *out, size_t size, UA_PublisherId *id) {
    switch(id->idType) {
    case UA_PUBLISHERIDTYPE_BYTE:   mp_snprintf(out, size, "(b)%u", (unsigned)id->id.byte); break;
    case UA_PUBLISHERIDTYPE_UINT16: mp_snprintf(out, size, "(u16)%u", (unsigned)id->id.uint16); break;
    case UA_PUBLISHERIDTYPE_UINT32: mp_snprintf(out, size, "(u32)%u", (unsigned)id->id.uint32); break;
    case UA_PUBLISHERIDTYPE_UINT64: mp_snprintf(out, size, "(u64)%lu", id->id.uint64); break;
    case UA_PUBLISHERIDTYPE_STRING: mp_snprintf(out, size, "\"%S\"", id->id.string); break;
    default: out[0] = 0; break;
    }
}
#endif

UA_Boolean
UA_DataSetReader_matchesNetworkMessage(UA_PubSubManager *psm, UA_DataSetReader *dsr,
                                       UA_NetworkMessage *msg) {
    UA_ReaderGroup *rg = dsr->linkedReaderGroup;
    UA_Boolean json =
        (rg->config.encodingMimeType == UA_PUBSUB_ENCODING_JSON);
    if(!publisherIdIsMatching(msg, &dsr->config, json)) {
#if UA_LOGLEVEL <= 200
        char idAStr[512];
        char idBStr[512];
        printPublisherId(idAStr, 512, &dsr->config.publisherId);
        printPublisherId(idBStr, 512, &msg->publisherId);
        UA_LOG_DEBUG_PUBSUB(psm->logging, dsr, "PublisherId does not match. "
                            "Expected %s, received %s", idAStr, idBStr);
#endif
        return false;
    }

    if(json)
        return true;

    /* Apply the optional UADP header filters. Nonzero settings require the
     * corresponding header field to be present and equal to the configured
     * value. */
    const UA_ExtensionObject *settings = &dsr->config.messageSettings;
    if(UA_ExtensionObject_hasDecodedType(settings,
           &UA_TYPES[UA_TYPES_UADPDATASETREADERMESSAGEDATATYPE])) {
        const UA_UadpDataSetReaderMessageDataType *uadp =
            (const UA_UadpDataSetReaderMessageDataType*)settings->content.decoded.data;
        if(uadp->groupVersion != 0 &&
           (!msg->groupHeaderEnabled || !msg->groupHeader.groupVersionEnabled ||
            msg->groupHeader.groupVersion != uadp->groupVersion))
            return false;
        if(uadp->networkMessageNumber != 0 &&
           (!msg->groupHeaderEnabled || !msg->groupHeader.networkMessageNumberEnabled ||
            msg->groupHeader.networkMessageNumber != uadp->networkMessageNumber))
            return false;
        if(!UA_Guid_equal(&uadp->dataSetClassId, &UA_GUID_NULL) &&
           (!msg->dataSetClassIdEnabled ||
            !UA_Guid_equal(&uadp->dataSetClassId, &msg->dataSetClassId)))
            return false;
    }

    /* Part 14, 6.2.9.2: zero disables the WriterGroupId filter. The
     * received group id still distinguishes independent sequence streams. */
    if(dsr->config.writerGroupId != 0 && msg->groupHeaderEnabled &&
       msg->groupHeader.writerGroupIdEnabled) {
        if(dsr->config.writerGroupId != msg->groupHeader.writerGroupId) {
            UA_LOG_DEBUG_PUBSUB(psm->logging, dsr, "WriterGroupId does not match. "
                                "Expected %u, received %u", dsr->config.writerGroupId,
                                msg->groupHeader.writerGroupId);
            return false;
        }
    }

    return true;
}

/* Part 14, 6.2.9.3: zero accepts every writer with an explicit id. */
static UA_Boolean
matchesDataSetMessage(const UA_DataSetReader *reader, const UA_NetworkMessage *nm,
                      size_t index) {
    return !reader->config.dataSetWriterId ||
        reader->config.dataSetWriterId == nm->dataSetWriterIds[index];
}

/* Before decoding a UADP payload, check whether any reader is interested.
 * Headerless packets acquire their positional mapping during decoding. */
UA_StatusCode
UA_DataSetReader_checkIdentifier(UA_PubSubManager *psm, UA_DataSetReader *reader,
                                 UA_NetworkMessage *nm) {
    if(!UA_DataSetReader_matchesNetworkMessage(psm, reader, nm))
        return UA_STATUSCODE_BADNOTFOUND;
    if(!nm->payloadHeaderEnabled &&
       reader->linkedReaderGroup->config.encodingMimeType != UA_PUBSUB_ENCODING_JSON)
        return UA_STATUSCODE_GOOD;
    for(size_t i = 0; i < nm->messageCount; i++) {
        if(matchesDataSetMessage(reader, nm, i))
            return UA_STATUSCODE_GOOD;
    }
    return UA_STATUSCODE_BADNOTFOUND;
}

UA_Boolean
UA_DataSetReader_getEncoding(const UA_ExtensionObject *settings,
                             UA_PubSubEncodingType *encoding) {
    if(UA_ExtensionObject_hasDecodedType(settings,
           &UA_TYPES[UA_TYPES_JSONDATASETREADERMESSAGEDATATYPE]))
        *encoding = UA_PUBSUB_ENCODING_JSON;
    else if(UA_ExtensionObject_hasDecodedType(settings,
                &UA_TYPES[UA_TYPES_UADPDATASETREADERMESSAGEDATATYPE]))
        *encoding = UA_PUBSUB_ENCODING_UADP;
    else
        return false;
    return true;
}

static UA_StatusCode
validateDSRConfig(UA_PubSubManager *psm, UA_DataSetReader *dsr,
                  const UA_DataSetReaderConfig *config) {
    const UA_ExtensionObject *ms = &config->messageSettings;
    UA_PubSubEncodingType encoding;
    if(ms->encoding != UA_EXTENSIONOBJECT_ENCODED_NOBODY &&
       (!UA_DataSetReader_getEncoding(ms, &encoding) ||
        encoding != dsr->linkedReaderGroup->config.encodingMimeType)) {
        UA_LOG_WARNING_PUBSUB(psm->logging, dsr->linkedReaderGroup,
                              "Invalid DataSetReader: The message settings do "
                              "not match the encoding of the group");
        return UA_STATUSCODE_BADCONFIGURATIONERROR;
    }

    const UA_DataSetMetaDataType *meta = &config->dataSetMetaData;
    if(config->subscribedDataSetType != UA_PUBSUB_SDS_TARGET ||
       !UA_DataSetMetaData_hasValidFields(meta)) {
        UA_LOG_WARNING_PUBSUB(psm->logging, dsr->linkedReaderGroup,
                              "Invalid DataSetReader: Only target variables and "
                              "valid metadata fields are supported");
        return UA_STATUSCODE_BADINVALIDARGUMENT;
    }
    if(config->dataSetFieldContentMask & UA_DATASETFIELDCONTENTMASK_RAWDATA) {
        for(size_t i = 0; i < meta->fieldsSize; i++) {
            const UA_FieldMetaData *field = &meta->fields[i];
            if((field->builtInType == UA_NS0ID_STRING || field->builtInType == UA_NS0ID_BYTESTRING) &&
               field->maxStringLength == 0) {
                /* Fields of type String or ByteString need to have defined
                 * MaxStringLength*/
                UA_LOG_ERROR_PUBSUB(psm->logging, dsr,
                                    "MaxStringLength must be "
                                    "set in MetaData when using RawData field encoding.");
                return UA_STATUSCODE_BADCONFIGURATIONERROR;
            }

            /* Warn if the field is a structure type that contains
             * String/ByteString members. MaxStringLength padding is not
             * yet applied for strings nested inside structures. */
            const UA_DataType *type =
                UA_findDataTypeWithCustom(&field->dataType,
                                          psm->drv.server->config.customDataTypes);
            if(type &&
               (type->typeKind == UA_DATATYPEKIND_STRUCTURE ||
                type->typeKind == UA_DATATYPEKIND_UNION ||
                type->typeKind == UA_DATATYPEKIND_OPTSTRUCT) &&
               typeContainsString(type, 0)) {
                UA_LOG_WARNING_PUBSUB(psm->logging, dsr,
                                      "Field %.*s uses a structure type that "
                                      "contains String/ByteString members. "
                                      "MaxStringLength padding is not applied for "
                                      "strings inside structures with RawData encoding.",
                                      (int)field->name.length, field->name.data);
            }
        }
    }
    return UA_STATUSCODE_GOOD;
}

static void
deleteStream(UA_ReaderStream *entry) {
    UA_PublisherId_clear(&entry->publisherId);
    UA_free(entry);
}

static void
clearStreams(UA_DataSetReader *reader) {
    while(reader->streams) {
        UA_ReaderStream *entry = reader->streams;
        reader->streams = entry->next;
        deleteStream(entry);
    }
}

/* Every UInt16 writer id, including zero, is a valid stream identity. */
#define NETWORK_STREAM UA_UINT32_MAX

static UA_Boolean
matchesStream(const UA_ReaderStream *entry, const UA_NetworkMessage *nm,
              UA_UInt32 writerId) {
    UA_Boolean group = nm->groupHeaderEnabled && nm->groupHeader.writerGroupIdEnabled;
    if(entry->writerId != writerId || entry->writerGroupIdEnabled != group ||
       (group && entry->writerGroupId != nm->groupHeader.writerGroupId) ||
       entry->publisherIdEnabled != nm->publisherIdEnabled)
        return false;
    return !nm->publisherIdEnabled ||
        UA_PublisherId_equal(&entry->publisherId, &nm->publisherId);
}

static UA_DateTime
receiveTime(UA_PubSubManager *psm) {
    UA_EventLoop *el = psm->drv.server->config.eventLoop;
    return el->dateTime_nowMonotonic(el);
}

/* A stream without a new message within the receive timeout is forgotten.
 * Probing a candidate key frame must neither refresh nor prune history. */
static UA_Boolean
expired(const UA_DataSetReader *reader, const UA_ReaderStream *entry, UA_DateTime now) {
    return reader->config.messageReceiveTimeout > 0.0 &&
        (UA_Double)(now - entry->lastReceived) / UA_DATETIME_MSEC >=
        reader->config.messageReceiveTimeout;
}

/* Looking up a sequence never allocates, prunes or renews a stream. */
static UA_ReaderStream *
findStream(UA_DataSetReader *reader, const UA_NetworkMessage *nm,
           UA_UInt32 writerId, UA_DateTime now) {
    for(UA_ReaderStream *entry = reader->streams; entry; entry = entry->next) {
        if(matchesStream(entry, nm, writerId) && !expired(reader, entry, now))
            return entry;
    }
    return NULL;
}

/* Only accepted messages create history. Recheck after application
 * callbacks, which may have discarded the previous stream. */
static UA_ReaderStream *
acceptStream(UA_DataSetReader *reader, const UA_NetworkMessage *nm,
             UA_UInt32 writerId, UA_DateTime now) {
    UA_ReaderStream **pos = &reader->streams;
    while(*pos) {
        UA_ReaderStream *entry = *pos;
        if(expired(reader, entry, now)) {
            *pos = entry->next;
            deleteStream(entry);
            continue;
        }
        if(matchesStream(entry, nm, writerId)) {
            entry->lastReceived = now;
            return entry;
        }
        pos = &entry->next;
    }
    UA_ReaderStream *entry = (UA_ReaderStream*)UA_calloc(1, sizeof(*entry));
    if(!entry)
        return NULL;
    if(nm->publisherIdEnabled &&
       UA_PublisherId_copy(&nm->publisherId, &entry->publisherId) != UA_STATUSCODE_GOOD) {
        UA_free(entry);
        return NULL;
    }
    entry->publisherIdEnabled = nm->publisherIdEnabled;
    entry->writerGroupIdEnabled = nm->groupHeaderEnabled && nm->groupHeader.writerGroupIdEnabled;
    entry->writerGroupId = nm->groupHeader.writerGroupId;
    entry->writerId = writerId;
    entry->lastReceived = now;
    *pos = entry;
    return entry;
}

typedef enum {
    SEQUENCE_NEXT,
    SEQUENCE_GAP,
    SEQUENCE_REJECT
} SequenceResult;

/* Compare modulo the wire counter width. Only the lower quarter is a
 * forward step. The first numbered message needs a key frame as a base. */
static SequenceResult
checkSequence(const UA_ReaderStream *stream, UA_UInt32 number, UA_Byte bits) {
    if(!stream || !stream->hasSequence)
        return SEQUENCE_GAP;
    UA_UInt32 mask = bits == 16 ? UA_UINT16_MAX : UA_UINT32_MAX;
    UA_UInt32 distance = (number - stream->sequenceNumber - 1) & mask;
    if(distance == 0)
        return SEQUENCE_NEXT;
    return distance < ((UA_UInt32)1 << (bits - 2)) ? SEQUENCE_GAP : SEQUENCE_REJECT;
}

/* Limit warnings that every received message could repeat. */
static UA_Boolean
mayWarn(UA_DataSetReader *dsr, UA_DateTime now) {
    if(now < dsr->silenceWarningUntil)
        return false;
    dsr->silenceWarningUntil = now + 10 * UA_DATETIME_SEC;
    return true;
}

/* An exact duplicate is harmless, for example with redundant networks. */
static void
warnSequence(UA_PubSubManager *psm, UA_DataSetReader *dsr, const char *messageType,
             UA_UInt32 received, UA_UInt32 accepted, UA_DateTime now) {
    if(received != accepted && mayWarn(dsr, now))
        UA_LOG_WARNING_PUBSUB(psm->logging, dsr, "%s discarded: sequence number %u "
                              "received after %u. If the publisher has restarted, %s",
                              messageType, (unsigned)received, (unsigned)accepted,
                              dsr->config.messageReceiveTimeout > 0.0 ?
                              "it is accepted again after the receive timeout" :
                              "disable and enable the reader to accept it");
}

static UA_Boolean
checkNetworkSequence(UA_PubSubManager *psm, UA_DataSetReader *reader,
                     const UA_NetworkMessage *nm) {
    if(!nm->groupHeaderEnabled || !nm->groupHeader.sequenceNumberEnabled)
        return true;
    UA_DateTime now = receiveTime(psm);
    UA_ReaderStream *stream = findStream(reader, nm, NETWORK_STREAM, now);
    if(!stream)
        return true;
    /* A newer number shows that the sender is alive, even with an unusable
     * payload. Only commitNetworkSequence updates the accepted counter. */
    if(checkSequence(stream, nm->groupHeader.sequenceNumber, 16) != SEQUENCE_REJECT) {
        stream->lastReceived = now;
        return true;
    }
    warnSequence(psm, reader, "NetworkMessage", nm->groupHeader.sequenceNumber,
                 stream->sequenceNumber, now);
    return false;
}

static void
commitNetworkSequence(UA_PubSubManager *psm, UA_DataSetReader *reader,
                      const UA_NetworkMessage *nm) {
    if(!nm->groupHeaderEnabled || !nm->groupHeader.sequenceNumberEnabled)
        return;
    UA_ReaderStream *stream = acceptStream(reader, nm, NETWORK_STREAM, receiveTime(psm));
    if(stream) {
        stream->sequenceNumber = nm->groupHeader.sequenceNumber;
        stream->hasSequence = true;
    }
}

static void
clearLastUsableValues(UA_DataSetReader *dsr) {
    if(dsr->lastUsableValues)
        UA_Array_delete(dsr->lastUsableValues, dsr->lastUsableValuesSize,
                        &UA_TYPES[UA_TYPES_DATAVALUE]);
    dsr->lastUsableValues = NULL;
    dsr->lastUsableValuesSize = 0;
}

/* A replacement mapping starts with a fresh key frame. A timeout or disabling
 * the reader only resets the reception and retains the fallback values. */
static void
resetReaderHistory(UA_DataSetReader *reader) {
    clearLastUsableValues(reader);
    clearStreams(reader);
    reader->hasReceived = false;
}

/* The DataSet is free once the removal of its reader is certain */
static UA_Boolean
isConnected(const UA_SubscribedDataSet *sds) {
    return sds->connectedReader && !sds->connectedReader->head.removalPrepared;
}

UA_StatusCode
UA_DataSetReader_checkRelink(UA_PubSubManager *psm, const UA_DataSetReader *dsr,
                             const UA_SubscribedDataSet *previous,
                             const UA_SubscribedDataSet *next) {
    if(!dsr->head.deleteFlag && !UA_PubSubState_isEnabled(dsr->head.state) &&
       dsr->connectedDataSet == previous &&
       (!next || (!next->head.deleteFlag && !isConnected(next))))
        return UA_STATUSCODE_GOOD;
    UA_LOG_ERROR(psm->logging, UA_LOGCATEGORY_PUBSUB, "A callback changed the "
                 "DataSetReader or its SubscribedDataSet during the update");
    return UA_STATUSCODE_BADINVALIDSTATE;
}

/* Borrow the standalone mapping only when selecting a new DataSet. A
 * reader keeping its current link may have its own target overrides. */
static UA_StatusCode
selectReaderMapping(UA_PubSubManager *psm, UA_DataSetReader *dsr,
                    UA_DataSetReaderConfig *config, UA_SubscribedDataSet **linked) {
    UA_String name = config->linkedStandaloneSubscribedDataSetName;
    if(UA_String_isEmpty(&name)) {
        *linked = NULL;
        return UA_STATUSCODE_GOOD;
    }
    if(dsr->connectedDataSet && UA_String_equal(&name, &dsr->connectedDataSet->config.name)) {
        *linked = dsr->connectedDataSet;
        return UA_STATUSCODE_GOOD;
    }

    UA_SubscribedDataSet *sds = UA_SubscribedDataSet_findByName(psm, name);
    if(!sds)
        return UA_STATUSCODE_BADNOTFOUND;
    if(isConnected(sds)) {
        UA_LOG_ERROR_PUBSUB(psm->logging, dsr,
                            "StandaloneSubscribedDataSet already connected to a reader");
        return UA_STATUSCODE_BADINTERNALERROR;
    }
    /* The access check enters the application */
    UA_SubscribedDataSet *previous = dsr->connectedDataSet;
    UA_StatusCode res = checkTargetVariables(psm->drv.server,
                                              &sds->config.subscribedDataSet.target);
    if(res == UA_STATUSCODE_GOOD)
        res = UA_DataSetReader_checkRelink(psm, dsr, previous, sds);
    if(res != UA_STATUSCODE_GOOD)
        return res;

    config->subscribedDataSetType = UA_PUBSUB_SDS_TARGET;
    config->dataSetMetaData = sds->config.dataSetMetaData;
    config->subscribedDataSet.target = sds->config.subscribedDataSet.target;
    *linked = sds;
    return UA_STATUSCODE_GOOD;
}

/* Validate the effective mapping before taking an owned copy. */
static UA_StatusCode
prepareReaderConfig(UA_PubSubManager *psm, UA_DataSetReader *dsr,
                    const UA_DataSetReaderConfig *src, UA_DataSetReaderConfig *dst,
                    UA_SubscribedDataSet **linked) {
    UA_DataSetReaderConfig config = *src;
    UA_StatusCode res = selectReaderMapping(psm, dsr, &config, linked);
    if(res != UA_STATUSCODE_GOOD)
        return res;
    res = validateDSRConfig(psm, dsr, &config);
    if(res != UA_STATUSCODE_GOOD)
        return res;
    return UA_DataSetReaderConfig_copy(&config, dst);
}

void
UA_DataSetReader_commitConfig(UA_DataSetReader *dsr, UA_SubscribedDataSet *linked,
                              UA_DataSetReaderConfig *config) {
    if(dsr->connectedDataSet && dsr->connectedDataSet->connectedReader == dsr)
        dsr->connectedDataSet->connectedReader = NULL;
    dsr->connectedDataSet = linked;
    if(linked)
        linked->connectedReader = dsr;
    if(!config)
        return;
    UA_DataSetReaderConfig_clear(&dsr->config);
    dsr->config = *config;
    memset(config, 0, sizeof(UA_DataSetReaderConfig));
    resetReaderHistory(dsr);
}

/* Selection and validation have already completed */
static UA_StatusCode
applyReaderConfig(UA_PubSubManager *psm, UA_DataSetReader *dsr,
                  UA_SubscribedDataSet *linked, UA_DataSetReaderConfig *config) {
#ifdef UA_ENABLE_PUBSUB_INFORMATIONMODEL
    if(linked != dsr->connectedDataSet)
        return relinkReader(psm, dsr, linked, config);
#endif
    UA_DataSetReader_commitConfig(dsr, linked, config);
    return UA_STATUSCODE_GOOD;
}

UA_StatusCode
UA_DataSetReader_restoreConfig(UA_PubSubManager *psm, UA_DataSetReader *dsr,
                               UA_SubscribedDataSet *linked, UA_DataSetReaderConfig *config) {
    return applyReaderConfig(psm, dsr, linked, config);
}

UA_StatusCode
UA_DataSetReader_create(UA_PubSubManager *psm, UA_ReaderGroup *rg,
                        const UA_DataSetReaderConfig *dataSetReaderConfig,
                        const UA_TargetVariablesDataType *methodTargets,
                        UA_DataSetReader **out) {
    if(!psm || !dataSetReaderConfig)
        return UA_STATUSCODE_BADINVALIDARGUMENT;

    UA_LOCK_ASSERT(&psm->drv.server->serviceMutex);

    if(!rg)
        return UA_STATUSCODE_BADNOTFOUND;

    if(UA_PubSubComponent_checkUsable(psm, &rg->head) != UA_STATUSCODE_GOOD)
        return UA_STATUSCODE_BADINVALIDSTATE;

    if(UA_PubSubState_isEnabled(rg->head.state)) {
        UA_LOG_WARNING_PUBSUB(psm->logging, rg,
                              "Cannot add a DataSetReader while the "
                              "ReaderGroup is enabled");
        return UA_STATUSCODE_BADCONFIGURATIONERROR;
    }

    /* Allocate memory for new DataSetReader */
    UA_DataSetReader *dsr = (UA_DataSetReader *)
        UA_calloc(1, sizeof(UA_DataSetReader));
    if(!dsr)
        return UA_STATUSCODE_BADOUTOFMEMORY;

    dsr->head.componentType = UA_PUBSUBCOMPONENT_DATASETREADER;
    dsr->linkedReaderGroup = rg;

    UA_SubscribedDataSet *linked;
    UA_StatusCode retVal = prepareReaderConfig(psm, dsr, dataSetReaderConfig,
                                               &dsr->config, &linked);
    if(retVal == UA_STATUSCODE_GOOD && rg->head.deleteFlag) {
        UA_DataSetReaderConfig_clear(&dsr->config);
        retVal = UA_STATUSCODE_BADNOTFOUND; /* Removed in the access check */
    }
    if(retVal != UA_STATUSCODE_GOOD) {
        UA_free(dsr);
        return retVal;
    }

    /* Preserve the configured order for headerless UADP and RT offsets. */
    UA_DataSetReader *after = LIST_FIRST(&rg->readers);
    if(!after) {
        LIST_INSERT_HEAD(&rg->readers, dsr, listEntry);
    } else {
        while(LIST_NEXT(after, listEntry))
            after = LIST_NEXT(after, listEntry);
        LIST_INSERT_AFTER(after, dsr, listEntry);
    }
    rg->readersCount++;

#ifdef UA_ENABLE_PUBSUB_INFORMATIONMODEL
    UA_WITH_PUBSUB_OWNER(psm->drv.server, retVal,
        addDataSetReaderRepresentation(psm->drv.server, dsr));
    if(retVal != UA_STATUSCODE_GOOD) {
        UA_LOG_ERROR_PUBSUB(psm->logging, rg,
                            "Adding the DataSetReader to the information model failed");
        UA_PubSubComponent_remove(psm, &dsr->head);
        return retVal;
    }
#else
    UA_PubSubManager_generateUniqueNodeId(psm, &dsr->head.identifier);
#endif

    /* Cache the log string */
    char tmpLogIdStr[128];
    mp_snprintf(tmpLogIdStr, 128, "%SDataSetReader %N\t| ",
                dsr->linkedReaderGroup->head.logIdString, dsr->head.identifier);
    dsr->head.logIdString = UA_STRING_ALLOC(tmpLogIdStr);

    /* A method may need the reader node to create its targets. Finish
     * the mapping before the lifecycle callback can inspect or edit it. */
    retVal = applyReaderConfig(psm, dsr, linked, NULL);
#ifdef UA_ENABLE_PUBSUB_INFORMATIONMODEL
    if(retVal == UA_STATUSCODE_GOOD && methodTargets)
        UA_WITH_PUBSUB_OWNER(psm->drv.server, retVal,
            UA_DataSetReader_addSubscribedVariables(psm, dsr, methodTargets));
#endif
    if(retVal != UA_STATUSCODE_GOOD) {
        UA_PubSubComponent_remove(psm, &dsr->head);
        return retVal;
    }

    retVal = UA_PubSubComponent_approveAdd(psm, &dsr->head);
    if(retVal != UA_STATUSCODE_GOOD)
        return retVal;

    UA_LOG_INFO_PUBSUB(psm->logging, dsr, "DataSetReader created");

    *out = dsr;
    return UA_STATUSCODE_GOOD;
}

static void
stopReceiveTimer(UA_PubSubManager *psm, UA_DataSetReader *dsr) {
    if(!dsr->msgRcvTimeoutTimerId)
        return;
    UA_EventLoop *el = psm->drv.server->config.eventLoop;
    el->removeTimer(el, dsr->msgRcvTimeoutTimerId);
    dsr->msgRcvTimeoutTimerId = 0;
}

void
UA_DataSetReader_clear(UA_DataSetReader *dsr) {
    clearLastUsableValues(dsr);
    clearStreams(dsr);
    UA_DataSetReaderConfig_clear(&dsr->config);
}

UA_StatusCode
UA_DataSetReaderConfig_copy(const UA_DataSetReaderConfig *src,
                            UA_DataSetReaderConfig *dst) {
    memcpy(dst, src, sizeof(UA_DataSetReaderConfig));
    dst->name = UA_STRING_NULL;
    memset(&dst->publisherId, 0, sizeof(dst->publisherId));
    UA_DataSetMetaDataType_init(&dst->dataSetMetaData);
    UA_ExtensionObject_init(&dst->messageSettings);
    UA_ExtensionObject_init(&dst->transportSettings);
    memset(&dst->subscribedDataSet, 0, sizeof(dst->subscribedDataSet));
    dst->linkedStandaloneSubscribedDataSetName = UA_STRING_NULL;
    dst->headerLayoutUri = UA_STRING_NULL;
    dst->dataSetReaderProperties = UA_KEYVALUEMAP_NULL;

    UA_StatusCode ret = UA_String_copy(&src->name, &dst->name);
    ret |= UA_NodeId_copy(&src->sessionId, &dst->sessionId);
    ret |= UA_PublisherId_copy(&src->publisherId, &dst->publisherId);
    ret |= UA_DataSetMetaDataType_copy(&src->dataSetMetaData, &dst->dataSetMetaData);
    ret |= UA_ExtensionObject_copy(&src->messageSettings, &dst->messageSettings);
    ret |= UA_ExtensionObject_copy(&src->transportSettings, &dst->transportSettings);
    ret |= UA_String_copy(&src->linkedStandaloneSubscribedDataSetName,
                             &dst->linkedStandaloneSubscribedDataSetName);
    ret |= UA_String_copy(&src->headerLayoutUri, &dst->headerLayoutUri);
    ret |= UA_KeyValueMap_copy(&src->dataSetReaderProperties,
                               &dst->dataSetReaderProperties);

    if(src->subscribedDataSetType == UA_PUBSUB_SDS_TARGET) {
        ret |= UA_TargetVariablesDataType_copy(&src->subscribedDataSet.target,
                                               &dst->subscribedDataSet.target);
    }

    if(ret != UA_STATUSCODE_GOOD)
        UA_DataSetReaderConfig_clear(dst);

    return ret;
}

void
UA_DataSetReaderConfig_clear(UA_DataSetReaderConfig *cfg) {
    UA_String_clear(&cfg->name);
    UA_NodeId_clear(&cfg->sessionId);
    UA_String_clear(&cfg->linkedStandaloneSubscribedDataSetName);
    UA_PublisherId_clear(&cfg->publisherId);
    UA_DataSetMetaDataType_clear(&cfg->dataSetMetaData);
    UA_ExtensionObject_clear(&cfg->messageSettings);
    UA_ExtensionObject_clear(&cfg->transportSettings);
    UA_String_clear(&cfg->headerLayoutUri);
    UA_KeyValueMap_clear(&cfg->dataSetReaderProperties);
    if(cfg->subscribedDataSetType == UA_PUBSUB_SDS_TARGET) {
        UA_TargetVariablesDataType_clear(&cfg->subscribedDataSet.target);
    }
    memset(cfg, 0, sizeof(UA_DataSetReaderConfig));
}

/* Build an owned fallback value. LastUsableValue starts with the metadata's
 * default value, not the separately configured OverrideValue (Part 14 Table 80). */
static UA_StatusCode
getTargetFallback(UA_PubSubManager *psm, UA_DataSetReader *dsr, size_t index,
                   UA_StatusCode badStatus, UA_DataValue *value) {
    /* Start with Null and the supplied Bad status. Disabled override handling
     * uses this value without retaining any received payload. */
    UA_FieldTargetDataType *tv = &dsr->config.subscribedDataSet.target.targetVariables[index];
    UA_DataValue_init(value);
    value->hasStatus = true;
    value->status = badStatus;
    if(tv->overrideValueHandling == UA_OVERRIDEVALUEHANDLING_DISABLED)
        return UA_STATUSCODE_GOOD;

    /* Use the configured override or the last usable sample, assigning the
     * quality that identifies which fallback supplied the value. */
    UA_StatusCode res;
    if(tv->overrideValueHandling == UA_OVERRIDEVALUEHANDLING_OVERRIDEVALUE) {
        res = UA_Variant_copy(&tv->overrideValue, &value->value);
        value->status = UA_STATUSCODE_GOODLOCALOVERRIDE;
    } else if(index < dsr->lastUsableValuesSize &&
              dsr->lastUsableValues[index].hasValue) {
        res = UA_DataValue_copy(&dsr->lastUsableValues[index], value);
        value->status = UA_STATUSCODE_UNCERTAINLASTUSABLEVALUE;
    } else {
        /* Before the first usable sample, construct the field's default value
         * from its metadata. */
        if(index >= dsr->config.dataSetMetaData.fieldsSize)
            return UA_STATUSCODE_BADCONFIGURATIONERROR;
        const UA_FieldMetaData *fmd = &dsr->config.dataSetMetaData.fields[index];
        res = UA_PubSubField_defaultValue(psm->drv.server, fmd, &value->value);
        value->status = UA_STATUSCODE_UNCERTAINLASTUSABLEVALUE;
    }
    value->hasStatus = true;
    value->hasValue = value->value.type != NULL;
    return res;
}

/* A range can only be written while the status of the target stays the same.
 * When the status changes, merge the range into the stored value and write it
 * completely. The other elements are preserved. Without a value to write, the
 * stored value is kept and only its status changes. */
static UA_StatusCode
writeTargetValue(UA_Server *server, const UA_WriteValue *wv, UA_WriteOrigin origin) {
    UA_StatusCode res = writeNoAsync(server, wv, origin);
    if(res != UA_STATUSCODE_BADINDEXRANGEINVALID ||
       wv->attributeId != UA_ATTRIBUTEID_VALUE || wv->indexRange.length == 0)
        return res;

    /* Callback value sources manage ranges and status on their own. Do not
     * retry their rejected writes. */
    const UA_Node *node = UA_NODESTORE_GET(server, &wv->nodeId);
    if(!node)
        return UA_STATUSCODE_BADNODEIDUNKNOWN;
    const UA_DataValue *stored = NULL;
    if(node->head.nodeClass == UA_NODECLASS_VARIABLE ||
       node->head.nodeClass == UA_NODECLASS_VARIABLETYPE) {
        const UA_VariableNode *vn = &node->variableNode;
        if(vn->valueSourceType == UA_VALUESOURCETYPE_INTERNAL)
            stored = &vn->valueSource.internal.value;
        else if(vn->valueSourceType == UA_VALUESOURCETYPE_EXTERNAL)
            stored = (const UA_DataValue*)UA_atomic_load(vn->valueSource.external.value);
    }
    UA_Boolean merge = stored && (!wv->value.hasValue ||
        (stored->hasValue && stored->status != wv->value.status));
    UA_DataValue current;
    UA_DataValue_init(&current);
    if(merge)
        res = UA_DataValue_copy(stored, &current);
    UA_NODESTORE_RELEASE(server, node);
    if(!merge || res != UA_STATUSCODE_GOOD)
        return res;

    if(wv->value.hasValue) {
        const UA_Variant *v = &wv->value.value;
        UA_NumericRange range = {0, NULL};
        if(!current.value.type || !v->type ||
           !UA_NodeId_equal(&current.value.type->typeId, &v->type->typeId))
            res = UA_STATUSCODE_BADTYPEMISMATCH;
        else
            res = UA_NumericRange_parse(&range, wv->indexRange);
        if(res == UA_STATUSCODE_GOOD)
            res = UA_Variant_setRangeCopy(&current.value, v->data,
                                          UA_Variant_isScalar(v) ? 1 : v->arrayLength, range);
        UA_free(range.dimensions);
    }
    if(res == UA_STATUSCODE_GOOD) {
        UA_WriteValue complete = *wv;
        complete.indexRange = UA_STRING_NULL;
        complete.value.value = current.value;
        complete.value.hasValue = current.hasValue;
        res = writeNoAsync(server, &complete, origin);
    }
    UA_DataValue_clear(&current);
    return res;
}

static UA_StatusCode
writeTargetFallback(UA_Server *server, UA_FieldTargetDataType *target, UA_WriteValue *wv) {
    wv->nodeId = target->targetNodeId;
    wv->attributeId = target->attributeId;
    wv->indexRange = target->writeIndexRange;
    if(target->attributeId != UA_ATTRIBUTEID_VALUE ||
       target->overrideValueHandling != UA_OVERRIDEVALUEHANDLING_DISABLED)
        return writeTargetValue(server, wv, UA_WRITE_SERVICE);

    /* The reader supplies the status, so the caller only needs permission
     * to write the target value. Keep callbacks in the calling session. */
    UA_TargetVariablesDataType mapping = {1, target};
    UA_StatusCode res = checkTargetVariables(server, &mapping);
    if(res != UA_STATUSCODE_GOOD)
        return res;
    return writeTargetValue(server, wv, UA_WRITE_SERVER_PROPERTY);
}

static UA_StatusCode
updateTargetValues(UA_PubSubManager *psm, UA_DataSetReader *dsr,
                   UA_StatusCode badStatus) {
    const UA_TargetVariablesDataType *tvs = &dsr->config.subscribedDataSet.target;
    UA_StatusCode result = UA_STATUSCODE_GOOD;

    /* Apply each target's fallback through the normal write service. Release
     * temporary values and continue with other targets if a write fails. A
     * callback can replace the targets. So write from a copy. */
    for(size_t i = 0; i < tvs->targetVariablesSize; i++) {
        UA_WriteValue wv;
        UA_WriteValue_init(&wv);
        UA_FieldTargetDataType target;
        UA_FieldTargetDataType_init(&target);
        UA_StatusCode res = getTargetFallback(psm, dsr, i, badStatus, &wv.value);
        if(res == UA_STATUSCODE_GOOD)
            res = UA_FieldTargetDataType_copy(&tvs->targetVariables[i], &target);
        if(res == UA_STATUSCODE_GOOD)
            res = writeTargetFallback(psm->drv.server, &target, &wv);
        UA_FieldTargetDataType_clear(&target);
        UA_DataValue_clear(&wv.value);
        recordFirstFailure(&result, res);
    }
    return result;
}

/* Start monitoring when this reader becomes Operational. Re-evaluating
 * the state must not postpone an existing deadline. */
static void
startReceiveTimer(UA_PubSubManager *psm, UA_DataSetReader *dsr) {
    if(dsr->msgRcvTimeoutTimerId || !(dsr->config.messageReceiveTimeout > 0.0))
        return;
    UA_EventLoop *el = psm->drv.server->config.eventLoop;
    UA_StatusCode res = el->addTimer(el, UA_DataSetReader_handleMessageReceiveTimeout,
                                     psm, dsr, dsr->config.messageReceiveTimeout, NULL,
                                     UA_TIMERPOLICY_CURRENTTIME, &dsr->msgRcvTimeoutTimerId);
    if(res != UA_STATUSCODE_GOOD)
        UA_LOG_WARNING_PUBSUB(psm->logging, dsr, "Cannot start receive timer: %s",
                              UA_StatusCode_name(res));
}

static void
resetReceiveTimer(UA_PubSubManager *psm, UA_DataSetReader *dsr) {
    if(!(dsr->config.messageReceiveTimeout > 0.0))
        return;
    if(!dsr->msgRcvTimeoutTimerId) {
        startReceiveTimer(psm, dsr);
        return;
    }
    UA_EventLoop *el = psm->drv.server->config.eventLoop;
    UA_StatusCode res = el->modifyTimer(el, dsr->msgRcvTimeoutTimerId,
                                        dsr->config.messageReceiveTimeout, NULL,
                                        UA_TIMERPOLICY_CURRENTTIME);
    if(res != UA_STATUSCODE_GOOD)
        UA_LOG_WARNING_PUBSUB(psm->logging, dsr, "Cannot reset receive timer: %s",
                              UA_StatusCode_name(res));
}

/* The reader starts over with a new key frame. It then accepts any sequence
 * number, as the publisher may have restarted. */
static void
resetReception(UA_DataSetReader *dsr) {
    dsr->hasReceived = false;
    clearStreams(dsr);
}

void
UA_DataSetReader_stop(UA_PubSubManager *psm, UA_DataSetReader *dsr) {
    dsr->processing = false;
    resetReception(dsr);
    stopReceiveTimer(psm, dsr);
}

UA_StatusCode
UA_DataSetReader_start(UA_PubSubManager *psm, UA_DataSetReader *dsr) {
    UA_ReaderGroup *rg = dsr->linkedReaderGroup;
    /* Wait for a key frame before starting the receive timer */
    dsr->head.state = UA_PubSubState_fromParent(rg->head.state);
    if(dsr->head.state == UA_PUBSUBSTATE_OPERATIONAL && !dsr->hasReceived)
        dsr->head.state = UA_PUBSUBSTATE_PREOPERATIONAL;

    /* Only an Operational reader can time out waiting for a message. */
    if(dsr->head.state == UA_PUBSUBSTATE_OPERATIONAL)
        startReceiveTimer(psm, dsr);
    else
        stopReceiveTimer(psm, dsr);
    return UA_STATUSCODE_GOOD;
}

UA_StatusCode
UA_DataSetReader_settle(UA_PubSubManager *psm, UA_DataSetReader *dsr,
                        UA_PubSubState oldState) {
    /* Apply the fallback value or status once on entry into each inactive
     * state. Re-evaluating the same state must leave later writes intact.
     * PreOperational is inactive only for a reader that was Operational.
     * A custom reader manages its own receive timer and target updates. */
    UA_StatusCode res = UA_STATUSCODE_GOOD;
    UA_PubSubState state = dsr->head.state;
    if(!dsr->config.customStateMachine && state != oldState &&
       state != UA_PUBSUBSTATE_OPERATIONAL &&
       (state != UA_PUBSUBSTATE_PREOPERATIONAL || oldState == UA_PUBSUBSTATE_OPERATIONAL)) {
        /* Translate the inactive reader state into target quality: out of
         * service for Disabled or Paused, otherwise a communication failure. */
        UA_StatusCode badStatus = (state == UA_PUBSUBSTATE_DISABLED ||
                                   state == UA_PUBSUBSTATE_PAUSED) ?
            UA_STATUSCODE_BADOUTOFSERVICE : UA_STATUSCODE_BADNOCOMMUNICATION;
        res = updateTargetValues(psm, dsr, badStatus);
    }

    if(dsr->head.state != UA_PUBSUBSTATE_OPERATIONAL) {
        dsr->processing = false;
        resetReception(dsr);
    }
    return res;
}

/* The caller has authorized the mappings or created the target variables. */
UA_StatusCode
UA_DataSetReader_takeTargetVariables(UA_PubSubManager *psm, UA_DataSetReader *dsr,
                                     UA_TargetVariablesDataType *targets) {
    if(dsr->head.deleteFlag)
        return UA_STATUSCODE_BADINVALIDSTATE;
    if(UA_PubSubState_isEnabled(dsr->head.state))
        return UA_STATUSCODE_BADCONFIGURATIONERROR;
    UA_TargetVariablesDataType_clear(&dsr->config.subscribedDataSet.target);
    dsr->config.subscribedDataSet.target = *targets;
    UA_TargetVariablesDataType_init(targets);
    resetReaderHistory(dsr);
    return UA_STATUSCODE_GOOD;
}

UA_StatusCode
UA_DataSetReader_copyTargetVariables(UA_PubSubManager *psm, UA_DataSetReader *dsr,
                                     const UA_TargetVariablesDataType *targets) {
    UA_TargetVariablesDataType copy;
    UA_StatusCode res = UA_TargetVariablesDataType_copy(targets, &copy);
    UA_CHECK_STATUS(res, return res);
    res = UA_DataSetReader_takeTargetVariables(psm, dsr, &copy);
    UA_TargetVariablesDataType_clear(&copy); /* Empty after success */
    return res;
}

static void
UA_DataSetReader_handleMessageReceiveTimeout(void *application /* UA_PubSubManager */,
                                             void *context /* UA_DataSetReader */) {
    UA_PubSubManager *psm = (UA_PubSubManager*)application;
    UA_DataSetReader *dsr = (UA_DataSetReader*)context;
    lockServer(psm->drv.server);
    UA_assert(dsr->head.componentType == UA_PUBSUBCOMPONENT_DATASETREADER);

    /* A timer already dispatched by the EventLoop may have been stopped
     * while waiting for the server lock. */
    if(dsr->head.state == UA_PUBSUBSTATE_OPERATIONAL && dsr->msgRcvTimeoutTimerId) {
        UA_LOG_DEBUG_PUBSUB(psm->logging, dsr, "Message receive timeout occurred");
        /* Wait for a new key frame. The reader stays enabled. */
        resetReception(dsr);
        UA_DataSetReader_setPubSubState(psm, dsr, UA_PUBSUBSTATE_PREOPERATIONAL,
                                        UA_STATUSCODE_BADTIMEOUT);
    }
    unlockServer(psm->drv.server);
}

static SequenceResult
writerSequence(const UA_DataSetReader *dsr, const UA_ReaderStream *stream,
               const UA_DataSetMessageHeader *header) {
    if(!header->dataSetMessageSequenceNrEnabled)
        return SEQUENCE_NEXT;
    UA_Byte bits = dsr->linkedReaderGroup->config.encodingMimeType ==
        UA_PUBSUB_ENCODING_JSON ? 32 : 16;
    return checkSequence(stream, header->dataSetMessageSequenceNr, bits);
}

static UA_Boolean
compatibleMessage(UA_PubSubManager *psm, UA_DataSetReader *dsr,
                  const UA_DataSetMessage *msg) {
    const UA_DataSetMessageHeader *header = &msg->header;
    if(!header->dataSetMessageValid)
        return false;

    /* A version carried by the message has to match the reader metadata.
     * Omitted version fields are compatible with a statically configured
     * reader. A mismatch discards only this message: the reader remains ready
     * for a later message matching its current metadata. */
    const UA_ConfigurationVersionDataType *expected =
        &dsr->config.dataSetMetaData.configurationVersion;
    if(expected->majorVersion != 0 &&
       header->configVersionMajorVersionEnabled &&
       header->configVersionMajorVersion != expected->majorVersion) {
        UA_LOG_WARNING_PUBSUB(psm->logging, dsr,
                              "DataSetMessage discarded: ConfigurationVersion "
                              "MajorVersion does not match");
        return false;
    }
    if(expected->minorVersion != 0 &&
       header->configVersionMinorVersionEnabled &&
       header->configVersionMinorVersion != expected->minorVersion) {
        UA_LOG_WARNING_PUBSUB(psm->logging, dsr,
                              "DataSetMessage discarded: ConfigurationVersion "
                              "MinorVersion does not match");
        return false;
    }

    /* Validate the entire layout before starting monitoring or writing a
     * target. A zero-field key frame is a heartbeat. */
    size_t targets = dsr->config.subscribedDataSet.target.targetVariablesSize;
    switch(header->dataSetMessageType) {
    case UA_DATASETMESSAGE_KEEPALIVE:
        return true;
    case UA_DATASETMESSAGE_DATAKEYFRAME:
        if(msg->fieldCount == 0)
            return targets == 0 && dsr->config.dataSetMetaData.fieldsSize == 0 &&
                (!header->configVersionMajorVersionEnabled || !header->configVersionMajorVersion) &&
                (!header->configVersionMinorVersionEnabled || !header->configVersionMinorVersion);
        /* Without targets, the reader only monitors the writer. */
        if(targets == 0 || msg->fieldCount == targets)
            return true;
        UA_LOG_WARNING_PUBSUB(psm->logging, dsr, "Number of fields does not match the "
                              "TargetVariables configuration");
        return false;
    case UA_DATASETMESSAGE_DATADELTAFRAME:
        for(size_t i = 0; targets > 0 && i < msg->fieldCount; i++) {
            if(msg->data.deltaFrameFields[i].index >= targets) {
                UA_LOG_WARNING_PUBSUB(psm->logging, dsr, "Delta-frame field index is "
                                      "outside the TargetVariables configuration");
                return false;
            }
        }
        return true;
    default:
        UA_LOG_WARNING_PUBSUB(psm->logging, dsr,
                              "DataSetMessage is discarded: unsupported message type");
        return false;
    }
}

static void
warnDeltaFrame(UA_PubSubManager *psm, UA_DataSetReader *dsr, UA_DateTime now) {
    UA_UInt32 period = dsr->config.keyFrameCount;
    if(mayWarn(dsr, now))
        UA_LOG_WARNING_PUBSUB(psm->logging, dsr, "Delta frame discarded: no usable key "
                              "frame. The configured keyFrameCount permits %u delta "
                              "frames after each key frame",
                              (unsigned)(period > 1 ? period - 1 : 0));
}

/* Check the writer sequence only for a compatible layout. A malformed
 * message cannot invalidate an otherwise usable baseline. */
static UA_Boolean
matchMessage(UA_PubSubManager *psm, UA_DataSetReader *dsr,
             const UA_NetworkMessage *nm, UA_UInt16 writerId,
             const UA_DataSetMessage *msg) {
    if(!compatibleMessage(psm, dsr, msg))
        return false;
    UA_Boolean delta = msg->header.dataSetMessageType == UA_DATASETMESSAGE_DATADELTAFRAME;
    if(!delta && !msg->header.dataSetMessageSequenceNrEnabled)
        return true;

    UA_DateTime now = receiveTime(psm);
    UA_ReaderStream *stream = findStream(dsr, nm, writerId, now);
    SequenceResult seq = writerSequence(dsr, stream, &msg->header);
    if(seq == SEQUENCE_REJECT || (delta && (seq == SEQUENCE_GAP ||
                                           !stream || !stream->remainingDeltas))) {
        if(stream && seq == SEQUENCE_REJECT) {
            warnSequence(psm, dsr, "DataSetMessage", msg->header.dataSetMessageSequenceNr,
                         stream->sequenceNumber, now);
            return false;
        }
        /* The values wait for the next key frame. Still, the newer delta
         * frame shows that the sender is alive. Do not accept its number. */
        if(stream) {
            stream->lastReceived = now;
            if(seq == SEQUENCE_GAP)
                stream->remainingDeltas = 0;
        }
        if(dsr->head.state == UA_PUBSUBSTATE_OPERATIONAL &&
           !dsr->config.customStateMachine)
            resetReceiveTimer(psm, dsr);
        warnDeltaFrame(psm, dsr, now);
        return false;
    }
    return true;
}

/* The first compatible key frame starts the reader. Entering any state other
 * than Operational clears hasReceived again. */
static UA_Boolean
startReader(UA_PubSubManager *psm, UA_DataSetReader *reader) {
    reader->hasReceived = true;
    UA_StatusCode res =
        UA_DataSetReader_setPubSubState(psm, reader, reader->head.state,
                                        UA_STATUSCODE_GOOD);
    return res == UA_STATUSCODE_GOOD &&
        reader->head.state == UA_PUBSUBSTATE_OPERATIONAL &&
        reader->linkedReaderGroup->head.state == UA_PUBSUBSTATE_OPERATIONAL;
}

/* Only successful, uninterrupted writes supply fallback values. Allocate
 * on first use and keep the original target indexes in mixed mappings. */
static UA_StatusCode
storeLastUsableValue(UA_DataSetReader *reader, size_t index, const UA_DataValue *value) {
    if(!reader->lastUsableValues) {
        size_t count = reader->config.subscribedDataSet.target.targetVariablesSize;
        reader->lastUsableValues = (UA_DataValue*)
            UA_Array_new(count, &UA_TYPES[UA_TYPES_DATAVALUE]);
        if(!reader->lastUsableValues)
            return UA_STATUSCODE_BADOUTOFMEMORY;
        reader->lastUsableValuesSize = count;
    }
    UA_DataValue_clear(&reader->lastUsableValues[index]);
    return UA_DataValue_copy(value, &reader->lastUsableValues[index]);
}

/* Borrow a usable field directly. Only a fallback or a selected range
 * needs temporary storage. A failed target write is local to this target. */
static UA_StatusCode
writeTarget(UA_PubSubManager *psm, UA_DataSetReader *reader, size_t index,
            const UA_DataSetMessageHeader *header, const UA_DataValue *field) {
    const UA_FieldTargetDataType *tv =
        &reader->config.subscribedDataSet.target.targetVariables[index];
    UA_WriteValue wv;
    UA_WriteValue_init(&wv);
    wv.attributeId = tv->attributeId;
    wv.value = *field;

    /* Variant and RawData fields share the timestamp of the DataSetMessage */
    UA_Boolean sharedTimestamp = header->timestampEnabled &&
        header->fieldEncoding != UA_FIELDENCODING_DATAVALUE;
    if(sharedTimestamp) {
        wv.value.hasSourceTimestamp = true;
        wv.value.sourceTimestamp = header->timestamp;
    }

    UA_DataValue owned;
    UA_DataValue_init(&owned);
    /* A write callback can replace the targets */
    UA_StatusCode res = UA_NodeId_copy(&tv->targetNodeId, &wv.nodeId);
    res |= UA_String_copy(&tv->writeIndexRange, &wv.indexRange);
    if(res != UA_STATUSCODE_GOOD)
        goto cleanup;
    UA_Boolean bad = field->hasStatus && UA_StatusCode_isBad(field->status);
    UA_Boolean usable = field->hasValue && !bad;
    if(!usable) {
        UA_StatusCode reason = bad ? field->status : UA_STATUSCODE_BADNODATAAVAILABLE;
        res = getTargetFallback(psm, reader, index, reason, &owned);
        if(res != UA_STATUSCODE_GOOD)
            goto cleanup;
        wv.value = owned;
    } else if(tv->receiverIndexRange.length > 0) {
        /* ReceiverIndexRange selects the input. WriteIndexRange above
         * selects the destination within the target variable. */
        UA_NumericRange range = {0, NULL};
        res = UA_NumericRange_parse(&range, tv->receiverIndexRange);
        if(res == UA_STATUSCODE_GOOD)
            res = UA_Variant_copyRange(&field->value, &owned.value, range);
        UA_free(range.dimensions);
        if(res != UA_STATUSCODE_GOOD) {
            UA_LOG_INFO_PUBSUB(psm->logging, reader,
                               "Invalid ReceiverIndexRange for field %u: %s",
                               (unsigned)index, UA_StatusCode_name(res));
            goto cleanup;
        }
        wv.value.value = owned.value;
    }

    res = writeTargetValue(psm->drv.server, &wv, UA_WRITE_SERVICE);
    if(usable && sharedTimestamp && (res == UA_STATUSCODE_BADWRITENOTSUPPORTED ||
                                     res == UA_STATUSCODE_BADUSERACCESSDENIED)) {
        /* The session may lack TimestampWrite. The value is still written. */
        wv.value.hasSourceTimestamp = false;
        res = writeTargetValue(psm->drv.server, &wv, UA_WRITE_SERVICE);
    }
    if(res != UA_STATUSCODE_GOOD) {
        UA_LOG_INFO_PUBSUB(psm->logging, reader, "Error writing field %u: %s",
                           (unsigned)index, UA_StatusCode_name(res));
        res = UA_STATUSCODE_GOOD; /* Other targets can still be writable */
    } else if(usable && reader->processing &&
              tv->overrideValueHandling == UA_OVERRIDEVALUEHANDLING_LASTUSABLEVALUE) {
        res = storeLastUsableValue(reader, index, &wv.value);
    }

 cleanup:
    UA_NodeId_clear(&wv.nodeId);
    UA_String_clear(&wv.indexRange);
    UA_DataValue_clear(&owned);
    return res;
}

static UA_Boolean
deliverMessage(UA_PubSubManager *psm, UA_DataSetReader *dsr, UA_DataSetMessage *msg) {
    /* Keep-alives and heartbeats also reset the deadline. A custom state
     * machine owns its timers, including during ordinary message delivery. */
    if(!dsr->config.customStateMachine)
        resetReceiveTimer(psm, dsr);

    UA_TargetVariablesDataType *tvs = &dsr->config.subscribedDataSet.target;
    if(msg->header.dataSetMessageType == UA_DATASETMESSAGE_KEEPALIVE ||
       !msg->fieldCount || !tvs->targetVariablesSize)
        return true;

    UA_Boolean deltaFrame = msg->header.dataSetMessageType == UA_DATASETMESSAGE_DATADELTAFRAME;
    for(size_t i = 0; i < msg->fieldCount; i++) {
        size_t index = deltaFrame ? msg->data.deltaFrameFields[i].index : i;
        const UA_DataValue *field = deltaFrame ? &msg->data.deltaFrameFields[i].value :
            &msg->data.keyFrameFields[i];
        UA_StatusCode res = writeTarget(psm, dsr, index, &msg->header, field);
        if(!dsr->processing)
            return false;
        if(res != UA_STATUSCODE_GOOD) {
            UA_DataSetReader_setPubSubState(psm, dsr, UA_PUBSUBSTATE_ERROR, res);
            return false;
        }
    }
    return true;
}

static UA_Boolean
recordMessage(UA_PubSubManager *psm, UA_DataSetReader *dsr,
              const UA_NetworkMessage *nm, UA_UInt16 writerId,
              const UA_DataSetMessage *msg) {
    /* Look up the stream again after application callbacks. A disable may
     * have cleared it. Unnumbered key-frame-only streams need no history. */
    if(!msg->header.dataSetMessageSequenceNrEnabled && dsr->config.keyFrameCount <= 1)
        return true;
    UA_ReaderStream *stream = acceptStream(dsr, nm, writerId, receiveTime(psm));
    if(!stream)
        return false;
    if(msg->header.dataSetMessageSequenceNrEnabled) {
        /* A keep-alive advertises the NEXT data number. A gap means
         * data was lost, even when the missing delta never arrives. */
        if(msg->header.dataSetMessageType == UA_DATASETMESSAGE_KEEPALIVE) {
            if(writerSequence(dsr, stream, &msg->header) == SEQUENCE_GAP)
                stream->remainingDeltas = 0;
            return true;
        }
        stream->hasSequence = true;
        stream->sequenceNumber = msg->header.dataSetMessageSequenceNr;
    }

    /* Keep-alives and heartbeats do not consume the key-frame period. */
    if(msg->fieldCount && msg->header.dataSetMessageType == UA_DATASETMESSAGE_DATAKEYFRAME)
        stream->remainingDeltas = dsr->config.keyFrameCount > 1 ?
            dsr->config.keyFrameCount - 1 : 0;
    else if(msg->header.dataSetMessageType == UA_DATASETMESSAGE_DATADELTAFRAME &&
            stream->remainingDeltas)
        stream->remainingDeltas--;
    return true;
}

static UA_Boolean
processDataSetMessage(UA_PubSubManager *psm, UA_DataSetReader *dsr,
                      const UA_NetworkMessage *nm, UA_UInt16 writerId,
                      UA_DataSetMessage *msg) {
    UA_Boolean waiting = dsr->head.state == UA_PUBSUBSTATE_PREOPERATIONAL;
    if(waiting && msg->header.dataSetMessageType != UA_DATASETMESSAGE_DATAKEYFRAME) {
        if(msg->header.dataSetMessageType == UA_DATASETMESSAGE_DATADELTAFRAME)
            warnDeltaFrame(psm, dsr, receiveTime(psm));
        return false;
    }
    if(!matchMessage(psm, dsr, nm, writerId, msg))
        return false;

    /* State transitions enter their own sessions. Resolve the delivery
     * session and recheck the layout after any activation callbacks. */
    if(waiting && (!startReader(psm, dsr) || !dsr->processing ||
                   !compatibleMessage(psm, dsr, msg)))
        return false;
    UA_Server *server = psm->drv.server;
    if(UA_PubSubComponent_pushSession(server, &dsr->head) != UA_STATUSCODE_GOOD)
        return false;
    UA_Boolean accepted = deliverMessage(psm, dsr, msg);
    popSession(server);
    return accepted && dsr->processing && recordMessage(psm, dsr, nm, writerId, msg);
}

UA_Boolean
UA_DataSetReader_process(UA_PubSubManager *psm, UA_DataSetReader *reader,
                         UA_NetworkMessage *nm, size_t position) {
    if(!UA_PubSubState_canReceive(reader->head.state) ||
       !UA_DataSetReader_matchesNetworkMessage(psm, reader, nm))
        return false;

    /* Without a payload header, each reader owns exactly one metadata
     * slot. Synthetic writer ids can be equal, including zero. */
    UA_Boolean positional = !nm->payloadHeaderEnabled &&
        reader->linkedReaderGroup->config.encodingMimeType == UA_PUBSUB_ENCODING_UADP;
    size_t first = positional ? position : 0;
    size_t end = positional ? position + 1 : nm->messageCount;
    if(first >= nm->messageCount)
        return false;

    UA_Boolean processed = false;
    for(size_t i = first; i < end; i++) {
        if(!positional && !matchesDataSetMessage(reader, nm, i))
            continue;
        /* An unrelated writer must not refresh the reader's history. */
        if(!reader->processing) {
            if(!checkNetworkSequence(psm, reader, nm))
                return false;
            reader->processing = true;
        }
        UA_UInt16 writerId = nm->dataSetWriterIds[i];
        if(processDataSetMessage(psm, reader, nm, writerId, &nm->payload.dataSetMessages[i]))
            processed = true;

        /* A callback may disable and immediately re-enable this reader.
         * Neither the remaining payloads nor the old packet number belong
         * to the new activation, even if an earlier payload succeeded. */
        if(!reader->processing)
            return false;
    }
    reader->processing = false;
    if(processed)
        commitNetworkSequence(psm, reader, nm);
    return processed;
}

/**************/
/* Server API */
/**************/

UA_StatusCode
UA_Server_addDataSetReader(UA_Server *server, UA_NodeId readerGroupId,
                           const UA_DataSetReaderConfig *config,
                           UA_NodeId *dsrId) {
    if(!server || !config)
        return UA_STATUSCODE_BADINVALIDARGUMENT;
    lockServer(server);
    UA_PubSubManager *psm = getPSM(server);
    /* Access callbacks can change the hierarchy. Resolve the group afterwards. */
    UA_StatusCode res = checkTargetVariables(server, &config->subscribedDataSet.target);
    if(res != UA_STATUSCODE_GOOD) {
        unlockServer(server);
        return res;
    }
    UA_ReaderGroup *rg = UA_ReaderGroup_find(psm, readerGroupId);
    UA_DataSetReader *dsr;
    res = UA_DataSetReader_create(psm, rg, config, NULL, &dsr);
    if(res == UA_STATUSCODE_GOOD)
        res = UA_PubSubComponent_completeAdd(psm, &dsr->head, dsrId);
    unlockServer(server);
    return res;
}

UA_StatusCode
UA_Server_removeDataSetReader(UA_Server *server, const UA_NodeId readerId) {
    if(!server)
        return UA_STATUSCODE_BADINVALIDARGUMENT;
    lockServer(server);
    UA_PubSubManager *psm = getPSM(server);
    UA_DataSetReader *dsr = UA_DataSetReader_find(psm, readerId);
    UA_StatusCode res = (dsr) ?
        UA_PubSubComponent_requestRemove(psm, &dsr->head) : UA_STATUSCODE_BADNOTFOUND;
    unlockServer(server);
    return res;
}

UA_StatusCode
UA_Server_getDataSetReaderConfig(UA_Server *server, const UA_NodeId dsrId,
                                 UA_DataSetReaderConfig *config) {
    if(!server || !config)
        return UA_STATUSCODE_BADINVALIDARGUMENT;
    lockServer(server);
    UA_PubSubManager *psm = getPSM(server);
    UA_DataSetReader *dsr = UA_DataSetReader_find(psm, dsrId);
    UA_StatusCode res = (dsr) ?
        UA_DataSetReaderConfig_copy(&dsr->config, config) : UA_STATUSCODE_BADNOTFOUND;
    unlockServer(server);
    return res;
}

UA_StatusCode
UA_Server_getDataSetReaderState(UA_Server *server, const UA_NodeId dsrId,
                                UA_PubSubState *state) {
    if(!server || !state)
        return UA_STATUSCODE_BADINVALIDARGUMENT;
    lockServer(server);
    UA_DataSetReader *dsr = UA_DataSetReader_find(getPSM(server), dsrId);
    UA_StatusCode res = UA_STATUSCODE_BADNOTFOUND;
    if(dsr) {
        res = UA_STATUSCODE_GOOD;
        *state = dsr->head.state;
    }
    unlockServer(server);
    return res;
}

UA_StatusCode
UA_Server_setDataSetReaderTargetVariables(UA_Server *server, const UA_NodeId dsrId,
                                          size_t targetVariablesSize,
                                          const UA_FieldTargetDataType *targetVariables) {
    if(!server)
        return UA_STATUSCODE_BADINVALIDARGUMENT;
    lockServer(server);
    UA_PubSubManager *psm = getPSM(server);
    UA_DataSetReader *dsr = UA_DataSetReader_find(psm, dsrId);
    UA_TargetVariablesDataType targets = {
        targetVariablesSize, (UA_FieldTargetDataType*)(uintptr_t)targetVariables
    };
    UA_StatusCode res = dsr ? checkTargetVariables(server, &targets) : UA_STATUSCODE_BADNOTFOUND;
    if(res == UA_STATUSCODE_GOOD)
        res = UA_DataSetReader_copyTargetVariables(psm, dsr, &targets);
    unlockServer(server);
    return res;
}

UA_StatusCode
UA_Server_updateDataSetReaderTargetValues(UA_Server *server, const UA_NodeId dsrId,
                                          UA_StatusCode badStatus) {
    if(!server || !UA_StatusCode_isBad(badStatus))
        return UA_STATUSCODE_BADINVALIDARGUMENT;
    lockServer(server);
    UA_PubSubManager *psm = getPSM(server);
    UA_DataSetReader *dsr = UA_DataSetReader_find(psm, dsrId);
    UA_StatusCode res = (dsr) ?
        UA_PubSubComponent_pushSession(server, &dsr->head) : UA_STATUSCODE_BADNOTFOUND;
    if(res == UA_STATUSCODE_GOOD) {
        res = updateTargetValues(psm, dsr, badStatus);
        popSession(server);
    }
    unlockServer(server);
    return res;
}

UA_StatusCode
UA_DataSetReader_updateConfig(UA_PubSubManager *psm, UA_DataSetReader *dsr,
                              const UA_DataSetReaderConfig *config) {
    UA_LOCK_ASSERT(&psm->drv.server->serviceMutex);
    if(dsr->head.deleteFlag)
        return UA_STATUSCODE_BADINVALIDSTATE;
    if(UA_PubSubState_isEnabled(dsr->head.state)) {
        UA_LOG_ERROR_PUBSUB(psm->logging, dsr,
                            "The DataSetReader must be disabled to update the config");
        return UA_STATUSCODE_BADINTERNALERROR;
    }

    /* Finish lookup, validation and allocation before disturbing the live
     * reader. Only the change of the information model can still fail. */
    UA_DataSetReaderConfig next;
    UA_SubscribedDataSet *linked;
    UA_StatusCode res = prepareReaderConfig(psm, dsr, config, &next, &linked);
    if(res != UA_STATUSCODE_GOOD)
        return res;

    res = applyReaderConfig(psm, dsr, linked, &next);
    UA_DataSetReaderConfig_clear(&next); /* Empty if it was applied */
    return res;
}

UA_StatusCode
UA_Server_updateDataSetReaderConfig(UA_Server *server, const UA_NodeId dsrId,
                                    const UA_DataSetReaderConfig *config) {
    if(!server || !config)
        return UA_STATUSCODE_BADINVALIDARGUMENT;
    lockServer(server);
    UA_StatusCode res = checkTargetVariables(server, &config->subscribedDataSet.target);
    if(res == UA_STATUSCODE_GOOD) {
        /* Access callbacks can change the hierarchy. Resolve the reader afterwards. */
        UA_PubSubManager *psm = getPSM(server);
        UA_DataSetReader *dsr = UA_DataSetReader_find(psm, dsrId);
        res = dsr ? UA_DataSetReader_updateConfig(psm, dsr, config) : UA_STATUSCODE_BADNOTFOUND;
    }
    unlockServer(server);
    return res;
}

/**********************/
/* Offset Computation */
/**********************/

static UA_StatusCode
sampleReaderKeyFrame(UA_Server *server, const UA_DataSetReaderConfig *config,
                     UA_DataSetMessage *dsm) {
    /* Prepare DataSetMessageContent */
    const UA_TargetVariablesDataType tv = config->subscribedDataSet.target;
    const UA_FieldMetaData *fields = config->dataSetMetaData.fields;
    if(tv.targetVariablesSize != config->dataSetMetaData.fieldsSize)
        fields = NULL;
    dsm->header.dataSetMessageValid = true;
    dsm->header.dataSetMessageType = UA_DATASETMESSAGE_DATAKEYFRAME;
    dsm->fieldCount = (UA_UInt16) tv.targetVariablesSize;
    dsm->data.keyFrameFields = (UA_DataValue *)
            UA_Array_new(tv.targetVariablesSize, &UA_TYPES[UA_TYPES_DATAVALUE]);
    if(!dsm->data.keyFrameFields)
        return UA_STATUSCODE_BADOUTOFMEMORY;

    for(size_t counter = 0; counter < tv.targetVariablesSize; counter++) {
        /* Read the value and set the source in the reader config */
        UA_DataValue *dfv = &dsm->data.keyFrameFields[counter];
        const UA_FieldTargetDataType *ftv = &tv.targetVariables[counter];

        /* Synthesize the field value from the FieldMetaData. This allows us to
         * prevent a read from the information model during startup. */
        const UA_FieldMetaData *fieldMetaData = fields ? &fields[counter] : NULL;
        if(fieldMetaData && fieldMetaData->valueRank == UA_VALUERANK_SCALAR) {
            const UA_DataType *type =
                UA_findDataTypeWithCustom(&fieldMetaData->dataType,
                                          server->config.customDataTypes);
            if(type == &UA_TYPES[UA_TYPES_STRING] && fieldMetaData->maxStringLength > 0) {
                UA_String *s = UA_String_new();
                if(!s) {
                    UA_DataSetMessage_clear(dsm);
                    return UA_STATUSCODE_BADOUTOFMEMORY;
                }
                s->data = (UA_Byte*)
                    UA_calloc(fieldMetaData->maxStringLength, sizeof(UA_Byte));
                if(!s->data) {
                    UA_free(s);
                    UA_DataSetMessage_clear(dsm);
                    return UA_STATUSCODE_BADOUTOFMEMORY;
                }
                s->length = fieldMetaData->maxStringLength;
                UA_Variant_setScalar(&dfv->value, s, type);
                dfv->hasValue = true;
            } else if(type && type->memSize < 512) {
                char buf[512];
                UA_init(buf, type);
                UA_StatusCode res = UA_Variant_setScalarCopy(&dfv->value, buf, type);
                if(res != UA_STATUSCODE_GOOD) {
                    UA_DataSetMessage_clear(dsm);
                    return res;
                }
                dfv->hasValue = true;
            }
        }

        /* Read the value from the information model */
        if(!dfv->hasValue) {
            UA_ReadValueId rvi;
            UA_ReadValueId_init(&rvi);
            rvi.nodeId = ftv->targetNodeId;
            rvi.attributeId = ftv->attributeId;
            rvi.indexRange = ftv->writeIndexRange;
            readNoAsync(server, UA_TIMESTAMPSTORETURN_BOTH, &rvi, dfv);
        } else {
            /* The publisher samples both timestamps before masking. Reserve
             * their wire space even when no target read was necessary. */
            dfv->hasSourceTimestamp = true;
            dfv->hasServerTimestamp = true;
        }
        applyFieldContentMask(config->dataSetFieldContentMask, dfv);
    }

    return UA_STATUSCODE_GOOD;
}

/* Generate the UADP key frame used to compute reader offsets. */
static UA_StatusCode
prepareReaderOffsetMessage(UA_Server *server, UA_DataSetReader *dsr,
                           const UA_DataSetReaderConfig *config, UA_DataSetMessage *dsm) {
    const UA_ExtensionObject *settings = &config->messageSettings;
    if(!UA_ExtensionObject_hasDecodedType(settings,
           &UA_TYPES[UA_TYPES_UADPDATASETREADERMESSAGEDATATYPE]))
        return UA_STATUSCODE_BADNOTSUPPORTED;

    const UA_UadpDataSetReaderMessageDataType *rm =
        (const UA_UadpDataSetReaderMessageDataType*)settings->content.decoded.data;
    UA_DataSetMessageHeader *header = &dsm->header;
    header->fieldEncoding = fieldEncoding(config->dataSetFieldContentMask);
    prepareUadpHeader(header, rm->dataSetMessageContentMask);

    setHeaderVersionAndTime(server, header, &config->dataSetMetaData.configurationVersion);
    if(header->dataSetMessageSequenceNrEnabled)
        header->dataSetMessageSequenceNr = 1;

    /* Determining a field's rank can require reading its target. */
    UA_StatusCode res = UA_PubSubComponent_pushSession(server, &dsr->head);
    if(res != UA_STATUSCODE_GOOD)
        return res;
    res = sampleReaderKeyFrame(server, config, dsm);
    popSession(server);
    return res;
}

UA_StatusCode
UA_Server_computeDataSetReaderOffsetTable(UA_Server *server,
                                          const UA_NodeId dataSetReaderId,
                                          UA_PubSubOffsetTable *ot) {
    /* Validate the arguments */
    if(!server || !ot)
        return UA_STATUSCODE_BADINVALIDARGUMENT;

    lockServer(server);

    /* Get the DataSetReader */
    UA_PubSubManager *psm = getPSM(server);
    UA_DataSetReader *dsr = UA_DataSetReader_find(psm, dataSetReaderId);
    if(!dsr) {
        unlockServer(server);
        return UA_STATUSCODE_BADNOTFOUND;
    }

    /* A target read below can call back into the server. Then the reader can be
     * removed or get another mapping. So describe the current configuration. */
    memset(ot, 0, sizeof(UA_PubSubOffsetTable));
    UA_DataSetMessage dsm;
    memset(&dsm, 0, sizeof(UA_DataSetMessage));
    UA_DataSetReaderConfig config;
    UA_StatusCode res = UA_DataSetReaderConfig_copy(&dsr->config, &config);
    if(res == UA_STATUSCODE_GOOD)
        res = prepareReaderOffsetMessage(server, dsr, &config, &dsm);
    if(res == UA_STATUSCODE_GOOD && dsr->head.deleteFlag)
        res = UA_STATUSCODE_BADNOTFOUND;
    if(res != UA_STATUSCODE_GOOD)
        goto errout;

    /* Prepare the encoding context */
    UA_DataSetMessage_EncodingMetaData emd;
    memset(&emd, 0, sizeof(UA_DataSetMessage_EncodingMetaData));
    emd.dataSetWriterId = config.dataSetWriterId;
    emd.fields = config.dataSetMetaData.fields;
    emd.fieldsSize = config.dataSetMetaData.fieldsSize;

    PubSubEncodeCtx ctx;
    memset(&ctx, 0, sizeof(PubSubEncodeCtx));
    ctx.ot = ot;
    ctx.eo.metaData = &emd;
    ctx.eo.metaDataSize = 1;

    /* Compute the offset */
    size_t fieldindex = 0;
    UA_FieldTargetDataType *tv = NULL;
    size_t msgSize = UA_DataSetMessage_calcSizeBinary(&ctx, &emd, &dsm);
    if(msgSize == 0) {
        res = UA_STATUSCODE_BADINTERNALERROR;
        goto errout;
    }

    /* Allocate the message */
    res = UA_ByteString_allocBuffer(&ot->networkMessage, msgSize);
    if(res != UA_STATUSCODE_GOOD)
        goto errout;

    /* Create the ByteString of the encoded DataSetMessage */
    ctx.ctx.pos = ot->networkMessage.data;
    ctx.ctx.end = ot->networkMessage.data + ot->networkMessage.length;
    res = UA_DataSetMessage_encodeBinary(&ctx, &emd, &dsm);
    if(res != UA_STATUSCODE_GOOD)
        goto errout;

    /* Pick up the component NodeIds */
    for(size_t i = 0; i < ot->offsetsSize; i++) {
        UA_PubSubOffset *o = &ot->offsets[i];
        switch(o->offsetType) {
        case UA_PUBSUBOFFSETTYPE_DATASETMESSAGE_SEQUENCENUMBER:
        case UA_PUBSUBOFFSETTYPE_DATASETMESSAGE_STATUS:
        case UA_PUBSUBOFFSETTYPE_DATASETMESSAGE_TIMESTAMP:
        case UA_PUBSUBOFFSETTYPE_DATASETMESSAGE_PICOSECONDS:
            res |= UA_NodeId_copy(&dsr->head.identifier, &o->component);
            break;
        case UA_PUBSUBOFFSETTYPE_DATASETFIELD_DATAVALUE:
        case UA_PUBSUBOFFSETTYPE_DATASETFIELD_VARIANT:
        case UA_PUBSUBOFFSETTYPE_DATASETFIELD_RAW:
            tv = &config.subscribedDataSet.target.targetVariables[fieldindex];
            res |= UA_NodeId_copy(&tv->targetNodeId, &o->component);
            fieldindex++;
            break;
        default:
            res = UA_STATUSCODE_BADINTERNALERROR;
            break;
        }
    }

    /* Clean up */
 errout:
    UA_DataSetMessage_clear(&dsm);
    UA_DataSetReaderConfig_clear(&config);
    if(res != UA_STATUSCODE_GOOD)
        UA_PubSubOffsetTable_clear(ot);
    unlockServer(server);
    return res;
}

#endif /* UA_ENABLE_PUBSUB */
