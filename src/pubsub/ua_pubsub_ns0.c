/* This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/.
 *
 * Copyright (c) 2017-2025 Fraunhofer IOSB (Author: Andreas Ebner)
 * Copyright (c) 2019-2021 Kalycito Infotech Private Limited
 * Copyright (c) 2020 Yannick Wallerer, Siemens AG
 * Copyright (c) 2020-2022 Thomas Fischer, Siemens AG
 * Copyright (c) 2022 Linutronix GmbH (Author: Muddasir Shakil)
 * Copyright (c) 2025 Fraunhofer IOSB (Author: Julius Pfrommer)
 * Copyright 2025 (c) o6 Automation GmbH (Author: Andreas Ebner)
 * Copyright 2025 (c) o6 Automation GmbH (Author: Julius Pfrommer)
 */

#include "ua_pubsub_internal.h"

#ifdef UA_ENABLE_PUBSUB_INFORMATIONMODEL /* conditional compilation */

static UA_StatusCode
checkMethodArgumentCounts(size_t inputSize, size_t expectedInputSize,
                          size_t outputSize, size_t expectedOutputSize) {
    if(inputSize < expectedInputSize)
        return UA_STATUSCODE_BADARGUMENTSMISSING;
    if(inputSize > expectedInputSize)
        return UA_STATUSCODE_BADTOOMANYARGUMENTS;
    return checkMethodOutputArguments(outputSize, expectedOutputSize);
}

static const struct {
    UA_UInt32 source, target;
} pubSubNs0References[] = {
    {UA_NS0ID_PUBLISHSUBSCRIBE_PUBLISHEDDATASETS, UA_NS0ID_DATASETFOLDERTYPE_ADDDATASETFOLDER},
    {UA_NS0ID_PUBLISHSUBSCRIBE_PUBLISHEDDATASETS, UA_NS0ID_DATASETFOLDERTYPE_ADDPUBLISHEDDATAITEMS},
    {UA_NS0ID_PUBLISHSUBSCRIBE_PUBLISHEDDATASETS, UA_NS0ID_DATASETFOLDERTYPE_REMOVEPUBLISHEDDATASET},
    {UA_NS0ID_PUBLISHSUBSCRIBE_PUBLISHEDDATASETS, UA_NS0ID_DATASETFOLDERTYPE_REMOVEDATASETFOLDER},
    {UA_NS0ID_PUBLISHSUBSCRIBE_STATUS, UA_NS0ID_PUBSUBSTATUSTYPE_ENABLE},
    {UA_NS0ID_PUBLISHSUBSCRIBE_STATUS, UA_NS0ID_PUBSUBSTATUSTYPE_DISABLE},
    {UA_NS0ID_PUBLISHSUBSCRIBE, UA_NS0ID_PUBSUBSTATUSTYPE_ENABLE},
    {UA_NS0ID_PUBLISHSUBSCRIBE, UA_NS0ID_PUBSUBSTATUSTYPE_DISABLE}
};

static UA_StatusCode configurePubSubCallbacks(UA_Server *server, UA_Boolean install);

UA_StatusCode
checkPubSubNodeRemoval(UA_PubSubManager *psm, UA_NodeId id) {
    return checkDeleteNode(psm->drv.server, id, true, &psm->drv);
}

UA_StatusCode
deletePubSubNode(UA_PubSubManager *psm, UA_NodeId id) {
    return deleteNodeWithCurrentSession(psm->drv.server, id, true, &psm->drv);
}

UA_StatusCode
deletePubSubComponentNode(UA_PubSubManager *psm, const UA_PubSubComponentHead *head) {
    if(head->registered)
        return deletePubSubNode(psm, head->identifier);
    if(UA_NodeId_isNull(&head->identifier))
        return UA_STATUSCODE_GOOD;
    return rollbackNode(psm->drv.server, head->identifier, &psm->drv);
}

UA_StatusCode
clearPubSubNodes(UA_PubSubManager *psm) {
    UA_Server *server = psm->drv.server;
    /* DataSetFolders have no runtime component. The type identifies its
     * instances even when a client has moved a folder. */
    UA_NodeId type = UA_NS0ID(DATASETFOLDERTYPE);
    UA_ReferenceTypeSet refs = UA_REFTYPESET(UA_REFERENCETYPEINDEX_HASTYPEDEFINITION);
    UA_ExpandedNodeId *folders = NULL;
    size_t foldersSize = 0;
    UA_StatusCode res =
        browseRecursive(server, 1, &type, UA_BROWSEDIRECTION_INVERSE, &refs,
                        UA_NODECLASS_OBJECT, false, &foldersSize, &folders);
    for(size_t i = 0; i < foldersSize && res == UA_STATUSCODE_GOOD; i++) {
        if(UA_ExpandedNodeId_isLocal(&folders[i]))
            res = deletePubSubNode(psm, folders[i].nodeId);
    }
    UA_Array_delete(folders, foldersSize, &UA_TYPES[UA_TYPES_EXPANDEDNODEID]);
    if(res != UA_STATUSCODE_GOOD)
        return res;
    for(size_t i = 0; i < sizeof(pubSubNs0References) / sizeof(pubSubNs0References[0]); i++) {
        if(psm->ns0References & (1u << i))
            deleteReference(server, UA_NODEID_NUMERIC(0, pubSubNs0References[i].source),
                            UA_NS0ID(HASCOMPONENT), true,
                            UA_EXPANDEDNODEID_NUMERIC(0, pubSubNs0References[i].target), true);
    }
    UA_WITH_NODEOWNER(server, UA_NODEOWNER_SERVER, res = configurePubSubCallbacks(server, false));
    return res;
}

static UA_StatusCode
setPubSubAccessLevel(UA_Server *server, UA_NodeId id, UA_Byte level) {
    return writeAttribute(server, &id, UA_ATTRIBUTEID_ACCESSLEVEL, &level,
                          &UA_TYPES[UA_TYPES_BYTE], UA_WRITE_SERVER_PROPERTY);
}

static UA_StatusCode
writePubSubNs0VariableArray(UA_Server *server, const UA_NodeId id, void *v,
                            size_t length, const UA_DataType *type) {
    UA_LOCK_ASSERT(&server->serviceMutex);
    UA_Variant var;
    UA_Variant_init(&var);
    UA_Variant_setArray(&var, v, length, type);
    return writeServerProperty(server, id, &var);
}

static UA_NodeId
findSingleChildNode(UA_Server *server, UA_QualifiedName targetName,
                    UA_NodeId referenceTypeId, UA_NodeId startingNode) {
    UA_NodeId target = UA_NODEID_NULL;
    browseSingleTarget(server, startingNode, referenceTypeId, targetName, &target);
    return target;
}

static UA_Boolean
isDirectlyReferencedBy(UA_Server *server, const UA_NodeId *parentId,
                       const UA_NodeId *childId, UA_UInt32 referenceType) {
    UA_BrowseDescription bd;
    UA_BrowseDescription_init(&bd);
    bd.nodeId = *parentId;
    bd.browseDirection = UA_BROWSEDIRECTION_FORWARD;
    bd.referenceTypeId = UA_NODEID_NUMERIC(0, referenceType);
    bd.includeSubtypes = false;

    UA_BrowseResult br = browse(server, 0, &bd);
    UA_Boolean found = false;
    if(br.statusCode == UA_STATUSCODE_GOOD) {
        for(size_t i = 0; i < br.referencesSize; i++) {
            if(UA_ExpandedNodeId_isLocal(&br.references[i].nodeId) &&
               UA_NodeId_equal(&br.references[i].nodeId.nodeId, childId)) {
                found = true;
                break;
            }
        }
    }
    UA_BrowseResult_clear(&br);
    return found;
}

static UA_BrowseResult
browsePubSubParent(UA_Server *server, const UA_NodeId *id, UA_UInt32 resultMask) {
    UA_BrowseDescription bd;
    UA_BrowseDescription_init(&bd);
    bd.nodeId = *id;
    bd.browseDirection = UA_BROWSEDIRECTION_INVERSE;
    bd.referenceTypeId = UA_NS0ID(HASCOMPONENT);
    bd.nodeClassMask = UA_NODECLASS_OBJECT;
    bd.resultMask = resultMask;
    return browse(server, 0, &bd);
}

/* Resolve the parent while the BrowseResult still owns the NodeId. A NULL
 * component on success denotes the PublishSubscribe manager itself. */
static UA_StatusCode
findPubSubComponentFromStatus(UA_Server *server, const UA_NodeId *id,
                              UA_PubSubComponentHead **component) {
    UA_PubSubManager *psm = getPSM(server);
    if(!psm)
        return UA_STATUSCODE_BADINTERNALERROR;
    *component = NULL;
    UA_NodeId status = UA_NS0ID(PUBLISHSUBSCRIBE_STATUS);
    UA_NodeId root = UA_NS0ID(PUBLISHSUBSCRIBE);
    if(UA_NodeId_equal(id, &status) || UA_NodeId_equal(id, &root))
        return UA_STATUSCODE_GOOD;

    UA_BrowseResult br = browsePubSubParent(server, id, UA_BROWSERESULTMASK_TYPEDEFINITION);
    if(br.statusCode != UA_STATUSCODE_GOOD || br.referencesSize == 0 ||
       !UA_ExpandedNodeId_isLocal(&br.references[0].nodeId)) {
        UA_BrowseResult_clear(&br);
        return UA_STATUSCODE_BADNOTFOUND;
    }

    const UA_ReferenceDescription *ref = &br.references[0];
    UA_NodeId rootType = UA_NS0ID(PUBLISHSUBSCRIBETYPE);
    if(UA_NodeId_equal(&ref->nodeId.nodeId, &root) ||
       UA_NodeId_equal(&ref->typeDefinition.nodeId, &rootType)) {
        UA_BrowseResult_clear(&br);
        return UA_STATUSCODE_GOOD;
    }

    /* Distinguish unsupported types from missing components. */
    static const UA_UInt32 types[] = { /* UA_PubSubComponentType order */
        UA_NS0ID_PUBSUBCONNECTIONTYPE, UA_NS0ID_WRITERGROUPTYPE,
        UA_NS0ID_DATASETWRITERTYPE, UA_NS0ID_READERGROUPTYPE, UA_NS0ID_DATASETREADERTYPE
    };
    UA_StatusCode res = UA_STATUSCODE_BADNOTSUPPORTED;
    for(size_t i = 0; i < sizeof(types) / sizeof(types[0]); i++) {
        UA_NodeId type = UA_NODEID_NUMERIC(0, types[i]);
        if(!UA_NodeId_equal(&ref->typeDefinition.nodeId, &type))
            continue;
        *component = UA_PubSubComponent_findByType(psm, ref->nodeId.nodeId,
                                                   (UA_PubSubComponentType)i);
        res = *component ? UA_STATUSCODE_GOOD : UA_STATUSCODE_BADNOTFOUND;
        break;
    }
    UA_BrowseResult_clear(&br);
    return res;
}

static UA_StatusCode
pubSubStateVariableDataSourceRead(UA_Server *server, const UA_NodeId *sessionId, void *sessionContext,
                                  const UA_NodeId *nodeid, void *context, UA_Boolean includeSourceTimeStamp,
                                  const UA_NumericRange *range, UA_DataValue *value) {
    UA_LOCK_ASSERT(&server->serviceMutex);

    UA_BrowseResult br = browsePubSubParent(server, nodeid, UA_BROWSERESULTMASK_NONE);
    UA_PubSubComponentHead *head = NULL;
    UA_StatusCode res = UA_STATUSCODE_BADINTERNALERROR;
    if(br.statusCode == UA_STATUSCODE_GOOD && br.referencesSize > 0 &&
       UA_ExpandedNodeId_isLocal(&br.references[0].nodeId))
        res = findPubSubComponentFromStatus(server, &br.references[0].nodeId.nodeId, &head);
    UA_BrowseResult_clear(&br);
    if(res != UA_STATUSCODE_GOOD)
        return res;

    UA_PubSubState state = head ? head->state : UA_PubSubManager_getPubSubState(getPSM(server));
    value->hasValue = true;
    return UA_Variant_setScalarCopy(&value->value, &state, &UA_TYPES[UA_TYPES_PUBSUBSTATE]);
}

static UA_StatusCode
setPubSubObjectEnabled(UA_Server *server, const UA_NodeId *objectId,
                       UA_Boolean enabled) {
    UA_LOCK_ASSERT(&server->serviceMutex);

    UA_PubSubComponentHead *head;
    UA_StatusCode res = findPubSubComponentFromStatus(server, objectId, &head);
    if(res != UA_STATUSCODE_GOOD)
        return res;

    UA_PubSubManager *psm = getPSM(server);
    if(!head) {
        if(enabled != (psm->drv.state == UA_LIFECYCLESTATE_STOPPED))
            return UA_STATUSCODE_BADINVALIDSTATE;
        return UA_PubSubManager_setEnabled(psm, enabled);
    }

    /* The information-model method is intentionally not idempotent. */
    if(enabled != (head->state == UA_PUBSUBSTATE_DISABLED))
        return UA_STATUSCODE_BADINVALIDSTATE;
    return UA_PubSubComponent_setEnabled(psm, head, enabled);
}

static UA_StatusCode
enablePubSubObjectAction(UA_Server *server, const UA_NodeId *sessionId, void *sessionContext,
                         const UA_NodeId *methodId, void *methodContext,
                         const UA_NodeId *objectId, void *objectContext,
                         size_t inputSize, const UA_Variant *input,
                         size_t outputSize, UA_Variant *output) {
    return setPubSubObjectEnabled(server, objectId, true);
}

static UA_StatusCode
disablePubSubObjectAction(UA_Server *server, const UA_NodeId *sessionId, void *sessionContext,
                          const UA_NodeId *methodId, void *methodContext,
                          const UA_NodeId *objectId, void *objectContext,
                          size_t inputSize, const UA_Variant *input,
                          size_t outputSize, UA_Variant *output) {
    return setPubSubObjectEnabled(server, objectId, false);
}

/* Property callbacks keep only their NS0 field id in the node context. Resolve
 * the component through the property parent (and the settings object, if any). */
typedef struct {
    UA_PubSubManager *psm;
    UA_UInt32 field;
    UA_PubSubComponentHead *component;
    UA_Boolean ambiguous;
} PropertyLookup;

static UA_PubSubComponentHead *
componentForField(PropertyLookup *lookup, UA_NodeId id) {
    UA_PubSubComponentType type;
    switch(lookup->field) {
    case UA_NS0ID_PUBSUBCONNECTIONTYPE_PUBLISHERID:
        type = UA_PUBSUBCOMPONENT_CONNECTION;
        break;
    case UA_NS0ID_DATASETREADERTYPE_DATASETMETADATA:
    case UA_NS0ID_DATASETREADERTYPE_PUBLISHERID:
        type = UA_PUBSUBCOMPONENT_DATASETREADER;
        break;
    case UA_NS0ID_WRITERGROUPTYPE_PUBLISHINGINTERVAL:
    case UA_NS0ID_UADPWRITERGROUPMESSAGETYPE_NETWORKMESSAGECONTENTMASK:
    case UA_NS0ID_UADPWRITERGROUPMESSAGETYPE_GROUPVERSION:
        type = UA_PUBSUBCOMPONENT_WRITERGROUP;
        break;
    case UA_NS0ID_DATASETWRITERTYPE_DATASETWRITERID:
        type = UA_PUBSUBCOMPONENT_DATASETWRITER;
        break;
    case UA_NS0ID_PUBLISHEDDATAITEMSTYPE_PUBLISHEDDATA:
    case UA_NS0ID_PUBLISHEDDATASETTYPE_DATASETMETADATA:
    case UA_NS0ID_PUBLISHEDDATASETTYPE_CONFIGURATIONVERSION:
        return (UA_PubSubComponentHead*)UA_PublishedDataSet_find(lookup->psm, id);
    case UA_NS0ID_TARGETVARIABLESTYPE_TARGETVARIABLES:
    case UA_NS0ID_STANDALONESUBSCRIBEDDATASETTYPE_ISCONNECTED:
    case UA_NS0ID_STANDALONESUBSCRIBEDDATASETTYPE_DATASETMETADATA:
        return (UA_PubSubComponentHead*)UA_SubscribedDataSet_find(lookup->psm, id);
    default:
        return NULL;
    }
    return UA_PubSubComponent_findByType(lookup->psm, id, type);
}

static void
findPropertyParent(PropertyLookup *lookup, const UA_NodeId *id, UA_Byte reference);

static void *
findPropertyParentTarget(void *context, UA_ReferenceTarget *target) {
    if(!UA_NodePointer_isLocal(target->targetId))
        return NULL;
    PropertyLookup *lookup = (PropertyLookup*)context;
    UA_NodeId id = UA_NodePointer_toNodeId(target->targetId);
    UA_PubSubComponentHead *component = componentForField(lookup, id);
    if(component) {
        if(lookup->component && lookup->component != component)
            lookup->ambiguous = true;
        lookup->component = component;
    }
    return lookup->ambiguous ? lookup : NULL;
}

static void *
findSettingsParent(void *context, UA_ReferenceTarget *target) {
    if(!UA_NodePointer_isLocal(target->targetId))
        return NULL;
    PropertyLookup *lookup = (PropertyLookup*)context;
    UA_NodeId id = UA_NodePointer_toNodeId(target->targetId);
    findPropertyParent(lookup, &id, UA_REFERENCETYPEINDEX_HASCOMPONENT);
    return lookup->ambiguous ? lookup : NULL;
}

static void
findPropertyParent(PropertyLookup *lookup, const UA_NodeId *id, UA_Byte reference) {
    UA_Server *server = lookup->psm->drv.server;
    const UA_Node *node = UA_NODESTORE_GET_SELECTIVE(server, id, 0, UA_REFTYPESET(reference),
                                                     UA_BROWSEDIRECTION_INVERSE);
    if(!node)
        return;
    if(nodeOwnerPointer(server, node->head.ownerIndex) == &lookup->psm->drv) {
        for(size_t i = 0; i < node->head.referencesSize; i++) {
            UA_NodeReferenceKind *rk = &node->head.references[i];
            if(!rk->isInverse || rk->referenceTypeIndex != reference)
                continue;
            UA_Boolean nested = reference == UA_REFERENCETYPEINDEX_HASPROPERTY &&
                (lookup->field == UA_NS0ID_TARGETVARIABLESTYPE_TARGETVARIABLES ||
                 lookup->field == UA_NS0ID_UADPWRITERGROUPMESSAGETYPE_NETWORKMESSAGECONTENTMASK ||
                 lookup->field == UA_NS0ID_UADPWRITERGROUPMESSAGETYPE_GROUPVERSION);
            UA_NodeReferenceKind_iterate(rk, nested ? findSettingsParent : findPropertyParentTarget, lookup);
            break;
        }
    }
    UA_NODESTORE_RELEASE(server, node);
}

