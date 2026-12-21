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
 * Copyright 2025 (c) o6 Automation GmbH (Author: Julius Pfrommer)
 * Copyright 2026 (c) o6 Automation GmbH (Author: Andreas Ebner)
 */

#include <open62541/server_pubsub.h>
#include "ua_pubsub_internal.h"

#ifdef UA_ENABLE_PUBSUB /* conditional compilation */

static void
UA_DataSetField_clear(UA_DataSetField *field) {
    UA_DataSetFieldConfig_clear(&field->config);
    UA_NodeId_clear(&field->identifier);
    UA_NodeId_clear(&field->publishedDataSet);
    UA_FieldMetaData_clear(&field->fieldMetaData);
}

UA_StatusCode
UA_PublishedDataSetConfig_copy(const UA_PublishedDataSetConfig *src,
                               UA_PublishedDataSetConfig *dst) {
    UA_StatusCode res = UA_STATUSCODE_GOOD;
    memcpy(dst, src, sizeof(UA_PublishedDataSetConfig));
    res |= UA_String_copy(&src->name, &dst->name);
    res |= UA_NodeId_copy(&src->sessionId, &dst->sessionId);
    switch(src->publishedDataSetType) {
        case UA_PUBSUB_DATASET_PUBLISHEDITEMS:
            /* no additional items */
            break;

        case UA_PUBSUB_DATASET_PUBLISHEDITEMS_TEMPLATE:
            if(src->config.itemsTemplate.variablesToAddSize > 0) {
                dst->config.itemsTemplate.variablesToAdd = (UA_PublishedVariableDataType *)
                    UA_calloc(src->config.itemsTemplate.variablesToAddSize,
                              sizeof(UA_PublishedVariableDataType));
                if(!dst->config.itemsTemplate.variablesToAdd) {
                    res = UA_STATUSCODE_BADOUTOFMEMORY;
                    break;
                }
                dst->config.itemsTemplate.variablesToAddSize =
                    src->config.itemsTemplate.variablesToAddSize;
            }

            for(size_t i = 0; i < src->config.itemsTemplate.variablesToAddSize; i++) {
                res |= UA_PublishedVariableDataType_copy(&src->config.itemsTemplate.variablesToAdd[i],
                                                         &dst->config.itemsTemplate.variablesToAdd[i]);
            }
            res |= UA_DataSetMetaDataType_copy(&src->config.itemsTemplate.metaData,
                                               &dst->config.itemsTemplate.metaData);
            break;

        default:
            res = UA_STATUSCODE_BADINVALIDARGUMENT;
            break;
    }

    if(res != UA_STATUSCODE_GOOD)
        UA_PublishedDataSetConfig_clear(dst);
    return res;
}

UA_PublishedDataSet *
UA_PublishedDataSet_find(UA_PubSubManager *psm, const UA_NodeId id) {
    if(!psm)
        return NULL;
    UA_PublishedDataSet *tmpPDS = NULL;
    TAILQ_FOREACH(tmpPDS, &psm->publishedDataSets, listEntry) {
        if(UA_NodeId_equal(&id, &tmpPDS->head.identifier))
            break;
    }
    return tmpPDS;
}

UA_PublishedDataSet *
UA_PublishedDataSet_findByName(UA_PubSubManager *psm, const UA_String name) {
    if(!psm)
        return NULL;
    UA_PublishedDataSet *tmpPDS = NULL;
    TAILQ_FOREACH(tmpPDS, &psm->publishedDataSets, listEntry) {
        if(UA_String_equal(&name, &tmpPDS->config.name))
            break;
    }
    return tmpPDS;
}

void
UA_PublishedDataSetConfig_clear(UA_PublishedDataSetConfig *pdsConfig) {
    /* delete pds config */
    UA_String_clear(&pdsConfig->name);
    UA_NodeId_clear(&pdsConfig->sessionId);
    switch (pdsConfig->publishedDataSetType){
        case UA_PUBSUB_DATASET_PUBLISHEDITEMS:
            /* no additional items */
            break;
        case UA_PUBSUB_DATASET_PUBLISHEDITEMS_TEMPLATE:
            if(pdsConfig->config.itemsTemplate.variablesToAddSize > 0){
                for(size_t i = 0; i < pdsConfig->config.itemsTemplate.variablesToAddSize; i++){
                    UA_PublishedVariableDataType_clear(&pdsConfig->config.itemsTemplate.variablesToAdd[i]);
                }
                UA_free(pdsConfig->config.itemsTemplate.variablesToAdd);
            }
            UA_DataSetMetaDataType_clear(&pdsConfig->config.itemsTemplate.metaData);
            break;
        default:
            break;
    }
}

