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

void
UA_DataSetField_delete(UA_DataSetField *field) {
    UA_DataSetFieldConfig_clear(&field->config);
    UA_NodeId_clear(&field->identifier);
    UA_free(field);
}

/* Templates describe the initial fields. The live fields and metadata own
 * the resulting contract, so keep only the common settings on the DataSet. */
static UA_StatusCode
copyDataSetSettings(const UA_PublishedDataSetConfig *src, UA_PublishedDataSetConfig *dst) {
    memset(dst, 0, sizeof(*dst));
    dst->publishedDataSetType = src->publishedDataSetType;
    dst->context = src->context;
    UA_StatusCode res = UA_String_copy(&src->name, &dst->name);
    UA_CHECK_STATUS(res, return res);
    res = UA_NodeId_copy(&src->sessionId, &dst->sessionId);
    if(res != UA_STATUSCODE_GOOD)
        UA_String_clear(&dst->name);
    return res;
}

UA_StatusCode
UA_PublishedDataSet_getPublishedVariables(const UA_PublishedDataSet *pds, size_t *size,
                                          UA_PublishedVariableDataType **variables) {
    const UA_DataType *type = &UA_TYPES[UA_TYPES_PUBLISHEDVARIABLEDATATYPE];
    size_t count = pds->dataSetMetaData.fieldsSize;
    UA_PublishedVariableDataType *vars = (UA_PublishedVariableDataType*)UA_Array_new(count, type);
    if(!vars)
        return UA_STATUSCODE_BADOUTOFMEMORY;

    size_t i = 0;
    const UA_DataSetField *field;
    TAILQ_FOREACH(field, &pds->fields, listEntry) {
        UA_StatusCode res = UA_PublishedVariableDataType_copy(
            &field->config.field.variable.publishParameters, &vars[i++]);
        if(res != UA_STATUSCODE_GOOD) {
            UA_Array_delete(vars, count, type);
            return res;
        }
    }
    *variables = vars;
    *size = count;
    return UA_STATUSCODE_GOOD;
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
        if(!tmpPDS->head.removalPrepared && UA_String_equal(&name, &tmpPDS->config.name))
            break;
    }
    return tmpPDS;
}

void
UA_PublishedDataSetConfig_clear(UA_PublishedDataSetConfig *pdsConfig) {
    UA_String_clear(&pdsConfig->name);
    UA_NodeId_clear(&pdsConfig->sessionId);
    if(pdsConfig->publishedDataSetType == UA_PUBSUB_DATASET_PUBLISHEDITEMS_TEMPLATE) {
        UA_PublishedDataItemsTemplateConfig *t = &pdsConfig->config.itemsTemplate;
        UA_Array_delete(t->variablesToAdd, t->variablesToAddSize,
                        &UA_TYPES[UA_TYPES_PUBLISHEDVARIABLEDATATYPE]);
        UA_DataSetMetaDataType_clear(&t->metaData);
    }
    memset(pdsConfig, 0, sizeof(*pdsConfig));
}

/* Read the live type and shape for ordinary fields and template validation.
 * File imports also check that the source attributes are readable, but keep
 * the complete serialized layout supplied by the engineering tool. */
static UA_StatusCode
readFieldType(UA_PubSubManager *psm, UA_PublishedDataSet *pds,
              const UA_DataSetVariableConfig *var, UA_FieldMetaData *fmd) {
    UA_StatusCode res;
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

    return UA_STATUSCODE_GOOD;
}

/* Complete a new field's metadata only for a local append. */
static UA_StatusCode
completeFieldMetaData(UA_PubSubManager *psm, UA_PublishedDataSet *pds,
                      UA_DataSetVariableConfig *var, UA_FieldMetaData *fmd) {
    UA_StatusCode res = UA_String_copy(&var->fieldNameAlias, &fmd->name);
    UA_CHECK_STATUS(res, return res);
    res = UA_LocalizedText_copy(&var->description, &fmd->description);
    UA_CHECK_STATUS(res, return res);
    if(var->promotedField)
        fmd->fieldFlags = UA_DATASETFIELDFLAGS_PROMOTEDFIELD;

    /* MaxStringLength */
    if(var->maxStringLength > 0) {
        if(fmd->builtInType - 1 == UA_DATATYPEKIND_BYTESTRING ||
           fmd->builtInType - 1 == UA_DATATYPEKIND_STRING) {
            fmd->maxStringLength = var->maxStringLength;
        } else {
            UA_LOG_ERROR_PUBSUB(psm->logging, pds,
                                "PubSub meta data generation: MaxStringLength with "
                                "incompatible DataType configured");
        }
    }

    if(UA_Guid_equal(&var->dataSetFieldId, &UA_GUID_NULL))
        var->dataSetFieldId = UA_PubSubManager_generateUniqueGuid(psm);
    fmd->dataSetFieldId = var->dataSetFieldId;

    return UA_STATUSCODE_GOOD;
}

static UA_UInt32
lastVersionTime(const UA_ConfigurationVersionDataType *v) {
    return (v->majorVersion > v->minorVersion) ? v->majorVersion : v->minorVersion;
}

/* Part 4, VersionTime: seconds since 2000-01-01 UTC. Multiple edits in a
 * second and imported versions ahead of the clock still have to advance.
 * Zero is reserved for an unknown version, never wrap a live one to zero. */
