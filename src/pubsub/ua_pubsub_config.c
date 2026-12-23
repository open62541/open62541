/* This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/.
 *
 * Copyright (c) 2020 Yannick Wallerer, Siemens AG
 * Copyright (c) 2020 Thomas Fischer, Siemens AG
 * Copyright (c) 2025 Fraunhofer IOSB (Author: Andreas Ebner)
 * Copyright (c) 2025 Fraunhofer IOSB (Author: Julius Pfrommer)
 * Copyright 2025 (c) o6 Automation GmbH (Author: Andreas Ebner)
 * Copyright 2025 (c) o6 Automation GmbH (Author: Julius Pfrommer)
 */

#include <open62541/server_pubsub.h>

#include "ua_pubsub_internal.h"

#if defined(UA_ENABLE_PUBSUB_FILE_CONFIG) || defined(UA_ENABLE_PUBSUB_INFORMATIONMODEL)

/* Shared by the configuration files and the methods of the information model.
 * Borrow standard configuration fields until native creation copies them.
 * Only converted PublisherIds need temporary storage. Create disabled so
 * the caller can install the entire hierarchy before opening channels. */

/* The component that fails logs the reason. Its parents only pass the status on. */
static UA_StatusCode
creationFailed(UA_PubSubManager *psm, const char *type, UA_String name, UA_StatusCode res) {
    UA_LOG_WARNING(psm->logging, UA_LOGCATEGORY_PUBSUB,
                   "Creating the %s \"%S\" failed with %s", type, name, UA_StatusCode_name(res));
    return res;
}

UA_StatusCode
UA_PubSubConfig_createWriterGroup(UA_PubSubManager *psm, UA_NodeId parent,
                                  const UA_WriterGroupDataType *src,
                                  UA_PubSubConfigSource source, UA_NodeId *id) {
    UA_WriterGroupConfig config = {0};
    config.name = src->name;
    config.enabled = src->enabled;
    config.writerGroupId = src->writerGroupId;
    config.publishingInterval = src->publishingInterval;
    config.keepAliveTime = src->keepAliveTime;
    config.priority = src->priority;
    config.securityMode = src->securityMode;
    config.securityGroupId = src->securityGroupId;
    config.securityKeyServicesSize = src->securityKeyServicesSize;
    config.securityKeyServices = src->securityKeyServices;
    config.maxNetworkMessageSize = src->maxNetworkMessageSize;
    config.localeIdsSize = src->localeIdsSize;
    config.localeIds = src->localeIds;
    config.headerLayoutUri = src->headerLayoutUri;
    config.transportSettings = src->transportSettings;
    config.messageSettings = src->messageSettings;
    config.groupProperties.mapSize = src->groupPropertiesSize;
    config.groupProperties.map = src->groupProperties;

    /* Files require explicit encoding settings. Methods also allow the
     * default UADP settings and require broker transport for JSON. */
    const UA_ExtensionObject *ms = &src->messageSettings;
    UA_Boolean json = UA_ExtensionObject_hasDecodedType(
        ms, &UA_TYPES[UA_TYPES_JSONWRITERGROUPMESSAGEDATATYPE]);
    if(source == UA_PUBSUB_CONFIG_FILE) {
        config.maxEncapsulatedDataSetMessageCount = 255; /* non std parameter */
        if(!json && !UA_ExtensionObject_hasDecodedType(
               ms, &UA_TYPES[UA_TYPES_UADPWRITERGROUPMESSAGEDATATYPE]))
            return creationFailed(psm, "WriterGroup", src->name, UA_STATUSCODE_BADINVALIDARGUMENT);
    }
    if(json) {
        config.encodingMimeType = UA_PUBSUB_ENCODING_JSON;
        if(source == UA_PUBSUB_CONFIG_METHOD &&
           !UA_ExtensionObject_hasDecodedType(&src->transportSettings,
                         &UA_TYPES[UA_TYPES_BROKERWRITERGROUPTRANSPORTDATATYPE]))
            return creationFailed(psm, "WriterGroup", src->name,
                                  UA_STATUSCODE_BADCONFIGURATIONERROR);
    }
    UA_PubSubConnection *c = UA_PubSubConnection_find(psm, parent);
    UA_WriterGroup *wg;
    UA_StatusCode res = UA_WriterGroup_create(psm, c, &config, &wg);
    UA_CHECK_STATUS(res, return creationFailed(psm, "WriterGroup", src->name, res));
    UA_NodeId groupId = wg->head.identifier;
    if(id)
        *id = groupId;

    for(size_t i = 0; i < src->dataSetWritersSize; i++) {
        res = UA_PubSubConfig_createDataSetWriter(psm, groupId, &src->dataSetWriters[i],
                                                  source, NULL);
        UA_CHECK_STATUS(res, return res);
    }
    return UA_STATUSCODE_GOOD;
}

UA_StatusCode
UA_PubSubConfig_createDataSetWriter(UA_PubSubManager *psm, UA_NodeId parent,
                                    const UA_DataSetWriterDataType *src,
                                    UA_PubSubConfigSource source, UA_NodeId *id) {
    UA_PublishedDataSet *pds = NULL;
    /* A missing name denotes a heartbeat. Native validation checks KeyFrameCount. */
    if(src->dataSetName.length) {
        pds = UA_PublishedDataSet_findByName(psm, src->dataSetName);
        if(!pds) {
            UA_LOG_WARNING(psm->logging, UA_LOGCATEGORY_PUBSUB,
                           "The PublishedDataSet \"%S\" does not exist", src->dataSetName);
            return creationFailed(psm, "DataSetWriter", src->name, UA_STATUSCODE_BADNOTFOUND);
        }
    }

    UA_DataSetWriterConfig config = {0};
    config.name = src->name;
    config.enabled = src->enabled;
    config.dataSetWriterId = src->dataSetWriterId;
    config.keyFrameCount = src->keyFrameCount;
    config.dataSetFieldContentMask = src->dataSetFieldContentMask;
    config.messageSettings = src->messageSettings;
    config.transportSettings = src->transportSettings;
    config.dataSetName = src->dataSetName;
    config.dataSetWriterProperties.mapSize = src->dataSetWriterPropertiesSize;
    config.dataSetWriterProperties.map = src->dataSetWriterProperties;
    UA_WriterGroup *wg = UA_WriterGroup_find(psm, parent);
    UA_DataSetWriter *dsw;
    UA_StatusCode res = UA_DataSetWriter_create(psm, wg, pds, &config, &dsw);
    UA_CHECK_STATUS(res, return creationFailed(psm, "DataSetWriter", src->name, res));
    if(id)
        *id = dsw->head.identifier;
    return UA_STATUSCODE_GOOD;
}

/* ReaderGroupDataType has no encoding field. Explicit reader settings must
 * agree. Without them, the group inherits the encoding of the transport.
 * Resolve this before any registration callback. */
