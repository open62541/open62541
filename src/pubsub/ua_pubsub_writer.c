/* This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/.
 *
 * Copyright (c) 2017-2019 Fraunhofer IOSB (Author: Andreas Ebner)
 * Copyright (c) 2019 Fraunhofer IOSB (Author: Julius Pfrommer)
 * Copyright (c) 2019-2021 Kalycito Infotech Private Limited
 * Copyright (c) 2020 Yannick Wallerer, Siemens AG
 * Copyright (c) 2020 Thomas Fischer, Siemens AG
 * Copyright (c) 2021 Fraunhofer IOSB (Author: Jan Hermes)
 * Copyright 2025-2026 (c) o6 Automation GmbH (Author: Andreas Ebner)
 * Copyright 2025 (c) o6 Automation GmbH (Author: Julius Pfrommer)
 */

#include "ua_pubsub_internal.h"

#ifdef UA_ENABLE_PUBSUB /* conditional compilation */

#include "ua_pubsub_networkmessage.h"

UA_StatusCode
UA_DataSetWriterConfig_copy(const UA_DataSetWriterConfig *src,
                            UA_DataSetWriterConfig *dst){
    memcpy(dst, src, sizeof(UA_DataSetWriterConfig));
    dst->name = UA_STRING_NULL;
    dst->dataSetName = UA_STRING_NULL;
    UA_ExtensionObject_init(&dst->messageSettings);
    UA_ExtensionObject_init(&dst->transportSettings);
    dst->dataSetWriterProperties = UA_KEYVALUEMAP_NULL;
    UA_StatusCode retVal = UA_STATUSCODE_GOOD;
    retVal |= UA_String_copy(&src->name, &dst->name);
    retVal |= UA_NodeId_copy(&src->sessionId, &dst->sessionId);
    retVal |= UA_String_copy(&src->dataSetName, &dst->dataSetName);
    retVal |= UA_ExtensionObject_copy(&src->messageSettings, &dst->messageSettings);
    retVal |= UA_ExtensionObject_copy(&src->transportSettings, &dst->transportSettings);
    retVal |= UA_KeyValueMap_copy(&src->dataSetWriterProperties, &dst->dataSetWriterProperties);
    if(retVal != UA_STATUSCODE_GOOD)
        UA_DataSetWriterConfig_clear(dst);
    return retVal;
}

UA_DataSetWriter *
UA_DataSetWriter_find(UA_PubSubManager *psm, const UA_NodeId id) {
    if(!psm)
        return NULL;
    UA_PubSubConnection *c;
    TAILQ_FOREACH(c, &psm->connections, listEntry) {
        UA_WriterGroup *wg;
        LIST_FOREACH(wg, &c->writerGroups, listEntry) {
            UA_DataSetWriter *dsw;
            LIST_FOREACH(dsw, &wg->writers, listEntry) {
                if(UA_NodeId_equal(&id, &dsw->head.identifier))
                    return dsw;
            }
        }
    }
    return NULL;
}

void
UA_DataSetWriterConfig_clear(UA_DataSetWriterConfig *pdsConfig) {
    UA_String_clear(&pdsConfig->name);
    UA_NodeId_clear(&pdsConfig->sessionId);
    UA_String_clear(&pdsConfig->dataSetName);
    UA_KeyValueMap_clear(&pdsConfig->dataSetWriterProperties);
    UA_ExtensionObject_clear(&pdsConfig->messageSettings);
    UA_ExtensionObject_clear(&pdsConfig->transportSettings);
    memset(pdsConfig, 0, sizeof(UA_DataSetWriterConfig));
}

static void
UA_DataSetWriter_setConfigurationFrozen(UA_DataSetWriter *dsw, UA_Boolean frozen) {
    if(dsw->configurationFrozen == frozen)
        return;
    dsw->configurationFrozen = frozen;
    UA_PublishedDataSet *pds = dsw->connectedDataSet;
    if(!pds) /* Heartbeat writer */
        return;
    if(frozen)
        pds->configurationFreezeCounter++;
    else
        pds->configurationFreezeCounter--;
}

UA_StatusCode
UA_DataSetWriter_setPubSubState(UA_PubSubManager *psm, UA_DataSetWriter *dsw,
                                UA_PubSubState targetState) {
    /* Run beforeStateChangeCallback in the DataSetWriter's session.
     * The application can change the target state and, if the component
     * is disabled, its configuration. Take the state snapshot afterwards. */
    UA_Server *server = psm->drv.server;
    UA_StatusCode res =
        UA_PubSubComponent_beforeStateChange(server, &dsw->head, &targetState);
    UA_PubSubState oldState = dsw->head.state;

    /* Stack exhaustion still requires local cleanup. */
    if(res != UA_STATUSCODE_GOOD) {
        UA_PubSubComponent_failStateChange(&dsw->head);
        if(dsw->head.state == UA_PUBSUBSTATE_ERROR)
            UA_DataSetWriter_setConfigurationFrozen(dsw, false);
        return res;
    }

    UA_WriterGroup *wg = dsw->linkedWriterGroup;
    UA_assert(wg);

    /* Custom state machine */
    if(dsw->config.customStateMachine) {
        UA_SESSION_CALLBACK(server,
            res = dsw->config.customStateMachine(server, dsw->head.identifier, dsw->config.context,
                                                 &dsw->head.state, targetState));
        goto finalize_state_machine;
    }

    /* Internal state machine */
    switch(targetState) {
        /* Disabled */
    case UA_PUBSUBSTATE_DISABLED:
    case UA_PUBSUBSTATE_ERROR:
        dsw->head.state = targetState;
        break;

        /* Enabled */
    case UA_PUBSUBSTATE_PAUSED:
    case UA_PUBSUBSTATE_PREOPERATIONAL:
    case UA_PUBSUBSTATE_OPERATIONAL:
        /* An enabled writer follows its group. Pause it while the group
         * is unavailable so it can resume without another enable request. */
        dsw->head.state = UA_PubSubState_fromParent(wg->head.state);
        break;

    default:
        dsw->head.state = UA_PUBSUBSTATE_ERROR;
        res = UA_STATUSCODE_BADINTERNALERROR;
        break;
    }

 finalize_state_machine:
    /* Both state machines keep the PublishedDataSet configuration frozen
     * while the writer is enabled, even when paused. Other writers may
     * still need the same DataSet after this writer releases it. */
    UA_DataSetWriter_setConfigurationFrozen(dsw, UA_PubSubState_isEnabled(dsw->head.state));

    /* Notify the application only on a change, then restore the caller. */
    UA_PubSubComponent_endStateChange(psm, &dsw->head, oldState, res);
    return res;
}

/* Validate before changing the configuration or list. On update, ignore
 * the writer's old position while finding its new predecessor. */