static UA_PubSubComponentHead *
propertyComponent(UA_Server *server, const UA_NodeId *id, UA_UInt32 field) {
    UA_PubSubManager *psm = getPSM(server);
    if(!psm)
        return NULL;
    PropertyLookup lookup = {psm, field, NULL, false};
    findPropertyParent(&lookup, id, UA_REFERENCETYPEINDEX_HASPROPERTY);
    return lookup.ambiguous ? NULL : lookup.component;
}

static UA_StatusCode
ReadCallback(UA_Server *server, const UA_NodeId *sessionId, void *sessionContext,
             const UA_NodeId *nodeid, void *context, UA_Boolean includeSourceTimeStamp,
             const UA_NumericRange *range, UA_DataValue *value) {
    UA_LOCK_ASSERT(&server->serviceMutex);

    UA_UInt32 fieldId = (UA_UInt32)(uintptr_t)context;
    UA_PubSubComponentHead *component = propertyComponent(server, nodeid, fieldId);
    if(!component)
        return UA_STATUSCODE_BADNOTFOUND;
    value->hasValue = true;
    switch(fieldId) {
    case UA_NS0ID_PUBSUBCONNECTIONTYPE_PUBLISHERID:
    case UA_NS0ID_DATASETREADERTYPE_PUBLISHERID: {
        const UA_PublisherId *id = fieldId == UA_NS0ID_PUBSUBCONNECTIONTYPE_PUBLISHERID ?
            &((UA_PubSubConnection*)component)->config.publisherId :
            &((UA_DataSetReader*)component)->config.publisherId;
        UA_Variant tmp;
        UA_PublisherId_toVariant(id, &tmp);
        return UA_Variant_copy(&tmp, &value->value);
    }
    case UA_NS0ID_DATASETREADERTYPE_DATASETMETADATA:
        return UA_Variant_setScalarCopy(&value->value, &((UA_DataSetReader*)component)->config.dataSetMetaData,
                                        &UA_TYPES[UA_TYPES_DATASETMETADATATYPE]);
    case UA_NS0ID_WRITERGROUPTYPE_PUBLISHINGINTERVAL:
        return UA_Variant_setScalarCopy(&value->value, &((UA_WriterGroup*)component)->config.publishingInterval,
                                        &UA_TYPES[UA_TYPES_DURATION]);
    case UA_NS0ID_DATASETWRITERTYPE_DATASETWRITERID:
        return UA_Variant_setScalarCopy(&value->value, &((UA_DataSetWriter*)component)->config.dataSetWriterId,
                                        &UA_TYPES[UA_TYPES_UINT16]);
    case UA_NS0ID_PUBLISHEDDATAITEMSTYPE_PUBLISHEDDATA: {
        UA_PublishedDataSet *pds = (UA_PublishedDataSet*)component;
        UA_PublishedVariableDataType *vars = (UA_PublishedVariableDataType*)
            UA_Array_new(pds->fieldSize, &UA_TYPES[UA_TYPES_PUBLISHEDVARIABLEDATATYPE]);
        if(!vars)
            return UA_STATUSCODE_BADOUTOFMEMORY;
        size_t i = 0;
        UA_DataSetField *field;
        TAILQ_FOREACH(field, &pds->fields, listEntry) {
            vars[i].attributeId = UA_ATTRIBUTEID_VALUE;
            UA_StatusCode res = UA_NodeId_copy(&field->config.field.variable.publishParameters.publishedVariable,
                                               &vars[i].publishedVariable);
            if(res != UA_STATUSCODE_GOOD) {
                UA_Array_delete(vars, pds->fieldSize, &UA_TYPES[UA_TYPES_PUBLISHEDVARIABLEDATATYPE]);
                return res;
            }
            i++;
        }
        UA_Variant_setArray(&value->value, vars, pds->fieldSize, &UA_TYPES[UA_TYPES_PUBLISHEDVARIABLEDATATYPE]);
        return UA_STATUSCODE_GOOD;
    }
    case UA_NS0ID_PUBLISHEDDATASETTYPE_DATASETMETADATA:
        return UA_Variant_setScalarCopy(&value->value, &((UA_PublishedDataSet*)component)->dataSetMetaData,
                                        &UA_TYPES[UA_TYPES_DATASETMETADATATYPE]);
    case UA_NS0ID_PUBLISHEDDATASETTYPE_CONFIGURATIONVERSION:
        return UA_Variant_setScalarCopy(&value->value,
            &((UA_PublishedDataSet*)component)->dataSetMetaData.configurationVersion,
            &UA_TYPES[UA_TYPES_CONFIGURATIONVERSIONDATATYPE]);
    case UA_NS0ID_TARGETVARIABLESTYPE_TARGETVARIABLES: {
        UA_SubscribedDataSet *sds = (UA_SubscribedDataSet*)component;
        return UA_Variant_setArrayCopy(&value->value,
            sds->config.subscribedDataSet.target.targetVariables,
            sds->config.subscribedDataSet.target.targetVariablesSize,
            &UA_TYPES[UA_TYPES_FIELDTARGETDATATYPE]);
    }
    case UA_NS0ID_STANDALONESUBSCRIBEDDATASETTYPE_ISCONNECTED: {
        UA_Boolean connected = ((UA_SubscribedDataSet*)component)->connectedReader != NULL;
        return UA_Variant_setScalarCopy(&value->value, &connected, &UA_TYPES[UA_TYPES_BOOLEAN]);
    }
    case UA_NS0ID_STANDALONESUBSCRIBEDDATASETTYPE_DATASETMETADATA:
        return UA_Variant_setScalarCopy(&value->value, &((UA_SubscribedDataSet*)component)->config.dataSetMetaData,
                                        &UA_TYPES[UA_TYPES_DATASETMETADATATYPE]);
    default: break;
    }

    UA_LOG_WARNING(server->config.logging, UA_LOGCATEGORY_SERVER,
                   "Read error! Unknown property");
    return UA_STATUSCODE_BADINTERNALERROR;
}

static UA_StatusCode
WriteCallback(UA_Server *server, const UA_NodeId *sessionId, void *sessionContext,
              const UA_NodeId *nodeId, void *nodeContext,
              const UA_NumericRange *range, const UA_DataValue *data) {
    UA_LOCK_ASSERT(&server->serviceMutex);

    UA_UInt32 field = (UA_UInt32)(uintptr_t)nodeContext;
    if(field != UA_NS0ID_WRITERGROUPTYPE_PUBLISHINGINTERVAL)
        return UA_STATUSCODE_BADNOTWRITABLE;
    UA_WriterGroup *writerGroup = (UA_WriterGroup*)propertyComponent(server, nodeId, field);
    if(!writerGroup)
        return UA_STATUSCODE_BADNOTFOUND;
    UA_PubSubManager *psm = getPSM(server);
    if(writerGroup->head.deleteFlag)
        return UA_STATUSCODE_BADINVALIDSTATE;
    if(!UA_Variant_hasScalarType(&data->value, &UA_TYPES[UA_TYPES_DURATION]) &&
       !UA_Variant_hasScalarType(&data->value, &UA_TYPES[UA_TYPES_DOUBLE]))
        return UA_STATUSCODE_BADTYPEMISMATCH;
    UA_Duration interval = *((UA_Duration *) data->value.data);
    if(interval <= 0.0)
        return UA_STATUSCODE_BADOUTOFRANGE;

    /* Apply the interval and reschedule publishing if the group is
     * running. */
    writerGroup->config.publishingInterval = interval;
    if(writerGroup->head.state == UA_PUBSUBSTATE_OPERATIONAL) {
        UA_WriterGroup_removePublishCallback(psm, writerGroup);
        UA_WriterGroup_addPublishCallback(psm, writerGroup);
    }
    return UA_STATUSCODE_GOOD;
}

static UA_StatusCode
setPubSubPropertySource(UA_Server *server, UA_NodeId node, UA_UInt32 field, UA_Boolean writable) {
    UA_CallbackValueSource source = {ReadCallback, writable ? WriteCallback : NULL};
    return setVariableNode_callbackValueSourceEx(server, node, source,
                                                 (void*)(uintptr_t)field, true);
}

static UA_StatusCode
addPubSubConnectionConfig(UA_Server *server, UA_PubSubConnectionDataType *pubsubConnection,
                          UA_NodeId *connectionId) {
    UA_LOCK_ASSERT(&server->serviceMutex);

    UA_PubSubManager *psm = getPSM(server);
    if(!psm)
        return UA_STATUSCODE_BADINTERNALERROR;

    UA_StatusCode retVal = UA_STATUSCODE_GOOD;
    UA_NetworkAddressUrlDataType networkAddressUrl;
    memset(&networkAddressUrl, 0, sizeof(networkAddressUrl));
    UA_ExtensionObject *eo = &pubsubConnection->address;
    if((eo->encoding == UA_EXTENSIONOBJECT_DECODED ||
        eo->encoding == UA_EXTENSIONOBJECT_DECODED_NODELETE) &&
       eo->content.decoded.type == &UA_TYPES[UA_TYPES_NETWORKADDRESSURLDATATYPE]) {
        void *data = eo->content.decoded.data;
        retVal =
            UA_NetworkAddressUrlDataType_copy((UA_NetworkAddressUrlDataType *)data,
                                              &networkAddressUrl);
        if(retVal != UA_STATUSCODE_GOOD)
            return retVal;
    }

    UA_PubSubConnectionConfig connectionConfig;
    memset(&connectionConfig, 0, sizeof(UA_PubSubConnectionConfig));
    connectionConfig.transportProfileUri = pubsubConnection->transportProfileUri;
    connectionConfig.name = pubsubConnection->name;
    UA_Variant_setScalar(&connectionConfig.address, &networkAddressUrl,
                         &UA_TYPES[UA_TYPES_NETWORKADDRESSURLDATATYPE]);

    retVal = UA_PublisherId_fromVariant(&connectionConfig.publisherId,
                                        &pubsubConnection->publisherId);
    if(retVal != UA_STATUSCODE_GOOD) {
        UA_NetworkAddressUrlDataType_clear(&networkAddressUrl);
        return retVal;
    }

    retVal = UA_Server_addPubSubConnection(server, &connectionConfig, connectionId);
    UA_PublisherId_clear(&connectionConfig.publisherId);
    UA_NetworkAddressUrlDataType_clear(&networkAddressUrl);
    return retVal;
}

/**
 * **WriterGroup handling**
 *
 * The WriterGroup (WG) is part of the connection and contains the primary
 * configuration parameters for the message creation. */
static UA_StatusCode
addWriterGroupConfig(UA_Server *server, UA_NodeId connectionId,
                     UA_WriterGroupDataType *writerGroup, UA_NodeId *writerGroupId){
    UA_LOCK_ASSERT(&server->serviceMutex);

    UA_PubSubManager *psm = getPSM(server);
    if(!psm)
        return UA_STATUSCODE_BADINTERNALERROR;

    /* The native create operation owns a deep copy of this borrowed
     * configuration. Passing the complete ExtensionObjects preserves newer
     * transport types and their nested address/QoS settings. */
    UA_WriterGroupConfig config;
    memset(&config, 0, sizeof(config));
    config.name = writerGroup->name;
    config.publishingInterval = writerGroup->publishingInterval;
    config.writerGroupId = writerGroup->writerGroupId;
    config.priority = writerGroup->priority;
    config.securityMode = writerGroup->securityMode;
    config.securityGroupId = writerGroup->securityGroupId;
    config.groupProperties.map = writerGroup->groupProperties;
    config.groupProperties.mapSize = writerGroup->groupPropertiesSize;
    config.messageSettings = writerGroup->messageSettings;
    config.transportSettings = writerGroup->transportSettings;

    if(UA_ExtensionObject_hasDecodedType(
           &config.messageSettings,
           &UA_TYPES[UA_TYPES_JSONWRITERGROUPMESSAGEDATATYPE])) {
        config.encodingMimeType = UA_PUBSUB_ENCODING_JSON;
        if(!UA_ExtensionObject_hasDecodedType(
               &config.transportSettings,
               &UA_TYPES[UA_TYPES_BROKERWRITERGROUPTRANSPORTDATATYPE]))
            return UA_STATUSCODE_BADCONFIGURATIONERROR;
    } else if(config.messageSettings.encoding == UA_EXTENSIONOBJECT_ENCODED_NOBODY ||
              UA_ExtensionObject_hasDecodedType(
                  &config.messageSettings,
                  &UA_TYPES[UA_TYPES_UADPWRITERGROUPMESSAGEDATATYPE])) {
        config.encodingMimeType = UA_PUBSUB_ENCODING_UADP;
    } else {
        return UA_STATUSCODE_BADTYPEMISMATCH;
    }

    return UA_Server_addWriterGroup(server, connectionId, &config, writerGroupId);
}

/**
 * **DataSetWriter handling**
 *
 * A DataSetWriter (DSW) is the glue between the WG and the PDS. The DSW is
 * linked to exactly one PDS and contains additional informations for the
 * message generation. */
static UA_StatusCode
addDataSetWriterConfig(UA_Server *server, const UA_NodeId *writerGroupId,
                       UA_DataSetWriterDataType *dataSetWriter,
                       UA_NodeId *dataSetWriterId) {
    UA_LOCK_ASSERT(&server->serviceMutex);

    UA_PubSubManager *psm = getPSM(server);
    if(!psm)
        return UA_STATUSCODE_BADINTERNALERROR;

    UA_NodeId publishedDataSetId = UA_NODEID_NULL;
    if(dataSetWriter->dataSetName.length > 0) {
        UA_PublishedDataSet *tmpPDS;
        TAILQ_FOREACH(tmpPDS, &psm->publishedDataSets, listEntry) {
            if(UA_String_equal(&dataSetWriter->dataSetName, &tmpPDS->config.name)) {
                publishedDataSetId = tmpPDS->head.identifier;
                break;
            }
        }
        if(UA_NodeId_isNull(&publishedDataSetId))
            return UA_STATUSCODE_BADPARENTNODEIDINVALID;
    }

    /* We need now a DataSetWriter within the WriterGroup. This means we must
     * create a new DataSetWriterConfig and add call the addWriterGroup function. */
    UA_DataSetWriterConfig dataSetWriterConfig;
    memset(&dataSetWriterConfig, 0, sizeof(UA_DataSetWriterConfig));
    dataSetWriterConfig.name = dataSetWriter->name;
    dataSetWriterConfig.dataSetWriterId = dataSetWriter->dataSetWriterId;
    dataSetWriterConfig.keyFrameCount = dataSetWriter->keyFrameCount;
    dataSetWriterConfig.dataSetFieldContentMask =  dataSetWriter->dataSetFieldContentMask;
    return UA_Server_addDataSetWriter(server, *writerGroupId, publishedDataSetId,
                                   &dataSetWriterConfig, dataSetWriterId);
}

/**
 * **ReaderGroup**
 *
 * ReaderGroup is used to group a list of DataSetReaders. All ReaderGroups are
 * created within a PubSubConnection and automatically deleted if the connection
 * is removed. All network message related filters are only available in the DataSetReader. */
/* Add ReaderGroup to the created connection */
static UA_StatusCode
addReaderGroupConfig(UA_Server *server, UA_NodeId connectionId,
                     UA_ReaderGroupDataType *readerGroup,
                     UA_NodeId *readerGroupId) {
    UA_LOCK_ASSERT(&server->serviceMutex);

    UA_PubSubManager *psm = getPSM(server);
    if(!psm)
        return UA_STATUSCODE_BADINTERNALERROR;

    UA_ReaderGroupConfig readerGroupConfig;
    memset(&readerGroupConfig, 0, sizeof(UA_ReaderGroupConfig));
    UA_StatusCode retVal = UA_String_copy(&readerGroup->name,
                                          &readerGroupConfig.name);
    retVal |= UA_String_copy(&readerGroup->securityGroupId,
                             &readerGroupConfig.securityGroupId);
    retVal |= UA_ExtensionObject_copy(&readerGroup->transportSettings,
                                      &readerGroupConfig.transportSettings);
    readerGroupConfig.securityMode = readerGroup->securityMode;
    readerGroupConfig.groupProperties.map = readerGroup->groupProperties;
    readerGroupConfig.groupProperties.mapSize = readerGroup->groupPropertiesSize;
    if(readerGroup->dataSetReadersSize > 0) {
        UA_ExtensionObject *settings =
            &readerGroup->dataSetReaders[0].messageSettings;
        if(settings->encoding == UA_EXTENSIONOBJECT_DECODED &&
           settings->content.decoded.type ==
               &UA_TYPES[UA_TYPES_JSONDATASETREADERMESSAGEDATATYPE])
            readerGroupConfig.encodingMimeType = UA_PUBSUB_ENCODING_JSON;
    }
    if(retVal == UA_STATUSCODE_GOOD)
        retVal = UA_Server_addReaderGroup(server, connectionId,
                                       &readerGroupConfig, readerGroupId);
    readerGroupConfig.groupProperties = UA_KEYVALUEMAP_NULL;
    UA_ReaderGroupConfig_clear(&readerGroupConfig);
    return retVal;
}

/**
 * **SubscribedDataSet**
 *
 * Set SubscribedDataSet type to TargetVariables data type.
 * Add subscribedvariables to the DataSetReader */