static UA_StatusCode
resolveReaderEncoding(const UA_ReaderGroupDataType *group, UA_Boolean jsonTransport,
                      UA_PubSubEncodingType *encoding) {
    UA_Boolean explicitMapping = false;
    *encoding = jsonTransport ? UA_PUBSUB_ENCODING_JSON : UA_PUBSUB_ENCODING_UADP;
    for(size_t i = 0; i < group->dataSetReadersSize; i++) {
        UA_PubSubEncodingType mapping;
        if(!UA_DataSetReader_getEncoding(&group->dataSetReaders[i].messageSettings, &mapping))
            continue;
        if(explicitMapping && *encoding != mapping)
            return UA_STATUSCODE_BADCONFIGURATIONERROR;
        *encoding = mapping;
        explicitMapping = true;
    }
    return UA_STATUSCODE_GOOD;
}

UA_StatusCode
UA_PubSubConfig_createReaderGroup(UA_PubSubManager *psm, UA_NodeId parent,
                                  const UA_ReaderGroupDataType *src,
                                  UA_PubSubConfigSource source, UA_NodeId *id) {
    UA_ReaderGroupConfig config = {0};
    config.name = src->name;
    config.enabled = src->enabled;
    config.securityMode = src->securityMode;
    config.securityGroupId = src->securityGroupId;
    config.securityKeyServicesSize = src->securityKeyServicesSize;
    config.securityKeyServices = src->securityKeyServices;
    config.maxNetworkMessageSize = src->maxNetworkMessageSize;
    config.transportSettings = src->transportSettings;
    config.messageSettings = src->messageSettings;
    config.groupProperties.mapSize = src->groupPropertiesSize;
    config.groupProperties.map = src->groupProperties;

    UA_PubSubConnection *c = UA_PubSubConnection_find(psm, parent);
    if(!c)
        return creationFailed(psm, "ReaderGroup", src->name, UA_STATUSCODE_BADNOTFOUND);
    UA_ReaderGroup *rg;
    UA_StatusCode res = resolveReaderEncoding(src, c->json, &config.encodingMimeType);
    if(res == UA_STATUSCODE_GOOD)
        res = UA_ReaderGroup_create(psm, c, &config, &rg);
    UA_CHECK_STATUS(res, return creationFailed(psm, "ReaderGroup", src->name, res));
    UA_NodeId groupId = rg->head.identifier;
    if(id)
        *id = groupId;

    for(size_t i = 0; i < src->dataSetReadersSize; i++) {
        res = UA_PubSubConfig_createDataSetReader(psm, groupId, &src->dataSetReaders[i],
                                                  source, NULL);
        UA_CHECK_STATUS(res, return res);
    }
    return UA_STATUSCODE_GOOD;
}

/* Files supply existing targets. Only a method can request new target
 * nodes, which need a registered reader as their parent. */
static UA_StatusCode
prepareReaderTargets(UA_Server *server, UA_PubSubConfigSource source,
                     const UA_ExtensionObject *subscribed, UA_DataSetReaderConfig *config,
                     const UA_TargetVariablesDataType **methodTargets) {
    if(source == UA_PUBSUB_CONFIG_FILE) {
        if(subscribed->encoding != UA_EXTENSIONOBJECT_DECODED ||
           !subscribed->content.decoded.data ||
           UA_ExtensionObject_hasDecodedType(subscribed,
               &UA_TYPES[UA_TYPES_SUBSCRIBEDDATASETMIRRORDATATYPE]))
            return UA_STATUSCODE_BADINVALIDARGUMENT;
        if(!UA_ExtensionObject_hasDecodedType(subscribed, &UA_TYPES[UA_TYPES_TARGETVARIABLESDATATYPE]))
            return UA_STATUSCODE_BADINTERNALERROR;
        config->subscribedDataSet.target =
            *(const UA_TargetVariablesDataType*)subscribed->content.decoded.data;
        return checkTargetVariables(server, &config->subscribedDataSet.target);
    }

    if(subscribed->encoding == UA_EXTENSIONOBJECT_ENCODED_NOBODY)
        return UA_STATUSCODE_GOOD;
    if(UA_ExtensionObject_hasDecodedType(
           subscribed, &UA_TYPES[UA_TYPES_STANDALONESUBSCRIBEDDATASETREFDATATYPE])) {
        const UA_StandaloneSubscribedDataSetRefDataType *ref =
            (const UA_StandaloneSubscribedDataSetRefDataType*)subscribed->content.decoded.data;
        if(UA_String_isEmpty(&ref->dataSetName))
            return UA_STATUSCODE_BADINVALIDARGUMENT;
        config->linkedStandaloneSubscribedDataSetName = ref->dataSetName;
        return UA_STATUSCODE_GOOD;
    }
    if(!UA_ExtensionObject_hasDecodedType(subscribed, &UA_TYPES[UA_TYPES_TARGETVARIABLESDATATYPE]))
        return UA_STATUSCODE_BADTYPEMISMATCH;
    *methodTargets = (const UA_TargetVariablesDataType*)subscribed->content.decoded.data;
    return UA_STATUSCODE_GOOD;
}

UA_StatusCode
UA_PubSubConfig_createDataSetReader(UA_PubSubManager *psm, UA_NodeId parent,
                                    const UA_DataSetReaderDataType *src,
                                    UA_PubSubConfigSource source, UA_NodeId *id) {
    UA_DataSetReaderConfig config = {0};
    config.name = src->name;
    config.enabled = src->enabled;
    config.writerGroupId = src->writerGroupId;
    config.dataSetWriterId = src->dataSetWriterId;
    config.dataSetMetaData = src->dataSetMetaData;
    config.dataSetFieldContentMask = src->dataSetFieldContentMask;
    config.messageReceiveTimeout = src->messageReceiveTimeout;
    config.keyFrameCount = src->keyFrameCount;
    config.headerLayoutUri = src->headerLayoutUri;
    config.dataSetReaderProperties.mapSize = src->dataSetReaderPropertiesSize;
    config.dataSetReaderProperties.map = src->dataSetReaderProperties;
    config.messageSettings = src->messageSettings;
    config.transportSettings = src->transportSettings;

    UA_StatusCode res;
    if(!getServiceSession(psm->drv.server, &res))
        return creationFailed(psm, "DataSetReader", src->name, res);

    /* An absent or zero PublisherId accepts every publisher */
    if(src->publisherId.type) {
        res = UA_PublisherId_fromVariant(&config.publisherId, &src->publisherId);
        UA_CHECK_STATUS(res, return creationFailed(psm, "DataSetReader", src->name, res));
    }

    const UA_TargetVariablesDataType *methodTargets = NULL;
    res = prepareReaderTargets(psm->drv.server, source, &src->subscribedDataSet,
                               &config, &methodTargets);
    if(res == UA_STATUSCODE_GOOD) {
        UA_ReaderGroup *rg = UA_ReaderGroup_find(psm, parent);
        UA_DataSetReader *dsr;
        res = UA_DataSetReader_create(psm, rg, &config, methodTargets, &dsr);
        if(res == UA_STATUSCODE_GOOD && id)
            *id = dsr->head.identifier;
    }
    UA_PublisherId_clear(&config.publisherId);
    UA_CHECK_STATUS(res, return creationFailed(psm, "DataSetReader", src->name, res));
    return UA_STATUSCODE_GOOD;
}

