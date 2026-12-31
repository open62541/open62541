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

#ifdef UA_ENABLE_PUBSUB_SKS
#include "ua_pubsub_keystorage.h"
#endif

#include <stdlib.h> /* qsort */

#if defined(UA_ENABLE_PUBSUB_FILE_CONFIG) || defined(UA_ENABLE_PUBSUB_INFORMATIONMODEL)

/* Shared by the configuration files and the methods of the information model.
 * Borrow standard configuration fields until native creation copies them.
 * Only converted PublisherIds need temporary storage. Create disabled so
 * the caller can install the entire hierarchy before opening channels. */

/* Only used on the freshly decoded file or the copy of an update. Move the
 * reserved entry past the borrowed view so the component never exposes it,
 * even in creation callbacks. The owner still clears the entire array. */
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

/* The DataTypes do not contain the SecurityPolicy. It is only clear if the
 * server has just one for PubSub. */
static UA_PubSubSecurityPolicy *
onlySecurityPolicy(const UA_PubSubManager *psm) {
    const UA_PubSubConfiguration *config = &psm->drv.server->config.pubSubConfig;
    return (config->securityPoliciesSize == 1) ? config->securityPolicies : NULL;
}

static UA_Boolean
isSecured(UA_MessageSecurityMode mode) {
    return mode == UA_MESSAGESECURITYMODE_SIGN || mode == UA_MESSAGESECURITYMODE_SIGNANDENCRYPT;
}

/* The read functions set the fields of the DataType. All other fields keep
 * their value. So they are also used to modify a component. */

static UA_StatusCode
readWriterGroup(UA_PubSubManager *psm, const UA_WriterGroupDataType *src,
                UA_PubSubConfigSource source, UA_WriterGroupConfig *config) {
    config->name = src->name;
    config->enabled = src->enabled;
    if(src->writerGroupId)
        config->writerGroupId = src->writerGroupId;
    config->publishingInterval = src->publishingInterval;
    config->keepAliveTime = src->keepAliveTime;
    config->priority = src->priority;
    config->securityMode = src->securityMode;
    if(isSecured(src->securityMode) && !config->securityPolicy)
        config->securityPolicy = onlySecurityPolicy(psm);
    config->securityGroupId = src->securityGroupId;
    config->securityKeyServicesSize = src->securityKeyServicesSize;
    config->securityKeyServices = src->securityKeyServices;
    config->maxNetworkMessageSize = src->maxNetworkMessageSize;
    config->localeIdsSize = src->localeIdsSize;
    config->localeIds = src->localeIds;
    config->headerLayoutUri = src->headerLayoutUri;
    config->transportSettings = src->transportSettings;
    config->messageSettings = src->messageSettings;
    config->groupProperties.mapSize = src->groupPropertiesSize;
    config->groupProperties.map = src->groupProperties;

    /* Files require explicit encoding settings. Methods also allow the
     * default UADP settings and require broker transport for JSON. An
     * element without settings keeps the encoding. */
    const UA_ExtensionObject *ms = &src->messageSettings;
    UA_Boolean json = UA_ExtensionObject_hasDecodedType(
        ms, &UA_TYPES[UA_TYPES_JSONWRITERGROUPMESSAGEDATATYPE]);
    if(source == UA_PUBSUB_CONFIG_METHOD) {
        if(json && !UA_ExtensionObject_hasDecodedType(&src->transportSettings,
                         &UA_TYPES[UA_TYPES_BROKERWRITERGROUPTRANSPORTDATATYPE]))
            return UA_STATUSCODE_BADCONFIGURATIONERROR;
    } else {
        const UA_UInt16 *limit = takeLayoutProperty(&config->groupProperties, UA_PUBSUB_WRITER_LIMIT);
        if(limit)
            config->maxEncapsulatedDataSetMessageCount = *limit;
        if(source == UA_PUBSUB_CONFIG_ELEMENT &&
           ms->encoding == UA_EXTENSIONOBJECT_ENCODED_NOBODY)
            return UA_STATUSCODE_GOOD;
        if(!json && !UA_ExtensionObject_hasDecodedType(
               ms, &UA_TYPES[UA_TYPES_UADPWRITERGROUPMESSAGEDATATYPE]))
            return UA_STATUSCODE_BADINVALIDARGUMENT;
    }
    config->encodingMimeType = json ? UA_PUBSUB_ENCODING_JSON : UA_PUBSUB_ENCODING_UADP;
    return UA_STATUSCODE_GOOD;
}

UA_StatusCode
UA_PubSubConfig_createWriterGroup(UA_PubSubManager *psm, UA_NodeId parent,
                                  const UA_WriterGroupDataType *src,
                                  UA_PubSubConfigSource source, UA_NodeId *id) {
    UA_WriterGroupConfig config = {0};
    if(source != UA_PUBSUB_CONFIG_METHOD)
        config.maxEncapsulatedDataSetMessageCount = 255;
    UA_StatusCode res = readWriterGroup(psm, src, source, &config);
    UA_CHECK_STATUS(res, return creationFailed(psm, "WriterGroup", src->name, res));
    UA_PubSubConnection *c = UA_PubSubConnection_find(psm, parent);
    UA_WriterGroup *wg;
    res = UA_WriterGroup_create(psm, c, &config, &wg);
    UA_CHECK_STATUS(res, return creationFailed(psm, "WriterGroup", src->name, res));
    UA_NodeId groupId = wg->head.identifier;
    if(id)
        *id = groupId;
    if(source == UA_PUBSUB_CONFIG_ELEMENT)
        return UA_STATUSCODE_GOOD;

    for(size_t i = 0; i < src->dataSetWritersSize; i++) {
        res = UA_PubSubConfig_createDataSetWriter(psm, groupId, &src->dataSetWriters[i],
                                                  source, NULL);
        UA_CHECK_STATUS(res, return res);
    }
    return UA_STATUSCODE_GOOD;
}