static UA_StatusCode
validateWriterConfig(UA_PubSubManager *psm, UA_WriterGroup *wg,
                     const UA_DataSetWriter *current,
                     const UA_DataSetWriterConfig *dswConfig, UA_Boolean heartbeat,
                     UA_DataSetWriter **prev) {
    /* Make checks for a heartbeat */
    if(heartbeat && dswConfig->keyFrameCount != 1) {
        UA_LOG_WARNING_PUBSUB(psm->logging, wg,
                              "Invalid DataSetWriter: DataSet can be null only for "
                              "a heartbeat in which case KeyFrameCount shall be 1");
        return UA_STATUSCODE_BADCONFIGURATIONERROR;
    }

    /* Validate UADP placement before storing the writer configuration. The
     * default sender supports padding but not fixed message or byte
     * positions. */
    if(UA_ExtensionObject_hasDecodedType(&dswConfig->messageSettings,
           &UA_TYPES[UA_TYPES_UADPDATASETWRITERMESSAGEDATATYPE])) {
        const UA_UadpDataSetWriterMessageDataType *settings =
            (const UA_UadpDataSetWriterMessageDataType*)dswConfig->messageSettings.content.decoded.data;
        if(settings->networkMessageNumber != 0 || settings->dataSetOffset != 0)
            return UA_STATUSCODE_BADNOTSUPPORTED;
    }

    /* Accept only JSON header masks the encoder can honor. WriterId and
     * MessageType are required; unsupported optional fields are rejected. */
    if(UA_ExtensionObject_hasDecodedType(&dswConfig->messageSettings,
           &UA_TYPES[UA_TYPES_JSONDATASETWRITERMESSAGEDATATYPE])) {
        const UA_JsonDataSetWriterMessageDataType *settings =
            (const UA_JsonDataSetWriterMessageDataType*)dswConfig->messageSettings.content.decoded.data;
        UA_UInt32 mask = (UA_UInt32)settings->dataSetMessageContentMask;
        UA_UInt32 required = UA_JSONDATASETMESSAGECONTENTMASK_DATASETWRITERID |
            UA_JSONDATASETMESSAGECONTENTMASK_MESSAGETYPE;
        UA_UInt32 supported = required | UA_JSONDATASETMESSAGECONTENTMASK_METADATAVERSION |
            UA_JSONDATASETMESSAGECONTENTMASK_SEQUENCENUMBER | UA_JSONDATASETMESSAGECONTENTMASK_TIMESTAMP |
            UA_JSONDATASETMESSAGECONTENTMASK_STATUS;
        /* Newer schemas call the ReversibleFieldEncoding bit FieldEncoding1. */
#ifdef UA_JSONDATASETMESSAGECONTENTMASK_FIELDENCODING1
        supported |= UA_JSONDATASETMESSAGECONTENTMASK_FIELDENCODING1;
#else
        supported |= UA_JSONDATASETMESSAGECONTENTMASK_REVERSIBLEFIELDENCODING;
#endif
        if((mask & required) != required || (mask & ~supported) != 0)
            return UA_STATUSCODE_BADNOTSUPPORTED;
    }

    /* Keep equal, unassigned ids in insertion order. Nonzero ids must
     * be unique within the group. */
    *prev = NULL;
    UA_DataSetWriter *other;
    LIST_FOREACH(other, &wg->writers, listEntry) {
        if(other == current)
            continue;
        if(other->config.dataSetWriterId > dswConfig->dataSetWriterId)
            break;
        if(dswConfig->dataSetWriterId != 0 &&
           other->config.dataSetWriterId == dswConfig->dataSetWriterId)
            return UA_STATUSCODE_BADCONFIGURATIONERROR;
        *prev = other;
    }
    return UA_STATUSCODE_GOOD;
}

static void
insertWriter(UA_WriterGroup *wg, UA_DataSetWriter *dsw, UA_DataSetWriter *prev) {
    if(prev)
        LIST_INSERT_AFTER(prev, dsw, listEntry);
    else
        LIST_INSERT_HEAD(&wg->writers, dsw, listEntry);
}

UA_StatusCode
UA_DataSetWriter_create(UA_PubSubManager *psm,
                        const UA_NodeId writerGroup, const UA_NodeId dataSet,
                        const UA_DataSetWriterConfig *dswConfig,
                        UA_NodeId *writerIdentifier) {
    UA_LOCK_ASSERT(&psm->drv.server->serviceMutex);
    if(!dswConfig)
        return UA_STATUSCODE_BADINVALIDARGUMENT;

    UA_WriterGroup *wg = UA_WriterGroup_find(psm, writerGroup);
    if(!wg)
        return UA_STATUSCODE_BADNOTFOUND;

    /* A disabled group may still be waiting for its transport channel to close
     * or for an existing writer's removal to be approved. */
    if(wg->deleteFlag)
        return UA_STATUSCODE_BADINVALIDSTATE;

    if(UA_PubSubState_isEnabled(wg->head.state)) {
        UA_LOG_WARNING_PUBSUB(psm->logging, wg,
                              "Cannot add a DataSetWriter while the "
                              "WriterGroup is enabled");
        return UA_STATUSCODE_BADCONFIGURATIONERROR;
    }

    UA_DataSetWriter *prev;
    UA_StatusCode res = validateWriterConfig(psm, wg, NULL, dswConfig,
                                             UA_NodeId_isNull(&dataSet), &prev);
    if(res != UA_STATUSCODE_GOOD)
        return res;

    UA_PublishedDataSet *pds = NULL;

    if(!UA_NodeId_isNull(&dataSet)) {
        pds = UA_PublishedDataSet_find(psm, dataSet);
        if(!pds) {
            UA_LOG_WARNING_PUBSUB(psm->logging, wg,
                                  "Cannot add the DataSetWriter: "
                                  "The PublishedDataSet was not found");
            return UA_STATUSCODE_BADNOTFOUND;
        }
    }

    UA_DataSetWriter *dsw = (UA_DataSetWriter *)
        UA_calloc(1, sizeof(UA_DataSetWriter));
    if(!dsw)
        return UA_STATUSCODE_BADOUTOFMEMORY;

    dsw->head.componentType = UA_PUBSUBCOMPONENT_DATASETWRITER;
    dsw->linkedWriterGroup = wg;

    /* Copy the config into the new dataSetWriter */
    res = UA_DataSetWriterConfig_copy(dswConfig, &dsw->config);
    UA_CHECK_STATUS(res, UA_free(dsw); return res);

    if(pds) {
        /* Save the current version of the connected PublishedDataSet */
        dsw->connectedDataSetVersion = pds->dataSetMetaData.configurationVersion;

        /* Warn about structures containing strings with RawData encoding.
         * MaxStringLength padding is only applied for top-level
         * String/ByteString fields, not for strings nested inside
         * structures. */
        if(dswConfig->dataSetFieldContentMask &
           (u64)UA_DATASETFIELDCONTENTMASK_RAWDATA) {
            for(size_t i = 0; i < pds->dataSetMetaData.fieldsSize; i++) {
                const UA_FieldMetaData *fmd = &pds->dataSetMetaData.fields[i];
                const UA_DataType *type =
                    UA_findDataTypeWithCustom(&fmd->dataType,
                                              psm->drv.server->config.customDataTypes);
                if(type &&
                   (type->typeKind == UA_DATATYPEKIND_STRUCTURE ||
                    type->typeKind == UA_DATATYPEKIND_UNION ||
                    type->typeKind == UA_DATATYPEKIND_OPTSTRUCT) &&
                   typeContainsString(type, 0)) {
                    UA_LOG_WARNING_PUBSUB(psm->logging, wg,
                                          "DataSetWriter field %.*s uses a structure "
                                          "type that contains String/ByteString members. "
                                          "MaxStringLength padding is not applied for "
                                          "strings inside structures with RawData encoding.",
                                          (int)fmd->name.length, fmd->name.data);
                }
            }
        }

        if(psm->drv.server->config.pubSubConfig.enableDeltaFrames) {
            /* Initialize the queue for the last values */
            if(pds->fieldSize > 0) {
                dsw->lastSamples = (UA_DataSetWriterSample*)
                    UA_calloc(pds->fieldSize, sizeof(UA_DataSetWriterSample));
                if(!dsw->lastSamples) {
                    UA_DataSetWriterConfig_clear(&dsw->config);
                    UA_free(dsw);
                    return UA_STATUSCODE_BADOUTOFMEMORY;
                }
                dsw->lastSamplesCount = pds->fieldSize;
                for(size_t i = 0; i < dsw->lastSamplesCount; i++) {
                    UA_DataValue_init(&dsw->lastSamples[i].value);
                    dsw->lastSamples[i].valueChanged = false;
                }
            }
        }
        /* Connect PublishedDataSet with DataSetWriter */
        dsw->connectedDataSet = pds;
    } else {
        /* If the dataSet is NULL, we are adding a heartbeat writer */
        dsw->connectedDataSetVersion.majorVersion = 0;
        dsw->connectedDataSetVersion.minorVersion = 0;
        dsw->connectedDataSet = NULL;
    }

    insertWriter(wg, dsw, prev);
    wg->writersCount++;

    /* Add to the information model */
#ifdef UA_ENABLE_PUBSUB_INFORMATIONMODEL
    UA_WITH_PUBSUB_OWNER(psm->drv.server, res,
        addDataSetWriterRepresentation(psm->drv.server, dsw));
    if(res != UA_STATUSCODE_GOOD) {
        /* Do not leave a linked writer behind for a failed creation */
        UA_PubSubComponent_freeWithoutLifecycleCallback(psm, &dsw->head);
        return res;
    }
#else
    UA_PubSubManager_generateUniqueNodeId(psm, &dsw->head.identifier);
#endif

    /* Cache the log string */
    char tmpLogIdStr[128];
    mp_snprintf(tmpLogIdStr, 128, "%SDataSetWriter %N\t| ",
                dsw->linkedWriterGroup->head.logIdString,
                dsw->head.identifier);
    dsw->head.logIdString = UA_STRING_ALLOC(tmpLogIdStr);

    res = UA_PubSubComponent_finishCreate(psm, &dsw->head);
    if(res != UA_STATUSCODE_GOOD)
        return res;

    UA_LOG_INFO_PUBSUB(psm->logging, dsw,
                       "DataSetWriter created (State: %s)",
                       UA_PubSubState_name(dsw->head.state));

    if(writerIdentifier)
        UA_NodeId_copy(&dsw->head.identifier, writerIdentifier);

    /* Enable the DataSetReader immediately if the enabled flag is set */
    if(dswConfig->enabled)
        UA_DataSetWriter_setPubSubState(psm, dsw, UA_PUBSUBSTATE_OPERATIONAL);

    return res;
}