UA_StatusCode
UA_PubSubConfig_createConnection(UA_PubSubManager *psm, const UA_PubSubConnectionDataType *src,
                                 UA_PubSubConfigSource source, UA_NodeId *id) {
    UA_PubSubConnectionConfig config = {0};
    config.name = src->name;
    config.enabled = src->enabled;
    config.transportProfileUri = src->transportProfileUri;
    config.connectionProperties.map = src->connectionProperties;
    config.connectionProperties.mapSize = src->connectionPropertiesSize;
    UA_NetworkAddressUrlDataType empty = {0};
    const UA_DataType *type = &UA_TYPES[UA_TYPES_NETWORKADDRESSURLDATATYPE];
    if(UA_ExtensionObject_hasDecodedType(&src->address, type))
        UA_Variant_setScalar(&config.address, src->address.content.decoded.data, type);
    else if(source == UA_PUBSUB_CONFIG_METHOD)
        UA_Variant_setScalar(&config.address, &empty, type);
    else
        return creationFailed(psm, "PubSubConnection", src->name,
                              src->address.encoding == UA_EXTENSIONOBJECT_DECODED ?
                              UA_STATUSCODE_BADINVALIDARGUMENT : UA_STATUSCODE_BADINTERNALERROR);

    const UA_ExtensionObject *transport = &src->transportSettings;
    if(transport->encoding == UA_EXTENSIONOBJECT_DECODED ||
       transport->encoding == UA_EXTENSIONOBJECT_DECODED_NODELETE)
        UA_Variant_setScalar(&config.connectionTransportSettings,
                             transport->content.decoded.data, transport->content.decoded.type);
    else if(transport->encoding != UA_EXTENSIONOBJECT_ENCODED_NOBODY)
        UA_LOG_WARNING(psm->logging, UA_LOGCATEGORY_PUBSUB,
                       "Ignoring the unknown transport settings of the PubSubConnection \"%S\"",
                       src->name);

    UA_StatusCode res = UA_PublisherId_fromVariant(&config.publisherId, &src->publisherId);
    UA_PubSubConnection *c;
    if(res == UA_STATUSCODE_GOOD)
        res = UA_PubSubConnection_create(psm, &config, &c);
    UA_PublisherId_clear(&config.publisherId);
    UA_CHECK_STATUS(res, return creationFailed(psm, "PubSubConnection", src->name, res));

    UA_NodeId connectionId = c->head.identifier;
    if(id)
        *id = connectionId;

    for(size_t i = 0; i < src->writerGroupsSize; i++) {
        res = UA_PubSubConfig_createWriterGroup(psm, connectionId, &src->writerGroups[i],
                                                 source, NULL);
        UA_CHECK_STATUS(res, return res);
    }
    for(size_t i = 0; i < src->readerGroupsSize; i++) {
        res = UA_PubSubConfig_createReaderGroup(psm, connectionId, &src->readerGroups[i],
                                                 source, NULL);
        UA_CHECK_STATUS(res, return res);
    }
    return UA_STATUSCODE_GOOD;
}

#endif

#ifdef UA_ENABLE_PUBSUB_FILE_CONFIG

/* Borrow the scalar configuration until the file wrapper is cleared. */
static UA_StatusCode
extractPubSubConfig(const UA_ExtensionObject *src,
                    const UA_PubSubConfigurationDataType **dst) {
    if(!UA_ExtensionObject_hasDecodedType(src, &UA_TYPES[UA_TYPES_UABINARYFILEDATATYPE]))
        return UA_STATUSCODE_BADINVALIDARGUMENT;

    const UA_UABinaryFileDataType *file =
        (const UA_UABinaryFileDataType*)src->content.decoded.data;
    if(file->body.arrayLength || file->body.arrayDimensionsSize)
        return UA_STATUSCODE_BADNOTIMPLEMENTED;
    if(!UA_Variant_hasScalarType(&file->body, &UA_TYPES[UA_TYPES_PUBSUBCONFIGURATIONDATATYPE]))
        return UA_STATUSCODE_BADTYPEMISMATCH;
    *dst = (const UA_PubSubConfigurationDataType*)file->body.data;
    return UA_STATUSCODE_GOOD;
}

static UA_StatusCode
createPublishedDataSet(UA_PubSubManager *psm,
                       const UA_PublishedDataSetDataType *publishedDataSetParameters,
                       UA_NodeId *publishedDataSetIdent);

static UA_StatusCode
createDataSetFields(UA_PubSubManager *psm,
                    const UA_NodeId *publishedDataSetIdent,
                    const UA_PublishedDataSetDataType *publishedDataSetParameters);

/* Configures with given PubSubConfigurationDataType object */
static UA_StatusCode
updatePubSubConfig(UA_PubSubManager *psm,
                   const UA_PubSubConfigurationDataType *configurationParameters) {
    UA_LOCK_ASSERT(&psm->drv.server->serviceMutex);

    if(psm->drv.state == UA_LIFECYCLESTATE_STOPPING ||
       (psm->drv.state != UA_LIFECYCLESTATE_STOPPED && psm->connectionsSize > 0)) {
        UA_LOG_WARNING(psm->logging, UA_LOGCATEGORY_PUBSUB,
                       "Disable PubSub before replacing an active configuration");
        return UA_STATUSCODE_BADINVALIDSTATE;
    }

    /* An empty manager can keep running, also while the channels of a
     * removed connection close. New components stay disabled until the
     * hierarchy is complete. */
    UA_StatusCode res = UA_PubSubManager_clear(psm);
    if(res != UA_STATUSCODE_GOOD)
        return res;

    /* The old configuration was removed normally. From here on one
     * rollback covers the entire new hierarchy, including earlier siblings. */
    UA_PubSubConnection *c, *next;
    UA_PublishedDataSet *pds, *nextPds;
    for(size_t i = 0; i < configurationParameters->publishedDataSetsSize; i++) {
        UA_NodeId id;
        const UA_PublishedDataSetDataType *params = &configurationParameters->publishedDataSets[i];
        res = createPublishedDataSet(psm, params, &id);
        UA_CHECK_STATUS(res, creationFailed(psm, "PublishedDataSet", params->name, res);
                        goto rollback);
    }

    /* Install the whole hierarchy disabled. Keep the requested flags on the
     * components because the runtime lists can differ from the file order. */
    for(size_t i = 0; i < configurationParameters->connectionsSize; i++) {
        const UA_PubSubConnectionDataType *params = &configurationParameters->connections[i];
        res = UA_PubSubConfig_createConnection(psm, params, UA_PUBSUB_CONFIG_FILE, NULL);
        UA_CHECK_STATUS(res, goto rollback);
    }

    UA_PubSubManager_applyConfiguration(psm, configurationParameters->enabled);
    return UA_STATUSCODE_GOOD;

 rollback:
    /* Release writers before their DataSets. Independent adds completed
     * by application callbacks belong to the application. */
    TAILQ_FOREACH_SAFE(c, &psm->connections, listEntry, next) {
        if(!c->head.registered)
            UA_PubSubComponent_remove(psm, &c->head);
    }
    TAILQ_FOREACH_SAFE(pds, &psm->publishedDataSets, listEntry, nextPds) {
        if(!pds->head.registered)
            UA_PubSubComponent_remove(psm, &pds->head);
    }
    return res;
}

/* Determines whether PublishedDataSet is of type PublishedItems or PublishedEvents.
 * (PublishedEvents are currently not supported!)
 *
 * @param publishedDataSetParameters PublishedDataSet parameters
 * @param config PublishedDataSet configuration object */