/* The fieldMetaData variable has to be cleaned up external in case of an error */
static UA_StatusCode
generateFieldMetaData(UA_PubSubManager *psm, UA_PublishedDataSet *pds,
                      UA_DataSetField *field) {
    if(field->config.dataSetFieldType != UA_PUBSUB_DATASETFIELD_VARIABLE)
        return UA_STATUSCODE_BADNOTSUPPORTED;

    UA_FieldMetaData *fmd = &field->fieldMetaData;
    const UA_DataSetVariableConfig *var = &field->config.field.variable;

    /* Name */
    UA_StatusCode res = UA_String_copy(&var->fieldNameAlias, &fmd->name);
    UA_CHECK_STATUS(res, return res);

    /* Description */
    res = UA_LocalizedText_copy(&var->description, &fmd->description);
    UA_CHECK_STATUS(res, return res);

    /* FieldFlags */
    if(var->promotedField)
        fmd->fieldFlags = UA_DATASETFIELDFLAGS_PROMOTEDFIELD;
    else
        fmd->fieldFlags = UA_DATASETFIELDFLAGS_NONE;

    /* DataType */
    res = readAttribute(psm->drv.server, &var->publishParameters.publishedVariable,
                        UA_ATTRIBUTEID_DATATYPE, &fmd->dataType);
    if(res != UA_STATUSCODE_GOOD) {
        UA_LOG_ERROR_PUBSUB(psm->logging, pds,
                            "PubSub meta data generation: Reading the DataType failed");
        return res;
    }

    /* BuiltinType */
    const UA_DataType *type =
        UA_findDataTypeWithCustom(&fmd->dataType,
                                  psm->drv.server->config.customDataTypes);
    if(!type) {
        /* (1) Abstract types always have the built-in type Variant since they
         * can result in different concrete types in a DataSetMessage. */
        fmd->builtInType = UA_DATATYPEKIND_VARIANT;
    } else if(type->typeKind == UA_DATATYPEKIND_ENUM) {
        /* (2) Enumeration DataTypes are encoded as Int32. */
        fmd->builtInType = UA_DATATYPEKIND_INT32;
    } else if(type->typeKind == UA_DATATYPEKIND_STRUCTURE ||
              type->typeKind == UA_DATATYPEKIND_OPTSTRUCT ||
              type->typeKind == UA_DATATYPEKIND_UNION) {
        /* (3) Structure and Union DataTypes are encoded as ExtensionObject. */
        fmd->builtInType = UA_DATATYPEKIND_EXTENSIONOBJECT;
    } else if(type->typeKind <= UA_DATATYPEKIND_DIAGNOSTICINFO) {
        /* (4) DataTypes derived from built-in types have the BuiltInType of the
         * corresponding base DataType. */
        fmd->builtInType = type->typeKind;
    } else {
        /* (5) OptionSet DataTypes are either encoded as one of the concrete
           UInteger DataTypes or as an instance of an OptionSetType in an
           ExtensionObject. */
        fmd->builtInType = UA_DATATYPEKIND_EXTENSIONOBJECT;
    }

    fmd->builtInType++; /* Go from UA_DataTypeKind to the builtin type index from Part 6 */

    /* ValueRank */
    res = readAttribute(psm->drv.server, &var->publishParameters.publishedVariable,
                        UA_ATTRIBUTEID_VALUERANK, &fmd->valueRank);
    if(res != UA_STATUSCODE_GOOD) {
        UA_LOG_ERROR_PUBSUB(psm->logging, pds,
                            "PubSub meta data generation: Reading the ValueRank failed");
        return res;
    }

    /* ArrayDimensions */
    UA_Variant value;
    UA_Variant_init(&value);
    res = readAttribute(psm->drv.server, &var->publishParameters.publishedVariable,
                        UA_ATTRIBUTEID_ARRAYDIMENSIONS, &value);
    if(res != UA_STATUSCODE_GOOD) {
        UA_LOG_ERROR_PUBSUB(psm->logging, pds,
                            "PubSub meta data generation: Reading the ArrayDimensions failed");
        return res;
    }
    fmd->arrayDimensions = (UA_UInt32*)value.data;
    fmd->arrayDimensionsSize = value.arrayLength;
    value.data = NULL;
    value.arrayLength = 0;
    UA_Variant_clear(&value);

    /* MaxStringLength */
    if(field->config.field.variable.maxStringLength > 0) {
        if(fmd->builtInType - 1 == UA_DATATYPEKIND_BYTESTRING ||
           fmd->builtInType - 1 == UA_DATATYPEKIND_STRING) {
            fmd->maxStringLength = field->config.field.variable.maxStringLength;
        } else {
            UA_LOG_ERROR_PUBSUB(psm->logging, pds,
                                "PubSub meta data generation: MaxStringLength with "
                                "incompatible DataType configured");
        }
    }

    /* DataSetFieldId */
    if(!UA_Guid_equal(&var->dataSetFieldId, &UA_GUID_NULL)) {
        fmd->dataSetFieldId = var->dataSetFieldId;
    } else {
        fmd->dataSetFieldId = UA_PubSubManager_generateUniqueGuid(psm);
    }

    /* Properties */
    fmd->properties = NULL;
    fmd->propertiesSize = 0;

    return UA_STATUSCODE_GOOD;
}

UA_DataSetFieldResult
UA_DataSetField_create(UA_PubSubManager *psm, const UA_NodeId publishedDataSet,
                       const UA_DataSetFieldConfig *fieldConfig,
                       UA_NodeId *fieldIdentifier) {
    UA_DataSetFieldResult result;
    memset(&result, 0, sizeof(UA_DataSetFieldResult));
    if(!fieldConfig) {
        result.result = UA_STATUSCODE_BADINVALIDARGUMENT;
        return result;
    }

    UA_PublishedDataSet *currDS =
        UA_PublishedDataSet_find(psm, publishedDataSet);
    if(!currDS) {
        result.result = UA_STATUSCODE_BADNOTFOUND;
        return result;
    }

    /* If currDS was found, psm != NULL */
    if(currDS->configurationFreezeCounter > 0) {
        UA_LOG_WARNING_PUBSUB(psm->logging, currDS,
                              "Adding DataSetField failed: PublishedDataSet already in use");
        result.result = UA_STATUSCODE_BADCONFIGURATIONERROR;
        return result;
    }

    if(currDS->config.publishedDataSetType != UA_PUBSUB_DATASET_PUBLISHEDITEMS &&
       currDS->config.publishedDataSetType != UA_PUBSUB_DATASET_PUBLISHEDITEMS_TEMPLATE) {
        result.result = UA_STATUSCODE_BADNOTIMPLEMENTED;
        return result;
    }

    /* Sampling can continue after the configuring session closes. */
    if(currentSession(psm->drv.server) != &psm->drv.server->adminSession &&
       fieldConfig->dataSetFieldType == UA_PUBSUB_DATASETFIELD_VARIABLE) {
        const UA_PublishedVariableDataType *source = &fieldConfig->field.variable.publishParameters;
        UA_ReadValueId item;
        UA_ReadValueId_init(&item);
        item.nodeId = source->publishedVariable;
        item.attributeId = source->attributeId;
        item.indexRange = source->indexRange;
        UA_DataValue dv;
        UA_DataValue_init(&dv);
        readNoAsync(psm->drv.server, UA_TIMESTAMPSTORETURN_NEITHER, &item, &dv);
        result.result = dv.hasStatus ? dv.status : UA_STATUSCODE_GOOD;
        UA_DataValue_clear(&dv);
        if(UA_StatusCode_isBad(result.result))
            return result;
    }

    UA_DataSetField *newField = (UA_DataSetField*)UA_calloc(1, sizeof(UA_DataSetField));
    if(!newField) {
        result.result = UA_STATUSCODE_BADINTERNALERROR;
        return result;
    }

    result.result = UA_DataSetFieldConfig_copy(fieldConfig, &newField->config);
    if(result.result != UA_STATUSCODE_GOOD) {
        UA_free(newField);
        return result;
    }

    result.result = UA_NodeId_copy(&currDS->head.identifier, &newField->publishedDataSet);
    if(result.result != UA_STATUSCODE_GOOD) {
        UA_DataSetField_clear(newField);
        UA_free(newField);
        return result;
    }

    /* Initialize the field metadata. Also generates a FieldId, if not given in config */
    result.result = generateFieldMetaData(psm, currDS, newField);
    if(result.result != UA_STATUSCODE_GOOD) {
        UA_DataSetField_clear(newField);
        UA_free(newField);
        return result;
    }

    /* Append to the metadata fields array. Point of last return. */
    result.result = UA_Array_appendCopy((void**)&currDS->dataSetMetaData.fields,
                                        &currDS->dataSetMetaData.fieldsSize,
                                        &newField->fieldMetaData,
                                        &UA_TYPES[UA_TYPES_FIELDMETADATA]);
    if(result.result != UA_STATUSCODE_GOOD) {
        UA_DataSetField_clear(newField);
        UA_free(newField);
        return result;
    }

    /* Copy the identifier from the metadata. Cannot fail with a guid NodeId. */
    newField->identifier = UA_NODEID_GUID(1, newField->fieldMetaData.dataSetFieldId);
    if(fieldIdentifier)
        UA_NodeId_copy(&newField->identifier, fieldIdentifier);

    /* Register the field. The order of DataSetFields should be the same in both
     * creating and publishing. So adding DataSetFields at the the end of the
     * DataSets using the TAILQ structure. */
    TAILQ_INSERT_TAIL(&currDS->fields, newField, listEntry);
    currDS->fieldSize++;

    if(newField->config.field.variable.promotedField)
        currDS->promotedFieldsCount++;

    /* Update major version of parent published data set */
    UA_EventLoop *el = psm->drv.server->config.eventLoop;
    currDS->dataSetMetaData.configurationVersion.majorVersion =
        UA_PubSubConfigurationVersionTimeDifference(el->dateTime_now(el));

    result.configurationVersion.majorVersion =
        currDS->dataSetMetaData.configurationVersion.majorVersion;
    result.configurationVersion.minorVersion =
        currDS->dataSetMetaData.configurationVersion.minorVersion;

    return result;
}