UA_StatusCode
UA_DataSetWriter_remove(UA_PubSubManager *psm, UA_DataSetWriter *dsw) {
    UA_LOCK_ASSERT(&psm->drv.server->serviceMutex);

    UA_WriterGroup *wg = dsw->linkedWriterGroup;
    UA_assert(wg);

    /* Check if the WriterGroup is enabled. Disallow removal in that case. */
    if(UA_PubSubState_isEnabled(wg->head.state)) {
        UA_LOG_WARNING_PUBSUB(psm->logging, dsw,
                              "Removal of the DataSetWriter not possible while "
                              "the WriterGroup is enabled");
        return UA_STATUSCODE_BADINTERNALERROR;
    }

#ifdef UA_ENABLE_PUBSUB_INFORMATIONMODEL
    if(!wg->deleteFlag) {
        UA_StatusCode res = checkPubSubNodeRemoval(psm, dsw->head.identifier);
        if(res != UA_STATUSCODE_GOOD)
            return res;
    }
#endif

    /* Check with the application if we can remove */
    UA_StatusCode res = UA_PubSubComponent_notifyLifecycle(psm->drv.server, &dsw->head, true);
    if(res != UA_STATUSCODE_GOOD)
        return res;

    /* Disable and signal to the application */
    UA_DataSetWriter_setPubSubState(psm, dsw, UA_PUBSUBSTATE_DISABLED);

    /* Remove from information model */
#ifdef UA_ENABLE_PUBSUB_INFORMATIONMODEL
    res = deletePubSubNode(psm, dsw->head.identifier);
    if(res != UA_STATUSCODE_GOOD)
        return res;
#endif

    /* Remove DataSetWriter from group */
    LIST_REMOVE(dsw, listEntry);
    wg->writersCount--;

    UA_LOG_INFO_PUBSUB(psm->logging, dsw, "Writer deleted");

    if(psm->drv.server->config.pubSubConfig.enableDeltaFrames) {
        /* Delete lastSamples store */
        for(size_t i = 0; i < dsw->lastSamplesCount; i++) {
            UA_DataValue_clear(&dsw->lastSamples[i].value);
        }
        UA_free(dsw->lastSamples);
        dsw->lastSamples = NULL;
        dsw->lastSamplesCount = 0;
    }

    UA_DataSetWriterConfig_clear(&dsw->config);
    UA_PubSubComponentHead_clear(&dsw->head);
    UA_free(dsw);

    return UA_STATUSCODE_GOOD;
}

/*********************************************************/
/*               PublishValues handling                  */
/*********************************************************/

static UA_StatusCode
syncLastSamples(UA_DataSetWriter *dsw, size_t fieldCount) {
    if(dsw->lastSamplesCount == fieldCount)
        return UA_STATUSCODE_GOOD;

    UA_DataSetWriterSample *newSamples = NULL;
    if(fieldCount > 0) {
        newSamples = (UA_DataSetWriterSample *)
            UA_calloc(fieldCount, sizeof(UA_DataSetWriterSample));
        if(!newSamples)
            return UA_STATUSCODE_BADOUTOFMEMORY;
    }

    for(size_t i = 0; i < dsw->lastSamplesCount; i++)
        UA_DataValue_clear(&dsw->lastSamples[i].value);
    UA_free(dsw->lastSamples);
    dsw->lastSamples = newSamples;
    dsw->lastSamplesCount = fieldCount;
    return UA_STATUSCODE_GOOD;
}