static UA_StatusCode
setPublishedDataSetType(UA_PubSubManager *psm,
                        const UA_PublishedDataSetDataType *pdsParams,
                        UA_PublishedDataSetConfig *config) {
    if(pdsParams->dataSetSource.encoding != UA_EXTENSIONOBJECT_DECODED)
        return UA_STATUSCODE_BADINTERNALERROR;

    const UA_DataType *sourceType = pdsParams->dataSetSource.content.decoded.type;
    if(sourceType == &UA_TYPES[UA_TYPES_PUBLISHEDDATAITEMSDATATYPE]) {
        config->publishedDataSetType = UA_PUBSUB_DATASET_PUBLISHEDITEMS;
        return UA_STATUSCODE_GOOD;
    } else if(sourceType == &UA_TYPES[UA_TYPES_PUBLISHEDEVENTSDATATYPE]) {
        /* config.publishedDataSetType = UA_PUBSUB_DATASET_PUBLISHEDEVENTS; */
        UA_LOG_ERROR(psm->logging, UA_LOGCATEGORY_PUBSUB,
                     "[UA_PubSubManager_setPublishedDataSetType] Published events not supported.");
        return UA_STATUSCODE_BADNOTIMPLEMENTED;
    }

    UA_LOG_ERROR(psm->logging, UA_LOGCATEGORY_PUBSUB,
                 "[UA_PubSubManager_setPublishedDataSetType] Invalid DataSetSourceDataType.");
    return UA_STATUSCODE_BADINTERNALERROR;
}

/* Creates PublishedDataSetConfig object from PublishedDataSet object
 *
 * @param psm PubSubManager that shall be configured
 * @param pdsParams publishedDataSet configuration
 * @param pdsIdent NodeId of the publishedDataSet */
static UA_StatusCode
createPublishedDataSet(UA_PubSubManager *psm,
                       const UA_PublishedDataSetDataType *pdsParams,
                       UA_NodeId *pdsIdent) {
    UA_LOCK_ASSERT(&psm->drv.server->serviceMutex);

    UA_PublishedDataSetConfig config;
    memset(&config, 0, sizeof(UA_PublishedDataSetConfig));

    config.name = pdsParams->name;
    UA_StatusCode res = setPublishedDataSetType(psm, pdsParams, &config);
    if(res != UA_STATUSCODE_GOOD)
        return res;

    res = UA_PublishedDataSet_create(psm, &config, pdsIdent).addResult;
    UA_CHECK_STATUS(res, return res);

    /* DataSetField configuration for this publishedDataSet: */
    res = createDataSetFields(psm, pdsIdent, pdsParams);
    if(res != UA_STATUSCODE_GOOD) {
        UA_PublishedDataSet *pds = UA_PublishedDataSet_find(psm, *pdsIdent);
        if(pds)
            UA_PubSubComponent_remove(psm, &pds->head);
    }

    return res;
}

/* Adds DataSetField Variables bound to a certain PublishedDataSet. This method does NOT
 * check, whether the PublishedDataSet actually contains Variables instead of Events!
 *
 * @param psm PubSubManager that shall be configured
 * @param pdsIdent NodeId of the publishedDataSet, the DataSetField belongs to
 * @param publishedDataSetParameters publishedDataSet configuration */
static UA_StatusCode
addDataSetFieldVariables(UA_PubSubManager *psm, const UA_NodeId *pdsIdent,
                         const UA_PublishedDataSetDataType *pdsParams) {
    UA_LOCK_ASSERT(&psm->drv.server->serviceMutex);

    UA_PublishedDataItemsDataType *pdItems = (UA_PublishedDataItemsDataType *)
        pdsParams->dataSetSource.content.decoded.data;
    if(pdItems->publishedDataSize != pdsParams->dataSetMetaData.fieldsSize)
        return UA_STATUSCODE_BADINTERNALERROR;

    for(size_t i = 0; i < pdItems->publishedDataSize; i++) {
        UA_DataSetFieldConfig fc;
        memset(&fc, 0, sizeof(UA_DataSetFieldConfig));
        fc.dataSetFieldType = UA_PUBSUB_DATASETFIELD_VARIABLE;
        fc.field.variable.configurationVersion =
            pdsParams->dataSetMetaData.configurationVersion;
        fc.field.variable.fieldNameAlias = pdsParams->dataSetMetaData.fields[i].name;
        fc.field.variable.promotedField = pdsParams->dataSetMetaData.
            fields[i].fieldFlags & 0x0001;
        fc.field.variable.publishParameters = pdItems->publishedData[i];
        fc.field.variable.maxStringLength =
            pdsParams->dataSetMetaData.fields[i].maxStringLength;
        fc.field.variable.description =
            pdsParams->dataSetMetaData.fields[i].description;
        fc.field.variable.dataSetFieldId =
            pdsParams->dataSetMetaData.fields[i].dataSetFieldId;

        UA_NodeId fieldIdent;
        UA_StatusCode res = UA_DataSetField_create(psm, *pdsIdent, &fc, &fieldIdent).result;
        if(res != UA_STATUSCODE_GOOD) {
            UA_LOG_ERROR(psm->logging, UA_LOGCATEGORY_PUBSUB,
                         "[UA_PubSubManager_addDataSetFieldVariables] "
                         "Adding DataSetField Variable failed.");
            return res;
        }

        /* The public field configuration does not carry every FieldMetaData
         * member. Preserve the serialized schema verbatim after validating
         * that the source node can be used to create the field. */
        UA_DataSetField *field = UA_DataSetField_find(psm, fieldIdent);
        if(!field)
            return UA_STATUSCODE_BADINTERNALERROR;
        UA_FieldMetaData_clear(&field->fieldMetaData);
        res = UA_FieldMetaData_copy(&pdsParams->dataSetMetaData.fields[i],
                                    &field->fieldMetaData);
        if(res != UA_STATUSCODE_GOOD)
            return res;
    }

    UA_PublishedDataSet *pds = UA_PublishedDataSet_find(psm, *pdsIdent);
    if(!pds)
        return UA_STATUSCODE_BADINTERNALERROR;
    UA_DataSetMetaDataType replacement;
    UA_DataSetMetaDataType_init(&replacement);
    UA_StatusCode res = UA_DataSetMetaDataType_copy(&pdsParams->dataSetMetaData,
                                                    &replacement);
    if(res != UA_STATUSCODE_GOOD)
        return res;
    UA_DataSetMetaDataType_clear(&pds->dataSetMetaData);
    pds->dataSetMetaData = replacement;

    return UA_STATUSCODE_GOOD;
}

/* Checks if PublishedDataSet contains event or variable fields and calls the
 * corresponding method to add these fields.
 *
 * @param psm PubSubManager that shall be configured
 * @param pdsIdent NodeId of the publishedDataSet, the DataSetFields belongs to
 * @param pdsParams publishedDataSet configuration */