UA_StatusCode
UA_PubSubManager_advanceVersionTime(UA_PubSubManager *psm, UA_UInt32 *version) {
    UA_EventLoop *el = psm->drv.server->config.eventLoop;
    UA_DateTime now = el->dateTime_now(el);
    const UA_DateTime epoch = UA_DateTime_fromUnixTime(946684800);
    UA_Int64 seconds = (now > epoch) ? (now - epoch) / UA_DATETIME_SEC : 0;
    if(*version == UA_UINT32_MAX || seconds > (UA_Int64)UA_UINT32_MAX)
        return UA_STATUSCODE_BADOUTOFRANGE;
    *version = (seconds > *version) ? (UA_UInt32)seconds : *version + 1;
    return UA_STATUSCODE_GOOD;
}

static UA_StatusCode
advanceConfigurationVersion(UA_PubSubManager *psm, const UA_PublishedDataSet *pds,
                            UA_ConfigurationVersionDataType *v, UA_Boolean majorChange) {
    UA_UInt32 version = lastVersionTime(v);
    if(UA_PubSubManager_advanceVersionTime(psm, &version) != UA_STATUSCODE_GOOD) {
        UA_LOG_ERROR(psm->logging, UA_LOGCATEGORY_PUBSUB,
                     "PublishedDataSet \"%S\": No newer ConfigurationVersion can be represented",
                     pds->config.name);
        return UA_STATUSCODE_BADOUTOFRANGE;
    }
    v->minorVersion = version;
    if(majorChange)
        v->majorVersion = v->minorVersion;
    return UA_STATUSCODE_GOOD;
}

/* Sampling can continue after the configuring session closes. Check the
 * caller's access even when an existing template needs no new fields. */
static UA_StatusCode
checkPublishedVariable(UA_Server *server, const UA_PublishedVariableDataType *source) {
    if(currentSession(server) == &server->adminSession)
        return UA_STATUSCODE_GOOD;
    UA_ReadValueId item;
    UA_ReadValueId_init(&item);
    item.nodeId = source->publishedVariable;
    item.attributeId = source->attributeId;
    item.indexRange = source->indexRange;
    UA_DataValue dv;
    UA_DataValue_init(&dv);
    readNoAsync(server, UA_TIMESTAMPSTORETURN_NEITHER, &item, &dv);
    UA_StatusCode res = dv.hasStatus ? dv.status : UA_STATUSCODE_GOOD;
    UA_DataValue_clear(&dv);
    return UA_StatusCode_isBad(res) ? res : UA_STATUSCODE_GOOD;
}

/* A schema without ArrayDimensions leaves the lengths open */
static UA_Boolean
compatibleFieldType(const UA_FieldMetaData *schema, const UA_FieldMetaData *actual) {
    return UA_NodeId_equal(&schema->dataType, &actual->dataType) &&
        schema->builtInType == actual->builtInType &&
        compatibleValueRanks(schema->valueRank, actual->valueRank) &&
        (schema->arrayDimensionsSize == 0 ||
         compatibleArrayDimensions(actual->arrayDimensionsSize, actual->arrayDimensions,
                                   schema->arrayDimensionsSize, schema->arrayDimensions));
}

/* Prepare a detached field. Source reads may call back into the server and
 * edit the same DataSet. Do not reserve a position or a version here. */
static UA_StatusCode
prepareField(UA_PubSubManager *psm, UA_PublishedDataSet *pds,
             const UA_DataSetFieldConfig *config, const UA_FieldMetaData *schema,
             UA_FieldMetaData *entry, UA_DataSetField **out) {
    if(config->dataSetFieldType != UA_PUBSUB_DATASETFIELD_VARIABLE)
        return UA_STATUSCODE_BADNOTSUPPORTED;
    UA_StatusCode res =
        checkPublishedVariable(psm->drv.server, &config->field.variable.publishParameters);
    UA_CHECK_STATUS(res, return res);

    UA_DataSetField *field = (UA_DataSetField*)UA_calloc(1, sizeof(UA_DataSetField));
    if(!field)
        return UA_STATUSCODE_BADOUTOFMEMORY;
    res = UA_DataSetFieldConfig_copy(config, &field->config);
    if(res != UA_STATUSCODE_GOOD) {
        UA_free(field);
        return res;
    }

    UA_DataSetVariableConfig *var = &field->config.field.variable;
    res = readFieldType(psm, pds, var, entry);
    if(res == UA_STATUSCODE_GOOD) {
        if(!schema)
            res = completeFieldMetaData(psm, pds, var, entry);
        else if(pds->config.publishedDataSetType == UA_PUBSUB_DATASET_PUBLISHEDITEMS_TEMPLATE &&
                !compatibleFieldType(schema, entry)) {
            UA_LOG_ERROR(psm->logging, UA_LOGCATEGORY_PUBSUB,
                         "PublishedDataSet \"%S\": The metadata of the field \"%S\" "
                         "does not match its variable", pds->config.name, schema->name);
            res = UA_STATUSCODE_BADTYPEMISMATCH;
        }
    }
    if(res != UA_STATUSCODE_GOOD) {
        UA_DataSetField_delete(field);
        return res;
    }

    /* Runtime handles are independent of shared or missing schema FieldIds. */
    field->identifier = UA_NODEID_GUID(1, UA_PubSubManager_generateUniqueGuid(psm));
    *out = field;
    return UA_STATUSCODE_GOOD;
}

static void
linkField(UA_PublishedDataSet *pds, UA_DataSetField *field) {
    field->publishedDataSet = pds;
    TAILQ_INSERT_TAIL(&pds->fields, field, listEntry);
    if(field->config.field.variable.promotedField)
        pds->promotedFieldsCount++;
}