static void
applyFieldContentMask(const UA_DataSetWriter *dsw, UA_DataValue *value) {
    /* Deactivate statuscode? */
    if(((u64)dsw->config.dataSetFieldContentMask &
        (u64)UA_DATASETFIELDCONTENTMASK_STATUSCODE) == 0)
        value->hasStatus = false;

    /* Deactivate timestamps */
    if(((u64)dsw->config.dataSetFieldContentMask &
        (u64)UA_DATASETFIELDCONTENTMASK_SOURCETIMESTAMP) == 0)
        value->hasSourceTimestamp = false;
    if(((u64)dsw->config.dataSetFieldContentMask &
        (u64)UA_DATASETFIELDCONTENTMASK_SOURCEPICOSECONDS) == 0)
        value->hasSourcePicoseconds = false;
    if(((u64)dsw->config.dataSetFieldContentMask &
        (u64)UA_DATASETFIELDCONTENTMASK_SERVERTIMESTAMP) == 0)
        value->hasServerTimestamp = false;
    if(((u64)dsw->config.dataSetFieldContentMask &
        (u64)UA_DATASETFIELDCONTENTMASK_SERVERPICOSECONDS) == 0)
        value->hasServerPicoseconds = false;
}

/* RawData does not transmit the type. The receiver relies on the metadata. The
 * BuiltInType settles all but structures, which compare the DataType. Abstract
 * DataTypes have no concrete type to compare with. */
static UA_Boolean
matchesRawType(const UA_FieldMetaData *fmd, const UA_DataType *type) {
    if(!type)
        return false;
    if(fmd->builtInType == UA_DATATYPEKIND_VARIANT + 1)
        return true;
    UA_UInt32 kind = (type->typeKind == UA_DATATYPEKIND_ENUM) ?
        (UA_UInt32)UA_DATATYPEKIND_INT32 : type->typeKind;
    if(kind + 1 == fmd->builtInType && kind != UA_DATATYPEKIND_EXTENSIONOBJECT)
        return true;
    return UA_NodeId_equal(&type->typeId, &fmd->dataType);
}

/* RawData has no per-field status. Bad fields must still carry a value with
 * the shape and type described by the metadata (Part 14, Table 34). */
static UA_StatusCode
setRawDefaultValue(UA_PubSubManager *psm, const UA_DataSetField *field,
                   UA_DataValue *value) {
    /* Resolve the field type, including application-defined types, before
     * replacing the unusable value. */
    const UA_FieldMetaData *fmd = &field->fieldMetaData;
    const UA_DataType *type = UA_findDataTypeWithCustom(
        &fmd->dataType, psm->drv.server->config.customDataTypes);
    if(!type)
        return UA_STATUSCODE_BADTYPEMISMATCH;

    /* Create a zero-initialized scalar or array with the metadata's shape. */
    UA_Variant_clear(&value->value);
    value->hasValue = false;
    if(fmd->valueRank == UA_VALUERANK_SCALAR) {
        void *data = UA_new(type);
        if(!data)
            return UA_STATUSCODE_BADOUTOFMEMORY;
        UA_Variant_setScalar(&value->value, data, type);
    } else {
        size_t length = (fmd->arrayDimensionsSize > 0) ? 1 : 0;
        for(size_t i = 0; i < fmd->arrayDimensionsSize; i++) {
            UA_UInt32 dim = fmd->arrayDimensions[i];
            if(dim > 0 && length > SIZE_MAX / dim)
                return UA_STATUSCODE_BADOUTOFMEMORY;
            length *= dim;
        }

        /* Attach owned element storage and a copy of the array dimensions. */
        void *data = UA_Array_new(length, type);
        if(!data)
            return UA_STATUSCODE_BADOUTOFMEMORY;
        UA_Variant_setArray(&value->value, data, length, type);
        UA_StatusCode res = UA_Array_copy(
            fmd->arrayDimensions, fmd->arrayDimensionsSize,
            (void**)&value->value.arrayDimensions, &UA_TYPES[UA_TYPES_UINT32]);
        if(res != UA_STATUSCODE_GOOD)
            return res;
        value->value.arrayDimensionsSize = fmd->arrayDimensionsSize;
    }
    value->hasValue = true;
    return UA_STATUSCODE_GOOD;
}

static UA_StatusCode
UA_PubSubDataSetWriter_generateKeyFrameMessage(UA_PubSubManager *psm,
                                               UA_DataSetMessage *dataSetMessage,
                                               UA_DataSetWriter *dsw) {
    UA_PublishedDataSet *pds = dsw->connectedDataSet;
    if(!pds)
        return UA_STATUSCODE_BADNOTFOUND;

    if(psm->drv.server->config.pubSubConfig.enableDeltaFrames) {
        UA_StatusCode res = syncLastSamples(dsw, pds->fieldSize);
        if(res != UA_STATUSCODE_GOOD)
            return res;
    }

    /* Prepare DataSetMessageContent */
    dataSetMessage->header.dataSetMessageValid = true;
    dataSetMessage->header.dataSetMessageType = UA_DATASETMESSAGE_DATAKEYFRAME;
    dataSetMessage->fieldCount = pds->fieldSize;
    dataSetMessage->data.keyFrameFields = (UA_DataValue *)
            UA_Array_new(pds->fieldSize, &UA_TYPES[UA_TYPES_DATAVALUE]);
    if(!dataSetMessage->data.keyFrameFields)
        return UA_STATUSCODE_BADOUTOFMEMORY;

    /* Loop over the fields */
    size_t counter = 0;
    size_t badFields = 0;
    UA_Boolean raw = dataSetMessage->header.fieldEncoding == UA_FIELDENCODING_RAWDATA;
    UA_Boolean jsonVariant =
        dsw->linkedWriterGroup->config.encodingMimeType == UA_PUBSUB_ENCODING_JSON &&
        dataSetMessage->header.fieldEncoding == UA_FIELDENCODING_VARIANT;
    UA_DataSetField *dsf;
    TAILQ_FOREACH(dsf, &pds->fields, listEntry) {
        /* Sample the value */
        UA_DataValue *dfv = &dataSetMessage->data.keyFrameFields[counter];
        UA_PubSubDataSetField_sampleValue(psm, dsf, dfv);

        /* Aggregate before the content mask removes the field status. Variant
         * and DataValue in UADP retain Good in the header; JSON Variant raises
         * Uncertain because it cannot carry an uncertain field status. */
        UA_StatusCode fieldStatus = dfv->hasStatus ? dfv->status : UA_STATUSCODE_GOOD;
        if(raw && (UA_StatusCode_isBad(fieldStatus) ||
                   !matchesRawType(&dsf->fieldMetaData, dfv->value.type))) {
            badFields++;
            UA_StatusCode res = setRawDefaultValue(psm, dsf, dfv);
            if(res != UA_STATUSCODE_GOOD) {
                UA_DataSetMessage_clear(dataSetMessage);
                return res;
            }
        } else if((raw || jsonVariant) && UA_StatusCode_isUncertain(fieldStatus)) {
            dataSetMessage->header.status = UA_STATUSCODE_UNCERTAIN;
        }

        applyFieldContentMask(dsw, dfv);

        if(psm->drv.server->config.pubSubConfig.enableDeltaFrames) {
            /* Update lastValue store */
            UA_DataValue_clear(&dsw->lastSamples[counter].value);
            UA_DataValue_copy(dfv, &dsw->lastSamples[counter].value);
        }
        counter++;
    }

    /* Summarize substituted RawData fields: all Bad yields Bad; a mixture of
     * usable and substituted fields yields UncertainSubNormal. */
    if(badFields > 0)
        dataSetMessage->header.status = (badFields == pds->fieldSize) ?
            UA_STATUSCODE_BAD : UA_STATUSCODE_UNCERTAINSUBNORMAL;
    return UA_STATUSCODE_GOOD;
}