static UA_StatusCode
createDataSetFields(UA_PubSubManager *psm, const UA_NodeId *pdsIdent,
                    const UA_PublishedDataSetDataType *pdsParams) {
    UA_LOCK_ASSERT(&psm->drv.server->serviceMutex);

    if(pdsParams->dataSetSource.encoding != UA_EXTENSIONOBJECT_DECODED)
        return UA_STATUSCODE_BADINTERNALERROR;

    if(pdsParams->dataSetSource.content.decoded.type ==
       &UA_TYPES[UA_TYPES_PUBLISHEDDATAITEMSDATATYPE])
        return addDataSetFieldVariables(psm, pdsIdent, pdsParams);

    /* TODO: Implement Routine for adding Event DataSetFields */
    if(pdsParams->dataSetSource.content.decoded.type ==
       &UA_TYPES[UA_TYPES_PUBLISHEDEVENTSDATATYPE]) {
        UA_LOG_ERROR(psm->logging, UA_LOGCATEGORY_PUBSUB,
                     "[UA_PubSubManager_createDataSetFields] "
                     "Published events not supported.");
        return UA_STATUSCODE_BADNOTIMPLEMENTED;
    }

    UA_LOG_ERROR(psm->logging, UA_LOGCATEGORY_PUBSUB,
                 "[UA_PubSubManager_createDataSetFields] "
                 "Invalid DataSetSourceDataType.");
    return UA_STATUSCODE_BADINTERNALERROR;
}

UA_StatusCode
loadPubSubConfigFromByteString(UA_Server *server, const UA_ByteString buffer) {
    UA_LOCK_ASSERT(&server->serviceMutex);
    UA_PubSubManager *psm = getPSM(server);
    if(!psm)
        return UA_STATUSCODE_BADINTERNALERROR;

    size_t offset = 0;
    UA_ExtensionObject file;
    const UA_PubSubConfigurationDataType *config;
    UA_StatusCode res = UA_ExtensionObject_decodeBinary(&buffer, &offset, &file);
    if(res == UA_STATUSCODE_GOOD)
        res = extractPubSubConfig(&file, &config);
    if(res == UA_STATUSCODE_GOOD)
        res = updatePubSubConfig(psm, config);
    if(res != UA_STATUSCODE_GOOD)
        UA_LOG_ERROR(psm->logging, UA_LOGCATEGORY_PUBSUB,
                     "Loading PubSub configuration failed with %s", UA_StatusCode_name(res));
    UA_ExtensionObject_clear(&file);
    return res;
}

UA_StatusCode
UA_Server_loadPubSubConfigFromByteString(UA_Server *server, const UA_ByteString buffer) {
    if(!server)
        return UA_STATUSCODE_BADINVALIDARGUMENT;
    lockServer(server);
    UA_StatusCode res = loadPubSubConfigFromByteString(server, buffer);
    unlockServer(server);
    return res;
}

/* Encodes a PubSubConfigurationDataType object as ByteString using the UA Binary Data
 * Encoding */
static UA_StatusCode
encodePubSubConfiguration(UA_PubSubManager *psm,
                          UA_PubSubConfigurationDataType *configurationParameters,
                          UA_ByteString *buffer) {
    UA_UABinaryFileDataType binFile;
    memset(&binFile, 0, sizeof(UA_UABinaryFileDataType));
    /*Perhaps, additional initializations of binFile are necessary here.*/

    UA_Variant_setScalar(&binFile.body, configurationParameters,
                         &UA_TYPES[UA_TYPES_PUBSUBCONFIGURATIONDATATYPE]);

    UA_ExtensionObject container;
    memset(&container, 0, sizeof(UA_ExtensionObject));
    container.encoding = UA_EXTENSIONOBJECT_DECODED;
    container.content.decoded.type = &UA_TYPES[UA_TYPES_UABINARYFILEDATATYPE];
    container.content.decoded.data = &binFile;

    size_t fileSize = UA_ExtensionObject_calcSizeBinary(&container);
    buffer->data = (UA_Byte*)UA_calloc(fileSize, sizeof(UA_Byte));
    if(buffer->data == NULL) {
        UA_LOG_ERROR(psm->logging, UA_LOGCATEGORY_PUBSUB,
                     "[UA_PubSubManager_encodePubSubConfiguration] Allocating buffer failed");
        return UA_STATUSCODE_BADOUTOFMEMORY;
    }

    buffer->length = fileSize;

    UA_Byte *bufferPos = buffer->data;
    UA_StatusCode res =
        UA_ExtensionObject_encodeBinary(&container, &bufferPos, bufferPos + fileSize);
    if(res != UA_STATUSCODE_GOOD) {
        UA_LOG_ERROR(psm->logging, UA_LOGCATEGORY_PUBSUB,
                     "[UA_PubSubManager_encodePubSubConfiguration] Encoding failed");
    }
    return res;
}

static UA_StatusCode
generatePublishedDataSetDataType(UA_PubSubManager *psm,
                                 const UA_PublishedDataSet *src,
                                 UA_PublishedDataSetDataType *dst) {
    if(src->config.publishedDataSetType != UA_PUBSUB_DATASET_PUBLISHEDITEMS)
        return UA_STATUSCODE_BADNOTIMPLEMENTED;

    memset(dst, 0, sizeof(UA_PublishedDataSetDataType));

    UA_PublishedDataItemsDataType *tmp = UA_PublishedDataItemsDataType_new();
    if(!tmp)
        return UA_STATUSCODE_BADOUTOFMEMORY;
    UA_StatusCode res = UA_String_copy(&src->config.name, &dst->name);

    /* Copy the complete runtime metadata so the exported dataset retains its
     * identity, field types, dimensions and encoding bounds. */
    res |= UA_DataSetMetaDataType_copy(&src->dataSetMetaData, &dst->dataSetMetaData);
    if(res != UA_STATUSCODE_GOOD) {
        UA_LOG_ERROR(psm->logging, UA_LOGCATEGORY_PUBSUB,
                     "generatePublishedDataSetDataType: DataSetMetaData copy failed");
        UA_PublishedDataSetDataType_clear(dst);
        UA_PublishedDataItemsDataType_delete(tmp);
        return res;
    }

    size_t index = 0;
    tmp->publishedDataSize = src->fieldSize;
    if(tmp->publishedDataSize > 0) {
        tmp->publishedData = (UA_PublishedVariableDataType*)
            UA_Array_new(tmp->publishedDataSize,
                         &UA_TYPES[UA_TYPES_PUBLISHEDVARIABLEDATATYPE]);
        if(!tmp->publishedData) {
            UA_LOG_ERROR(psm->logging, UA_LOGCATEGORY_PUBSUB,
                         "Allocation memory failed");
            UA_PublishedDataItemsDataType_delete(tmp);
            UA_PublishedDataSetDataType_clear(dst);
            return UA_STATUSCODE_BADOUTOFMEMORY;
        }
    }

    UA_DataSetField *dsf, *dsf_tmp = NULL;
    TAILQ_FOREACH_SAFE(dsf ,&src->fields, listEntry, dsf_tmp) {
        res = UA_PublishedVariableDataType_copy(
            &dsf->config.field.variable.publishParameters,
            &tmp->publishedData[index]);
        if(res != UA_STATUSCODE_GOOD) {
            UA_PublishedDataItemsDataType_delete(tmp);
            UA_PublishedDataSetDataType_clear(dst);
            return res;
        }
        index++;
    }
    UA_ExtensionObject_setValue(&dst->dataSetSource, tmp,
                                &UA_TYPES[UA_TYPES_PUBLISHEDDATAITEMSDATATYPE]);

    return UA_STATUSCODE_GOOD;
}