static UA_StatusCode
addSubscribedVariables(UA_Server *server, UA_NodeId dataSetReaderId,
                       UA_DataSetReaderDataType *dataSetReader,
                       UA_DataSetMetaDataType *pMetaData) {
    UA_LOCK_ASSERT(&server->serviceMutex);

    UA_PubSubManager *psm = getPSM(server);
    if(!psm)
        return UA_STATUSCODE_BADINTERNALERROR;

    UA_ExtensionObject *eoTargetVar = &dataSetReader->subscribedDataSet;
    if(eoTargetVar->encoding == UA_EXTENSIONOBJECT_ENCODED_NOBODY)
        return UA_STATUSCODE_GOOD;
    if(!UA_ExtensionObject_hasDecodedType(
           eoTargetVar, &UA_TYPES[UA_TYPES_TARGETVARIABLESDATATYPE]))
        return UA_STATUSCODE_BADTYPEMISMATCH;

    const UA_TargetVariablesDataType *targetVars =
        (UA_TargetVariablesDataType*)eoTargetVar->content.decoded.data;

    /* Validate the mapping before creating the folder. Otherwise an invalid
     * request leaves an orphan object in the AddressSpace. */
    if(targetVars->targetVariablesSize > pMetaData->fieldsSize) {
        UA_LOG_ERROR(server->config.logging, UA_LOGCATEGORY_SERVER,
                     "AddSubscribedVariables: targetVariablesSize (%u) exceeds "
                     "DataSetMetaData fieldsSize (%u)",
                     (unsigned)targetVars->targetVariablesSize,
                     (unsigned)pMetaData->fieldsSize);
        return UA_STATUSCODE_BADINVALIDARGUMENT;
    }

    UA_DataSetReader *dsr = UA_DataSetReader_find(psm, dataSetReaderId);
    if(!dsr)
        return UA_STATUSCODE_BADINTERNALERROR;

    UA_NodeId folderId;
    UA_String folderName = pMetaData->name;
    UA_ObjectAttributes oAttr = UA_ObjectAttributes_default;
    UA_QualifiedName folderBrowseName;
    if(folderName.length > 0) {
        oAttr.displayName.locale = UA_STRING("");
        oAttr.displayName.text = folderName;
        folderBrowseName.namespaceIndex = 1;
        folderBrowseName.name = folderName;
    } else {
        oAttr.displayName = UA_LOCALIZEDTEXT("", "Subscribed Variables");
        folderBrowseName = UA_QUALIFIEDNAME(1, "Subscribed Variables");
    }

    UA_StatusCode res = addNode(server, UA_NODECLASS_OBJECT, UA_NODEID_NULL,
                                UA_NS0ID(OBJECTSFOLDER), UA_NS0ID(ORGANIZES),
                                folderBrowseName, UA_NS0ID(BASEOBJECTTYPE),
                                &oAttr, &UA_TYPES[UA_TYPES_OBJECTATTRIBUTES],
                                NULL, &folderId);
    if(res != UA_STATUSCODE_GOOD)
        return res;

    res = addRef(server, dsr->head.identifier, UA_NS0ID(HASCOMPONENT), folderId, true);
    if(res != UA_STATUSCODE_GOOD) {
        deletePubSubNode(psm, folderId);
        return res;
    }

    /* The SubscribedDataSet option TargetVariables defines a list of Variable
     * mappings between received DataSet fields and target Variables in the
     * Subscriber AddressSpace. The values subscribed from the Publisher are
     * updated in the value field of these variables */

    /* Add variable for the fields. */
    for(size_t i = 0; i < targetVars->targetVariablesSize; i++) {
        /* Existing FE inputs are mappings, not requests to create new nodes.
         * Re-adding them overwrites the target NodeId output on failure. */
        const UA_Node *existing = UA_NODESTORE_GET(
            server, &targetVars->targetVariables[i].targetNodeId);
        if(existing) {
            UA_Boolean isVariable = existing->head.nodeClass == UA_NODECLASS_VARIABLE;
            UA_NODESTORE_RELEASE(server, existing);
            if(!isVariable) {
                res = UA_STATUSCODE_BADNODECLASSINVALID;
                break;
            }
            UA_TargetVariablesDataType mapping = {1, &targetVars->targetVariables[i]};
            res = checkTargetVariables(server, &mapping);
            if(res != UA_STATUSCODE_GOOD)
                break;
            continue;
        }
        UA_VariableAttributes vAttr = UA_VariableAttributes_default;
        vAttr.description = pMetaData->fields[i].description;
        vAttr.displayName.locale = UA_STRING("");
        vAttr.displayName.text = pMetaData->fields[i].name;
        vAttr.dataType = pMetaData->fields[i].dataType;
        vAttr.valueRank = pMetaData->fields[i].valueRank;
        vAttr.arrayDimensionsSize = pMetaData->fields[i].arrayDimensionsSize;
        vAttr.arrayDimensions = pMetaData->fields[i].arrayDimensions;
        UA_QualifiedName varname = {1, pMetaData->fields[i].name};
        res = addNode(server, UA_NODECLASS_VARIABLE,
                      targetVars->targetVariables[i].targetNodeId, folderId,
                      UA_NS0ID(HASCOMPONENT), varname,
                      UA_NS0ID(BASEDATAVARIABLETYPE), &vAttr,
                      &UA_TYPES[UA_TYPES_VARIABLEATTRIBUTES], NULL,
                      &targetVars->targetVariables[i].targetNodeId);
        if(res != UA_STATUSCODE_GOOD)
            break;
    }

    /* Set the TargetVariables in the DSR config */
    if(res == UA_STATUSCODE_GOOD)
        res = UA_DataSetReader_copyTargetVariables(getPSM(server), dsr, targetVars);
    if(res != UA_STATUSCODE_GOOD)
        deletePubSubNode(psm, folderId);
    return res;
}

/**
 * **DataSetReader**
 *
 * DataSetReader can receive NetworkMessages with the DataSetMessage
 * of interest sent by the Publisher. DataSetReader provides
 * the configuration necessary to receive and process DataSetMessages
 * on the Subscriber side. DataSetReader must be linked with a
 * SubscribedDataSet and be contained within a ReaderGroup. */
static UA_StatusCode
addDataSetReaderConfig(UA_Server *server, UA_NodeId readerGroupId,
                       UA_DataSetReaderDataType *dataSetReader,
                       UA_NodeId *dataSetReaderId) {
    UA_LOCK_ASSERT(&server->serviceMutex);

    UA_PubSubManager *psm = getPSM(server);
    if(!psm)
        return UA_STATUSCODE_BADINTERNALERROR;

    UA_DataSetReaderConfig readerConfig;
    memset(&readerConfig, 0, sizeof(UA_DataSetReaderConfig));

    UA_StatusCode retVal = UA_String_copy(&dataSetReader->name,
                                          &readerConfig.name);
    retVal |= UA_PublisherId_fromVariant(&readerConfig.publisherId,
                                         &dataSetReader->publisherId);
    readerConfig.writerGroupId = dataSetReader->writerGroupId;
    readerConfig.dataSetWriterId = dataSetReader->dataSetWriterId;
    readerConfig.dataSetFieldContentMask =
        dataSetReader->dataSetFieldContentMask;
    readerConfig.messageReceiveTimeout =
        dataSetReader->messageReceiveTimeout;
    retVal |= UA_ExtensionObject_copy(&dataSetReader->messageSettings,
                                      &readerConfig.messageSettings);
    retVal |= UA_ExtensionObject_copy(&dataSetReader->transportSettings,
                                      &readerConfig.transportSettings);

    /* Copy the complete metadata, including configuration versions, array
     * dimensions and string bounds. */
    retVal |= UA_DataSetMetaDataType_copy(&dataSetReader->dataSetMetaData,
                                          &readerConfig.dataSetMetaData);
    if(retVal != UA_STATUSCODE_GOOD) {
        UA_DataSetReaderConfig_clear(&readerConfig);
        return retVal;
    }

    UA_ExtensionObject *subscribed = &dataSetReader->subscribedDataSet;
    UA_Boolean standalone =
        (subscribed->encoding == UA_EXTENSIONOBJECT_DECODED ||
         subscribed->encoding == UA_EXTENSIONOBJECT_DECODED_NODELETE) &&
        subscribed->content.decoded.type ==
            &UA_TYPES[UA_TYPES_STANDALONESUBSCRIBEDDATASETREFDATATYPE];
    if(standalone) {
        UA_StandaloneSubscribedDataSetRefDataType *ref =
            (UA_StandaloneSubscribedDataSetRefDataType*)subscribed->content.decoded.data;
        retVal = UA_String_copy(&ref->dataSetName,
                                &readerConfig.linkedStandaloneSubscribedDataSetName);
        if(retVal != UA_STATUSCODE_GOOD || UA_String_isEmpty(&ref->dataSetName)) {
            UA_DataSetReaderConfig_clear(&readerConfig);
            return retVal != UA_STATUSCODE_GOOD ? retVal : UA_STATUSCODE_BADINVALIDARGUMENT;
        }
    }

    retVal |= UA_Server_addDataSetReader(server, readerGroupId,
                                      &readerConfig, dataSetReaderId);
    UA_DataSetMetaDataType *pMetaData = &readerConfig.dataSetMetaData;
    if(retVal != UA_STATUSCODE_GOOD) {
        UA_DataSetReaderConfig_clear(&readerConfig);
        return retVal;
    }

    if(!standalone) {
        UA_WITH_PUBSUB_OWNER(server, retVal,
            addSubscribedVariables(server, *dataSetReaderId, dataSetReader, pMetaData));
        if(retVal != UA_STATUSCODE_GOOD) {
            UA_DataSetReader *dsr = UA_DataSetReader_find(psm, *dataSetReaderId);
            if(dsr)
                UA_PubSubComponent_remove(psm, &dsr->head);
        }
    }
    UA_DataSetReaderConfig_clear(&readerConfig);
    return retVal;
}

/*************************************************/
/*            PubSubConnection                   */
/*************************************************/

UA_StatusCode
addPubSubConnectionRepresentation(UA_Server *server, UA_PubSubConnection *connection) {
    if(connection->config.name.length > 512)
        return UA_STATUSCODE_BADOUTOFMEMORY;
    char connectionName[513];
    memcpy(connectionName, connection->config.name.data, connection->config.name.length);
    connectionName[connection->config.name.length] = '\0';

    UA_ObjectAttributes attr = UA_ObjectAttributes_default;
    attr.displayName = UA_LOCALIZEDTEXT("", connectionName);
    UA_StatusCode retVal =
        addNode_begin(server, UA_NODECLASS_OBJECT,
                      UA_NODEID_NUMERIC(1, 0), /* Generate a new id */
                      UA_NS0ID(PUBLISHSUBSCRIBE),
                      UA_NS0ID(HASPUBSUBCONNECTION),
                      UA_QUALIFIEDNAME(0, connectionName),
                      UA_NS0ID(PUBSUBCONNECTIONTYPE),
                      (const UA_NodeAttributes*)&attr,
                      &UA_TYPES[UA_TYPES_OBJECTATTRIBUTES],
                      NULL, &connection->head.identifier);
    if(retVal != UA_STATUSCODE_GOOD)
        return retVal;

    attr.displayName = UA_LOCALIZEDTEXT("", "Address");
    retVal = addNode(server, UA_NODECLASS_OBJECT, UA_NODEID_NUMERIC(1, 0),
                     connection->head.identifier, UA_NS0ID(HASCOMPONENT),
                     UA_QUALIFIEDNAME(0, "Address"), UA_NS0ID(NETWORKADDRESSURLTYPE),
                     &attr, &UA_TYPES[UA_TYPES_OBJECTATTRIBUTES], NULL, NULL);

    if(retVal == UA_STATUSCODE_GOOD)
        retVal = addNode_finish(server, &connection->head.identifier);
    if(retVal != UA_STATUSCODE_GOOD)
        return retVal;

    /* Locate the instantiated address and configuration properties before
     * populating them from the runtime connection. */
    UA_NodeId addressNode =
        findSingleChildNode(server, UA_QUALIFIEDNAME(0, "Address"),
                            UA_NS0ID(HASCOMPONENT), connection->head.identifier);
    UA_NodeId urlNode =
        findSingleChildNode(server, UA_QUALIFIEDNAME(0, "Url"),
                            UA_NS0ID(HASCOMPONENT), addressNode);
    UA_NodeId interfaceNode =
        findSingleChildNode(server, UA_QUALIFIEDNAME(0, "NetworkInterface"),
                            UA_NS0ID(HASCOMPONENT), addressNode);
    UA_NodeId publisherIdNode =
        findSingleChildNode(server, UA_QUALIFIEDNAME(0, "PublisherId"),
                            UA_NS0ID(HASPROPERTY), connection->head.identifier);
    UA_NodeId connectionPropertyNode =
        findSingleChildNode(server, UA_QUALIFIEDNAME(0, "ConnectionProperties"),
                            UA_NS0ID(HASPROPERTY), connection->head.identifier);
    UA_NodeId transportProfileUri =
        findSingleChildNode(server, UA_QUALIFIEDNAME(0, "TransportProfileUri"),
                            UA_NS0ID(HASCOMPONENT), connection->head.identifier);
    UA_NodeId statusIdNode =
        findSingleChildNode(server, UA_QUALIFIEDNAME(0, "Status"),
                            UA_NS0ID(HASCOMPONENT), connection->head.identifier);

    if(UA_NodeId_isNull(&addressNode) || UA_NodeId_isNull(&urlNode) ||
       UA_NodeId_isNull(&interfaceNode) || UA_NodeId_isNull(&publisherIdNode) ||
       UA_NodeId_isNull(&connectionPropertyNode) ||
       UA_NodeId_isNull(&transportProfileUri)) {
        return UA_STATUSCODE_BADNOTFOUND;
    }

    /* Populate the static connection properties and transport address. */
    retVal = writePubSubNs0VariableArray(server, connectionPropertyNode,
                                         connection->config.connectionProperties.map,
                                         connection->config.connectionProperties.mapSize,
                                         &UA_TYPES[UA_TYPES_KEYVALUEPAIR]);
    UA_CHECK_STATUS(retVal, return retVal);

    UA_NetworkAddressUrlDataType *networkAddressUrl=
        ((UA_NetworkAddressUrlDataType*)connection->config.address.data);
    UA_Variant value;
    UA_Variant_init(&value);

    UA_Variant_setScalar(&value, &networkAddressUrl->url, &UA_TYPES[UA_TYPES_STRING]);
    retVal = writeServerProperty(server, urlNode, &value);
    UA_CHECK_STATUS(retVal, return retVal);

    UA_Variant_setScalar(&value, &networkAddressUrl->networkInterface, &UA_TYPES[UA_TYPES_STRING]);
    retVal = writeServerProperty(server, interfaceNode, &value);
    UA_CHECK_STATUS(retVal, return retVal);

    UA_Variant_setScalar(&value, &connection->config.transportProfileUri, &UA_TYPES[UA_TYPES_STRING]);
    retVal = writeServerProperty(server, transportProfileUri, &value);
    UA_CHECK_STATUS(retVal, return retVal);

    /* Bind PublisherId and State to runtime reads so clients see current
     * values. */
    retVal = setPubSubPropertySource(server, publisherIdNode,
                                     UA_NS0ID_PUBSUBCONNECTIONTYPE_PUBLISHERID, false);
    UA_CHECK_STATUS(retVal, return retVal);

    if(!UA_NodeId_isNull(&statusIdNode)) {
        UA_NodeId stateNodeId = findSingleChildNode(server, UA_QUALIFIEDNAME(0, "State"),
                                                   UA_NS0ID(HASCOMPONENT), statusIdNode);
        if(!UA_NodeId_isNull(&stateNodeId)) {
            UA_DataSource stateDataSource;
            stateDataSource.read = pubSubStateVariableDataSourceRead;
            stateDataSource.write = NULL;
            retVal = setVariableNode_callbackValueSourceEx(server, stateNodeId,
                                                           stateDataSource, NULL, true);
            UA_CHECK_STATUS(retVal, return retVal);
        }
    }

    /* Expose connection configuration and state methods when enabled. */
    if(server->config.pubSubConfig.enableInformationModelMethods) {
        retVal = addRef(server, connection->head.identifier, UA_NS0ID(HASCOMPONENT),
                        UA_NS0ID(PUBSUBCONNECTIONTYPE_ADDWRITERGROUP), true);
        UA_CHECK_STATUS(retVal, return retVal);
        retVal = addRef(server, connection->head.identifier, UA_NS0ID(HASCOMPONENT),
                        UA_NS0ID(PUBSUBCONNECTIONTYPE_ADDREADERGROUP), true);
        UA_CHECK_STATUS(retVal, return retVal);
        retVal = addRef(server, connection->head.identifier, UA_NS0ID(HASCOMPONENT),
                        UA_NS0ID(PUBSUBCONNECTIONTYPE_REMOVEGROUP), true);
        UA_CHECK_STATUS(retVal, return retVal);

        if(!UA_NodeId_isNull(&statusIdNode)) {
            retVal = addRef(server, statusIdNode,
                           UA_NS0ID(HASCOMPONENT),
                           UA_NS0ID(PUBSUBSTATUSTYPE_ENABLE), true);
            UA_CHECK_STATUS(retVal, return retVal);
            retVal = addRef(server, statusIdNode,
                           UA_NS0ID(HASCOMPONENT),
                           UA_NS0ID(PUBSUBSTATUSTYPE_DISABLE), true);
            UA_CHECK_STATUS(retVal, return retVal);
        }
    }
    return retVal;
}

static UA_StatusCode
addPubSubConnectionAction(UA_Server *server,
                          const UA_NodeId *sessionId, void *sessionContext,
                          const UA_NodeId *methodId, void *methodContext,
                          const UA_NodeId *objectId, void *objectContext,
                          size_t inputSize, const UA_Variant *input,
                          size_t outputSize, UA_Variant *output) {
    UA_LOCK_ASSERT(&server->serviceMutex);

    UA_StatusCode res = checkMethodArgumentCounts(inputSize, 1, outputSize, 1);
    if(res != UA_STATUSCODE_GOOD)
        return res;
    if(!input || !UA_Variant_hasScalarType(
           &input[0], &UA_TYPES[UA_TYPES_PUBSUBCONNECTIONDATATYPE]))
        return UA_STATUSCODE_BADTYPEMISMATCH;

    UA_PubSubManager *psm = getPSM(server);
    if(!psm)
        return UA_STATUSCODE_BADINTERNALERROR;

    UA_StatusCode retVal = UA_STATUSCODE_GOOD;
    UA_StatusCode rollbackRetVal;
    UA_PubSubConnectionDataType *pubSubConnection =
        (UA_PubSubConnectionDataType *) input[0].data;

    /* Create the connection through the configuration API. */
    UA_NodeId connectionId;
    retVal = addPubSubConnectionConfig(server, pubSubConnection, &connectionId);
    if(retVal != UA_STATUSCODE_GOOD) {
        UA_LOG_ERROR(server->config.logging, UA_LOGCATEGORY_SERVER,
                     "addPubSubConnection failed");
        return retVal;
    }

    for(size_t i = 0; i < pubSubConnection->writerGroupsSize; i++) {
        UA_NodeId writerGroupId;
        UA_WriterGroupDataType *writerGroup = &pubSubConnection->writerGroups[i];
        retVal = addWriterGroupConfig(server, connectionId, writerGroup, &writerGroupId);
        if(retVal != UA_STATUSCODE_GOOD) {
            UA_LOG_ERROR(server->config.logging, UA_LOGCATEGORY_SERVER,
                         "addWriterGroup failed");
            goto rollback;
        }

        for(size_t j = 0; j < writerGroup->dataSetWritersSize; j++) {
            UA_DataSetWriterDataType *dataSetWriter = &writerGroup->dataSetWriters[j];
            retVal = addDataSetWriterConfig(server, &writerGroupId, dataSetWriter, NULL);
            if(retVal != UA_STATUSCODE_GOOD) {
                UA_LOG_ERROR(server->config.logging, UA_LOGCATEGORY_SERVER,
                             "addDataSetWriter failed");
                goto rollback;
            }
        }

        /* TODO: Need to handle the UA_Server_enableWriterGroup based on
         * the status variable in information model */
        UA_WriterGroup *wg = UA_WriterGroup_find(psm, writerGroupId);
        if(!wg)
            continue;
        if(pubSubConnection->enabled) {
            UA_WriterGroup_setPubSubState(psm, wg, UA_PUBSUBSTATE_OPERATIONAL);
        } else {
            UA_WriterGroup_setPubSubState(psm, wg, UA_PUBSUBSTATE_DISABLED);
        }
    }

    for(size_t i = 0; i < pubSubConnection->readerGroupsSize; i++){
        UA_NodeId readerGroupId;
        UA_ReaderGroupDataType *readerGroup = &pubSubConnection->readerGroups[i];
        retVal = addReaderGroupConfig(server, connectionId, readerGroup, &readerGroupId);
        if(retVal != UA_STATUSCODE_GOOD) {
            UA_LOG_ERROR(server->config.logging, UA_LOGCATEGORY_SERVER,
                         "addReaderGroup failed");
            goto rollback;
        }

        for(size_t j = 0; j < readerGroup->dataSetReadersSize; j++) {
            UA_NodeId dataSetReaderId;
            UA_DataSetReaderDataType *dataSetReader = &readerGroup->dataSetReaders[j];
            retVal = addDataSetReaderConfig(server, readerGroupId,
                                            dataSetReader, &dataSetReaderId);
            if(retVal != UA_STATUSCODE_GOOD) {
                UA_LOG_ERROR(server->config.logging, UA_LOGCATEGORY_SERVER,
                             "addDataSetReader failed");
                goto rollback;
            }

        }

        /* TODO: Need to handle the UA_Server_enableReaderGroup based on
         * the status variable in information model */
        UA_ReaderGroup *rg = UA_ReaderGroup_find(psm, readerGroupId);
        if(!rg)
            continue;
        if(pubSubConnection->enabled) {
            UA_ReaderGroup_setPubSubState(psm, rg, UA_PUBSUBSTATE_OPERATIONAL);
        } else {
            UA_ReaderGroup_setPubSubState(psm, rg, UA_PUBSUBSTATE_DISABLED);
        }
    }

    UA_PubSubConnection *connection =
        UA_PubSubConnection_find(psm, connectionId);
    if(!connection) {
        retVal = UA_STATUSCODE_BADINTERNALERROR;
        goto rollback;
    }
    retVal = UA_PubSubConnection_setPubSubState(
        psm, connection, pubSubConnection->enabled ?
        UA_PUBSUBSTATE_OPERATIONAL : UA_PUBSUBSTATE_DISABLED);
    if(retVal != UA_STATUSCODE_GOOD)
        goto rollback;

    /* Set output value */
    retVal = UA_Variant_setScalarCopy(output, &connectionId,
                                      &UA_TYPES[UA_TYPES_NODEID]);
    if(retVal == UA_STATUSCODE_GOOD)
        return retVal;

rollback:
    rollbackRetVal = removePubSubConnection(server, connectionId);
    if(rollbackRetVal != UA_STATUSCODE_GOOD) {
        UA_LOG_ERROR(server->config.logging, UA_LOGCATEGORY_SERVER,
                     "Could not roll back PubSubConnection: %s",
                     UA_StatusCode_name(rollbackRetVal));
    }
    return retVal;
}