static void
readDataSetWriter(const UA_DataSetWriterDataType *src, UA_DataSetWriterConfig *config) {
    config->name = src->name;
    config->enabled = src->enabled;
    if(src->dataSetWriterId)
        config->dataSetWriterId = src->dataSetWriterId;
    config->keyFrameCount = src->keyFrameCount;
    config->dataSetFieldContentMask = src->dataSetFieldContentMask;
    config->messageSettings = src->messageSettings;
    config->transportSettings = src->transportSettings;
    config->dataSetName = src->dataSetName;
    config->dataSetWriterProperties.mapSize = src->dataSetWriterPropertiesSize;
    config->dataSetWriterProperties.map = src->dataSetWriterProperties;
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
    readDataSetWriter(src, &config);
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

/* The hint for the encoding is not evaluated */
static void
readReaderGroup(UA_PubSubManager *psm, const UA_ReaderGroupDataType *src,
                UA_PubSubConfigSource source, UA_ReaderGroupConfig *config,
                const UA_UInt16 **hint) {
    config->name = src->name;
    config->enabled = src->enabled;
    config->securityMode = src->securityMode;
    if(isSecured(src->securityMode) && !config->securityPolicy)
        config->securityPolicy = onlySecurityPolicy(psm);
    config->securityGroupId = src->securityGroupId;
    config->securityKeyServicesSize = src->securityKeyServicesSize;
    config->securityKeyServices = src->securityKeyServices;
    config->maxNetworkMessageSize = src->maxNetworkMessageSize;
    config->transportSettings = src->transportSettings;
    config->messageSettings = src->messageSettings;
    config->groupProperties.mapSize = src->groupPropertiesSize;
    config->groupProperties.map = src->groupProperties;
    *hint = NULL;
    if(source != UA_PUBSUB_CONFIG_METHOD)
        *hint = takeLayoutProperty(&config->groupProperties, UA_PUBSUB_READER_ENCODING);
}

UA_StatusCode
UA_PubSubConfig_createReaderGroup(UA_PubSubManager *psm, UA_NodeId parent,
                                  const UA_ReaderGroupDataType *src,
                                  UA_PubSubConfigSource source, UA_NodeId *id) {
    UA_ReaderGroupConfig config = {0};
    const UA_UInt16 *hint;
    readReaderGroup(psm, src, source, &config, &hint);

    UA_PubSubConnection *c = UA_PubSubConnection_find(psm, parent);
    if(!c)
        return creationFailed(psm, "ReaderGroup", src->name, UA_STATUSCODE_BADNOTFOUND);
    UA_ReaderGroup *rg;
    UA_StatusCode res = resolveReaderEncoding(src, c->json, hint, &config.encodingMimeType);
    if(res == UA_STATUSCODE_GOOD)
        res = UA_ReaderGroup_create(psm, c, &config, &rg);
    UA_CHECK_STATUS(res, return creationFailed(psm, "ReaderGroup", src->name, res));
    UA_NodeId groupId = rg->head.identifier;
    if(id)
        *id = groupId;
    if(source == UA_PUBSUB_CONFIG_ELEMENT)
        return UA_STATUSCODE_GOOD;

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
    if(UA_ExtensionObject_hasDecodedType(
           subscribed, &UA_TYPES[UA_TYPES_STANDALONESUBSCRIBEDDATASETREFDATATYPE])) {
        const UA_StandaloneSubscribedDataSetRefDataType *ref =
            (const UA_StandaloneSubscribedDataSetRefDataType*)subscribed->content.decoded.data;
        if(UA_String_isEmpty(&ref->dataSetName))
            return UA_STATUSCODE_BADINVALIDARGUMENT;
        config->linkedStandaloneSubscribedDataSetName = ref->dataSetName;
        return UA_STATUSCODE_GOOD;
    }
    if(source != UA_PUBSUB_CONFIG_METHOD) {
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
    if(!UA_ExtensionObject_hasDecodedType(subscribed, &UA_TYPES[UA_TYPES_TARGETVARIABLESDATATYPE]))
        return UA_STATUSCODE_BADTYPEMISMATCH;
    *methodTargets = (const UA_TargetVariablesDataType*)subscribed->content.decoded.data;
    return UA_STATUSCODE_GOOD;
}

/* Without the PublisherId and the targets */
static void
readDataSetReader(const UA_DataSetReaderDataType *src, UA_DataSetReaderConfig *config) {
    config->name = src->name;
    config->enabled = src->enabled;
    config->writerGroupId = src->writerGroupId;
    config->dataSetWriterId = src->dataSetWriterId;
    config->dataSetMetaData = src->dataSetMetaData;
    config->dataSetFieldContentMask = src->dataSetFieldContentMask;
    config->messageReceiveTimeout = src->messageReceiveTimeout;
    config->keyFrameCount = src->keyFrameCount;
    config->headerLayoutUri = src->headerLayoutUri;
    config->dataSetReaderProperties.mapSize = src->dataSetReaderPropertiesSize;
    config->dataSetReaderProperties.map = src->dataSetReaderProperties;
    config->messageSettings = src->messageSettings;
    config->transportSettings = src->transportSettings;
}

UA_StatusCode
UA_PubSubConfig_createDataSetReader(UA_PubSubManager *psm, UA_NodeId parent,
                                    const UA_DataSetReaderDataType *src,
                                    UA_PubSubConfigSource source, UA_NodeId *id) {
    UA_DataSetReaderConfig config = {0};
    readDataSetReader(src, &config);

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

/* Without the PublisherId */
static UA_StatusCode
readConnection(UA_PubSubManager *psm, const UA_PubSubConnectionDataType *src,
               UA_PubSubConfigSource source, UA_PubSubConnectionConfig *config) {
    config->name = src->name;
    config->enabled = src->enabled;
    config->transportProfileUri = src->transportProfileUri;
    config->connectionProperties.map = src->connectionProperties;
    config->connectionProperties.mapSize = src->connectionPropertiesSize;
    static UA_NetworkAddressUrlDataType empty = {0};
    const UA_DataType *type = &UA_TYPES[UA_TYPES_NETWORKADDRESSURLDATATYPE];
    if(UA_ExtensionObject_hasDecodedType(&src->address, type))
        UA_Variant_setScalar(&config->address, src->address.content.decoded.data, type);
    else if(source == UA_PUBSUB_CONFIG_METHOD)
        UA_Variant_setScalar(&config->address, &empty, type);
    else
        return src->address.encoding == UA_EXTENSIONOBJECT_DECODED ?
            UA_STATUSCODE_BADINVALIDARGUMENT : UA_STATUSCODE_BADINTERNALERROR;

    UA_Variant_init(&config->connectionTransportSettings);
    const UA_ExtensionObject *transport = &src->transportSettings;
    if(transport->encoding == UA_EXTENSIONOBJECT_DECODED ||
       transport->encoding == UA_EXTENSIONOBJECT_DECODED_NODELETE)
        UA_Variant_setScalar(&config->connectionTransportSettings,
                             transport->content.decoded.data, transport->content.decoded.type);
    else if(transport->encoding != UA_EXTENSIONOBJECT_ENCODED_NOBODY)
        UA_LOG_WARNING(psm->logging, UA_LOGCATEGORY_PUBSUB,
                       "Ignoring the unknown transport settings of the PubSubConnection \"%S\"",
                       src->name);
    return UA_STATUSCODE_GOOD;
}

UA_StatusCode
UA_PubSubConfig_createConnection(UA_PubSubManager *psm, const UA_PubSubConnectionDataType *src,
                                 UA_PubSubConfigSource source, UA_NodeId *id) {
    UA_PubSubConnectionConfig config = {0};
    UA_StatusCode res = readConnection(psm, src, source, &config);
    if(res == UA_STATUSCODE_GOOD)
        res = UA_PublisherId_fromVariant(&config.publisherId, &src->publisherId);
    UA_PubSubConnection *c;
    if(res == UA_STATUSCODE_GOOD)
        res = UA_PubSubConnection_create(psm, &config, &c);
    UA_PublisherId_clear(&config.publisherId);
    UA_CHECK_STATUS(res, return creationFailed(psm, "PubSubConnection", src->name, res));

    UA_NodeId connectionId = c->head.identifier;
    if(id)
        *id = connectionId;
    if(source == UA_PUBSUB_CONFIG_ELEMENT)
        return UA_STATUSCODE_GOOD;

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

/***********/
/* Loading */
/***********/

/* Move the configuration out of the file. The PubSubConfigurationDataType is the
 * content of files from older versions. */
static UA_StatusCode
extractPubSubConfig(UA_Server *server, UA_ExtensionObject *src, UA_Boolean online,
                    UA_PubSubConfiguration2DataType *dst) {
    if(!UA_ExtensionObject_hasDecodedType(src, &UA_TYPES[UA_TYPES_UABINARYFILEDATATYPE]))
        return UA_STATUSCODE_BADINVALIDARGUMENT;

    /* The list begins with namespace 1 of the local application. The namespaces
     * have to match for a change of the running configuration (Part 14,
     * 9.1.3.7.1). But a complete file can be loaded by several servers. */
    setupNs1Uri(server);
    UA_UABinaryFileDataType *file = (UA_UABinaryFileDataType*)src->content.decoded.data;
    for(size_t i = online ? 0 : 1; i < file->namespacesSize; i++) {
        if(i + 1 < server->namespacesSize &&
           UA_String_equal(&file->namespaces[i], &server->namespaces[i + 1]))
            continue;
        UA_LOG_ERROR(server->config.logging, UA_LOGCATEGORY_PUBSUB,
                     "The namespace %S of the PubSub configuration has a different "
                     "index in the server", file->namespaces[i]);
        return UA_STATUSCODE_BADTYPEMISMATCH;
    }

    if(file->body.arrayLength || file->body.arrayDimensionsSize)
        return UA_STATUSCODE_BADNOTIMPLEMENTED;
    if(UA_Variant_hasScalarType(&file->body, &UA_TYPES[UA_TYPES_PUBSUBCONFIGURATION2DATATYPE])) {
        *dst = *(UA_PubSubConfiguration2DataType*)file->body.data;
        memset(file->body.data, 0, sizeof(UA_PubSubConfiguration2DataType));
        return UA_STATUSCODE_GOOD;
    }
    if(online ||
       !UA_Variant_hasScalarType(&file->body, &UA_TYPES[UA_TYPES_PUBSUBCONFIGURATIONDATATYPE]))
        return UA_STATUSCODE_BADTYPEMISMATCH;
    UA_PubSubConfigurationDataType *old = (UA_PubSubConfigurationDataType*)file->body.data;
    dst->publishedDataSets = old->publishedDataSets;
    dst->publishedDataSetsSize = old->publishedDataSetsSize;
    dst->connections = old->connections;
    dst->connectionsSize = old->connectionsSize;
    dst->enabled = old->enabled;
    memset(old, 0, sizeof(UA_PubSubConfigurationDataType));
    return UA_STATUSCODE_GOOD;
}

static UA_StatusCode
decodePubSubConfig(UA_Server *server, const UA_ByteString *buffer, UA_Boolean online,
                   UA_PubSubConfiguration2DataType *config) {
    UA_PubSubConfiguration2DataType_init(config);
    UA_DecodeBinaryOptions options;
    memset(&options, 0, sizeof(UA_DecodeBinaryOptions));
    options.customTypes = server->config.customDataTypes;
    UA_ExtensionObject file;
    UA_StatusCode res = UA_decodeBinary(buffer, &file, &UA_TYPES[UA_TYPES_EXTENSIONOBJECT],
                                        &options);
    UA_CHECK_STATUS(res, return res);
    res = extractPubSubConfig(server, &file, online, config);
    UA_ExtensionObject_clear(&file);
    return res;
}

/* Borrow the fields of the DataSet */
static UA_StatusCode
readPublishedItems(const UA_PublishedDataSetDataType *src,
                   UA_PublishedDataItemsTemplateConfig *dst) {
    const UA_ExtensionObject *source = &src->dataSetSource;
    if(UA_ExtensionObject_hasDecodedType(source, &UA_TYPES[UA_TYPES_PUBLISHEDEVENTSDATATYPE]))
        return UA_STATUSCODE_BADNOTIMPLEMENTED;
    if(!UA_ExtensionObject_hasDecodedType(source, &UA_TYPES[UA_TYPES_PUBLISHEDDATAITEMSDATATYPE]))
        return UA_STATUSCODE_BADINTERNALERROR;
    const UA_PublishedDataItemsDataType *items =
        (const UA_PublishedDataItemsDataType*)source->content.decoded.data;
    if(items->publishedDataSize != src->dataSetMetaData.fieldsSize)
        return UA_STATUSCODE_BADINTERNALERROR;
    dst->metaData = src->dataSetMetaData;
    dst->variablesToAddSize = items->publishedDataSize;
    dst->variablesToAdd = items->publishedData;
    return UA_STATUSCODE_GOOD;
}

static UA_StatusCode
createPublishedDataSet(UA_PubSubManager *psm, const UA_PublishedDataSetDataType *src,
                       UA_PublishedDataSet **out) {
    UA_PublishedDataSetConfig config = {0};
    config.name = src->name;
    config.publishedDataSetType = UA_PUBSUB_DATASET_PUBLISHEDITEMS;
    UA_PublishedDataItemsTemplateConfig initial;
    UA_StatusCode res = readPublishedItems(src, &initial);
    if(res == UA_STATUSCODE_GOOD)
        res = UA_PublishedDataSet_create(psm, &config, &initial, out).addResult;
    UA_CHECK_STATUS(res, return creationFailed(psm, "PublishedDataSet", src->name, res));
    return UA_STATUSCODE_GOOD;
}

static UA_StatusCode
readSubscribedDataSet(const UA_StandaloneSubscribedDataSetDataType *src,
                      UA_SubscribedDataSetConfig *config) {
    if(!UA_ExtensionObject_hasDecodedType(&src->subscribedDataSet,
                                          &UA_TYPES[UA_TYPES_TARGETVARIABLESDATATYPE]))
        return UA_STATUSCODE_BADINVALIDARGUMENT;
    config->name = src->name;
    config->subscribedDataSetType = UA_PUBSUB_SDS_TARGET;
    config->subscribedDataSet.target =
        *(const UA_TargetVariablesDataType*)src->subscribedDataSet.content.decoded.data;
    config->dataSetMetaData = src->dataSetMetaData;
    return UA_STATUSCODE_GOOD;
}

static UA_StatusCode
createSubscribedDataSet(UA_PubSubManager *psm, const UA_StandaloneSubscribedDataSetDataType *src,
                        UA_SubscribedDataSet **out) {
    UA_SubscribedDataSetConfig config = {0};
    UA_StatusCode res = readSubscribedDataSet(src, &config);
    if(res == UA_STATUSCODE_GOOD)
        res = UA_SubscribedDataSet_create(psm, &config, out);
    UA_CHECK_STATUS(res, return creationFailed(psm, "SubscribedDataSet", src->name, res));
    return UA_STATUSCODE_GOOD;
}

/* The fields without a component. Prepare the result first, so that it can be
 * applied without a failure. */
typedef struct {
    UA_KeyValueMap properties;
    size_t keyServicesSize;
    UA_EndpointDescription *keyServices; /* NULL to keep the current ones */
} TopLevelFields;

static void
clearTopLevelFields(TopLevelFields *fields) {
    UA_KeyValueMap_clear(&fields->properties);
    UA_Array_delete(fields->keyServices, fields->keyServicesSize,
                    &UA_TYPES[UA_TYPES_ENDPOINTDESCRIPTION]);
    memset(fields, 0, sizeof(TopLevelFields));
}

/* An empty property value deletes the entry */
static UA_StatusCode
prepareTopLevelFields(UA_PubSubManager *psm, const UA_PubSubConfiguration2DataType *config,
                      TopLevelFields *fields) {
    memset(fields, 0, sizeof(TopLevelFields));
    UA_StatusCode res = UA_KeyValueMap_copy(&psm->configurationProperties, &fields->properties);
    for(size_t i = 0; i < config->configurationPropertiesSize && res == UA_STATUSCODE_GOOD; i++) {
        const UA_KeyValuePair *kv = &config->configurationProperties[i];
        if(UA_Variant_isEmpty(&kv->value))
            UA_KeyValueMap_remove(&fields->properties, kv->key);
        else
            res = UA_KeyValueMap_set(&fields->properties, kv->key, &kv->value);
    }
    if(res == UA_STATUSCODE_GOOD && config->defaultSecurityKeyServicesSize > 0) {
        res = UA_Array_copy(config->defaultSecurityKeyServices,
                            config->defaultSecurityKeyServicesSize,
                            (void**)&fields->keyServices, &UA_TYPES[UA_TYPES_ENDPOINTDESCRIPTION]);
        if(res == UA_STATUSCODE_GOOD)
            fields->keyServicesSize = config->defaultSecurityKeyServicesSize;
    }
    if(res != UA_STATUSCODE_GOOD)
        clearTopLevelFields(fields);
    return res;
}

/* Swap, so that the previous fields are cleared with the structure */
static void
applyTopLevelFields(UA_PubSubManager *psm, TopLevelFields *fields) {
    UA_KeyValueMap properties = psm->configurationProperties;
    psm->configurationProperties = fields->properties;
    fields->properties = properties;
    if(!fields->keyServices)
        return;
    UA_EndpointDescription *services = psm->defaultSecurityKeyServices;
    size_t servicesSize = psm->defaultSecurityKeyServicesSize;
    psm->defaultSecurityKeyServices = fields->keyServices;
    psm->defaultSecurityKeyServicesSize = fields->keyServicesSize;
    fields->keyServices = services;
    fields->keyServicesSize = servicesSize;
}

static UA_StatusCode
getConfiguration(UA_PubSubManager *psm, UA_PubSubConfiguration2DataType *config);

UA_StatusCode
UA_PubSubConfig_createComponents(UA_PubSubManager *psm,
                                 const UA_PubSubConfiguration2DataType *config) {
    if(config->securityGroupsSize > 0 || config->pubSubKeyPushTargetsSize > 0)
        UA_LOG_WARNING(psm->logging, UA_LOGCATEGORY_PUBSUB, "The SecurityGroups and "
                       "PubSubKeyPushTargets of the PubSub configuration are ignored");

    UA_StatusCode res;
    for(size_t i = 0; i < config->publishedDataSetsSize; i++) {
        res = createPublishedDataSet(psm, &config->publishedDataSets[i], NULL);
        UA_CHECK_STATUS(res, return res);
    }
    for(size_t i = 0; i < config->subscribedDataSetsSize; i++) {
        res = createSubscribedDataSet(psm, &config->subscribedDataSets[i], NULL);
        UA_CHECK_STATUS(res, return res);
    }

    /* Install the whole hierarchy disabled. Keep the requested flags on the
     * components because the runtime lists can differ from the file order. */
    for(size_t i = 0; i < config->connectionsSize; i++) {
        res = UA_PubSubConfig_createConnection(psm, &config->connections[i],
                                               UA_PUBSUB_CONFIG_FILE, NULL);
        UA_CHECK_STATUS(res, return res);
    }
    TopLevelFields fields;
    res = prepareTopLevelFields(psm, config, &fields);
    UA_CHECK_STATUS(res, return res);
    applyTopLevelFields(psm, &fields);
    clearTopLevelFields(&fields);

    /* The version belongs to the loaded content. Remember the content to notice
     * the changes that follow. */
    psm->configurationVersion = config->configurationVersion;
    psm->configurationHash = 0;
    UA_PubSubConfiguration2DataType loaded;
    UA_PubSubConfiguration2DataType_init(&loaded);
    res = getConfiguration(psm, &loaded);
    UA_PubSubConfiguration2DataType_clear(&loaded);
    return res;
}

UA_StatusCode
loadPubSubConfigFromByteString(UA_Server *server, const UA_ByteString buffer) {
    UA_LOCK_ASSERT(&server->serviceMutex);
    UA_PubSubManager *psm = getPSM(server);
    if(!psm)
        return UA_STATUSCODE_BADINTERNALERROR;

    UA_PubSubConfiguration2DataType config;
    UA_StatusCode res = decodePubSubConfig(server, &buffer, false, &config);
    if(res == UA_STATUSCODE_GOOD)
        res = UA_PubSubManager_replaceConfiguration(psm, &config);
    if(res != UA_STATUSCODE_GOOD)
        UA_LOG_ERROR(psm->logging, UA_LOGCATEGORY_PUBSUB,
                     "Loading PubSub configuration failed with %s", UA_StatusCode_name(res));
    UA_PubSubConfiguration2DataType_clear(&config);
    return res;
}

/**********/
/* Saving */
/**********/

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

static UA_StatusCode
generateWriterGroupDataType(const UA_WriterGroup *src, UA_WriterGroupDataType *dst) {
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

    /* A linked reader can still have its own metadata and targets. The DataType
     * has no place for both. Then omit the link to keep the mapping. */
    UA_TargetVariablesDataType targets = src->config.subscribedDataSet.target;
    UA_ExtensionObject_setValueNoDelete(&reader.subscribedDataSet, &targets,
                                       &UA_TYPES[UA_TYPES_TARGETVARIABLESDATATYPE]);
    const UA_SubscribedDataSet *sds = src->connectedDataSet;
    UA_StandaloneSubscribedDataSetRefDataType link;
    if(sds && UA_DataSetMetaDataType_equal(&reader.dataSetMetaData, &sds->config.dataSetMetaData) &&
       UA_TargetVariablesDataType_equal(&targets, &sds->config.subscribedDataSet.target)) {
        link.dataSetName = sds->config.name;
        UA_ExtensionObject_setValueNoDelete(&reader.subscribedDataSet, &link,
            &UA_TYPES[UA_TYPES_STANDALONESUBSCRIBEDDATASETREFDATATYPE]);
    }
    return UA_DataSetReaderDataType_copy(&reader, dst);
}

static UA_StatusCode
generateReaderGroupDataType(const UA_ReaderGroup *src, UA_ReaderGroupDataType *dst) {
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
generatePubSubConnectionDataType(const UA_PubSubConnection *src,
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
        res = generateWriterGroupDataType(wg, &dst->writerGroups[--wgIndex]);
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
        res = generateReaderGroupDataType(rg, &dst->readerGroups[--rgIndex]);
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
generateSubscribedDataSetDataType(const UA_SubscribedDataSet *src,
                                  UA_StandaloneSubscribedDataSetDataType *dst) {
    UA_TargetVariablesDataType targets = src->config.subscribedDataSet.target;
    UA_StandaloneSubscribedDataSetDataType dataSet = {0};
    dataSet.name = src->config.name;
    dataSet.dataSetMetaData = src->config.dataSetMetaData;
    UA_ExtensionObject_setValueNoDelete(&dataSet.subscribedDataSet, &targets,
                                       &UA_TYPES[UA_TYPES_TARGETVARIABLESDATATYPE]);
    return UA_StandaloneSubscribedDataSetDataType_copy(&dataSet, dst);
}

/* Without the ConfigurationVersion. The caller clears the output. */
static UA_StatusCode
generatePubSubConfigurationDataType(UA_PubSubManager *psm,
                                    UA_PubSubConfiguration2DataType *configDT) {
    UA_LOCK_ASSERT(&psm->drv.server->serviceMutex);

    configDT->enabled = psm->enabled;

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
        res = generatePubSubConnectionDataType(connection, cdt);
        UA_CHECK_STATUS(res, return savingFailed(psm, "PubSubConnection",
                                                 connection->config.name, res));
    }

    if(psm->subscribedDataSetsSize > 0) {
        configDT->subscribedDataSets = (UA_StandaloneSubscribedDataSetDataType*)
            UA_Array_new(psm->subscribedDataSetsSize,
                         &UA_TYPES[UA_TYPES_STANDALONESUBSCRIBEDDATASETDATATYPE]);
        if(!configDT->subscribedDataSets)
            return UA_STATUSCODE_BADOUTOFMEMORY;
        configDT->subscribedDataSetsSize = psm->subscribedDataSetsSize;
    }
    UA_SubscribedDataSet *sds;
    size_t sdsIndex = 0;
    TAILQ_FOREACH(sds, &psm->subscribedDataSets, listEntry) {
        res = generateSubscribedDataSetDataType(sds, &configDT->subscribedDataSets[sdsIndex++]);
        UA_CHECK_STATUS(res, return savingFailed(psm, "SubscribedDataSet", sds->config.name, res));
    }

    res = UA_Array_copy(psm->defaultSecurityKeyServices, psm->defaultSecurityKeyServicesSize,
                        (void**)&configDT->defaultSecurityKeyServices,
                        &UA_TYPES[UA_TYPES_ENDPOINTDESCRIPTION]);
    UA_CHECK_STATUS(res, return res);
    configDT->defaultSecurityKeyServicesSize = psm->defaultSecurityKeyServicesSize;
    res = UA_Array_copy(psm->configurationProperties.map, psm->configurationProperties.mapSize,
                        (void**)&configDT->configurationProperties,
                        &UA_TYPES[UA_TYPES_KEYVALUEPAIR]);
    UA_CHECK_STATUS(res, return res);
    configDT->configurationPropertiesSize = psm->configurationProperties.mapSize;
    return UA_STATUSCODE_GOOD;
}

/* A loaded version can be the last one. Then start over, so that it changes. */
static void
advancePubSubVersion(UA_PubSubManager *psm) {
    if(UA_PubSubManager_advanceVersionTime(psm, &psm->configurationVersion) == UA_STATUSCODE_GOOD)
        return;
    psm->configurationVersion = 0;
    UA_PubSubManager_advanceVersionTime(psm, &psm->configurationVersion);
}

/* The caller clears the output. The ConfigurationVersion has to change with the
 * configuration (Part 14, 9.1.3.7.1). This includes changes with the C API and
 * the other Methods. So compare with the content that was returned before. Only
 * starting or stopping PubSub does not count as a change. */
static UA_StatusCode
getConfiguration(UA_PubSubManager *psm, UA_PubSubConfiguration2DataType *config) {
    UA_StatusCode res = generatePubSubConfigurationDataType(psm, config);
    UA_CHECK_STATUS(res, return res);
    UA_ByteString content = UA_BYTESTRING_NULL;
    UA_Boolean enabled = config->enabled;
    config->enabled = false;
    res = UA_encodeBinary(config, &UA_TYPES[UA_TYPES_PUBSUBCONFIGURATION2DATATYPE],
                          &content, NULL);
    config->enabled = enabled;
    UA_CHECK_STATUS(res, return res);
    UA_UInt32 hash = UA_ByteString_hash(0, content.data, content.length);
    UA_ByteString_clear(&content);
    if(hash == 0)
        hash = 1; /* Zero if the content was not returned yet */
    if(psm->configurationVersion == 0 ||
       (psm->configurationHash != 0 && psm->configurationHash != hash))
        advancePubSubVersion(psm);
    psm->configurationHash = hash;
    config->configurationVersion = psm->configurationVersion;
    return UA_STATUSCODE_GOOD;
}

/* Loading selects the only SecurityPolicy of the server */
static void
warnSecuredGroup(UA_PubSubManager *psm, const char *type, UA_String name,
                 UA_MessageSecurityMode mode, const UA_PubSubSecurityPolicy *policy) {
    if(isSecured(mode) && (!policy || policy != onlySecurityPolicy(psm)))
        UA_LOG_WARNING(psm->logging, UA_LOGCATEGORY_PUBSUB,
                       "The SecurityPolicy of the %s \"%S\" is not saved. "
                       "The saved configuration cannot be loaded.", type, name);
}

static void
warnSecuredGroups(UA_PubSubManager *psm) {
    UA_PubSubConnection *c;
    TAILQ_FOREACH(c, &psm->connections, listEntry) {
        UA_WriterGroup *wg;
        LIST_FOREACH(wg, &c->writerGroups, listEntry)
            warnSecuredGroup(psm, "WriterGroup", wg->config.name,
                             wg->config.securityMode, wg->config.securityPolicy);
        UA_ReaderGroup *rg;
        LIST_FOREACH(rg, &c->readerGroups, listEntry)
            warnSecuredGroup(psm, "ReaderGroup", rg->config.name,
                             rg->config.securityMode, rg->config.securityPolicy);
    }
}

/* The UABinaryFileDataType in an ExtensionObject (Part 5, 12.36). The list of
 * namespaces begins with index 1 (Part 5, 12.31). */
static UA_StatusCode
encodePubSubConfiguration(UA_Server *server, UA_PubSubConfiguration2DataType *config,
                          UA_ByteString *buffer) {
    setupNs1Uri(server);
    UA_UABinaryFileDataType file = {0};
    file.namespaces = &server->namespaces[1];
    file.namespacesSize = server->namespacesSize - 1;
    UA_Variant_setScalar(&file.body, config, &UA_TYPES[UA_TYPES_PUBSUBCONFIGURATION2DATATYPE]);
    UA_ExtensionObject container;
    UA_ExtensionObject_setValueNoDelete(&container, &file,
                                        &UA_TYPES[UA_TYPES_UABINARYFILEDATATYPE]);
    return UA_encodeBinary(&container, &UA_TYPES[UA_TYPES_EXTENSIONOBJECT], buffer, NULL);
}

/***********************************************/
/* Update of Elements (Part 14, 9.1.3.7.6)     */
/***********************************************/

typedef struct {
    UA_PUBSUBCOMPONENT_COMMON
} ConfigHeader; /* Not for DataSets */

typedef union {
    ConfigHeader header;
    UA_PubSubConnectionConfig connection;
    UA_WriterGroupConfig writerGroup;
    UA_DataSetWriterConfig writer;
    UA_ReaderGroupConfig readerGroup;
    UA_DataSetReaderConfig reader;
    UA_SubscribedDataSetConfig subscribed;
} ComponentConfig;

/* The state of a component before it was modified */
typedef struct {
    ComponentConfig config;        /* Not for PublishedDataSets */
    UA_Boolean json;               /* Derived from the profile of a connection */
    UA_PublishedDataSet published; /* Only the content */
    UA_SubscribedDataSet *linked;  /* For a DataSetReader */
    UA_DataSetReader *reader;      /* For a SubscribedDataSet, can have its own targets */
    UA_DataSetReaderConfig readerConfig;
#ifdef UA_ENABLE_PUBSUB_SKS
    UA_PubSubKeyStorage *keyStorage; /* For a group, with a reference */
#endif
} ComponentBackup;

/* In the order of UA_PubSubComponentType */
static const struct {
    const char *name;
    size_t offset; /* Every configuration begins with the name */
} configLayout[] = {
    {"Connection", offsetof(UA_PubSubConnection, config)},
    {"WriterGroup", offsetof(UA_WriterGroup, config)},
    {"DataSetWriter", offsetof(UA_DataSetWriter, config)},
    {"ReaderGroup", offsetof(UA_ReaderGroup, config)},
    {"DataSetReader", offsetof(UA_DataSetReader, config)},
    {"PublishedDataSet", offsetof(UA_PublishedDataSet, config)},
    {"SubscribedDataSet", offsetof(UA_SubscribedDataSet, config)}
};

static const UA_String *
configuredName(const UA_PubSubComponentHead *head) {
    return (const UA_String*)((uintptr_t)head + configLayout[head->componentType].offset);
}

static UA_Boolean
isDataSetType(UA_PubSubComponentType type) {
    return type == UA_PUBSUBCOMPONENT_PUBLISHEDDATASET ||
        type == UA_PUBSUBCOMPONENT_SUBSCRIBEDDDATASET;
}

/* Every element of the DataType begins with the name. For all but the DataSets,
 * the enabled flag comes next. */
typedef struct {
    UA_String name;
    UA_Boolean enabled;
} ElementHeader;

/* Iterate over the components of one type below the parent */
static UA_PubSubComponentHead *
firstComponent(UA_PubSubManager *psm, UA_PubSubComponentType type,
               UA_PubSubComponentHead *parent) {
    /* The head is the first member. So the casts are also valid for NULL. */
    switch(type) {
    case UA_PUBSUBCOMPONENT_CONNECTION:
        return (UA_PubSubComponentHead*)TAILQ_FIRST(&psm->connections);
    case UA_PUBSUBCOMPONENT_WRITERGROUP:
        return (UA_PubSubComponentHead*)LIST_FIRST(&((UA_PubSubConnection*)parent)->writerGroups);
    case UA_PUBSUBCOMPONENT_READERGROUP:
        return (UA_PubSubComponentHead*)LIST_FIRST(&((UA_PubSubConnection*)parent)->readerGroups);
    case UA_PUBSUBCOMPONENT_DATASETWRITER:
        return (UA_PubSubComponentHead*)LIST_FIRST(&((UA_WriterGroup*)parent)->writers);
    case UA_PUBSUBCOMPONENT_DATASETREADER:
        return (UA_PubSubComponentHead*)LIST_FIRST(&((UA_ReaderGroup*)parent)->readers);
    case UA_PUBSUBCOMPONENT_PUBLISHEDDATASET:
        return (UA_PubSubComponentHead*)TAILQ_FIRST(&psm->publishedDataSets);
    default:
        return (UA_PubSubComponentHead*)TAILQ_FIRST(&psm->subscribedDataSets);
    }
}

static UA_PubSubComponentHead *
nextComponent(UA_PubSubComponentHead *head) {
    switch(head->componentType) {
    case UA_PUBSUBCOMPONENT_CONNECTION:
        return (UA_PubSubComponentHead*)TAILQ_NEXT((UA_PubSubConnection*)head, listEntry);
    case UA_PUBSUBCOMPONENT_WRITERGROUP:
        return (UA_PubSubComponentHead*)LIST_NEXT((UA_WriterGroup*)head, listEntry);
    case UA_PUBSUBCOMPONENT_READERGROUP:
        return (UA_PubSubComponentHead*)LIST_NEXT((UA_ReaderGroup*)head, listEntry);
    case UA_PUBSUBCOMPONENT_DATASETWRITER:
        return (UA_PubSubComponentHead*)LIST_NEXT((UA_DataSetWriter*)head, listEntry);
    case UA_PUBSUBCOMPONENT_DATASETREADER:
        return (UA_PubSubComponentHead*)LIST_NEXT((UA_DataSetReader*)head, listEntry);
    case UA_PUBSUBCOMPONENT_PUBLISHEDDATASET:
        return (UA_PubSubComponentHead*)TAILQ_NEXT((UA_PublishedDataSet*)head, listEntry);
    default:
        return (UA_PubSubComponentHead*)TAILQ_NEXT((UA_SubscribedDataSet*)head, listEntry);
    }
}

/* Ignores components that are about to be removed. An empty name identifies
 * nothing. */
static UA_PubSubComponentHead *
findComponentByName(UA_PubSubManager *psm, UA_PubSubComponentType type,
                    UA_PubSubComponentHead *parent, const UA_String *name) {
    if(UA_String_isEmpty(name))
        return NULL;
    UA_PubSubComponentHead *head = firstComponent(psm, type, parent);
    for(; head; head = nextComponent(head)) {
        if(!head->deleteFlag && UA_String_equal(configuredName(head), name))
            return head;
    }
    return NULL;
}

/* The C API does not require unique names. Do not guess which one is meant. */
static UA_PubSubComponentHead *
findUniqueComponent(UA_PubSubManager *psm, UA_PubSubComponentType type,
                    UA_PubSubComponentHead *parent, const UA_String *name) {
    UA_PubSubComponentHead *head = findComponentByName(psm, type, parent, name);
    UA_PubSubComponentHead *other = head ? nextComponent(head) : NULL;
    for(; other; other = nextComponent(other)) {
        if(other->deleteFlag || !UA_String_equal(configuredName(other), name))
            continue;
        UA_LOG_WARNING(psm->logging, UA_LOGCATEGORY_PUBSUB, "PubSub configuration: "
                       "There is more than one %s \"%S\"", configLayout[type].name, *name);
        return NULL;
    }
    return head;
}

/* All changes use the same functions as the C API and the Methods. If the update
 * has to be complete, it can still be undone after the last change:
 *
 * - An added component is removed again. It was never enabled.
 * - The previous configuration of a modified component is put back. It is not
 *   validated again, as the environment can have changed since.
 * - A removal is only prepared. The components keep their identity.
 *
 * Suspended components are enabled at the end, together with the added ones. So
 * the update of several elements of a group interrupts it once. All other
 * components continue to run. */

#define CONFIGREF_ADD UA_PUBSUBCONFIGURATIONREFMASK_ELEMENTADD
#define CONFIGREF_MATCH UA_PUBSUBCONFIGURATIONREFMASK_ELEMENTMATCH
#define CONFIGREF_MODIFY UA_PUBSUBCONFIGURATIONREFMASK_ELEMENTMODIFY
#define CONFIGREF_REMOVE UA_PUBSUBCONFIGURATIONREFMASK_ELEMENTREMOVE
#define CONFIGREF_OPERATIONS \
    (CONFIGREF_ADD | CONFIGREF_MATCH | CONFIGREF_MODIFY | CONFIGREF_REMOVE)

typedef struct {
    UA_UInt32 operation;
    UA_PubSubComponentType type;
    void *element; /* NULL if the reference is invalid */
    const UA_String *connectionName; /* NULL for the top-level elements */
    const UA_String *groupName;      /* Only for writers and readers */

    UA_PubSubComponentHead *head; /* Set after success */
    UA_Boolean added;
    UA_Boolean assigned; /* The element had no name or identifier */
    UA_Boolean wasEnabled;
    ComponentBackup *backup; /* Of a modified component */
} ConfigOperation;

/* The elements begin with the name. So the pointer to the name of a parent also
 * identifies its element. */
typedef struct {
    size_t size;
    ConfigOperation *ops;
    size_t sourcesSize;
    ConfigOperation **sources; /* Add or match an element, sorted by element */
} ConfigUpdate;

static int
compareSources(const void *a, const void *b) {
    uintptr_t x = (uintptr_t)(*(ConfigOperation * const *)a)->element;
    uintptr_t y = (uintptr_t)(*(ConfigOperation * const *)b)->element;
    return (x > y) - (x < y);
}

/* The index of the first operation that adds or matches the element */
static size_t
findSource(const ConfigUpdate *u, const void *element) {
    size_t low = 0, high = u->sourcesSize;
    while(low < high) {
        size_t mid = low + (high - low) / 2;
        if((uintptr_t)u->sources[mid]->element < (uintptr_t)element)
            low = mid + 1;
        else
            high = mid;
    }
    return low;
}

static UA_Boolean
isSource(const ConfigUpdate *u, size_t index, const void *element) {
    return index < u->sourcesSize && u->sources[index]->element == element;
}

/* Removals first, from the leaves to the top. The other operations need the
 * parents and the DataSets first. */
#define CONFIG_STAGES 8

static size_t
operationStage(const ConfigOperation *op) {
    size_t level; /* Distance from the leaves */
    switch(op->type) {
    case UA_PUBSUBCOMPONENT_DATASETWRITER:
    case UA_PUBSUBCOMPONENT_DATASETREADER: level = 0; break;
    case UA_PUBSUBCOMPONENT_WRITERGROUP:
    case UA_PUBSUBCOMPONENT_READERGROUP: level = 1; break;
    case UA_PUBSUBCOMPONENT_CONNECTION: level = 2; break;
    default: level = 3; break;
    }
    return (op->operation == CONFIGREF_REMOVE) ? level : CONFIG_STAGES - 1 - level;
}

/* A matched element has no name and no identifier (Part 14, Table 239) */
static UA_Boolean
canMatch(const ConfigOperation *op) {
    if(!UA_String_isEmpty((const UA_String*)op->element))
        return false;
    switch(op->type) {
    case UA_PUBSUBCOMPONENT_CONNECTION:
        return UA_Variant_isEmpty(&((UA_PubSubConnectionDataType*)op->element)->publisherId);
    case UA_PUBSUBCOMPONENT_WRITERGROUP:
        return ((UA_WriterGroupDataType*)op->element)->writerGroupId == 0;
    default:
        return op->type == UA_PUBSUBCOMPONENT_READERGROUP;
    }
}

#define REFERENCE_PUBLISHED UA_PUBSUBCONFIGURATIONREFMASK_REFERENCEPUBDATASET
#define REFERENCE_SUBSCRIBED UA_PUBSUBCONFIGURATIONREFMASK_REFERENCESUBDATASET
#define REFERENCE_CONNECTION UA_PUBSUBCONFIGURATIONREFMASK_REFERENCECONNECTION
#define REFERENCE_WRITERGROUP UA_PUBSUBCONFIGURATIONREFMASK_REFERENCEWRITERGROUP
#define REFERENCE_READERGROUP UA_PUBSUBCONFIGURATIONREFMASK_REFERENCEREADERGROUP
#define REFERENCE_WRITER UA_PUBSUBCONFIGURATIONREFMASK_REFERENCEWRITER
#define REFERENCE_READER UA_PUBSUBCONFIGURATIONREFMASK_REFERENCEREADER

/* Returns NULL if there is no such element or not exactly one type */
static void *
selectElement(UA_PubSubConfiguration2DataType *config, UA_UInt32 type,
              const UA_PubSubConfigurationRefDataType *ref, ConfigOperation *op) {
    if(type == REFERENCE_PUBLISHED) {
        op->type = UA_PUBSUBCOMPONENT_PUBLISHEDDATASET;
        return (ref->elementIndex < config->publishedDataSetsSize) ?
            &config->publishedDataSets[ref->elementIndex] : NULL;
    }
    if(type == REFERENCE_SUBSCRIBED) {
        op->type = UA_PUBSUBCOMPONENT_SUBSCRIBEDDDATASET;
        return (ref->elementIndex < config->subscribedDataSetsSize) ?
            &config->subscribedDataSets[ref->elementIndex] : NULL;
    }

    if(ref->connectionIndex >= config->connectionsSize)
        return NULL;
    UA_PubSubConnectionDataType *c = &config->connections[ref->connectionIndex];
    op->type = UA_PUBSUBCOMPONENT_CONNECTION;
    if(type == REFERENCE_CONNECTION)
        return c;
    op->connectionName = &c->name;

    if(type == REFERENCE_WRITERGROUP || type == REFERENCE_WRITER) {
        if(ref->groupIndex >= c->writerGroupsSize)
            return NULL;
        UA_WriterGroupDataType *wg = &c->writerGroups[ref->groupIndex];
        op->type = UA_PUBSUBCOMPONENT_WRITERGROUP;
        if(type == REFERENCE_WRITERGROUP)
            return wg;
        op->type = UA_PUBSUBCOMPONENT_DATASETWRITER;
        op->groupName = &wg->name;
        return (ref->elementIndex < wg->dataSetWritersSize) ?
            &wg->dataSetWriters[ref->elementIndex] : NULL;
    }
    if(type != REFERENCE_READERGROUP && type != REFERENCE_READER)
        return NULL;
    if(ref->groupIndex >= c->readerGroupsSize)
        return NULL;
    UA_ReaderGroupDataType *rg = &c->readerGroups[ref->groupIndex];
    op->type = UA_PUBSUBCOMPONENT_READERGROUP;
    if(type == REFERENCE_READERGROUP)
        return rg;
    op->type = UA_PUBSUBCOMPONENT_DATASETREADER;
    op->groupName = &rg->name;
    return (ref->elementIndex < rg->dataSetReadersSize) ?
        &rg->dataSetReaders[ref->elementIndex] : NULL;
}

/* An index that is not used has to be zero (Part 14, Table 241) */
static UA_Boolean
hasUnusedIndex(const ConfigOperation *op, const UA_PubSubConfigurationRefDataType *ref) {
    if(isDataSetType(op->type))
        return ref->connectionIndex != 0 || ref->groupIndex != 0;
    return (!op->connectionName && ref->groupIndex != 0) ||
        (!op->groupName && ref->elementIndex != 0);
}

static UA_StatusCode
resolveReference(UA_PubSubConfiguration2DataType *config,
                 const UA_PubSubConfigurationRefDataType *ref, ConfigOperation *op) {
    UA_UInt32 mask = (UA_UInt32)ref->configurationMask;
    UA_UInt32 type = mask & ~(UA_UInt32)CONFIGREF_OPERATIONS;
    op->operation = mask & CONFIGREF_OPERATIONS;
    if(type == UA_PUBSUBCONFIGURATIONREFMASK_REFERENCESECURITYGROUP ||
       type == UA_PUBSUBCONFIGURATIONREFMASK_REFERENCEPUSHTARGET)
        return UA_STATUSCODE_BADNOTSUPPORTED;
    op->element = selectElement(config, type, ref, op);
    if(!op->element || hasUnusedIndex(op, ref))
        return UA_STATUSCODE_BADINVALIDARGUMENT;
    if(op->operation != CONFIGREF_ADD && op->operation != CONFIGREF_MATCH &&
       op->operation != (CONFIGREF_ADD | CONFIGREF_MATCH) &&
       op->operation != CONFIGREF_MODIFY && op->operation != CONFIGREF_REMOVE)
        return UA_STATUSCODE_BADINVALIDARGUMENT;
    if((op->operation & CONFIGREF_MATCH) && !canMatch(op))
        return UA_STATUSCODE_BADINVALIDARGUMENT;
    return UA_STATUSCODE_GOOD;
}

/* A parent that is added or matched by the same update has to succeed. The name
 * is only relevant without such an operation. Removals come before them. */
static UA_PubSubComponentHead *
findParent(UA_PubSubManager *psm, const ConfigUpdate *u, const ConfigOperation *op,
           UA_PubSubComponentType type, UA_PubSubComponentHead *grandparent,
           const UA_String *name) {
    size_t i = findSource(u, name);
    if(op->operation == CONFIGREF_REMOVE || !isSource(u, i, name))
        return findUniqueComponent(psm, type, grandparent, name);
    for(; isSource(u, i, name); i++) {
        UA_PubSubComponentHead *head = u->sources[i]->head;
        if(head && !head->deleteFlag)
            return head;
    }
    return NULL;
}

/* The settings of the readers decide about the encoding of a new ReaderGroup,
 * as the DataType has no field for it. Ignore the readers that are not added
 * together with the group. */
static void
ignoreUnselectedReaders(const ConfigUpdate *u, const ConfigOperation *op) {
    if(op->type != UA_PUBSUBCOMPONENT_READERGROUP || !(op->operation & CONFIGREF_ADD))
        return;
    UA_ReaderGroupDataType *rg = (UA_ReaderGroupDataType*)op->element;
    for(size_t i = 0; rg && i < rg->dataSetReadersSize; i++) {
        UA_DataSetReaderDataType *reader = &rg->dataSetReaders[i];
        if(!isSource(u, findSource(u, reader), reader))
            UA_ExtensionObject_clear(&reader->messageSettings);
    }
}

/* Added components are registered when the update is complete */
static UA_Boolean
isRemoved(const UA_PubSubComponentHead *head) {
    return !head || (head->deleteFlag && !head->registered);
}

/* Disable the component until the end of the update */
static UA_StatusCode
suspendComponent(UA_PubSubManager *psm, UA_PubSubComponentHead *head) {
    if(!UA_PubSubState_isEnabled(head->state))
        return UA_STATUSCODE_GOOD;
    head->suspended = true;
    UA_StatusCode res = UA_PubSubComponent_setState(psm, head, UA_PUBSUBSTATE_DISABLED,
                                                    UA_STATUSCODE_GOOD, NULL);
    if(!UA_PubSubState_isEnabled(head->state))
        return UA_STATUSCODE_GOOD;
    return (res != UA_STATUSCODE_GOOD) ? res : UA_STATUSCODE_BADINVALIDSTATE;
}

/* Suspend the writers or the reader of a DataSet to modify it. Suspend their
 * groups to remove them together with the DataSet. */
static UA_StatusCode
suspendUsers(UA_PubSubManager *psm, UA_PubSubComponentHead *dataSet, UA_Boolean groups) {
    if(dataSet->componentType == UA_PUBSUBCOMPONENT_SUBSCRIBEDDDATASET) {
        UA_DataSetReader *reader = ((UA_SubscribedDataSet*)dataSet)->connectedReader;
        if(!reader)
            return UA_STATUSCODE_GOOD;
        return suspendComponent(psm, groups ? &reader->linkedReaderGroup->head : &reader->head);
    }
    UA_PubSubConnection *c;
    TAILQ_FOREACH(c, &psm->connections, listEntry) {
        UA_WriterGroup *wg;
        LIST_FOREACH(wg, &c->writerGroups, listEntry) {
            UA_DataSetWriter *writer;
            LIST_FOREACH(writer, &wg->writers, listEntry) {
                if((UA_PubSubComponentHead*)writer->connectedDataSet != dataSet)
                    continue;
                UA_StatusCode res = suspendComponent(psm, groups ? &wg->head : &writer->head);
                UA_CHECK_STATUS(res, return res);
            }
        }
    }
    return UA_STATUSCODE_GOOD;
}

/*******/
/* Add */
/*******/

static UA_StatusCode
assignName(UA_PubSubManager *psm, UA_PubSubComponentType type,
           UA_PubSubComponentHead *parent, UA_String *name) {
    /* The first attempt succeeds unless the application uses the same scheme */
    unsigned number = 1;
    UA_PubSubComponentHead *head = firstComponent(psm, type, parent);
    for(; head; head = nextComponent(head))
        number++;
    char buf[64];
    UA_String candidate;
    do {
        mp_snprintf(buf, sizeof(buf), "%s %u", configLayout[type].name, number++);
        candidate = UA_STRING(buf);
    } while(findComponentByName(psm, type, parent, &candidate));
    UA_String_clear(name); /* Can be empty, but allocated */
    return UA_String_copy(&candidate, name);
}

/* Is the id used by another group or writer with the same PublisherId? As for
 * ReserveIds, this is per transport profile. */
static UA_Boolean
isIdentifierUsed(UA_PubSubManager *psm, const UA_PubSubConnectionConfig *scope,
                 UA_ReserveIdType type, UA_UInt16 id, const UA_PubSubComponentHead *self) {
    UA_PubSubConnection *c;
    TAILQ_FOREACH(c, &psm->connections, listEntry) {
        if(c->head.removalPrepared ||
           !UA_PublisherId_equal(&c->config.publisherId, &scope->publisherId) ||
           !UA_String_equal(&c->config.transportProfileUri, &scope->transportProfileUri))
            continue;
        UA_WriterGroup *wg;
        LIST_FOREACH(wg, &c->writerGroups, listEntry) {
            if(wg->head.removalPrepared)
                continue;
            if(type == UA_WRITER_GROUP) {
                if(&wg->head != self && wg->config.writerGroupId == id)
                    return true;
                continue;
            }
            UA_DataSetWriter *dsw;
            LIST_FOREACH(dsw, &wg->writers, listEntry) {
                if(&dsw->head != self && !dsw->head.removalPrepared &&
                   dsw->config.dataSetWriterId == id)
                    return true;
            }
        }
    }
    return false;
}

/* The C API does not require unique identifiers. So only check the new ones. */
static UA_StatusCode
checkIdentifier(UA_PubSubManager *psm, const UA_PubSubConnectionConfig *scope,
                UA_ReserveIdType type, UA_UInt16 id, const UA_PubSubComponentHead *self) {
    if(id == 0)
        return UA_STATUSCODE_GOOD;
    const char *name = (type == UA_WRITER_GROUP) ? "WriterGroupId" : "DataSetWriterId";
    if(isIdentifierUsed(psm, scope, type, id, self)) {
        UA_LOG_WARNING(psm->logging, UA_LOGCATEGORY_PUBSUB, "PubSub configuration: The %s %u "
                       "is already used for the same PublisherId", name, (unsigned)id);
        return UA_STATUSCODE_BADCONFIGURATIONERROR;
    }
    if(UA_PubSubManager_isReservedByOther(psm, id, scope->transportProfileUri, type)) {
        UA_LOG_WARNING(psm->logging, UA_LOGCATEGORY_PUBSUB, "PubSub configuration: The %s %u "
                       "is reserved by another session", name, (unsigned)id);
        return UA_STATUSCODE_BADUSERACCESSDENIED;
    }
    return UA_STATUSCODE_GOOD;
}

/* A connection with a new PublisherId or transport profile takes its groups and
 * writers with it */
static UA_StatusCode
checkModifiedIdentifiers(UA_PubSubManager *psm, const UA_PubSubComponentHead *head,
                         const ComponentConfig *config) {
    if(head->componentType == UA_PUBSUBCOMPONENT_WRITERGROUP) {
        const UA_WriterGroup *wg = (const UA_WriterGroup*)head;
        UA_UInt16 id = config->writerGroup.writerGroupId;
        return (id == wg->config.writerGroupId) ? UA_STATUSCODE_GOOD :
            checkIdentifier(psm, &wg->linkedConnection->config, UA_WRITER_GROUP, id, head);
    }
    if(head->componentType == UA_PUBSUBCOMPONENT_DATASETWRITER) {
        const UA_DataSetWriter *dsw = (const UA_DataSetWriter*)head;
        UA_UInt16 id = config->writer.dataSetWriterId;
        return (id == dsw->config.dataSetWriterId) ? UA_STATUSCODE_GOOD :
            checkIdentifier(psm, &dsw->linkedWriterGroup->linkedConnection->config,
                            UA_DATA_SET_WRITER, id, head);
    }
    if(head->componentType != UA_PUBSUBCOMPONENT_CONNECTION)
        return UA_STATUSCODE_GOOD;

    const UA_PubSubConnection *c = (const UA_PubSubConnection*)head;
    const UA_PubSubConnectionConfig *scope = &config->connection;
    if(UA_PublisherId_equal(&c->config.publisherId, &scope->publisherId) &&
       UA_String_equal(&c->config.transportProfileUri, &scope->transportProfileUri))
        return UA_STATUSCODE_GOOD;
    const UA_WriterGroup *wg;
    LIST_FOREACH(wg, &c->writerGroups, listEntry) {
        if(wg->head.removalPrepared)
            continue;
        UA_StatusCode res = checkIdentifier(psm, scope, UA_WRITER_GROUP,
                                            wg->config.writerGroupId, &wg->head);
        const UA_DataSetWriter *dsw;
        LIST_FOREACH(dsw, &wg->writers, listEntry) {
            if(res == UA_STATUSCODE_GOOD && !dsw->head.removalPrepared)
                res = checkIdentifier(psm, scope, UA_DATA_SET_WRITER,
                                      dsw->config.dataSetWriterId, &dsw->head);
        }
        UA_CHECK_STATUS(res, return res);
    }
    return UA_STATUSCODE_GOOD;
}

/* The identifiers for the NetworkMessages */
static UA_StatusCode
assignIdentifier(UA_PubSubManager *psm, ConfigOperation *op, UA_PubSubComponentHead *parent) {
    UA_UInt16 *id;
    UA_ReserveIdType idType;
    UA_PubSubConnection *c;
    if(op->type == UA_PUBSUBCOMPONENT_CONNECTION) {
        UA_PubSubConnectionDataType *element = (UA_PubSubConnectionDataType*)op->element;
        if(!UA_Variant_isEmpty(&element->publisherId))
            return UA_STATUSCODE_GOOD;
        op->assigned = true;
        UA_Variant publisherId;
        UA_PubSubManager_defaultPublisherId(psm, element->transportProfileUri, &publisherId);
        return UA_Variant_copy(&publisherId, &element->publisherId);
    } else if(op->type == UA_PUBSUBCOMPONENT_WRITERGROUP) {
        id = &((UA_WriterGroupDataType*)op->element)->writerGroupId;
        idType = UA_WRITER_GROUP;
        c = (UA_PubSubConnection*)parent;
    } else if(op->type == UA_PUBSUBCOMPONENT_DATASETWRITER) {
        id = &((UA_DataSetWriterDataType*)op->element)->dataSetWriterId;
        idType = UA_DATA_SET_WRITER;
        c = ((UA_WriterGroup*)parent)->linkedConnection;
    } else {
        return UA_STATUSCODE_GOOD;
    }
    if(*id != 0)
        return checkIdentifier(psm, &c->config, idType, *id, NULL);
    op->assigned = true;
    UA_PubSubManager_freeIds(psm); /* Of closed sessions */
    *id = UA_PubSubManager_findFreeId(psm, c->config.transportProfileUri, idType);
    return (*id != 0) ? UA_STATUSCODE_GOOD : UA_STATUSCODE_BADRESOURCEUNAVAILABLE;
}

/* Create the component of an element, but not of the elements below */
static UA_StatusCode
createElement(UA_PubSubManager *psm, UA_PubSubComponentType type,
              UA_PubSubComponentHead *parent, const void *element,
              UA_PubSubComponentHead **out) {
    UA_StatusCode res;
    UA_NodeId id = UA_NODEID_NULL; /* Borrowed from the component */
    const UA_PubSubConfigSource source = UA_PUBSUB_CONFIG_ELEMENT;
    switch(type) {
    case UA_PUBSUBCOMPONENT_CONNECTION:
        res = UA_PubSubConfig_createConnection(
            psm, (const UA_PubSubConnectionDataType*)element, source, &id);
        break;
    case UA_PUBSUBCOMPONENT_WRITERGROUP:
        res = UA_PubSubConfig_createWriterGroup(
            psm, parent->identifier, (const UA_WriterGroupDataType*)element, source, &id);
        break;
    case UA_PUBSUBCOMPONENT_READERGROUP:
        res = UA_PubSubConfig_createReaderGroup(
            psm, parent->identifier, (const UA_ReaderGroupDataType*)element, source, &id);
        break;
    case UA_PUBSUBCOMPONENT_DATASETWRITER:
        res = UA_PubSubConfig_createDataSetWriter(
            psm, parent->identifier, (const UA_DataSetWriterDataType*)element, source, &id);
        break;
    case UA_PUBSUBCOMPONENT_DATASETREADER:
        res = UA_PubSubConfig_createDataSetReader(
            psm, parent->identifier, (const UA_DataSetReaderDataType*)element, source, &id);
        break;
    case UA_PUBSUBCOMPONENT_PUBLISHEDDATASET:
        return createPublishedDataSet(psm, (const UA_PublishedDataSetDataType*)element,
                                      (UA_PublishedDataSet**)out);
    default:
        return createSubscribedDataSet(psm, (const UA_StandaloneSubscribedDataSetDataType*)element,
                                       (UA_SubscribedDataSet**)out);
    }
    UA_CHECK_STATUS(res, return res);
    *out = UA_PubSubComponent_find(psm, &id);
    return *out ? UA_STATUSCODE_GOOD : UA_STATUSCODE_BADINTERNALERROR;
}

static UA_StatusCode
applyAdd(UA_PubSubManager *psm, ConfigOperation *op, UA_PubSubComponentHead *parent) {
    UA_StatusCode res;
    UA_String *name = (UA_String*)op->element;
    if(UA_String_isEmpty(name)) {
        op->assigned = true;
        res = assignName(psm, op->type, parent, name);
        UA_CHECK_STATUS(res, return res);
    } else if(findComponentByName(psm, op->type, parent, name)) {
        return UA_STATUSCODE_BADBROWSENAMEDUPLICATED;
    }
    res = assignIdentifier(psm, op, parent);
    if(res == UA_STATUSCODE_GOOD && op->groupName)
        res = suspendComponent(psm, parent);
    if(res == UA_STATUSCODE_GOOD)
        res = createElement(psm, op->type, parent, op->element, &op->head);
    op->added = (res == UA_STATUSCODE_GOOD);
    return res;
}

/*********/
/* Match */
/*********/

static UA_Boolean
sameValue(const void *a, const void *b, const UA_DataType *type) {
    return UA_order(a, b, type) == UA_ORDER_EQ;
}

static UA_Boolean
sameEndpoints(const UA_EndpointDescription *a, size_t aSize,
              const UA_EndpointDescription *b, size_t bSize) {
    if(aSize != bSize)
        return false;
    for(size_t i = 0; i < aSize; i++) {
        if(!sameValue(&a[i], &b[i], &UA_TYPES[UA_TYPES_ENDPOINTDESCRIPTION]))
            return false;
    }
    return true;
}

static UA_Boolean
sameSettings(const UA_ExtensionObject *a, const UA_ExtensionObject *b) {
    return sameValue(a, b, &UA_TYPES[UA_TYPES_EXTENSIONOBJECT]);
}

/* The component can have additional properties */
static UA_Boolean
hasProperties(const UA_KeyValuePair *own, size_t ownSize,
              const UA_KeyValuePair *properties, size_t size) {
    const UA_KeyValueMap map = {ownSize, (UA_KeyValuePair*)(uintptr_t)own};
    for(size_t i = 0; i < size; i++) {
        const UA_Variant *value = UA_KeyValueMap_get(&map, properties[i].key);
        if(!value || !sameValue(value, &properties[i].value, &UA_TYPES[UA_TYPES_VARIANT]))
            return false;
    }
    return true;
}

/* Compare the element with the component as it is saved. Then the default
 * settings and reserved properties are the same. The fields to compare are
 * defined in Part 14, Table 239. */

static UA_Boolean
matchesConnection(const UA_PubSubConnection *component, const UA_PubSubConnectionDataType *e) {
    UA_PubSubConnectionDataType c;
    UA_PubSubConnectionDataType_init(&c);
    UA_Boolean same =
        generatePubSubConnectionDataType(component, &c) == UA_STATUSCODE_GOOD &&
        UA_String_equal(&c.transportProfileUri, &e->transportProfileUri) &&
        sameSettings(&c.address, &e->address) &&
        sameSettings(&c.transportSettings, &e->transportSettings) &&
        hasProperties(c.connectionProperties, c.connectionPropertiesSize,
                      e->connectionProperties, e->connectionPropertiesSize);
    UA_PubSubConnectionDataType_clear(&c);
    return same;
}

static UA_Boolean
matchesWriterGroup(const UA_WriterGroup *component, const UA_WriterGroupDataType *e) {
    UA_WriterGroupDataType c;
    UA_WriterGroupDataType_init(&c);
    UA_Boolean same =
        generateWriterGroupDataType(component, &c) == UA_STATUSCODE_GOOD &&
        c.securityMode == e->securityMode &&
        UA_String_equal(&c.securityGroupId, &e->securityGroupId) &&
        sameEndpoints(c.securityKeyServices, c.securityKeyServicesSize,
                      e->securityKeyServices, e->securityKeyServicesSize) &&
        c.maxNetworkMessageSize == e->maxNetworkMessageSize &&
        sameValue(&c.publishingInterval, &e->publishingInterval, &UA_TYPES[UA_TYPES_DOUBLE]) &&
        sameValue(&c.keepAliveTime, &e->keepAliveTime, &UA_TYPES[UA_TYPES_DOUBLE]) &&
        c.priority == e->priority &&
        UA_String_equal(&c.headerLayoutUri, &e->headerLayoutUri) &&
        sameSettings(&c.transportSettings, &e->transportSettings) &&
        sameSettings(&c.messageSettings, &e->messageSettings) &&
        hasProperties(c.groupProperties, c.groupPropertiesSize,
                      e->groupProperties, e->groupPropertiesSize);
    UA_WriterGroupDataType_clear(&c);
    return same;
}

static UA_Boolean
matchesReaderGroup(const UA_ReaderGroup *component, const UA_ReaderGroupDataType *e) {
    UA_ReaderGroupDataType c;
    UA_ReaderGroupDataType_init(&c);
    UA_Boolean same =
        generateReaderGroupDataType(component, &c) == UA_STATUSCODE_GOOD &&
        c.securityMode == e->securityMode &&
        UA_String_equal(&c.securityGroupId, &e->securityGroupId) &&
        sameEndpoints(c.securityKeyServices, c.securityKeyServicesSize,
                      e->securityKeyServices, e->securityKeyServicesSize) &&
        c.maxNetworkMessageSize == e->maxNetworkMessageSize &&
        sameSettings(&c.transportSettings, &e->transportSettings) &&
        sameSettings(&c.messageSettings, &e->messageSettings) &&
        hasProperties(c.groupProperties, c.groupPropertiesSize,
                      e->groupProperties, e->groupPropertiesSize);
    UA_ReaderGroupDataType_clear(&c);
    return same;
}

static UA_Boolean
matchesElement(const UA_PubSubComponentHead *head, const void *element) {
    if(head->componentType == UA_PUBSUBCOMPONENT_CONNECTION)
        return matchesConnection((const UA_PubSubConnection*)head,
                                 (const UA_PubSubConnectionDataType*)element);
    if(head->componentType == UA_PUBSUBCOMPONENT_WRITERGROUP)
        return matchesWriterGroup((const UA_WriterGroup*)head,
                                  (const UA_WriterGroupDataType*)element);
    return matchesReaderGroup((const UA_ReaderGroup*)head,
                              (const UA_ReaderGroupDataType*)element);
}

static UA_StatusCode
applyMatch(UA_PubSubManager *psm, ConfigOperation *op, UA_PubSubComponentHead *parent) {
    UA_PubSubComponentHead *head = firstComponent(psm, op->type, parent);
    for(; head; head = nextComponent(head)) {
        /* Without a unique name the elements below could not refer to it */
        const UA_String *name = configuredName(head);
        if(matchesElement(head, op->element) &&
           findUniqueComponent(psm, op->type, parent, name) == head)
            break;
    }
    if(!head)
        return UA_STATUSCODE_BADNOMATCH;

    /* Additional writers would change the layout that the GroupHeader promises */
    if(op->type == UA_PUBSUBCOMPONENT_WRITERGROUP) {
        const UA_ExtensionObject *ms = &((UA_WriterGroup*)head)->config.messageSettings;
        if(UA_ExtensionObject_hasDecodedType(ms,
               &UA_TYPES[UA_TYPES_UADPWRITERGROUPMESSAGEDATATYPE]) &&
           (((const UA_UadpWriterGroupMessageDataType*)ms->content.decoded.data)->
            networkMessageContentMask & UA_UADPNETWORKMESSAGECONTENTMASK_GROUPHEADER))
            return UA_STATUSCODE_BADINVALIDSTATE;
    }
    op->assigned = true;
    op->head = head;
    return UA_STATUSCODE_GOOD;
}

/**********/
/* Modify */
/**********/

/* Set the standard fields of a component to the values of the element. The
 * configuration borrows from both. */
static UA_StatusCode
readElement(UA_PubSubManager *psm, UA_PubSubComponentType type, const void *element,
            ComponentConfig *config) {
    UA_StatusCode res = UA_STATUSCODE_GOOD;
    const UA_Variant *srcId = NULL;
    UA_PublisherId *publisherId = NULL;
    switch(type) {
    case UA_PUBSUBCOMPONENT_CONNECTION: {
        const UA_PubSubConnectionDataType *src = (const UA_PubSubConnectionDataType*)element;
        res = readConnection(psm, src, UA_PUBSUB_CONFIG_ELEMENT, &config->connection);
        srcId = &src->publisherId;
        publisherId = &config->connection.publisherId;
        break;
    }
    case UA_PUBSUBCOMPONENT_WRITERGROUP:
        return readWriterGroup(psm, (const UA_WriterGroupDataType*)element,
                               UA_PUBSUB_CONFIG_ELEMENT, &config->writerGroup);
    case UA_PUBSUBCOMPONENT_READERGROUP: {
        const UA_UInt16 *hint;
        readReaderGroup(psm, (const UA_ReaderGroupDataType*)element,
                        UA_PUBSUB_CONFIG_ELEMENT, &config->readerGroup, &hint);
        if(hint && *hint > UA_PUBSUB_ENCODING_JSON)
            return UA_STATUSCODE_BADCONFIGURATIONERROR;
        if(hint)
            config->readerGroup.encodingMimeType = (UA_PubSubEncodingType)*hint;
        return UA_STATUSCODE_GOOD;
    }
    case UA_PUBSUBCOMPONENT_DATASETWRITER:
        readDataSetWriter((const UA_DataSetWriterDataType*)element, &config->writer);
        return UA_STATUSCODE_GOOD;
    case UA_PUBSUBCOMPONENT_DATASETREADER: {
        const UA_DataSetReaderDataType *src = (const UA_DataSetReaderDataType*)element;
        readDataSetReader(src, &config->reader);
        config->reader.linkedStandaloneSubscribedDataSetName = UA_STRING_NULL;
        const UA_TargetVariablesDataType *unused;
        res = prepareReaderTargets(psm->drv.server, UA_PUBSUB_CONFIG_ELEMENT,
                                   &src->subscribedDataSet, &config->reader, &unused);
        /* Use the metadata and targets of a standalone DataSet. An existing link
         * alone would keep those of the reader. */
        const UA_String *link = &config->reader.linkedStandaloneSubscribedDataSetName;
        const UA_SubscribedDataSet *sds = UA_String_isEmpty(link) ? NULL :
            UA_SubscribedDataSet_findByName(psm, *link);
        if(sds) {
            config->reader.dataSetMetaData = sds->config.dataSetMetaData;
            config->reader.subscribedDataSet.target = sds->config.subscribedDataSet.target;
        }
        /* Without a PublisherId the reader accepts all publishers */
        srcId = &src->publisherId;
        publisherId = &config->reader.publisherId;
        memset(publisherId, 0, sizeof(UA_PublisherId));
        break;
    }
    default:
        return readSubscribedDataSet((const UA_StandaloneSubscribedDataSetDataType*)element,
                                     &config->subscribed);
    }
    if(res != UA_STATUSCODE_GOOD || UA_Variant_isEmpty(srcId))
        return res;
    if(UA_Variant_hasScalarType(srcId, &UA_TYPES[UA_TYPES_STRING])) {
        publisherId->idType = UA_PUBLISHERIDTYPE_STRING;
        publisherId->id.string = *(const UA_String*)srcId->data;
        return UA_STATUSCODE_GOOD;
    }
    return UA_PublisherId_fromVariant(publisherId, srcId); /* No allocation */
}

#ifdef UA_ENABLE_PUBSUB_SKS
static UA_PubSubKeyStorage **
groupKeyStorage(UA_PubSubComponentHead *head) {
    if(head->componentType == UA_PUBSUBCOMPONENT_WRITERGROUP)
        return &((UA_WriterGroup*)head)->keyStorage;
    if(head->componentType == UA_PUBSUBCOMPONENT_READERGROUP)
        return &((UA_ReaderGroup*)head)->keyStorage;
    return NULL;
}

/* Removing the whole configuration ignores the references */
static UA_Boolean
keyStorageExists(UA_PubSubManager *psm, const UA_PubSubKeyStorage *keyStorage) {
    const UA_PubSubKeyStorage *ks;
    LIST_FOREACH(ks, &psm->pubSubKeyList, keyStorageList) {
        if(ks == keyStorage)
            return true;
    }
    return false;
}
#endif

/* Returns NULL if the allocation fails */
static ComponentBackup *
backupComponent(UA_PubSubComponentHead *head) {
    ComponentBackup *backup = (ComponentBackup*)UA_calloc(1, sizeof(ComponentBackup));
    if(!backup)
        return NULL;
    TAILQ_INIT(&backup->published.fields);
    UA_StatusCode res = UA_STATUSCODE_GOOD;
    ComponentConfig *dst = &backup->config;
    switch(head->componentType) {
    case UA_PUBSUBCOMPONENT_CONNECTION:
        backup->json = ((UA_PubSubConnection*)head)->json;
        res = UA_PubSubConnectionConfig_copy(&((UA_PubSubConnection*)head)->config,
                                             &dst->connection);
        break;
    case UA_PUBSUBCOMPONENT_WRITERGROUP:
        res = UA_WriterGroupConfig_copy(&((UA_WriterGroup*)head)->config, &dst->writerGroup);
        break;
    case UA_PUBSUBCOMPONENT_READERGROUP:
        res = UA_ReaderGroupConfig_copy(&((UA_ReaderGroup*)head)->config, &dst->readerGroup);
        break;
    case UA_PUBSUBCOMPONENT_DATASETWRITER:
        res = UA_DataSetWriterConfig_copy(&((UA_DataSetWriter*)head)->config, &dst->writer);
        break;
    case UA_PUBSUBCOMPONENT_DATASETREADER:
        backup->linked = ((UA_DataSetReader*)head)->connectedDataSet;
        res = UA_DataSetReaderConfig_copy(&((UA_DataSetReader*)head)->config, &dst->reader);
        break;
    case UA_PUBSUBCOMPONENT_SUBSCRIBEDDDATASET: {
        UA_SubscribedDataSet *sds = (UA_SubscribedDataSet*)head;
        res = UA_SubscribedDataSetConfig_copy(&sds->config, &dst->subscribed);
        UA_DataSetReader *reader = sds->connectedReader;
        if(res != UA_STATUSCODE_GOOD || !reader || reader->head.removalPrepared)
            break;
        res = UA_DataSetReaderConfig_copy(&reader->config, &backup->readerConfig);
        if(res == UA_STATUSCODE_GOOD)
            backup->reader = reader;
        else
            UA_SubscribedDataSetConfig_clear(&dst->subscribed);
        break;
    }
    default: /* The update moves the content of a PublishedDataSet */
        break;
    }
    if(res != UA_STATUSCODE_GOOD) {
        UA_free(backup);
        return NULL;
    }
#ifdef UA_ENABLE_PUBSUB_SKS
    UA_PubSubKeyStorage **keyStorage = groupKeyStorage(head);
    if(keyStorage && *keyStorage) {
        backup->keyStorage = *keyStorage;
        backup->keyStorage->referenceCount++;
    }
#endif
    return backup;
}

static void
deleteBackup(UA_PubSubManager *psm, UA_PubSubComponentType type, ComponentBackup *backup) {
    if(!backup)
        return;
    ComponentConfig *config = &backup->config;
    switch(type) {
    case UA_PUBSUBCOMPONENT_CONNECTION:
        UA_PubSubConnectionConfig_clear(&config->connection); break;
    case UA_PUBSUBCOMPONENT_WRITERGROUP:
        UA_WriterGroupConfig_clear(&config->writerGroup); break;
    case UA_PUBSUBCOMPONENT_READERGROUP:
        UA_ReaderGroupConfig_clear(&config->readerGroup); break;
    case UA_PUBSUBCOMPONENT_DATASETWRITER:
        UA_DataSetWriterConfig_clear(&config->writer); break;
    case UA_PUBSUBCOMPONENT_DATASETREADER:
        UA_DataSetReaderConfig_clear(&config->reader); break;
    case UA_PUBSUBCOMPONENT_PUBLISHEDDATASET:
        UA_PublishedDataSet_discardContent(psm, &backup->published); break;
    default:
        UA_SubscribedDataSetConfig_clear(&config->subscribed);
        UA_DataSetReaderConfig_clear(&backup->readerConfig); break;
    }
#ifdef UA_ENABLE_PUBSUB_SKS
    if(backup->keyStorage && keyStorageExists(psm, backup->keyStorage))
        UA_PubSubKeyStorage_detachKeyStorage(psm, backup->keyStorage);
#endif
    UA_free(backup);
}

/* A new SecurityPolicy came with a new context. The keys of the previous one
 * are already gone. */
static void
restoreGroupSecurity(UA_PubSubManager *psm, UA_PubSubComponentHead *head, ComponentBackup *backup,
                     UA_PubSubSecurityPolicy *current, UA_PubSubSecurityPolicy *previous,
                     void **policyContext, UA_UInt32 *tokenId) {
    if(current != previous) {
        UA_PubSubSecurityPolicy_releaseContext(current, policyContext);
        *tokenId = 0;
    }
#ifdef UA_ENABLE_PUBSUB_SKS
    UA_PubSubKeyStorage **keyStorage = groupKeyStorage(head);
    if(*keyStorage == backup->keyStorage)
        return;
    if(*keyStorage)
        UA_PubSubKeyStorage_detachKeyStorage(psm, *keyStorage);
    *keyStorage = keyStorageExists(psm, backup->keyStorage) ? backup->keyStorage : NULL;
    backup->keyStorage = NULL; /* Hand over the reference */
#endif
}

/* The component is disabled. Takes the content of the backup. */
static UA_StatusCode
restoreComponent(UA_PubSubManager *psm, UA_PubSubComponentHead *head, ComponentBackup *backup) {
    ComponentConfig *config = &backup->config;
    switch(head->componentType) {
    case UA_PUBSUBCOMPONENT_CONNECTION: {
        UA_PubSubConnection *c = (UA_PubSubConnection*)head;
        UA_PubSubConnectionConfig_clear(&c->config);
        c->config = config->connection;
        c->json = backup->json;
        break;
    }
    case UA_PUBSUBCOMPONENT_WRITERGROUP: {
        UA_WriterGroup *wg = (UA_WriterGroup*)head;
        restoreGroupSecurity(psm, head, backup, wg->config.securityPolicy,
                             config->writerGroup.securityPolicy,
                             &wg->securityPolicyContext, &wg->securityTokenId);
        UA_WriterGroupConfig_clear(&wg->config);
        wg->config = config->writerGroup;
        break;
    }
    case UA_PUBSUBCOMPONENT_READERGROUP: {
        UA_ReaderGroup *rg = (UA_ReaderGroup*)head;
        restoreGroupSecurity(psm, head, backup, rg->config.securityPolicy,
                             config->readerGroup.securityPolicy,
                             &rg->securityPolicyContext, &rg->securityTokenId);
        UA_ReaderGroupConfig_clear(&rg->config);
        rg->config = config->readerGroup;
        break;
    }
    case UA_PUBSUBCOMPONENT_DATASETWRITER: {
        UA_DataSetWriter *dsw = (UA_DataSetWriter*)head;
        UA_DataSetWriterConfig_clear(&dsw->config);
        dsw->config = config->writer;
        dsw->intervalsUntilKeyFrame = 0;
        break;
    }
    case UA_PUBSUBCOMPONENT_DATASETREADER:
        return UA_DataSetReader_restoreConfig(psm, (UA_DataSetReader*)head,
                                              isRemoved((UA_PubSubComponentHead*)backup->linked) ?
                                              NULL : backup->linked, &config->reader);
    case UA_PUBSUBCOMPONENT_PUBLISHEDDATASET:
        UA_PublishedDataSet_restoreContent(psm, (UA_PublishedDataSet*)head, &backup->published);
        return UA_STATUSCODE_GOOD;
    default:
        UA_SubscribedDataSet_restoreConfig((UA_SubscribedDataSet*)head, &config->subscribed,
                                           isRemoved((UA_PubSubComponentHead*)backup->reader) ?
                                           NULL : backup->reader, &backup->readerConfig);
        return UA_STATUSCODE_GOOD;
    }
    memset(config, 0, sizeof(ComponentConfig));
    psm->configChanges++;
    return UA_STATUSCODE_GOOD;
}

/* The settings that the element does not contain are borrowed. The update reads
 * the variables, so the application can change the session in the meantime. */
static UA_StatusCode
modifyPublishedDataSet(UA_PubSubManager *psm, UA_PublishedDataSet *pds,
                       const UA_PublishedDataSetDataType *element, ComponentBackup *backup) {
    UA_PublishedDataSetConfig config = pds->config;
    config.name = element->name;
    UA_StatusCode res = readPublishedItems(element, &config.config.itemsTemplate);
    if(res == UA_STATUSCODE_GOOD)
        res = UA_NodeId_copy(&pds->config.sessionId, &config.sessionId);
    UA_CHECK_STATUS(res, return res);
    res = UA_PublishedDataSet_update(psm, pds, &config, &config.config.itemsTemplate,
                                     &backup->published);
    UA_NodeId_clear(&config.sessionId);
    return res;
}

static UA_StatusCode
modifyComponent(UA_PubSubManager *psm, UA_PubSubComponentHead *head, const void *element,
                ComponentBackup *backup) {
    if(head->componentType == UA_PUBSUBCOMPONENT_PUBLISHEDDATASET)
        return modifyPublishedDataSet(psm, (UA_PublishedDataSet*)head,
                                      (const UA_PublishedDataSetDataType*)element, backup);
    ComponentConfig config = backup->config;
    UA_StatusCode res = readElement(psm, head->componentType, element, &config);
    if(res == UA_STATUSCODE_GOOD)
        res = checkModifiedIdentifiers(psm, head, &config);
    UA_CHECK_STATUS(res, return res);
    UA_Server *server = psm->drv.server;
    const UA_NodeId id = head->identifier;
    switch(head->componentType) {
    case UA_PUBSUBCOMPONENT_CONNECTION:
        res = UA_Server_updatePubSubConnectionConfig(server, id, &config.connection);
        if(res != UA_STATUSCODE_GOOD)
            ((UA_PubSubConnection*)head)->json = backup->json; /* Set by the validation */
        return res;
    case UA_PUBSUBCOMPONENT_WRITERGROUP:
        return UA_Server_updateWriterGroupConfig(server, id, &config.writerGroup);
    case UA_PUBSUBCOMPONENT_READERGROUP:
        return UA_Server_updateReaderGroupConfig(server, id, &config.readerGroup);
    case UA_PUBSUBCOMPONENT_DATASETWRITER:
        return UA_Server_updateDataSetWriterConfig(server, id, &config.writer);
    case UA_PUBSUBCOMPONENT_DATASETREADER:
        return UA_Server_updateDataSetReaderConfig(server, id, &config.reader);
    default:
        return UA_Server_updateSubscribedDataSetConfig(server, id, &config.subscribed);
    }
}

static UA_StatusCode
applyModify(UA_PubSubManager *psm, ConfigOperation *op, UA_PubSubComponentHead *head) {
    /* The link to the DataSet is fixed when the writer is created */
    if(op->type == UA_PUBSUBCOMPONENT_DATASETWRITER) {
        const UA_PublishedDataSet *pds = ((UA_DataSetWriter*)head)->connectedDataSet;
        const UA_String *dataSetName = &((UA_DataSetWriterDataType*)op->element)->dataSetName;
        if(pds ? !UA_String_equal(dataSetName, &pds->config.name) :
           !UA_String_isEmpty(dataSetName)) {
            UA_LOG_WARNING(psm->logging, UA_LOGCATEGORY_PUBSUB, "%SRemove and add the "
                           "writer to change its DataSet", head->logIdString);
            return UA_STATUSCODE_BADNOTSUPPORTED;
        }
    }

    /* The application can reconfigure or remove the component when it is notified
     * about the new state. So disable it first and then copy its configuration. */
    op->wasEnabled = head->suspended || UA_PubSubState_isEnabled(head->state);
    UA_Boolean resume = op->wasEnabled || head->state == UA_PUBSUBSTATE_ERROR;
    UA_StatusCode res = isDataSetType(op->type) ?
        suspendUsers(psm, head, false) : suspendComponent(psm, head);
    UA_CHECK_STATUS(res, return res);
    if(head->deleteFlag)
        return UA_STATUSCODE_BADINVALIDSTATE;
    op->backup = backupComponent(head);
    if(!op->backup)
        return UA_STATUSCODE_BADOUTOFMEMORY;
    res = modifyComponent(psm, head, op->element, op->backup);
    UA_CHECK_STATUS(res, return res);
    if(!isDataSetType(op->type)) {
        /* The enabled flag is the configured one. The component can have been
         * enabled or disabled since. So only a changed flag is relevant. Retry
         * after an error, as the change can have removed the cause. */
        UA_Boolean enabled = ((ElementHeader*)op->element)->enabled;
        head->suspended = (enabled != op->backup->config.header.enabled) ? enabled : resume;
    }
    op->head = head;
    return UA_STATUSCODE_GOOD;
}

/********************/
/* Apply the Update */
/********************/

static UA_StatusCode
applyRemove(UA_PubSubManager *psm, ConfigOperation *op, UA_PubSubComponentHead *parent,
            UA_PubSubComponentHead *head, UA_Boolean complete) {
    UA_StatusCode res = UA_STATUSCODE_GOOD;
    if(op->groupName)
        res = suspendComponent(psm, parent);
    else if(isDataSetType(op->type))
        res = suspendUsers(psm, head, true);
    if(res == UA_STATUSCODE_GOOD)
        res = UA_PubSubComponent_prepareRemove(psm, head);
    UA_CHECK_STATUS(res, return res);
    op->head = head;
    return complete ? UA_STATUSCODE_GOOD : UA_PubSubComponent_remove(psm, head);
}

static UA_StatusCode
applyOperation(UA_PubSubManager *psm, const ConfigUpdate *u, ConfigOperation *op,
               UA_Boolean complete) {
    UA_PubSubComponentHead *parent = NULL;
    if(op->connectionName) {
        parent = findParent(psm, u, op, UA_PUBSUBCOMPONENT_CONNECTION, NULL, op->connectionName);
        if(parent && op->groupName)
            parent = findParent(psm, u, op, op->type == UA_PUBSUBCOMPONENT_DATASETWRITER ?
                                UA_PUBSUBCOMPONENT_WRITERGROUP :
                                UA_PUBSUBCOMPONENT_READERGROUP, parent, op->groupName);
        if(!parent)
            return UA_STATUSCODE_BADNOTFOUND;
    }

    if(op->operation & (CONFIGREF_ADD | CONFIGREF_MATCH)) {
        UA_StatusCode res = UA_STATUSCODE_BADNOMATCH;
        if(op->operation & CONFIGREF_MATCH)
            res = applyMatch(psm, op, parent);
        if(res == UA_STATUSCODE_BADNOMATCH && (op->operation & CONFIGREF_ADD))
            res = applyAdd(psm, op, parent);
        return res;
    }

    UA_PubSubComponentHead *head =
        findUniqueComponent(psm, op->type, parent, (const UA_String*)op->element);
    if(!head)
        return UA_STATUSCODE_BADNOMATCH;
    return (op->operation == CONFIGREF_MODIFY) ? applyModify(psm, op, head) :
        applyRemove(psm, op, parent, head, complete);
}

static UA_StatusCode
undoOperation(UA_PubSubManager *psm, ConfigOperation *op) {
    UA_PubSubComponentHead *head = op->head;
    if(isRemoved(head))
        return UA_STATUSCODE_GOOD;
    if(op->added)
        return UA_PubSubComponent_remove(psm, head);
    if(op->operation == CONFIGREF_REMOVE) {
        UA_PubSubComponent_cancelRemove(psm, head);
        return UA_STATUSCODE_GOOD;
    }
    if(op->operation != CONFIGREF_MODIFY)
        return UA_STATUSCODE_GOOD;
    /* The application can have enabled the component again */
    UA_StatusCode res = isDataSetType(op->type) ?
        suspendUsers(psm, head, false) : suspendComponent(psm, head);
    if(res != UA_STATUSCODE_GOOD || isRemoved(head))
        return res;
    head->suspended = op->wasEnabled;
    return restoreComponent(psm, head, op->backup);
}

/* Returns whether everything was undone */
static UA_Boolean
undoUpdate(UA_PubSubManager *psm, ConfigOperation *ops, const UA_StatusCode *results,
           size_t size) {
    /* The caller had the permissions for the update. This does not include the
     * previous targets. */
    UA_Server *server = psm->drv.server;
    UA_Boolean admin = pushSession(server, &server->adminSession) == UA_STATUSCODE_GOOD;
    UA_Boolean complete = true;
    for(size_t stage = CONFIG_STAGES; stage > 0; stage--) {
        for(size_t i = size; i > 0; i--) {
            ConfigOperation *op = &ops[i-1];
            if(results[i-1] != UA_STATUSCODE_GOOD || operationStage(op) != stage - 1)
                continue;
            UA_StatusCode res = undoOperation(psm, op);
            if(res == UA_STATUSCODE_GOOD)
                continue;
            complete = false;
            UA_LOG_ERROR(psm->logging, UA_LOGCATEGORY_PUBSUB, "%SThe configuration update "
                         "could not be undone (%s)", op->head->logIdString,
                         UA_StatusCode_name(res));
        }
    }
    if(admin)
        popSession(server);
    return complete;
}

/* Report the assigned names and identifiers and the NodeIds */
static UA_StatusCode
reportComponents(const ConfigOperation *ops, const UA_PubSubConfigurationRefDataType *refs,
                 UA_PubSubConfigurationUpdateResult *result) {
    UA_StatusCode res = UA_STATUSCODE_GOOD;
    for(size_t i = 0; i < result->referencesResultsSize; i++) {
        UA_PubSubComponentHead *head = ops[i].head;
        if(isRemoved(head) || ops[i].operation == CONFIGREF_REMOVE)
            continue;
        res |= UA_NodeId_copy(&head->identifier, &result->configurationObjects[i]);
        if(!ops[i].assigned)
            continue;
        UA_PubSubConfigurationValueDataType *value =
            &result->configurationValues[result->configurationValuesSize++];
        value->configurationElement = refs[i];
        res |= UA_String_copy(configuredName(head), &value->name);
        if(ops[i].type == UA_PUBSUBCOMPONENT_CONNECTION) {
            UA_Variant id;
            UA_PublisherId_toVariant(&((UA_PubSubConnection*)head)->config.publisherId, &id);
            res |= UA_Variant_copy(&id, &value->identifier);
        } else if(ops[i].type == UA_PUBSUBCOMPONENT_WRITERGROUP) {
            res |= UA_Variant_setScalarCopy(&value->identifier,
                                            &((UA_WriterGroup*)head)->config.writerGroupId,
                                            &UA_TYPES[UA_TYPES_UINT16]);
        } else if(ops[i].type == UA_PUBSUBCOMPONENT_DATASETWRITER) {
            res |= UA_Variant_setScalarCopy(&value->identifier,
                                            &((UA_DataSetWriter*)head)->config.dataSetWriterId,
                                            &UA_TYPES[UA_TYPES_UINT16]);
        }
    }
    return res;
}

static void
clearReportedComponents(UA_PubSubConfigurationUpdateResult *result) {
    for(size_t i = 0; i < result->configurationObjectsSize; i++)
        UA_NodeId_clear(&result->configurationObjects[i]);
    for(size_t i = 0; i < result->configurationValuesSize; i++)
        UA_PubSubConfigurationValueDataType_clear(&result->configurationValues[i]);
    result->configurationValuesSize = 0;
}

/* The reservation of an id ends when it is used */
static void
endReservations(UA_PubSubManager *psm, const ConfigUpdate *u) {
    for(size_t i = 0; i < u->size; i++) {
        const UA_PubSubComponentHead *head = u->ops[i].head;
        if(isRemoved(head) || u->ops[i].operation == CONFIGREF_REMOVE)
            continue;
        if(head->componentType == UA_PUBSUBCOMPONENT_WRITERGROUP) {
            const UA_WriterGroup *wg = (const UA_WriterGroup*)head;
            UA_PubSubManager_endReservation(psm, wg->config.writerGroupId,
                wg->linkedConnection->config.transportProfileUri, UA_WRITER_GROUP);
        } else if(head->componentType == UA_PUBSUBCOMPONENT_DATASETWRITER) {
            const UA_DataSetWriter *dsw = (const UA_DataSetWriter*)head;
            UA_PubSubManager_endReservation(psm, dsw->config.dataSetWriterId,
                dsw->linkedWriterGroup->linkedConnection->config.transportProfileUri,
                UA_DATA_SET_WRITER);
        }
    }
}

/* Changes the content of the configuration. Returns the number of successful
 * operations. */
static size_t
applyOperations(UA_PubSubManager *psm, ConfigUpdate *u, UA_PubSubConfiguration2DataType *config,
                const UA_PubSubConfigurationRefDataType *refs, UA_Boolean complete,
                UA_StatusCode *results) {
    for(size_t i = 0; i < u->size; i++) {
        ConfigOperation *op = &u->ops[i];
        results[i] = resolveReference(config, &refs[i], op);
        if(op->element && (op->operation & (CONFIGREF_ADD | CONFIGREF_MATCH)))
            u->sources[u->sourcesSize++] = op;
    }
    if(u->sourcesSize > 0)
        qsort(u->sources, u->sourcesSize, sizeof(ConfigOperation*), compareSources);
    for(size_t i = 0; i < u->size; i++)
        ignoreUnselectedReaders(u, &u->ops[i]);

    /* Continue after an error to report all of them */
    for(size_t stage = 0; stage < CONFIG_STAGES; stage++) {
        for(size_t i = 0; i < u->size; i++) {
            if(results[i] == UA_STATUSCODE_GOOD && operationStage(&u->ops[i]) == stage)
                results[i] = applyOperation(psm, u, &u->ops[i], complete);
        }
    }
    size_t succeeded = 0;
    for(size_t i = 0; i < u->size; i++) {
        if(results[i] == UA_STATUSCODE_GOOD)
            succeeded++;
    }
    return succeeded;
}

static UA_StatusCode
updateConfiguration(UA_PubSubManager *psm, UA_PubSubConfiguration2DataType *config,
                    size_t size, const UA_PubSubConfigurationRefDataType *refs,
                    UA_Boolean complete, UA_PubSubConfigurationUpdateResult *result) {
    /* Allocate everything first. The result needs to be known in the end. */
    ConfigUpdate u = {size, NULL, 0, NULL};
    u.ops = (ConfigOperation*)UA_calloc(size, sizeof(ConfigOperation));
    u.sources = (ConfigOperation**)UA_calloc(size, sizeof(ConfigOperation*));
    UA_StatusCode *results = (UA_StatusCode*)UA_calloc(size, sizeof(UA_StatusCode));
    result->referencesResults = results;
    result->configurationObjects = (UA_NodeId*)UA_calloc(size, sizeof(UA_NodeId));
    result->configurationValues = (UA_PubSubConfigurationValueDataType*)
        UA_calloc(size, sizeof(UA_PubSubConfigurationValueDataType));
    if(!u.ops || !u.sources || !results || !result->configurationObjects ||
       !result->configurationValues) {
        UA_free(u.ops);
        UA_free(u.sources);
        return UA_STATUSCODE_BADOUTOFMEMORY;
    }
    result->referencesResultsSize = size;
    result->configurationObjectsSize = size;

    size_t succeeded = applyOperations(psm, &u, config, refs, complete, results);
    UA_Boolean apply = succeeded > 0 && (!complete || succeeded == size);

    /* Everything that needs memory comes before the first removal */
    UA_StatusCode res = UA_STATUSCODE_GOOD;
    TopLevelFields fields = {{0, NULL}, 0, NULL};
    if(apply) {
        res = reportComponents(u.ops, refs, result);
        UA_Boolean prepared = false;
        if(res == UA_STATUSCODE_GOOD || !complete) {
            UA_StatusCode res2 = prepareTopLevelFields(psm, config, &fields);
            prepared = (res2 == UA_STATUSCODE_GOOD);
            res |= res2;
        }
        apply = prepared || !complete;
        if(apply) {
            for(size_t i = 0; i < size && complete; i++) {
                if(u.ops[i].operation == CONFIGREF_REMOVE && !isRemoved(u.ops[i].head))
                    UA_PubSubComponent_remove(psm, u.ops[i].head);
            }
            if(prepared)
                applyTopLevelFields(psm, &fields);
            endReservations(psm, &u);
            result->changesApplied = true;
        } else {
            clearReportedComponents(result);
        }
    }
    if(!apply && complete)
        result->changesApplied = !undoUpdate(psm, u.ops, results, size);
    if(result->changesApplied) {
        advancePubSubVersion(psm);
        psm->configurationHash = 0;
    }

    /* Activation errors only show up in the component states */
    UA_PubSubManager_completeUpdate(psm);

    clearTopLevelFields(&fields);
    for(size_t i = 0; i < size; i++)
        deleteBackup(psm, u.ops[i].type, u.ops[i].backup);
    UA_free(u.ops);
    UA_free(u.sources);
    return res;
}

/**************/
/* Server API */
/**************/

UA_StatusCode
UA_Server_getPubSubConfiguration(UA_Server *server, UA_PubSubConfiguration2DataType *config) {
    if(!server || !config)
        return UA_STATUSCODE_BADINVALIDARGUMENT;
    UA_PubSubConfiguration2DataType_init(config);
    lockServer(server);
    UA_PubSubManager *psm = getPSM(server);
    UA_StatusCode res = psm ? getConfiguration(psm, config) : UA_STATUSCODE_BADINTERNALERROR;
    unlockServer(server);
    if(res != UA_STATUSCODE_GOOD)
        UA_PubSubConfiguration2DataType_clear(config);
    return res;
}

UA_StatusCode
UA_Server_updatePubSubConfiguration(UA_Server *server,
                                    const UA_PubSubConfiguration2DataType *config,
                                    size_t referencesSize,
                                    const UA_PubSubConfigurationRefDataType *references,
                                    UA_Boolean requireCompleteUpdate,
                                    UA_PubSubConfigurationUpdateResult *result) {
    UA_PubSubConfigurationUpdateResult localResult;
    UA_PubSubConfigurationUpdateResult *r = result ? result : &localResult;
    memset(r, 0, sizeof(UA_PubSubConfigurationUpdateResult));
    if(!server || !config)
        return UA_STATUSCODE_BADINVALIDARGUMENT;
    if(referencesSize == 0 || !references)
        return UA_STATUSCODE_BADNOTHINGTODO;

    /* The assigned names and identifiers are written into the copy */
    UA_PubSubConfiguration2DataType copy;
    UA_StatusCode res = UA_PubSubConfiguration2DataType_copy(config, &copy);
    UA_CHECK_STATUS(res, return res);

    lockServer(server);
    UA_PubSubManager *psm = getPSM(server);
    if(!psm) {
        res = UA_STATUSCODE_BADINTERNALERROR;
    } else if(psm->updatingConfiguration || UA_PubSubManager_isCreating(psm)) {
        res = UA_STATUSCODE_BADINVALIDSTATE; /* Called from a callback */
    } else {
        psm->updatingConfiguration = true;
        res = updateConfiguration(psm, &copy, referencesSize, references,
                                  requireCompleteUpdate, r);
        psm->updatingConfiguration = false;
    }
    unlockServer(server);
    UA_PubSubConfiguration2DataType_clear(&copy);

    if(!result) {
        for(size_t i = 0; i < r->referencesResultsSize && res == UA_STATUSCODE_GOOD; i++)
            res = r->referencesResults[i];
        UA_PubSubConfigurationUpdateResult_clear(r);
    }
    return res;
}

void
UA_PubSubConfigurationUpdateResult_clear(UA_PubSubConfigurationUpdateResult *result) {
    UA_Array_delete(result->referencesResults, result->referencesResultsSize,
                    &UA_TYPES[UA_TYPES_STATUSCODE]);
    /* Allocated with one entry per reference */
    UA_Array_delete(result->configurationValues, result->configurationValuesSize,
                    &UA_TYPES[UA_TYPES_PUBSUBCONFIGURATIONVALUEDATATYPE]);
    UA_Array_delete(result->configurationObjects, result->configurationObjectsSize,
                    &UA_TYPES[UA_TYPES_NODEID]);
    memset(result, 0, sizeof(UA_PubSubConfigurationUpdateResult));
}

UA_StatusCode
UA_Server_decodePubSubConfiguration(UA_Server *server, const UA_ByteString file,
                                    UA_PubSubConfiguration2DataType *config) {
    if(!server || !config)
        return UA_STATUSCODE_BADINVALIDARGUMENT;
    lockServer(server);
    UA_StatusCode res = decodePubSubConfig(server, &file, true, config);
    unlockServer(server);
    if(res == UA_STATUSCODE_GOOD || res == UA_STATUSCODE_BADOUTOFMEMORY)
        return res;
    UA_LOG_WARNING(server->config.logging, UA_LOGCATEGORY_PUBSUB,
                   "The file does not contain a PubSubConfiguration2DataType (%s)",
                   UA_StatusCode_name(res));
    return UA_STATUSCODE_BADTYPEMISMATCH;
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

UA_StatusCode
UA_Server_writePubSubConfigurationToByteString(UA_Server *server,
                                               UA_ByteString *buffer) {
    if(!server || !buffer)
        return UA_STATUSCODE_BADINVALIDARGUMENT;
    *buffer = UA_BYTESTRING_NULL;

    lockServer(server);

    UA_PubSubManager *psm = getPSM(server);
    if(!psm) {
        unlockServer(server);
        return UA_STATUSCODE_BADINTERNALERROR;
    }

    UA_PubSubConfiguration2DataType config;
    UA_PubSubConfiguration2DataType_init(&config);
    UA_StatusCode res = getConfiguration(psm, &config);
    if(res == UA_STATUSCODE_GOOD) {
        warnSecuredGroups(psm);
        res = encodePubSubConfiguration(server, &config, buffer);
    }
    if(res != UA_STATUSCODE_GOOD)
        UA_LOG_ERROR(psm->logging, UA_LOGCATEGORY_PUBSUB,
                     "Saving PubSub configuration failed with %s", UA_StatusCode_name(res));
    unlockServer(server);
    UA_PubSubConfiguration2DataType_clear(&config);
    return res;
}

#endif /* UA_ENABLE_PUBSUB_FILE_CONFIG */