UA_DataSetFieldResult
UA_DataSetField_remove(UA_PubSubManager *psm, UA_DataSetField *currentField) {
    UA_DataSetFieldResult result;
    memset(&result, 0, sizeof(UA_DataSetFieldResult));

    if(!currentField) {
        result.result = UA_STATUSCODE_BADNOTFOUND;
        return result;
    }

    UA_PublishedDataSet *pds =
        UA_PublishedDataSet_find(psm, currentField->publishedDataSet);
    if(!pds) {
        result.result = UA_STATUSCODE_BADNOTFOUND;
        return result;
    }

    if(pds->configurationFreezeCounter > 0) {
        UA_LOG_WARNING_PUBSUB(psm->logging, pds,
                              "Remove DataSetField failed: PublishedDataSet is in use");
        result.result = UA_STATUSCODE_BADCONFIGURATIONERROR;
        return result;
    }

    /* Reduce the counters before the config is cleaned up */
    if(currentField->config.field.variable.promotedField)
        pds->promotedFieldsCount--;

    /* Remove field from DataSetMetaData */
    pds->dataSetMetaData.fieldsSize--;
    if(pds->dataSetMetaData.fieldsSize == 0) {
        UA_FieldMetaData_delete(pds->dataSetMetaData.fields);
        pds->dataSetMetaData.fields = NULL;
    } else {
        /* Clear entry and move later fields to fill the gap */
        size_t i = 0;
        for(; i < pds->dataSetMetaData.fieldsSize + 1; i++) {
            if(UA_Guid_equal(&currentField->fieldMetaData.dataSetFieldId,
                             &pds->dataSetMetaData.fields[i].dataSetFieldId))
                break;
        }
        UA_FieldMetaData_clear(&pds->dataSetMetaData.fields[i]);
        for(; i < pds->dataSetMetaData.fieldsSize; i++) {
            pds->dataSetMetaData.fields[i] = pds->dataSetMetaData.fields[i+1];
        }
    }

    /* Remove */
    pds->fieldSize--;
    TAILQ_REMOVE(&pds->fields, currentField, listEntry);
    UA_DataSetField_clear(currentField);
    UA_free(currentField);

    /* Update major version of PublishedDataSet */
    UA_EventLoop *el = psm->drv.server->config.eventLoop;
    pds->dataSetMetaData.configurationVersion.majorVersion =
        UA_PubSubConfigurationVersionTimeDifference(el->dateTime_now(el));

    result.configurationVersion.majorVersion =
        pds->dataSetMetaData.configurationVersion.majorVersion;
    result.configurationVersion.minorVersion =
        pds->dataSetMetaData.configurationVersion.minorVersion;

    return result;
}

UA_StatusCode
UA_DataSetFieldConfig_copy(const UA_DataSetFieldConfig *src,
                           UA_DataSetFieldConfig *dst) {
    if(src->dataSetFieldType != UA_PUBSUB_DATASETFIELD_VARIABLE)
        return UA_STATUSCODE_BADNOTSUPPORTED;
    memcpy(dst, src, sizeof(UA_DataSetFieldConfig));
    UA_StatusCode res = UA_STATUSCODE_GOOD;
    res |= UA_String_copy(&src->field.variable.fieldNameAlias,
                          &dst->field.variable.fieldNameAlias);
    res |= UA_PublishedVariableDataType_copy(&src->field.variable.publishParameters,
                                             &dst->field.variable.publishParameters);
    res |= UA_LocalizedText_copy(&src->field.variable.description,
                                   &dst->field.variable.description);
    if(res != UA_STATUSCODE_GOOD)
        UA_DataSetFieldConfig_clear(dst);
    return res;
}

UA_DataSetField *
UA_DataSetField_find(UA_PubSubManager *psm, const UA_NodeId id) {
    if(!psm)
        return NULL;
    UA_PublishedDataSet *tmpPDS;
    TAILQ_FOREACH(tmpPDS, &psm->publishedDataSets, listEntry) {
        UA_DataSetField *tmpField;
        TAILQ_FOREACH(tmpField, &tmpPDS->fields, listEntry) {
            if(UA_NodeId_equal(&id, &tmpField->identifier))
                return tmpField;
        }
    }
    return NULL;
}

void
UA_DataSetFieldConfig_clear(UA_DataSetFieldConfig *dataSetFieldConfig) {
    if(dataSetFieldConfig->dataSetFieldType == UA_PUBSUB_DATASETFIELD_VARIABLE) {
        UA_String_clear(&dataSetFieldConfig->field.variable.fieldNameAlias);
        UA_PublishedVariableDataType_clear(&dataSetFieldConfig->field.variable.publishParameters);
        UA_LocalizedText_clear(&dataSetFieldConfig->field.variable.description);
    }
}

/* Replace the value with a zero-initialized scalar or array of the field's
 * declared type. The caller supplies the quality for its particular use. */
UA_StatusCode
UA_PubSubField_defaultValue(UA_Server *server, const UA_FieldMetaData *fmd,
                            UA_Variant *value) {
    const UA_DataType *type =
        UA_findDataTypeWithCustom(&fmd->dataType, server->config.customDataTypes);
    if(!type)
        return UA_STATUSCODE_BADTYPEMISMATCH;

    UA_Variant_clear(value);
    if(fmd->valueRank == UA_VALUERANK_SCALAR) {
        void *data = UA_new(type);
        if(!data)
            return UA_STATUSCODE_BADOUTOFMEMORY;
        UA_Variant_setScalar(value, data, type);
        return UA_STATUSCODE_GOOD;
    }

    /* Preserve the declared shape, including zero-length dimensions. */
    size_t count = fmd->arrayDimensionsSize ? 1 : 0;
    for(size_t i = 0; i < fmd->arrayDimensionsSize; i++) {
        UA_UInt32 dim = fmd->arrayDimensions[i];
        if(dim && count > SIZE_MAX / dim)
            return UA_STATUSCODE_BADOUTOFMEMORY;
        count *= dim;
    }
    void *data = UA_Array_new(count, type);
    if(!data)
        return UA_STATUSCODE_BADOUTOFMEMORY;
    UA_Variant_setArray(value, data, count, type);
    UA_StatusCode res = UA_Array_copy(fmd->arrayDimensions, fmd->arrayDimensionsSize,
                                      (void**)&value->arrayDimensions, &UA_TYPES[UA_TYPES_UINT32]);
    if(res != UA_STATUSCODE_GOOD) {
        UA_Variant_clear(value);
        return res;
    }
    value->arrayDimensionsSize = fmd->arrayDimensionsSize;
    return UA_STATUSCODE_GOOD;
}

/* Obtain the latest value for a specific DataSetField. This method is currently
 * called inside the DataSetMessage generation process. */