/* the input message is already initialized and that the method 
 * must not be called twice for the same message */
UA_StatusCode
UA_PubSubDataSetWriter_generateDeltaFrameMessage(UA_PubSubManager *psm,
                                                 UA_DataSetMessage *dsm,
                                                 UA_DataSetWriter *dsw) {
    UA_PublishedDataSet *pds = dsw->connectedDataSet;
    if(!pds)
        return UA_STATUSCODE_BADNOTFOUND;

    UA_StatusCode res = syncLastSamples(dsw, pds->fieldSize);
    if(res != UA_STATUSCODE_GOOD)
        return res;

    /* Prepare DataSetMessageContent */
    dsm->header.dataSetMessageValid = true;
    dsm->header.dataSetMessageType = UA_DATASETMESSAGE_DATADELTAFRAME;
    /* Spec 7.2.4.5.11: "RawField encoding shall only be applied to Data Key
     * Frame DataSetMessages." Force non-RawData encoding for delta frames
     * even if the RawData content mask is set. */
    if(dsw->config.dataSetFieldContentMask & (u64)UA_DATASETFIELDCONTENTMASK_RAWDATA) {
        if(dsw->config.dataSetFieldContentMask &
           ((u64)UA_DATASETFIELDCONTENTMASK_SOURCETIMESTAMP |
            (u64)UA_DATASETFIELDCONTENTMASK_SERVERTIMESTAMP |
            (u64)UA_DATASETFIELDCONTENTMASK_SERVERPICOSECONDS |
            (u64)UA_DATASETFIELDCONTENTMASK_SOURCEPICOSECONDS |
            (u64)UA_DATASETFIELDCONTENTMASK_STATUSCODE))
            dsm->header.fieldEncoding = UA_FIELDENCODING_DATAVALUE;
        else
            dsm->header.fieldEncoding = UA_FIELDENCODING_VARIANT;
    }
    if(pds->fieldSize == 0)
        return UA_STATUSCODE_GOOD;

    UA_DataSetField *dsf;
    UA_UInt16 counter = 0;
    TAILQ_FOREACH(dsf, &pds->fields, listEntry) {
        /* Sample the value */
        UA_DataValue value;
        UA_DataValue_init(&value);
        UA_PubSubDataSetField_sampleValue(psm, dsf, &value);

        /* Check if the value has changed */
        UA_DataSetWriterSample *ls = &dsw->lastSamples[counter];
        UA_Boolean changed = !UA_Variant_equal(&ls->value.value, &value.value);
        const UA_PublishedVariableDataType *params =
            &dsf->config.field.variable.publishParameters;
        if(changed && params->deadbandType == UA_DEADBANDTYPE_ABSOLUTE &&
           params->deadbandValue >= 0.0 && value.value.type &&
           value.value.type == ls->value.value.type &&
           UA_Variant_isScalar(&value.value) &&
           UA_Variant_isScalar(&ls->value.value)) {
            UA_Double difference = 0.0;
            UA_Boolean numeric = true;
#define UA_PUBSUB_ABS_DIFF_INT(TYPE) do {                                  \
    TYPE a = *(TYPE*)value.value.data;                                     \
    TYPE b = *(TYPE*)ls->value.value.data;                                 \
    UA_UInt64 magnitude = (a > b) ? (UA_UInt64)a - (UA_UInt64)b            \
                                  : (UA_UInt64)b - (UA_UInt64)a;            \
    difference = (UA_Double)magnitude;                                     \
} while(false)
#define UA_PUBSUB_ABS_DIFF_FLOAT(TYPE) do {                                \
    TYPE a = *(TYPE*)value.value.data;                                     \
    TYPE b = *(TYPE*)ls->value.value.data;                                 \
    difference = (a > b) ? (UA_Double)a - (UA_Double)b                    \
                         : (UA_Double)b - (UA_Double)a;                    \
} while(false)
            switch(value.value.type->typeKind) {
            case UA_DATATYPEKIND_SBYTE:  UA_PUBSUB_ABS_DIFF_INT(UA_SByte); break;
            case UA_DATATYPEKIND_BYTE:   UA_PUBSUB_ABS_DIFF_INT(UA_Byte); break;
            case UA_DATATYPEKIND_INT16:  UA_PUBSUB_ABS_DIFF_INT(UA_Int16); break;
            case UA_DATATYPEKIND_UINT16: UA_PUBSUB_ABS_DIFF_INT(UA_UInt16); break;
            case UA_DATATYPEKIND_INT32:  UA_PUBSUB_ABS_DIFF_INT(UA_Int32); break;
            case UA_DATATYPEKIND_UINT32: UA_PUBSUB_ABS_DIFF_INT(UA_UInt32); break;
            case UA_DATATYPEKIND_INT64:  UA_PUBSUB_ABS_DIFF_INT(UA_Int64); break;
            case UA_DATATYPEKIND_UINT64: UA_PUBSUB_ABS_DIFF_INT(UA_UInt64); break;
            case UA_DATATYPEKIND_FLOAT:  UA_PUBSUB_ABS_DIFF_FLOAT(UA_Float); break;
            case UA_DATATYPEKIND_DOUBLE: UA_PUBSUB_ABS_DIFF_FLOAT(UA_Double); break;
            default: numeric = false; break;
            }
#undef UA_PUBSUB_ABS_DIFF_INT
#undef UA_PUBSUB_ABS_DIFF_FLOAT
            /* NaN transitions remain observable; a deadband only filters
             * ordered numeric differences. */
            changed = !numeric || !(difference <= params->deadbandValue);
        }
        if(changed) {
            /* increase fieldCount for current delta message */
            dsm->fieldCount++;
            ls->valueChanged = true;

            /* Update last stored sample */
            UA_DataValue_clear(&ls->value);
            ls->value = value;
        } else {
            UA_DataValue_clear(&value);
            ls->valueChanged = false;
        }

        counter++;
    }

    /* Spec 6.2.4.3: "If no changes exist, the delta frame DataSetMessage shall
     * not be sent." Skip the delta frame entirely if no values changed. */
    if(dsm->fieldCount == 0)
        return UA_STATUSCODE_GOODNODATA;

    /* Allocate one entry per changed field. */
    UA_DataSetMessage_DeltaFrameField *deltaFields = (UA_DataSetMessage_DeltaFrameField *)
        UA_calloc(dsm->fieldCount, sizeof(UA_DataSetMessage_DeltaFrameField));
    if(!deltaFields)
        return UA_STATUSCODE_BADOUTOFMEMORY;

    dsm->data.deltaFrameFields = deltaFields;

    size_t currentDeltaField = 0;
    for(size_t i = 0; i < pds->fieldSize; i++) {
        if(!dsw->lastSamples[i].valueChanged)
            continue;

        UA_DataSetMessage_DeltaFrameField *dff = &deltaFields[currentDeltaField];

        dff->index = (UA_UInt16)i;
        UA_DataValue_copy(&dsw->lastSamples[i].value, &dff->value);

        /* Reset the changed flag */
        dsw->lastSamples[i].valueChanged = false;

        applyFieldContentMask(dsw, &dff->value);

        currentDeltaField++;
    }
    return UA_STATUSCODE_GOOD;
}