static UA_StatusCode
canAppendField(const UA_PubSubManager *psm, const UA_PublishedDataSet *pds) {
    if(pds->head.deleteFlag) {
        UA_LOG_WARNING_PUBSUB(psm->logging, pds,
                              "Adding DataSetField failed: PublishedDataSet is being removed");
        return UA_STATUSCODE_BADINVALIDSTATE;
    }
    if(pds->configurationFreezeCounter) {
        UA_LOG_WARNING_PUBSUB(psm->logging, pds,
                              "Adding DataSetField failed: PublishedDataSet already in use");
        return UA_STATUSCODE_BADCONFIGURATIONERROR;
    }
    /* The field count is encoded as a UInt16. Part 14 names Bad_TooManyVariables
     * for AddVariables, but StatusCode.csv assigns it no wire value. */
    if(pds->dataSetMetaData.fieldsSize >= UA_UINT16_MAX) {
        UA_LOG_WARNING_PUBSUB(psm->logging, pds,
                              "Adding DataSetField failed: Too many fields");
        return UA_STATUSCODE_BADOUTOFRANGE;
    }
    return UA_STATUSCODE_GOOD;
}

UA_DataSetFieldResult
UA_DataSetField_create(UA_PubSubManager *psm, UA_PublishedDataSet *pds,
                       const UA_DataSetFieldConfig *fieldConfig,
                       UA_DataSetField **out) {
    UA_DataSetFieldResult result = {0};
    if(!fieldConfig) {
        result.result = UA_STATUSCODE_BADINVALIDARGUMENT;
        return result;
    }
    if(!pds) {
        result.result = UA_STATUSCODE_BADNOTFOUND;
        return result;
    }
    if(pds->config.publishedDataSetType != UA_PUBSUB_DATASET_PUBLISHEDITEMS &&
       pds->config.publishedDataSetType != UA_PUBSUB_DATASET_PUBLISHEDITEMS_TEMPLATE) {
        result.result = UA_STATUSCODE_BADNOTIMPLEMENTED;
        return result;
    }

    result.result = canAppendField(psm, pds);
    UA_CHECK_STATUS(result.result, return result);

    UA_FieldMetaData entry;
    UA_FieldMetaData_init(&entry);
    UA_DataSetField *field = NULL;
    /* The source read can re-enter PubSub, edit the DataSet and remove it */
    result.result = prepareField(psm, pds, fieldConfig, NULL, &entry, &field);
    if(result.result != UA_STATUSCODE_GOOD) {
        UA_FieldMetaData_clear(&entry);
        return result;
    }

    /* Recheck the live limits and version after all source callbacks.
     * Appending preserves positions, so only the minor version advances. */
    UA_DataSetMetaDataType *md = &pds->dataSetMetaData;
    UA_ConfigurationVersionDataType version = md->configurationVersion;
    result.result = pds->head.deleteFlag ?
        UA_STATUSCODE_BADNOTFOUND : canAppendField(psm, pds);
    if(result.result == UA_STATUSCODE_GOOD)
        result.result = advanceConfigurationVersion(psm, pds, &version, false);
    if(result.result == UA_STATUSCODE_GOOD)
        result.result = UA_Array_append((void**)&md->fields, &md->fieldsSize,
                                        &entry, &UA_TYPES[UA_TYPES_FIELDMETADATA]);
    if(result.result != UA_STATUSCODE_GOOD) {
        UA_FieldMetaData_clear(&entry);
        UA_DataSetField_delete(field);
        return result;
    }
    linkField(pds, field);
    psm->configChanges++;
    md->configurationVersion = version;
    result.configurationVersion = version;
    if(out)
        *out = field;
    return result;
}