void
UA_PubSubDataSetField_sampleValue(UA_PubSubManager *psm, UA_DataSetField *field,
                                  UA_DataValue *value) {
    UA_PublishedVariableDataType *params = &field->config.field.variable.publishParameters;

    UA_ReadValueId rvid;
    UA_ReadValueId_init(&rvid);
    rvid.nodeId = params->publishedVariable;
    rvid.attributeId = params->attributeId;
    rvid.indexRange = params->indexRange;
    UA_DataValue_init(value);
    readNoAsync(psm->drv.server, UA_TIMESTAMPSTORETURN_BOTH, &rvid, value);

    /* Table 79: a configured SubstituteValue replaces a Bad source value and
     * is explicitly marked UncertainSubstituteValue. */
    if(value->hasStatus && UA_StatusCode_isBad(value->status) &&
       params->substituteValue.type) {
        UA_Variant substitute;
        UA_Variant_init(&substitute);
        if(UA_Variant_copy(&params->substituteValue, &substitute) ==
           UA_STATUSCODE_GOOD) {
            UA_Variant_clear(&value->value);
            value->value = substitute;
            value->hasValue = true;
            value->status = UA_STATUSCODE_UNCERTAINSUBSTITUTEVALUE;
            value->hasStatus = true;
        }
    }
}

UA_AddPublishedDataSetResult
UA_PublishedDataSet_create(UA_PubSubManager *psm,
                           const UA_PublishedDataSetConfig *publishedDataSetConfig,
                           UA_NodeId *pdsIdentifier) {
    UA_AddPublishedDataSetResult result = {UA_STATUSCODE_BADINVALIDARGUMENT, 0, NULL, {0, 0}};
    if(!psm) {
        result.addResult = UA_STATUSCODE_BADINTERNALERROR;
        return result;
    }

    if(!publishedDataSetConfig) {
        UA_LOG_ERROR(psm->logging, UA_LOGCATEGORY_PUBSUB,
                     "PublishedDataSet creation failed. No config passed in.");
        return result;
    }

    if(publishedDataSetConfig->publishedDataSetType != UA_PUBSUB_DATASET_PUBLISHEDITEMS &&
       publishedDataSetConfig->publishedDataSetType != UA_PUBSUB_DATASET_PUBLISHEDITEMS_TEMPLATE) {
        UA_LOG_ERROR(psm->logging, UA_LOGCATEGORY_PUBSUB,
                     "PublishedDataSet creation failed. Unsupported PublishedDataSet type.");
        return result;
    }

    if(UA_String_isEmpty(&publishedDataSetConfig->name)) {
        /* DataSet has to have a valid name */
        UA_LOG_ERROR(psm->logging, UA_LOGCATEGORY_PUBSUB,
                     "PublishedDataSet creation failed. Invalid name.");
        return result;
    }

    if(UA_PublishedDataSet_findByName(psm, publishedDataSetConfig->name)) {
        /* DataSet name has to be unique in the publisher */
        UA_LOG_ERROR(psm->logging, UA_LOGCATEGORY_PUBSUB,
                     "PublishedDataSet creation failed. DataSet with the same name already exists.");
        result.addResult = UA_STATUSCODE_BADBROWSENAMEDUPLICATED;
        return result;
    }

    /* Allocate the published dataset and attach its owned configuration. */
    UA_PublishedDataSet *newPDS = (UA_PublishedDataSet *)
        UA_calloc(1, sizeof(UA_PublishedDataSet));
    if(!newPDS) {
        UA_LOG_ERROR(psm->logging, UA_LOGCATEGORY_PUBSUB,
                     "PublishedDataSet creation failed. Out of Memory.");
        result.addResult = UA_STATUSCODE_BADOUTOFMEMORY;
        return result;
    }
    TAILQ_INIT(&newPDS->fields);

    newPDS->head.componentType = UA_PUBSUBCOMPONENT_PUBLISHEDDATASET;

    UA_PublishedDataSetConfig *newConfig = &newPDS->config;

    /* Deep copy the given connection config */
    UA_StatusCode res = UA_PublishedDataSetConfig_copy(publishedDataSetConfig, newConfig);
    if(res != UA_STATUSCODE_GOOD){
        UA_free(newPDS);
        UA_LOG_ERROR(psm->logging, UA_LOGCATEGORY_PUBSUB,
                     "PublishedDataSet creation failed. Configuration copy failed.");
        result.addResult = UA_STATUSCODE_BADINTERNALERROR;
        return result;
    }


    /* Fill the DataSetMetaData */
    UA_EventLoop *el = psm->drv.server->config.eventLoop;
    result.configurationVersion.majorVersion =
        UA_PubSubConfigurationVersionTimeDifference(el->dateTime_now(el));
    result.configurationVersion.minorVersion =
        UA_PubSubConfigurationVersionTimeDifference(el->dateTime_now(el));
    switch(newConfig->publishedDataSetType) {
    case UA_PUBSUB_DATASET_PUBLISHEDEVENTS_TEMPLATE:
    case UA_PUBSUB_DATASET_PUBLISHEDEVENTS:
        res = UA_STATUSCODE_BADNOTSUPPORTED;
        break;
    case UA_PUBSUB_DATASET_PUBLISHEDITEMS:
        newPDS->dataSetMetaData.configurationVersion.majorVersion =
            UA_PubSubConfigurationVersionTimeDifference(el->dateTime_now(el));
        newPDS->dataSetMetaData.configurationVersion.minorVersion =
            UA_PubSubConfigurationVersionTimeDifference(el->dateTime_now(el));
        newPDS->dataSetMetaData.description = UA_LOCALIZEDTEXT_ALLOC("", "");
        newPDS->dataSetMetaData.dataSetClassId = UA_GUID_NULL;
        res = UA_String_copy(&newConfig->name, &newPDS->dataSetMetaData.name);
        break;
    case UA_PUBSUB_DATASET_PUBLISHEDITEMS_TEMPLATE:
        if(newConfig->config.itemsTemplate.metaData.fieldsSize !=
           newConfig->config.itemsTemplate.variablesToAddSize)
            res = UA_STATUSCODE_BADINVALIDARGUMENT;
        break;
    default:
        res = UA_STATUSCODE_BADINTERNALERROR;
    }

    /* Abort? */
    result.addResult = res;
    if(result.addResult != UA_STATUSCODE_GOOD) {
        UA_PublishedDataSetConfig_clear(newConfig);
        UA_free(newPDS);
        return result;
    }

    /* Insert into the queue of the manager */
    TAILQ_INSERT_TAIL(&psm->publishedDataSets, newPDS, listEntry);
    psm->publishedDataSetsSize++;

#ifdef UA_ENABLE_PUBSUB_INFORMATIONMODEL
    /* Create representation and unique id */
    UA_WITH_PUBSUB_OWNER(psm->drv.server, result.addResult,
        addPublishedDataItemsRepresentation(psm->drv.server, newPDS));
    if(result.addResult != UA_STATUSCODE_GOOD) {
        UA_PublishedDataSet_remove(psm, newPDS);
        return result;
    }
#else
    /* Generate unique nodeId */
    UA_PubSubManager_generateUniqueNodeId(psm, &newPDS->head.identifier);
#endif

    /* Cache the log string */
    char tmpLogIdStr[128];
    mp_snprintf(tmpLogIdStr, 128, "PublishedDataset %N\t| ", newPDS->head.identifier);
    newPDS->head.logIdString = UA_STRING_ALLOC(tmpLogIdStr);

    UA_LOG_INFO_PUBSUB(psm->logging, newPDS, "DataSet created");

    /* A template supplies both the field contract and the published variables.
     * Build and validate every field before exposing the completed dataset. */
    if(newConfig->publishedDataSetType == UA_PUBSUB_DATASET_PUBLISHEDITEMS_TEMPLATE) {
        UA_PublishedDataItemsTemplateConfig *t = &newConfig->config.itemsTemplate;
        for(size_t i = 0; i < t->variablesToAddSize; i++) {
            UA_FieldMetaData *metadata = &t->metaData.fields[i];
            UA_DataSetFieldConfig fc;
            memset(&fc, 0, sizeof(fc));
            fc.dataSetFieldType = UA_PUBSUB_DATASETFIELD_VARIABLE;
            fc.field.variable.fieldNameAlias = metadata->name;
            fc.field.variable.description = metadata->description;
            fc.field.variable.promotedField =
                (metadata->fieldFlags & UA_DATASETFIELDFLAGS_PROMOTEDFIELD) != 0;
            fc.field.variable.maxStringLength = metadata->maxStringLength;
            fc.field.variable.publishParameters = t->variablesToAdd[i];
            result.addResult = UA_DataSetField_create(psm, newPDS->head.identifier,
                                                      &fc, NULL).result;
            if(result.addResult != UA_STATUSCODE_GOOD)
                break;
            UA_DataSetField *field = TAILQ_FIRST(&newPDS->fields);
            while(TAILQ_NEXT(field, listEntry))
                field = TAILQ_NEXT(field, listEntry);
            if(!UA_NodeId_equal(&metadata->dataType, &field->fieldMetaData.dataType) ||
               metadata->builtInType != field->fieldMetaData.builtInType ||
               (field->fieldMetaData.valueRank != UA_VALUERANK_ANY &&
                !(field->fieldMetaData.valueRank == UA_VALUERANK_SCALAR_OR_ONE_DIMENSION &&
                  (metadata->valueRank == UA_VALUERANK_SCALAR || metadata->valueRank == 1)) &&
                metadata->valueRank != field->fieldMetaData.valueRank)) {
                result.addResult = UA_STATUSCODE_BADTYPEMISMATCH;
                break;
            }
            UA_FieldMetaData_clear(&field->fieldMetaData);
            result.addResult = UA_FieldMetaData_copy(metadata, &field->fieldMetaData);
            if(result.addResult != UA_STATUSCODE_GOOD)
                break;
            /* The contract's FieldId can be shared by multiple datasets.
             * Keep the generated native component identifier globally unique. */
        }
        if(result.addResult == UA_STATUSCODE_GOOD) {
            UA_DataSetMetaDataType_clear(&newPDS->dataSetMetaData);
            result.addResult = UA_DataSetMetaDataType_copy(&t->metaData,
                                                          &newPDS->dataSetMetaData);
        }
        if(result.addResult != UA_STATUSCODE_GOOD) {
            UA_PublishedDataSet_remove(psm, newPDS);
            return result;
        }
        result.configurationVersion = t->metaData.configurationVersion;
    }

    /* Return the created identifier */
    if(pdsIdentifier) {
        result.addResult = UA_NodeId_copy(&newPDS->head.identifier, pdsIdentifier);
        if(result.addResult != UA_STATUSCODE_GOOD)
            UA_PublishedDataSet_remove(psm, newPDS);
    }
    return result;
}