static UA_StatusCode
removeConnectionAction(UA_Server *server,
                       const UA_NodeId *sessionId, void *sessionContext,
                       const UA_NodeId *methodId, void *methodContext,
                       const UA_NodeId *objectId, void *objectContext,
                       size_t inputSize, const UA_Variant *input,
                       size_t outputSize, UA_Variant *output){
    UA_StatusCode retVal =
        checkMethodArgumentCounts(inputSize, 1, outputSize, 0);
    if(retVal != UA_STATUSCODE_GOOD)
        return retVal;
    if(!UA_Variant_hasScalarType(&input[0], &UA_TYPES[UA_TYPES_NODEID]))
        return UA_STATUSCODE_BADTYPEMISMATCH;
    UA_NodeId nodeToRemove = *((UA_NodeId *) input[0].data);
    retVal |= removePubSubConnection(server, nodeToRemove);
    if(retVal == UA_STATUSCODE_BADNOTFOUND)
        retVal = UA_STATUSCODE_BADNODEIDUNKNOWN;
    return retVal;
}

/**********************************************/
/*               DataSetReader                */
/**********************************************/

UA_StatusCode
addDataSetReaderRepresentation(UA_Server *server, UA_DataSetReader *dataSetReader){
    UA_LOCK_ASSERT(&server->serviceMutex);

    if(dataSetReader->config.name.length > 512)
        return UA_STATUSCODE_BADCONFIGURATIONERROR;

    char dsrName[513];
    memcpy(dsrName, dataSetReader->config.name.data, dataSetReader->config.name.length);
    dsrName[dataSetReader->config.name.length] = '\0';

    UA_StatusCode retVal = UA_STATUSCODE_GOOD;
    UA_NodeId publisherIdNode, writerGroupIdNode, dataSetwriterIdNode, statusIdNode, stateIdNode;

    UA_ObjectAttributes object_attr = UA_ObjectAttributes_default;
    object_attr.displayName = UA_LOCALIZEDTEXT("", dsrName);
    retVal = addNode(server, UA_NODECLASS_OBJECT, UA_NODEID_NUMERIC(1, 0), /* create an id */
                     dataSetReader->linkedReaderGroup->head.identifier,
                     UA_NODEID_NUMERIC(0, UA_NS0ID_HASDATASETREADER),
                     UA_QUALIFIEDNAME(0, dsrName),
                     UA_NODEID_NUMERIC(0, UA_NS0ID_DATASETREADERTYPE),
                     &object_attr, &UA_TYPES[UA_TYPES_OBJECTATTRIBUTES],
                     NULL, &dataSetReader->head.identifier);

    /* Add childNodes such as PublisherId, WriterGroupId and DataSetWriterId in
     * DataSetReader object */
    publisherIdNode = findSingleChildNode(server, UA_QUALIFIEDNAME(0, "PublisherId"),
                                          UA_NODEID_NUMERIC(0, UA_NS0ID_HASPROPERTY),
                                          dataSetReader->head.identifier);
    writerGroupIdNode = findSingleChildNode(server, UA_QUALIFIEDNAME(0, "WriterGroupId"),
                                            UA_NODEID_NUMERIC(0, UA_NS0ID_HASPROPERTY),
                                            dataSetReader->head.identifier);
    dataSetwriterIdNode = findSingleChildNode(server, UA_QUALIFIEDNAME(0, "DataSetWriterId"),
                                              UA_NODEID_NUMERIC(0, UA_NS0ID_HASPROPERTY),
                                              dataSetReader->head.identifier);
    statusIdNode = findSingleChildNode(server, UA_QUALIFIEDNAME(0, "Status"),
                                              UA_NODEID_NUMERIC(0, UA_NS0ID_HASCOMPONENT),
                                              dataSetReader->head.identifier);

    if(UA_NodeId_isNull(&statusIdNode))
        return UA_STATUSCODE_BADNOTFOUND;

    stateIdNode = findSingleChildNode(server, UA_QUALIFIEDNAME(0, "State"),
                                              UA_NODEID_NUMERIC(0, UA_NS0ID_HASCOMPONENT),
                                              statusIdNode);

    if(UA_NodeId_isNull(&publisherIdNode) ||
       UA_NodeId_isNull(&writerGroupIdNode) ||
       UA_NodeId_isNull(&dataSetwriterIdNode) ||
       UA_NodeId_isNull(&stateIdNode))
        return UA_STATUSCODE_BADNOTFOUND;

    UA_NodeId metadata = findSingleChildNode(server, UA_QUALIFIEDNAME(0, "DataSetMetaData"),
                                              UA_NS0ID(HASPROPERTY), dataSetReader->head.identifier);
    retVal |= setPubSubPropertySource(server, metadata, UA_NS0ID_DATASETREADERTYPE_DATASETMETADATA,
                                      false);
    UA_NodeId_clear(&metadata);
    retVal |= setPubSubPropertySource(server, publisherIdNode,
                                      UA_NS0ID_DATASETREADERTYPE_PUBLISHERID, false);

    UA_DataSource stateDataSource = {pubSubStateVariableDataSourceRead, NULL};
    retVal |= setVariableNode_callbackValueSourceEx(server, stateIdNode,
                                                   stateDataSource, NULL, true);

    /* Update childNode with values from Publisher */
    UA_Variant value;
    UA_Variant_init(&value);
    UA_Variant_setScalar(&value, &dataSetReader->config.writerGroupId,
                         &UA_TYPES[UA_TYPES_UINT16]);
    writeServerProperty(server, writerGroupIdNode, &value);
    UA_Variant_setScalar(&value, &dataSetReader->config.dataSetWriterId,
                         &UA_TYPES[UA_TYPES_UINT16]);
    writeServerProperty(server, dataSetwriterIdNode, &value);

    if(server->config.pubSubConfig.enableInformationModelMethods) {
        retVal |= addRef(server, statusIdNode, UA_NS0ID(HASCOMPONENT), 
                        UA_NS0ID(PUBSUBSTATUSTYPE_ENABLE), true);
        retVal |= addRef(server, statusIdNode, UA_NS0ID(HASCOMPONENT), 
                        UA_NS0ID(PUBSUBSTATUSTYPE_DISABLE), true);
    }
    
    return retVal;
}

static UA_StatusCode
addDataSetReaderAction(UA_Server *server,
                       const UA_NodeId *sessionId, void *sessionContext,
                       const UA_NodeId *methodId, void *methodContext,
                       const UA_NodeId *objectId, void *objectContext,
                       size_t inputSize, const UA_Variant *input,
                       size_t outputSize, UA_Variant *output) {
    UA_LOCK_ASSERT(&server->serviceMutex);

    UA_StatusCode res = checkMethodArgumentCounts(inputSize, 1, outputSize, 1);
    if(res != UA_STATUSCODE_GOOD)
        return res;
    if(!UA_Variant_hasScalarType(
           &input[0], &UA_TYPES[UA_TYPES_DATASETREADERDATATYPE]))
        return UA_STATUSCODE_BADTYPEMISMATCH;

    UA_NodeId dataSetReaderId;
    UA_DataSetReaderDataType *dataSetReader= (UA_DataSetReaderDataType *) input[0].data;
    UA_StatusCode retVal =
        addDataSetReaderConfig(server, *objectId, dataSetReader, &dataSetReaderId);
    if(retVal != UA_STATUSCODE_GOOD) {
        UA_LOG_ERROR(server->config.logging, UA_LOGCATEGORY_SERVER,
                     "AddDataSetReader failed");
        return retVal;
    }

    UA_Variant_setScalarCopy(output, &dataSetReaderId, &UA_TYPES[UA_TYPES_NODEID]);
    return retVal;
}

static UA_StatusCode
removeDataSetReaderAction(UA_Server *server,
                          const UA_NodeId *sessionId, void *sessionContext,
                          const UA_NodeId *methodId, void *methodContext,
                          const UA_NodeId *objectId, void *objectContext,
                          size_t inputSize, const UA_Variant *input,
                          size_t outputSize, UA_Variant *output){
    UA_StatusCode res = checkMethodArgumentCounts(inputSize, 1, outputSize, 0);
    if(res != UA_STATUSCODE_GOOD)
        return res;
    if(!UA_Variant_hasScalarType(&input[0], &UA_TYPES[UA_TYPES_NODEID]))
        return UA_STATUSCODE_BADTYPEMISMATCH;
    UA_NodeId nodeToRemove = *((UA_NodeId *)input[0].data);
    UA_PubSubManager *psm = getPSM(server);
    if(!psm)
        return UA_STATUSCODE_BADINTERNALERROR;
    UA_DataSetReader *dsr = UA_DataSetReader_find(psm, nodeToRemove);
    if(!dsr || !dsr->linkedReaderGroup ||
       !UA_NodeId_equal(&dsr->linkedReaderGroup->head.identifier, objectId))
        return UA_STATUSCODE_BADNODEIDUNKNOWN;
    return UA_PubSubComponent_requestRemove(psm, &dsr->head);
}

/*************************************************/
/*                PublishedDataSet               */
/*************************************************/

static UA_StatusCode
addDataSetFolderAction(UA_Server *server,
                       const UA_NodeId *sessionId, void *sessionContext,
                       const UA_NodeId *methodId, void *methodContext,
                       const UA_NodeId *objectId, void *objectContext,
                       size_t inputSize, const UA_Variant *input,
                       size_t outputSize, UA_Variant *output){
    UA_StatusCode res = checkMethodArgumentCounts(inputSize, 1, outputSize, 1);
    if(res != UA_STATUSCODE_GOOD)
        return res;

    /* defined in R 1.04 9.1.4.5.7 */
    UA_StatusCode retVal = UA_STATUSCODE_GOOD;
    if(!UA_Variant_hasScalarType(&input[0], &UA_TYPES[UA_TYPES_STRING]))
        return UA_STATUSCODE_BADTYPEMISMATCH;

    UA_String newFolderName = *((UA_String *)input[0].data);
    if(newFolderName.length == 0)
        return UA_STATUSCODE_BADINVALIDARGUMENT;

    /* UA_String is length-delimited and is not required to be NUL-terminated.
     * Construct the BrowseName directly instead of using UA_QUALIFIEDNAME,
     * which calls strlen. */
    UA_QualifiedName browseName = {0, newFolderName};
    UA_NodeId existing = findSingleChildNode(server, browseName,
                                             UA_NS0ID(ORGANIZES), *objectId);
    if(!UA_NodeId_isNull(&existing)) {
        UA_NodeId_clear(&existing);
        return UA_STATUSCODE_BADBROWSENAMEDUPLICATED;
    }

    UA_NodeId generatedId;
    UA_ObjectAttributes objectAttributes = UA_ObjectAttributes_default;
    UA_LocalizedText name = {UA_STRING(""), newFolderName};
    objectAttributes.displayName = name;
    UA_WITH_PUBSUB_OWNER(server, retVal,
        addNode(server, UA_NODECLASS_OBJECT, UA_NODEID_NULL, *objectId,
                           UA_NS0ID(ORGANIZES), browseName, UA_NS0ID(DATASETFOLDERTYPE),
                           &objectAttributes, &UA_TYPES[UA_TYPES_OBJECTATTRIBUTES], NULL, &generatedId));
    if(retVal != UA_STATUSCODE_GOOD)
        return retVal;

    retVal = UA_Variant_setScalarCopy(output, &generatedId,
                                      &UA_TYPES[UA_TYPES_NODEID]);
    if(retVal != UA_STATUSCODE_GOOD) {
        deletePubSubNode(getPSM(server), generatedId);
        return retVal;
    }

    if(server->config.pubSubConfig.enableInformationModelMethods) {
        retVal |= addReference(server, generatedId, UA_NS0ID(HASCOMPONENT),
                                         UA_NS0EXID(DATASETFOLDERTYPE_ADDPUBLISHEDDATAITEMS), true);
        retVal |= addReference(server, generatedId, UA_NS0ID(HASCOMPONENT),
                                         UA_NS0EXID(DATASETFOLDERTYPE_REMOVEPUBLISHEDDATASET), true);
        retVal |= addReference(server, generatedId, UA_NS0ID(HASCOMPONENT),
                                         UA_NS0EXID(DATASETFOLDERTYPE_ADDDATASETFOLDER), true);
        retVal |= addReference(server, generatedId, UA_NS0ID(HASCOMPONENT),
                                         UA_NS0EXID(DATASETFOLDERTYPE_REMOVEDATASETFOLDER), true);
    }
    return retVal;
}

static UA_StatusCode
disablePubSubComponent(UA_PubSubManager *psm, const UA_NodeId nodeId) {
    UA_PubSubComponentHead *head = UA_PubSubComponent_find(psm, &nodeId);
    if(!head)
        return UA_STATUSCODE_GOOD;
    return UA_PubSubComponent_setEnabled(psm, head, false);
}

static UA_StatusCode
disablePubSubFolderChildren(UA_Server *server, const UA_NodeId nodeId) {
    /* Collect object descendants through hierarchical references before
     * disabling the PubSub components represented by the folder. */
    UA_ReferenceTypeSet refTypes;
    const UA_NodeId hierarchical = UA_NS0ID(HIERARCHICALREFERENCES);
    UA_StatusCode res = referenceTypeIndices(server, &hierarchical, &refTypes, true);
    if(res != UA_STATUSCODE_GOOD)
        return res;
    size_t childrenSize = 0;
    UA_ExpandedNodeId *children = NULL;
    res = browseRecursiveInternal(server, true, 1, &nodeId, UA_BROWSEDIRECTION_FORWARD,
                                  &refTypes, UA_NODECLASS_OBJECT, false, &childrenSize, &children);
    if(res != UA_STATUSCODE_GOOD)
        return res;

    /* Disable the folder's own component and all local descendants before the
     * caller removes their information-model nodes. */
    UA_PubSubManager *psm = getPSM(server);
    res = disablePubSubComponent(psm, nodeId);
    for(size_t i = 0; i < childrenSize; i++) {
        if(UA_ExpandedNodeId_isLocal(&children[i]))
            res |= disablePubSubComponent(psm, children[i].nodeId);
    }
    UA_Array_delete(children, childrenSize,
                    &UA_TYPES[UA_TYPES_EXPANDEDNODEID]);
    return res;
}

static UA_StatusCode
removeDataSetFolderAction(UA_Server *server,
                          const UA_NodeId *sessionId, void *sessionContext,
                          const UA_NodeId *methodId, void *methodContext,
                          const UA_NodeId *objectId, void *objectContext,
                          size_t inputSize, const UA_Variant *input,
                          size_t outputSize, UA_Variant *output) {
    UA_StatusCode res = checkMethodArgumentCounts(inputSize, 1, outputSize, 0);
    if(res != UA_STATUSCODE_GOOD)
        return res;
    if(!UA_Variant_hasScalarType(&input[0], &UA_TYPES[UA_TYPES_NODEID]))
        return UA_STATUSCODE_BADTYPEMISMATCH;
    UA_NodeId nodeToRemove = *((UA_NodeId *) input[0].data);
    if(!isDirectlyReferencedBy(server, objectId, &nodeToRemove,
                               UA_NS0ID_ORGANIZES))
        return UA_STATUSCODE_BADNODEIDUNKNOWN;
    res = checkDeleteNode(server, nodeToRemove, true, NULL);
    if(res == UA_STATUSCODE_GOOD)
        res = disablePubSubFolderChildren(server, nodeToRemove);
    if(res != UA_STATUSCODE_GOOD)
        return res;
    return deleteNodeWithCurrentSession(server, nodeToRemove, true, NULL);
}