static UA_StatusCode
generateDataSetWriterDataType(const UA_DataSetWriter *src,
                               UA_DataSetWriterDataType *dst) {
    UA_StatusCode res = UA_STATUSCODE_GOOD;
    memset(dst, 0, sizeof(UA_DataSetWriterDataType));
    res |= UA_String_copy(&src->config.name, &dst->name);
    dst->dataSetWriterId = src->config.dataSetWriterId;
    dst->keyFrameCount = src->config.keyFrameCount;
    dst->dataSetFieldContentMask = src->config.dataSetFieldContentMask;
    res |= UA_ExtensionObject_copy(&src->config.messageSettings, &dst->messageSettings);
    res |= UA_ExtensionObject_copy(&src->config.transportSettings, &dst->transportSettings);
    res |= UA_String_copy(&src->config.dataSetName, &dst->dataSetName);
    /* Preserve the enabled flag so a save→load round-trip keeps components
     * enabled instead of silently disabling everything. */
    dst->enabled = src->config.enabled;
    if(res != UA_STATUSCODE_GOOD) {
        UA_DataSetWriterDataType_clear(dst);
        return res;
    }

    res = UA_Array_copy(src->config.dataSetWriterProperties.map,
                        src->config.dataSetWriterProperties.mapSize,
                        (void**)&dst->dataSetWriterProperties,
                        &UA_TYPES[UA_TYPES_KEYVALUEPAIR]);
    if(res == UA_STATUSCODE_GOOD)
        dst->dataSetWriterPropertiesSize = src->config.dataSetWriterProperties.mapSize;
    else
        UA_DataSetWriterDataType_clear(dst);

    return res;
}

static UA_StatusCode
generateWriterGroupDataType(const UA_WriterGroup *src,
                             UA_WriterGroupDataType *dst) {
    memset(dst, 0, sizeof(UA_WriterGroupDataType));

    /* Copy the group settings into an independently owned export object.
     * Clear the partial object if any of its members cannot be copied. */
    UA_StatusCode res = UA_String_copy(&src->config.name, &dst->name);
    dst->writerGroupId = src->config.writerGroupId;
    dst->publishingInterval = src->config.publishingInterval;
    dst->keepAliveTime = src->config.keepAliveTime;
    dst->priority = src->config.priority;
    dst->securityMode = src->config.securityMode;
    dst->enabled = src->config.enabled;
    dst->maxNetworkMessageSize = src->config.maxNetworkMessageSize;
    res |= UA_Array_copy(src->config.localeIds, src->config.localeIdsSize,
                         (void**)&dst->localeIds, &UA_TYPES[UA_TYPES_STRING]);
    dst->localeIdsSize =
        dst->localeIds ? src->config.localeIdsSize : 0;
    res |= UA_String_copy(&src->config.headerLayoutUri,
                          &dst->headerLayoutUri);
    res |= UA_String_copy(&src->config.securityGroupId, &dst->securityGroupId);
    res |= UA_ExtensionObject_copy(&src->config.transportSettings,
                                   &dst->transportSettings);
    res |= UA_ExtensionObject_copy(&src->config.messageSettings,
                                   &dst->messageSettings);
    res |= UA_Array_copy(src->config.securityKeyServices,
                         src->config.securityKeyServicesSize,
                         (void**)&dst->securityKeyServices,
                         &UA_TYPES[UA_TYPES_ENDPOINTDESCRIPTION]);
    dst->securityKeyServicesSize =
        dst->securityKeyServices ? src->config.securityKeyServicesSize : 0;
    res |= UA_Array_copy(src->config.groupProperties.map,
                         src->config.groupProperties.mapSize,
                         (void**)&dst->groupProperties,
                         &UA_TYPES[UA_TYPES_KEYVALUEPAIR]);
    dst->groupPropertiesSize =
        dst->groupProperties ? src->config.groupProperties.mapSize : 0;
    if(res != UA_STATUSCODE_GOOD) {
        UA_WriterGroupDataType_clear(dst);
        return res;
    }

    /* Export the child writers in list order, with the group owning their
     * configuration array. */
    if(src->writersCount > 0) {
        dst->dataSetWriters = (UA_DataSetWriterDataType*)
            UA_calloc(src->writersCount, sizeof(UA_DataSetWriterDataType));
        if(!dst->dataSetWriters) {
            UA_WriterGroupDataType_clear(dst);
            return UA_STATUSCODE_BADOUTOFMEMORY;
        }
    }
    dst->dataSetWritersSize = src->writersCount;

    UA_DataSetWriter *dsw;
    size_t dsWriterIndex = 0;
    LIST_FOREACH(dsw, &src->writers, listEntry) {
        res = generateDataSetWriterDataType(dsw,
                                             &dst->dataSetWriters[dsWriterIndex]);
        if(res != UA_STATUSCODE_GOOD) {
            UA_WriterGroupDataType_clear(dst);
            return res;
        }
        dsWriterIndex++;
    }
    return UA_STATUSCODE_GOOD;
}

static UA_StatusCode
generateDataSetReaderDataType(const UA_DataSetReader *src,
                              UA_DataSetReaderDataType *dst) {
    /* Copy the reader's matching, timing and metadata settings into the
     * standard configuration representation. */
    UA_StatusCode res = UA_STATUSCODE_GOOD;
    memset(dst, 0, sizeof(UA_DataSetReaderDataType));
    dst->writerGroupId = src->config.writerGroupId;
    dst->dataSetWriterId = src->config.dataSetWriterId;
    dst->dataSetFieldContentMask = src->config.dataSetFieldContentMask;
    dst->messageReceiveTimeout = src->config.messageReceiveTimeout;
    dst->keyFrameCount = src->config.keyFrameCount;
    /* Preserve the enabled flag for round-trip consistency. */
    dst->enabled = src->config.enabled;
    res |= UA_String_copy(&src->config.name, &dst->name);
    res |= UA_DataSetMetaDataType_copy(&src->config.dataSetMetaData,
                                       &dst->dataSetMetaData);
    res |= UA_ExtensionObject_copy(&src->config.messageSettings, &dst->messageSettings);
    res |= UA_ExtensionObject_copy(&src->config.transportSettings, &dst->transportSettings);
    res |= UA_String_copy(&src->config.headerLayoutUri, &dst->headerLayoutUri);
    res |= UA_Array_copy(src->config.dataSetReaderProperties.map,
                         src->config.dataSetReaderProperties.mapSize,
                         (void**)&dst->dataSetReaderProperties,
                         &UA_TYPES[UA_TYPES_KEYVALUEPAIR]);
    dst->dataSetReaderPropertiesSize =
        dst->dataSetReaderProperties ? src->config.dataSetReaderProperties.mapSize : 0;

    /* A null PublisherId accepts every publisher */
    if(UA_DataSetReader_hasPublisherIdFilter(&src->config)) {
        UA_Variant var;
        UA_Variant_init(&var);
        UA_PublisherId_toVariant(&src->config.publisherId, &var);
        res |= UA_Variant_copy(&var, &dst->publisherId);
    }
    if(res != UA_STATUSCODE_GOOD) {
        UA_DataSetReaderDataType_clear(dst);
        return res;
    }

    /* Copy the target mappings into an owned ExtensionObject payload. */
    UA_TargetVariablesDataType *tmpTarget = UA_TargetVariablesDataType_new();
    if(!tmpTarget) {
        UA_DataSetReaderDataType_clear(dst);
        return UA_STATUSCODE_BADOUTOFMEMORY;
    }

    const UA_TargetVariablesDataType *targets = &src->config.subscribedDataSet.target;
    if(targets->targetVariablesSize > 0) {
        tmpTarget->targetVariables = (UA_FieldTargetDataType *)
            UA_calloc(targets->targetVariablesSize, sizeof(UA_FieldTargetDataType));
        if(!tmpTarget->targetVariables) {
            UA_TargetVariablesDataType_delete(tmpTarget);
            UA_DataSetReaderDataType_clear(dst);
            return UA_STATUSCODE_BADOUTOFMEMORY;
        }
    }
    tmpTarget->targetVariablesSize = targets->targetVariablesSize;
    for(size_t i = 0; i < tmpTarget->targetVariablesSize; i++) {
        res = UA_FieldTargetDataType_copy(&targets->targetVariables[i],
                                          &tmpTarget->targetVariables[i]);
        if(res != UA_STATUSCODE_GOOD) {
            UA_TargetVariablesDataType_delete(tmpTarget);
            UA_DataSetReaderDataType_clear(dst);
            return res;
        }
    }

    /* Transfer the target mapping to the exported reader. */
    UA_ExtensionObject_setValue(&dst->subscribedDataSet, tmpTarget,
                                &UA_TYPES[UA_TYPES_TARGETVARIABLESDATATYPE]);

    return UA_STATUSCODE_GOOD;
}

