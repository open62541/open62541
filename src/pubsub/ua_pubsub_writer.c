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

/* A stopped writer needs a fresh baseline, even if session entry failed.
 * Keep the wire sequence number continuous across a restart. */
static void
UA_DataSetWriter_stop(UA_DataSetWriter *dsw) {
    dsw->intervalsUntilKeyFrame = 0;
    UA_DataSetWriter_setConfigurationFrozen(dsw, false);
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
            UA_DataSetWriter_stop(dsw);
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
    /* Both state machines retain the baseline and the hold on the
     * PublishedDataSet across a pause. Other writers have their own holds. */
    if(UA_PubSubState_isEnabled(dsw->head.state))
        UA_DataSetWriter_setConfigurationFrozen(dsw, true);
    else
        UA_DataSetWriter_stop(dsw);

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

static void
clearLastSamples(UA_DataSetWriter *dsw) {
    for(size_t i = 0; i < dsw->lastSamplesCount; i++)
        UA_DataValue_clear(&dsw->lastSamples[i].value);
    UA_free(dsw->lastSamples);
    dsw->lastSamples = NULL;
    dsw->lastSamplesCount = 0;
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

    clearLastSamples(dsw);
    UA_DataSetWriterConfig_clear(&dsw->config);
    UA_PubSubComponentHead_clear(&dsw->head);
    UA_free(dsw);

    return UA_STATUSCODE_GOOD;
}

/*********************************************************/
/*               PublishValues handling                  */
/*********************************************************/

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

static UA_StatusCode
sampleKeyFrame(UA_PubSubManager *psm, UA_DataSetWriter *dsw,
               UA_DataSetMessage *dataSetMessage) {
    dataSetMessage->header.dataSetMessageValid = true;
    dataSetMessage->header.dataSetMessageType = UA_DATASETMESSAGE_DATAKEYFRAME;
    UA_PublishedDataSet *pds = dsw->connectedDataSet;
    if(!pds)
        return UA_STATUSCODE_GOOD; /* Heartbeat */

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
            /* RawData has no per-field status. Keep the declared type and
             * shape for an unusable sample (Part 14, Table 34). */
            UA_StatusCode res = UA_PubSubField_defaultValue(
                psm->drv.server, &dsf->fieldMetaData, &dfv->value);
            if(res != UA_STATUSCODE_GOOD)
                return res;
            dfv->hasValue = true;
        } else if((raw || jsonVariant) && UA_StatusCode_isUncertain(fieldStatus)) {
            dataSetMessage->header.status = UA_STATUSCODE_UNCERTAIN;
        }

        applyFieldContentMask(dsw->config.dataSetFieldContentMask, dfv);
        counter++;
    }

    /* Summarize substituted RawData fields: all Bad yields Bad; a mixture of
     * usable and substituted fields yields UncertainSubNormal. */
    if(badFields > 0)
        dataSetMessage->header.status = (badFields == pds->fieldSize) ?
            UA_STATUSCODE_BAD : UA_STATUSCODE_UNCERTAINSUBNORMAL;
    return UA_STATUSCODE_GOOD;
}

/* Compare only fields selected for transmission. Timestamps accompany a
 * change but do not trigger one. A numeric deadband never hides a change
 * in quality or the appearance or disappearance of a value. */
static UA_Boolean
fieldChanged(const UA_PublishedVariableDataType *params,
             const UA_DataValue *previous, const UA_DataValue *sample) {
    UA_StatusCode oldStatus = previous->hasStatus ? previous->status : UA_STATUSCODE_GOOD;
    UA_StatusCode newStatus = sample->hasStatus ? sample->status : UA_STATUSCODE_GOOD;
    if(oldStatus != newStatus || previous->hasValue != sample->hasValue)
        return true;
    if(UA_Variant_equal(&previous->value, &sample->value))
        return false;
    if(params->deadbandType != UA_DEADBANDTYPE_ABSOLUTE ||
       !(params->deadbandValue >= 0.0) || !sample->value.type ||
       sample->value.type != previous->value.type ||
       !UA_Variant_isScalar(&sample->value) || !UA_Variant_isScalar(&previous->value))
        return true;

    UA_Double difference;
    if(!UA_numericDifference(previous->value.data, sample->value.data,
                             sample->value.type, &difference))
        return true;
    /* NaN transitions remain observable. */
    return !(difference <= params->deadbandValue);
}