static void
prepareKeepAliveMessage(UA_DataSetMessage *dsm) {
    UA_DataSetMessageHeader header = dsm->header;
    UA_DataSetMessage_clear(dsm);
    dsm->header = header;
    dsm->header.dataSetMessageValid = true;
    dsm->header.dataSetMessageType = UA_DATASETMESSAGE_KEEPALIVE;
}

static size_t
dataSetMessageBinarySize(UA_DataSetWriter *dsw, UA_DataSetMessage *dsm) {
    PubSubEncodeCtx ctx;
    memset(&ctx, 0, sizeof(ctx));
    UA_DataSetMessage_EncodingMetaData emd;
    memset(&emd, 0, sizeof(emd));
    if(dsw->connectedDataSet) {
        emd.fields = dsw->connectedDataSet->dataSetMetaData.fields;
        emd.fieldsSize = dsw->connectedDataSet->dataSetMetaData.fieldsSize;
    }
    emd.dataSetWriterId = dsw->config.dataSetWriterId;
    return UA_DataSetMessage_calcSizeBinary(&ctx, &emd, dsm);
}

static UA_StatusCode
generateWriterMessage(UA_PubSubManager *psm, UA_DataSetWriter *dsw,
                      UA_DataSetMessage *dataSetMessage) {
    UA_EventLoop *el = psm->drv.server->config.eventLoop;

    /* Heartbeat message if no pds is connected */
    UA_PublishedDataSet *pds = dsw->connectedDataSet;

    /* The configuration Flags are included
     * inside the std. defined UA_UadpDataSetWriterMessageDataType */
    UA_UadpDataSetWriterMessageDataType defaultUadpConfiguration;
    UA_UadpDataSetWriterMessageDataType *dsm = NULL;
    UA_JsonDataSetWriterMessageDataType *jsonDsm = NULL;
    const UA_ExtensionObject *ms = &dsw->config.messageSettings;
    if(ms->content.decoded.type == &UA_TYPES[UA_TYPES_UADPDATASETWRITERMESSAGEDATATYPE]) {
        dsm = (UA_UadpDataSetWriterMessageDataType*)ms->content.decoded.data; /* type is UADP */
    } else if(ms->content.decoded.type == &UA_TYPES[UA_TYPES_JSONDATASETWRITERMESSAGEDATATYPE]) {
        jsonDsm = (UA_JsonDataSetWriterMessageDataType*)ms->content.decoded.data; /* type is JSON */
    } else {
        /* Create default flag configuration if no
         * UadpDataSetWriterMessageDataType was passed in */
        memset(&defaultUadpConfiguration, 0, sizeof(UA_UadpDataSetWriterMessageDataType));
        defaultUadpConfiguration.dataSetMessageContentMask = (UA_UadpDataSetMessageContentMask)
            ((u64)UA_UADPDATASETMESSAGECONTENTMASK_TIMESTAMP |
             (u64)UA_UADPDATASETMESSAGECONTENTMASK_MAJORVERSION |
             (u64)UA_UADPDATASETMESSAGECONTENTMASK_MINORVERSION);
        dsm = &defaultUadpConfiguration; /* type is UADP */
    }

    /* Use RawData when requested. Otherwise select DataValue for status or
     * timestamps, and Variant for values without these extra fields. */
    if(dsw->config.dataSetFieldContentMask &
       (u64)UA_DATASETFIELDCONTENTMASK_RAWDATA) {
        dataSetMessage->header.fieldEncoding = UA_FIELDENCODING_RAWDATA;
    } else if((u64)dsw->config.dataSetFieldContentMask &
              ((u64)UA_DATASETFIELDCONTENTMASK_SOURCETIMESTAMP |
               (u64)UA_DATASETFIELDCONTENTMASK_SERVERTIMESTAMP |
               (u64)UA_DATASETFIELDCONTENTMASK_SERVERPICOSECONDS |
               (u64)UA_DATASETFIELDCONTENTMASK_SOURCEPICOSECONDS |
               (u64)UA_DATASETFIELDCONTENTMASK_STATUSCODE)) {
        dataSetMessage->header.fieldEncoding = UA_FIELDENCODING_DATAVALUE;
    } else {
        dataSetMessage->header.fieldEncoding = UA_FIELDENCODING_VARIANT;
    }

    if(dsm) {
        /* Recheck placement settings before generation, including
         * configurations changed through application callbacks. */
        if(dsm->networkMessageNumber != 0 || dsm->dataSetOffset != 0)
            return UA_STATUSCODE_BADNOTSUPPORTED;

        /* Std: 'The DataSetMessageContentMask defines the flags for the content
         * of the DataSetMessage header.' */
        if((u64)dsm->dataSetMessageContentMask &
           (u64)UA_UADPDATASETMESSAGECONTENTMASK_MAJORVERSION) {
            dataSetMessage->header.configVersionMajorVersionEnabled = true;
            if(!pds) {
                /* Heartbeat */
                dataSetMessage->header.configVersionMajorVersion = 0;
            } else {
                dataSetMessage->header.configVersionMajorVersion =
                    pds->dataSetMetaData.configurationVersion.majorVersion;
            }
        }
        if((u64)dsm->dataSetMessageContentMask &
           (u64)UA_UADPDATASETMESSAGECONTENTMASK_MINORVERSION) {
            dataSetMessage->header.configVersionMinorVersionEnabled = true;
            if(!pds) {
                /* Heartbeat */
                dataSetMessage->header.configVersionMinorVersion = 0;
            } else {
                dataSetMessage->header.configVersionMinorVersion =
                    pds->dataSetMetaData.configurationVersion.minorVersion;
            }
        }

        if((u64)dsm->dataSetMessageContentMask &
           (u64)UA_UADPDATASETMESSAGECONTENTMASK_SEQUENCENUMBER) {
            dataSetMessage->header.dataSetMessageSequenceNrEnabled = true;
            dataSetMessage->header.dataSetMessageSequenceNr =
                (UA_UInt16)dsw->actualDataSetMessageSequenceCount;
        }

        if((u64)dsm->dataSetMessageContentMask &
           (u64)UA_UADPDATASETMESSAGECONTENTMASK_TIMESTAMP) {
            dataSetMessage->header.timestampEnabled = true;
            dataSetMessage->header.timestamp = el->dateTime_now(el);
        }

        /* The EventLoop clock has 100 ns resolution, so the remainder is zero.
         * PicoSeconds can only be included together with a Timestamp. */
        dataSetMessage->header.picoSeconds = 0;
        dataSetMessage->header.picoSecondsIncluded =
            dataSetMessage->header.timestampEnabled &&
            ((u64)dsm->dataSetMessageContentMask &
             (u64)UA_UADPDATASETMESSAGECONTENTMASK_PICOSECONDS) != 0;

        /* Include the overall status computed while sampling the fields. */
        if((u64)dsm->dataSetMessageContentMask &
           (u64)UA_UADPDATASETMESSAGECONTENTMASK_STATUS) {
            dataSetMessage->header.statusEnabled = true;
        }
    } else if(jsonDsm) {
        if((u64)jsonDsm->dataSetMessageContentMask &
           (u64)UA_JSONDATASETMESSAGECONTENTMASK_METADATAVERSION) {
            dataSetMessage->header.configVersionMajorVersionEnabled = true;
            dataSetMessage->header.configVersionMinorVersionEnabled = true;
            if(!pds) {
                /* Heartbeat */
                dataSetMessage->header.configVersionMajorVersion = 0;
                dataSetMessage->header.configVersionMinorVersion = 0;
            } else {
                dataSetMessage->header.configVersionMajorVersion =
                    pds->dataSetMetaData.configurationVersion.majorVersion;
                dataSetMessage->header.configVersionMinorVersion =
                    pds->dataSetMetaData.configurationVersion.minorVersion;
            }
       }

        if((u64)jsonDsm->dataSetMessageContentMask &
           (u64)UA_JSONDATASETMESSAGECONTENTMASK_SEQUENCENUMBER) {
            dataSetMessage->header.dataSetMessageSequenceNrEnabled = true;
            dataSetMessage->header.dataSetMessageSequenceNr =
                dsw->actualDataSetMessageSequenceCount;
        }

        if((u64)jsonDsm->dataSetMessageContentMask &
           (u64)UA_JSONDATASETMESSAGECONTENTMASK_TIMESTAMP) {
            dataSetMessage->header.timestampEnabled = true;
            dataSetMessage->header.timestamp = el->dateTime_now(el);
        }

        /* Include the overall status computed while sampling the fields. */
        if((u64)jsonDsm->dataSetMessageContentMask &
           (u64)UA_JSONDATASETMESSAGECONTENTMASK_STATUS) {
            dataSetMessage->header.statusEnabled = true;
        }
    }

    /* Set the sequence count. Automatically rolls over to zero */
    dsw->actualDataSetMessageSequenceCount++;

    if(!pds) {
        /* Prepare DataSetMessageContent for the heartbeat message */
        dataSetMessage->header.dataSetMessageValid = true;
        dataSetMessage->header.dataSetMessageType = UA_DATASETMESSAGE_DATAKEYFRAME;
        dataSetMessage->fieldCount = 0;
        return UA_STATUSCODE_GOOD;
    }

    /* JSON does not differ between deltaframes and keyframes, only keyframes
     * are currently used. */
    if(dsm && psm->drv.server->config.pubSubConfig.enableDeltaFrames &&
       dataSetMessage->header.fieldEncoding != UA_FIELDENCODING_RAWDATA) {
        /* Check if the PublishedDataSet version has changed -> if yes flush the
         * lastValue store and send a KeyFrame */
        if(dsw->lastSamplesCount != pds->fieldSize ||
           dsw->connectedDataSetVersion.majorVersion !=
           pds->dataSetMetaData.configurationVersion.majorVersion ||
           dsw->connectedDataSetVersion.minorVersion !=
           pds->dataSetMetaData.configurationVersion.minorVersion) {
            UA_StatusCode res = syncLastSamples(dsw, pds->fieldSize);
            if(res != UA_STATUSCODE_GOOD)
                return res;

            dsw->connectedDataSetVersion =
                pds->dataSetMetaData.configurationVersion;
            res = UA_PubSubDataSetWriter_generateKeyFrameMessage(psm, dataSetMessage, dsw);
            dsw->deltaFrameCounter = 0;
            return res;
        }

        /* Emit deltas only between scheduled key frames and only for datasets
         * with multiple fields. KeyFrameCount equal to one produces only key
         * frames. */
        if(pds->fieldSize > 1 && dsw->deltaFrameCounter > 0 &&
           dsw->deltaFrameCounter < dsw->config.keyFrameCount) {
            UA_StatusCode res =
                UA_PubSubDataSetWriter_generateDeltaFrameMessage(psm,
                                                                  dataSetMessage,
                                                                  dsw);
            if(res == UA_STATUSCODE_GOODNODATA) {
                /* Keep-alives announce the next data sequence number. Neither
                 * a keep-alive nor a suppressed delta consumes it. */
                dsw->actualDataSetMessageSequenceCount--;
                UA_WriterGroup *wg = dsw->linkedWriterGroup;
                UA_DateTime now = el->dateTime_nowMonotonic(el);
                if(wg->config.keepAliveTime <= 0.0 ||
                   dsw->lastDataSetMessageTime == 0 ||
                   now - dsw->lastDataSetMessageTime <
                       (UA_DateTime)(wg->config.keepAliveTime * UA_DATETIME_MSEC))
                    return res;
                prepareKeepAliveMessage(dataSetMessage);
                dsw->lastDataSetMessageTime = now;
                return UA_STATUSCODE_GOOD;
            }
            if(res != UA_STATUSCODE_GOOD)
                return res;

            UA_DataSetMessage keyFrame;
            memset(&keyFrame, 0, sizeof(keyFrame));
            /* Compare against the same samples used by the delta. Resampling
             * here would change the cache even if the key frame is discarded. */
            keyFrame.header = dataSetMessage->header;
            keyFrame.header.dataSetMessageType = UA_DATASETMESSAGE_DATAKEYFRAME;
            if(dsw->config.dataSetFieldContentMask &
               (u64)UA_DATASETFIELDCONTENTMASK_RAWDATA)
                keyFrame.header.fieldEncoding = UA_FIELDENCODING_RAWDATA;
            keyFrame.fieldCount = (UA_UInt16)dsw->lastSamplesCount;
            keyFrame.data.keyFrameFields = (UA_DataValue*)
                UA_Array_new(keyFrame.fieldCount, &UA_TYPES[UA_TYPES_DATAVALUE]);
            if(!keyFrame.data.keyFrameFields)
                return UA_STATUSCODE_BADOUTOFMEMORY;
            for(size_t i = 0; i < keyFrame.fieldCount; i++) {
                res = UA_DataValue_copy(&dsw->lastSamples[i].value,
                                        &keyFrame.data.keyFrameFields[i]);
                if(res != UA_STATUSCODE_GOOD) {
                    UA_DataSetMessage_clear(&keyFrame);
                    return res;
                }
                applyFieldContentMask(dsw, &keyFrame.data.keyFrameFields[i]);
            }
            size_t deltaSize = dataSetMessageBinarySize(dsw, dataSetMessage);
            size_t keySize = dataSetMessageBinarySize(dsw, &keyFrame);
            if(deltaSize == 0 || keySize == 0) {
                UA_DataSetMessage_clear(&keyFrame);
                return UA_STATUSCODE_BADENCODINGERROR;
            }
            if(deltaSize > keySize) {
                UA_DataSetMessage_clear(dataSetMessage);
                *dataSetMessage = keyFrame;
                dsw->deltaFrameCounter = 1;
            } else {
                UA_DataSetMessage_clear(&keyFrame);
                dsw->deltaFrameCounter++;
            }
            dsw->lastDataSetMessageTime = el->dateTime_nowMonotonic(el);
            return UA_STATUSCODE_GOOD;
        }

        dsw->deltaFrameCounter = 1;
    }

    UA_StatusCode res =
        UA_PubSubDataSetWriter_generateKeyFrameMessage(psm, dataSetMessage, dsw);
    if(res == UA_STATUSCODE_GOOD)
        dsw->lastDataSetMessageTime = el->dateTime_nowMonotonic(el);
    return res;
}