static UA_StatusCode
generateReaderGroupDataType(const UA_ReaderGroup *src,
                             UA_ReaderGroupDataType *dst) {
    memset(dst, 0, sizeof(UA_ReaderGroupDataType));

    /* Copy the group settings into an independently owned export object.
     * Clear the partial object if any of its members cannot be copied. */
    UA_StatusCode res = UA_String_copy(&src->config.name, &dst->name);
    dst->enabled = src->config.enabled;
    dst->securityMode = src->config.securityMode;
    dst->maxNetworkMessageSize = src->config.maxNetworkMessageSize;
    res |= UA_String_copy(&src->config.securityGroupId, &dst->securityGroupId);
    res |= UA_ExtensionObject_copy(&src->config.transportSettings,
                                   &dst->transportSettings);
    res |= UA_ExtensionObject_copy(&src->config.messageSettings,
                                   &dst->messageSettings);
    res |= UA_Array_copy(src->config.securityKeyServices,
                         src->config.securityKeyServicesSize,
                         (void**)&dst->securityKeyServices,
                         &UA_TYPES[UA_TYPES_ENDPOINTDESCRIPTION]);
    dst->securityKeyServicesSize =
        dst->securityKeyServices ? src->config.securityKeyServicesSize : 0;
    res |= UA_Array_copy(src->config.groupProperties.map,
                         src->config.groupProperties.mapSize,
                         (void**)&dst->groupProperties,
                         &UA_TYPES[UA_TYPES_KEYVALUEPAIR]);
    dst->groupPropertiesSize =
        dst->groupProperties ? src->config.groupProperties.mapSize : 0;
    if(res != UA_STATUSCODE_GOOD) {
        UA_ReaderGroupDataType_clear(dst);
        return res;
    }

    /* Export the child readers in list order, with the group owning their
     * configuration array. */
    if(src->readersCount > 0) {
        dst->dataSetReaders = (UA_DataSetReaderDataType*)
            UA_calloc(src->readersCount, sizeof(UA_DataSetReaderDataType));
        if(!dst->dataSetReaders) {
            UA_ReaderGroupDataType_clear(dst);
            return UA_STATUSCODE_BADOUTOFMEMORY;
        }
    }
    dst->dataSetReadersSize = src->readersCount;

    size_t i = 0;
    UA_DataSetReader *dsr, *dsr_tmp = NULL;
    LIST_FOREACH_SAFE(dsr, &src->readers, listEntry, dsr_tmp) {
        res = generateDataSetReaderDataType(dsr, &dst->dataSetReaders[i]);
        if(res != UA_STATUSCODE_GOOD) {
            UA_ReaderGroupDataType_clear(dst);
            return res;
        }
        i++;
    }

    return UA_STATUSCODE_GOOD;
}

