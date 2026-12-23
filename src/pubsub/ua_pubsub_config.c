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

/* Only used on the freshly decoded file. Move the reserved entry past
 * the borrowed view so the component never exposes it, even in creation
 * callbacks. The decoder still owns and clears the entire array. */
static const UA_UInt16 *
takeLayoutProperty(UA_KeyValueMap *view, UA_QualifiedName key) {
    for(size_t i = 0; i < view->mapSize; i++) {
        UA_KeyValuePair *pair = &view->map[i];
        if(!UA_QualifiedName_equal(&pair->key, &key) ||
           !UA_Variant_hasScalarType(&pair->value, &UA_TYPES[UA_TYPES_UINT16]))
            continue;
        UA_KeyValuePair saved = *pair;
        view->mapSize--;
        memmove(pair, pair + 1, (view->mapSize - i) * sizeof(*pair));
        view->map[view->mapSize] = saved;
        return (const UA_UInt16*)saved.value.data;
    }
    return NULL;
}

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
        const UA_UInt16 *limit = takeLayoutProperty(&config.groupProperties, UA_PUBSUB_WRITER_LIMIT);
        config.maxEncapsulatedDataSetMessageCount = limit ? *limit : 255;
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

/* ReaderGroupDataType has no encoding field. Explicit settings and the
 * optional file hint must agree. Only an unconstrained group inherits
 * the transport mapping. Resolve this before any registration callback. */