UA_StatusCode
addPublishedDataItemsRepresentation(UA_Server *server,
                                    UA_PublishedDataSet *publishedDataSet) {
    UA_LOCK_ASSERT(&server->serviceMutex);

    UA_StatusCode retVal = UA_STATUSCODE_GOOD;
    if(publishedDataSet->config.name.length > 512)
        return UA_STATUSCODE_BADOUTOFMEMORY;
    char pdsName[513];
    memcpy(pdsName, publishedDataSet->config.name.data, publishedDataSet->config.name.length);
    pdsName[publishedDataSet->config.name.length] = '\0';

    UA_ObjectAttributes object_attr = UA_ObjectAttributes_default;
    object_attr.displayName = UA_LOCALIZEDTEXT("", pdsName);
    retVal = addNode(server, UA_NODECLASS_OBJECT, UA_NODEID_NUMERIC(1, 0), /* Create a new id */
                     UA_NS0ID(PUBLISHSUBSCRIBE_PUBLISHEDDATASETS),
                     UA_NS0ID(HASCOMPONENT),
                     UA_QUALIFIEDNAME(0, pdsName),
                     UA_NS0ID(PUBLISHEDDATAITEMSTYPE),
                     &object_attr, &UA_TYPES[UA_TYPES_OBJECTATTRIBUTES],
                     NULL, &publishedDataSet->head.identifier);
    UA_CHECK_STATUS(retVal, return retVal);

    /* ToDo: Need to move the browse name from namespaceindex 0 to 1 */
    UA_NodeId configurationVersionNode =
        findSingleChildNode(server, UA_QUALIFIEDNAME(0, "ConfigurationVersion"),
                            UA_NS0ID(HASPROPERTY), publishedDataSet->head.identifier);
    if(UA_NodeId_isNull(&configurationVersionNode))
        return UA_STATUSCODE_BADNOTFOUND;

    retVal |= setPubSubPropertySource(server, configurationVersionNode,
                                      UA_NS0ID_PUBLISHEDDATASETTYPE_CONFIGURATIONVERSION, false);

    UA_NodeId publishedDataNode =
        findSingleChildNode(server, UA_QUALIFIEDNAME(0, "PublishedData"),
                            UA_NS0ID(HASPROPERTY), publishedDataSet->head.identifier);
    if(UA_NodeId_isNull(&publishedDataNode))
        return UA_STATUSCODE_BADNOTFOUND;

    retVal |= setPubSubPropertySource(server, publishedDataNode,
                                      UA_NS0ID_PUBLISHEDDATAITEMSTYPE_PUBLISHEDDATA, false);

    UA_NodeId dataSetMetaDataNode =
        findSingleChildNode(server, UA_QUALIFIEDNAME(0, "DataSetMetaData"),
                            UA_NS0ID(HASPROPERTY), publishedDataSet->head.identifier);
    if(UA_NodeId_isNull(&dataSetMetaDataNode))
        return UA_STATUSCODE_BADNOTFOUND;

    retVal |= setPubSubPropertySource(server, dataSetMetaDataNode,
                                      UA_NS0ID_PUBLISHEDDATASETTYPE_DATASETMETADATA, false);

    if(server->config.pubSubConfig.enableInformationModelMethods) {
        retVal |= addRef(server, publishedDataSet->head.identifier, UA_NS0ID(HASCOMPONENT),
                         UA_NS0ID(PUBLISHEDDATAITEMSTYPE_ADDVARIABLES), true);
        retVal |= addRef(server, publishedDataSet->head.identifier, UA_NS0ID(HASCOMPONENT),
                         UA_NS0ID(PUBLISHEDDATAITEMSTYPE_REMOVEVARIABLES), true);
    }
    return retVal;
}

static UA_StatusCode
addPublishedDataItemsAction(UA_Server *server,
                            const UA_NodeId *sessionId, void *sessionContext,
                            const UA_NodeId *methodId, void *methodContext,
                            const UA_NodeId *objectId, void *objectContext,
                            size_t inputSize, const UA_Variant *input,
                            size_t outputSize, UA_Variant *output){
    UA_StatusCode res = checkMethodArgumentCounts(inputSize, 4, outputSize, 3);
    if(res != UA_STATUSCODE_GOOD)
        return res;
    if(!UA_Variant_hasScalarType(&input[0], &UA_TYPES[UA_TYPES_STRING]) ||
       !UA_Variant_hasArrayType(&input[1], &UA_TYPES[UA_TYPES_STRING]) ||
       !UA_Variant_hasArrayType(&input[2],
                                &UA_TYPES[UA_TYPES_DATASETFIELDFLAGS]) ||
       !UA_Variant_hasArrayType(&input[3],
                                &UA_TYPES[UA_TYPES_PUBLISHEDVARIABLEDATATYPE]))
        return UA_STATUSCODE_BADTYPEMISMATCH;
    UA_StatusCode retVal = UA_STATUSCODE_GOOD;
    size_t fieldNameAliasesSize = input[1].arrayLength;
    UA_String * fieldNameAliases = (UA_String *) input[1].data;
    size_t fieldFlagsSize = input[2].arrayLength;
    UA_DataSetFieldFlags * fieldFlags = (UA_DataSetFieldFlags *) input[2].data;
    size_t variablesToAddSize = input[3].arrayLength;
    UA_PublishedVariableDataType *eoAddVar =
        (UA_PublishedVariableDataType *)input[3].data;

    if(fieldNameAliasesSize != fieldFlagsSize ||
       fieldFlagsSize != variablesToAddSize)
        return UA_STATUSCODE_BADINVALIDARGUMENT;

    UA_PublishedDataSetConfig publishedDataSetConfig;
    memset(&publishedDataSetConfig, 0, sizeof(publishedDataSetConfig));
    publishedDataSetConfig.name = *((UA_String *) input[0].data);
    publishedDataSetConfig.publishedDataSetType = UA_PUBSUB_DATASET_PUBLISHEDITEMS;

    UA_NodeId dataSetItemsNodeId;
    UA_PubSubManager *psm = getPSM(server);
    UA_AddPublishedDataSetResult pdsResult =
        UA_Server_addPublishedDataSet(server, &publishedDataSetConfig,
                                      &dataSetItemsNodeId);
    retVal = pdsResult.addResult;
    if(retVal != UA_STATUSCODE_GOOD) {
        UA_LOG_ERROR(server->config.logging, UA_LOGCATEGORY_SERVER,
                     "addPublishedDataset failed");
        return retVal;
    }

    UA_StatusCode *addResults = (UA_StatusCode*)
        UA_calloc(variablesToAddSize, sizeof(UA_StatusCode));
    if(variablesToAddSize > 0 && !addResults) {
        removePublishedDataSet(server, dataSetItemsNodeId);
        return UA_STATUSCODE_BADOUTOFMEMORY;
    }
    UA_ConfigurationVersionDataType version = pdsResult.configurationVersion;
    UA_DataSetFieldConfig dataSetFieldConfig;
    for(size_t j = 0; j < variablesToAddSize; ++j) {
        /* Prepare the config */
        memset(&dataSetFieldConfig, 0, sizeof(UA_DataSetFieldConfig));
        dataSetFieldConfig.dataSetFieldType = UA_PUBSUB_DATASETFIELD_VARIABLE;
        dataSetFieldConfig.field.variable.fieldNameAlias = fieldNameAliases[j];
        dataSetFieldConfig.field.variable.publishParameters = eoAddVar[j];
        if(fieldFlags[j] == UA_DATASETFIELDFLAGS_PROMOTEDFIELD)
            dataSetFieldConfig.field.variable.promotedField = true;
        UA_DataSetFieldResult fieldResult =
            UA_DataSetField_create(psm, dataSetItemsNodeId,
                                      &dataSetFieldConfig, NULL);
        addResults[j] = fieldResult.result;
        if(fieldResult.result == UA_STATUSCODE_GOOD)
            version = fieldResult.configurationVersion;
    }

    retVal = UA_Variant_setScalarCopy(&output[0], &dataSetItemsNodeId,
                                      &UA_TYPES[UA_TYPES_NODEID]);
    retVal |= UA_Variant_setScalarCopy(&output[1], &version,
        &UA_TYPES[UA_TYPES_CONFIGURATIONVERSIONDATATYPE]);
    UA_Variant_setArray(&output[2], addResults, variablesToAddSize,
                        &UA_TYPES[UA_TYPES_STATUSCODE]);
    return retVal;
}

static UA_Boolean
configurationVersionEqual(const UA_ConfigurationVersionDataType *a,
                          const UA_ConfigurationVersionDataType *b) {
    return (a->majorVersion == b->majorVersion &&
            a->minorVersion == b->minorVersion);
}

static UA_StatusCode
addVariablesAction(UA_Server *server,
                   const UA_NodeId *sessionId, void *sessionContext,
                   const UA_NodeId *methodId, void *methodContext,
                   const UA_NodeId *objectId, void *objectContext,
                   size_t inputSize, const UA_Variant *input,
                   size_t outputSize, UA_Variant *output){
    /* Validate the method argument count and types before reading their
     * values. */
    if(inputSize != 4 || outputSize != 2)
        return UA_STATUSCODE_BADARGUMENTSMISSING;
    if(!UA_Variant_hasScalarType(&input[0],
            &UA_TYPES[UA_TYPES_CONFIGURATIONVERSIONDATATYPE]) ||
       !UA_Variant_hasArrayType(&input[1], &UA_TYPES[UA_TYPES_STRING]) ||
       !UA_Variant_hasArrayType(&input[2], &UA_TYPES[UA_TYPES_BOOLEAN]) ||
       !UA_Variant_hasArrayType(&input[3],
            &UA_TYPES[UA_TYPES_PUBLISHEDVARIABLEDATATYPE]))
        return UA_STATUSCODE_BADTYPEMISMATCH;

    size_t count = input[1].arrayLength;
    if(input[2].arrayLength != count || input[3].arrayLength != count)
        return UA_STATUSCODE_BADINVALIDARGUMENT;

    /* Resolve the dataset and require the caller's configuration version to
     * match before changing its fields. */
    UA_PubSubManager *psm = getPSM(server);
    UA_PublishedDataSet *pds = UA_PublishedDataSet_find(psm, *objectId);
    if(!pds)
        return UA_STATUSCODE_BADNODEIDUNKNOWN;
    UA_ConfigurationVersionDataType *requested =
        (UA_ConfigurationVersionDataType*)input[0].data;
    if(!configurationVersionEqual(requested,
                                  &pds->dataSetMetaData.configurationVersion))
        return UA_STATUSCODE_BADINVALIDSTATE;

    /* Keep one result per requested field so individual failures can be
     * reported alongside the final configuration version. */
    UA_StatusCode *results = (UA_StatusCode*)
        UA_calloc(count, sizeof(UA_StatusCode));
    if(count > 0 && !results)
        return UA_STATUSCODE_BADOUTOFMEMORY;
    UA_String *aliases = (UA_String*)input[1].data;
    UA_Boolean *promoted = (UA_Boolean*)input[2].data;
    UA_PublishedVariableDataType *variables =
        (UA_PublishedVariableDataType*)input[3].data;
    UA_ConfigurationVersionDataType version = *requested;

    /* Create fields in request order and retain the version from the last
     * successful addition. */
    for(size_t i = 0; i < count; i++) {
        UA_DataSetFieldConfig config;
        memset(&config, 0, sizeof(config));
        config.dataSetFieldType = UA_PUBSUB_DATASETFIELD_VARIABLE;
        config.field.variable.fieldNameAlias = aliases[i];
        config.field.variable.promotedField = promoted[i];
        config.field.variable.publishParameters = variables[i];
        UA_DataSetFieldResult fieldResult =
            UA_DataSetField_create(psm, *objectId, &config, NULL);
        results[i] = fieldResult.result;
        if(fieldResult.result == UA_STATUSCODE_GOOD)
            version = fieldResult.configurationVersion;
    }

    /* Return the resulting version and transfer the per-field results to the
     * method output. */
    UA_StatusCode res = UA_Variant_setScalarCopy(&output[0], &version,
        &UA_TYPES[UA_TYPES_CONFIGURATIONVERSIONDATATYPE]);
    if(res != UA_STATUSCODE_GOOD) {
        UA_free(results);
        return res;
    }
    UA_Variant_setArray(&output[1], results, count,
                        &UA_TYPES[UA_TYPES_STATUSCODE]);
    return UA_STATUSCODE_GOOD;
}

static UA_StatusCode
removeVariablesAction(UA_Server *server,
                      const UA_NodeId *sessionId, void *sessionContext,
                      const UA_NodeId *methodId, void *methodContext,
                      const UA_NodeId *objectId, void *objectContext,
                      size_t inputSize, const UA_Variant *input,
                      size_t outputSize, UA_Variant *output){
    /* Validate the method argument count and types before reading their
     * values. */
    if(inputSize != 2 || outputSize != 2)
        return UA_STATUSCODE_BADARGUMENTSMISSING;
    if(!UA_Variant_hasScalarType(&input[0],
            &UA_TYPES[UA_TYPES_CONFIGURATIONVERSIONDATATYPE]) ||
       !UA_Variant_hasArrayType(&input[1], &UA_TYPES[UA_TYPES_UINT32]))
        return UA_STATUSCODE_BADTYPEMISMATCH;

    /* Resolve the dataset and require the caller's configuration version to
     * match before changing its fields. */
    UA_PubSubManager *psm = getPSM(server);
    UA_PublishedDataSet *pds = UA_PublishedDataSet_find(psm, *objectId);
    if(!pds)
        return UA_STATUSCODE_BADNODEIDUNKNOWN;
    UA_ConfigurationVersionDataType *requested =
        (UA_ConfigurationVersionDataType*)input[0].data;
    if(!configurationVersionEqual(requested,
                                  &pds->dataSetMetaData.configurationVersion))
        return UA_STATUSCODE_BADINVALIDSTATE;

    size_t count = input[1].arrayLength;
    UA_UInt32 *indices = (UA_UInt32*)input[1].data;

    /* Keep one result per requested field so individual failures can be
     * reported alongside the final configuration version. */
    UA_StatusCode *results = (UA_StatusCode*)
        UA_calloc(count, sizeof(UA_StatusCode));
    if(count > 0 && !results)
        return UA_STATUSCODE_BADOUTOFMEMORY;
    UA_ConfigurationVersionDataType version = *requested;

    /* Resolve each requested index against the current field list, remove the
     * field when present and record its result. */
    for(size_t i = 0; i < count; i++) {
        UA_DataSetField *field = TAILQ_FIRST(&pds->fields);
        for(UA_UInt32 j = 0; field && j < indices[i]; j++)
            field = TAILQ_NEXT(field, listEntry);
        if(!field) {
            results[i] = UA_STATUSCODE_BADINDEXRANGEINVALID;
            continue;
        }
        UA_DataSetFieldResult fieldResult =
            UA_DataSetField_remove(psm, field);
        results[i] = fieldResult.result;
        if(fieldResult.result == UA_STATUSCODE_GOOD)
            version = fieldResult.configurationVersion;
    }

    /* Return the resulting version and transfer the per-field results to the
     * method output. */
    UA_StatusCode res = UA_Variant_setScalarCopy(&output[0], &version,
        &UA_TYPES[UA_TYPES_CONFIGURATIONVERSIONDATATYPE]);
    if(res != UA_STATUSCODE_GOOD) {
        UA_free(results);
        return res;
    }
    UA_Variant_setArray(&output[1], results, count,
                        &UA_TYPES[UA_TYPES_STATUSCODE]);
    return UA_STATUSCODE_GOOD;
}

static UA_StatusCode
removePublishedDataSetAction(UA_Server *server,
                             const UA_NodeId *sessionId, void *sessionContext,
                             const UA_NodeId *methodId, void *methodContext,
                             const UA_NodeId *objectId, void *objectContext,
                             size_t inputSize, const UA_Variant *input,
                             size_t outputSize, UA_Variant *output){
    UA_StatusCode res = checkMethodArgumentCounts(inputSize, 1, outputSize, 0);
    if(res != UA_STATUSCODE_GOOD)
        return res;
    if(!UA_Variant_hasScalarType(&input[0], &UA_TYPES[UA_TYPES_NODEID]))
        return UA_STATUSCODE_BADTYPEMISMATCH;
    UA_NodeId nodeToRemove = *((UA_NodeId *) input[0].data);
    if(!isDirectlyReferencedBy(server, objectId, &nodeToRemove,
                               UA_NS0ID_HASCOMPONENT))
        return UA_STATUSCODE_BADNODEIDUNKNOWN;
    return removePublishedDataSet(server, nodeToRemove);
}

/*********************/
/* SubscribedDataSet */
/*********************/

UA_StatusCode
addSubscribedDataSetRepresentation(UA_Server *server,
                                   UA_SubscribedDataSet *subscribedDataSet) {
    UA_LOCK_ASSERT(&server->serviceMutex);

    UA_StatusCode ret = UA_STATUSCODE_GOOD;
    if(subscribedDataSet->config.name.length > 512)
        return UA_STATUSCODE_BADCONFIGURATIONERROR;

    UA_STACKARRAY(char, sdsName, sizeof(char) * subscribedDataSet->config.name.length +1);
    memcpy(sdsName, subscribedDataSet->config.name.data, subscribedDataSet->config.name.length);
    sdsName[subscribedDataSet->config.name.length] = '\0';

    UA_ObjectAttributes object_attr = UA_ObjectAttributes_default;
    object_attr.displayName = UA_LOCALIZEDTEXT("", sdsName);
    ret = addNode(server, UA_NODECLASS_OBJECT, UA_NODEID_NUMERIC(1, 0),
            UA_NS0ID(PUBLISHSUBSCRIBE_SUBSCRIBEDDATASETS),
            UA_NS0ID(HASCOMPONENT),
            UA_QUALIFIEDNAME(0, sdsName),
            UA_NS0ID(STANDALONESUBSCRIBEDDATASETTYPE),
            &object_attr, &UA_TYPES[UA_TYPES_OBJECTATTRIBUTES],
            NULL, &subscribedDataSet->head.identifier);
    if(ret != UA_STATUSCODE_GOOD)
        return ret;
    UA_NodeId sdsObjectNode =
        findSingleChildNode(server, UA_QUALIFIEDNAME(0, "SubscribedDataSet"),
                            UA_NS0ID(HASCOMPONENT), subscribedDataSet->head.identifier);
    UA_NodeId metaDataId =
        findSingleChildNode(server, UA_QUALIFIEDNAME(0, "DataSetMetaData"),
                            UA_NS0ID(HASPROPERTY), subscribedDataSet->head.identifier);
    UA_NodeId connectedId =
        findSingleChildNode(server, UA_QUALIFIEDNAME(0, "IsConnected"),
                            UA_NS0ID(HASPROPERTY), subscribedDataSet->head.identifier);

    if(UA_NodeId_equal(&sdsObjectNode, &UA_NODEID_NULL) ||
       UA_NodeId_equal(&metaDataId, &UA_NODEID_NULL) ||
       UA_NodeId_equal(&connectedId, &UA_NODEID_NULL)) {
        return UA_STATUSCODE_BADNOTFOUND;
    }
    if(subscribedDataSet->config.subscribedDataSetType == UA_PUBSUB_SDS_TARGET){
        UA_VariableAttributes attr = UA_VariableAttributes_default;
        UA_NodeId targetVarsId = UA_NODEID_NULL;
        attr.displayName = UA_LOCALIZEDTEXT("", "TargetVariables");
        attr.dataType = UA_TYPES[UA_TYPES_FIELDTARGETDATATYPE].typeId;
        attr.valueRank = UA_VALUERANK_ONE_DIMENSION;
        attr.arrayDimensionsSize = 1;
        UA_UInt32 arrayDimensions[1];
        arrayDimensions[0] = 0; /* Target count may change through settings updates. */
        attr.arrayDimensions = arrayDimensions;
        attr.accessLevel = UA_ACCESSLEVELMASK_READ;
        UA_Variant_setArray(&attr.value,
                            subscribedDataSet->config.subscribedDataSet.target.targetVariables,
                            subscribedDataSet->config.subscribedDataSet.target.targetVariablesSize,
                            &UA_TYPES[UA_TYPES_FIELDTARGETDATATYPE]);
        ret |= addNode(server, UA_NODECLASS_VARIABLE, UA_NODEID_NULL, sdsObjectNode,
                       UA_NS0ID(HASPROPERTY), UA_QUALIFIEDNAME(0, "TargetVariables"),
                       UA_NS0ID(PROPERTYTYPE), &attr, &UA_TYPES[UA_TYPES_VARIABLEATTRIBUTES],
                       NULL, &targetVarsId);
        if(ret == UA_STATUSCODE_GOOD)
            ret = setPubSubPropertySource(server, targetVarsId,
                                          UA_NS0ID_TARGETVARIABLESTYPE_TARGETVARIABLES, false);
        UA_NodeId_clear(&targetVarsId);
    }

    ret |= setPubSubPropertySource(server, connectedId,
                                   UA_NS0ID_STANDALONESUBSCRIBEDDATASETTYPE_ISCONNECTED, false);

    ret |= setPubSubPropertySource(server, metaDataId,
                                   UA_NS0ID_STANDALONESUBSCRIBEDDATASETTYPE_DATASETMETADATA, false);

    return ret;
}