/* Generates a PubSubConnectionDataType object from a PubSubConnection. */
static UA_StatusCode
generatePubSubConnectionDataType(UA_PubSubManager *psm,
                                 const UA_PubSubConnection *src,
                                 UA_PubSubConnectionDataType *dst) {
    const UA_DataType *publisherIdType;
    memset(dst, 0, sizeof(UA_PubSubConnectionDataType));

    UA_StatusCode res = UA_String_copy(&src->config.name, &dst->name);
    res |= UA_String_copy(&src->config.transportProfileUri,
                          &dst->transportProfileUri);
    if(res != UA_STATUSCODE_GOOD) {
        UA_PubSubConnectionDataType_clear(dst);
        return res;
    }
    dst->enabled = src->config.enabled;

    res = UA_Array_copy(src->config.connectionProperties.map,
                        src->config.connectionProperties.mapSize,
                        (void**)&dst->connectionProperties,
                        &UA_TYPES[UA_TYPES_KEYVALUEPAIR]);
    if(res != UA_STATUSCODE_GOOD) {
        UA_PubSubConnectionDataType_clear(dst);
        return res;
    }
    dst->connectionPropertiesSize = src->config.connectionProperties.mapSize;

    switch (src->config.publisherId.idType) {
        case UA_PUBLISHERIDTYPE_BYTE:
            publisherIdType = &UA_TYPES[UA_TYPES_BYTE];
            break;
        case UA_PUBLISHERIDTYPE_UINT16:
            publisherIdType = &UA_TYPES[UA_TYPES_UINT16];
            break;
        case UA_PUBLISHERIDTYPE_UINT32:
            publisherIdType = &UA_TYPES[UA_TYPES_UINT32];
            break;
        case UA_PUBLISHERIDTYPE_UINT64:
            publisherIdType = &UA_TYPES[UA_TYPES_UINT64];
            break;
        case UA_PUBLISHERIDTYPE_STRING:
            publisherIdType = &UA_TYPES[UA_TYPES_STRING];
            break;
        default:
            UA_LOG_ERROR(psm->logging, UA_LOGCATEGORY_PUBSUB,
                         "generatePubSubConnectionDataType(): publisher Id type is not supported");
            UA_PubSubConnectionDataType_clear(dst);
            return UA_STATUSCODE_BADINTERNALERROR;
    }
    res = UA_Variant_setScalarCopy(&dst->publisherId,
                                   &src->config.publisherId.id,
                                   publisherIdType);
    if(res != UA_STATUSCODE_GOOD) {
        UA_PubSubConnectionDataType_clear(dst);
        return res;
    }

    /* Possibly, array size and dimensions of src->config->address and
     * src->config->connectionTransportSettings should be checked beforehand. */
    dst->address.encoding = UA_EXTENSIONOBJECT_DECODED;
    dst->address.content.decoded.type = src->config.address.type;
    res = UA_Array_copy(src->config.address.data, 1,
                        &dst->address.content.decoded.data,
                        src->config.address.type);
    if(res != UA_STATUSCODE_GOOD) {
        UA_PubSubConnectionDataType_clear(dst);
        return res;
    }

    if(src->config.connectionTransportSettings.data) {
        dst->transportSettings.encoding = UA_EXTENSIONOBJECT_DECODED;
        dst->transportSettings.content.decoded.type =
            src->config.connectionTransportSettings.type;
        res = UA_Array_copy(src->config.connectionTransportSettings.data, 1,
                            &dst->transportSettings.content.decoded.data,
                            src->config.connectionTransportSettings.type);

        if(res != UA_STATUSCODE_GOOD) {
            UA_PubSubConnectionDataType_clear(dst);
            return res;
        }
    }

    /* Export each writer group and its writers beneath this connection. */
    if(src->writerGroupsSize > 0) {
        dst->writerGroups = (UA_WriterGroupDataType*)
            UA_calloc(src->writerGroupsSize, sizeof(UA_WriterGroupDataType));
        if(!dst->writerGroups) {
            UA_PubSubConnectionDataType_clear(dst);
            return UA_STATUSCODE_BADOUTOFMEMORY;
        }
    }

    dst->writerGroupsSize = src->writerGroupsSize;
    UA_WriterGroup *wg, *wg_tmp = NULL;
    size_t wgIndex = 0;
    LIST_FOREACH_SAFE(wg, &src->writerGroups, listEntry, wg_tmp) {
        res = generateWriterGroupDataType(wg, &dst->writerGroups[wgIndex]);
        if(res != UA_STATUSCODE_GOOD) {
            UA_PubSubConnectionDataType_clear(dst);
            return res;
        }
        wgIndex++;
    }

    /* Export each reader group and its readers beneath this connection. */
    if(src->readerGroupsSize > 0) {
        dst->readerGroups = (UA_ReaderGroupDataType*)
            UA_calloc(src->readerGroupsSize, sizeof(UA_ReaderGroupDataType));
        if(!dst->readerGroups) {
            UA_PubSubConnectionDataType_clear(dst);
            return UA_STATUSCODE_BADOUTOFMEMORY;
        }
    }

    dst->readerGroupsSize = src->readerGroupsSize;
    UA_ReaderGroup *rg = NULL;
    size_t rgIndex = 0;
    LIST_FOREACH(rg, &src->readerGroups, listEntry) {
        res = generateReaderGroupDataType(rg, &dst->readerGroups[rgIndex]);
        if(res != UA_STATUSCODE_GOOD) {
            UA_PubSubConnectionDataType_clear(dst);
            return res;
        }
        rgIndex++;
    }

    return UA_STATUSCODE_GOOD;
}

static UA_StatusCode
generatePubSubConfigurationDataType(UA_PubSubManager *psm,
                                    UA_PubSubConfigurationDataType *configDT) {
    UA_LOCK_ASSERT(&psm->drv.server->serviceMutex);

    UA_PubSubConfigurationDataType_init(configDT);

    /* Preserve whether the manager is started so loading this configuration
     * restores its global enabled state. */
    configDT->enabled = (psm->drv.state == UA_LIFECYCLESTATE_STARTED);

    /* Export the published datasets that the writer configurations reference.
     */
    configDT->publishedDataSetsSize = psm->publishedDataSetsSize;
    if(configDT->publishedDataSetsSize > 0) {
        configDT->publishedDataSets = (UA_PublishedDataSetDataType*)
            UA_calloc(configDT->publishedDataSetsSize,
                      sizeof(UA_PublishedDataSetDataType));
        if(configDT->publishedDataSets == NULL)
            return UA_STATUSCODE_BADOUTOFMEMORY;
    }

    UA_PublishedDataSet *pds;
    UA_UInt32 pdsIndex = 0;
    UA_StatusCode res = UA_STATUSCODE_GOOD;
    TAILQ_FOREACH(pds, &psm->publishedDataSets, listEntry) {
        UA_PublishedDataSetDataType *dst = &configDT->publishedDataSets[pdsIndex];
        res = generatePublishedDataSetDataType(psm, pds, dst);
        if(res != UA_STATUSCODE_GOOD) {
            UA_LOG_ERROR(psm->logging, UA_LOGCATEGORY_PUBSUB,
                         "[UA_PubSubManager_generatePubSubConfigurationDataType] "
                         "retrieving PublishedDataSet configuration failed");
            return res;
        }
        pdsIndex++;
    }

    /* Export the connection hierarchy, including its groups and readers or
     * writers. */
    configDT->connectionsSize = psm->connectionsSize;
    if(configDT->connectionsSize > 0) {
        configDT->connections = (UA_PubSubConnectionDataType*)
            UA_calloc(configDT->connectionsSize,
                      sizeof(UA_PubSubConnectionDataType));
        if(configDT->connections == NULL)
            return UA_STATUSCODE_BADOUTOFMEMORY;
    }

    UA_UInt32 connectionIndex = 0;
    UA_PubSubConnection *connection;
    TAILQ_FOREACH(connection, &psm->connections, listEntry) {
        UA_PubSubConnectionDataType *cdt = &configDT->connections[connectionIndex];
        res = generatePubSubConnectionDataType(psm, connection, cdt);
        if(res != UA_STATUSCODE_GOOD) {
            UA_LOG_ERROR(psm->logging, UA_LOGCATEGORY_PUBSUB,
                         "[UA_PubSubManager_generatePubSubConfigurationDataType] "
                         "retrieving PubSubConnection configuration failed");
            return res;
        }
        connectionIndex++;
    }

    return UA_STATUSCODE_GOOD;
}

UA_StatusCode
UA_Server_writePubSubConfigurationToByteString(UA_Server *server,
                                               UA_ByteString *buffer) {
    if(!server || !buffer)
        return UA_STATUSCODE_BADINVALIDARGUMENT;

    lockServer(server);

    UA_PubSubManager *psm = getPSM(server);
    if(!psm) {
        unlockServer(server);
        return UA_STATUSCODE_BADINTERNALERROR;
    }

    UA_PubSubConfigurationDataType config;
    UA_PubSubConfigurationDataType_init(&config);

    UA_StatusCode res = generatePubSubConfigurationDataType(psm, &config);
    if(res != UA_STATUSCODE_GOOD) {
        UA_LOG_ERROR(psm->logging, UA_LOGCATEGORY_PUBSUB,
                     "Retrieving PubSub configuration failed");
        goto cleanup;
    }

    res = encodePubSubConfiguration(psm, &config, buffer);
    if(res != UA_STATUSCODE_GOOD) {
        UA_LOG_ERROR(psm->logging, UA_LOGCATEGORY_PUBSUB,
                     "encoding PubSub configuration failed");
        goto cleanup;
    }

    UA_LOG_INFO(psm->logging, UA_LOGCATEGORY_PUBSUB,
                "Saving PubSub config was successful");

 cleanup:
    unlockServer(server);
    UA_PubSubConfigurationDataType_clear(&config);
    return res;
}

#endif /* UA_ENABLE_PUBSUB_FILE_CONFIG */