static UA_StatusCode
resolveReaderEncoding(const UA_ReaderGroupDataType *group, UA_Boolean jsonTransport,
                      const UA_UInt16 *fileHint, UA_PubSubEncodingType *encoding) {
    if(fileHint && *fileHint > UA_PUBSUB_ENCODING_JSON)
        return UA_STATUSCODE_BADCONFIGURATIONERROR;

    UA_Boolean explicitMapping = (fileHint != NULL);
    *encoding = jsonTransport ? UA_PUBSUB_ENCODING_JSON : UA_PUBSUB_ENCODING_UADP;
    if(fileHint)
        *encoding = (UA_PubSubEncodingType)*fileHint;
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
    const UA_UInt16 *hint = NULL;
    if(source == UA_PUBSUB_CONFIG_FILE)
        hint = takeLayoutProperty(&config.groupProperties, UA_PUBSUB_READER_ENCODING);
    UA_ReaderGroup *rg;
    UA_StatusCode res = resolveReaderEncoding(src, c->json, hint, &config.encodingMimeType);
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
createPublishedDataSet(UA_PubSubManager *psm, const UA_PublishedDataSetDataType *src) {
    const UA_ExtensionObject *source = &src->dataSetSource;
    if(UA_ExtensionObject_hasDecodedType(source, &UA_TYPES[UA_TYPES_PUBLISHEDEVENTSDATATYPE]))
        return UA_STATUSCODE_BADNOTIMPLEMENTED;
    if(!UA_ExtensionObject_hasDecodedType(source, &UA_TYPES[UA_TYPES_PUBLISHEDDATAITEMSDATATYPE]))
        return UA_STATUSCODE_BADINTERNALERROR;

    UA_PublishedDataSetConfig config = {0};
    config.name = src->name;
    config.publishedDataSetType = UA_PUBSUB_DATASET_PUBLISHEDITEMS;
    const UA_PublishedDataItemsDataType *items =
        (const UA_PublishedDataItemsDataType*)source->content.decoded.data;
    if(items->publishedDataSize != src->dataSetMetaData.fieldsSize)
        return UA_STATUSCODE_BADINTERNALERROR;
    UA_PublishedDataItemsTemplateConfig initial = {
        src->dataSetMetaData, items->publishedDataSize, items->publishedData
    };
    return UA_PublishedDataSet_create(psm, &config, &initial, NULL).addResult;
}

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
        const UA_PublishedDataSetDataType *params = &configurationParameters->publishedDataSets[i];
        res = createPublishedDataSet(psm, params);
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

static UA_StatusCode
encodePubSubConfiguration(UA_PubSubConfigurationDataType *config, UA_ByteString *buffer) {
    UA_UABinaryFileDataType file = {0};
    UA_Variant_setScalar(&file.body, config, &UA_TYPES[UA_TYPES_PUBSUBCONFIGURATIONDATATYPE]);
    UA_ExtensionObject container;
    UA_ExtensionObject_setValueNoDelete(&container, &file,
                                        &UA_TYPES[UA_TYPES_UABINARYFILEDATATYPE]);
    *buffer = UA_BYTESTRING_NULL;
    return UA_encodeBinary(&container, &UA_TYPES[UA_TYPES_EXTENSIONOBJECT], buffer, NULL);
}

static UA_StatusCode
generatePublishedDataSetDataType(const UA_PublishedDataSet *src,
                                 UA_PublishedDataSetDataType *dst) {
    /* Both native forms publish the same live list of variables. */
    if(src->config.publishedDataSetType != UA_PUBSUB_DATASET_PUBLISHEDITEMS &&
       src->config.publishedDataSetType != UA_PUBSUB_DATASET_PUBLISHEDITEMS_TEMPLATE)
        return UA_STATUSCODE_BADNOTIMPLEMENTED;

    UA_StatusCode res = UA_String_copy(&src->config.name, &dst->name);
    UA_CHECK_STATUS(res, return res);
    /* Preserve field identities, types, dimensions and encoding bounds. */
    res = UA_DataSetMetaDataType_copy(&src->dataSetMetaData, &dst->dataSetMetaData);
    UA_CHECK_STATUS(res, return res);

    /* The enclosing configuration owns even a partially built source. */
    UA_PublishedDataItemsDataType *items = UA_PublishedDataItemsDataType_new();
    if(!items)
        return UA_STATUSCODE_BADOUTOFMEMORY;
    UA_ExtensionObject_setValue(&dst->dataSetSource, items,
                                &UA_TYPES[UA_TYPES_PUBLISHEDDATAITEMSDATATYPE]);
    if(src->dataSetMetaData.fieldsSize == 0)
        return UA_STATUSCODE_GOOD;

    return UA_PublishedDataSet_getPublishedVariables(src, &items->publishedDataSize,
                                                    &items->publishedData);
}

static UA_StatusCode
generateDataSetWriterDataType(const UA_DataSetWriter *src,
                               UA_DataSetWriterDataType *dst) {
    /* The native API links the DataSet by id. Its current name is
     * authoritative even when the caller supplied no name or a stale one. */
    UA_DataSetWriterDataType writer = {0};
    writer.name = src->config.name;
    writer.enabled = src->config.enabled;
    writer.dataSetWriterId = src->config.dataSetWriterId;
    writer.keyFrameCount = src->config.keyFrameCount;
    writer.dataSetFieldContentMask = src->config.dataSetFieldContentMask;
    writer.messageSettings = src->config.messageSettings;
    writer.transportSettings = src->config.transportSettings;
    writer.dataSetWriterProperties = src->config.dataSetWriterProperties.map;
    writer.dataSetWriterPropertiesSize = src->config.dataSetWriterProperties.mapSize;
    if(src->connectedDataSet)
        writer.dataSetName = src->connectedDataSet->config.name;
    return UA_DataSetWriterDataType_copy(&writer, dst);
}

/* Add the native layout parameter to the owned file representation.
 * Keep the application's live property map untouched. */
static UA_StatusCode
setLayoutProperty(size_t *count, UA_KeyValuePair **properties,
                  UA_QualifiedName key, UA_UInt16 value) {
    UA_KeyValueMap map = {*count, *properties};
    UA_StatusCode res = UA_KeyValueMap_setScalar(&map, key, &value, &UA_TYPES[UA_TYPES_UINT16]);
    *properties = map.map;
    *count = map.mapSize;
    return res;
}

/* The standard file format has no field for the SecurityPolicy */
static void
warnSecuredGroup(UA_PubSubManager *psm, const char *type, UA_String name,
                 UA_MessageSecurityMode mode) {
    if(mode == UA_MESSAGESECURITYMODE_SIGN || mode == UA_MESSAGESECURITYMODE_SIGNANDENCRYPT)
        UA_LOG_WARNING(psm->logging, UA_LOGCATEGORY_PUBSUB,
                       "The SecurityPolicy of the %s \"%S\" is not saved. "
                       "The saved configuration cannot be loaded.", type, name);
}

static UA_StatusCode
generateWriterGroupDataType(UA_PubSubManager *psm, const UA_WriterGroup *src,
                             UA_WriterGroupDataType *dst) {
    warnSecuredGroup(psm, "WriterGroup", src->config.name, src->config.securityMode);
    UA_WriterGroupDataType group = {0};
    group.name = src->config.name;
    group.enabled = src->config.enabled;
    group.writerGroupId = src->config.writerGroupId;
    group.publishingInterval = src->config.publishingInterval;
    group.keepAliveTime = src->config.keepAliveTime;
    group.priority = src->config.priority;
    group.securityMode = src->config.securityMode;
    group.securityGroupId = src->config.securityGroupId;
    group.securityKeyServices = src->config.securityKeyServices;
    group.securityKeyServicesSize = src->config.securityKeyServicesSize;
    group.maxNetworkMessageSize = src->config.maxNetworkMessageSize;
    group.localeIds = src->config.localeIds;
    group.localeIdsSize = src->config.localeIdsSize;
    group.headerLayoutUri = src->config.headerLayoutUri;
    group.groupProperties = src->config.groupProperties.map;
    group.groupPropertiesSize = src->config.groupProperties.mapSize;
    group.transportSettings = src->config.transportSettings;
    group.messageSettings = src->config.messageSettings;

    /* Files carry the encoding in MessageSettings. Materialize the default
     * envelope when the application left those settings implicit. */
    UA_UadpWriterGroupMessageDataType uadp = {0};
    UA_JsonWriterGroupMessageDataType json = {0};
    if(group.messageSettings.encoding == UA_EXTENSIONOBJECT_ENCODED_NOBODY) {
        if(src->config.encodingMimeType == UA_PUBSUB_ENCODING_JSON) {
            json.networkMessageContentMask = UA_JSONNETWORKMESSAGECONTENTMASK_NETWORKMESSAGEHEADER |
                UA_JSONNETWORKMESSAGECONTENTMASK_DATASETMESSAGEHEADER |
                UA_JSONNETWORKMESSAGECONTENTMASK_PUBLISHERID;
            UA_ExtensionObject_setValueNoDelete(&group.messageSettings, &json,
                &UA_TYPES[UA_TYPES_JSONWRITERGROUPMESSAGEDATATYPE]);
        } else {
            UA_ExtensionObject_setValueNoDelete(&group.messageSettings, &uadp,
                &UA_TYPES[UA_TYPES_UADPWRITERGROUPMESSAGEDATATYPE]);
        }
    }
    UA_StatusCode res = UA_WriterGroupDataType_copy(&group, dst);
    UA_CHECK_STATUS(res, return res);

    /* Files without this property historically load with a limit of 255.
     * Native zero means one message and must survive the round trip. */
    if(src->config.maxEncapsulatedDataSetMessageCount != 255) {
        res = setLayoutProperty(&dst->groupPropertiesSize, &dst->groupProperties,
                                UA_PUBSUB_WRITER_LIMIT, src->config.maxEncapsulatedDataSetMessageCount);
        UA_CHECK_STATUS(res, return res);
    }

    /* Export the child writers in list order, with the group owning their
     * configuration array. */
    if(src->writersCount > 0) {
        dst->dataSetWriters = (UA_DataSetWriterDataType*)
            UA_Array_new(src->writersCount, &UA_TYPES[UA_TYPES_DATASETWRITERDATATYPE]);
        if(!dst->dataSetWriters)
            return UA_STATUSCODE_BADOUTOFMEMORY;
    }
    dst->dataSetWritersSize = src->writersCount;

    UA_DataSetWriter *dsw;
    size_t dsWriterIndex = 0;
    LIST_FOREACH(dsw, &src->writers, listEntry) {
        res = generateDataSetWriterDataType(dsw,
                                             &dst->dataSetWriters[dsWriterIndex]);
        UA_CHECK_STATUS(res, return res);
        dsWriterIndex++;
    }
    return UA_STATUSCODE_GOOD;
}

static UA_StatusCode
generateDataSetReaderDataType(const UA_DataSetReader *src,
                              UA_DataSetReaderDataType *dst) {
    UA_DataSetReaderDataType reader = {0};
    reader.name = src->config.name;
    reader.enabled = src->config.enabled;
    reader.writerGroupId = src->config.writerGroupId;
    reader.dataSetWriterId = src->config.dataSetWriterId;
    reader.dataSetMetaData = src->config.dataSetMetaData;
    reader.dataSetFieldContentMask = src->config.dataSetFieldContentMask;
    reader.messageReceiveTimeout = src->config.messageReceiveTimeout;
    reader.keyFrameCount = src->config.keyFrameCount;
    reader.headerLayoutUri = src->config.headerLayoutUri;
    reader.messageSettings = src->config.messageSettings;
    reader.transportSettings = src->config.transportSettings;
    reader.dataSetReaderProperties = src->config.dataSetReaderProperties.map;
    reader.dataSetReaderPropertiesSize = src->config.dataSetReaderProperties.mapSize;

    if(UA_DataSetReader_hasPublisherIdFilter(&src->config))
        UA_PublisherId_toVariant(&src->config.publisherId, &reader.publisherId);

    UA_TargetVariablesDataType targets = src->config.subscribedDataSet.target;
    UA_ExtensionObject_setValueNoDelete(&reader.subscribedDataSet, &targets,
                                       &UA_TYPES[UA_TYPES_TARGETVARIABLESDATATYPE]);
    return UA_DataSetReaderDataType_copy(&reader, dst);
}

static UA_StatusCode
generateReaderGroupDataType(UA_PubSubManager *psm, const UA_ReaderGroup *src,
                             UA_ReaderGroupDataType *dst) {
    warnSecuredGroup(psm, "ReaderGroup", src->config.name, src->config.securityMode);
    UA_ReaderGroupDataType group = {0};
    group.name = src->config.name;
    group.enabled = src->config.enabled;
    group.securityMode = src->config.securityMode;
    group.securityGroupId = src->config.securityGroupId;
    group.securityKeyServices = src->config.securityKeyServices;
    group.securityKeyServicesSize = src->config.securityKeyServicesSize;
    group.maxNetworkMessageSize = src->config.maxNetworkMessageSize;
    group.transportSettings = src->config.transportSettings;
    group.messageSettings = src->config.messageSettings;
    group.groupProperties = src->config.groupProperties.map;
    group.groupPropertiesSize = src->config.groupProperties.mapSize;
    UA_StatusCode res = UA_ReaderGroupDataType_copy(&group, dst);
    UA_CHECK_STATUS(res, return res);

    /* Export the child readers in list order, with the group owning their
     * configuration array. */
    if(src->readersCount > 0) {
        dst->dataSetReaders = (UA_DataSetReaderDataType*)
            UA_Array_new(src->readersCount, &UA_TYPES[UA_TYPES_DATASETREADERDATATYPE]);
        if(!dst->dataSetReaders)
            return UA_STATUSCODE_BADOUTOFMEMORY;
    }
    dst->dataSetReadersSize = src->readersCount;

    size_t i = 0;
    UA_DataSetReader *dsr;
    LIST_FOREACH(dsr, &src->readers, listEntry) {
        res = generateDataSetReaderDataType(dsr, &dst->dataSetReaders[i]);
        UA_CHECK_STATUS(res, return res);
        i++;
    }

    /* Use the same inference as the loader, before adding any file hint. */
    UA_PubSubEncodingType inferred;
    res = resolveReaderEncoding(dst, src->linkedConnection->json, NULL, &inferred);
    UA_CHECK_STATUS(res, return res);
    if(inferred != src->config.encodingMimeType)
        return setLayoutProperty(&dst->groupPropertiesSize, &dst->groupProperties,
                                 UA_PUBSUB_READER_ENCODING, (UA_UInt16)src->config.encodingMimeType);
    return UA_STATUSCODE_GOOD;
}

/* The file owns one deep copy of the complete connection, including any
 * partially filled child arrays. The caller clears it on every exit. */
static UA_StatusCode
generatePubSubConnectionDataType(UA_PubSubManager *psm, const UA_PubSubConnection *src,
                                 UA_PubSubConnectionDataType *dst) {
    const UA_PubSubConnectionConfig *config = &src->config;
    UA_PubSubConnectionDataType connection = {0};
    connection.name = config->name;
    connection.enabled = config->enabled;
    connection.transportProfileUri = config->transportProfileUri;
    connection.connectionProperties = config->connectionProperties.map;
    connection.connectionPropertiesSize = config->connectionProperties.mapSize;
    UA_PublisherId_toVariant(&config->publisherId, &connection.publisherId);
    if(UA_Variant_isEmpty(&connection.publisherId))
        return UA_STATUSCODE_BADINTERNALERROR;

    const UA_Variant *address = &config->address;
    if(!UA_Variant_hasScalarType(address, &UA_TYPES[UA_TYPES_NETWORKADDRESSURLDATATYPE]))
        return UA_STATUSCODE_BADINVALIDARGUMENT;
    UA_ExtensionObject_setValueNoDelete(&connection.address, address->data, address->type);
    const UA_Variant *transport = &config->connectionTransportSettings;
    if(!UA_Variant_isEmpty(transport)) {
        if(!UA_Variant_isScalar(transport))
            return UA_STATUSCODE_BADINVALIDARGUMENT;
        UA_ExtensionObject_setValueNoDelete(&connection.transportSettings,
                                           transport->data, transport->type);
    }
    UA_StatusCode res = UA_PubSubConnectionDataType_copy(&connection, dst);
    UA_CHECK_STATUS(res, return res);

    /* Loading prepends both kinds of group. Fill their arrays backwards
     * so a reload preserves traversal order. */
    if(src->writerGroupsSize > 0) {
        dst->writerGroups = (UA_WriterGroupDataType*)
            UA_Array_new(src->writerGroupsSize, &UA_TYPES[UA_TYPES_WRITERGROUPDATATYPE]);
        if(!dst->writerGroups)
            return UA_STATUSCODE_BADOUTOFMEMORY;
    }

    dst->writerGroupsSize = src->writerGroupsSize;
    UA_WriterGroup *wg;
    size_t wgIndex = dst->writerGroupsSize;
    LIST_FOREACH(wg, &src->writerGroups, listEntry) {
        res = generateWriterGroupDataType(psm, wg, &dst->writerGroups[--wgIndex]);
        UA_CHECK_STATUS(res, return res);
    }

    if(src->readerGroupsSize > 0) {
        dst->readerGroups = (UA_ReaderGroupDataType*)
            UA_Array_new(src->readerGroupsSize, &UA_TYPES[UA_TYPES_READERGROUPDATATYPE]);
        if(!dst->readerGroups)
            return UA_STATUSCODE_BADOUTOFMEMORY;
    }

    dst->readerGroupsSize = src->readerGroupsSize;
    UA_ReaderGroup *rg;
    size_t rgIndex = dst->readerGroupsSize;
    LIST_FOREACH(rg, &src->readerGroups, listEntry) {
        res = generateReaderGroupDataType(psm, rg, &dst->readerGroups[--rgIndex]);
        UA_CHECK_STATUS(res, return res);
    }

    return UA_STATUSCODE_GOOD;
}

static UA_StatusCode
savingFailed(UA_PubSubManager *psm, const char *type, UA_String name, UA_StatusCode res) {
    UA_LOG_WARNING(psm->logging, UA_LOGCATEGORY_PUBSUB,
                   "Saving the %s \"%S\" failed with %s", type, name, UA_StatusCode_name(res));
    return res;
}

static UA_StatusCode
generatePubSubConfigurationDataType(UA_PubSubManager *psm,
                                    UA_PubSubConfigurationDataType *configDT) {
    UA_LOCK_ASSERT(&psm->drv.server->serviceMutex);

    configDT->enabled = (psm->drv.state == UA_LIFECYCLESTATE_STARTED);

    /* Export the published datasets referenced by the writers. */
    if(psm->publishedDataSetsSize > 0) {
        configDT->publishedDataSets = (UA_PublishedDataSetDataType*)
            UA_Array_new(psm->publishedDataSetsSize,
                         &UA_TYPES[UA_TYPES_PUBLISHEDDATASETDATATYPE]);
        if(configDT->publishedDataSets == NULL)
            return UA_STATUSCODE_BADOUTOFMEMORY;
        configDT->publishedDataSetsSize = psm->publishedDataSetsSize;
    }

    UA_PublishedDataSet *pds;
    size_t pdsIndex = 0;
    UA_StatusCode res = UA_STATUSCODE_GOOD;
    TAILQ_FOREACH(pds, &psm->publishedDataSets, listEntry) {
        UA_PublishedDataSetDataType *dst = &configDT->publishedDataSets[pdsIndex];
        res = generatePublishedDataSetDataType(pds, dst);
        UA_CHECK_STATUS(res, return savingFailed(psm, "PublishedDataSet", pds->config.name, res));
        pdsIndex++;
    }

    /* Loading prepends connections just like groups. */
    if(psm->connectionsSize > 0) {
        configDT->connections = (UA_PubSubConnectionDataType*)
            UA_Array_new(psm->connectionsSize,
                         &UA_TYPES[UA_TYPES_PUBSUBCONNECTIONDATATYPE]);
        if(configDT->connections == NULL)
            return UA_STATUSCODE_BADOUTOFMEMORY;
        configDT->connectionsSize = psm->connectionsSize;
    }

    size_t connectionIndex = configDT->connectionsSize;
    UA_PubSubConnection *connection;
    TAILQ_FOREACH(connection, &psm->connections, listEntry) {
        UA_assert(connectionIndex > 0); /* The size matches the list */
        UA_PubSubConnectionDataType *cdt = &configDT->connections[--connectionIndex];
        res = generatePubSubConnectionDataType(psm, connection, cdt);
        UA_CHECK_STATUS(res, return savingFailed(psm, "PubSubConnection",
                                                 connection->config.name, res));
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

    UA_PubSubConfigurationDataType config = {0};
    UA_StatusCode res = generatePubSubConfigurationDataType(psm, &config);
    if(res == UA_STATUSCODE_GOOD)
        res = encodePubSubConfiguration(&config, buffer);
    if(res != UA_STATUSCODE_GOOD)
        UA_LOG_ERROR(psm->logging, UA_LOGCATEGORY_PUBSUB,
                     "Saving PubSub configuration failed with %s", UA_StatusCode_name(res));
    unlockServer(server);
    UA_PubSubConfigurationDataType_clear(&config);
    return res;
}

#endif /* UA_ENABLE_PUBSUB_FILE_CONFIG */