/**********************************************/
/*               WriterGroup                  */
/**********************************************/

static UA_StatusCode
readContentMask(UA_Server *server, const UA_NodeId *sessionId,
                void *sessionContext, const UA_NodeId *nodeId,
                void *nodeContext, UA_Boolean includeSourceTimeStamp,
                const UA_NumericRange *range, UA_DataValue *value) {
    UA_WriterGroup *writerGroup = (UA_WriterGroup*)propertyComponent(
        server, nodeId, UA_NS0ID_UADPWRITERGROUPMESSAGETYPE_NETWORKMESSAGECONTENTMASK);
    if(!writerGroup)
        return UA_STATUSCODE_BADNOTFOUND;
    if((writerGroup->config.messageSettings.encoding != UA_EXTENSIONOBJECT_DECODED &&
        writerGroup->config.messageSettings.encoding != UA_EXTENSIONOBJECT_DECODED_NODELETE) ||
       writerGroup->config.messageSettings.content.decoded.type !=
       &UA_TYPES[UA_TYPES_UADPWRITERGROUPMESSAGEDATATYPE])
        return UA_STATUSCODE_BADINTERNALERROR;
    UA_UadpWriterGroupMessageDataType *wgm = (UA_UadpWriterGroupMessageDataType*)
        writerGroup->config.messageSettings.content.decoded.data;

    UA_Variant_setScalarCopy(&value->value, &wgm->networkMessageContentMask,
                             &UA_TYPES[UA_TYPES_UADPNETWORKMESSAGECONTENTMASK]);
    value->hasValue = true;
    return UA_STATUSCODE_GOOD;
}

static UA_StatusCode
writeContentMask(UA_Server *server, const UA_NodeId *sessionId,
                 void *sessionContext, const UA_NodeId *nodeId,
                 void *nodeContext, const UA_NumericRange *range,
                 const UA_DataValue *value) {
    UA_WriterGroup *writerGroup = (UA_WriterGroup*)propertyComponent(
        server, nodeId, UA_NS0ID_UADPWRITERGROUPMESSAGETYPE_NETWORKMESSAGECONTENTMASK);
    if(!writerGroup)
        return UA_STATUSCODE_BADNOTFOUND;
    if((writerGroup->config.messageSettings.encoding != UA_EXTENSIONOBJECT_DECODED &&
        writerGroup->config.messageSettings.encoding != UA_EXTENSIONOBJECT_DECODED_NODELETE) ||
       writerGroup->config.messageSettings.content.decoded.type !=
       &UA_TYPES[UA_TYPES_UADPWRITERGROUPMESSAGEDATATYPE])
        return UA_STATUSCODE_BADINTERNALERROR;
    UA_UadpWriterGroupMessageDataType *wgm = (UA_UadpWriterGroupMessageDataType*)
        writerGroup->config.messageSettings.content.decoded.data;

    if(!value->value.type)
        return UA_STATUSCODE_BADTYPEMISMATCH;
    if(value->value.type->typeKind != UA_DATATYPEKIND_ENUM &&
       value->value.type->typeKind != UA_DATATYPEKIND_INT32)
        return UA_STATUSCODE_BADTYPEMISMATCH;

    wgm->networkMessageContentMask = *(UA_UadpNetworkMessageContentMask*)value->value.data;
    return UA_STATUSCODE_GOOD;
}

static UA_StatusCode
readGroupVersion(UA_Server *server, const UA_NodeId *sessionId,
                void *sessionContext, const UA_NodeId *nodeId,
                void *nodeContext, UA_Boolean includeSourceTimeStamp,
                const UA_NumericRange *range, UA_DataValue *value) {
    UA_WriterGroup *writerGroup = (UA_WriterGroup*)propertyComponent(
        server, nodeId, UA_NS0ID_UADPWRITERGROUPMESSAGETYPE_GROUPVERSION);
    if(!writerGroup)
        return UA_STATUSCODE_BADNOTFOUND;
    if((writerGroup->config.messageSettings.encoding != UA_EXTENSIONOBJECT_DECODED &&
        writerGroup->config.messageSettings.encoding != UA_EXTENSIONOBJECT_DECODED_NODELETE) ||
       writerGroup->config.messageSettings.content.decoded.type !=
       &UA_TYPES[UA_TYPES_UADPWRITERGROUPMESSAGEDATATYPE])
        return UA_STATUSCODE_BADINTERNALERROR;
    UA_UadpWriterGroupMessageDataType *wgm = (UA_UadpWriterGroupMessageDataType*)
        writerGroup->config.messageSettings.content.decoded.data;

    UA_Variant_setScalarCopy(&value->value, &wgm->groupVersion,
                             &UA_TYPES[UA_DATATYPEKIND_UINT32]);
    value->hasValue = true;
    return UA_STATUSCODE_GOOD;
}

UA_StatusCode
addWriterGroupRepresentation(UA_Server *server, UA_WriterGroup *writerGroup) {
    UA_LOCK_ASSERT(&server->serviceMutex);

    UA_StatusCode retVal = UA_STATUSCODE_GOOD;
    if(writerGroup->config.name.length > 512)
        return UA_STATUSCODE_BADOUTOFMEMORY;
    char wgName[513];
    memcpy(wgName, writerGroup->config.name.data, writerGroup->config.name.length);
    wgName[writerGroup->config.name.length] = '\0';

    UA_ObjectAttributes object_attr = UA_ObjectAttributes_default;
    object_attr.displayName = UA_LOCALIZEDTEXT("", wgName);
    retVal = addNode(server, UA_NODECLASS_OBJECT,
                     UA_NODEID_NUMERIC(1, 0), /* create a new id */
                     writerGroup->linkedConnection->head.identifier, UA_NS0ID(HASCOMPONENT),
                     UA_QUALIFIEDNAME(0, wgName), UA_NS0ID(WRITERGROUPTYPE), &object_attr,
                     &UA_TYPES[UA_TYPES_OBJECTATTRIBUTES], NULL, &writerGroup->head.identifier);

    UA_NodeId keepAliveNode =
        findSingleChildNode(server, UA_QUALIFIEDNAME(0, "KeepAliveTime"),
                            UA_NS0ID(HASPROPERTY), writerGroup->head.identifier);
    UA_NodeId publishingIntervalNode =
        findSingleChildNode(server, UA_QUALIFIEDNAME(0, "PublishingInterval"),
                            UA_NS0ID(HASPROPERTY), writerGroup->head.identifier);
    UA_NodeId statusIdNode = 
        findSingleChildNode(server, UA_QUALIFIEDNAME(0, "Status"),
                            UA_NS0ID(HASCOMPONENT), writerGroup->head.identifier);

    if(UA_NodeId_isNull(&statusIdNode))
        return UA_STATUSCODE_BADNOTFOUND;

    UA_NodeId stateIdNode = 
        findSingleChildNode(server, UA_QUALIFIEDNAME(0, "State"),
                            UA_NS0ID(HASCOMPONENT), statusIdNode);

    if(UA_NodeId_isNull(&keepAliveNode) ||
       UA_NodeId_isNull(&publishingIntervalNode) ||
       UA_NodeId_isNull(&stateIdNode))
        return UA_STATUSCODE_BADNOTFOUND;

    retVal |= setPubSubPropertySource(server, publishingIntervalNode,
                                      UA_NS0ID_WRITERGROUPTYPE_PUBLISHINGINTERVAL, true);
    setPubSubAccessLevel(server, publishingIntervalNode,
                              UA_ACCESSLEVELMASK_READ | UA_ACCESSLEVELMASK_WRITE);

    UA_NodeId stateNodeId = findSingleChildNode(server, UA_QUALIFIEDNAME(0, "State"),
                                               UA_NS0ID(HASCOMPONENT), statusIdNode);
    if(!UA_NodeId_isNull(&stateNodeId)) {
        UA_DataSource stateDataSource;
        stateDataSource.read = pubSubStateVariableDataSourceRead;
        stateDataSource.write = NULL;
        retVal |= setVariableNode_callbackValueSourceEx(server, stateNodeId, stateDataSource, NULL, true);
    }

    UA_NodeId priorityNode =
        findSingleChildNode(server, UA_QUALIFIEDNAME(0, "Priority"),
                            UA_NS0ID(HASPROPERTY), writerGroup->head.identifier);
    UA_NodeId writerGroupIdNode =
        findSingleChildNode(server, UA_QUALIFIEDNAME(0, "WriterGroupId"),
                            UA_NS0ID(HASPROPERTY), writerGroup->head.identifier);

    UA_Variant value;
    UA_Variant_init(&value);
    UA_Variant_setScalar(&value, &writerGroup->config.keepAliveTime, &UA_TYPES[UA_TYPES_DURATION]);
    writeServerProperty(server, keepAliveNode, &value);
    UA_Variant_setScalar(&value, &writerGroup->config.priority, &UA_TYPES[UA_TYPES_BYTE]);
    writeServerProperty(server, priorityNode, &value);
    UA_Variant_setScalar(&value, &writerGroup->config.writerGroupId, &UA_TYPES[UA_TYPES_UINT16]);
    writeServerProperty(server, writerGroupIdNode, &value);

    object_attr.displayName = UA_LOCALIZEDTEXT("", "MessageSettings");
    retVal |= addNode(server, UA_NODECLASS_OBJECT, UA_NODEID_NUMERIC(1, 0),
                      writerGroup->head.identifier, UA_NS0ID(HASCOMPONENT),
                      UA_QUALIFIEDNAME(0, "MessageSettings"),
                      UA_NS0ID(UADPWRITERGROUPMESSAGETYPE), &object_attr,
                      &UA_TYPES[UA_TYPES_OBJECTATTRIBUTES],
                      NULL, NULL);

    /* Find the variable with the content mask */

    UA_NodeId messageSettingsId =
        findSingleChildNode(server, UA_QUALIFIEDNAME(0, "MessageSettings"),
                            UA_NS0ID(HASCOMPONENT), writerGroup->head.identifier);
    UA_NodeId contentMaskNode =
        findSingleChildNode(server, UA_QUALIFIEDNAME(0, "NetworkMessageContentMask"),
                            UA_NS0ID(HASPROPERTY), messageSettingsId);
    if(!UA_NodeId_isNull(&contentMaskNode)) {
        /* Set the callback */
        UA_CallbackValueSource ds;
        ds.read = readContentMask;
        ds.write = writeContentMask;
        retVal |= setVariableNode_callbackValueSourceEx(server, contentMaskNode, ds, NULL, true);

        /* Make writable */
        setPubSubAccessLevel(server, contentMaskNode,
                                  UA_ACCESSLEVELMASK_WRITE | UA_ACCESSLEVELMASK_READ);
    }
    UA_NodeId_clear(&contentMaskNode);
    UA_NodeId groupVersionNode =
        findSingleChildNode(server, UA_QUALIFIEDNAME(0, "GroupVersion"),
                            UA_NODEID_NUMERIC(0, UA_NS0ID_HASPROPERTY), messageSettingsId);
    if(!UA_NodeId_isNull(&groupVersionNode)) {
        /* Set the callback */
        UA_CallbackValueSource ds;
        ds.read = readGroupVersion;
        ds.write = NULL;
        retVal |= setVariableNode_callbackValueSourceEx(server, groupVersionNode, ds, NULL, true);

        /* Read only */
        setPubSubAccessLevel(server, groupVersionNode,
                                  UA_ACCESSLEVELMASK_READ);
    }
    UA_NodeId_clear(&groupVersionNode);

    /* Add reference to methods */
    if(server->config.pubSubConfig.enableInformationModelMethods) {
        retVal |= addRef(server, writerGroup->head.identifier,
                         UA_NS0ID(HASCOMPONENT),
                         UA_NS0ID(WRITERGROUPTYPE_ADDDATASETWRITER), true);
        retVal |= addRef(server, writerGroup->head.identifier,
                         UA_NS0ID(HASCOMPONENT),
                         UA_NS0ID(WRITERGROUPTYPE_REMOVEDATASETWRITER), true);
        retVal |= addRef(server, statusIdNode, UA_NS0ID(HASCOMPONENT), 
                        UA_NS0ID(PUBSUBSTATUSTYPE_ENABLE), true);
        retVal |= addRef(server, statusIdNode, UA_NS0ID(HASCOMPONENT), 
                        UA_NS0ID(PUBSUBSTATUSTYPE_DISABLE), true);
    }
    return retVal;
}

static UA_StatusCode
addWriterGroupAction(UA_Server *server,
                     const UA_NodeId *sessionId, void *sessionContext,
                     const UA_NodeId *methodId, void *methodContext,
                     const UA_NodeId *objectId, void *objectContext,
                     size_t inputSize, const UA_Variant *input,
                     size_t outputSize, UA_Variant *output) {
    UA_LOCK_ASSERT(&server->serviceMutex);

    UA_StatusCode res = checkMethodArgumentCounts(inputSize, 1, outputSize, 1);
    if(res != UA_STATUSCODE_GOOD)
        return res;
    if(!UA_Variant_hasScalarType(
           &input[0], &UA_TYPES[UA_TYPES_WRITERGROUPDATATYPE]))
        return UA_STATUSCODE_BADTYPEMISMATCH;

    UA_NodeId writerGroupId;
    UA_WriterGroupDataType *writerGroup = (UA_WriterGroupDataType *)input->data;
    UA_StatusCode retVal = addWriterGroupConfig(server, *objectId, writerGroup, &writerGroupId);
    if(retVal != UA_STATUSCODE_GOOD) {
        UA_LOG_ERROR(server->config.logging, UA_LOGCATEGORY_SERVER, "addWriterGroup failed");
        return retVal;
    }

    /* TODO: Need to handle the UA_Server_enableWriterGroup based on
     * the status variable in information model */

    UA_Variant_setScalarCopy(output, &writerGroupId, &UA_TYPES[UA_TYPES_NODEID]);
    return retVal;
}

static UA_StatusCode
removeGroupAction(UA_Server *server,
                  const UA_NodeId *sessionId, void *sessionContext,
                  const UA_NodeId *methodId, void *methodContext,
                  const UA_NodeId *objectId, void *objectContext,
                  size_t inputSize, const UA_Variant *input,
                  size_t outputSize, UA_Variant *output){
    UA_StatusCode res = checkMethodArgumentCounts(inputSize, 1, outputSize, 0);
    if(res != UA_STATUSCODE_GOOD)
        return res;
    if(!UA_Variant_hasScalarType(&input[0], &UA_TYPES[UA_TYPES_NODEID]))
        return UA_STATUSCODE_BADTYPEMISMATCH;
    UA_PubSubManager *psm = getPSM(server);
    if(!psm)
        return UA_STATUSCODE_BADINTERNALERROR;

    UA_NodeId nodeToRemove = *((UA_NodeId *)input->data);

    /* Resolve the group within the invoking connection so the method can
     * remove only one of that connection's children. */
    UA_WriterGroup *wg = UA_WriterGroup_find(psm, nodeToRemove);
    if(wg) {
        if(!wg->linkedConnection ||
           !UA_NodeId_equal(&wg->linkedConnection->head.identifier, objectId))
            return UA_STATUSCODE_BADNODEIDUNKNOWN;
        return UA_PubSubComponent_requestRemove(psm, &wg->head);
    }
    UA_ReaderGroup *rg = UA_ReaderGroup_find(psm, nodeToRemove);
    if(!rg || !rg->linkedConnection ||
       !UA_NodeId_equal(&rg->linkedConnection->head.identifier, objectId))
        return UA_STATUSCODE_BADNODEIDUNKNOWN;
    return UA_PubSubComponent_requestRemove(psm, &rg->head);
}

/**********************************************/
/*               ReserveIds                   */
/**********************************************/