/* Publishing and offset computation sample in the writer's session. */
UA_StatusCode
UA_DataSetWriter_generateDataSetMessage(UA_PubSubManager *psm,
                                        UA_DataSetWriter *dsw,
                                        UA_DataSetMessage *dsm) {
    memset(dsm, 0, sizeof(*dsm));
    UA_Server *server = psm->drv.server;
    UA_StatusCode res = UA_PubSubComponent_pushSession(server, &dsw->head);
    if(res != UA_STATUSCODE_GOOD)
        return res;
    /* Reading a source can disable the writer, which releases its own hold.
     * Keep the DataSet and its fields until all samples are taken. */
    UA_PublishedDataSet *pds = dsw->connectedDataSet;
    if(pds)
        pds->configurationFreezeCounter++;
    res = generateWriterMessage(psm, dsw, dsm);
    if(pds)
        pds->configurationFreezeCounter--;
    popSession(server);
    return res;
}

/**************/
/* Server API */
/**************/

UA_StatusCode
UA_Server_getDataSetWriterConfig(UA_Server *server, const UA_NodeId dswId,
                                 UA_DataSetWriterConfig *config) {
    if(!server || !config)
        return UA_STATUSCODE_BADINVALIDARGUMENT;
    lockServer(server);
    UA_DataSetWriter *dsw = UA_DataSetWriter_find(getPSM(server), dswId);
    UA_StatusCode res = (dsw) ?
        UA_DataSetWriterConfig_copy(&dsw->config, config) : UA_STATUSCODE_BADNOTFOUND;
    unlockServer(server);
    return res;
}