/* Both frames have a field count and encode changed values identically.
 * Compare just the delta indexes and extra flags byte against the fields
 * omitted from the delta. Stop as soon as the delta wins (including ties).
 * The header still describes a key frame here. */
static UA_Boolean
preferKeyFrame(const UA_DataSetWriter *dsw, const UA_DataSetMessageHeader *header,
               UA_UInt16 changes) {
    size_t overhead = sizeof(UA_UInt16) * (size_t)changes;
    if(!UA_DataSetMessageHeader_DataSetFlags2Enabled(header))
        overhead++;
    for(size_t i = 0; i < dsw->lastSamplesCount; i++) {
        const UA_DataSetWriterSample *sample = &dsw->lastSamples[i];
        if(sample->valueChanged)
            continue;
        size_t size = header->fieldEncoding == UA_FIELDENCODING_VARIANT ?
            UA_calcSizeBinary(&sample->value.value, &UA_TYPES[UA_TYPES_VARIANT], NULL) :
            UA_calcSizeBinary(&sample->value, &UA_TYPES[UA_TYPES_DATAVALUE], NULL);
        if(size >= overhead)
            return false;
        overhead -= size;
    }
    return true;
}

/* The cache owns the last published value of each field. Sample once,
 * retain the old value within the deadband and copy only the chosen frame
 * into the outgoing message. RawData never enters this path. */
static UA_StatusCode
sampleChanges(UA_PubSubManager *psm, UA_DataSetWriter *dsw, UA_DataSetMessage *dsm) {
    UA_UInt16 changes = 0;
    size_t index = 0;
    UA_DataSetField *field;
    TAILQ_FOREACH(field, &dsw->connectedDataSet->fields, listEntry) {
        UA_DataValue value;
        UA_DataValue_init(&value);
        UA_PubSubDataSetField_sampleValue(psm, field, &value);
        applyFieldContentMask(dsw->config.dataSetFieldContentMask, &value);
        UA_DataSetWriterSample *sample = &dsw->lastSamples[index++];
        sample->valueChanged = fieldChanged(&field->config.field.variable.publishParameters,
                                             &sample->value, &value);
        if(!sample->valueChanged) {
            UA_DataValue_clear(&value);
            continue;
        }
        UA_DataValue_clear(&sample->value);
        sample->value = value;
        changes++;
    }

    /* Part 14, 6.2.4.3: suppress empty delta frames. */
    if(changes == 0)
        return UA_STATUSCODE_GOODNODATA;

    dsm->header.dataSetMessageValid = true;
    UA_Boolean key = preferKeyFrame(dsw, &dsm->header, changes);
    if(key) {
        dsm->header.dataSetMessageType = UA_DATASETMESSAGE_DATAKEYFRAME;
        dsm->fieldCount = (UA_UInt16)dsw->lastSamplesCount;
        dsm->data.keyFrameFields = (UA_DataValue*)
            UA_Array_new(dsm->fieldCount, &UA_TYPES[UA_TYPES_DATAVALUE]);
        if(!dsm->data.keyFrameFields)
            return UA_STATUSCODE_BADOUTOFMEMORY;
    } else {
        dsm->header.dataSetMessageType = UA_DATASETMESSAGE_DATADELTAFRAME;
        dsm->fieldCount = changes;
        dsm->data.deltaFrameFields = (UA_DataSetMessage_DeltaFrameField*)
            UA_calloc(changes, sizeof(UA_DataSetMessage_DeltaFrameField));
        if(!dsm->data.deltaFrameFields)
            return UA_STATUSCODE_BADOUTOFMEMORY;
    }

    size_t deltaIndex = 0;
    for(size_t i = 0; i < dsw->lastSamplesCount; i++) {
        const UA_DataSetWriterSample *sample = &dsw->lastSamples[i];
        UA_DataValue *dst;
        if(key) {
            dst = &dsm->data.keyFrameFields[i];
        } else {
            if(!sample->valueChanged)
                continue;
            UA_DataSetMessage_DeltaFrameField *delta = &dsm->data.deltaFrameFields[deltaIndex++];
            delta->index = (UA_UInt16)i;
            dst = &delta->value;
        }
        UA_StatusCode res = UA_DataValue_copy(&sample->value, dst);
        if(res != UA_STATUSCODE_GOOD)
            return res;
    }
    return UA_STATUSCODE_GOOD;
}