UA_StatusCode
UA_PublishedDataSet_removeFields(UA_PubSubManager *psm, UA_PublishedDataSet *pds,
                                 UA_DataSetField *single, const UA_Boolean *selected) {
    UA_assert((single != NULL) != (selected != NULL));
    if(pds->head.deleteFlag) {
        UA_LOG_WARNING_PUBSUB(psm->logging, pds,
                              "Remove DataSetField failed: PublishedDataSet is being removed");
        return UA_STATUSCODE_BADINVALIDSTATE;
    }
    if(pds->configurationFreezeCounter > 0) {
        UA_LOG_WARNING_PUBSUB(psm->logging, pds,
                              "Remove DataSetField failed: PublishedDataSet is in use");
        return UA_STATUSCODE_BADCONFIGURATIONERROR;
    }

    UA_DataSetMetaDataType *md = &pds->dataSetMetaData;
    UA_ConfigurationVersionDataType version = md->configurationVersion;
    UA_StatusCode res = advanceConfigurationVersion(psm, pds, &version, true);
    UA_CHECK_STATUS(res, return res);

    /* FieldIds can repeat. Walk the original positions once and move the
     * surviving metadata in publication order, without allocating. */
    size_t src = 0, dst = 0;
    UA_DataSetField *field, *next;
    TAILQ_FOREACH_SAFE(field, &pds->fields, listEntry, next) {
        if(selected ? selected[src] : field == single) {
            single = NULL;
            UA_FieldMetaData_clear(&md->fields[src]);
            if(field->config.field.variable.promotedField)
                pds->promotedFieldsCount--;
            TAILQ_REMOVE(&pds->fields, field, listEntry);
            UA_PubSubManager_addDeletedField(psm, field);
        } else {
            if(dst != src)
                md->fields[dst] = md->fields[src];
            dst++;
        }
        src++;
    }
    UA_assert(src == md->fieldsSize);
    if(dst == src)
        return UA_STATUSCODE_GOOD;
    md->fieldsSize = dst;
    if(dst == 0) {
        UA_free(md->fields);
        md->fields = NULL;
    }

    /* A removal changes the layout. Advance both versions together. */
    md->configurationVersion = version;
    return UA_STATUSCODE_GOOD;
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

/* Construct the fields in schema order before registration. A failed
 * construction is cleared with the rest of the private DataSet. */
static UA_StatusCode
initPublishedItems(UA_PubSubManager *psm, UA_PublishedDataSet *pds,
                   const UA_PublishedDataItemsTemplateConfig *items) {
    const UA_DataSetMetaDataType *metadata = &items->metaData;
    size_t count = items->variablesToAddSize;
    if(count > UA_UINT16_MAX)
        return UA_STATUSCODE_BADOUTOFRANGE;
    if(count != metadata->fieldsSize || (count && (!items->variablesToAdd || !metadata->fields)))
        return UA_STATUSCODE_BADINVALIDARGUMENT;
    for(size_t i = 0; i < count; i++) {
        const UA_FieldMetaData *schema = &metadata->fields[i];
        UA_DataSetFieldConfig fc;
        memset(&fc, 0, sizeof(fc));
        fc.field.variable.dataSetFieldId = schema->dataSetFieldId;
        fc.field.variable.configurationVersion = metadata->configurationVersion;
        fc.field.variable.fieldNameAlias = schema->name;
        fc.field.variable.description = schema->description;
        fc.field.variable.promotedField =
            (schema->fieldFlags & UA_DATASETFIELDFLAGS_PROMOTEDFIELD) != 0;
        fc.field.variable.maxStringLength = schema->maxStringLength;
        fc.field.variable.publishParameters = items->variablesToAdd[i];
        UA_FieldMetaData actual;
        UA_FieldMetaData_init(&actual);
        UA_DataSetField *field;
        UA_StatusCode res = prepareField(psm, pds, &fc, schema, &actual, &field);
        UA_FieldMetaData_clear(&actual);
        UA_CHECK_STATUS(res, return res);
        linkField(pds, field);
    }
    return UA_DataSetMetaDataType_copy(metadata, &pds->dataSetMetaData);
}

/* The component head and registration belong to the live DataSet. Only the
 * fields, settings and metadata are replaced by a configuration update. */
static void
clearDataSetContent(UA_PublishedDataSet *pds) {
    UA_DataSetField *field, *tmpField;
    TAILQ_FOREACH_SAFE(field, &pds->fields, listEntry, tmpField) {
        TAILQ_REMOVE(&pds->fields, field, listEntry);
        UA_DataSetField_delete(field);
    }
    UA_PublishedDataSetConfig_clear(&pds->config);
    UA_DataSetMetaDataType_clear(&pds->dataSetMetaData);
}

/* Prepare a private DataSet. On failure the caller clears the partial content. */
static UA_StatusCode
initDataSetContent(UA_PubSubManager *psm, UA_PublishedDataSet *pds,
                   const UA_PublishedDataSetConfig *config,
                   const UA_PublishedDataItemsTemplateConfig *items) {
    memset(pds, 0, sizeof(*pds));
    TAILQ_INIT(&pds->fields);
    if(config->publishedDataSetType != UA_PUBSUB_DATASET_PUBLISHEDITEMS &&
       config->publishedDataSetType != UA_PUBSUB_DATASET_PUBLISHEDITEMS_TEMPLATE) {
        UA_LOG_ERROR(psm->logging, UA_LOGCATEGORY_PUBSUB,
                     "PublishedDataSet \"%S\": Unsupported PublishedDataSet type",
                     config->name);
        return UA_STATUSCODE_BADINVALIDARGUMENT;
    }

    UA_StatusCode res = copyDataSetSettings(config, &pds->config);
    UA_CHECK_STATUS(res, return res);
    if(config->publishedDataSetType == UA_PUBSUB_DATASET_PUBLISHEDITEMS_TEMPLATE)
        items = &config->config.itemsTemplate;
    if(items) {
        res = initPublishedItems(psm, pds, items);
        UA_CHECK_STATUS(res, return res);
        /* Zero is an unknown version. Subscribers do not check it. */
        UA_ConfigurationVersionDataType *v = &pds->dataSetMetaData.configurationVersion;
        return v->majorVersion ? UA_STATUSCODE_GOOD :
            advanceConfigurationVersion(psm, pds, v, true);
    }

    /* Plain PublishedItems start with an empty schema named after the DataSet. */
    res = advanceConfigurationVersion(psm, pds, &pds->dataSetMetaData.configurationVersion, true);
    UA_CHECK_STATUS(res, return res);
    pds->dataSetMetaData.description = UA_LOCALIZEDTEXT_ALLOC("", "");
    return UA_String_copy(&config->name, &pds->dataSetMetaData.name);
}

UA_AddPublishedDataSetResult
UA_PublishedDataSet_create(UA_PubSubManager *psm, const UA_PublishedDataSetConfig *config,
                           const UA_PublishedDataItemsTemplateConfig *items,
                           UA_PublishedDataSet **out) {
    UA_AddPublishedDataSetResult result = {UA_STATUSCODE_BADINVALIDARGUMENT, 0, NULL, {0, 0}};
    if(!psm) {
        result.addResult = UA_STATUSCODE_BADINTERNALERROR;
        return result;
    }
    if(!config || UA_String_isEmpty(&config->name)) {
        UA_LOG_ERROR(psm->logging, UA_LOGCATEGORY_PUBSUB,
                     "PublishedDataSet creation failed. A name is required.");
        return result;
    }

    UA_PublishedDataSet *newPDS = (UA_PublishedDataSet*)UA_malloc(sizeof(UA_PublishedDataSet));
    if(!newPDS) {
        result.addResult = UA_STATUSCODE_BADOUTOFMEMORY;
        return result;
    }
    result.addResult = initDataSetContent(psm, newPDS, config, items);
    /* Check uniqueness after all source callbacks and before registration. */
    if(result.addResult == UA_STATUSCODE_GOOD &&
       UA_PublishedDataSet_findByName(psm, newPDS->config.name)) {
        UA_LOG_ERROR(psm->logging, UA_LOGCATEGORY_PUBSUB,
                     "PublishedDataSet creation failed. DataSet with the same name already exists.");
        result.addResult = UA_STATUSCODE_BADBROWSENAMEDUPLICATED;
    }
    if(result.addResult != UA_STATUSCODE_GOOD) {
        clearDataSetContent(newPDS);
        UA_free(newPDS);
        return result;
    }
    newPDS->head.componentType = UA_PUBSUBCOMPONENT_PUBLISHEDDATASET;
    result.configurationVersion = newPDS->dataSetMetaData.configurationVersion;

    /* Insert into the queue of the manager */
    TAILQ_INSERT_TAIL(&psm->publishedDataSets, newPDS, listEntry);
    psm->publishedDataSetsSize++;

#ifdef UA_ENABLE_PUBSUB_INFORMATIONMODEL
    /* Create representation and unique id */
    UA_WITH_PUBSUB_OWNER(psm->drv.server, result.addResult,
        addPublishedDataItemsRepresentation(psm->drv.server, newPDS));
    if(result.addResult != UA_STATUSCODE_GOOD) {
        UA_PubSubComponent_remove(psm, &newPDS->head);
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

    if(out)
        *out = newPDS;
    return result;
}

void
UA_PublishedDataSet_clear(UA_PublishedDataSet *pds) {
    clearDataSetContent(pds);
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
        if(!sds->head.removalPrepared && UA_String_equal(&name, &sds->config.name))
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

UA_Boolean
UA_DataSetMetaData_hasValidFields(const UA_DataSetMetaDataType *meta) {
    return meta->fieldsSize == 0 ||
        (meta->fields && meta->fields != UA_EMPTY_ARRAY_SENTINEL &&
         meta->fieldsSize <= SIZE_MAX / sizeof(UA_FieldMetaData));
}

static UA_StatusCode
validateSubscribedDataSetConfig(UA_PubSubManager *psm,
                                const UA_SubscribedDataSetConfig *config) {
    const UA_DataSetMetaDataType *meta = &config->dataSetMetaData;
    if(UA_String_isEmpty(&config->name) ||
       config->subscribedDataSetType != UA_PUBSUB_SDS_TARGET ||
       !UA_DataSetMetaData_hasValidFields(meta) ||
       meta->fieldsSize != config->subscribedDataSet.target.targetVariablesSize) {
        UA_LOG_WARNING(psm->logging, UA_LOGCATEGORY_PUBSUB,
                       "Invalid SubscribedDataSet \"%S\": A name, valid metadata "
                       "and one target variable per field are required. Mirrors "
                       "are not supported", config->name);
        return UA_STATUSCODE_BADINVALIDARGUMENT;
    }
    return checkTargetVariables(psm->drv.server, &config->subscribedDataSet.target);
}

UA_StatusCode
UA_SubscribedDataSet_create(UA_PubSubManager *psm,
                            const UA_SubscribedDataSetConfig *sdsConfig,
                            UA_SubscribedDataSet **out) {
    if(!psm)
        return UA_STATUSCODE_BADINTERNALERROR;

    UA_LOCK_ASSERT(&psm->drv.server->serviceMutex);

    UA_StatusCode res = validateSubscribedDataSetConfig(psm, sdsConfig);
    UA_CHECK_STATUS(res, return res);

    /* Readers link by name. Check uniqueness after all target callbacks. */
    if(UA_SubscribedDataSet_findByName(psm, sdsConfig->name)) {
        UA_LOG_WARNING(psm->logging, UA_LOGCATEGORY_PUBSUB,
                       "Cannot add the SubscribedDataSet: The name \"%S\" is "
                       "already in use", sdsConfig->name);
        return UA_STATUSCODE_BADBROWSENAMEDUPLICATED;
    }

    UA_SubscribedDataSet *sds =
        (UA_SubscribedDataSet*)UA_calloc(1, sizeof(UA_SubscribedDataSet));
    if(!sds)
        return UA_STATUSCODE_BADOUTOFMEMORY;
    res = UA_SubscribedDataSetConfig_copy(sdsConfig, &sds->config);
    if(res != UA_STATUSCODE_GOOD) {
        UA_free(sds);
        return res;
    }
    sds->head.componentType = UA_PUBSUBCOMPONENT_SUBSCRIBEDDDATASET;
    TAILQ_INSERT_TAIL(&psm->subscribedDataSets, sds, listEntry);
    psm->subscribedDataSetsSize++;

#ifdef UA_ENABLE_PUBSUB_INFORMATIONMODEL
    UA_WITH_PUBSUB_OWNER(psm->drv.server, res,
        addSubscribedDataSetRepresentation(psm->drv.server, sds));
    if(res != UA_STATUSCODE_GOOD) {
        UA_PubSubComponent_remove(psm, &sds->head);
        return res;
    }
#else
    UA_PubSubManager_generateUniqueNodeId(psm, &sds->head.identifier);
#endif

    if(out)
        *out = sds;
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
    UA_StatusCode res = pds ? copyDataSetSettings(&pds->config, config) : UA_STATUSCODE_BADNOTFOUND;
    if(res == UA_STATUSCODE_GOOD &&
       config->publishedDataSetType == UA_PUBSUB_DATASET_PUBLISHEDITEMS_TEMPLATE) {
        /* Include fields added or removed since the original template was applied. */
        UA_PublishedDataItemsTemplateConfig *t = &config->config.itemsTemplate;
        res = UA_PublishedDataSet_getPublishedVariables(pds, &t->variablesToAddSize,
                                                       &t->variablesToAdd);
        if(res == UA_STATUSCODE_GOOD)
            res = UA_DataSetMetaDataType_copy(&pds->dataSetMetaData, &t->metaData);
        if(res != UA_STATUSCODE_GOOD)
            UA_PublishedDataSetConfig_clear(config);
    }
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
    UA_PubSubManager *psm = getPSM(server);
    UA_PublishedDataSet *pds = UA_PublishedDataSet_find(psm, publishedDataSet);
    UA_DataSetField *field;
    res = UA_DataSetField_create(psm, pds, fieldConfig, &field);
    if(res.result == UA_STATUSCODE_GOOD && fieldIdentifier)
        *fieldIdentifier = field->identifier; /* Guid NodeId, no allocation */
    unlockServer(server);
    return res;
}

UA_DataSetFieldResult
UA_Server_removeDataSetField(UA_Server *server, const UA_NodeId dsf) {
    UA_DataSetFieldResult res = {0};
    if(!server) {
        res.result = UA_STATUSCODE_BADINVALIDARGUMENT;
        return res;
    }
    lockServer(server);
    UA_PubSubManager *psm = getPSM(server);
    UA_DataSetField *field = UA_DataSetField_find(psm, dsf);
    res.result = UA_STATUSCODE_BADNOTFOUND;
    if(field) {
        UA_PublishedDataSet *pds = field->publishedDataSet;
        res.result = UA_PublishedDataSet_removeFields(psm, pds, field, NULL);
        if(res.result == UA_STATUSCODE_GOOD)
            res.configurationVersion = pds->dataSetMetaData.configurationVersion;
    }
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
    UA_PubSubManager *psm = getPSM(server);
    UA_PublishedDataSet *pds;
    res = UA_PublishedDataSet_create(psm, publishedDataSetConfig, NULL, &pds);
    if(res.addResult == UA_STATUSCODE_GOOD)
        res.addResult = UA_PubSubComponent_completeAdd(psm, &pds->head, pdsIdentifier);
    unlockServer(server);
    return res;
}

UA_StatusCode
removePublishedDataSet(UA_Server *server, const UA_NodeId pdsId) {
    UA_LOCK_ASSERT(&server->serviceMutex);
    UA_PubSubManager *psm = getPSM(server);
    UA_PublishedDataSet *pds = UA_PublishedDataSet_find(psm, pdsId);
    if(!pds)
        return UA_STATUSCODE_BADNOTFOUND;
    if(pds->configurationFreezeCounter > 0) {
        UA_LOG_WARNING_PUBSUB(psm->logging, pds,
                              "Cannot remove the PublishedDataSet while it is in use");
        return UA_STATUSCODE_BADCONFIGURATIONERROR;
    }
    return UA_PubSubComponent_requestRemove(psm, &pds->head);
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
    UA_PubSubManager *psm = getPSM(server);
    UA_SubscribedDataSet *sds;
    UA_StatusCode res = UA_SubscribedDataSet_create(psm, sdsConfig, &sds);
    if(res == UA_STATUSCODE_GOOD)
        res = UA_PubSubComponent_completeAdd(psm, &sds->head, sdsIdentifier);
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
        res = UA_PubSubComponent_requestRemove(psm, &sds->head);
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

/* Move fields in publication order and rebind them to their new owner. */
static void
moveFields(UA_PublishedDataSet *from, UA_PublishedDataSet *to) {
    UA_DataSetField *field;
    while((field = TAILQ_FIRST(&from->fields))) {
        TAILQ_REMOVE(&from->fields, field, listEntry);
        field->publishedDataSet = to;
        TAILQ_INSERT_TAIL(&to->fields, field, listEntry);
    }
}

static void
moveDataSetContent(UA_PublishedDataSet *from, UA_PublishedDataSet *to) {
    to->config = from->config;
    to->dataSetMetaData = from->dataSetMetaData;
    to->promotedFieldsCount = from->promotedFieldsCount;
    moveFields(from, to);
    memset(&from->config, 0, sizeof(from->config));
    UA_DataSetMetaDataType_init(&from->dataSetMetaData);
    from->promotedFieldsCount = 0;
}

/* The caller of a source callback can still use the fields */
void
UA_PublishedDataSet_discardContent(UA_PubSubManager *psm, UA_PublishedDataSet *pds) {
    UA_DataSetField *field;
    while((field = TAILQ_FIRST(&pds->fields))) {
        TAILQ_REMOVE(&pds->fields, field, listEntry);
        UA_PubSubManager_addDeletedField(psm, field);
    }
    clearDataSetContent(pds);
}

void
UA_PublishedDataSet_restoreContent(UA_PubSubManager *psm, UA_PublishedDataSet *pds,
                                   UA_PublishedDataSet *previous) {
    /* Every DataSet has a name. Without it only the version was changed. */
    if(UA_String_isEmpty(&previous->config.name)) {
        pds->dataSetMetaData.configurationVersion =
            previous->dataSetMetaData.configurationVersion;
        return;
    }
    UA_PublishedDataSet_discardContent(psm, pds);
    moveDataSetContent(previous, pds);
    psm->configChanges++;
}

typedef enum {
    DATASET_UNCHANGED,
    DATASET_APPENDED,
    DATASET_REPLACED
} DataSetChange;

/* An append is compatible only if the previous contract and every source
 * remain an exact prefix. Compare borrowed views without the version stamp. */
static DataSetChange
classifyDataSetChange(const UA_PublishedDataSet *pds, const UA_PublishedDataSetConfig *config,
                      const UA_PublishedDataItemsTemplateConfig *t) {
    if(config->publishedDataSetType != pds->config.publishedDataSetType)
        return DATASET_REPLACED;
    if(!t)
        return DATASET_UNCHANGED;

    const UA_DataSetMetaDataType *old = &pds->dataSetMetaData;
    if(t->variablesToAddSize != t->metaData.fieldsSize ||
       t->variablesToAddSize < old->fieldsSize ||
       (t->variablesToAddSize && (!t->variablesToAdd || !t->metaData.fields)))
        return DATASET_REPLACED;

    UA_DataSetMetaDataType prefix = t->metaData;
    prefix.configurationVersion = old->configurationVersion;
    prefix.fieldsSize = old->fieldsSize;
    if(!prefix.fieldsSize)
        prefix.fields = old->fields;
    if(!UA_DataSetMetaDataType_equal(old, &prefix))
        return DATASET_REPLACED;

    size_t i = 0;
    const UA_DataSetField *field;
    TAILQ_FOREACH(field, &pds->fields, listEntry) {
        if(!UA_PublishedVariableDataType_equal(&field->config.field.variable.publishParameters,
                                              &t->variablesToAdd[i++]))
            return DATASET_REPLACED;
    }
    return t->variablesToAddSize == old->fieldsSize ? DATASET_UNCHANGED : DATASET_APPENDED;
}

/* A new layout needs a new major version. Otherwise the major version can stay
 * if the supplied minor version advances past the last edit. The minor version
 * is never older than a new major version. */
static UA_Boolean
acceptTemplateVersion(DataSetChange change, const UA_ConfigurationVersionDataType *old,
                      const UA_ConfigurationVersionDataType *proposed) {
    UA_UInt32 last = lastVersionTime(old);
    if(proposed->majorVersion == old->majorVersion)
        return change != DATASET_REPLACED && proposed->minorVersion > last;
    return proposed->majorVersion > last &&
        proposed->minorVersion >= proposed->majorVersion;
}

/* Source callbacks may have enabled a writer or edited the same DataSet. */
static UA_Boolean
canUpdateDataSet(const UA_PubSubManager *psm, const UA_PublishedDataSet *pds,
                 const UA_ConfigurationVersionDataType *version) {
    if(!pds->head.deleteFlag && !pds->configurationFreezeCounter &&
       UA_ConfigurationVersionDataType_equal(&pds->dataSetMetaData.configurationVersion, version))
        return true;
    UA_LOG_WARNING_PUBSUB(psm->logging, pds,
                          "Update failed: The PublishedDataSet was changed by a callback");
    return false;
}

/* Stage and validate a replacement before touching the existing dataset. */
UA_StatusCode
UA_PublishedDataSet_update(UA_PubSubManager *psm, UA_PublishedDataSet *current,
                           const UA_PublishedDataSetConfig *config,
                           const UA_PublishedDataItemsTemplateConfig *items,
                           UA_PublishedDataSet *previous) {
    UA_LOCK_ASSERT(&psm->drv.server->serviceMutex);
    if(current->head.deleteFlag || current->configurationFreezeCounter) {
        UA_LOG_WARNING_PUBSUB(psm->logging, current, "Update failed: The PublishedDataSet "
                              "is in use or being removed");
        return UA_STATUSCODE_BADINVALIDSTATE;
    }
    if(!UA_String_equal(&config->name, &current->config.name))
        return UA_STATUSCODE_BADINVALIDARGUMENT;

    UA_StatusCode res = UA_STATUSCODE_GOOD;
    const UA_PublishedDataItemsTemplateConfig *t =
        config->publishedDataSetType == UA_PUBSUB_DATASET_PUBLISHEDITEMS_TEMPLATE ?
        &config->config.itemsTemplate : items;
    DataSetChange change = classifyDataSetChange(current, config, t);
    UA_ConfigurationVersionDataType old = current->dataSetMetaData.configurationVersion;
    UA_ConfigurationVersionDataType version = old;
    UA_Boolean supplied =
        t && acceptTemplateVersion(change, &old, &t->metaData.configurationVersion);
    if(supplied)
        version = t->metaData.configurationVersion;
    else if(t && t->metaData.configurationVersion.majorVersion &&
            !UA_ConfigurationVersionDataType_equal(&old, &t->metaData.configurationVersion))
        UA_LOG_WARNING_PUBSUB(psm->logging, current,
                              "Ignoring the supplied ConfigurationVersion %" PRIu32 ".%" PRIu32,
                              t->metaData.configurationVersion.majorVersion,
                              t->metaData.configurationVersion.minorVersion);

    if(change == DATASET_UNCHANGED) {
        /* Recheck the supplied sources in the caller's session. */
        if(t) {
            for(size_t i = 0; i < t->variablesToAddSize; i++) {
                res = checkPublishedVariable(psm->drv.server, &t->variablesToAdd[i]);
                UA_CHECK_STATUS(res, return res);
            }
        }
        if(!canUpdateDataSet(psm, current, &old))
            return UA_STATUSCODE_BADINVALIDSTATE;
        /* Keep the existing fields when updating the session and context. */
        UA_NodeId sessionId;
        res = UA_NodeId_copy(&config->sessionId, &sessionId);
        if(res == UA_STATUSCODE_GOOD) {
            UA_NodeId_clear(&current->config.sessionId);
            current->config.sessionId = sessionId;
            current->config.context = config->context;
            current->dataSetMetaData.configurationVersion = version;
            if(previous)
                previous->dataSetMetaData.configurationVersion = old;
        }
        return res;
    }

    /* Validate without registering another DataSet or creating model nodes. */
    UA_PublishedDataSet staged;
    res = initDataSetContent(psm, &staged, config, items);
    /* The source reads can edit or remove the DataSet or enable a writer */
    if(res == UA_STATUSCODE_GOOD && !canUpdateDataSet(psm, current, &old))
        res = UA_STATUSCODE_BADINVALIDSTATE;
    if(res == UA_STATUSCODE_GOOD && !supplied)
        res = advanceConfigurationVersion(psm, current, &version,
                                          change == DATASET_REPLACED);
    if(res != UA_STATUSCODE_GOOD) {
        clearDataSetContent(&staged);
        return res;
    }

    /* Commit without allocations. Writers retain their pointer to the live
     * DataSet and the new fields are rebound to it in publication order. */
    if(previous)
        moveDataSetContent(current, previous);
    else
        UA_PublishedDataSet_discardContent(psm, current);
    moveDataSetContent(&staged, current);
    current->dataSetMetaData.configurationVersion = version;
    psm->configChanges++;
    return UA_STATUSCODE_GOOD;
}

UA_StatusCode
UA_Server_updatePublishedDataSetConfig(UA_Server *server, const UA_NodeId id,
                                      const UA_PublishedDataSetConfig *config) {
    if(!server || !config)
        return UA_STATUSCODE_BADINVALIDARGUMENT;
    lockServer(server);
    UA_PubSubManager *psm = getPSM(server);
    UA_PublishedDataSet *pds = UA_PublishedDataSet_find(psm, id);
    UA_StatusCode res = pds ?
        UA_PublishedDataSet_update(psm, pds, config, NULL, NULL) : UA_STATUSCODE_BADNOTFOUND;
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

void
UA_SubscribedDataSet_restoreConfig(UA_SubscribedDataSet *sds, UA_SubscribedDataSetConfig *config,
                                   UA_DataSetReader *reader, UA_DataSetReaderConfig *readerConfig) {
    UA_Boolean changed = !sameSubscribedMapping(&sds->config, config);
    UA_SubscribedDataSetConfig_clear(&sds->config);
    sds->config = *config;
    memset(config, 0, sizeof(UA_SubscribedDataSetConfig));
    if(reader && changed && reader->connectedDataSet == sds)
        UA_DataSetReader_commitConfig(reader, sds, readerConfig);
}

UA_StatusCode
UA_Server_updateSubscribedDataSetConfig(UA_Server *server, const UA_NodeId id,
                                       const UA_SubscribedDataSetConfig *config) {
    if(!server || !config)
        return UA_STATUSCODE_BADINVALIDARGUMENT;
    lockServer(server);
    UA_PubSubManager *psm = getPSM(server);
    if(!psm) {
        unlockServer(server);
        return UA_STATUSCODE_BADINTERNALERROR;
    }
    UA_StatusCode res = validateSubscribedDataSetConfig(psm, config);
    UA_CHECK_STATUS(res, goto done);

    UA_SubscribedDataSet *dataset = UA_SubscribedDataSet_find(psm, id);
    if(!dataset) { res = UA_STATUSCODE_BADNOTFOUND; goto done; }
    UA_DataSetReader *reader = dataset->connectedReader;
    if(reader && reader->head.removalPrepared)
        reader = NULL; /* Does not use the new mapping anymore */
    if(dataset->head.deleteFlag) {
        res = UA_STATUSCODE_BADINVALIDSTATE;
        goto done;
    }
    if(!UA_String_equal(&config->name, &dataset->config.name)) {
        res = UA_STATUSCODE_BADINVALIDARGUMENT; goto done;
    }
    if(reader && UA_PubSubState_isEnabled(reader->head.state)) {
        res = UA_STATUSCODE_BADINVALIDSTATE; goto done;
    }
    UA_SubscribedDataSetConfig copy = {0};
    res = UA_SubscribedDataSetConfig_copy(config, &copy);
    UA_CHECK_STATUS(res, goto done);
    /* Sessions are inherited at execution time. Only a change to the
     * DataSet mapping should replace reader-specific targets and history. */
    if(reader && !sameSubscribedMapping(&dataset->config, &copy)) {
        UA_DataSetReaderConfig next = reader->config;
        next.dataSetMetaData = copy.dataSetMetaData;
        next.subscribedDataSet.target = copy.subscribedDataSet.target;
        res = UA_DataSetReader_updateConfig(psm, reader, &next);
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