UA_StatusCode
UA_Server_getDataSetWriterState(UA_Server *server, const UA_NodeId dswId,
                               UA_PubSubState *state) {
    if(!server || !state)
        return UA_STATUSCODE_BADINVALIDARGUMENT;
    lockServer(server);
    UA_DataSetWriter *dsw = UA_DataSetWriter_find(getPSM(server), dswId);
    UA_StatusCode res = UA_STATUSCODE_BADNOTFOUND;
    if(dsw) {
        *state = dsw->head.state;
        res = UA_STATUSCODE_GOOD;
    }
    unlockServer(server);
    return res;
}

UA_StatusCode
UA_Server_enableDataSetWriter(UA_Server *server, const UA_NodeId dswId) {
    if(!server)
        return UA_STATUSCODE_BADINVALIDARGUMENT;
    lockServer(server);
    UA_PubSubManager *psm = getPSM(server);
    UA_DataSetWriter *dsw = UA_DataSetWriter_find(psm, dswId);
    UA_StatusCode ret = (dsw) ?
        UA_DataSetWriter_setPubSubState(psm, dsw, UA_PUBSUBSTATE_OPERATIONAL) :
        UA_STATUSCODE_BADNOTFOUND;
    unlockServer(server);
    return ret;
}

UA_StatusCode
UA_Server_disableDataSetWriter(UA_Server *server, const UA_NodeId dswId) {
    if(!server)
        return UA_STATUSCODE_BADINVALIDARGUMENT;
    lockServer(server);
    UA_PubSubManager *psm = getPSM(server);
    UA_DataSetWriter *dsw = UA_DataSetWriter_find(psm, dswId);
    UA_StatusCode ret = (dsw) ?
        UA_DataSetWriter_setPubSubState(psm, dsw, UA_PUBSUBSTATE_DISABLED) :
        UA_STATUSCODE_BADNOTFOUND;
    unlockServer(server);
    return ret;
}

UA_StatusCode
UA_Server_addDataSetWriter(UA_Server *server,
                           const UA_NodeId writerGroup, const UA_NodeId dataSet,
                           const UA_DataSetWriterConfig *dataSetWriterConfig,
                           UA_NodeId *writerIdentifier) {
    if(!server || !dataSetWriterConfig)
        return UA_STATUSCODE_BADINVALIDARGUMENT;
    lockServer(server);
    UA_PubSubManager *psm = getPSM(server);
    if(!psm) {
        unlockServer(server);
        return UA_STATUSCODE_BADINTERNALERROR;
    }
    /* Delete the reserved IDs if the related session no longer exists. */
    UA_PubSubManager_freeIds(psm);
    UA_StatusCode res = UA_DataSetWriter_create(psm, writerGroup, dataSet,
                                                dataSetWriterConfig, writerIdentifier);
    unlockServer(server);
    return res;
}

UA_StatusCode
UA_Server_removeDataSetWriter(UA_Server *server, const UA_NodeId dswId) {
    if(!server)
        return UA_STATUSCODE_BADINVALIDARGUMENT;
    lockServer(server);
    UA_PubSubManager *psm = getPSM(server);
    UA_DataSetWriter *dsw = UA_DataSetWriter_find(psm, dswId);
    UA_StatusCode res = (dsw) ?
        UA_DataSetWriter_remove(psm, dsw) : UA_STATUSCODE_BADNOTFOUND;
    unlockServer(server);
    return res;
}

UA_StatusCode
UA_Server_updateDataSetWriterConfig(UA_Server *server, const UA_NodeId dswId,
                                    const UA_DataSetWriterConfig *config) {
    if(!server || !config)
        return UA_STATUSCODE_BADINVALIDARGUMENT;

    lockServer(server);

    UA_PubSubManager *psm = getPSM(server);
    UA_DataSetWriter *dsw = UA_DataSetWriter_find(psm, dswId);
    if(!dsw) {
        unlockServer(server);
        return UA_STATUSCODE_BADNOTFOUND;
    }

    if(UA_PubSubState_isEnabled(dsw->head.state)) {
        UA_LOG_ERROR_PUBSUB(psm->logging, dsw,
                            "The DataSetWriter must be disabled to update the config");
        unlockServer(server);
        return UA_STATUSCODE_BADINTERNALERROR;
    }

    UA_WriterGroup *wg = dsw->linkedWriterGroup;
    UA_DataSetWriter *prev;
    UA_StatusCode res = validateWriterConfig(psm, wg, dsw, config,
                                             !dsw->connectedDataSet, &prev);
    UA_DataSetWriterConfig newConfig;
    if(res == UA_STATUSCODE_GOOD)
        res = UA_DataSetWriterConfig_copy(config, &newConfig);
    if(res == UA_STATUSCODE_GOOD) {
        if(newConfig.dataSetWriterId != dsw->config.dataSetWriterId) {
            LIST_REMOVE(dsw, listEntry);
            insertWriter(wg, dsw, prev);
        }
        UA_DataSetWriterConfig_clear(&dsw->config);
        dsw->config = newConfig;
    }

    unlockServer(server);
    return res;
}

#endif /* UA_ENABLE_PUBSUB */