static void
prepareHeader(UA_PubSubManager *psm, const UA_DataSetWriter *dsw,
              UA_DataSetMessageHeader *header) {
    header->fieldEncoding = fieldEncoding(dsw->config.dataSetFieldContentMask);
    const UA_ExtensionObject *ms = &dsw->config.messageSettings;
    if(UA_ExtensionObject_hasDecodedType(ms,
           &UA_TYPES[UA_TYPES_JSONDATASETWRITERMESSAGEDATATYPE])) {
        const UA_JsonDataSetWriterMessageDataType *settings =
            (const UA_JsonDataSetWriterMessageDataType*)ms->content.decoded.data;
        UA_UInt32 mask = settings->dataSetMessageContentMask;
        header->configVersionMajorVersionEnabled =
            (mask & UA_JSONDATASETMESSAGECONTENTMASK_METADATAVERSION) != 0;
        header->configVersionMinorVersionEnabled = header->configVersionMajorVersionEnabled;
        header->dataSetMessageSequenceNrEnabled =
            (mask & UA_JSONDATASETMESSAGECONTENTMASK_SEQUENCENUMBER) != 0;
        header->timestampEnabled = (mask & UA_JSONDATASETMESSAGECONTENTMASK_TIMESTAMP) != 0;
        header->statusEnabled = (mask & UA_JSONDATASETMESSAGECONTENTMASK_STATUS) != 0;
    } else {
        UA_UInt32 mask = UA_UADPDATASETMESSAGECONTENTMASK_TIMESTAMP |
            UA_UADPDATASETMESSAGECONTENTMASK_MAJORVERSION |
            UA_UADPDATASETMESSAGECONTENTMASK_MINORVERSION;
        if(UA_ExtensionObject_hasDecodedType(ms,
               &UA_TYPES[UA_TYPES_UADPDATASETWRITERMESSAGEDATATYPE])) {
            const UA_UadpDataSetWriterMessageDataType *settings =
                (const UA_UadpDataSetWriterMessageDataType*)ms->content.decoded.data;
            mask = settings->dataSetMessageContentMask;
        }
        prepareUadpHeader(header, mask);
    }

    const UA_ConfigurationVersionDataType *version = dsw->connectedDataSet ?
        &dsw->connectedDataSet->dataSetMetaData.configurationVersion : NULL;
    setHeaderVersionAndTime(psm->drv.server, header, version);
    if(header->dataSetMessageSequenceNrEnabled)
        header->dataSetMessageSequenceNr =
            dsw->linkedWriterGroup->config.encodingMimeType == UA_PUBSUB_ENCODING_JSON ?
            dsw->nextSequenceNumber : (UA_UInt16)dsw->nextSequenceNumber;
}

/* Only multi-field UADP writers with a delta period need a baseline.
 * Promoted fields on key frames come directly from the outgoing message. */
static UA_Boolean
usesDeltaFrames(const UA_PubSubManager *psm, const UA_DataSetWriter *dsw,
                const UA_DataSetMessageHeader *header) {
    return psm->drv.server->config.pubSubConfig.enableDeltaFrames &&
        dsw->connectedDataSet && dsw->connectedDataSet->fieldSize > 1 &&
        dsw->config.keyFrameCount > 1 &&
        dsw->linkedWriterGroup->config.encodingMimeType == UA_PUBSUB_ENCODING_UADP &&
        header->fieldEncoding != UA_FIELDENCODING_RAWDATA;
}

static UA_StatusCode
storeKeyFrameBaseline(UA_DataSetWriter *dsw, const UA_DataSetMessage *dsm) {
    if(dsw->lastSamplesCount != dsm->fieldCount) {
        clearLastSamples(dsw);
        dsw->lastSamples = (UA_DataSetWriterSample*)
            UA_calloc(dsm->fieldCount, sizeof(UA_DataSetWriterSample));
        if(!dsw->lastSamples)
            return UA_STATUSCODE_BADOUTOFMEMORY;
        dsw->lastSamplesCount = dsm->fieldCount;
    }
    for(size_t i = 0; i < dsm->fieldCount; i++) {
        UA_DataValue_clear(&dsw->lastSamples[i].value);
        UA_StatusCode res =
            UA_DataValue_copy(&dsm->data.keyFrameFields[i], &dsw->lastSamples[i].value);
        if(res != UA_STATUSCODE_GOOD)
            return res;
    }
    dsw->connectedDataSetVersion = dsw->connectedDataSet->dataSetMetaData.configurationVersion;
    return UA_STATUSCODE_GOOD;
}