static UA_StatusCode
addReserveIdsAction(UA_Server *server,
                    const UA_NodeId *sessionId, void *sessionContext,
                    const UA_NodeId *methodId, void *methodContext,
                    const UA_NodeId *objectId, void *objectContext,
                    size_t inputSize, const UA_Variant *input,
                    size_t outputSize, UA_Variant *output){
    UA_LOCK_ASSERT(&server->serviceMutex);

    UA_StatusCode res = checkMethodArgumentCounts(inputSize, 3, outputSize, 3);
    if(res != UA_STATUSCODE_GOOD)
        return res;
    if(!UA_Variant_hasScalarType(&input[0], &UA_TYPES[UA_TYPES_STRING]) ||
       !UA_Variant_hasScalarType(&input[1], &UA_TYPES[UA_TYPES_UINT16]) ||
       !UA_Variant_hasScalarType(&input[2], &UA_TYPES[UA_TYPES_UINT16]))
        return UA_STATUSCODE_BADTYPEMISMATCH;

    UA_PubSubManager *psm = getPSM(server);
    if(!psm)
        return UA_STATUSCODE_BADINTERNALERROR;

    UA_StatusCode retVal = UA_STATUSCODE_GOOD;
    UA_String transportProfileUri = *((UA_String *)input[0].data);
    UA_UInt16 numRegWriterGroupIds = *((UA_UInt16 *)input[1].data);
    UA_UInt16 numRegDataSetWriterIds = *((UA_UInt16 *)input[2].data);

    UA_UInt16 *writerGroupIds;
    UA_UInt16 *dataSetWriterIds;

    retVal |= UA_PubSubManager_reserveIds(psm, *sessionId, numRegWriterGroupIds,
                                          numRegDataSetWriterIds, transportProfileUri,
                                          &writerGroupIds, &dataSetWriterIds);
    if(retVal != UA_STATUSCODE_GOOD) {
        UA_LOG_ERROR(server->config.logging, UA_LOGCATEGORY_SERVER, "addReserveIds failed");
        return retVal;
    }

    /* Check the transportProfileUri */
    UA_String profile_1 = UA_STRING("http://opcfoundation.org/UA-Profile/Transport/pubsub-mqtt-uadp");
    UA_String profile_2 = UA_STRING("http://opcfoundation.org/UA-Profile/Transport/pubsub-mqtt-json");

    if(UA_String_equal(&transportProfileUri, &profile_1) ||
       UA_String_equal(&transportProfileUri, &profile_2)) {
        UA_LOG_INFO(server->config.logging, UA_LOGCATEGORY_SERVER, "ApplicationUri: %S",
                    server->config.applicationDescription.applicationUri);
        retVal |= UA_Variant_setScalarCopy(&output[0],
                                           &server->config.applicationDescription.applicationUri,
                                           &UA_TYPES[UA_TYPES_STRING]);
    } else {
        retVal |= UA_Variant_setScalarCopy(&output[0], &psm->defaultPublisherId,
                                           &UA_TYPES[UA_TYPES_UINT64]);
    }

    UA_Variant_setArray(&output[1], writerGroupIds,
                        numRegWriterGroupIds, &UA_TYPES[UA_TYPES_UINT16]);
    UA_Variant_setArray(&output[2], dataSetWriterIds,
                        numRegDataSetWriterIds, &UA_TYPES[UA_TYPES_UINT16]);

    return retVal;
}

/**********************************************/
/*               ReaderGroup                  */
/**********************************************/

UA_StatusCode
addReaderGroupRepresentation(UA_Server *server, UA_ReaderGroup *readerGroup) {
    UA_LOCK_ASSERT(&server->serviceMutex);
    if(readerGroup->config.name.length > 512)
        return UA_STATUSCODE_BADCONFIGURATIONERROR;
    char rgName[513];
    memcpy(rgName, readerGroup->config.name.data, readerGroup->config.name.length);
    rgName[readerGroup->config.name.length] = '\0';

    UA_ObjectAttributes object_attr = UA_ObjectAttributes_default;
    object_attr.displayName = UA_LOCALIZEDTEXT("", rgName);
    UA_StatusCode retVal =
        addNode(server, UA_NODECLASS_OBJECT, UA_NODEID_NUMERIC(1, 0), /* create an id */
                readerGroup->linkedConnection->head.identifier,
                UA_NS0ID(HASCOMPONENT),
                UA_QUALIFIEDNAME(0, rgName), UA_NS0ID(READERGROUPTYPE),
                &object_attr, &UA_TYPES[UA_TYPES_OBJECTATTRIBUTES],
                NULL, &readerGroup->head.identifier);

    UA_NodeId statusIdNode = 
        findSingleChildNode(server, UA_QUALIFIEDNAME(0, "Status"),
                            UA_NS0ID(HASCOMPONENT), readerGroup->head.identifier);

    if(UA_NodeId_isNull(&statusIdNode))
        return UA_STATUSCODE_BADNOTFOUND;

    UA_NodeId stateIdNode = 
        findSingleChildNode(server, UA_QUALIFIEDNAME(0, "State"),
                            UA_NS0ID(HASCOMPONENT), statusIdNode);

    if(UA_NodeId_isNull(&stateIdNode))
        return UA_STATUSCODE_BADNOTFOUND;

    UA_DataSource stateDataSource;
    stateDataSource.read = pubSubStateVariableDataSourceRead;
    stateDataSource.write = NULL;
    retVal |= setVariableNode_callbackValueSourceEx(server, stateIdNode, stateDataSource, NULL, true);

    if(server->config.pubSubConfig.enableInformationModelMethods) {
        retVal |= addRef(server, readerGroup->head.identifier, UA_NS0ID(HASCOMPONENT),
                         UA_NS0ID(READERGROUPTYPE_ADDDATASETREADER), true);
        retVal |= addRef(server, readerGroup->head.identifier, UA_NS0ID(HASCOMPONENT),
                         UA_NS0ID(READERGROUPTYPE_REMOVEDATASETREADER), true);
        retVal |= addRef(server, statusIdNode, UA_NS0ID(HASCOMPONENT), 
                        UA_NS0ID(PUBSUBSTATUSTYPE_ENABLE), true);
        retVal |= addRef(server, statusIdNode, UA_NS0ID(HASCOMPONENT), 
                        UA_NS0ID(PUBSUBSTATUSTYPE_DISABLE), true);
    }
    return retVal;
}

static UA_StatusCode
addReaderGroupAction(UA_Server *server,
                     const UA_NodeId *sessionId, void *sessionContext,
                     const UA_NodeId *methodId, void *methodContext,
                     const UA_NodeId *objectId, void *objectContext,
                     size_t inputSize, const UA_Variant *input,
                     size_t outputSize, UA_Variant *output) {
    UA_LOCK_ASSERT(&server->serviceMutex);

    UA_StatusCode res = checkMethodArgumentCounts(inputSize, 1, outputSize, 1);
    if(res != UA_STATUSCODE_GOOD)
        return res;
    if(!UA_Variant_hasScalarType(
           &input[0], &UA_TYPES[UA_TYPES_READERGROUPDATATYPE]))
        return UA_STATUSCODE_BADTYPEMISMATCH;

    UA_StatusCode retVal = UA_STATUSCODE_GOOD;
    UA_ReaderGroupDataType *readerGroup = ((UA_ReaderGroupDataType *) input->data);
    UA_NodeId readerGroupId;
    retVal |= addReaderGroupConfig(server, *objectId, readerGroup, &readerGroupId);
    if(retVal != UA_STATUSCODE_GOOD) {
        UA_LOG_ERROR(server->config.logging, UA_LOGCATEGORY_SERVER, "addReaderGroup failed");
        return retVal;
    }

    /* TODO: Need to handle the UA_Server_enableReaderGroup based on
     * the status variable in information model */

    UA_Variant_setScalarCopy(output, &readerGroupId, &UA_TYPES[UA_TYPES_NODEID]);
    return retVal;
}

/**********************************************/
/*               DataSetWriter                */
/**********************************************/

UA_StatusCode
addDataSetWriterRepresentation(UA_Server *server, UA_DataSetWriter *dataSetWriter) {

    UA_LOCK_ASSERT(&server->serviceMutex);

    UA_StatusCode retVal = UA_STATUSCODE_GOOD;
    if(dataSetWriter->config.name.length > 512)
        return UA_STATUSCODE_BADOUTOFMEMORY;

    char dswName[513];
    memcpy(dswName, dataSetWriter->config.name.data, dataSetWriter->config.name.length);
    dswName[dataSetWriter->config.name.length] = '\0';

    UA_ObjectAttributes object_attr = UA_ObjectAttributes_default;
    object_attr.displayName = UA_LOCALIZEDTEXT("", dswName);
    retVal =
        addNode(server, UA_NODECLASS_OBJECT, UA_NODEID_NUMERIC(1, 0), /* create an id */
                dataSetWriter->linkedWriterGroup->head.identifier, UA_NS0ID(HASDATASETWRITER),
                UA_QUALIFIEDNAME(0, dswName), UA_NS0ID(DATASETWRITERTYPE), &object_attr,
                &UA_TYPES[UA_TYPES_OBJECTATTRIBUTES],
                     NULL, &dataSetWriter->head.identifier);

    /* A null connected dataset configures a heartbeat writer. */
    if(dataSetWriter->connectedDataSet) {
        retVal |= addRef(server, dataSetWriter->connectedDataSet->head.identifier,
                         UA_NS0ID(DATASETTOWRITER), dataSetWriter->head.identifier, true);
    }

    UA_NodeId dataSetWriterIdNode =
        findSingleChildNode(server, UA_QUALIFIEDNAME(0, "DataSetWriterId"),
                            UA_NS0ID(HASPROPERTY), dataSetWriter->head.identifier);
    UA_NodeId keyFrameNode =
        findSingleChildNode(server, UA_QUALIFIEDNAME(0, "KeyFrameCount"),
                            UA_NS0ID(HASPROPERTY), dataSetWriter->head.identifier);
    UA_NodeId dataSetFieldContentMaskNode =
        findSingleChildNode(server, UA_QUALIFIEDNAME(0, "DataSetFieldContentMask"),
                            UA_NS0ID(HASPROPERTY), dataSetWriter->head.identifier);

    UA_NodeId statusIdNode = 
        findSingleChildNode(server, UA_QUALIFIEDNAME(0, "Status"),
                            UA_NS0ID(HASCOMPONENT), dataSetWriter->head.identifier);
    
    if(UA_NodeId_isNull(&statusIdNode))
        return UA_STATUSCODE_BADNOTFOUND;

    UA_NodeId stateIdNode = 
        findSingleChildNode(server, UA_QUALIFIEDNAME(0, "State"),
                            UA_NS0ID(HASCOMPONENT), statusIdNode);

    /* TODO: The keyFrameNode is NULL here, should be check does not depend on
     * the pubsub changes */
    if(UA_NodeId_isNull(&dataSetWriterIdNode) ||
       UA_NodeId_isNull(&dataSetFieldContentMaskNode) ||
       UA_NodeId_isNull(&stateIdNode))
            return UA_STATUSCODE_BADNOTFOUND;

    retVal |= setPubSubPropertySource(server, dataSetWriterIdNode,
                                      UA_NS0ID_DATASETWRITERTYPE_DATASETWRITERID, false);

    UA_NodeId stateNodeId = findSingleChildNode(server, UA_QUALIFIEDNAME(0, "State"),
                                               UA_NS0ID(HASCOMPONENT), statusIdNode);
    if(!UA_NodeId_isNull(&stateNodeId)) {
        UA_DataSource stateDataSource;
        stateDataSource.read = pubSubStateVariableDataSourceRead;
        stateDataSource.write = NULL;
        retVal |= setVariableNode_callbackValueSourceEx(server, stateNodeId, stateDataSource, NULL, true);
    }

    UA_Variant value;
    UA_Variant_init(&value);
    /* DataSetWriterId is provided by the read-only callback above. */
    UA_Variant_setScalar(&value, &dataSetWriter->config.keyFrameCount,
                         &UA_TYPES[UA_TYPES_UINT32]);
    writeServerProperty(server, keyFrameNode, &value);

    UA_Variant_setScalar(&value, &dataSetWriter->config.dataSetFieldContentMask,
                         &UA_TYPES[UA_TYPES_DATASETFIELDCONTENTMASK]);
    writeServerProperty(server, dataSetFieldContentMaskNode, &value);

    object_attr.displayName = UA_LOCALIZEDTEXT("", "MessageSettings");
    retVal |= addNode(server, UA_NODECLASS_OBJECT, UA_NODEID_NUMERIC(1, 0),
                      dataSetWriter->head.identifier, UA_NS0ID(HASCOMPONENT),
                      UA_QUALIFIEDNAME(0, "MessageSettings"),
                      UA_NS0ID(UADPDATASETWRITERMESSAGETYPE), &object_attr,
                      &UA_TYPES[UA_TYPES_OBJECTATTRIBUTES],
                      NULL, NULL);
    if(server->config.pubSubConfig.enableInformationModelMethods) {
        retVal |= addRef(server, statusIdNode, UA_NS0ID(HASCOMPONENT), 
                        UA_NS0ID(PUBSUBSTATUSTYPE_ENABLE), true);
        retVal |= addRef(server, statusIdNode, UA_NS0ID(HASCOMPONENT), 
                        UA_NS0ID(PUBSUBSTATUSTYPE_DISABLE), true);
    }

    return retVal;
}

static UA_StatusCode
addDataSetWriterAction(UA_Server *server,
                       const UA_NodeId *sessionId, void *sessionContext,
                       const UA_NodeId *methodId, void *methodContext,
                       const UA_NodeId *objectId, void *objectContext,
                       size_t inputSize, const UA_Variant *input,
                       size_t outputSize, UA_Variant *output) {
    UA_LOCK_ASSERT(&server->serviceMutex);

    UA_StatusCode res = checkMethodArgumentCounts(inputSize, 1, outputSize, 1);
    if(res != UA_STATUSCODE_GOOD)
        return res;
    if(!UA_Variant_hasScalarType(
           &input[0], &UA_TYPES[UA_TYPES_DATASETWRITERDATATYPE]))
        return UA_STATUSCODE_BADTYPEMISMATCH;

    UA_NodeId dataSetWriterId;
    UA_DataSetWriterDataType *dataSetWriterData = (UA_DataSetWriterDataType *)input->data;
    UA_StatusCode retVal =
        addDataSetWriterConfig(server, objectId, dataSetWriterData, &dataSetWriterId);
    if(retVal != UA_STATUSCODE_GOOD) {
        UA_LOG_ERROR(server->config.logging, UA_LOGCATEGORY_SERVER,
                     "addDataSetWriter failed");
        return retVal;
    }

    UA_Variant_setScalarCopy(output, &dataSetWriterId, &UA_TYPES[UA_TYPES_NODEID]);
    return UA_STATUSCODE_GOOD;
}

static UA_StatusCode
removeDataSetWriterAction(UA_Server *server,
                          const UA_NodeId *sessionId, void *sessionContext,
                          const UA_NodeId *methodId, void *methodContext,
                          const UA_NodeId *objectId, void *objectContext,
                          size_t inputSize, const UA_Variant *input,
                          size_t outputSize, UA_Variant *output){
    UA_StatusCode res = checkMethodArgumentCounts(inputSize, 1, outputSize, 0);
    if(res != UA_STATUSCODE_GOOD)
        return res;
    if(!UA_Variant_hasScalarType(&input[0], &UA_TYPES[UA_TYPES_NODEID]))
        return UA_STATUSCODE_BADTYPEMISMATCH;
    UA_NodeId nodeToRemove = *((UA_NodeId *) input[0].data);
    UA_PubSubManager *psm = getPSM(server);
    if(!psm)
        return UA_STATUSCODE_BADINTERNALERROR;
    UA_DataSetWriter *dsw = UA_DataSetWriter_find(psm, nodeToRemove);
    if(!dsw || !dsw->linkedWriterGroup ||
       !UA_NodeId_equal(&dsw->linkedWriterGroup->head.identifier, objectId))
        return UA_STATUSCODE_BADNODEIDUNKNOWN;
    return UA_PubSubComponent_requestRemove(psm, &dsw->head);
}

/*************************************/
/*         PubSub configurator       */
/*************************************/

#ifdef UA_ENABLE_PUBSUB_FILE_CONFIG

/* Callback function that will be executed when the method "PubSub configurator
 * (replace config)" is called. */
static UA_StatusCode
UA_loadPubSubConfigMethodCallback(UA_Server *server,
                                  const UA_NodeId *sessionId, void *sessionContext,
                                  const UA_NodeId *methodId, void *methodContext,
                                  const UA_NodeId *objectId, void *objectContext,
                                  size_t inputSize, const UA_Variant *input,
                                  size_t outputSize, UA_Variant *output) {
    UA_LOCK_ASSERT(&server->serviceMutex);
    UA_StatusCode res = checkMethodArgumentCounts(inputSize, 1, outputSize, 0);
    if(res != UA_STATUSCODE_GOOD)
        return res;
    if(!UA_Variant_hasScalarType(&input[0], &UA_TYPES[UA_TYPES_BYTESTRING]))
        return UA_STATUSCODE_BADTYPEMISMATCH;
    UA_ByteString *inputStr = (UA_ByteString*)input->data;
    return loadPubSubConfigFromByteString(server, *inputStr);
}

static void
deletePubSubConfigMethodFinalize(void *application, void *context) {
    if(!application) {
        UA_free(context);
        return;
    }
    UA_PubSubManager *psm = (UA_PubSubManager *) application;
    UA_Server *server = psm->drv.server;
    lockServer(psm->drv.server);
    UA_StatusCode res = UA_PubSubManager_clear(psm);
    if(res == UA_STATUSCODE_BADWOULDBLOCK) {
        /* An SKS client still owns a key storage while its asynchronous
         * disconnect is completing. Retry the accepted delete operation after
         * callbacks have made progress instead of reporting success and
         * silently abandoning a partially cleared manager. */
        server->config.eventLoop->addDelayedCallback(server->config.eventLoop,
                                                     (UA_DelayedCallback*)context);
        unlockServer(server);
        return;
    }
    if(res != UA_STATUSCODE_GOOD)
        UA_LOG_ERROR(server->config.logging, UA_LOGCATEGORY_PUBSUB,
                     "Asynchronous PubSub configuration deletion failed: %s",
                     UA_StatusCode_name(res));
    psm->pendingConfigDelete = NULL;
    unlockServer(server);
    UA_free(context);
}

/* Callback function that will be executed when the method "PubSub configurator
 *  (delete config)" is called. */
static UA_StatusCode
UA_deletePubSubConfigMethodCallback(UA_Server *server,
                                    const UA_NodeId *sessionId, void *sessionContext,
                                    const UA_NodeId *methodId, void *methodContext,
                                    const UA_NodeId *objectId, void *objectContext,
                                    size_t inputSize, const UA_Variant *input,
                                    size_t outputSize, UA_Variant *output) {
    UA_LOCK_ASSERT(&server->serviceMutex);
    UA_StatusCode res = checkMethodArgumentCounts(inputSize, 0, outputSize, 0);
    if(res != UA_STATUSCODE_GOOD)
        return res;
    UA_PubSubManager *psm = getPSM(server);
    if(psm && !psm->pendingConfigDelete) {
        psm->drv.stop(&psm->drv);
        UA_DelayedCallback *dc = (UA_DelayedCallback*)UA_calloc(1, sizeof(UA_DelayedCallback));
        if(!dc)
            return UA_STATUSCODE_BADOUTOFMEMORY;
        dc->callback = deletePubSubConfigMethodFinalize;
        psm->pendingConfigDelete = dc;
        dc->application = psm;
        dc->context = dc;
        server->config.eventLoop->addDelayedCallback(psm->drv.server->config.eventLoop, dc);
    }

    return UA_STATUSCODE_GOOD;
}

#endif

UA_StatusCode
configurePubSubMethod(UA_Server *server, UA_NodeId id, UA_MethodCallback callback, UA_Boolean install) {
    if(install)
        return setMethodNode_callbackEx(server, id, callback, true);
    UA_Node *n = UA_NODESTORE_GET_EDIT_SELECTIVE(server, &id, 0, UA_REFERENCETYPESET_NONE,
                                                 UA_BROWSEDIRECTION_INVALID);
    if(n) {
        if(n->head.nodeClass == UA_NODECLASS_METHOD && n->methodNode.method == callback) {
            n->methodNode.method = NULL;
            if(n->head.ownerIndex == server->currentOwner)
                n->head.lockMask &= (UA_NodeLockMask)~UA_NODELOCK_CALLBACKS;
        }
        UA_NODESTORE_RELEASE(server, n);
    }
    return UA_STATUSCODE_GOOD;
}