UA_StatusCode
UA_PublishedDataSet_remove(UA_PubSubManager *psm, UA_PublishedDataSet *pds) {
    if(pds->configurationFreezeCounter > 0) {
        UA_LOG_WARNING_PUBSUB(psm->logging, pds,
                              "Cannot remove PublishedDataSet failed while in use");
        return UA_STATUSCODE_BADCONFIGURATIONERROR;
    }

    UA_StatusCode res;
#ifdef UA_ENABLE_PUBSUB_INFORMATIONMODEL
    res = checkPubSubNodeRemoval(psm, pds->head.identifier);
    if(res != UA_STATUSCODE_GOOD)
        return res;
#endif

    /* The connected DataSetWriters are removed with the PDS. A writer can only
     * be removed while its WriterGroup is disabled. Check this for all writers
     * before anything is changed. */
    UA_PubSubConnection *conn;
    TAILQ_FOREACH(conn, &psm->connections, listEntry) {
        UA_WriterGroup *wg;
        LIST_FOREACH(wg, &conn->writerGroups, listEntry) {
            UA_DataSetWriter *dsw;
            LIST_FOREACH(dsw, &wg->writers, listEntry) {
                if(dsw->connectedDataSet != pds)
                    continue;
                if(UA_PubSubState_isEnabled(wg->head.state)) {
                    UA_LOG_WARNING_PUBSUB(psm->logging, pds,
                                          "Cannot remove the PublishedDataSet while "
                                          "the WriterGroup of a connected "
                                          "DataSetWriter is enabled");
                    return UA_STATUSCODE_BADINVALIDSTATE;
                }
#ifdef UA_ENABLE_PUBSUB_INFORMATIONMODEL
                res = checkPubSubNodeRemoval(psm, dsw->head.identifier);
                if(res != UA_STATUSCODE_GOOD)
                    return res;
#endif
            }
        }
    }

    /* Remove the connected writers. The PDS must not be freed while a writer
     * still points to it. */
    TAILQ_FOREACH(conn, &psm->connections, listEntry) {
        UA_WriterGroup *wg;
        LIST_FOREACH(wg, &conn->writerGroups, listEntry) {
            UA_DataSetWriter *dsw, *tmpWriter;
            LIST_FOREACH_SAFE(dsw, &wg->writers, listEntry, tmpWriter) {
                if(dsw->connectedDataSet != pds)
                    continue;
                res = UA_DataSetWriter_remove(psm, dsw);
                if(res != UA_STATUSCODE_GOOD) {
                    UA_LOG_WARNING_PUBSUB(psm->logging, pds,
                                          "Cannot remove the PublishedDataSet. "
                                          "Removing a connected DataSetWriter "
                                          "failed with %s", UA_StatusCode_name(res));
                    return res;
                }
            }
        }
    }

#ifdef UA_ENABLE_PUBSUB_INFORMATIONMODEL
    res = deletePubSubNode(psm, pds->head.identifier);
    if(res != UA_STATUSCODE_GOOD)
        return res;
#endif

    UA_LOG_INFO_PUBSUB(psm->logging, pds, "PublishedDataSet deleted");

    /* Unlink from the server */
    TAILQ_REMOVE(&psm->publishedDataSets, pds, listEntry);
    psm->publishedDataSetsSize--;

    /* Clean up the PublishedDataSet */
    UA_DataSetField *field, *tmpField;
    TAILQ_FOREACH_SAFE(field, &pds->fields, listEntry, tmpField) {
        UA_DataSetField_clear(field);
        TAILQ_REMOVE(&pds->fields, field, listEntry);
        UA_free(field);
    }
    UA_PublishedDataSetConfig_clear(&pds->config);
    UA_DataSetMetaDataType_clear(&pds->dataSetMetaData);
    UA_PubSubComponentHead_clear(&pds->head);
    UA_free(pds);

    return UA_STATUSCODE_GOOD;
}

