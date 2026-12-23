/* This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/. */

#include "pubsub_publisher_fixture.h"

static UA_NodeId
setLocalTarget(UA_NodeId id) {
    UA_NodeId target = addInteger("local target", 0);
    ck_assert_uint_eq(UA_Server_writeAccessLevel(server, target, UA_ACCESSLEVELMASK_READ |
        UA_ACCESSLEVELMASK_WRITE | UA_ACCESSLEVELMASK_STATUSWRITE), UA_STATUSCODE_GOOD);
    UA_FieldTargetDataType tv = reader->config.subscribedDataSet.target.targetVariables[0];
    tv.targetNodeId = target;
    ck_assert_uint_eq(UA_Server_setDataSetReaderTargetVariables(server, id, 1, &tv),
                      UA_STATUSCODE_GOOD);
    return target;
}

START_TEST(StandaloneConfigurationContract) {
    UA_SubscribedDataSetConfig data = {0};
    data.name = UA_STRING("Standalone");
    data.dataSetMetaData = reader->config.dataSetMetaData;
    data.subscribedDataSet.target = reader->config.subscribedDataSet.target;
    UA_NodeId id;
    ck_assert_uint_eq(UA_Server_addSubscribedDataSet(server, &data, &id), UA_STATUSCODE_GOOD);
    UA_SubscribedDataSetConfig snapshot;
    ck_assert_uint_eq(UA_Server_getSubscribedDataSetConfig(server, id, &snapshot),
                      UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(UA_Server_updateSubscribedDataSetConfig(server, id, &snapshot),
                      UA_STATUSCODE_GOOD);
    UA_SubscribedDataSetConfig_clear(&snapshot);

    UA_StatusCode expected = UA_STATUSCODE_BADINVALIDARGUMENT;
    switch(_i) {
    case 0: expected = UA_STATUSCODE_BADBROWSENAMEDUPLICATED; break;
    case 1: data.name = UA_STRING_NULL; break;
    case 2: data.subscribedDataSet.target.targetVariablesSize = 0; break;
    case 3: data.dataSetMetaData.fieldsSize = 0; break;
    case 4:
        UA_DataSetMetaDataType_init(&data.dataSetMetaData);
        UA_TargetVariablesDataType_init(&data.subscribedDataSet.target);
        data.subscribedDataSetType = UA_PUBSUB_SDS_MIRROR;
        break;
    case 5: data.dataSetMetaData.fields = NULL; break;
    case 6: data.subscribedDataSet.target.targetVariables = NULL; break;
    case 7: data.dataSetMetaData.fields = (UA_FieldMetaData*)UA_EMPTY_ARRAY_SENTINEL; break;
    }
    if(_i != 0)
        ck_assert_uint_eq(UA_Server_updateSubscribedDataSetConfig(server, id, &data), expected);
    if(_i > 1)
        data.name = UA_STRING("Invalid");
    UA_NodeId rejected = UA_NODEID_NULL;
    ck_assert_uint_eq(UA_Server_addSubscribedDataSet(server, &data, &rejected), expected);
    ck_assert(UA_NodeId_isNull(&rejected));
    UA_PubSubManager *psm = getPSM(server);
    UA_SubscribedDataSet *original = UA_SubscribedDataSet_findByName(psm, UA_STRING("Standalone"));
    ck_assert_ptr_nonnull(original);
    ck_assert_ptr_eq(original, UA_SubscribedDataSet_find(psm, id));
    ck_assert_ptr_eq(TAILQ_FIRST(&psm->subscribedDataSets), original);
    ck_assert_ptr_null(TAILQ_NEXT(original, listEntry));
    ck_assert_uint_eq(UA_Server_removeSubscribedDataSet(server, id), UA_STATUSCODE_GOOD);
    addStandalone("Standalone", UA_NODEID_NULL);
} END_TEST

START_TEST(UnsupportedReaderMapping) {
    UA_NodeId id = reader->head.identifier;
    ck_assert_uint_eq(UA_Server_disableReaderGroup(server, readerGroup->head.identifier),
                      UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(UA_Server_disableDataSetReader(server, id), UA_STATUSCODE_GOOD);
    UA_DataSetReaderConfig config = {0};
    config.name = UA_STRING("Mirror");
    config.subscribedDataSetType = UA_PUBSUB_SDS_MIRROR;
    UA_NodeId rejected = UA_NODEID_NULL;
    ck_assert_uint_eq(UA_Server_addDataSetReader(server, readerGroup->head.identifier,
                                                 &config, &rejected),
                      UA_STATUSCODE_BADINVALIDARGUMENT);
    ck_assert(UA_NodeId_isNull(&rejected));
    ck_assert_uint_eq(UA_Server_updateDataSetReaderConfig(server, id, &config),
                      UA_STATUSCODE_BADINVALIDARGUMENT);
    ck_assert_uint_eq(readerGroup->readersCount, 1);
    ck_assert_uint_eq(reader->config.subscribedDataSetType, UA_PUBSUB_SDS_TARGET);
    ck_assert_uint_eq(reader->config.subscribedDataSet.target.targetVariablesSize, 1);
} END_TEST

static unsigned targetChecks;

static UA_Byte
countTargetChecks(UA_Server *s, UA_AccessControl *ac, const UA_NodeId *sessionId,
                  void *sessionContext, const UA_NodeId *id, void *context) {
    if(UA_NodeId_equal(id, &targetId))
        targetChecks++;
    return UA_ACCESSLEVELMASK_READ | UA_ACCESSLEVELMASK_WRITE;
}

START_TEST(MappingCheckedOnce) {
    linkSubscribedDataSet(UA_NODEID_NULL);
    UA_NodeId id = reader->head.identifier;
    ck_assert_uint_eq(UA_Server_disableDataSetReader(server, id), UA_STATUSCODE_GOOD);
    UA_NodeId caller = newSession();
    server->config.accessControl.getUserAccessLevel = countTargetChecks;
    targetChecks = 0;
    ck_assert_uint_eq(UA_Server_pushSession(server, &caller), UA_STATUSCODE_GOOD);
    if(_i == 0) {
        UA_SubscribedDataSet *sds = reader->connectedDataSet;
        UA_SubscribedDataSetConfig data = sds->config;
        data.dataSetMetaData.configurationVersion.minorVersion++;
        ck_assert_uint_eq(UA_Server_updateSubscribedDataSetConfig(server, sds->head.identifier,
                                                                  &data), UA_STATUSCODE_GOOD);
    } else {
        UA_DataSetReaderConfig config = reader->config;
        config.dataSetMetaData.configurationVersion.minorVersion++;
        ck_assert_uint_eq(UA_Server_updateDataSetReaderConfig(server, id, &config),
                          UA_STATUSCODE_GOOD);
    }
    ck_assert_uint_eq(UA_Server_popSession(server), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(targetChecks, 1);
    ck_assert_uint_eq(reader->config.dataSetMetaData.configurationVersion.minorVersion, 1);
} END_TEST

/* Compare the two DataSet configurations, not the reader's local mapping.
 * A session-only edit retains the local target. A mapping edit replaces it. */
START_TEST(StandaloneMappingUpdate) {
    setMode(1);
    linkSubscribedDataSet(newSession());
    UA_NodeId id = reader->head.identifier;
    ck_assert_uint_eq(UA_Server_disableDataSetReader(server, id), UA_STATUSCODE_GOOD);
    UA_NodeId local = setLocalTarget(id);
    UA_NodeId sdsId = reader->connectedDataSet->head.identifier;
    UA_SubscribedDataSetConfig update;
    ck_assert_uint_eq(UA_Server_getSubscribedDataSetConfig(server, sdsId, &update),
                      UA_STATUSCODE_GOOD);
    UA_NodeId target = local;
    if(_i == 0) {
        update.sessionId = newSession();
    } else if(_i == 1) {
        target = addInteger("replacement", 0);
        UA_NodeId *old = &update.subscribedDataSet.target.targetVariables[0].targetNodeId;
        UA_NodeId_clear(old);
        *old = target;
    } else {
        target = targetId;
        update.dataSetMetaData.configurationVersion.minorVersion++;
    }
    ck_assert_uint_eq(UA_Server_updateSubscribedDataSetConfig(server, sdsId, &update),
                      UA_STATUSCODE_GOOD);
    ck_assert(UA_DataSetMetaDataType_equal(&reader->config.dataSetMetaData,
                                          &update.dataSetMetaData));
    UA_SubscribedDataSetConfig_clear(&update);
    ck_assert_uint_eq(UA_Server_enableDataSetReader(server, id), UA_STATUSCODE_GOOD);
    processValue(56, UA_STATUSCODE_GOOD);
    assertNode(target, true, 56, UA_STATUSCODE_GOOD);
} END_TEST

#ifdef UA_ENABLE_PUBSUB_INFORMATIONMODEL
/* Each mandatory browse path must lead to exactly one driver-owned node,
 * including after a rejected edit. */
static UA_NodeId
mappingChild(UA_NodeId parent, UA_Boolean metadata) {
    UA_RelativePathElement element = {metadata ? UA_NS0ID(HASPROPERTY) : UA_NS0ID(HASCOMPONENT),
        false, false, UA_QUALIFIEDNAME(0, metadata ? "DataSetMetaData" : "SubscribedDataSet")};
    UA_BrowsePath path = {parent, {1, &element}};
    UA_BrowsePathResult result = UA_Server_translateBrowsePathToNodeIds(server, &path);
    ck_assert_uint_eq(result.statusCode, UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(result.targetsSize, 1);
    UA_NodeId id = result.targets[0].targetId.nodeId;
    UA_NodeId_init(&result.targets[0].targetId.nodeId);
    UA_BrowsePathResult_clear(&result);
    const void *owner = NULL;
    ck_assert_uint_eq(UA_Server_getNodeOwner(server, id, &owner), UA_STATUSCODE_GOOD);
    ck_assert_ptr_eq(owner, &getPSM(server)->drv);
    return id;
}

static void
checkMapping(UA_NodeId readerId, UA_NodeId dataSetId, UA_Boolean shared) {
    for(unsigned i = 0; i < 2; i++) {
        UA_NodeId actual = mappingChild(readerId, i != 0);
        UA_NodeId other = mappingChild(dataSetId, i != 0);
        ck_assert_uint_eq(UA_NodeId_equal(&actual, &other), shared);
        UA_NodeId_clear(&actual);
        UA_NodeId_clear(&other);
    }
}

static UA_StatusCode
changeLink(UA_NodeId id, UA_String name) {
    UA_DataSetReaderConfig config;
    ck_assert_uint_eq(UA_Server_getDataSetReaderConfig(server, id, &config), UA_STATUSCODE_GOOD);
    UA_String_clear(&config.linkedStandaloneSubscribedDataSetName);
    ck_assert_uint_eq(UA_String_copy(&name, &config.linkedStandaloneSubscribedDataSetName),
                      UA_STATUSCODE_GOOD);
    UA_StatusCode res = UA_Server_updateDataSetReaderConfig(server, id, &config);
    UA_DataSetReaderConfig_clear(&config);
    return res;
}

START_TEST(StandaloneBrowsePaths) {
    UA_NodeId id = reader->head.identifier;
    ck_assert_uint_eq(UA_Server_disableDataSetReader(server, id), UA_STATUSCODE_GOOD);
    UA_NodeId first = addStandalone("first", UA_NODEID_NULL);
    UA_NodeId second = addStandalone("second", UA_NODEID_NULL);

    checkMapping(id, first, false);
    ck_assert_uint_eq(changeLink(id, UA_STRING("first")), UA_STATUSCODE_GOOD);
    checkMapping(id, first, true);
    ck_assert_uint_eq(changeLink(id, UA_STRING("second")), UA_STATUSCODE_GOOD);
    checkMapping(id, second, true);
    checkMapping(id, first, false);
    ck_assert_uint_eq(changeLink(id, UA_STRING_NULL), UA_STATUSCODE_GOOD);
    checkMapping(id, second, false);

    UA_NodeId meta = mappingChild(id, true);
    UA_Variant value;
    ck_assert_uint_eq(UA_Server_readValue(server, meta, &value), UA_STATUSCODE_GOOD);
    ck_assert(UA_Variant_hasScalarType(&value, &UA_TYPES[UA_TYPES_DATASETMETADATATYPE]));
    ck_assert(UA_DataSetMetaDataType_equal((UA_DataSetMetaDataType*)value.data,
                                          &reader->config.dataSetMetaData));
    UA_Variant_clear(&value);
    UA_NodeId_clear(&meta);
    ck_assert_uint_eq(UA_Server_enableDataSetReader(server, id), UA_STATUSCODE_GOOD);
    processValue(79, UA_STATUSCODE_GOOD);
    assertTarget(true, 79, UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(UA_Server_disableDataSetReader(server, id), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(changeLink(id, UA_STRING("first")), UA_STATUSCODE_GOOD);
    checkMapping(id, first, true);
    ck_assert_uint_eq(UA_Server_disableReaderGroup(server, readerGroup->head.identifier),
                      UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(UA_Server_removeDataSetReader(server, id), UA_STATUSCODE_GOOD);
    UA_NodeId child = mappingChild(first, false);
    UA_NodeId_clear(&child);
    reader = NULL;
} END_TEST

static UA_Boolean
rejectComponentNode(UA_Server *s, UA_AccessControl *ac, const UA_NodeId *sessionId,
                    void *context, const UA_AddNodesItem *item) {
    return item->nodeClass != UA_NODECLASS_OBJECT;
}

static UA_Boolean
rejectComponentLink(UA_Server *s, UA_AccessControl *ac, const UA_NodeId *sessionId,
                    void *context, const UA_AddReferencesItem *item) {
    UA_NodeId type = UA_NS0ID(HASCOMPONENT);
    return !UA_NodeId_equal(&item->referenceTypeId, &type);
}

static UA_Boolean
rejectComponentUnlink(UA_Server *s, UA_AccessControl *ac, const UA_NodeId *sessionId,
                      void *context, const UA_DeleteReferencesItem *item) {
    UA_NodeId type = UA_NS0ID(HASCOMPONENT);
    return !UA_NodeId_equal(&item->referenceTypeId, &type);
}

/* Reject the second node or reference in each direction. Check both the runtime link and
 * the externally visible references, then retry in the original session. */
START_TEST(RejectedMappingEdit) {
    UA_NodeId id = reader->head.identifier;
    ck_assert_uint_eq(UA_Server_disableDataSetReader(server, id), UA_STATUSCODE_GOOD);
    UA_NodeId sds = addStandalone("standalone", UA_NODEID_NULL);
    UA_String name = UA_STRING("standalone");
    UA_NodeId replacement = UA_NODEID_NULL;
    if(_i) {
        ck_assert_uint_eq(changeLink(id, name), UA_STATUSCODE_GOOD);
        name = UA_STRING_NULL;
    }
    if(_i == 3) {
        replacement = addStandalone("replacement", UA_NODEID_NULL);
        name = UA_STRING("replacement");
    }
    UA_SubscribedDataSet *original = reader->connectedDataSet;
    UA_NodeId caller = newSession();
    if(_i == 0)
        server->config.accessControl.allowAddReference = rejectComponentLink;
    else if(_i == 1)
        server->config.accessControl.allowAddNode = rejectComponentNode;
    else
        server->config.accessControl.allowDeleteReference = rejectComponentUnlink;
    ck_assert_uint_eq(UA_Server_pushSession(server, &caller), UA_STATUSCODE_GOOD);
    UA_StatusCode res = changeLink(id, name);
    ck_assert_uint_eq(UA_Server_popSession(server), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(res, UA_STATUSCODE_BADUSERACCESSDENIED);
    ck_assert_ptr_eq(reader->connectedDataSet, original);
    checkMapping(id, sds, _i != 0);
    ck_assert_uint_eq(changeLink(id, name), UA_STATUSCODE_GOOD);
    checkMapping(id, sds, _i == 0);
    if(_i == 3)
        checkMapping(id, replacement, true);
} END_TEST

/* A full session stack rejects the change before anything is modified */
START_TEST(MappingStackLimit) {
    UA_NodeId id = reader->head.identifier;
    ck_assert_uint_eq(UA_Server_disableDataSetReader(server, id), UA_STATUSCODE_GOOD);
    UA_NodeId first = addStandalone("first", UA_NODEID_NULL);
    UA_NodeId next = addStandalone("next", UA_NODEID_NULL);
    if(_i)
        ck_assert_uint_eq(changeLink(id, UA_STRING("first")), UA_STATUSCODE_GOOD);
    UA_SubscribedDataSet *original = reader->connectedDataSet;
    UA_NodeId caller = newSession();
    server->config.accessControl.allowAddReference = rejectComponentLink;
    for(size_t i = 0; i < UA_SESSIONSTACK_MAX; i++)
        ck_assert_uint_eq(UA_Server_pushSession(server, &caller), UA_STATUSCODE_GOOD);

    ck_assert_uint_eq(changeLink(id, UA_STRING("next")), UA_STATUSCODE_BADTOOMANYOPERATIONS);
    ck_assert_uint_eq(server->sessionStackDepth, UA_SESSIONSTACK_MAX);
    ck_assert_ptr_eq(reader->connectedDataSet, original);
    checkMapping(id, first, _i != 0);

    ck_assert_uint_eq(UA_Server_popSession(server), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(changeLink(id, UA_STRING("next")), UA_STATUSCODE_BADUSERACCESSDENIED);
    checkCurrentSession(caller);
    ck_assert_ptr_eq(reader->connectedDataSet, original);
    checkMapping(id, first, _i != 0);
    for(size_t i = 1; i < UA_SESSIONSTACK_MAX; i++)
        ck_assert_uint_eq(UA_Server_popSession(server), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(changeLink(id, UA_STRING("next")), UA_STATUSCODE_GOOD);
    checkMapping(id, next, true);
} END_TEST

static UA_StatusCode (*removeNode)(UA_Nodestore *, const UA_NodeId *);
static unsigned removals;

/* Report a late failure on the first removal. Keep the fixture clean by
 * completing the actual nodestore operation in both calls. */
static UA_StatusCode
reportRemovalFailure(UA_Nodestore *ns, const UA_NodeId *id) {
    UA_StatusCode res = removeNode(ns, id);
    return ++removals == 1 ? UA_STATUSCODE_BADINTERNALERROR : res;
}

/* Failing to remove unused nodes changes neither the result nor the link. The
 * nodes are left over from a rejected creation or from the previous mapping. */
START_TEST(LocalMappingCleanupFailure) {
    UA_NodeId id = reader->head.identifier;
    ck_assert_uint_eq(UA_Server_disableDataSetReader(server, id), UA_STATUSCODE_GOOD);
    UA_NodeId sds = addStandalone("standalone", UA_NODEID_NULL);
    UA_String name = UA_STRING("standalone");
    if(_i == 0) {
        ck_assert_uint_eq(changeLink(id, name), UA_STATUSCODE_GOOD);
        name = UA_STRING_NULL;
    }
    UA_NodeId caller = newSession();
    server->config.accessControl.allowAddNode = rejectComponentNode;
    ck_assert_uint_eq(UA_Server_pushSession(server, &caller), UA_STATUSCODE_GOOD);
    UA_Nodestore *ns = server->config.nodestore;
    removeNode = ns->removeNode;
    removals = 0;
    ns->removeNode = reportRemovalFailure;
    UA_StatusCode res = changeLink(id, name);
    ns->removeNode = removeNode;
    ck_assert_uint_eq(UA_Server_popSession(server), UA_STATUSCODE_GOOD);
    ck_assert_uint_ge(removals, 1);
    ck_assert_uint_eq(res, _i == 0 ? UA_STATUSCODE_BADUSERACCESSDENIED : UA_STATUSCODE_GOOD);
    ck_assert_ptr_nonnull(reader->connectedDataSet);
    checkMapping(id, sds, true);
} END_TEST

static UA_NodeId interferingReader, interferingDataSet;
static int interference;

static void
interfere(void) {
    int action = interference;
    interference = -1; /* Only once */
    UA_StatusCode res = UA_STATUSCODE_GOOD;
    if(action == 0 || action == 1)
        res = UA_Server_enableDataSetReader(server, interferingReader);
    else if(action == 2)
        res = changeLink(interferingReader, UA_STRING("next"));
    else if(action == 3)
        res = UA_Server_removeSubscribedDataSet(server, interferingDataSet);
    else if(action == 4)
        res = UA_Server_removeDataSetReader(server, interferingReader);
    ck_assert_uint_eq(res, UA_STATUSCODE_GOOD);
}

static UA_Boolean
interfereAddReference(UA_Server *s, UA_AccessControl *ac, const UA_NodeId *sessionId,
                      void *context, const UA_AddReferencesItem *item) {
    interfere();
    return true;
}

static UA_Boolean
interfereAddNode(UA_Server *s, UA_AccessControl *ac, const UA_NodeId *sessionId,
                 void *context, const UA_AddNodesItem *item) {
    interfere();
    return true;
}

/* The AccessControl changes the reader or the DataSet during the update. The
 * update is rejected and what the callback did remains. */
START_TEST(RelinkInterference) {
    UA_NodeId id, other = UA_NODEID_NULL;
    ck_assert_uint_eq(UA_NodeId_copy(&reader->head.identifier, &id), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(UA_Server_disableDataSetReader(server, id), UA_STATUSCODE_GOOD);
    UA_NodeId next = addStandalone("next", UA_NODEID_NULL);
    UA_String name = UA_STRING("next");
    if(_i >= 2)
        ck_assert_uint_eq(UA_Server_disableReaderGroup(server, readerGroup->head.identifier),
                          UA_STATUSCODE_GOOD);
    if(_i == 2) {
        UA_DataSetReaderConfig config;
        ck_assert_uint_eq(UA_Server_getDataSetReaderConfig(server, id, &config),
                          UA_STATUSCODE_GOOD);
        config.enabled = false;
        config.dataSetWriterId++;
        ck_assert_uint_eq(UA_Server_addDataSetReader(server, readerGroup->head.identifier,
                                                     &config, &other), UA_STATUSCODE_GOOD);
        UA_DataSetReaderConfig_clear(&config);
    }
    if(_i == 1) {
        ck_assert_uint_eq(changeLink(id, name), UA_STATUSCODE_GOOD);
        name = UA_STRING_NULL;
    }

    interferingReader = (_i == 2) ? other : id;
    interferingDataSet = next;
    interference = _i;
    UA_NodeId caller = newSession();
    server->config.accessControl.allowAddReference = interfereAddReference;
    server->config.accessControl.allowAddNode = interfereAddNode;
    ck_assert_uint_eq(UA_Server_pushSession(server, &caller), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(changeLink(id, name), UA_STATUSCODE_BADINVALIDSTATE);
    ck_assert_uint_eq(UA_Server_popSession(server), UA_STATUSCODE_GOOD);
    ck_assert_int_eq(interference, -1);

    if(_i == 4) {
        reader = NULL;
        ck_assert_ptr_null(UA_SubscribedDataSet_find(getPSM(server), next)->connectedReader);
    } else {
        ck_assert_uint_eq(UA_PubSubState_isEnabled(reader->head.state), _i < 2);
        ck_assert_uint_eq(reader->connectedDataSet != NULL, _i == 1);
        if(_i != 3)
            checkMapping(id, next, _i == 1);
    }
    if(_i == 2) {
        /* Only one reader is linked. Nothing refers to the removed DataSet. */
        UA_DataSetReader *second = UA_DataSetReader_find(getPSM(server), other);
        ck_assert_ptr_eq(second->connectedDataSet->connectedReader, second);
        ck_assert_uint_eq(UA_Server_removeDataSetReader(server, id), UA_STATUSCODE_GOOD);
        reader = NULL;
        ck_assert_uint_eq(UA_Server_removeDataSetReader(server, other), UA_STATUSCODE_GOOD);
        ck_assert_uint_eq(UA_Server_removeSubscribedDataSet(server, next), UA_STATUSCODE_GOOD);
    }
    UA_NodeId_clear(&id);
} END_TEST

static UA_NodeId deletionTarget;
static unsigned deletionChecks;

static UA_Boolean
rejectAfterPreflight(UA_Server *s, UA_AccessControl *ac, const UA_NodeId *sessionId,
                     void *context, const UA_DeleteNodesItem *item) {
    return !UA_NodeId_equal(&item->nodeId, &deletionTarget) || ++deletionChecks == 1;
}

static UA_Boolean
rejectDeletionTarget(UA_Server *s, UA_AccessControl *ac, const UA_NodeId *sessionId,
                     void *context, const UA_DeleteNodesItem *item) {
    if(!UA_NodeId_equal(&item->nodeId, &deletionTarget))
        return true;
    deletionChecks++;
    return false;
}

/* The local nodes are neither removed nor recreated if one of them must stay.
 * Otherwise the permission is requested exactly once. */
START_TEST(RejectedLocalRemoval) {
    UA_NodeId id = reader->head.identifier;
    ck_assert_uint_eq(UA_Server_disableDataSetReader(server, id), UA_STATUSCODE_GOOD);
    UA_NodeId meta = mappingChild(id, true);
    UA_NodeId object = mappingChild(id, false);
    deletionTarget = (_i == 0) ? object : meta;
    deletionChecks = 0;
    UA_NodeId sds = addStandalone("standalone", UA_NODEID_NULL);
    UA_NodeId caller = newSession();
    server->config.accessControl.allowDeleteNode = rejectDeletionTarget;
    ck_assert_uint_eq(UA_Server_pushSession(server, &caller), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(changeLink(id, UA_STRING("standalone")), UA_STATUSCODE_BADUSERACCESSDENIED);
    checkCurrentSession(caller);
    ck_assert_uint_eq(deletionChecks, 1);
    ck_assert_ptr_null(reader->connectedDataSet);
    checkMapping(id, sds, false);
    UA_NodeId kept = mappingChild(id, true);
    ck_assert(UA_NodeId_equal(&meta, &kept));
    UA_NodeId_clear(&kept);
    kept = mappingChild(id, false);
    ck_assert(UA_NodeId_equal(&object, &kept));
    UA_NodeId_clear(&kept);

    deletionChecks = 0;
    server->config.accessControl.allowDeleteNode = rejectAfterPreflight;
    ck_assert_uint_eq(changeLink(id, UA_STRING("standalone")), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(deletionChecks, 1);
    ck_assert_uint_eq(UA_Server_popSession(server), UA_STATUSCODE_GOOD);
    checkMapping(id, sds, true);
    UA_NodeId_clear(&meta);
    UA_NodeId_clear(&object);
} END_TEST

/* A late veto must leave the reader pointing at both shared children.
 * Retrying DeleteNodes must not require a separate DeleteReferences grant. */
START_TEST(RejectedLinkedReaderRemoval) {
    UA_NodeId id = reader->head.identifier;
    ck_assert_uint_eq(UA_Server_disableDataSetReader(server, id), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(UA_Server_disableReaderGroup(server, readerGroup->head.identifier),
                      UA_STATUSCODE_GOOD);
    UA_NodeId sds = addStandalone("standalone", UA_NODEID_NULL);
    ck_assert_uint_eq(changeLink(id, UA_STRING("standalone")), UA_STATUSCODE_GOOD);
    UA_SubscribedDataSet *linked = reader->connectedDataSet;
    UA_NodeId caller = newSession();
    deletionTarget = id;
    deletionChecks = 0;
    UA_AccessControl *ac = &server->config.accessControl;
    ac->allowDeleteNode = rejectAfterPreflight;
    ck_assert_uint_eq(UA_Server_pushSession(server, &caller), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(UA_Server_removeDataSetReader(server, id), UA_STATUSCODE_BADUSERACCESSDENIED);
    ck_assert_uint_eq(deletionChecks, 2);
    ck_assert_ptr_eq(reader->connectedDataSet, linked);
    ck_assert_ptr_eq(linked->connectedReader, reader);
    checkMapping(id, sds, true);

    deletionTarget = UA_NODEID_NULL;
    ac->allowDeleteReference = rejectComponentUnlink;
    ck_assert_uint_eq(UA_Server_removeDataSetReader(server, id), UA_STATUSCODE_GOOD);
    reader = NULL;
    ck_assert_ptr_null(linked->connectedReader);
    ck_assert_uint_eq(UA_Server_popSession(server), UA_STATUSCODE_GOOD);
    for(unsigned i = 0; i < 2; i++) {
        UA_NodeId child = mappingChild(sds, i != 0);
        UA_NodeId_clear(&child);
    }
} END_TEST

static UA_Boolean
denyReaderDeletion(UA_Server *s, UA_AccessControl *ac, const UA_NodeId *sessionId,
                   void *context, const UA_DeleteNodesItem *item) {
    return false;
}

/* Invalid configuration must fail before registering a reader. Rejecting
 * it cannot depend on permission to delete an information-model node. */
START_TEST(RejectedStandaloneCreation) {
    readerGroup->head.state = UA_PUBSUBSTATE_DISABLED;
    UA_DataSetReaderConfig config = {0};
    config.name = UA_STRING("rejected reader");
    config.linkedStandaloneSubscribedDataSetName = UA_STRING("missing");
    size_t count = readerGroup->readersCount;
    UA_NodeId caller = newSession();
    server->config.accessControl.allowDeleteNode = denyReaderDeletion;
    ck_assert_uint_eq(UA_Server_pushSession(server, &caller), UA_STATUSCODE_GOOD);
    UA_StatusCode res = UA_Server_addDataSetReader(server, readerGroup->head.identifier,
                                                   &config, NULL);
    ck_assert_uint_eq(UA_Server_popSession(server), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(res, UA_STATUSCODE_BADNOTFOUND);
    ck_assert_uint_eq(readerGroup->readersCount, count);
} END_TEST
#endif

START_TEST(MissingReaderFields) {
    UA_NodeId id = reader->head.identifier;
    ck_assert_uint_eq(UA_Server_disableDataSetReader(server, id), UA_STATUSCODE_GOOD);
    UA_DataSetReaderConfig config = reader->config;
    config.dataSetFieldContentMask = UA_DATASETFIELDCONTENTMASK_RAWDATA;
    config.dataSetMetaData.fields = _i ? (UA_FieldMetaData*)UA_EMPTY_ARRAY_SENTINEL : NULL;
    ck_assert_uint_eq(UA_Server_updateDataSetReaderConfig(server, id, &config),
                      UA_STATUSCODE_BADINVALIDARGUMENT);
    ck_assert_uint_eq(UA_Server_enableDataSetReader(server, id), UA_STATUSCODE_GOOD);
    processValue(46, UA_STATUSCODE_GOOD);
    assertTarget(true, 46, UA_STATUSCODE_GOOD);
} END_TEST

/* A rejected relink must leave both the effective mapping and the last
 * sample intact. A reader can override its standalone DataSet's targets. */
START_TEST(RejectedStandaloneUpdate) {
    setMode(1);
    linkSubscribedDataSet(newSession());
    UA_NodeId id = reader->head.identifier;
    UA_SubscribedDataSet *original = reader->connectedDataSet;
    UA_NodeId target = targetId;
    if(_i % 2) {
        ck_assert_uint_eq(UA_Server_disableDataSetReader(server, id), UA_STATUSCODE_GOOD);
        target = setLocalTarget(id);
        ck_assert_uint_eq(UA_Server_enableDataSetReader(server, id), UA_STATUSCODE_GOOD);
    }
    processValue(37, UA_STATUSCODE_GOOD);
    assertNode(target, true, 37, UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(UA_Server_disableDataSetReader(server, id), UA_STATUSCODE_GOOD);
    assertNode(target, true, 37, UA_STATUSCODE_UNCERTAINLASTUSABLEVALUE);

    UA_DataSetReaderConfig update;
    ck_assert_uint_eq(UA_Server_getDataSetReaderConfig(server, id, &update), UA_STATUSCODE_GOOD);
    UA_String_clear(&update.linkedStandaloneSubscribedDataSetName);
    update.linkedStandaloneSubscribedDataSetName = UA_STRING_ALLOC("replacement");
    UA_SubscribedDataSet *replacement = NULL;
    if(_i >= 2) {
        /* Lookup succeeds, but RawData requires a bounded string. */
        UA_SubscribedDataSetConfig sds = original->config;
        sds.name = update.linkedStandaloneSubscribedDataSetName;
        UA_FieldMetaData field = sds.dataSetMetaData.fields[0];
        field.builtInType = UA_NS0ID_STRING;
        field.dataType = UA_TYPES[UA_TYPES_STRING].typeId;
        sds.dataSetMetaData.fields = &field;
        UA_NodeId sdsId;
        ck_assert_uint_eq(UA_Server_addSubscribedDataSet(server, &sds, &sdsId), UA_STATUSCODE_GOOD);
        replacement = UA_SubscribedDataSet_find(getPSM(server), sdsId);
        ck_assert_ptr_nonnull(replacement);
        update.dataSetFieldContentMask = UA_DATASETFIELDCONTENTMASK_RAWDATA;
    }
    UA_StatusCode res = UA_Server_updateDataSetReaderConfig(server, id, &update);
    UA_DataSetReaderConfig_clear(&update);
    ck_assert_uint_eq(res, replacement ? UA_STATUSCODE_BADCONFIGURATIONERROR :
                      UA_STATUSCODE_BADNOTFOUND);
    if(replacement)
        ck_assert_ptr_null(replacement->connectedReader);
    ck_assert_ptr_eq(reader->connectedDataSet, original);
    ck_assert_ptr_eq(original->connectedReader, reader);
    ck_assert(UA_NodeId_equal(&reader->config.subscribedDataSet.target.targetVariables[0].targetNodeId,
                              &target));
    ck_assert_uint_eq(UA_Server_enableDataSetReader(server, id), UA_STATUSCODE_GOOD);
    processValue(48, UA_STATUSCODE_BADNOCOMMUNICATION);
    assertNode(target, true, 37, UA_STATUSCODE_UNCERTAINLASTUSABLEVALUE);
} END_TEST

START_TEST(SwitchStandaloneDataSet) {
    setMode(1);
    linkSubscribedDataSet(newSession());
    UA_NodeId id = reader->head.identifier;
    UA_SubscribedDataSet *original = reader->connectedDataSet;
    processValue(37, UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(UA_Server_disableDataSetReader(server, id), UA_STATUSCODE_GOOD);
    UA_SubscribedDataSetConfig sds = original->config;
    sds.name = UA_STRING("replacement");
    sds.sessionId = newSession();
    UA_NodeId sdsId;
    ck_assert_uint_eq(UA_Server_addSubscribedDataSet(server, &sds, &sdsId), UA_STATUSCODE_GOOD);
    UA_DataSetReaderConfig update = reader->config;
    update.linkedStandaloneSubscribedDataSetName = sds.name;
    UA_SubscribedDataSet *replacement = UA_SubscribedDataSet_find(getPSM(server), sdsId);
    ck_assert_ptr_nonnull(replacement);
#ifdef UA_ENABLE_PUBSUB_INFORMATIONMODEL
    /* Simulate a missing information-model node after the name lookup
     * succeeds. Restore the id and retry the same update below. */
    replacement->head.identifier = UA_NODEID_NUMERIC(1, UA_UINT32_MAX);
    UA_StatusCode res = UA_Server_updateDataSetReaderConfig(server, id, &update);
    replacement->head.identifier = sdsId;
    ck_assert_uint_eq(res, UA_STATUSCODE_BADNOTFOUND);
    ck_assert_ptr_null(replacement->connectedReader);
    ck_assert_ptr_eq(reader->connectedDataSet, original);
    ck_assert_ptr_eq(original->connectedReader, reader);
    ck_assert_uint_eq(UA_Server_enableDataSetReader(server, id), UA_STATUSCODE_GOOD);
    processValue(48, UA_STATUSCODE_BADNOCOMMUNICATION);
    assertTarget(true, 37, UA_STATUSCODE_UNCERTAINLASTUSABLEVALUE);
    ck_assert_uint_eq(UA_Server_disableDataSetReader(server, id), UA_STATUSCODE_GOOD);
#endif
    ck_assert_uint_eq(UA_Server_updateDataSetReaderConfig(server, id, &update), UA_STATUSCODE_GOOD);
    ck_assert_ptr_null(original->connectedReader);
    ck_assert_ptr_eq(reader->connectedDataSet, replacement);
    ck_assert_ptr_eq(replacement->connectedReader, reader);
    lockServer(server);
    ck_assert_uint_eq(UA_PubSubComponent_pushSession(server, &reader->head), UA_STATUSCODE_GOOD);
    checkCurrentSession(sds.sessionId);
    popSession(server);
    unlockServer(server);

    /* A committed change starts with the metadata default. */
    ck_assert_uint_eq(UA_Server_enableDataSetReader(server, id), UA_STATUSCODE_GOOD);
    processValue(48, UA_STATUSCODE_BADNOCOMMUNICATION);
    assertTarget(true, 0, UA_STATUSCODE_UNCERTAINLASTUSABLEVALUE);
} END_TEST

int main(void) {
    Suite *suite = suite_create("PubSub reader configuration");
    TCase *tc = tcase_create("Standalone DataSet configuration");
    tcase_add_checked_fixture(tc, setup, teardown);
    tcase_add_loop_test(tc, StandaloneConfigurationContract, 0, 8);
    tcase_add_test(tc, UnsupportedReaderMapping);
    tcase_add_loop_test(tc, MappingCheckedOnce, 0, 2);
    tcase_add_loop_test(tc, StandaloneMappingUpdate, 0, 3);
#ifdef UA_ENABLE_PUBSUB_INFORMATIONMODEL
    tcase_add_test(tc, StandaloneBrowsePaths);
    tcase_add_loop_test(tc, RejectedMappingEdit, 0, 4);
    tcase_add_loop_test(tc, RejectedLocalRemoval, 0, 2);
    tcase_add_loop_test(tc, MappingStackLimit, 0, 2);
    tcase_add_test(tc, RejectedLinkedReaderRemoval);
    tcase_add_loop_test(tc, LocalMappingCleanupFailure, 0, 2);
    tcase_add_loop_test(tc, RelinkInterference, 0, 5);
    tcase_add_test(tc, RejectedStandaloneCreation);
#endif
    tcase_add_loop_test(tc, MissingReaderFields, 0, 2);
    tcase_add_loop_test(tc, RejectedStandaloneUpdate, 0, 4);
    tcase_add_test(tc, SwitchStandaloneDataSet);
    suite_add_tcase(suite, tc);
    SRunner *runner = srunner_create(suite);
    srunner_set_fork_status(runner, CK_NOFORK);
    srunner_run_all(runner, CK_NORMAL);
    int failed = srunner_ntests_failed(runner);
    srunner_free(runner);
    return failed ? EXIT_FAILURE : EXIT_SUCCESS;
}