static UA_StatusCode
configurePubSubCallbacks(UA_Server *server, UA_Boolean install) {
#ifdef UA_ENABLE_PUBSUB_FILE_CONFIG
    if(!install) {
        UA_PubSubManager *psm = getPSM(server);
        UA_StatusCode res = deletePubSubNode(psm, psm->loadConfigMethod);
        if(res == UA_STATUSCODE_GOOD)
            res = deletePubSubNode(psm, psm->deleteConfigMethod);
        if(res != UA_STATUSCODE_GOOD)
            return res;
        configurePubSubMethod(server, psm->loadConfigMethod, UA_loadPubSubConfigMethodCallback, false);
        configurePubSubMethod(server, psm->deleteConfigMethod, UA_deletePubSubConfigMethodCallback, false);
        UA_NodeId_clear(&psm->loadConfigMethod);
        UA_NodeId_clear(&psm->deleteConfigMethod);
        /* A queued delete releases its own allocation on the next iteration. */
        if(psm->pendingConfigDelete)
            psm->pendingConfigDelete->application = NULL;
    }
#endif
    static const struct {
        UA_UInt32 id;
        UA_MethodCallback callback;
    } methods[] = {
        {UA_NS0ID_PUBLISHSUBSCRIBE_ADDCONNECTION, addPubSubConnectionAction},
        {UA_NS0ID_PUBLISHSUBSCRIBE_REMOVECONNECTION, removeConnectionAction},
        {UA_NS0ID_DATASETFOLDERTYPE_ADDDATASETFOLDER, addDataSetFolderAction},
        {UA_NS0ID_DATASETFOLDERTYPE_REMOVEDATASETFOLDER, removeDataSetFolderAction},
        {UA_NS0ID_DATASETFOLDERTYPE_ADDPUBLISHEDDATAITEMS, addPublishedDataItemsAction},
        {UA_NS0ID_DATASETFOLDERTYPE_REMOVEPUBLISHEDDATASET, removePublishedDataSetAction},
        {UA_NS0ID_PUBLISHEDDATAITEMSTYPE_ADDVARIABLES, addVariablesAction},
        {UA_NS0ID_PUBLISHEDDATAITEMSTYPE_REMOVEVARIABLES, removeVariablesAction},
        {UA_NS0ID_PUBSUBCONNECTIONTYPE_ADDWRITERGROUP, addWriterGroupAction},
        {UA_NS0ID_PUBSUBCONNECTIONTYPE_ADDREADERGROUP, addReaderGroupAction},
        {UA_NS0ID_PUBSUBCONNECTIONTYPE_REMOVEGROUP, removeGroupAction},
        {UA_NS0ID_WRITERGROUPTYPE_ADDDATASETWRITER, addDataSetWriterAction},
        {UA_NS0ID_WRITERGROUPTYPE_REMOVEDATASETWRITER, removeDataSetWriterAction},
        {UA_NS0ID_READERGROUPTYPE_ADDDATASETREADER, addDataSetReaderAction},
        {UA_NS0ID_READERGROUPTYPE_REMOVEDATASETREADER, removeDataSetReaderAction},
        {UA_NS0ID_PUBLISHSUBSCRIBE_PUBSUBCONFIGURATION_RESERVEIDS, addReserveIdsAction},
        {UA_NS0ID_PUBSUBSTATUSTYPE_ENABLE, enablePubSubObjectAction},
        {UA_NS0ID_PUBSUBSTATUSTYPE_DISABLE, disablePubSubObjectAction},
    };
    UA_StatusCode res = UA_STATUSCODE_GOOD;
    if(!install || server->config.pubSubConfig.enableInformationModelMethods) {
        for(size_t i = 0; i < sizeof(methods) / sizeof(methods[0]); i++)
            res |= configurePubSubMethod(server, UA_NODEID_NUMERIC(0, methods[i].id),
                                         methods[i].callback, install);
#ifdef UA_ENABLE_PUBSUB_SKS
        res |= configurePubSubSKSMethods(server, install);
#endif
    }
    UA_NodeId state = UA_NS0ID(PUBLISHSUBSCRIBE_STATUS_STATE);
    if(install) {
        UA_CallbackValueSource source = {pubSubStateVariableDataSourceRead, NULL};
        res |= setVariableNode_callbackValueSourceEx(server, state, source, NULL, true);
    } else {
        UA_Node *n = UA_NODESTORE_GET_EDIT_SELECTIVE(server, &state, UA_NODEATTRIBUTESMASK_VALUE,
                                                     UA_REFERENCETYPESET_NONE, UA_BROWSEDIRECTION_INVALID);
        if(n) {
            UA_VariableNode *v = &n->variableNode;
            if(n->head.nodeClass == UA_NODECLASS_VARIABLE &&
               v->valueSourceType == UA_VALUESOURCETYPE_CALLBACK &&
               v->valueSource.callback.read == pubSubStateVariableDataSourceRead &&
               !v->valueSource.callback.write) {
                memset(&v->valueSource, 0, sizeof(v->valueSource));
                v->valueSourceType = UA_VALUESOURCETYPE_INTERNAL;
                if(n->head.ownerIndex == server->currentOwner)
                    n->head.lockMask &= (UA_NodeLockMask)~UA_NODELOCK_CALLBACKS;
            }
            UA_NODESTORE_RELEASE(server, n);
        }
    }
    return res;
}

UA_StatusCode
initPubSubNS0(UA_Server *server) {
    UA_LOCK_ASSERT(&server->serviceMutex);

    UA_StatusCode retVal = UA_STATUSCODE_GOOD;
    UA_String profileArray[1];
    profileArray[0] = UA_STRING("http://opcfoundation.org/UA-Profile/Transport/pubsub-udp-uadp");

    retVal |= writePubSubNs0VariableArray(server,
                                          UA_NS0ID(PUBLISHSUBSCRIBE_SUPPORTEDTRANSPORTPROFILES),
                                          profileArray, 1, &UA_TYPES[UA_TYPES_STRING]);

    if(server->config.pubSubConfig.enableInformationModelMethods) {
        for(size_t i = 0; i < sizeof(pubSubNs0References) / sizeof(pubSubNs0References[0]); i++) {
            UA_StatusCode res = addRef(server, UA_NODEID_NUMERIC(0, pubSubNs0References[i].source),
                                       UA_NS0ID(HASCOMPONENT),
                                       UA_NODEID_NUMERIC(0, pubSubNs0References[i].target), true);
            if(res == UA_STATUSCODE_GOOD)
                getPSM(server)->ns0References |= (UA_Byte)(1u << i);
            else if(res != UA_STATUSCODE_BADDUPLICATEREFERENCENOTALLOWED)
                retVal |= res;
        }
#ifdef UA_ENABLE_PUBSUB_FILE_CONFIG
        /* Adds method node to server. This method is used to load binary files for
         * PubSub configuration and delete / replace old PubSub configurations. */
        UA_Argument inputArgument;
        UA_Argument_init(&inputArgument);
        inputArgument.description = UA_LOCALIZEDTEXT("", "PubSub config binfile");
        inputArgument.name = UA_STRING("BinFile");
        inputArgument.dataType = UA_TYPES[UA_TYPES_BYTESTRING].typeId;
        inputArgument.valueRank = UA_VALUERANK_SCALAR;

        UA_MethodAttributes configAttr = UA_MethodAttributes_default;
        configAttr.description = UA_LOCALIZEDTEXT("","Load binary configuration file");
        configAttr.displayName = UA_LOCALIZEDTEXT("","LoadPubSubConfigurationFile");
        configAttr.executable = true;
        configAttr.userExecutable = true;
        UA_PubSubManager *psm = getPSM(server);
        retVal |= addMethodNode(server, true, UA_NODEID_NULL, UA_NS0ID(PUBLISHSUBSCRIBE),
                                UA_NS0ID(HASORDEREDCOMPONENT), UA_QUALIFIEDNAME(1, "PubSub configuration"),
                                &configAttr, UA_loadPubSubConfigMethodCallback,
                                1, &inputArgument, UA_NODEID_NULL, NULL,
                                0, NULL, UA_NODEID_NULL, NULL, NULL, &psm->loadConfigMethod);

        /* Adds method node to server. This method is used to delete the current
         * PubSub configuration. */
        configAttr.description = UA_LOCALIZEDTEXT("","Delete current PubSub configuration");
        configAttr.displayName = UA_LOCALIZEDTEXT("","DeletePubSubConfiguration");
        configAttr.executable = true;
        configAttr.userExecutable = true;
        retVal |= addMethodNode(server, true, UA_NODEID_NULL, UA_NS0ID(PUBLISHSUBSCRIBE),
                                UA_NS0ID(HASORDEREDCOMPONENT), UA_QUALIFIEDNAME(1, "Delete PubSub config"),
                                &configAttr, UA_deletePubSubConfigMethodCallback,
                                0, NULL, UA_NODEID_NULL, NULL,
                                0, NULL, UA_NODEID_NULL, NULL, NULL, &psm->deleteConfigMethod);
#endif
    } else {
        /* Remove methods */
        retVal |= deleteReference(server, UA_NS0ID(PUBLISHSUBSCRIBE),
                                  UA_NS0ID(HASCOMPONENT), true,
                                  UA_NS0EXID(PUBLISHSUBSCRIBE_ADDCONNECTION), false);
        retVal |= deleteReference(server, UA_NS0ID(PUBLISHSUBSCRIBE),
                                  UA_NS0ID(HASCOMPONENT), true,
                                  UA_NS0EXID(PUBLISHSUBSCRIBE_REMOVECONNECTION), false);
    }

    UA_WITH_NODEOWNER(server, UA_NODEOWNER_SERVER, retVal |= configurePubSubCallbacks(server, true));
    return retVal;
}

/* The two mandatory child nodes that describe the DataSet of a reader:
 *
 *   DataSetReader --HasProperty---> DataSetMetaData    (metadata)
 *                 --HasComponent--> SubscribedDataSet  (object)
 *
 * They exist in one of two forms:
 * - Local: The reader has its own nodes. They are deleted when it is linked to a
 *   standalone DataSet and created again when it is unlinked.
 * - Shared: The reader is linked to a standalone DataSet and references the
 *   nodes of that DataSet. Only the references are added and removed.
 *
 * While the link changes, the old and the new nodes can both be children of the
 * reader. Then the browse path is ambiguous. So look up the NodeIds before the
 * change and use only them from there. */
typedef struct {
    UA_NodeId metadata;
    UA_NodeId object;
} DataSetNodes;

static void
clearDataSetNodes(DataSetNodes *nodes) {
    UA_NodeId_clear(&nodes->metadata);
    UA_NodeId_clear(&nodes->object);
}

static UA_StatusCode
findDataSetNodes(UA_Server *server, UA_NodeId parent, DataSetNodes *nodes) {
    nodes->metadata = findSingleChildNode(server, UA_QUALIFIEDNAME(0, "DataSetMetaData"),
                                          UA_NS0ID(HASPROPERTY), parent);
    nodes->object = findSingleChildNode(server, UA_QUALIFIEDNAME(0, "SubscribedDataSet"),
                                        UA_NS0ID(HASCOMPONENT), parent);
    if(UA_NodeId_isNull(&nodes->metadata) || UA_NodeId_isNull(&nodes->object))
        return UA_STATUSCODE_BADNOTFOUND;
    return UA_STATUSCODE_GOOD;
}

static UA_StatusCode
addLocalMetadata(UA_Server *server, UA_NodeId readerId, UA_NodeId *id) {
    UA_VariableAttributes attr = UA_VariableAttributes_default;
    attr.displayName = UA_LOCALIZEDTEXT("", "DataSetMetaData");
    attr.dataType = UA_TYPES[UA_TYPES_DATASETMETADATATYPE].typeId;
    attr.valueRank = UA_VALUERANK_SCALAR;
    UA_StatusCode res = addNode(server, UA_NODECLASS_VARIABLE, UA_NODEID_NULL,
                                readerId, UA_NS0ID(HASPROPERTY),
                                UA_QUALIFIEDNAME(0, "DataSetMetaData"), UA_NS0ID(PROPERTYTYPE),
                                &attr, &UA_TYPES[UA_TYPES_VARIABLEATTRIBUTES], NULL, id);
    if(res == UA_STATUSCODE_GOOD)
        res = setPubSubPropertySource(server, *id, UA_NS0ID_DATASETREADERTYPE_DATASETMETADATA,
                                     false);
    return res;
}

static UA_StatusCode
addLocalNodes(UA_Server *server, UA_NodeId readerId, DataSetNodes *nodes) {
    UA_StatusCode res = addLocalMetadata(server, readerId, &nodes->metadata);
    if(res != UA_STATUSCODE_GOOD)
        return res;
    UA_ObjectAttributes attr = UA_ObjectAttributes_default;
    attr.displayName = UA_LOCALIZEDTEXT("", "SubscribedDataSet");
    return addNode(server, UA_NODECLASS_OBJECT, UA_NODEID_NULL, readerId,
                   UA_NS0ID(HASCOMPONENT), UA_QUALIFIEDNAME(0, "SubscribedDataSet"),
                   UA_NS0ID(SUBSCRIBEDDATASETTYPE), &attr, &UA_TYPES[UA_TYPES_OBJECTATTRIBUTES],
                   NULL, &nodes->object);
}

static UA_StatusCode
checkSharedRefs(UA_Server *server, UA_NodeId readerId, const DataSetNodes *nodes,
                UA_Boolean add) {
    UA_StatusCode res = checkReferenceChange(server, readerId, UA_NS0ID(HASPROPERTY),
                                             nodes->metadata, add);
    if(res != UA_STATUSCODE_GOOD)
        return res;
    return checkReferenceChange(server, readerId, UA_NS0ID(HASCOMPONENT), nodes->object, add);
}

static UA_StatusCode
removeSharedRefs(UA_Server *server, UA_NodeId readerId, const DataSetNodes *nodes) {
    UA_StatusCode res = deleteReference(server, readerId, UA_NS0ID(HASPROPERTY), true,
                                        UA_NODEID2EXPANDEDNODEID(nodes->metadata), true);
    recordFirstFailure(&res, deleteReference(server, readerId, UA_NS0ID(HASCOMPONENT), true,
                                             UA_NODEID2EXPANDEDNODEID(nodes->object), true));
    return res;
}

static UA_StatusCode
addSharedRefs(UA_Server *server, UA_NodeId readerId, const DataSetNodes *nodes) {
    UA_StatusCode res = addRef(server, readerId, UA_NS0ID(HASPROPERTY), nodes->metadata, true);
    if(res != UA_STATUSCODE_GOOD)
        return res;
    res = addRef(server, readerId, UA_NS0ID(HASCOMPONENT), nodes->object, true);
    if(res != UA_STATUSCODE_GOOD)
        deleteReference(server, readerId, UA_NS0ID(HASPROPERTY), true,
                        UA_NODEID2EXPANDEDNODEID(nodes->metadata), true);
    return res;
}

static UA_StatusCode
deleteLocalNodes(UA_Server *server, const DataSetNodes *nodes) {
    UA_StatusCode res = UA_STATUSCODE_GOOD;
    if(!UA_NodeId_isNull(&nodes->metadata))
        res = deletePubSubNode(getPSM(server), nodes->metadata);
    if(!UA_NodeId_isNull(&nodes->object))
        recordFirstFailure(&res, deletePubSubNode(getPSM(server), nodes->object));
    return res;
}

/* Everything the application can reject comes first. Then check the state, as
 * the callbacks can change the configuration. No callback runs from there until
 * the new configuration is committed. The destructors of the old nodes come
 * last. */
UA_StatusCode
relinkReader(UA_PubSubManager *psm, UA_DataSetReader *reader,
             UA_SubscribedDataSet *next, UA_DataSetReaderConfig *config) {
    UA_Server *server = psm->drv.server;
    UA_LOCK_ASSERT(&server->serviceMutex);

    /* The change below needs a slot in the session stack. The callbacks leave
     * the stack as it is, so checking once is enough. */
    UA_StatusCode res = pushSession(server, &server->adminSession);
    if(res != UA_STATUSCODE_GOOD)
        return res;
    popSession(server);

    UA_SubscribedDataSet *previous = reader->connectedDataSet;
    const UA_NodeId id = reader->head.identifier;
    DataSetNodes oldNodes = {0}, newNodes = {0};
    res = findDataSetNodes(server, id, &oldNodes);
    if(res == UA_STATUSCODE_GOOD && next)
        res = findDataSetNodes(server, next->head.identifier, &newNodes);
    if(res != UA_STATUSCODE_GOOD)
        goto done;

    /* Check the permissions of the caller. Creating the local nodes includes
     * the check and runs their constructors. */
    if(previous) {
        res = checkSharedRefs(server, id, &oldNodes, false);
    } else {
        res = checkPubSubNodeRemoval(psm, oldNodes.metadata);
        if(res == UA_STATUSCODE_GOOD)
            res = checkPubSubNodeRemoval(psm, oldNodes.object);
    }
    if(res != UA_STATUSCODE_GOOD)
        goto done;
    if(next)
        res = checkSharedRefs(server, id, &newNodes, true);
    else
        UA_WITH_PUBSUB_OWNER(server, res, addLocalNodes(server, id, &newNodes));

    if(res == UA_STATUSCODE_GOOD)
        res = UA_DataSetReader_checkRelink(psm, reader, previous, next);

    /* The caller has the permission. The admin session skips the callbacks of
     * the AccessControl. */
    pushSession(server, &server->adminSession);
    beginModelChange(server);
    if(res == UA_STATUSCODE_GOOD && next)
        res = addSharedRefs(server, id, &newNodes);

    UA_StatusCode cleanup = UA_STATUSCODE_GOOD;
    if(res == UA_STATUSCODE_GOOD) {
        if(previous)
            cleanup = removeSharedRefs(server, id, &oldNodes);
        UA_DataSetReader_commitConfig(reader, next, config);
        if(!previous)
            cleanup = deleteLocalNodes(server, &oldNodes);
    } else if(!next) {
        cleanup = deleteLocalNodes(server, &newNodes);
    }
    endModelChange(server);
    popSession(server);
    if(cleanup != UA_STATUSCODE_GOOD)
        UA_LOG_ERROR(psm->logging, UA_LOGCATEGORY_PUBSUB,
                     "Could not remove all unused nodes of the DataSetReader (%s)",
                     UA_StatusCode_name(cleanup));
 done:
    clearDataSetNodes(&oldNodes);
    clearDataSetNodes(&newNodes);
    return res;
}

#endif /* UA_ENABLE_PUBSUB_INFORMATIONMODEL */