UA_SubscribedDataSet *
UA_SubscribedDataSet_find(UA_PubSubManager *psm, const UA_NodeId id) {
    if(!psm)
        return NULL;
    UA_SubscribedDataSet *sds;
    TAILQ_FOREACH(sds, &psm->subscribedDataSets, listEntry) {
        if(UA_NodeId_equal(&id, &sds->head.identifier))
            return sds;
    }
    return NULL;
}

UA_SubscribedDataSet *
UA_SubscribedDataSet_findByName(UA_PubSubManager *psm, const UA_String name) {
    if(!psm)
        return NULL;
    UA_SubscribedDataSet *sds;
    TAILQ_FOREACH(sds, &psm->subscribedDataSets, listEntry) {
        if(UA_String_equal(&name, &sds->config.name))
            return sds;
    }
    return NULL;
}

UA_StatusCode
UA_SubscribedDataSetConfig_copy(const UA_SubscribedDataSetConfig *src,
                                UA_SubscribedDataSetConfig *dst) {
    UA_StatusCode res = UA_STATUSCODE_GOOD;
    memcpy(dst, src, sizeof(UA_SubscribedDataSetConfig));
    res = UA_DataSetMetaDataType_copy(&src->dataSetMetaData, &dst->dataSetMetaData);
    res |= UA_String_copy(&src->name, &dst->name);
    res |= UA_NodeId_copy(&src->sessionId, &dst->sessionId);
    if(src->subscribedDataSetType == UA_PUBSUB_SDS_TARGET) {
        res |= UA_TargetVariablesDataType_copy(&src->subscribedDataSet.target,
                                               &dst->subscribedDataSet.target);
    }
    if(res != UA_STATUSCODE_GOOD)
        UA_SubscribedDataSetConfig_clear(dst);
    return res;
}

void
UA_SubscribedDataSetConfig_clear(UA_SubscribedDataSetConfig *sdsConfig) {
    UA_String_clear(&sdsConfig->name);
    UA_NodeId_clear(&sdsConfig->sessionId);
    UA_DataSetMetaDataType_clear(&sdsConfig->dataSetMetaData);
    UA_TargetVariablesDataType_clear(&sdsConfig->subscribedDataSet.target);
}

static UA_StatusCode
addSubscribedDataSet(UA_PubSubManager *psm,
                     const UA_SubscribedDataSetConfig *sdsConfig,
                     UA_NodeId *sdsIdentifier) {
    if(!psm)
        return UA_STATUSCODE_BADINTERNALERROR;

    UA_LOCK_ASSERT(&psm->drv.server->serviceMutex);

    if(!sdsConfig) {
        UA_LOG_ERROR(psm->logging, UA_LOGCATEGORY_PUBSUB,
                     "SubscribedDataSet creation failed. No config passed in.");
        return UA_STATUSCODE_BADINVALIDARGUMENT;
    }

    UA_StatusCode access = checkTargetVariables(psm->drv.server, &sdsConfig->subscribedDataSet.target);
    if(access != UA_STATUSCODE_GOOD)
        return access;

    UA_SubscribedDataSetConfig tmpSubscribedDataSetConfig;
    memset(&tmpSubscribedDataSetConfig, 0, sizeof(UA_SubscribedDataSetConfig));
    UA_StatusCode res = UA_SubscribedDataSetConfig_copy(sdsConfig,
                                                        &tmpSubscribedDataSetConfig);
    if(res != UA_STATUSCODE_GOOD){
        UA_LOG_ERROR(psm->logging, UA_LOGCATEGORY_PUBSUB,
                     "SubscribedDataSet creation failed. Configuration copy failed.");
        return res;
    }

    /* Allocate the standalone subscribed dataset and attach its owned config.
     */
    UA_SubscribedDataSet *newSubscribedDataSet = (UA_SubscribedDataSet *)
            UA_calloc(1, sizeof(UA_SubscribedDataSet));
    if(!newSubscribedDataSet) {
        UA_SubscribedDataSetConfig_clear(&tmpSubscribedDataSetConfig);
        UA_LOG_ERROR(psm->logging, UA_LOGCATEGORY_PUBSUB,
                     "SubscribedDataSet creation failed. Out of Memory.");
        return UA_STATUSCODE_BADOUTOFMEMORY;
    }

    newSubscribedDataSet->head.componentType = UA_PUBSUBCOMPONENT_SUBSCRIBEDDDATASET;
    newSubscribedDataSet->config = tmpSubscribedDataSetConfig;
    newSubscribedDataSet->connectedReader = NULL;

    TAILQ_INSERT_TAIL(&psm->subscribedDataSets, newSubscribedDataSet, listEntry);
    psm->subscribedDataSetsSize++;

#ifdef UA_ENABLE_PUBSUB_INFORMATIONMODEL
    UA_WITH_PUBSUB_OWNER(psm->drv.server, res,
        addSubscribedDataSetRepresentation(psm->drv.server, newSubscribedDataSet));
    if(res != UA_STATUSCODE_GOOD) {
        UA_SubscribedDataSet_remove(psm, newSubscribedDataSet);
        return res;
    }
#else
    UA_PubSubManager_generateUniqueNodeId(psm, &newSubscribedDataSet->head.identifier);
#endif

    if(sdsIdentifier)
        UA_NodeId_copy(&newSubscribedDataSet->head.identifier, sdsIdentifier);

    return UA_STATUSCODE_GOOD;
}

UA_StatusCode
UA_SubscribedDataSet_remove(UA_PubSubManager *psm, UA_SubscribedDataSet *sds) {
    if(sds->connectedReader) {
#ifdef UA_ENABLE_PUBSUB_INFORMATIONMODEL
        UA_StatusCode check = checkPubSubNodeRemoval(psm, sds->head.identifier);
        if(check != UA_STATUSCODE_GOOD)
            return check;
#endif
        UA_StatusCode res = UA_DataSetReader_remove(psm, sds->connectedReader);
        if(res != UA_STATUSCODE_GOOD)
            return res;
    }

#ifdef UA_ENABLE_PUBSUB_INFORMATIONMODEL
    UA_StatusCode res = deletePubSubNode(psm, sds->head.identifier);
    if(res != UA_STATUSCODE_GOOD)
        return res;
#endif

    /* Unlink from the server */
    TAILQ_REMOVE(&psm->subscribedDataSets, sds, listEntry);
    psm->subscribedDataSetsSize--;

    /* Clean up */
    UA_SubscribedDataSetConfig_clear(&sds->config);
    UA_PubSubComponentHead_clear(&sds->head);
    UA_free(sds);
    return UA_STATUSCODE_GOOD;
}

/**************/
/* Server API */
/**************/

UA_StatusCode
UA_Server_getPublishedDataSetConfig(UA_Server *server, const UA_NodeId pdsId,
                                    UA_PublishedDataSetConfig *config) {
    if(!server || !config)
        return UA_STATUSCODE_BADINVALIDARGUMENT;
    lockServer(server);
    UA_PublishedDataSet *pds = UA_PublishedDataSet_find(getPSM(server), pdsId);
    UA_StatusCode res = (pds) ?
        UA_PublishedDataSetConfig_copy(&pds->config, config) : UA_STATUSCODE_BADNOTFOUND;
    unlockServer(server);
    return res;
}