static UA_StatusCode
sampleFrame(UA_PubSubManager *psm, UA_DataSetWriter *dsw,
            UA_DataSetMessage *dsm) {
    UA_PublishedDataSet *pds = dsw->connectedDataSet;
    if(!usesDeltaFrames(psm, dsw, &dsm->header)) {
        if(dsw->lastSamples)
            clearLastSamples(dsw);
        return sampleKeyFrame(psm, dsw, dsm);
    }

    /* A metadata change or a new period requires a fresh baseline. */
    if(!dsw->intervalsUntilKeyFrame ||
       dsw->lastSamplesCount != pds->fieldSize ||
       dsw->connectedDataSetVersion.majorVersion !=
           pds->dataSetMetaData.configurationVersion.majorVersion ||
       dsw->connectedDataSetVersion.minorVersion !=
           pds->dataSetMetaData.configurationVersion.minorVersion) {
        UA_StatusCode res = sampleKeyFrame(psm, dsw, dsm);
        return res == UA_STATUSCODE_GOOD ? storeKeyFrameBaseline(dsw, dsm) : res;
    }

    return sampleChanges(psm, dsw, dsm);
}

static UA_Boolean
keepAliveDue(UA_PubSubManager *psm, const UA_DataSetWriter *dsw) {
    UA_Double interval = dsw->linkedWriterGroup->config.keepAliveTime;
    if(!(interval > 0.0))
        return false;
    UA_EventLoop *el = psm->drv.server->config.eventLoop;
    UA_DateTime elapsed = el->dateTime_nowMonotonic(el) - dsw->lastDataSetMessageTime;
    return (UA_Double)elapsed / UA_DATETIME_MSEC >= interval;
}

static UA_StatusCode
preparePublication(UA_PubSubManager *psm, UA_DataSetWriter *dsw,
                   UA_DataSetMessage *dsm) {
    /* KeyFrameCount counts publishing intervals, including silent ones.
     * Only data (including a heartbeat) consumes a sequence number. */
    UA_StatusCode res = sampleFrame(psm, dsw, dsm);
    if(res == UA_STATUSCODE_GOODNODATA) {
        dsw->intervalsUntilKeyFrame--;
        if(!keepAliveDue(psm, dsw))
            return res;
        dsm->header.dataSetMessageValid = true;
        dsm->header.dataSetMessageType = UA_DATASETMESSAGE_KEEPALIVE;
    } else if(res != UA_STATUSCODE_GOOD) {
        dsw->intervalsUntilKeyFrame = 0; /* Rebuild after a sampling error */
        return res;
    } else if(dsm->header.dataSetMessageType == UA_DATASETMESSAGE_DATAKEYFRAME) {
        dsw->intervalsUntilKeyFrame = dsw->lastSamples ? dsw->config.keyFrameCount - 1 : 0;
    } else {
        dsw->intervalsUntilKeyFrame--;
    }

    if(dsm->header.dataSetMessageType != UA_DATASETMESSAGE_KEEPALIVE)
        dsw->nextSequenceNumber++;
    UA_EventLoop *el = psm->drv.server->config.eventLoop;
    dsw->lastDataSetMessageTime = el->dateTime_nowMonotonic(el);
    return UA_STATUSCODE_GOOD;
}

/* Publishing and offset computation sample in the writer's session. */
static UA_StatusCode
sampleWriter(UA_PubSubManager *psm, UA_DataSetWriter *dsw,
             UA_DataSetMessage *dsm, UA_Boolean layoutOnly) {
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
    prepareHeader(psm, dsw, &dsm->header);
    res = layoutOnly ? sampleKeyFrame(psm, dsw, dsm) :
        preparePublication(psm, dsw, dsm);
    if(pds)
        pds->configurationFreezeCounter--;
    popSession(server);
    if(res != UA_STATUSCODE_GOOD)
        UA_DataSetMessage_clear(dsm);
    return res;
}

UA_StatusCode
UA_DataSetWriter_sampleKeyFrame(UA_PubSubManager *psm, UA_DataSetWriter *dsw,
                                UA_DataSetMessage *dsm) {
    return sampleWriter(psm, dsw, dsm, true);
}

UA_StatusCode
UA_DataSetWriter_generateDataSetMessage(UA_PubSubManager *psm,
                                        UA_DataSetWriter *dsw,
                                        UA_DataSetMessage *dsm) {
    return sampleWriter(psm, dsw, dsm, false);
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
        /* The new writer settings may change the period or field encoding. */
        dsw->intervalsUntilKeyFrame = 0;
    }

    unlockServer(server);
    return res;
}

#endif /* UA_ENABLE_PUBSUB */