UA_StatusCode
UA_Server_getPublishedDataSetMetaData(UA_Server *server, const UA_NodeId pdsId,
                                      UA_DataSetMetaDataType *metaData) {
    if(!server || !metaData)
        return UA_STATUSCODE_BADINVALIDARGUMENT;
    lockServer(server);
    UA_PublishedDataSet *pds = UA_PublishedDataSet_find(getPSM(server), pdsId);
    UA_StatusCode res = (pds) ?
        UA_DataSetMetaDataType_copy(&pds->dataSetMetaData, metaData) : UA_STATUSCODE_BADNOTFOUND;
    unlockServer(server);
    return res;
}

UA_DataSetFieldResult
UA_Server_addDataSetField(UA_Server *server, const UA_NodeId publishedDataSet,
                          const UA_DataSetFieldConfig *fieldConfig,
                          UA_NodeId *fieldIdentifier) {
    UA_DataSetFieldResult res;
    if(!server || !fieldConfig) {
        memset(&res, 0, sizeof(UA_DataSetFieldResult));
        res.result = UA_STATUSCODE_BADINVALIDARGUMENT;
        return res;
    }
    lockServer(server);
    res = UA_DataSetField_create(getPSM(server), publishedDataSet, fieldConfig, fieldIdentifier);
    unlockServer(server);
    return res;
}

UA_DataSetFieldResult
UA_Server_removeDataSetField(UA_Server *server, const UA_NodeId dsf) {
    UA_DataSetFieldResult res;
    if(!server) {
        memset(&res, 0, sizeof(UA_DataSetFieldResult));
        res.result = UA_STATUSCODE_BADINVALIDARGUMENT;
        return res;
    }
    lockServer(server);
    UA_PubSubManager *psm = getPSM(server);
    UA_DataSetField *field = UA_DataSetField_find(psm, dsf);
    res = UA_DataSetField_remove(psm, field);
    unlockServer(server);
    return res;
}

UA_StatusCode
UA_Server_getDataSetFieldConfig(UA_Server *server, const UA_NodeId dsfId,
                                UA_DataSetFieldConfig *config) {
    if(!server || !config)
        return UA_STATUSCODE_BADINVALIDARGUMENT;
    lockServer(server);
    UA_DataSetField *dsf = UA_DataSetField_find(getPSM(server), dsfId);
    UA_StatusCode res = (dsf) ?
        UA_DataSetFieldConfig_copy(&dsf->config, config) : UA_STATUSCODE_BADNOTFOUND;
    unlockServer(server);
    return res;
}

UA_AddPublishedDataSetResult
UA_Server_addPublishedDataSet(UA_Server *server,
                              const UA_PublishedDataSetConfig *publishedDataSetConfig,
                              UA_NodeId *pdsIdentifier) {
    UA_AddPublishedDataSetResult res;
    if(!server || !publishedDataSetConfig) {
        memset(&res, 0, sizeof(UA_AddPublishedDataSetResult));
        res.addResult = UA_STATUSCODE_BADINTERNALERROR;
        return res;
    }
    lockServer(server);
    res = UA_PublishedDataSet_create(getPSM(server), publishedDataSetConfig, pdsIdentifier);
    unlockServer(server);
    return res;
}

UA_StatusCode
removePublishedDataSet(UA_Server *server, const UA_NodeId pdsId) {
    UA_LOCK_ASSERT(&server->serviceMutex);
    UA_PubSubManager *psm = getPSM(server);
    UA_PublishedDataSet *pds = UA_PublishedDataSet_find(psm, pdsId);
    UA_StatusCode res = (pds) ?
        UA_PublishedDataSet_remove(psm, pds) : UA_STATUSCODE_BADNOTFOUND;
    return res;
}

UA_StatusCode
UA_Server_removePublishedDataSet(UA_Server *server, const UA_NodeId pdsId) {
    if(!server)
        return UA_STATUSCODE_BADINVALIDARGUMENT;
    lockServer(server);
    UA_StatusCode res = removePublishedDataSet(server, pdsId);
    unlockServer(server);
    return res;
}

UA_StatusCode
UA_Server_addSubscribedDataSet(UA_Server *server,
                               const UA_SubscribedDataSetConfig *sdsConfig,
                               UA_NodeId *sdsIdentifier) {
    if(!server || !sdsConfig)
        return UA_STATUSCODE_BADINVALIDARGUMENT;
    lockServer(server);
    UA_StatusCode res = addSubscribedDataSet(getPSM(server), sdsConfig, sdsIdentifier);
    unlockServer(server);
    return res;
}

UA_StatusCode
UA_Server_removeSubscribedDataSet(UA_Server *server, const UA_NodeId sdsId) {
    if(!server)
        return UA_STATUSCODE_BADINVALIDARGUMENT;
    lockServer(server);
    UA_PubSubManager *psm = getPSM(server);
    UA_SubscribedDataSet *sds = UA_SubscribedDataSet_find(psm, sdsId);
    UA_StatusCode res = UA_STATUSCODE_BADNOTFOUND;
    if(sds)
        res = UA_SubscribedDataSet_remove(psm, sds);
    unlockServer(server);
    return res;
}

UA_StatusCode
UA_Server_getSubscribedDataSetConfig(UA_Server *server, const UA_NodeId id,
                                    UA_SubscribedDataSetConfig *config) {
    if(!server || !config)
        return UA_STATUSCODE_BADINVALIDARGUMENT;
    lockServer(server);
    UA_SubscribedDataSet *dataset = UA_SubscribedDataSet_find(getPSM(server), id);
    UA_StatusCode res = dataset ? UA_SubscribedDataSetConfig_copy(&dataset->config, config)
                               : UA_STATUSCODE_BADNOTFOUND;
    unlockServer(server);
    return res;
}

/* Stage and validate a replacement before touching the existing dataset. */
UA_StatusCode
UA_Server_updatePublishedDataSetConfig(UA_Server *server, const UA_NodeId id,
                                      const UA_PublishedDataSetConfig *config) {
    if(!server || !config)
        return UA_STATUSCODE_BADINVALIDARGUMENT;
    lockServer(server);
    UA_PubSubManager *psm = getPSM(server);
    UA_PublishedDataSet *current = UA_PublishedDataSet_find(psm, id);
    UA_StatusCode res = UA_STATUSCODE_GOOD;
    if(!current) { res = UA_STATUSCODE_BADNOTFOUND; goto done; }
    if(current->configurationFreezeCounter) { res = UA_STATUSCODE_BADINVALIDSTATE; goto done; }
    if(!UA_String_equal(&config->name, &current->config.name)) {
        res = UA_STATUSCODE_BADINVALIDARGUMENT; goto done;
    }
    if(config->publishedDataSetType == UA_PUBSUB_DATASET_PUBLISHEDITEMS &&
       current->config.publishedDataSetType == UA_PUBSUB_DATASET_PUBLISHEDITEMS) {
        /* Keep the existing fields when only the execution session changes. */
        UA_NodeId sessionId;
        res = UA_NodeId_copy(&config->sessionId, &sessionId);
        if(res == UA_STATUSCODE_GOOD) {
            UA_NodeId_clear(&current->config.sessionId);
            current->config.sessionId = sessionId;
        }
        goto done;
    }

    /* Create a replacement under a temporary name so validation and
     * allocation can fail without changing the live dataset. */
    UA_PublishedDataSetConfig stagedConfig = *config;
    char name[64];
    UA_Guid guid = UA_Guid_random();
    int nameLength = mp_snprintf(name, sizeof(name), "update-" UA_PRINTF_GUID_FORMAT,
                                 UA_PRINTF_GUID_DATA(guid));
    if(nameLength < 0 || (size_t)nameLength >= sizeof(name)) {
        res = UA_STATUSCODE_BADINTERNALERROR;
        goto done;
    }
    stagedConfig.name = UA_STRING(name);
    UA_NodeId stagedId = UA_NODEID_NULL;
    res = UA_PublishedDataSet_create(psm, &stagedConfig, &stagedId).addResult;
    if(res != UA_STATUSCODE_GOOD)
        goto done;
    UA_PublishedDataSet *staged = UA_PublishedDataSet_find(psm, stagedId);

    /* Prepare the new parent ids for both sets of fields before moving them. */
    size_t count = (size_t)current->fieldSize + staged->fieldSize;
    UA_NodeId *parents = (UA_NodeId*)UA_Array_new(count, &UA_TYPES[UA_TYPES_NODEID]);
    if(!parents) { res = UA_STATUSCODE_BADOUTOFMEMORY; goto cleanup; }
    for(size_t i = 0; i < count; i++) {
        res = UA_NodeId_copy(i < current->fieldSize ? &stagedId : &id, &parents[i]);
        if(res != UA_STATUSCODE_GOOD) {
            UA_Array_delete(parents, count, &UA_TYPES[UA_TYPES_NODEID]);
            goto cleanup;
        }
    }

    /* Exchange the field lists and transfer each prepared parent id into its
     * field. The temporary dataset takes ownership of the old fields. */
    UA_PublishedDataSet temporary;
    TAILQ_INIT(&temporary.fields);
    UA_DataSetField *field;
    size_t index = 0;
    while((field = TAILQ_FIRST(&current->fields))) {
        TAILQ_REMOVE(&current->fields, field, listEntry);
        UA_NodeId_clear(&field->publishedDataSet);
        field->publishedDataSet = parents[index++];
        TAILQ_INSERT_TAIL(&temporary.fields, field, listEntry);
    }
    while((field = TAILQ_FIRST(&staged->fields))) {
        TAILQ_REMOVE(&staged->fields, field, listEntry);
        UA_NodeId_clear(&field->publishedDataSet);
        field->publishedDataSet = parents[index++];
        TAILQ_INSERT_TAIL(&current->fields, field, listEntry);
    }
    while((field = TAILQ_FIRST(&temporary.fields))) {
        TAILQ_REMOVE(&temporary.fields, field, listEntry);
        TAILQ_INSERT_TAIL(&staged->fields, field, listEntry);
    }
    /* NodeId ownership moved into the fields. Also handle the empty-array sentinel. */
    UA_Array_delete(parents, 0, &UA_TYPES[UA_TYPES_NODEID]);

    /* Exchange configuration and metadata while preserving each dataset's
     * name. */
#define SWAP_DATASET_MEMBER(member, type) do { \
    type tmp = current->member; current->member = staged->member; staged->member = tmp; \
} while(0)
    SWAP_DATASET_MEMBER(config, UA_PublishedDataSetConfig);
    SWAP_DATASET_MEMBER(config.name, UA_String); /* Keep each dataset's identity. */
    SWAP_DATASET_MEMBER(dataSetMetaData, UA_DataSetMetaDataType);
    SWAP_DATASET_MEMBER(fieldSize, UA_UInt16);
    SWAP_DATASET_MEMBER(promotedFieldsCount, UA_UInt16);
#undef SWAP_DATASET_MEMBER
 cleanup:
    /* Remove the staged dataset, which owns the old content after a
     * successful exchange or the uncommitted replacement after a failure. */
    UA_PublishedDataSet_remove(psm, staged);
    UA_NodeId_clear(&stagedId);
 done:
    unlockServer(server);
    return res;
}

static UA_Boolean
sameSubscribedMapping(const UA_SubscribedDataSetConfig *a,
                      const UA_SubscribedDataSetConfig *b) {
    return UA_DataSetMetaDataType_equal(&a->dataSetMetaData, &b->dataSetMetaData) &&
        UA_TargetVariablesDataType_equal(&a->subscribedDataSet.target,
                                          &b->subscribedDataSet.target);
}

UA_StatusCode
UA_Server_updateSubscribedDataSetConfig(UA_Server *server, const UA_NodeId id,
                                       const UA_SubscribedDataSetConfig *config) {
    if(!server || !config)
        return UA_STATUSCODE_BADINVALIDARGUMENT;
    lockServer(server);
    UA_StatusCode access = checkTargetVariables(server, &config->subscribedDataSet.target);
    if(access != UA_STATUSCODE_GOOD) {
        unlockServer(server);
        return access;
    }
    UA_PubSubManager *psm = getPSM(server);
    UA_SubscribedDataSet *dataset = UA_SubscribedDataSet_find(psm, id);
    UA_StatusCode res = UA_STATUSCODE_GOOD;
    if(!dataset) { res = UA_STATUSCODE_BADNOTFOUND; goto done; }
    if(!UA_String_equal(&config->name, &dataset->config.name) ||
       config->subscribedDataSetType != UA_PUBSUB_SDS_TARGET ||
       config->dataSetMetaData.fieldsSize != config->subscribedDataSet.target.targetVariablesSize) {
        res = UA_STATUSCODE_BADINVALIDARGUMENT; goto done;
    }
    if(dataset->connectedReader && UA_PubSubState_isEnabled(dataset->connectedReader->head.state)) {
        res = UA_STATUSCODE_BADINVALIDSTATE; goto done;
    }
    UA_SubscribedDataSetConfig copy = {0};
    res = UA_SubscribedDataSetConfig_copy(config, &copy);
    if(res != UA_STATUSCODE_GOOD)
        goto done;
    /* Sessions are inherited at execution time. Only a change to the
     * DataSet mapping should replace reader-specific targets and history. */
    if(dataset->connectedReader && !sameSubscribedMapping(&dataset->config, &copy)) {
        UA_DataSetReaderConfig reader = dataset->connectedReader->config;
        reader.dataSetMetaData = copy.dataSetMetaData;
        reader.subscribedDataSet.target = copy.subscribedDataSet.target;
        res = updateDataSetReaderConfig(server, dataset->connectedReader->head.identifier, &reader);
        if(res != UA_STATUSCODE_GOOD) {
            UA_SubscribedDataSetConfig_clear(&copy);
            goto done;
        }
    }
    UA_SubscribedDataSetConfig_clear(&dataset->config);
    dataset->config = copy;
 done:
    unlockServer(server);
    return res;
}

#endif /* UA_ENABLE_PUBSUB */
