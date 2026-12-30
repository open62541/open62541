/* This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/.
 *
 * Copyright 2026 (c) o6 Automation GmbH (Author: Andreas Ebner)
 */

/* Update of individual configuration elements with the C API. The rules are
 * those of the CloseAndUpdate Method (Part 14, 9.1.3.7.6). */

#include "pubsub_configuration_fixture.h"

#ifdef UA_ENABLE_ENCRYPTION
#include <open62541/plugin/securitypolicy_default.h>
#endif
#ifdef UA_ENABLE_PUBSUB_SKS
#include "ua_pubsub_keystorage.h"
#endif

#define ADD UA_PUBSUBCONFIGURATIONREFMASK_ELEMENTADD
#define MATCH UA_PUBSUBCONFIGURATIONREFMASK_ELEMENTMATCH
#define MODIFY UA_PUBSUBCONFIGURATIONREFMASK_ELEMENTMODIFY
#define REMOVE UA_PUBSUBCONFIGURATIONREFMASK_ELEMENTREMOVE
#define WRITER UA_PUBSUBCONFIGURATIONREFMASK_REFERENCEWRITER
#define READER UA_PUBSUBCONFIGURATIONREFMASK_REFERENCEREADER
#define WRITERGROUP UA_PUBSUBCONFIGURATIONREFMASK_REFERENCEWRITERGROUP
#define READERGROUP UA_PUBSUBCONFIGURATIONREFMASK_REFERENCEREADERGROUP
#define CONNECTION UA_PUBSUBCONFIGURATIONREFMASK_REFERENCECONNECTION
#define PUBLISHED UA_PUBSUBCONFIGURATIONREFMASK_REFERENCEPUBDATASET
#define SUBSCRIBED UA_PUBSUBCONFIGURATIONREFMASK_REFERENCESUBDATASET

#define UDP_PROFILE "http://opcfoundation.org/UA-Profile/Transport/pubsub-udp-uadp"

/* One element of every type. The strings and nested structures are static. */
typedef struct {
    UA_NetworkAddressUrlDataType address;
    UA_UInt32 publisherId;
    UA_PubSubConnectionDataType connection;
    UA_UadpWriterGroupMessageDataType message;
    UA_WriterGroupDataType writerGroup;
    UA_DataSetWriterDataType writer;
    UA_ReaderGroupDataType readerGroup;
    UA_DataSetReaderDataType reader;
    UA_StandaloneSubscribedDataSetRefDataType link;
    UA_FieldMetaData field;
    UA_PublishedVariableDataType variable;
    UA_PublishedDataItemsDataType items;
    UA_PublishedDataSetDataType published;
    UA_FieldTargetDataType target;
    UA_TargetVariablesDataType targets;
    UA_StandaloneSubscribedDataSetDataType subscribed;
    UA_PubSubConfiguration2DataType config;
} Elements;

static void
initElements(Elements *e) {
    memset(e, 0, sizeof(Elements));
    e->address.url = UA_STRING("opc.udp://224.0.0.22:4840/");
    e->publisherId = 23;
    e->field.name = UA_STRING("Value");
    e->field.dataType = UA_TYPES[UA_TYPES_INT32].typeId;
    e->field.builtInType = UA_NS0ID_INT32;
    e->field.valueRank = UA_VALUERANK_SCALAR;

    e->variable.publishedVariable = UA_NODEID_NUMERIC(1, 5000);
    e->variable.attributeId = UA_ATTRIBUTEID_VALUE;
    e->items.publishedDataSize = 1;
    e->items.publishedData = &e->variable;
    e->published.name = UA_STRING("Published");
    e->published.dataSetMetaData.name = UA_STRING("Published");
    e->published.dataSetMetaData.fieldsSize = 1;
    e->published.dataSetMetaData.fields = &e->field;
    UA_ExtensionObject_setValueNoDelete(&e->published.dataSetSource, &e->items,
                                       &UA_TYPES[UA_TYPES_PUBLISHEDDATAITEMSDATATYPE]);

    e->target.targetNodeId = UA_NODEID_NUMERIC(1, 5001);
    e->target.attributeId = UA_ATTRIBUTEID_VALUE;
    e->targets.targetVariablesSize = 1;
    e->targets.targetVariables = &e->target;
    e->subscribed.name = UA_STRING("Subscribed");
    e->subscribed.dataSetMetaData.fieldsSize = 1;
    e->subscribed.dataSetMetaData.fields = &e->field;
    UA_ExtensionObject_setValueNoDelete(&e->subscribed.subscribedDataSet, &e->targets,
                                       &UA_TYPES[UA_TYPES_TARGETVARIABLESDATATYPE]);

    initFileConnection(&e->connection, &e->address, &e->publisherId);
    e->connection.name = UA_STRING("Connection");
    e->connection.enabled = true;
    e->connection.writerGroupsSize = 1;
    e->connection.writerGroups = &e->writerGroup;
    e->connection.readerGroupsSize = 1;
    e->connection.readerGroups = &e->readerGroup;

    e->writerGroup.name = UA_STRING("WriterGroup");
    e->writerGroup.enabled = true;
    e->writerGroup.writerGroupId = 100;
    e->writerGroup.publishingInterval = 1000.0;
    UA_ExtensionObject_setValueNoDelete(&e->writerGroup.messageSettings, &e->message,
                                       &UA_TYPES[UA_TYPES_UADPWRITERGROUPMESSAGEDATATYPE]);
    e->writerGroup.dataSetWritersSize = 1;
    e->writerGroup.dataSetWriters = &e->writer;
    e->writer.name = UA_STRING("Writer");
    e->writer.enabled = true;
    e->writer.dataSetWriterId = 200;
    e->writer.keyFrameCount = 1;
    e->writer.dataSetName = e->published.name;

    e->readerGroup.name = UA_STRING("ReaderGroup");
    e->readerGroup.enabled = true;
    e->readerGroup.dataSetReadersSize = 1;
    e->readerGroup.dataSetReaders = &e->reader;
    e->reader.name = UA_STRING("Reader");
    e->reader.enabled = true;
    e->reader.writerGroupId = 100;
    e->reader.dataSetWriterId = 200;
    e->reader.dataSetMetaData = e->subscribed.dataSetMetaData;
    e->link.dataSetName = e->subscribed.name;
    UA_ExtensionObject_setValueNoDelete(&e->reader.subscribedDataSet, &e->link,
                                       &UA_TYPES[UA_TYPES_STANDALONESUBSCRIBEDDATASETREFDATATYPE]);

    e->config.enabled = true;
    e->config.publishedDataSetsSize = 1;
    e->config.publishedDataSets = &e->published;
    e->config.subscribedDataSetsSize = 1;
    e->config.subscribedDataSets = &e->subscribed;
    e->config.connectionsSize = 1;
    e->config.connections = &e->connection;
}

static UA_PubSubConfigurationRefDataType
ref(UA_UInt32 mask, UA_UInt16 connection, UA_UInt16 group, UA_UInt16 element) {
    UA_PubSubConfigurationRefDataType r = {mask, element, connection, group};
    return r;
}

/* The result of the last update */
static UA_PubSubConfigurationUpdateResult result;

static UA_StatusCode
update(const UA_PubSubConfiguration2DataType *config, size_t size,
       const UA_PubSubConfigurationRefDataType *refs, UA_Boolean complete) {
    UA_PubSubConfigurationUpdateResult_clear(&result);
    UA_StatusCode res =
        UA_Server_updatePubSubConfiguration(server, config, size, refs, complete, &result);
    if(res == UA_STATUSCODE_GOOD) {
        ck_assert_uint_eq(result.referencesResultsSize, size);
        ck_assert_uint_eq(result.configurationObjectsSize, size);
    }
    ck_assert(!getPSM(server)->updatingConfiguration);
    return res;
}

static void
updateGood(const UA_PubSubConfiguration2DataType *config, size_t size,
           const UA_PubSubConfigurationRefDataType *refs, UA_Boolean complete) {
    ck_assert_uint_eq(update(config, size, refs, complete), UA_STATUSCODE_GOOD);
    for(size_t i = 0; i < size; i++)
        ck_assert_msg(result.referencesResults[i] == UA_STATUSCODE_GOOD, "Reference %u: %s",
                      (unsigned)i, UA_StatusCode_name(result.referencesResults[i]));
    ck_assert(result.changesApplied);
}

/* A single operation */
static UA_StatusCode
updateOne(const UA_PubSubConfiguration2DataType *config, UA_UInt32 mask, UA_Boolean complete) {
    UA_PubSubConfigurationRefDataType r = ref(mask, 0, 0, 0);
    ck_assert_uint_eq(update(config, 1, &r, complete), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(result.changesApplied, result.referencesResults[0] == UA_STATUSCODE_GOOD);
    return result.referencesResults[0];
}

static void
addAll(Elements *e) {
    /* Children before parents to check the order */
    UA_PubSubConfigurationRefDataType refs[7] = {
        ref(ADD | WRITER, 0, 0, 0), ref(ADD | READER, 0, 0, 0),
        ref(ADD | READERGROUP, 0, 0, 0), ref(ADD | WRITERGROUP, 0, 0, 0),
        ref(ADD | CONNECTION, 0, 0, 0), ref(ADD | SUBSCRIBED, 0, 0, 0),
        ref(ADD | PUBLISHED, 0, 0, 0)};
    updateGood(&e->config, 7, refs, true);
}

static UA_PubSubConnection *connection(void) { return TAILQ_FIRST(&getPSM(server)->connections); }
static UA_WriterGroup *writerGroup(void) { return LIST_FIRST(&connection()->writerGroups); }
static UA_ReaderGroup *readerGroup(void) { return LIST_FIRST(&connection()->readerGroups); }
static UA_DataSetWriter *writer(void) { return LIST_FIRST(&writerGroup()->writers); }
static UA_DataSetReader *reader(void) { return LIST_FIRST(&readerGroup()->readers); }

static void
assertRunning(void) {
    ck_assert_uint_eq(connection()->head.state, UA_PUBSUBSTATE_OPERATIONAL);
    ck_assert_uint_eq(writerGroup()->head.state, UA_PUBSUBSTATE_OPERATIONAL);
    ck_assert_uint_eq(writer()->head.state, UA_PUBSUBSTATE_OPERATIONAL);
    ck_assert_uint_eq(readerGroup()->head.state, UA_PUBSUBSTATE_OPERATIONAL);
    ck_assert_uint_eq(reader()->head.state, UA_PUBSUBSTATE_PREOPERATIONAL);
}

/* The whole configuration as the export and the state of all components. The
 * NodeIds and states are part of the text. */
static UA_ByteString
snapshot(void) {
    UA_PubSubConfiguration2DataType config;
    ck_assert_uint_eq(UA_Server_getPubSubConfiguration(server, &config), UA_STATUSCODE_GOOD);
    config.configurationVersion = 0;
    UA_ByteString out = UA_BYTESTRING_NULL;
    ck_assert_uint_eq(UA_encodeBinary(&config, &UA_TYPES[UA_TYPES_PUBSUBCONFIGURATION2DATATYPE],
                                      &out, NULL), UA_STATUSCODE_GOOD);
    UA_PubSubConfiguration2DataType_clear(&config);

#define APPEND(HEAD) do {                                                              \
        char buf[128];                                                                 \
        int len = mp_snprintf(buf, sizeof(buf), "%N:%d|", (HEAD).identifier, (HEAD).state); \
        ck_assert(!(HEAD).deleteFlag && !(HEAD).removalPrepared && !(HEAD).suspended); \
        out.data = (UA_Byte*)UA_realloc(out.data, out.length + (size_t)len);           \
        ck_assert_ptr_nonnull(out.data);                                               \
        memcpy(&out.data[out.length], buf, (size_t)len);                               \
        out.length += (size_t)len;                                                     \
    } while(0)
    UA_PubSubManager *psm = getPSM(server);
    UA_PublishedDataSet *pds;
    TAILQ_FOREACH(pds, &psm->publishedDataSets, listEntry)
        APPEND(pds->head);
    UA_SubscribedDataSet *sds;
    TAILQ_FOREACH(sds, &psm->subscribedDataSets, listEntry) {
        APPEND(sds->head);
        if(sds->connectedReader) {
            ck_assert_ptr_eq(sds->connectedReader->connectedDataSet, sds);
            APPEND(sds->connectedReader->head);
        }
    }
    UA_PubSubConnection *c;
    TAILQ_FOREACH(c, &psm->connections, listEntry) {
        APPEND(c->head);
        UA_WriterGroup *wg;
        LIST_FOREACH(wg, &c->writerGroups, listEntry) {
            APPEND(wg->head);
            UA_DataSetWriter *dsw;
            LIST_FOREACH(dsw, &wg->writers, listEntry)
                APPEND(dsw->head);
        }
        UA_ReaderGroup *rg;
        LIST_FOREACH(rg, &c->readerGroups, listEntry) {
            APPEND(rg->head);
            UA_DataSetReader *dsr;
            LIST_FOREACH(dsr, &rg->readers, listEntry)
                APPEND(dsr->head);
        }
    }
#undef APPEND
    return out;
}

static UA_StatusCode
closeNow(UA_ConnectionManager *cm, uintptr_t connectionId) {
    return TestConnectionManager_inject(cm, connectionId, UA_CONNECTIONSTATE_CLOSING, NULL, NULL);
}

/* The test transport also opens a channel if the parameters are only checked */
static UA_StatusCode
(*openTestChannel)(UA_ConnectionManager *cm, const UA_KeyValueMap *params, void *application,
                   void *context, UA_ConnectionManager_connectionCallback callback);

static UA_StatusCode
openUnlessValidate(UA_ConnectionManager *cm, const UA_KeyValueMap *params, void *application,
                   void *context, UA_ConnectionManager_connectionCallback callback) {
    const UA_Boolean *validate = (const UA_Boolean*)
        UA_KeyValueMap_getScalar(params, UA_QUALIFIEDNAME(0, "validate"),
                                 &UA_TYPES[UA_TYPES_BOOLEAN]);
    return (validate && *validate) ? UA_STATUSCODE_GOOD :
        openTestChannel(cm, params, application, context, callback);
}

static UA_ConnectionManager *
updateTransport(void) {
    UA_ConnectionManager *cm = testTransport("udp", NULL);
    openTestChannel = cm->openConnection;
    cm->openConnection = openUnlessValidate;
    return cm;
}

static size_t stateChanges;

static void
countStateChanges(UA_Server *s, const UA_NodeId id, UA_PubSubState state,
                  UA_StatusCode status) {
    stateChanges++;
}

static void
addVariable(UA_UInt32 id) {
    UA_VariableAttributes attr = UA_VariableAttributes_default;
    attr.dataType = UA_TYPES[UA_TYPES_INT32].typeId;
    attr.valueRank = UA_VALUERANK_SCALAR;
    attr.accessLevel = UA_ACCESSLEVELMASK_READ | UA_ACCESSLEVELMASK_WRITE |
        UA_ACCESSLEVELMASK_STATUSWRITE;
    UA_Int32 value = 1;
    UA_Variant_setScalar(&attr.value, &value, &UA_TYPES[UA_TYPES_INT32]);
    ck_assert_uint_eq(UA_Server_addVariableNode(server, UA_NODEID_NUMERIC(1, id),
        UA_NODEID_NUMERIC(0, UA_NS0ID_OBJECTSFOLDER), UA_NODEID_NUMERIC(0, UA_NS0ID_ORGANIZES),
        UA_QUALIFIEDNAME(1, "Value"), UA_NODEID_NUMERIC(0, UA_NS0ID_BASEDATAVARIABLETYPE),
        attr, NULL, NULL), UA_STATUSCODE_GOOD);
}

static void setupUpdate(void) {
    setupFileValidation();
    memset(&result, 0, sizeof(result));
    updateTransport();
    addVariable(5000);
    addVariable(5001);
    /* Start the empty PubSubManager */
    ck_assert_uint_eq(UA_Server_enableAllPubSubComponents(server), UA_STATUSCODE_GOOD);
}

static void teardownUpdate(void) {
    UA_PubSubConfigurationUpdateResult_clear(&result);
    UA_ServerConfig *sc = UA_Server_getConfig(server);
    sc->pubSubConfig.componentLifecycleCallback = NULL;
    sc->pubSubConfig.stateChangeCallback = NULL;
    UA_Server_disableAllPubSubComponents(server);
    teardown();
}

/********/
/* Add  */
/********/

START_TEST(AddInAnyOrder) {
    Elements e;
    initElements(&e);
    addAll(&e);
    assertRunning();
    ck_assert_uint_eq(result.configurationValuesSize, 0);
    ck_assert(UA_NodeId_equal(&result.configurationObjects[0], &writer()->head.identifier));
    ck_assert(UA_NodeId_equal(&result.configurationObjects[1], &reader()->head.identifier));
    ck_assert(UA_NodeId_equal(&result.configurationObjects[4], &connection()->head.identifier));
    ck_assert_ptr_nonnull(writer()->connectedDataSet);
    ck_assert_ptr_nonnull(reader()->connectedDataSet);
    ck_assert_uint_eq(reader()->config.dataSetMetaData.fieldsSize, 1);

    /* The new group of the running connection opened the channels */
    ck_assert_uint_ne(connection()->sendChannel, 0);
    ck_assert_uint_ne(connection()->recvChannels.size, 0);

    /* The names are taken now */
    UA_UInt32 types[7] = {WRITER, READER, WRITERGROUP, READERGROUP, CONNECTION, PUBLISHED,
                          SUBSCRIBED};
    for(size_t i = 0; i < 7; i++)
        ck_assert_uint_eq(updateOne(&e.config, ADD | types[i], i % 2 == 0),
                          UA_STATUSCODE_BADBROWSENAMEDUPLICATED);
    assertRunning();
} END_TEST

START_TEST(ElementsBelowAreIgnored) {
    Elements e;
    initElements(&e);
    ck_assert_uint_eq(updateOne(&e.config, ADD | CONNECTION, _i), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(connection()->writerGroupsSize, 0);
    ck_assert_uint_eq(connection()->readerGroupsSize, 0);
    ck_assert_uint_eq(getPSM(server)->publishedDataSetsSize, 0);
} END_TEST

START_TEST(AddAssignsNamesAndIdentifiers) {
    Elements e;
    initElements(&e);
    e.connection.name = UA_STRING_NULL;
    UA_Variant_init(&e.connection.publisherId);
    e.writerGroup.name = UA_STRING_NULL;
    e.writerGroup.writerGroupId = 0;
    e.writer.name = UA_STRING(""); /* The same as null */
    e.writer.dataSetWriterId = 0;
    e.readerGroup.name = UA_STRING_NULL;
    e.reader.name = UA_STRING_NULL;
    addAll(&e);
    assertRunning();

    /* The name and the identifier for all but the DataSets */
    ck_assert_uint_eq(result.configurationValuesSize, 5);
    for(size_t i = 0; i < 5; i++) {
        UA_PubSubConfigurationValueDataType *v = &result.configurationValues[i];
        ck_assert_uint_gt(v->name.length, 0);
        UA_UInt32 mask = (UA_UInt32)v->configurationElement.configurationMask;
        if(mask == (ADD | CONNECTION)) {
            ck_assert(UA_String_equal(&v->name, &connection()->config.name));
            ck_assert(UA_Variant_hasScalarType(&v->identifier, &UA_TYPES[UA_TYPES_UINT64]));
            ck_assert(*(UA_UInt64*)v->identifier.data == getPSM(server)->defaultPublisherId);
        } else if(mask == (ADD | WRITERGROUP) || mask == (ADD | WRITER)) {
            ck_assert(UA_Variant_hasScalarType(&v->identifier, &UA_TYPES[UA_TYPES_UINT16]));
            ck_assert_uint_ge(*(UA_UInt16*)v->identifier.data, 0x8000);
        } else {
            ck_assert(UA_Variant_isEmpty(&v->identifier));
        }
    }

    /* The next group gets another name and identifier */
    UA_String first = writerGroup()->config.name;
    UA_UInt16 firstId = writerGroup()->config.writerGroupId;
    e.connection.name = connection()->config.name;
    ck_assert_uint_eq(updateOne(&e.config, ADD | WRITERGROUP, true), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(result.configurationValuesSize, 1);
    ck_assert(!UA_String_equal(&first, &result.configurationValues[0].name));
    ck_assert_uint_ne(firstId, *(UA_UInt16*)result.configurationValues[0].identifier.data);
} END_TEST

START_TEST(AddWriterWithoutDataSet) {
    Elements e;
    initElements(&e);
    e.writer.dataSetName = UA_STRING_NULL;
    UA_PubSubConfigurationRefDataType refs[3] = {
        ref(ADD | CONNECTION, 0, 0, 0), ref(ADD | WRITERGROUP, 0, 0, 0),
        ref(ADD | WRITER, 0, 0, 0)};
    updateGood(&e.config, 3, refs, true);
    ck_assert_ptr_null(writer()->connectedDataSet);
} END_TEST

START_TEST(InvalidReferences) {
    Elements e;
    initElements(&e);
    static const struct {
        UA_UInt32 mask;
        UA_UInt16 connection, group, element;
        UA_StatusCode expected;
    } cases[] = {
        {0, 0, 0, 0, UA_STATUSCODE_BADINVALIDARGUMENT},
        {ADD, 0, 0, 0, UA_STATUSCODE_BADINVALIDARGUMENT},
        {CONNECTION, 0, 0, 0, UA_STATUSCODE_BADINVALIDARGUMENT},
        {ADD | MODIFY | CONNECTION, 0, 0, 0, UA_STATUSCODE_BADINVALIDARGUMENT},
        {ADD | REMOVE | CONNECTION, 0, 0, 0, UA_STATUSCODE_BADINVALIDARGUMENT},
        {MATCH | REMOVE | CONNECTION, 0, 0, 0, UA_STATUSCODE_BADINVALIDARGUMENT},
        {ADD | CONNECTION | WRITERGROUP, 0, 0, 0, UA_STATUSCODE_BADINVALIDARGUMENT},
        {ADD | PUBLISHED | SUBSCRIBED, 0, 0, 0, UA_STATUSCODE_BADINVALIDARGUMENT},
        {ADD | CONNECTION | (1u << 20), 0, 0, 0, UA_STATUSCODE_BADINVALIDARGUMENT},
        {ADD | CONNECTION, 1, 0, 0, UA_STATUSCODE_BADINVALIDARGUMENT},
        {ADD | WRITERGROUP, 0, 1, 0, UA_STATUSCODE_BADINVALIDARGUMENT},
        {ADD | WRITER, 0, 0, 1, UA_STATUSCODE_BADINVALIDARGUMENT},
        {ADD | READERGROUP, 0, 1, 0, UA_STATUSCODE_BADINVALIDARGUMENT},
        {ADD | READER, 0, 0, 1, UA_STATUSCODE_BADINVALIDARGUMENT},
        {ADD | PUBLISHED, 0, 0, 1, UA_STATUSCODE_BADINVALIDARGUMENT},
        {ADD | SUBSCRIBED, 0, 0, 1, UA_STATUSCODE_BADINVALIDARGUMENT},
        /* Only connections and groups without a name and identifier match */
        {MATCH | CONNECTION, 0, 0, 0, UA_STATUSCODE_BADINVALIDARGUMENT},
        {MATCH | WRITER, 0, 0, 0, UA_STATUSCODE_BADINVALIDARGUMENT},
        {MATCH | PUBLISHED, 0, 0, 0, UA_STATUSCODE_BADINVALIDARGUMENT},
        {ADD | UA_PUBSUBCONFIGURATIONREFMASK_REFERENCESECURITYGROUP, 0, 0, 0,
         UA_STATUSCODE_BADNOTSUPPORTED},
        {ADD | UA_PUBSUBCONFIGURATIONREFMASK_REFERENCEPUSHTARGET, 0, 0, 0,
         UA_STATUSCODE_BADNOTSUPPORTED},
        /* The parents do not exist */
        {ADD | WRITERGROUP, 0, 0, 0, UA_STATUSCODE_BADNOTFOUND},
        {ADD | READER, 0, 0, 0, UA_STATUSCODE_BADNOTFOUND},
        {REMOVE | WRITER, 0, 0, 0, UA_STATUSCODE_BADNOTFOUND},
        /* The element does not exist */
        {MODIFY | CONNECTION, 0, 0, 0, UA_STATUSCODE_BADNOMATCH},
        {REMOVE | CONNECTION, 0, 0, 0, UA_STATUSCODE_BADNOMATCH},
        {MODIFY | PUBLISHED, 0, 0, 0, UA_STATUSCODE_BADNOMATCH},
        {REMOVE | SUBSCRIBED, 0, 0, 0, UA_STATUSCODE_BADNOMATCH}
    };
    for(size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        UA_PubSubConfigurationRefDataType r =
            ref(cases[i].mask, cases[i].connection, cases[i].group, cases[i].element);
        ck_assert_uint_eq(update(&e.config, 1, &r, _i), UA_STATUSCODE_GOOD);
        ck_assert_msg(result.referencesResults[0] == cases[i].expected, "Case %u: %s",
                      (unsigned)i, UA_StatusCode_name(result.referencesResults[0]));
        ck_assert(!result.changesApplied);
        ck_assert(UA_NodeId_isNull(&result.configurationObjects[0]));
    }
    assertEmptyFileConfig();

    /* Without a result, the first error is returned */
    UA_PubSubConfigurationRefDataType refs[2] = {
        ref(ADD | PUBLISHED, 0, 0, 0), ref(REMOVE | CONNECTION, 0, 0, 0)};
    ck_assert_uint_eq(UA_Server_updatePubSubConfiguration(server, &e.config, 2, refs, true, NULL),
                      UA_STATUSCODE_BADNOMATCH);
    ck_assert_uint_eq(update(&e.config, 0, refs, true), UA_STATUSCODE_BADNOTHINGTODO);
    ck_assert_uint_eq(update(&e.config, 1, NULL, true), UA_STATUSCODE_BADNOTHINGTODO);
    ck_assert_uint_eq(update(NULL, 1, refs, true), UA_STATUSCODE_BADINVALIDARGUMENT);
    assertEmptyFileConfig();
} END_TEST

/* The children of a failed element do not end up below another component */
START_TEST(FailedParent) {
    Elements e;
    initElements(&e);
    ck_assert_uint_eq(updateOne(&e.config, ADD | CONNECTION, true), UA_STATUSCODE_GOOD);
    UA_PubSubConfigurationRefDataType refs[3] = {
        ref(ADD | CONNECTION, 0, 0, 0), ref(ADD | WRITERGROUP, 0, 0, 0),
        ref(ADD | PUBLISHED, 0, 0, 0)};
    ck_assert_uint_eq(update(&e.config, 3, refs, _i), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(result.referencesResults[0], UA_STATUSCODE_BADBROWSENAMEDUPLICATED);
    ck_assert_uint_eq(result.referencesResults[1], UA_STATUSCODE_BADNOTFOUND);
    ck_assert_uint_eq(result.referencesResults[2], UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(result.changesApplied, _i == 0);
    ck_assert_uint_eq(getPSM(server)->publishedDataSetsSize, _i == 0 ? 1 : 0);
    ck_assert_uint_eq(connection()->writerGroupsSize, 0);
} END_TEST

/*********/
/* Match */
/*********/

START_TEST(MatchConnectionAndGroups) {
    Elements e;
    initElements(&e);
    UA_UInt32 property = 7;
    UA_KeyValuePair properties[2] = {{UA_QUALIFIEDNAME(1, "a"), {0}}, {UA_QUALIFIEDNAME(1, "b"), {0}}};
    UA_Variant_setScalar(&properties[0].value, &property, &UA_TYPES[UA_TYPES_UINT32]);
    UA_Variant_setScalar(&properties[1].value, &property, &UA_TYPES[UA_TYPES_UINT32]);
    e.connection.connectionPropertiesSize = 2;
    e.connection.connectionProperties = properties;
    addAll(&e);
    UA_ByteString before = snapshot();

    /* Add a writer to the matched group. The existing names are unknown. */
    e.connection.name = UA_STRING_NULL;
    e.connection.enabled = false; /* Not compared */
    UA_Variant_init(&e.connection.publisherId);
    e.connection.connectionPropertiesSize = 1; /* The other one is not compared */
    e.writerGroup.name = UA_STRING_NULL;
    e.writerGroup.writerGroupId = 0;
    e.writer.name = UA_STRING("Second");
    e.writer.dataSetWriterId = 201;
    e.readerGroup.name = UA_STRING_NULL;
    UA_UInt32 add = _i ? ADD : 0;
    UA_PubSubConfigurationRefDataType refs[4] = {
        ref(add | MATCH | CONNECTION, 0, 0, 0), ref(add | MATCH | WRITERGROUP, 0, 0, 0),
        ref(add | MATCH | READERGROUP, 0, 0, 0), ref(ADD | WRITER, 0, 0, 0)};
    updateGood(&e.config, 4, refs, true);
    ck_assert_uint_eq(getPSM(server)->connectionsSize, 1);
    ck_assert_uint_eq(connection()->writerGroupsSize, 1);
    ck_assert_uint_eq(connection()->readerGroupsSize, 1);
    ck_assert_uint_eq(writerGroup()->writersCount, 2);
    ck_assert(UA_NodeId_equal(&result.configurationObjects[0], &connection()->head.identifier));
    ck_assert_uint_eq(result.configurationValuesSize, 3);
    ck_assert(UA_String_equal(&result.configurationValues[0].name, &connection()->config.name));
    ck_assert_uint_eq(*(UA_UInt32*)result.configurationValues[0].identifier.data, 23);
    ck_assert_uint_eq(*(UA_UInt16*)result.configurationValues[1].identifier.data, 100);
    ck_assert(UA_Variant_isEmpty(&result.configurationValues[2].identifier));
    assertRunning();

    e.connection.name = connection()->config.name;
    e.writerGroup.name = writerGroup()->config.name;
    ck_assert_uint_eq(updateOne(&e.config, REMOVE | WRITER, true), UA_STATUSCODE_GOOD);
    UA_ByteString after = snapshot();
    ck_assert(UA_ByteString_equal(&before, &after));
    UA_ByteString_clear(&before);
    UA_ByteString_clear(&after);

    /* A different setting */
    e.connection.name = UA_STRING_NULL;
    property = 8;
    ck_assert_uint_eq(updateOne(&e.config, MATCH | CONNECTION, true), UA_STATUSCODE_BADNOMATCH);
    property = 7;
    ck_assert_uint_eq(updateOne(&e.config, MATCH | CONNECTION, true), UA_STATUSCODE_GOOD);
    e.address.url = UA_STRING("opc.udp://224.0.0.23:4840/");
    ck_assert_uint_eq(updateOne(&e.config, MATCH | CONNECTION, true), UA_STATUSCODE_BADNOMATCH);
    ck_assert_uint_eq(updateOne(&e.config, ADD | MATCH | CONNECTION, true), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(getPSM(server)->connectionsSize, 2);
} END_TEST

START_TEST(MatchRespectsGroupHeader) {
    Elements e;
    initElements(&e);
    e.message.networkMessageContentMask = UA_UADPNETWORKMESSAGECONTENTMASK_GROUPHEADER;
    addAll(&e);
    e.writerGroup.name = UA_STRING_NULL;
    e.writerGroup.writerGroupId = 0;
    ck_assert_uint_eq(updateOne(&e.config, MATCH | WRITERGROUP, true),
                      UA_STATUSCODE_BADINVALIDSTATE);
    ck_assert_uint_eq(updateOne(&e.config, ADD | MATCH | WRITERGROUP, true),
                      UA_STATUSCODE_BADINVALIDSTATE);
    e.writerGroup.publishingInterval = 5.0;
    ck_assert_uint_eq(updateOne(&e.config, MATCH | WRITERGROUP, true), UA_STATUSCODE_BADNOMATCH);
    ck_assert_uint_eq(connection()->writerGroupsSize, 1);
} END_TEST

/* The C API does not require unique names. An ambiguous name selects nothing. */
START_TEST(AmbiguousNames) {
    Elements e;
    initElements(&e);
    e.connection.name = UA_STRING("Twin");
    e.connection.writerGroupsSize = e.connection.readerGroupsSize = 0;
    UA_PubSubConnectionDataType twins[2] = {e.connection, e.connection};
    UA_PubSubConfigurationDataType old = {0};
    old.connectionsSize = 2;
    old.connections = twins;
    ck_assert_uint_eq(loadFileConfig(&old), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(getPSM(server)->connectionsSize, 2);

    e.connection.writerGroupsSize = 1;
    ck_assert_uint_eq(updateOne(&e.config, MODIFY | CONNECTION, true), UA_STATUSCODE_BADNOMATCH);
    ck_assert_uint_eq(updateOne(&e.config, REMOVE | CONNECTION, true), UA_STATUSCODE_BADNOMATCH);
    ck_assert_uint_eq(updateOne(&e.config, ADD | WRITERGROUP, true), UA_STATUSCODE_BADNOTFOUND);
    ck_assert_uint_eq(updateOne(&e.config, ADD | CONNECTION, true),
                      UA_STATUSCODE_BADBROWSENAMEDUPLICATED);
    e.connection.name = UA_STRING_NULL;
    UA_Variant publisherId = e.connection.publisherId;
    UA_Variant_init(&e.connection.publisherId);
    ck_assert_uint_eq(updateOne(&e.config, MATCH | CONNECTION, true), UA_STATUSCODE_BADNOMATCH);

    /* Only one is left */
    ck_assert_uint_eq(UA_Server_removePubSubConnection(server, connection()->head.identifier),
                      UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(updateOne(&e.config, MATCH | CONNECTION, true), UA_STATUSCODE_GOOD);
    e.connection.name = UA_STRING("Twin");
    e.connection.publisherId = publisherId;
    ck_assert_uint_eq(updateOne(&e.config, REMOVE | CONNECTION, true), UA_STATUSCODE_GOOD);
    assertEmptyFileConfig();
} END_TEST

/**********/
/* Modify */
/**********/

START_TEST(ModifyKeepsIdentityAndRuntimeSettings) {
    Elements e;
    initElements(&e);
    addAll(&e);
    int context;
    writerGroup()->config.context = &context;
    writerGroup()->config.maxEncapsulatedDataSetMessageCount = 3;
    connection()->config.context = &context;
    reader()->config.context = &context;

    e.address.url = UA_STRING("opc.udp://224.0.0.23:4840/");
    e.publisherId = 24;
    e.writerGroup.publishingInterval = 500.0;
    e.writerGroup.writerGroupId = 0; /* Keep the identifier */
    e.writer.keyFrameCount = 5;
    e.writer.dataSetWriterId = 0;
    e.readerGroup.maxNetworkMessageSize = 1000;
    e.reader.messageReceiveTimeout = 77.0;
    UA_PublishedVariableDataType variables[2] = {e.variable, e.variable};
    UA_FieldMetaData fields[2] = {e.field, e.field};
    fields[1].name = UA_STRING("Second");
    e.items.publishedDataSize = e.published.dataSetMetaData.fieldsSize = 2;
    e.items.publishedData = variables;
    e.published.dataSetMetaData.fields = fields;
    e.subscribed.dataSetMetaData.name = UA_STRING("Changed");
    UA_PubSubConfigurationRefDataType refs[7] = {
        ref(MODIFY | WRITER, 0, 0, 0), ref(MODIFY | READER, 0, 0, 0),
        ref(MODIFY | WRITERGROUP, 0, 0, 0), ref(MODIFY | READERGROUP, 0, 0, 0),
        ref(MODIFY | CONNECTION, 0, 0, 0), ref(MODIFY | PUBLISHED, 0, 0, 0),
        ref(MODIFY | SUBSCRIBED, 0, 0, 0)};
    UA_NodeId ids[7] = {
        writer()->head.identifier, reader()->head.identifier, writerGroup()->head.identifier,
        readerGroup()->head.identifier, connection()->head.identifier,
        writer()->connectedDataSet->head.identifier,
        reader()->connectedDataSet->head.identifier};
    updateGood(&e.config, 7, refs, _i);
    for(size_t i = 0; i < 7; i++)
        ck_assert(UA_NodeId_equal(&ids[i], &result.configurationObjects[i]));
    ck_assert_uint_eq(result.configurationValuesSize, 0);
    assertRunning();

    ck_assert_uint_eq(connection()->config.publisherId.id.uint32, 24);
    ck_assert_ptr_eq(connection()->config.context, &context);
    ck_assert(writerGroup()->config.publishingInterval == 500.0);
    ck_assert_uint_eq(writerGroup()->config.writerGroupId, 100);
    ck_assert_ptr_eq(writerGroup()->config.context, &context);
    ck_assert_uint_eq(writerGroup()->config.maxEncapsulatedDataSetMessageCount, 3);
    ck_assert_uint_eq(writer()->config.keyFrameCount, 5);
    ck_assert_uint_eq(writer()->config.dataSetWriterId, 200);
    ck_assert_uint_eq(readerGroup()->config.maxNetworkMessageSize, 1000);
    ck_assert(reader()->config.messageReceiveTimeout == 77.0);
    ck_assert_ptr_eq(reader()->config.context, &context);
    ck_assert_uint_eq(writer()->connectedDataSet->dataSetMetaData.fieldsSize, 2);
    UA_String changed = UA_STRING("Changed");
    ck_assert(UA_String_equal(&reader()->config.dataSetMetaData.name, &changed));

    /* The link between writer and DataSet cannot change */
    e.writer.dataSetName = UA_STRING("Other");
    ck_assert_uint_eq(updateOne(&e.config, MODIFY | WRITER, _i), UA_STATUSCODE_BADNOTSUPPORTED);
    assertRunning();
} END_TEST

/* As for a file, the metadata does not have to match the published variables. A
 * failed update has to restore it nevertheless. */
START_TEST(MetadataIsKept) {
    Elements e;
    initElements(&e);
    e.subscribed.dataSetMetaData.fieldsSize = 0;
    e.field.dataType = UA_TYPES[UA_TYPES_DOUBLE].typeId;
    e.field.builtInType = 5;
    e.field.maxStringLength = 3;
    ck_assert_uint_eq(updateOne(&e.config, ADD | PUBLISHED, _i), UA_STATUSCODE_GOOD);
    UA_PublishedDataSet *pds = TAILQ_FIRST(&getPSM(server)->publishedDataSets);
    ck_assert(UA_FieldMetaData_equal(&pds->dataSetMetaData.fields[0], &e.field));

    UA_ByteString before = snapshot();
    e.field.dataType = UA_TYPES[UA_TYPES_STRING].typeId;
    UA_PubSubConfigurationRefDataType refs[2] = {
        ref(MODIFY | PUBLISHED, 0, 0, 0), ref(REMOVE | CONNECTION, 0, 0, 0)};
    ck_assert_uint_eq(update(&e.config, 2, refs, true), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(result.referencesResults[0], UA_STATUSCODE_GOOD);
    ck_assert(!result.changesApplied);
    UA_ByteString after = snapshot();
    ck_assert(UA_ByteString_equal(&before, &after));
    UA_ByteString_clear(&before);
    UA_ByteString_clear(&after);

    ck_assert_uint_eq(updateOne(&e.config, MODIFY | PUBLISHED, _i), UA_STATUSCODE_GOOD);
    ck_assert(UA_FieldMetaData_equal(&pds->dataSetMetaData.fields[0], &e.field));
} END_TEST

/* The caller cannot go back to an older version of the DataSet */
START_TEST(VersionOfDataSet) {
    Elements e;
    initElements(&e);
    ck_assert_uint_eq(updateOne(&e.config, ADD | PUBLISHED, _i), UA_STATUSCODE_GOOD);
    UA_PublishedDataSet *pds = TAILQ_FIRST(&getPSM(server)->publishedDataSets);
    UA_ConfigurationVersionDataType *version = &pds->dataSetMetaData.configurationVersion;
    UA_ConfigurationVersionDataType first = *version;
    ck_assert_uint_ne(first.majorVersion, 0);

    /* The same fields */
    ck_assert_uint_eq(updateOne(&e.config, MODIFY | PUBLISHED, _i), UA_STATUSCODE_GOOD);
    ck_assert(UA_ConfigurationVersionDataType_equal(version, &first));

    /* An additional field is a compatible change */
    UA_PublishedVariableDataType variables[2] = {e.variable, e.variable};
    UA_FieldMetaData fields[2] = {e.field, e.field};
    fields[1].name = UA_STRING("Second");
    e.items.publishedDataSize = e.published.dataSetMetaData.fieldsSize = 2;
    e.items.publishedData = variables;
    e.published.dataSetMetaData.fields = fields;
    e.published.dataSetMetaData.configurationVersion = first;
    ck_assert_uint_eq(updateOne(&e.config, MODIFY | PUBLISHED, _i), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(version->majorVersion, first.majorVersion);
    ck_assert_uint_gt(version->minorVersion, first.minorVersion);
    UA_ConfigurationVersionDataType second = *version;

    /* A different order is not */
    fields[0].name = UA_STRING("Second");
    fields[1].name = e.field.name;
    ck_assert_uint_eq(updateOne(&e.config, MODIFY | PUBLISHED, _i), UA_STATUSCODE_GOOD);
    ck_assert_uint_gt(version->majorVersion, second.minorVersion);
    ck_assert_uint_eq(pds->config.publishedDataSetType, UA_PUBSUB_DATASET_PUBLISHEDITEMS);
} END_TEST

/* A DataSet from a template stays one. The fields have to match the variables. */
START_TEST(ModifyTemplateDataSet) {
    Elements e;
    initElements(&e);
    UA_PublishedDataSetConfig config = {0};
    config.name = e.published.name;
    config.publishedDataSetType = UA_PUBSUB_DATASET_PUBLISHEDITEMS_TEMPLATE;
    config.config.itemsTemplate.metaData = e.published.dataSetMetaData;
    config.config.itemsTemplate.variablesToAddSize = 1;
    config.config.itemsTemplate.variablesToAdd = &e.variable;
    int context;
    config.context = &context;
    ck_assert_uint_eq(UA_Server_addPublishedDataSet(server, &config, NULL).addResult,
                      UA_STATUSCODE_GOOD);
    UA_PublishedDataSet *pds = TAILQ_FIRST(&getPSM(server)->publishedDataSets);
    e.field.name = UA_STRING("Renamed");
    ck_assert_uint_eq(updateOne(&e.config, MODIFY | PUBLISHED, true), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(pds->config.publishedDataSetType, config.publishedDataSetType);
    ck_assert_ptr_eq(pds->config.context, &context);
    ck_assert(UA_String_equal(&pds->dataSetMetaData.fields[0].name, &e.field.name));

    UA_ByteString before = snapshot();
    e.field.dataType = UA_TYPES[UA_TYPES_DOUBLE].typeId;
    e.field.builtInType = UA_NS0ID_DOUBLE;
    ck_assert_uint_eq(updateOne(&e.config, MODIFY | PUBLISHED, true), UA_STATUSCODE_BADTYPEMISMATCH);
    UA_ByteString after = snapshot();
    ck_assert(UA_ByteString_equal(&before, &after));
    UA_ByteString_clear(&before);
    UA_ByteString_clear(&after);
} END_TEST

/* The settings that a file stores as reserved properties */
START_TEST(ReservedGroupProperties) {
    Elements e;
    initElements(&e);
    addAll(&e);
    ck_assert_uint_eq(writerGroup()->config.maxEncapsulatedDataSetMessageCount, 255);
    ck_assert_uint_eq(UA_Server_disableWriterGroup(server, writerGroup()->head.identifier),
                      UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(UA_Server_disableReaderGroup(server, readerGroup()->head.identifier),
                      UA_STATUSCODE_GOOD);
    writerGroup()->config.maxEncapsulatedDataSetMessageCount = 3;
    /* Without settings, the default ones are returned */
    UA_ExtensionObject_clear(&writerGroup()->config.messageSettings);
#ifdef UA_ENABLE_JSON_ENCODING
    readerGroup()->config.encodingMimeType = UA_PUBSUB_ENCODING_JSON;
#endif

    /* A returned element matches its component */
    UA_PubSubConfiguration2DataType config;
    ck_assert_uint_eq(UA_Server_getPubSubConfiguration(server, &config), UA_STATUSCODE_GOOD);
    UA_WriterGroupDataType *wg = &config.connections[0].writerGroups[0];
    UA_ReaderGroupDataType *rg = &config.connections[0].readerGroups[0];
    ck_assert_uint_eq(wg->groupPropertiesSize, 1);
    UA_String wgName = wg->name, rgName = rg->name;
    wg->name = rg->name = UA_STRING_NULL;
    wg->writerGroupId = 0;
    ck_assert_uint_eq(updateOne(&config, MATCH | WRITERGROUP, true), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(updateOne(&config, MATCH | READERGROUP, true), UA_STATUSCODE_GOOD);
    UA_UInt16 limit = 4;
    UA_Variant stored = wg->groupProperties[0].value;
    UA_Variant_setScalar(&wg->groupProperties[0].value, &limit, &UA_TYPES[UA_TYPES_UINT16]);
    ck_assert_uint_eq(updateOne(&config, MATCH | WRITERGROUP, true), UA_STATUSCODE_BADNOMATCH);

    /* Modify applies the property, but does not store it as one */
    wg->name = wgName;
    rg->name = rgName;
    ck_assert_uint_eq(updateOne(&config, MODIFY | WRITERGROUP, _i), UA_STATUSCODE_GOOD);
    wg->groupProperties[0].value = stored;
    ck_assert_uint_eq(writerGroup()->config.maxEncapsulatedDataSetMessageCount, 4);
    ck_assert_uint_eq(writerGroup()->config.groupProperties.mapSize, 0);
    ck_assert_uint_eq(updateOne(&config, MODIFY | READERGROUP, _i), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(readerGroup()->config.groupProperties.mapSize, 0);
#ifdef UA_ENABLE_JSON_ENCODING
    ck_assert_uint_eq(rg->groupPropertiesSize, 1);
    ck_assert_uint_eq(readerGroup()->config.encodingMimeType, UA_PUBSUB_ENCODING_JSON);
    UA_UInt16 *encoding = (UA_UInt16*)rg->groupProperties[0].value.data;
    *encoding = 17;
    ck_assert_uint_eq(updateOne(&config, MODIFY | READERGROUP, _i),
                      UA_STATUSCODE_BADCONFIGURATIONERROR);
    *encoding = UA_PUBSUB_ENCODING_UADP;
    ck_assert_uint_eq(updateOne(&config, MODIFY | READERGROUP, _i), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(readerGroup()->config.encodingMimeType, UA_PUBSUB_ENCODING_UADP);
#endif
    UA_PubSubConfiguration2DataType_clear(&config);

    /* Without the property, the setting does not change */
    ck_assert_uint_eq(updateOne(&e.config, MODIFY | WRITERGROUP, _i), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(writerGroup()->config.maxEncapsulatedDataSetMessageCount, 4);
} END_TEST

START_TEST(ModifyReaderMapping) {
    Elements e;
    initElements(&e);
    addAll(&e);
    /* From the standalone DataSet to its own targets and back */
    UA_ExtensionObject_setValueNoDelete(&e.reader.subscribedDataSet, &e.targets,
                                       &UA_TYPES[UA_TYPES_TARGETVARIABLESDATATYPE]);
    ck_assert_uint_eq(updateOne(&e.config, MODIFY | READER, _i), UA_STATUSCODE_GOOD);
    ck_assert_ptr_null(reader()->connectedDataSet);
    ck_assert_ptr_null(TAILQ_FIRST(&getPSM(server)->subscribedDataSets)->connectedReader);
    ck_assert_uint_eq(reader()->config.subscribedDataSet.target.targetVariablesSize, 1);
    assertRunning();
    UA_ExtensionObject_setValueNoDelete(&e.reader.subscribedDataSet, &e.link,
                                       &UA_TYPES[UA_TYPES_STANDALONESUBSCRIBEDDATASETREFDATATYPE]);
    ck_assert_uint_eq(updateOne(&e.config, MODIFY | READER, _i), UA_STATUSCODE_GOOD);
    ck_assert_ptr_eq(reader()->connectedDataSet, TAILQ_FIRST(&getPSM(server)->subscribedDataSets));
    assertRunning();
} END_TEST

START_TEST(ModifyEnabledFlag) {
    Elements e;
    initElements(&e);
    addAll(&e);
    /* An unchanged flag keeps the state from the runtime */
    ck_assert_uint_eq(UA_Server_disableWriterGroup(server, writerGroup()->head.identifier),
                      UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(updateOne(&e.config, MODIFY | WRITERGROUP, true), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(writerGroup()->head.state, UA_PUBSUBSTATE_DISABLED);
    e.writerGroup.enabled = false;
    ck_assert_uint_eq(updateOne(&e.config, MODIFY | WRITERGROUP, true), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(UA_Server_enableWriterGroup(server, writerGroup()->head.identifier),
                      UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(updateOne(&e.config, MODIFY | WRITERGROUP, true), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(writerGroup()->head.state, UA_PUBSUBSTATE_OPERATIONAL);

    /* A changed flag is applied */
    e.writerGroup.enabled = true;
    ck_assert_uint_eq(UA_Server_disableWriterGroup(server, writerGroup()->head.identifier),
                      UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(updateOne(&e.config, MODIFY | WRITERGROUP, true), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(writerGroup()->head.state, UA_PUBSUBSTATE_OPERATIONAL);
    e.connection.enabled = false;
    ck_assert_uint_eq(updateOne(&e.config, MODIFY | CONNECTION, true), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(connection()->head.state, UA_PUBSUBSTATE_DISABLED);
    ck_assert_uint_eq(writerGroup()->head.state, UA_PUBSUBSTATE_PAUSED);

    /* Retry after an error */
    lockServer(server);
    ck_assert_uint_eq(UA_PubSubConnection_setPubSubState(getPSM(server), connection(),
                                                         UA_PUBSUBSTATE_ERROR), UA_STATUSCODE_GOOD);
    unlockServer(server);
    ck_assert_uint_eq(updateOne(&e.config, MODIFY | CONNECTION, true), UA_STATUSCODE_GOOD);
    assertRunning();
} END_TEST

/* Everything else continues without interruption */
START_TEST(OtherComponentsKeepRunning) {
    Elements e, other;
    initElements(&e);
    addAll(&e);
    initElements(&other);
    other.publisherId = 24;
    other.connection.name = UA_STRING("Other");
    other.config.publishedDataSetsSize = other.config.subscribedDataSetsSize = 0;
    other.reader.name = UA_STRING("Another reader");
    UA_ExtensionObject_setValueNoDelete(&other.reader.subscribedDataSet, &other.targets,
                                       &UA_TYPES[UA_TYPES_TARGETVARIABLESDATATYPE]);
    UA_PubSubConfigurationRefDataType refs[5] = {
        ref(ADD | CONNECTION, 0, 0, 0), ref(ADD | WRITERGROUP, 0, 0, 0),
        ref(ADD | READERGROUP, 0, 0, 0), ref(ADD | WRITER, 0, 0, 0), ref(ADD | READER, 0, 0, 0)};
    stateChanges = 0;
    UA_Server_getConfig(server)->pubSubConfig.stateChangeCallback = countStateChanges;
    updateGood(&other.config, 5, refs, _i);
    ck_assert_uint_eq(stateChanges, 5);

    /* The group is suspended once for both writers and its child follows */
    UA_DataSetWriterDataType writers[2] = {e.writer, e.writer};
    writers[0].name = UA_STRING("Second");
    writers[0].dataSetWriterId = 201;
    writers[1].name = UA_STRING("Third");
    writers[1].dataSetWriterId = 202;
    e.writerGroup.dataSetWritersSize = 2;
    e.writerGroup.dataSetWriters = writers;
    refs[0] = ref(ADD | WRITER, 0, 0, 0);
    refs[1] = ref(ADD | WRITER, 0, 0, 1);
    stateChanges = 0;
    updateGood(&e.config, 2, refs, _i);
    ck_assert_uint_eq(stateChanges, 6); /* The group and three writers */
} END_TEST

/**********/
/* Remove */
/**********/

START_TEST(RemoveWithChildren) {
    Elements e;
    initElements(&e);
    addAll(&e);
    /* A child can be listed in addition to its parent and DataSet */
    UA_PubSubConfigurationRefDataType refs[7] = {
        ref(REMOVE | CONNECTION, 0, 0, 0), ref(REMOVE | PUBLISHED, 0, 0, 0),
        ref(REMOVE | WRITERGROUP, 0, 0, 0), ref(REMOVE | WRITER, 0, 0, 0),
        ref(REMOVE | READER, 0, 0, 0), ref(REMOVE | READERGROUP, 0, 0, 0),
        ref(REMOVE | SUBSCRIBED, 0, 0, 0)};
    updateGood(&e.config, 7, refs, _i % 2);
    for(size_t i = 0; i < 7; i++)
        ck_assert(UA_NodeId_isNull(&result.configurationObjects[i]));
    assertEmptyFileConfig();
    ck_assert_uint_eq(getPSM(server)->subscribedDataSetsSize, 0);

    /* The parent alone */
    addAll(&e);
    ck_assert_uint_eq(updateOne(&e.config, REMOVE | CONNECTION, _i % 2), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(getPSM(server)->connectionsSize, 0);
    ck_assert_ptr_null(TAILQ_FIRST(&getPSM(server)->subscribedDataSets)->connectedReader);
} END_TEST

START_TEST(RemoveDataSetWithUsers) {
    Elements e;
    initElements(&e);
    addAll(&e);
    ck_assert_uint_eq(updateOne(&e.config, REMOVE | PUBLISHED, _i), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(writerGroup()->writersCount, 0);
    ck_assert_uint_eq(writerGroup()->head.state, UA_PUBSUBSTATE_OPERATIONAL);
    ck_assert_uint_eq(updateOne(&e.config, REMOVE | SUBSCRIBED, _i), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(readerGroup()->readersCount, 0);
    ck_assert_uint_eq(readerGroup()->head.state, UA_PUBSUBSTATE_OPERATIONAL);
} END_TEST

START_TEST(ReplaceWithSameName) {
    Elements e;
    initElements(&e);
    addAll(&e);
    UA_NodeId old;
    ck_assert_uint_eq(UA_NodeId_copy(&connection()->head.identifier, &old), UA_STATUSCODE_GOOD);
    UA_PubSubConfigurationRefDataType refs[14];
    UA_UInt32 types[7] = {WRITER, CONNECTION, READER, WRITERGROUP, PUBLISHED, READERGROUP,
                          SUBSCRIBED};
    for(size_t i = 0; i < 7; i++) {
        refs[i] = ref(ADD | types[i], 0, 0, 0);
        refs[7 + i] = ref(REMOVE | types[i], 0, 0, 0);
    }
    updateGood(&e.config, 14, refs, _i);
    ck_assert_uint_eq(getPSM(server)->connectionsSize, 1);
    ck_assert_uint_eq(getPSM(server)->publishedDataSetsSize, 1);
    ck_assert_uint_eq(getPSM(server)->subscribedDataSetsSize, 1);
    /* Otherwise the NodeId is free again before the connection is added */
    if(_i)
        ck_assert(!UA_NodeId_equal(&old, &connection()->head.identifier));
    UA_NodeId_clear(&old);
    assertRunning();

    /* Only the writer and the reader. The reader takes over the DataSet. */
    refs[0] = ref(ADD | WRITER, 0, 0, 0);
    refs[1] = ref(ADD | READER, 0, 0, 0);
    refs[2] = ref(REMOVE | WRITER, 0, 0, 0);
    refs[3] = ref(REMOVE | READER, 0, 0, 0);
    updateGood(&e.config, 4, refs, _i);
    ck_assert_uint_eq(writerGroup()->writersCount, 1);
    ck_assert_uint_eq(readerGroup()->readersCount, 1);
    ck_assert_ptr_eq(reader()->connectedDataSet->connectedReader, reader());
    assertRunning();
} END_TEST

/*******************/
/* Complete Update */
/*******************/

static size_t callbackCalls, vetoAt;

static UA_StatusCode
vetoOne(UA_Server *s, const UA_NodeId id, const UA_PubSubComponentType type, UA_Boolean removing) {
    return (++callbackCalls == vetoAt) ? UA_STATUSCODE_BADUSERACCESSDENIED : UA_STATUSCODE_GOOD;
}

/* Reject every single operation once. Whatever succeeded before has to be
 * reverted, including the NodeIds and states. */
START_TEST(CompleteUpdateIsReverted) {
    Elements e, second;
    initElements(&e);
    addAll(&e);
    initElements(&second);
    second.publisherId = 24;
    second.connection.name = UA_STRING("Second");
    second.published.name = UA_STRING("Unused");
    second.connection.readerGroupsSize = 0;
    second.config.subscribedDataSetsSize = 0;
    second.writer.dataSetName = e.published.name;
    UA_PubSubConfigurationRefDataType add[4] = {
        ref(ADD | CONNECTION, 0, 0, 0), ref(ADD | WRITERGROUP, 0, 0, 0),
        ref(ADD | WRITER, 0, 0, 0), ref(ADD | PUBLISHED, 0, 0, 0)};
    updateGood(&second.config, 4, add, true);
    /* A disabled component stays disabled */
    ck_assert_uint_eq(UA_Server_disableDataSetWriter(server, writer()->head.identifier),
                      UA_STATUSCODE_GOOD);

    /* The configuration for the update has the existing elements and a third
     * connection */
    Elements third;
    initElements(&third);
    third.publisherId = 25;
    third.connection.name = UA_STRING("Third");
    third.connection.readerGroupsSize = 0;
    UA_PubSubConnectionDataType connections[3] = {e.connection, second.connection,
                                                  third.connection};
    UA_DataSetReaderDataType readers[2] = {e.reader, e.reader};
    readers[1].name = UA_STRING("Successor");
    e.readerGroup.dataSetReadersSize = 2;
    e.readerGroup.dataSetReaders = readers;
    UA_PublishedDataSetDataType dataSets[2] = {e.published, second.published};
    UA_PubSubConfiguration2DataType config = e.config;
    config.connectionsSize = 3;
    config.connections = connections;
    config.publishedDataSetsSize = 2;
    config.publishedDataSets = dataSets;
    second.address.url = UA_STRING("opc.udp://224.0.0.99:4840/");
    second.writerGroup.publishingInterval = 5000.0;
    second.writer.keyFrameCount = 3;
    dataSets[0].dataSetMetaData.description = UA_LOCALIZEDTEXT("", "Changed");
    e.subscribed.dataSetMetaData.description = UA_LOCALIZEDTEXT("", "Changed");
    UA_KeyValuePair property = {UA_QUALIFIEDNAME(1, "key"), {0}};
    UA_Variant_setScalar(&property.value, &e.publisherId, &UA_TYPES[UA_TYPES_UINT32]);
    config.configurationPropertiesSize = 1;
    config.configurationProperties = &property;

    UA_PubSubConfigurationRefDataType refs[13] = {
        ref(REMOVE | READER, 0, 0, 0),       /* Linked to the SubscribedDataSet */
        ref(ADD | READER, 0, 0, 1),          /* Takes over the link */
        ref(REMOVE | WRITERGROUP, 0, 0, 0),  /* With a writer */
        ref(MODIFY | PUBLISHED, 0, 0, 0),
        ref(MODIFY | SUBSCRIBED, 0, 0, 0),
        ref(MODIFY | CONNECTION, 1, 0, 0),
        ref(MODIFY | WRITERGROUP, 1, 0, 0),
        ref(MODIFY | WRITER, 1, 0, 0),
        ref(REMOVE | PUBLISHED, 0, 0, 1),
        ref(ADD | PUBLISHED, 0, 0, 1),       /* The same name again */
        ref(ADD | CONNECTION, 2, 0, 0),
        ref(ADD | WRITERGROUP, 2, 0, 0),
        ref(ADD | WRITER, 2, 0, 0)};

    UA_ByteString before = snapshot();
    UA_UInt32 version = getPSM(server)->configurationVersion;
    UA_ServerConfig *sc = UA_Server_getConfig(server);
    sc->pubSubConfig.componentLifecycleCallback = vetoOne;
    for(vetoAt = 1;; vetoAt++) {
        callbackCalls = 0;
        ck_assert_uint_eq(update(&config, 13, refs, true), UA_STATUSCODE_GOOD);
        if(callbackCalls < vetoAt)
            break;
        ck_assert(!result.changesApplied);
        ck_assert_uint_eq(result.configurationValuesSize, 0);
        size_t failed = 0;
        for(size_t i = 0; i < 13; i++) {
            ck_assert(UA_NodeId_isNull(&result.configurationObjects[i]));
            failed += result.referencesResults[i] == UA_STATUSCODE_BADUSERACCESSDENIED;
        }
        ck_assert_uint_eq(failed, 1);
        UA_ByteString after = snapshot();
        ck_assert_msg(UA_ByteString_equal(&before, &after), "Veto %u", (unsigned)vetoAt);
        UA_ByteString_clear(&after);
        ck_assert_uint_eq(getPSM(server)->configurationVersion, version);
    }
    /* Two removals with a child, four new components */
    ck_assert_uint_eq(vetoAt, 8);
    sc->pubSubConfig.componentLifecycleCallback = NULL;
    UA_ByteString_clear(&before);

    /* The last update was not rejected */
    for(size_t i = 0; i < 13; i++)
        ck_assert_msg(result.referencesResults[i] == UA_STATUSCODE_GOOD, "Reference %u: %s",
                      (unsigned)i, UA_StatusCode_name(result.referencesResults[i]));
    ck_assert(result.changesApplied);
    UA_PubSubManager *psm = getPSM(server);
    ck_assert_uint_eq(psm->connectionsSize, 3);
    ck_assert_uint_eq(psm->publishedDataSetsSize, 2);
    ck_assert_uint_eq(psm->configurationProperties.mapSize, 1);
    ck_assert_uint_gt(psm->configurationVersion, version);
    UA_PubSubConnection *c;
    TAILQ_FOREACH(c, &psm->connections, listEntry)
        ck_assert_uint_eq(c->head.state, UA_PUBSUBSTATE_OPERATIONAL);
    UA_SubscribedDataSet *sds = TAILQ_FIRST(&psm->subscribedDataSets);
    ck_assert(UA_String_equal(&sds->connectedReader->config.name, &readers[1].name));
} END_TEST

static UA_Byte
restrictTarget(UA_Server *s, UA_AccessControl *ac, const UA_NodeId *sessionId,
               void *sessionContext, const UA_NodeId *nodeId, void *nodeContext) {
    UA_NodeId restricted = UA_NODEID_NUMERIC(1, 5001);
    return UA_NodeId_equal(nodeId, &restricted) ? UA_ACCESSLEVELMASK_READ : 0xFF;
}

static UA_Boolean
denyDeleteNode(UA_Server *s, UA_AccessControl *ac, const UA_NodeId *sessionId,
               void *sessionContext, const UA_DeleteNodesItem *item) {
    return false;
}

/* The caller may change the configuration, but has no access to the previous
 * target and cannot delete nodes. This must not prevent the way back. */
START_TEST(RevertWithoutPermissions) {
    Elements e;
    initElements(&e);
    addAll(&e);
    addVariable(5002);
    UA_ByteString before = snapshot();
    UA_NodeId session;
    ck_assert_uint_eq(UA_Server_createSession(server, NULL, NULL, &session), UA_STATUSCODE_GOOD);
    UA_ServerConfig *sc = UA_Server_getConfig(server);
    sc->accessControl.getUserAccessLevel = restrictTarget;
    sc->accessControl.allowDeleteNode = denyDeleteNode;

    e.target.targetNodeId = UA_NODEID_NUMERIC(1, 5002);
    UA_ExtensionObject_setValueNoDelete(&e.reader.subscribedDataSet, &e.targets,
                                       &UA_TYPES[UA_TYPES_TARGETVARIABLESDATATYPE]);
    UA_PubSubConnectionDataType connections[2] = {e.connection, e.connection};
    connections[1].name = UA_STRING("New");
    e.config.connectionsSize = 2;
    e.config.connections = connections;
    UA_PubSubConfigurationRefDataType refs[3] = {
        ref(MODIFY | READER, 0, 0, 0), ref(ADD | CONNECTION, 1, 0, 0),
        ref(REMOVE | WRITER, 1, 0, 0)}; /* Fails */
    ck_assert_uint_eq(UA_Server_pushSession(server, &session), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(update(&e.config, 3, refs, true), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(UA_Server_popSession(server), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(result.referencesResults[0], UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(result.referencesResults[1], UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(result.referencesResults[2], UA_STATUSCODE_BADNOTFOUND);
    ck_assert(!result.changesApplied);
    UA_ByteString after = snapshot();
    ck_assert(UA_ByteString_equal(&before, &after));
    UA_ByteString_clear(&before);
    UA_ByteString_clear(&after);
    UA_NodeId_clear(&session);
} END_TEST

/* The application sees and changes a consistent configuration */
static UA_NodeId callbackTarget;
static UA_PubSubConfiguration2DataType *callbackConfig;

static UA_StatusCode
updateFromCallback(UA_Server *s, const UA_NodeId id, const UA_PubSubComponentType type,
                   UA_Boolean removing) {
    if(callbackCalls++ > 0)
        return UA_STATUSCODE_GOOD;
    UA_PubSubConfigurationRefDataType r = ref(ADD | CONNECTION, 0, 0, 0);
    ck_assert_uint_eq(UA_Server_updatePubSubConfiguration(s, callbackConfig, 1, &r, true, NULL),
                      UA_STATUSCODE_BADINVALIDSTATE);
    UA_ByteString file;
    ck_assert_uint_eq(UA_Server_writePubSubConfigurationToByteString(s, &file), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(UA_Server_loadPubSubConfigFromByteString(s, file),
                      UA_STATUSCODE_BADINVALIDSTATE);
    UA_ByteString_clear(&file);
    /* A component that is modified by the same update disappears */
    ck_assert_uint_eq(UA_Server_removePubSubConnection(s, callbackTarget), UA_STATUSCODE_GOOD);
    return UA_STATUSCODE_GOOD;
}

START_TEST(CallbackChangesConfiguration) {
    Elements e;
    initElements(&e);
    addAll(&e);
    Elements second;
    initElements(&second);
    second.connection.name = UA_STRING("Second");
    ck_assert_uint_eq(updateOne(&second.config, ADD | CONNECTION, true), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(UA_NodeId_copy(&result.configurationObjects[0], &callbackTarget),
                      UA_STATUSCODE_GOOD);
    callbackConfig = &e.config;
    callbackCalls = 0;

    /* The callback of the removed group removes the connection that is then
     * modified. The missing connection reverts the update, except for what the
     * callback did. */
    UA_PubSubConnectionDataType connections[2] = {e.connection, second.connection};
    e.config.connectionsSize = 2;
    e.config.connections = connections;
    UA_PubSubConfigurationRefDataType refs[2] = {
        ref(REMOVE | WRITERGROUP, 0, 0, 0), ref(MODIFY | CONNECTION, 1, 0, 0)};
    UA_Server_getConfig(server)->pubSubConfig.componentLifecycleCallback = updateFromCallback;
    ck_assert_uint_eq(update(&e.config, 2, refs, _i), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(result.referencesResults[0], UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(result.referencesResults[1], UA_STATUSCODE_BADNOMATCH);
    ck_assert_uint_eq(result.changesApplied, _i == 0);
    ck_assert_uint_eq(getPSM(server)->connectionsSize, 1);
    ck_assert_uint_eq(connection()->writerGroupsSize, _i);
    ck_assert_uint_eq(connection()->head.state, UA_PUBSUBSTATE_OPERATIONAL);
    if(_i)
        assertRunning();
    UA_NodeId_clear(&callbackTarget);
} END_TEST

/* The callbacks for the state may reconfigure a disabled component. The update
 * continues with the new settings. */
static int callbackContext;

static void
reconfigureDisabled(UA_Server *s, const UA_NodeId id, UA_PubSubState state,
                    UA_StatusCode status) {
    if(state != UA_PUBSUBSTATE_DISABLED || !UA_NodeId_equal(&id, &callbackTarget))
        return;
    UA_DataSetReaderConfig config;
    ck_assert_uint_eq(UA_Server_getDataSetReaderConfig(s, id, &config), UA_STATUSCODE_GOOD);
    config.context = &callbackContext;
    ck_assert_uint_eq(UA_Server_updateDataSetReaderConfig(s, id, &config), UA_STATUSCODE_GOOD);
    UA_DataSetReaderConfig_clear(&config);
}

START_TEST(StateCallbackChangesComponent) {
    Elements e;
    initElements(&e);
    addAll(&e);
    ck_assert_uint_eq(UA_NodeId_copy(&reader()->head.identifier, &callbackTarget),
                      UA_STATUSCODE_GOOD);
    UA_Server_getConfig(server)->pubSubConfig.stateChangeCallback = reconfigureDisabled;
    e.reader.messageReceiveTimeout = 77.0;
    UA_PubSubConfigurationRefDataType refs[2] = {
        ref(MODIFY | READER, 0, 0, 0), ref(REMOVE | WRITER, 1, 0, 0)};
    ck_assert_uint_eq(update(&e.config, _i ? 2 : 1, refs, true), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(result.referencesResults[0], UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(result.changesApplied, _i == 0);
    ck_assert(reader()->config.messageReceiveTimeout == (_i ? 0.0 : 77.0));
    ck_assert_ptr_eq(reader()->config.context, &callbackContext);
    ck_assert_uint_eq(reader()->config.dataSetMetaData.fieldsSize, 1);
    assertRunning();
    UA_NodeId_clear(&callbackTarget);
} END_TEST

/* The update must not accept a component that the application can still reject */
static UA_StatusCode
updateDuringCreation(UA_Server *s, const UA_NodeId id, const UA_PubSubComponentType type,
                     UA_Boolean removing) {
    if(removing)
        return UA_STATUSCODE_GOOD;
    UA_PubSubConfigurationRefDataType r = ref(ADD | PUBLISHED, 0, 0, 0);
    ck_assert_uint_eq(UA_Server_updatePubSubConfiguration(s, callbackConfig, 1, &r, false, NULL),
                      UA_STATUSCODE_BADINVALIDSTATE);
    return UA_STATUSCODE_BADUSERACCESSDENIED;
}

START_TEST(UpdateDuringCreation) {
    Elements e;
    initElements(&e);
    addAll(&e);
    UA_PubSubConnectionConfig config;
    ck_assert_uint_eq(UA_Server_getPubSubConnectionConfig(server, connection()->head.identifier,
                                                          &config), UA_STATUSCODE_GOOD);
    e.published.name = UA_STRING("New");
    callbackConfig = &e.config;
    UA_Server_getConfig(server)->pubSubConfig.componentLifecycleCallback = updateDuringCreation;
    ck_assert_uint_eq(UA_Server_addPubSubConnection(server, &config, NULL),
                      UA_STATUSCODE_BADUSERACCESSDENIED);
    UA_PubSubConnectionConfig_clear(&config);
    ck_assert_uint_eq(getPSM(server)->connectionsSize, 1);
    ck_assert_uint_eq(getPSM(server)->publishedDataSetsSize, 1);
    assertRunning();
} END_TEST

/* The fields of the old and the new DataSet have the same id */
START_TEST(ReplaceDataSetWithSameFieldId) {
    Elements e;
    initElements(&e);
    e.field.dataSetFieldId = UA_Guid_random();
    ck_assert_uint_eq(updateOne(&e.config, ADD | PUBLISHED, true), UA_STATUSCODE_GOOD);
    UA_FieldMetaData old = e.field;
    e.field.dataType = UA_TYPES[UA_TYPES_DOUBLE].typeId;
    e.field.builtInType = UA_NS0ID_DOUBLE;
    UA_PubSubConfigurationRefDataType refs[3] = {
        ref(REMOVE | PUBLISHED, 0, 0, 0), ref(ADD | PUBLISHED, 0, 0, 0),
        ref(REMOVE | CONNECTION, 0, 0, 0)}; /* Fails */
    ck_assert_uint_eq(update(&e.config, _i ? 3 : 2, refs, true), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(result.referencesResults[1], UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(getPSM(server)->publishedDataSetsSize, 1);
    UA_PublishedDataSet *pds = TAILQ_FIRST(&getPSM(server)->publishedDataSets);
    ck_assert(UA_FieldMetaData_equal(&pds->dataSetMetaData.fields[0], _i ? &old : &e.field));
} END_TEST

/* The C API does not require message settings. The returned element can be used
 * for an update nevertheless. */
START_TEST(ModifyWithoutMessageSettings) {
    Elements e;
    initElements(&e);
    addAll(&e);
    ck_assert_uint_eq(UA_Server_disableWriterGroup(server, writerGroup()->head.identifier),
                      UA_STATUSCODE_GOOD);
    UA_ExtensionObject_clear(&writerGroup()->config.messageSettings);
    UA_PubSubConfiguration2DataType config;
    ck_assert_uint_eq(UA_Server_getPubSubConfiguration(server, &config), UA_STATUSCODE_GOOD);
    config.connections[0].writerGroups[0].publishingInterval = 77.0;
    ck_assert_uint_eq(updateOne(&config, MODIFY | WRITERGROUP, true), UA_STATUSCODE_GOOD);
    ck_assert(writerGroup()->config.publishingInterval == 77.0);
    ck_assert_uint_eq(writerGroup()->config.encodingMimeType, UA_PUBSUB_ENCODING_UADP);
    UA_PubSubConfiguration2DataType_clear(&config);
} END_TEST

/* A linked reader can have its own targets. They must not get lost. */
START_TEST(SaveReaderWithOwnTargets) {
    Elements e;
    initElements(&e);
    addAll(&e);
    addVariable(5002);
    ck_assert_uint_eq(UA_Server_disableDataSetReader(server, reader()->head.identifier),
                      UA_STATUSCODE_GOOD);
    UA_DataSetReaderConfig config;
    ck_assert_uint_eq(UA_Server_getDataSetReaderConfig(server, reader()->head.identifier, &config),
                      UA_STATUSCODE_GOOD);
    config.subscribedDataSet.target.targetVariables[0].targetNodeId = UA_NODEID_NUMERIC(1, 5002);
    ck_assert_uint_eq(UA_Server_updateDataSetReaderConfig(server, reader()->head.identifier,
                                                          &config), UA_STATUSCODE_GOOD);
    UA_DataSetReaderConfig_clear(&config);
    ck_assert_ptr_nonnull(reader()->connectedDataSet);
    UA_ByteString file;
    ck_assert_uint_eq(UA_Server_writePubSubConfigurationToByteString(server, &file),
                      UA_STATUSCODE_GOOD);
    UA_Server_disableAllPubSubComponents(server);
    ck_assert_uint_eq(UA_Server_loadPubSubConfigFromByteString(server, file), UA_STATUSCODE_GOOD);
    UA_ByteString_clear(&file);
    ck_assert_uint_eq(reader()->config.subscribedDataSet.target.
                      targetVariables[0].targetNodeId.identifier.numeric, 5002);

    /* The element selects the targets of the DataSet again */
    ck_assert_uint_eq(updateOne(&e.config, MODIFY | READER, true), UA_STATUSCODE_GOOD);
    ck_assert_ptr_nonnull(reader()->connectedDataSet);
    ck_assert_uint_eq(reader()->config.subscribedDataSet.target.
                      targetVariables[0].targetNodeId.identifier.numeric, 5001);
} END_TEST

static UA_UInt32
currentVersion(void) {
    UA_PubSubConfiguration2DataType config;
    ck_assert_uint_eq(UA_Server_getPubSubConfiguration(server, &config), UA_STATUSCODE_GOOD);
    UA_UInt32 version = config.configurationVersion;
    UA_PubSubConfiguration2DataType_clear(&config);
    return version;
}

START_TEST(VersionOfLoadedFile) {
    Elements e;
    initElements(&e);
    e.config.configurationVersion = 100;
    UA_UABinaryFileDataType content = {0};
    UA_Variant_setScalar(&content.body, &e.config,
                         &UA_TYPES[UA_TYPES_PUBSUBCONFIGURATION2DATATYPE]);
    UA_ExtensionObject eo;
    UA_ExtensionObject_setValueNoDelete(&eo, &content, &UA_TYPES[UA_TYPES_UABINARYFILEDATATYPE]);
    UA_Server_disableAllPubSubComponents(server);
    ck_assert_uint_eq(loadEncodedFile(&eo), UA_STATUSCODE_GOOD);
    if(_i) {
        /* Changed before the version was read for the first time */
        ck_assert_uint_eq(UA_Server_removePubSubConnection(server, connection()->head.identifier),
                          UA_STATUSCODE_GOOD);
        ck_assert_uint_gt(currentVersion(), 100);
        return;
    }
    ck_assert_uint_eq(currentVersion(), 100);
    /* Starting and stopping is not a change of the configuration */
    UA_Server_disableAllPubSubComponents(server);
    ck_assert_uint_eq(currentVersion(), 100);
    ck_assert_uint_eq(UA_Server_enableAllPubSubComponents(server), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(currentVersion(), 100);
} END_TEST

/* An update does not change the global setting */
START_TEST(UpdateWhileDisabled) {
    Elements e;
    initElements(&e);
    UA_Server_disableAllPubSubComponents(server);
    addAll(&e);
    e.writerGroup.publishingInterval = 50.0;
    ck_assert_uint_eq(updateOne(&e.config, MODIFY | WRITERGROUP, true), UA_STATUSCODE_GOOD);
    UA_PubSubManager *psm = getPSM(server);
    for(size_t i = 0; i < 2; i++) {
        ck_assert(!psm->enabled);
        ck_assert_uint_eq(psm->drv.state, UA_LIFECYCLESTATE_STOPPED);
        ck_assert(!UA_PubSubState_isEnabled(connection()->head.state) ||
                  connection()->head.state == UA_PUBSUBSTATE_PAUSED);
        UA_PubSubConfiguration2DataType config;
        ck_assert_uint_eq(UA_Server_getPubSubConfiguration(server, &config), UA_STATUSCODE_GOOD);
        ck_assert(!config.enabled);
        ck_assert(config.connections[0].enabled);
        UA_PubSubConfiguration2DataType_clear(&config);
        /* As for a restart of the server, but without the TCP port */
        lockServer(server);
        psm->drv.stop(&psm->drv);
        ck_assert_uint_eq(psm->drv.start(&psm->drv), UA_STATUSCODE_GOOD);
        unlockServer(server);
    }
    ck_assert_uint_eq(UA_Server_enableAllPubSubComponents(server), UA_STATUSCODE_GOOD);
    assertRunning();
} END_TEST

#ifdef UA_ENABLE_PUBSUB_INFORMATIONMODEL
/* The Methods of the PublishSubscribe Object cover the whole configuration */
START_TEST(LoadAndDeleteMethods) {
    Elements e;
    initElements(&e);
    UA_KeyValuePair property = {UA_QUALIFIEDNAME(1, "key"), {0}};
    UA_Variant_setScalar(&property.value, &e.publisherId, &UA_TYPES[UA_TYPES_UINT32]);
    e.config.configurationPropertiesSize = 1;
    e.config.configurationProperties = &property;
    addAll(&e);
    UA_PubSubManager *psm = getPSM(server);
    UA_ByteString before = snapshot();
    UA_ByteString file;
    ck_assert_uint_eq(UA_Server_writePubSubConfigurationToByteString(server, &file),
                      UA_STATUSCODE_GOOD);
    UA_UInt32 version = psm->configurationVersion;
    ck_assert_uint_eq(callConfigurationMethod(psm->deleteConfigMethod, NULL), UA_STATUSCODE_GOOD);
    assertEmptyFileConfig();
    ck_assert_uint_eq(psm->subscribedDataSetsSize, 0);
    ck_assert_uint_eq(psm->configurationProperties.mapSize, 0);
    UA_PubSubConfiguration2DataType config;
    ck_assert_uint_eq(UA_Server_getPubSubConfiguration(server, &config), UA_STATUSCODE_GOOD);
    ck_assert(config.enabled);
    ck_assert_uint_gt(config.configurationVersion, version);
    UA_PubSubConfiguration2DataType_clear(&config);

    ck_assert_uint_eq(callConfigurationMethod(psm->loadConfigMethod, &file), UA_STATUSCODE_GOOD);
    assertRunning();
    ck_assert_uint_eq(psm->configurationProperties.mapSize, 1);
    ck_assert_uint_eq(psm->configurationVersion, version);
    ck_assert_ptr_nonnull(reader()->connectedDataSet);
    UA_ByteString_clear(&before);
    UA_ByteString_clear(&file);
} END_TEST

/* Called by the first removal */
static UA_StatusCode
deleteDuringUpdate(UA_Server *s, const UA_NodeId id, const UA_PubSubComponentType type,
                   UA_Boolean removing) {
    if(!removing || callbackCalls++ > 0)
        return UA_STATUSCODE_GOOD;
    UA_StatusCode res = callConfigurationMethod(getPSM(s)->deleteConfigMethod, NULL);
    ck_assert_uint_eq(res, UA_STATUSCODE_BADINVALIDSTATE);
    return UA_STATUSCODE_GOOD;
}

static UA_StatusCode
updateDuringDelete(UA_Server *s, const UA_NodeId id, const UA_PubSubComponentType type,
                   UA_Boolean removing) {
    if(callbackCalls++ > 0)
        return UA_STATUSCODE_GOOD;
    /* The components can no longer be selected */
    UA_PubSubConfigurationRefDataType r = ref(MODIFY | CONNECTION, 0, 0, 0);
    ck_assert_uint_eq(UA_Server_updatePubSubConfiguration(s, callbackConfig, 1, &r, true, NULL),
                      UA_STATUSCODE_BADNOMATCH);
    return UA_STATUSCODE_GOOD;
}

START_TEST(DeleteMethodAndUpdate) {
    Elements e;
    initElements(&e);
    addAll(&e);
    callbackConfig = &e.config;
    callbackCalls = 0;
    UA_PubSubManager *psm = getPSM(server);
    UA_ServerConfig *sc = UA_Server_getConfig(server);
    if(_i < 2) {
        sc->pubSubConfig.componentLifecycleCallback = deleteDuringUpdate;
        ck_assert_uint_eq(updateOne(&e.config, REMOVE | WRITER, _i), UA_STATUSCODE_GOOD);
        ck_assert_uint_eq(writerGroup()->writersCount, 0);
        ck_assert_uint_eq(reader()->head.state, UA_PUBSUBSTATE_PREOPERATIONAL);
    } else {
        sc->pubSubConfig.componentLifecycleCallback = updateDuringDelete;
        ck_assert_uint_eq(callConfigurationMethod(psm->deleteConfigMethod, NULL),
                          UA_STATUSCODE_GOOD);
        assertEmptyFileConfig();
    }
    ck_assert_uint_gt(callbackCalls, 0);
} END_TEST

/* Called when the update disables the WriterGroup */
static void
deleteWhenDisabled(UA_Server *s, const UA_NodeId id, UA_PubSubState state,
                   UA_StatusCode status) {
    if(state != UA_PUBSUBSTATE_DISABLED || !UA_NodeId_equal(&id, &callbackTarget) ||
       callbackCalls++ > 0)
        return;
    ck_assert_uint_eq(callConfigurationMethod(getPSM(s)->deleteConfigMethod, NULL),
                      UA_STATUSCODE_GOOD);
}

/* The configuration disappears in the middle of the update */
START_TEST(DeleteMethodFromStateCallback) {
    Elements e;
    initElements(&e);
    addAll(&e);
    ck_assert_uint_eq(UA_NodeId_copy(&writerGroup()->head.identifier, &callbackTarget),
                      UA_STATUSCODE_GOOD);
    callbackCalls = 0;
    UA_Server_getConfig(server)->pubSubConfig.stateChangeCallback = deleteWhenDisabled;
    UA_DataSetWriterDataType writers[2] = {e.writer, e.writer};
    writers[1].name = UA_STRING("Second");
    writers[1].dataSetWriterId = 201;
    e.writerGroup.dataSetWritersSize = 2;
    e.writerGroup.dataSetWriters = writers;
    UA_UInt32 first[3] = {ADD | WRITER, MODIFY | WRITERGROUP, REMOVE | WRITER};
    UA_PubSubConfigurationRefDataType refs[4] = {
        ref(REMOVE | READER, 0, 0, 0), /* Already prepared */
        ref(MODIFY | PUBLISHED, 0, 0, 0),
        ref(first[_i / 2], 0, 0, _i < 2 ? 1 : 0), ref(MODIFY | CONNECTION, 0, 0, 0)};
    ck_assert_uint_eq(update(&e.config, 4, refs, _i % 2), UA_STATUSCODE_GOOD);
    ck_assert_uint_gt(callbackCalls, 0);
    ck_assert_uint_ne(result.referencesResults[2], UA_STATUSCODE_GOOD);
    for(size_t i = 0; i < 4; i++)
        ck_assert(UA_NodeId_isNull(&result.configurationObjects[i]));
    assertEmptyFileConfig();
    ck_assert_uint_eq(getPSM(server)->subscribedDataSetsSize, 0);
    UA_NodeId_clear(&callbackTarget);

    /* The next update starts from the empty configuration */
    UA_Server_getConfig(server)->pubSubConfig.stateChangeCallback = NULL;
    e.writerGroup.dataSetWritersSize = 1;
    addAll(&e);
    assertRunning();
} END_TEST
#endif

#ifdef UA_ENABLE_ENCRYPTION
/* The elements do not name the SecurityPolicy */
START_TEST(SecuredGroups) {
    UA_ServerConfig *sc = UA_Server_getConfig(server);
    sc->pubSubConfig.securityPolicies = (UA_PubSubSecurityPolicy*)
        UA_calloc(2, sizeof(UA_PubSubSecurityPolicy));
    ck_assert_ptr_nonnull(sc->pubSubConfig.securityPolicies);
    for(size_t i = 0; i < 2; i++)
        ck_assert_uint_eq(UA_PubSubSecurityPolicy_Aes128Ctr(
            &sc->pubSubConfig.securityPolicies[i], sc->logging), UA_STATUSCODE_GOOD);
    sc->pubSubConfig.securityPoliciesSize = 2;

    Elements e;
    initElements(&e);
    e.writerGroup.securityMode = UA_MESSAGESECURITYMODE_SIGNANDENCRYPT;
    e.readerGroup.securityMode = UA_MESSAGESECURITYMODE_SIGN;
    ck_assert_uint_eq(updateOne(&e.config, ADD | CONNECTION, true), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(updateOne(&e.config, ADD | WRITERGROUP, true),
                      UA_STATUSCODE_BADSECURITYPOLICYREJECTED);
    sc->pubSubConfig.securityPoliciesSize = 1;
    ck_assert_uint_eq(updateOne(&e.config, ADD | WRITERGROUP, true), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(updateOne(&e.config, ADD | READERGROUP, true), UA_STATUSCODE_GOOD);
    sc->pubSubConfig.securityPoliciesSize = 2;
    ck_assert_ptr_eq(writerGroup()->config.securityPolicy, sc->pubSubConfig.securityPolicies);
    ck_assert_ptr_eq(readerGroup()->config.securityPolicy, sc->pubSubConfig.securityPolicies);
    /* Wait for the keys */
    ck_assert_uint_eq(writerGroup()->head.state, UA_PUBSUBSTATE_PREOPERATIONAL);
    /* The policy of an existing group does not change */
    ck_assert_uint_eq(updateOne(&e.config, MODIFY | WRITERGROUP, true), UA_STATUSCODE_GOOD);
    ck_assert_ptr_eq(writerGroup()->config.securityPolicy, sc->pubSubConfig.securityPolicies);
    ck_assert_uint_eq(updateOne(&e.config, REMOVE | CONNECTION, true), UA_STATUSCODE_GOOD);
} END_TEST
#endif

/***********************/
/* Whole Configuration */
/***********************/

START_TEST(TopLevelFields) {
    Elements e;
    initElements(&e);
    UA_UInt32 number = 1;
    UA_KeyValuePair properties[2] = {{UA_QUALIFIEDNAME(1, "a"), {0}}, {UA_QUALIFIEDNAME(1, "b"), {0}}};
    UA_Variant_setScalar(&properties[0].value, &number, &UA_TYPES[UA_TYPES_UINT32]);
    UA_Variant_setScalar(&properties[1].value, &number, &UA_TYPES[UA_TYPES_UINT32]);
    UA_EndpointDescription keyService;
    UA_EndpointDescription_init(&keyService);
    keyService.endpointUrl = UA_STRING("opc.tcp://sks:4840/");
    e.config.configurationPropertiesSize = 2;
    e.config.configurationProperties = properties;
    e.config.defaultSecurityKeyServicesSize = 1;
    e.config.defaultSecurityKeyServices = &keyService;
    e.config.configurationVersion = 42; /* Ignored */

    /* Nothing changes if all operations fail */
    UA_PubSubManager *psm = getPSM(server);
    ck_assert_uint_eq(updateOne(&e.config, REMOVE | CONNECTION, false), UA_STATUSCODE_BADNOMATCH);
    ck_assert_uint_eq(psm->configurationProperties.mapSize, 0);
    ck_assert_uint_eq(psm->configurationVersion, 0);

    ck_assert_uint_eq(updateOne(&e.config, ADD | CONNECTION, false), UA_STATUSCODE_GOOD);
    UA_PubSubConfiguration2DataType config;
    ck_assert_uint_eq(UA_Server_getPubSubConfiguration(server, &config), UA_STATUSCODE_GOOD);
    ck_assert(config.enabled);
    ck_assert_uint_eq(config.configurationPropertiesSize, 2);
    ck_assert_uint_eq(config.defaultSecurityKeyServicesSize, 1);
    UA_UInt32 version = config.configurationVersion;
    ck_assert_uint_ne(version, 0);
    ck_assert_uint_ne(version, 42);
    UA_PubSubConfiguration2DataType_clear(&config);

    /* Merge the properties, an empty value deletes. Keep the key services. */
    UA_Variant_init(&properties[0].value);
    number = 2;
    e.config.defaultSecurityKeyServicesSize = 0;
    ck_assert_uint_eq(updateOne(&e.config, MODIFY | CONNECTION, false), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(UA_Server_getPubSubConfiguration(server, &config), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(config.configurationPropertiesSize, 1);
    ck_assert(UA_QualifiedName_equal(&config.configurationProperties[0].key, &properties[1].key));
    ck_assert_uint_eq(*(UA_UInt32*)config.configurationProperties[0].value.data, 2);
    ck_assert_uint_eq(config.defaultSecurityKeyServicesSize, 1);
    ck_assert_uint_gt(config.configurationVersion, version);
    version = config.configurationVersion;
    UA_PubSubConfiguration2DataType_clear(&config);

    /* The version also shows changes with the C API, but no others */
    ck_assert_uint_eq(UA_Server_getPubSubConfiguration(server, &config), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(config.configurationVersion, version);
    UA_PubSubConfiguration2DataType_clear(&config);
    ck_assert_uint_eq(UA_Server_removePubSubConnection(server, connection()->head.identifier),
                      UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(UA_Server_getPubSubConfiguration(server, &config), UA_STATUSCODE_GOOD);
    ck_assert_uint_gt(config.configurationVersion, version);
    UA_PubSubConfiguration2DataType_clear(&config);
} END_TEST

START_TEST(SaveAndLoad) {
    Elements e;
    initElements(&e);
    addAll(&e);
    /* The DataSetName is optional when a writer is created with the C API */
    UA_String_clear(&writer()->config.dataSetName);
    UA_PubSubConfiguration2DataType before, after;
    ck_assert_uint_eq(UA_Server_getPubSubConfiguration(server, &before), UA_STATUSCODE_GOOD);
    UA_ByteString file;
    ck_assert_uint_eq(UA_Server_writePubSubConfigurationToByteString(server, &file),
                      UA_STATUSCODE_GOOD);
    UA_Server_disableAllPubSubComponents(server);
    ck_assert_uint_eq(UA_Server_loadPubSubConfigFromByteString(server, file), UA_STATUSCODE_GOOD);
    assertRunning();
    ck_assert_ptr_nonnull(writer()->connectedDataSet);
    ck_assert_ptr_nonnull(reader()->connectedDataSet);
    ck_assert_uint_eq(UA_Server_getPubSubConfiguration(server, &after), UA_STATUSCODE_GOOD);
    ck_assert(UA_order(&before, &after, &UA_TYPES[UA_TYPES_PUBSUBCONFIGURATION2DATATYPE]) ==
              UA_ORDER_EQ);
    UA_PubSubConfiguration2DataType_clear(&after);

    /* The content of the file can also be used for an update */
    ck_assert_uint_eq(UA_Server_decodePubSubConfiguration(server, file, &after),
                      UA_STATUSCODE_GOOD);
    ck_assert(UA_order(&before, &after, &UA_TYPES[UA_TYPES_PUBSUBCONFIGURATION2DATATYPE]) ==
              UA_ORDER_EQ);
    ck_assert_uint_eq(updateOne(&after, MODIFY | CONNECTION, true), UA_STATUSCODE_GOOD);
    UA_PubSubConfiguration2DataType_clear(&after);
    UA_PubSubConfiguration2DataType_clear(&before);

    /* The older DataType is only accepted to load the whole configuration */
    UA_ByteString_clear(&file);
    UA_PubSubConfigurationDataType old = {0};
    UA_UABinaryFileDataType content = {0};
    UA_Variant_setScalar(&content.body, &old, &UA_TYPES[UA_TYPES_PUBSUBCONFIGURATIONDATATYPE]);
    UA_ExtensionObject eo;
    UA_ExtensionObject_setValueNoDelete(&eo, &content, &UA_TYPES[UA_TYPES_UABINARYFILEDATATYPE]);
    ck_assert_uint_eq(UA_encodeBinary(&eo, &UA_TYPES[UA_TYPES_EXTENSIONOBJECT], &file, NULL),
                      UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(UA_Server_decodePubSubConfiguration(server, file, &after),
                      UA_STATUSCODE_BADTYPEMISMATCH);
    UA_ByteString_clear(&file);
} END_TEST

/* A failed load discards the new DataSets as well */
START_TEST(LoadDiscardsIncompleteConfiguration) {
    Elements e;
    initElements(&e);
    UA_StandaloneSubscribedDataSetDataType subscribed[2] = {e.subscribed, e.subscribed};
    subscribed[1].name = UA_STRING("Second");
    e.config.subscribedDataSetsSize = 2;
    e.config.subscribedDataSets = subscribed;
    UA_UABinaryFileDataType content = {0};
    UA_Variant_setScalar(&content.body, &e.config,
                         &UA_TYPES[UA_TYPES_PUBSUBCONFIGURATION2DATATYPE]);
    UA_ExtensionObject eo;
    UA_ExtensionObject_setValueNoDelete(&eo, &content, &UA_TYPES[UA_TYPES_UABINARYFILEDATATYPE]);
    UA_StatusCode expected = UA_STATUSCODE_BADNOTFOUND;
    if(_i == 0) {
        subscribed[1].name = subscribed[0].name;
        expected = UA_STATUSCODE_BADBROWSENAMEDUPLICATED;
    } else {
        e.link.dataSetName = UA_STRING("Missing");
    }
    UA_Server_disableAllPubSubComponents(server);
    ck_assert_uint_eq(loadEncodedFile(&eo), expected);
    assertEmptyFileConfig();
    ck_assert_uint_eq(getPSM(server)->subscribedDataSetsSize, 0);

    /* The names are free again */
    subscribed[1].name = UA_STRING("Second");
    e.link.dataSetName = subscribed[1].name;
    ck_assert_uint_eq(loadEncodedFile(&eo), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(getPSM(server)->subscribedDataSetsSize, 2);
    assertRunning();
} END_TEST

START_TEST(FileNamespaces) {
    UA_UInt16 ns = UA_Server_addNamespace(server, "http://example.org/pubsub");
    ck_assert_uint_eq(ns, 2);
    UA_ByteString file;
    ck_assert_uint_eq(UA_Server_writePubSubConfigurationToByteString(server, &file),
                      UA_STATUSCODE_GOOD);
    UA_ExtensionObject eo;
    ck_assert_uint_eq(UA_decodeBinary(&file, &eo, &UA_TYPES[UA_TYPES_EXTENSIONOBJECT], NULL),
                      UA_STATUSCODE_GOOD);
    UA_UABinaryFileDataType *content = (UA_UABinaryFileDataType*)eo.content.decoded.data;
    ck_assert_uint_eq(content->namespacesSize, 2);
    UA_ByteString_clear(&file);

    /* The first entry is the namespace of the local application */
    UA_String_clear(&content->namespaces[0]);
    content->namespaces[0] = UA_STRING_ALLOC("urn:another:application");
    if(_i == 1) {
        UA_String_clear(&content->namespaces[1]);
        content->namespaces[1] = UA_STRING_ALLOC("http://example.org/other");
    } else if(_i == 2) {
        ck_assert_uint_eq(UA_Array_appendCopy((void**)&content->namespaces,
            &content->namespacesSize, &content->namespaces[1], &UA_TYPES[UA_TYPES_STRING]),
            UA_STATUSCODE_GOOD);
    }
    ck_assert_uint_eq(UA_encodeBinary(&eo, &UA_TYPES[UA_TYPES_EXTENSIONOBJECT], &file, NULL),
                      UA_STATUSCODE_GOOD);
    UA_ExtensionObject_clear(&eo);
    UA_StatusCode expected = _i ? UA_STATUSCODE_BADTYPEMISMATCH : UA_STATUSCODE_GOOD;
    ck_assert_uint_eq(UA_Server_loadPubSubConfigFromByteString(server, file), expected);
    UA_ByteString_clear(&file);
} END_TEST

/***********************/
/* Transport Channels  */
/***********************/

static uintptr_t openChannel, closingChannel;

/* Only the last CLOSING event of the open channel is delayed */
static UA_StatusCode
closeLater(UA_ConnectionManager *cm, uintptr_t connectionId) {
    if(connectionId != openChannel)
        return closeNow(cm, connectionId);
    closingChannel = connectionId;
    return UA_STATUSCODE_GOOD;
}

/* A changed address needs new channels, also if the old ones close later */
START_TEST(ModifyReopensChannels) {
    UA_EventLoop *el = UA_Server_getConfig(server)->eventLoop;
    UA_ConnectionManager *cm = NULL;
    if(_i)
        cm = updateTransport();
    ck_assert_uint_eq(UA_Server_enableAllPubSubComponents(server), UA_STATUSCODE_GOOD);
    Elements e;
    initElements(&e);
    e.address.url = UA_STRING("opc.udp://127.0.0.1:48411/");
    UA_PubSubConfigurationRefDataType refs[2] = {
        ref(ADD | CONNECTION, 0, 0, 0), ref(ADD | READERGROUP, 0, 0, 0)};
    updateGood(&e.config, 2, refs, true);
    ck_assert_uint_eq(connection()->recvChannels.size, 1);

    openChannel = connection()->recvChannels.ids[0];
    closingChannel = 0;
    if(cm)
        cm->closeConnection = closeLater;
    e.address.url = UA_STRING("opc.udp://127.0.0.1:48412/");
    ck_assert_uint_eq(updateOne(&e.config, MODIFY | CONNECTION, true), UA_STATUSCODE_GOOD);
    if(cm) {
        ck_assert_uint_eq(closingChannel, openChannel);
        closeNow(cm, closingChannel);
    }
    for(size_t i = 0; i < 5; i++)
        el->run(el, 1);
    ck_assert_uint_eq(connection()->head.state, UA_PUBSUBSTATE_OPERATIONAL);
    ck_assert_uint_eq(readerGroup()->head.state, UA_PUBSUBSTATE_OPERATIONAL);
    ck_assert_uint_eq(connection()->recvChannels.size, 1);
    ck_assert_uint_ne(connection()->recvChannels.ids[0], 0);

    UA_PubSubConfigurationUpdateResult_clear(&result);
    openChannel = 0;
    UA_Server_disableAllPubSubComponents(server);
    for(size_t i = 0; i < 5; i++)
        el->run(el, 1);
} END_TEST

/* A failed complete update must restore the previous fields even when the
 * proposed DataSet version has no successor. */
START_TEST(RollbackAtVersionLimit) {
    Elements e;
    initElements(&e);
    ck_assert_uint_eq(updateOne(&e.config, ADD | PUBLISHED, true), UA_STATUSCODE_GOOD);
    UA_PublishedDataSet *pds = TAILQ_FIRST(&getPSM(server)->publishedDataSets);
    UA_ConfigurationVersionDataType before = pds->dataSetMetaData.configurationVersion;
    UA_String original = e.field.name;
    e.field.name = UA_STRING("Replacement");
    e.published.dataSetMetaData.configurationVersion.majorVersion = UA_UINT32_MAX;
    e.published.dataSetMetaData.configurationVersion.minorVersion = UA_UINT32_MAX;
    UA_PubSubConfigurationRefDataType refs[] = {
        ref(MODIFY | PUBLISHED, 0, 0, 0), ref(MODIFY | CONNECTION, 0, 0, 0)};
    ck_assert_uint_eq(update(&e.config, 2, refs, true), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(result.referencesResults[1], UA_STATUSCODE_BADNOMATCH);
    ck_assert(UA_String_equal(&original, &pds->dataSetMetaData.fields[0].name));
    ck_assert(UA_ConfigurationVersionDataType_equal(&before,
                                                   &pds->dataSetMetaData.configurationVersion));
    ck_assert(!result.changesApplied);
} END_TEST

/* An unsuccessful change to the standalone mapping must preserve a reader's
 * local override, even though a successful change can supersede it. */
START_TEST(RollbackReaderOverride) {
    Elements e;
    initElements(&e);
    addAll(&e);
    addVariable(5002);
    UA_NodeId id = reader()->head.identifier;
    ck_assert_uint_eq(UA_Server_disableDataSetReader(server, id), UA_STATUSCODE_GOOD);
    UA_DataSetReaderConfig local;
    ck_assert_uint_eq(UA_Server_getDataSetReaderConfig(server, id, &local), UA_STATUSCODE_GOOD);
    local.subscribedDataSet.target.targetVariables[0].targetNodeId = UA_NODEID_NUMERIC(1, 5002);
    ck_assert_uint_eq(UA_Server_updateDataSetReaderConfig(server, id, &local), UA_STATUSCODE_GOOD);
    UA_DataSetReaderConfig_clear(&local);
    ck_assert_ptr_nonnull(reader()->connectedDataSet);
    e.subscribed.dataSetMetaData.description = UA_LOCALIZEDTEXT("", "Temporary");
    UA_PubSubConfigurationRefDataType refs[] = {
        ref(MODIFY | SUBSCRIBED, 0, 0, 0), ref(ADD | CONNECTION, 0, 0, 0)};
    ck_assert_uint_eq(update(&e.config, 2, refs, true), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(result.referencesResults[0], UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(result.referencesResults[1], UA_STATUSCODE_BADBROWSENAMEDUPLICATED);
    ck_assert(!result.changesApplied);
    ck_assert_uint_eq(reader()->config.subscribedDataSet.target.
                      targetVariables[0].targetNodeId.identifier.numeric, 5002);
} END_TEST

/* The two readers are absent from ConfigurationReferences. */
START_TEST(AddGroupIgnoresUnselectedReaders) {
    Elements e;
    initElements(&e);
    ck_assert_uint_eq(updateOne(&e.config, ADD | CONNECTION, true), UA_STATUSCODE_GOOD);
    UA_DataSetReaderDataType readers[2] = {e.reader, e.reader};
    UA_JsonDataSetReaderMessageDataType json = {0};
    UA_UadpDataSetReaderMessageDataType uadp = {0};
    UA_ExtensionObject_setValueNoDelete(&readers[0].messageSettings, &json,
                                        &UA_TYPES[UA_TYPES_JSONDATASETREADERMESSAGEDATATYPE]);
    UA_ExtensionObject_setValueNoDelete(&readers[1].messageSettings, &uadp,
                                        &UA_TYPES[UA_TYPES_UADPDATASETREADERMESSAGEDATATYPE]);
    e.readerGroup.dataSetReaders = readers;
    e.readerGroup.dataSetReadersSize = 2;
    ck_assert_uint_eq(updateOne(&e.config, ADD | READERGROUP, true), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(readerGroup()->readersCount, 0);
    ck_assert_uint_eq(readerGroup()->config.encodingMimeType, UA_PUBSUB_ENCODING_UADP);
} END_TEST

START_TEST(RejectUnusedIndices) {
    Elements e;
    initElements(&e);
    addAll(&e);
    UA_PubSubConfigurationRefDataType r = ref(REMOVE | CONNECTION, 0, 1, 0);
    ck_assert_uint_eq(update(&e.config, 1, &r, true), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(getPSM(server)->connectionsSize, 1);
    ck_assert_uint_eq(result.referencesResults[0], UA_STATUSCODE_BADINVALIDARGUMENT);
    ck_assert(!result.changesApplied);
} END_TEST

START_TEST(RejectDuplicateGroupId) {
    Elements e;
    initElements(&e);
    addAll(&e);
    e.writerGroup.name = UA_STRING("Other group");
    ck_assert_uint_ne(updateOne(&e.config, ADD | WRITERGROUP, true), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(connection()->writerGroupsSize, 1);
} END_TEST

START_TEST(RejectDuplicateWriterIdAcrossGroups) {
    Elements e;
    initElements(&e);
    addAll(&e);
    e.writerGroup.name = UA_STRING("Other group");
    e.writerGroup.writerGroupId++;
    ck_assert_uint_eq(updateOne(&e.config, ADD | WRITERGROUP, true), UA_STATUSCODE_GOOD);
    e.writer.name = UA_STRING("Other writer");
    ck_assert_uint_ne(updateOne(&e.config, ADD | WRITER, true), UA_STATUSCODE_GOOD);
} END_TEST

/* A reservation belongs to its session until used or released. */
START_TEST(RespectReservedIds) {
    Elements e;
    initElements(&e);
    ck_assert_uint_eq(updateOne(&e.config, ADD | CONNECTION, true), UA_STATUSCODE_GOOD);
    UA_NodeId owner, other;
    ck_assert_uint_eq(UA_Server_createSession(server, NULL, NULL, &owner), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(UA_Server_createSession(server, NULL, NULL, &other), UA_STATUSCODE_GOOD);
    UA_UInt16 *groups, *writers;
    lockServer(server);
    UA_StatusCode res = UA_PubSubManager_reserveIds(getPSM(server), owner, 1, 1,
        e.connection.transportProfileUri, &groups, &writers);
    unlockServer(server);
    ck_assert_uint_eq(res, UA_STATUSCODE_GOOD);
    e.writerGroup.writerGroupId = groups[0];
    UA_free(groups);
    UA_free(writers);
    ck_assert_uint_eq(getPSM(server)->reserveIdsSize, 2);
    ck_assert_uint_eq(UA_Server_pushSession(server, _i ? &owner : &other), UA_STATUSCODE_GOOD);
    res = updateOne(&e.config, ADD | WRITERGROUP, true);
    ck_assert_uint_eq(UA_Server_popSession(server), UA_STATUSCODE_GOOD);
    UA_NodeId_clear(&owner);
    UA_NodeId_clear(&other);
    if(_i) {
        ck_assert_uint_eq(res, UA_STATUSCODE_GOOD);
        ck_assert_uint_eq(getPSM(server)->reserveIdsSize, 1);
    } else {
        ck_assert_uint_ne(res, UA_STATUSCODE_GOOD);
        ck_assert_uint_eq(getPSM(server)->reserveIdsSize, 2);
        ck_assert_uint_eq(connection()->writerGroupsSize, 0);
    }
} END_TEST

/* The old source can disappear before an update repairs the mapping.
 * Restoring the configuration must not depend on reading that source. */
START_TEST(RollbackAfterSourceDisappears) {
    Elements e;
    initElements(&e);
    ck_assert_uint_eq(updateOne(&e.config, ADD | PUBLISHED, true), UA_STATUSCODE_GOOD);
    UA_PublishedDataSet *pds = TAILQ_FIRST(&getPSM(server)->publishedDataSets);
    ck_assert_uint_eq(UA_Server_deleteNode(server, e.variable.publishedVariable, true),
                      UA_STATUSCODE_GOOD);
    e.variable.publishedVariable = UA_NODEID_NUMERIC(1, 5001);
    UA_PubSubConfigurationRefDataType refs[] = {
        ref(MODIFY | PUBLISHED, 0, 0, 0), ref(MODIFY | CONNECTION, 0, 0, 0)};
    ck_assert_uint_eq(update(&e.config, 2, refs, true), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(result.referencesResults[1], UA_STATUSCODE_BADNOMATCH);
    ck_assert_uint_eq(TAILQ_FIRST(&pds->fields)->config.field.variable.
                      publishParameters.publishedVariable.identifier.numeric, 5000);
    ck_assert(!result.changesApplied);
} END_TEST

/* An invalid match must not attach a new group to a same-named connection. */
START_TEST(FailedMatchBlocksChild) {
    Elements e;
    initElements(&e);
    ck_assert_uint_eq(updateOne(&e.config, ADD | CONNECTION, true), UA_STATUSCODE_GOOD);
    UA_PubSubConfigurationRefDataType refs[] = {
        ref(MATCH | CONNECTION, 0, 0, 0), ref(ADD | WRITERGROUP, 0, 0, 0)};
    ck_assert_uint_eq(update(&e.config, 2, refs, false), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(result.referencesResults[0], UA_STATUSCODE_BADINVALIDARGUMENT);
    ck_assert_uint_eq(result.referencesResults[1], UA_STATUSCODE_BADNOTFOUND);
    ck_assert_uint_eq(connection()->writerGroupsSize, 0);
} END_TEST

/* A removed reader must no longer constrain its group's encoding. */
#ifdef UA_ENABLE_JSON_ENCODING
START_TEST(RemovedReaderDoesNotConstrainGroup) {
    Elements e;
    initElements(&e);
    UA_UadpDataSetReaderMessageDataType uadp = {0};
    UA_ExtensionObject_setValueNoDelete(&e.reader.messageSettings, &uadp,
                                        &UA_TYPES[UA_TYPES_UADPDATASETREADERMESSAGEDATATYPE]);
    addAll(&e);
    UA_UInt16 encoding = UA_PUBSUB_ENCODING_JSON;
    UA_KeyValuePair hint = {UA_PUBSUB_READER_ENCODING, {0}};
    UA_Variant_setScalar(&hint.value, &encoding, &UA_TYPES[UA_TYPES_UINT16]);
    e.readerGroup.groupProperties = &hint;
    e.readerGroup.groupPropertiesSize = 1;
    UA_PubSubConfigurationRefDataType refs[] = {
        ref(REMOVE | READER, 0, 0, 0), ref(MODIFY | READERGROUP, 0, 0, 0)};
    updateGood(&e.config, 2, refs, true);
    ck_assert_uint_eq(readerGroup()->readersCount, 0);
    ck_assert_uint_eq(readerGroup()->config.encodingMimeType, UA_PUBSUB_ENCODING_JSON);
} END_TEST
#endif

#ifdef UA_ENABLE_MALLOC_SINGLETON
static void *(*previousRealloc)(void *, size_t);
static UA_Boolean propertyAllocationFailed;

static void *
failPropertyAppend(void *ptr, size_t size) {
    if(!ptr && size == sizeof(UA_KeyValuePair) && !propertyAllocationFailed) {
        propertyAllocationFailed = true;
        return NULL;
    }
    return previousRealloc(ptr, size);
}

START_TEST(PropertyAllocationPreservesConnection) {
    Elements e;
    initElements(&e);
    ck_assert_uint_eq(updateOne(&e.config, ADD | CONNECTION, true), UA_STATUSCODE_GOOD);
    UA_KeyValuePair property = {UA_QUALIFIEDNAME(1, "Example"), {0}};
    UA_Variant_setScalar(&property.value, &e.publisherId, &UA_TYPES[UA_TYPES_UINT32]);
    e.config.configurationProperties = &property;
    e.config.configurationPropertiesSize = 1;
    UA_PubSubConfigurationRefDataType r = ref(REMOVE | CONNECTION, 0, 0, 0);
    UA_PubSubConfigurationUpdateResult_clear(&result);
    propertyAllocationFailed = false;
    previousRealloc = UA_reallocSingleton;
    UA_reallocSingleton = failPropertyAppend;
    UA_StatusCode res = UA_Server_updatePubSubConfiguration(server, &e.config, 1, &r,
                                                            true, &result);
    UA_reallocSingleton = previousRealloc;
    ck_assert(propertyAllocationFailed);
    ck_assert_uint_eq(res, UA_STATUSCODE_BADOUTOFMEMORY);
    ck_assert_uint_eq(getPSM(server)->configurationProperties.mapSize, 0);
    ck_assert_uint_eq(getPSM(server)->connectionsSize, 1);
    ck_assert(!result.changesApplied);
} END_TEST
#endif

/* An operation that fails without being the parent of another one */
#define DUPLICATE ref(ADD | PUBLISHED, 0, 0, 0)

/* The transport no longer accepts the old address of the connection */
static UA_StatusCode
rejectOldAddress(UA_ConnectionManager *cm, const UA_KeyValueMap *params, void *application,
                 void *context, UA_ConnectionManager_connectionCallback callback) {
    const UA_String *address = (const UA_String*)
        UA_KeyValueMap_getScalar(params, UA_QUALIFIEDNAME(0, "address"), &UA_TYPES[UA_TYPES_STRING]);
    const UA_Boolean *validate = (const UA_Boolean*)
        UA_KeyValueMap_getScalar(params, UA_QUALIFIEDNAME(0, "validate"), &UA_TYPES[UA_TYPES_BOOLEAN]);
    UA_String old = UA_STRING("224.0.0.22");
    if(validate && *validate && address && UA_String_equal(address, &old))
        return UA_STATUSCODE_BADCONNECTIONREJECTED;
    return openUnlessValidate(cm, params, application, context, callback);
}

START_TEST(RollbackWithoutValidation) {
    Elements e;
    initElements(&e);
    addAll(&e);
    UA_ByteString before = snapshot();
    UA_ConnectionManager *cm = getCM(server->config.eventLoop, UA_STRING("udp"));
    cm->openConnection = rejectOldAddress;
    e.address.url = UA_STRING("opc.udp://224.0.0.23:4840/");
    UA_PubSubConfigurationRefDataType refs[] = {
        ref(MODIFY | CONNECTION, 0, 0, 0), DUPLICATE};
    ck_assert_uint_eq(update(&e.config, 2, refs, true), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(result.referencesResults[0], UA_STATUSCODE_GOOD);
    ck_assert(!result.changesApplied);
    UA_ByteString after = snapshot();
    ck_assert(UA_ByteString_equal(&before, &after));
    UA_ByteString_clear(&before);
    UA_ByteString_clear(&after);
} END_TEST

/* The default encoding of the readers follows from the transport profile */
START_TEST(RollbackTransportProfile) {
    testTransport("mqtt", NULL);
    Elements e;
    initElements(&e);
    e.connection.enabled = false;
    e.address.url = UA_STRING("opc.mqtt://localhost:1883");
    e.connection.transportProfileUri = UA_STRING(
        "http://opcfoundation.org/UA-Profile/Transport/pubsub-mqtt-uadp");
    UA_PubSubConfigurationRefDataType refs[] = {
        ref(ADD | CONNECTION, 0, 0, 0), ref(ADD | PUBLISHED, 0, 0, 0)};
    updateGood(&e.config, 2, refs, true);
    ck_assert(!connection()->json);
    refs[0].configurationMask = MODIFY | CONNECTION;
    e.connection.transportProfileUri = UA_STRING(
        "http://opcfoundation.org/UA-Profile/Transport/pubsub-mqtt-json");
    ck_assert_uint_eq(update(&e.config, 2, refs, true), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(result.referencesResults[0], UA_STATUSCODE_GOOD);
    ck_assert(!result.changesApplied);
    ck_assert(!connection()->json);
    updateGood(&e.config, 1, refs, true);
    ck_assert(connection()->json);
} END_TEST

/* The link of the reader changes, so its nodes are replaced twice */
START_TEST(RollbackReaderLink) {
    Elements e;
    initElements(&e);
    addVariable(5002);
    if(_i == 0)
        UA_ExtensionObject_setValueNoDelete(&e.reader.subscribedDataSet, &e.targets,
                                           &UA_TYPES[UA_TYPES_TARGETVARIABLESDATATYPE]);
    addAll(&e);
    UA_SubscribedDataSet *sds = TAILQ_FIRST(&getPSM(server)->subscribedDataSets);
    if(_i == 1) {
        /* Its own targets in addition to the link */
        UA_NodeId id = reader()->head.identifier;
        UA_DataSetReaderConfig local;
        ck_assert_uint_eq(UA_Server_disableDataSetReader(server, id), UA_STATUSCODE_GOOD);
        ck_assert_uint_eq(UA_Server_getDataSetReaderConfig(server, id, &local), UA_STATUSCODE_GOOD);
        local.subscribedDataSet.target.targetVariables[0].targetNodeId = UA_NODEID_NUMERIC(1, 5002);
        ck_assert_uint_eq(UA_Server_updateDataSetReaderConfig(server, id, &local), UA_STATUSCODE_GOOD);
        UA_DataSetReaderConfig_clear(&local);
        UA_ExtensionObject_setValueNoDelete(&e.reader.subscribedDataSet, &e.targets,
                                           &UA_TYPES[UA_TYPES_TARGETVARIABLESDATATYPE]);
    } else {
        UA_ExtensionObject_setValueNoDelete(&e.reader.subscribedDataSet, &e.link,
            &UA_TYPES[UA_TYPES_STANDALONESUBSCRIBEDDATASETREFDATATYPE]);
    }
    UA_PubSubConfigurationRefDataType refs[] = {
        ref(MODIFY | READER, 0, 0, 0), ref(MODIFY | SUBSCRIBED, 0, 0, 0),
        DUPLICATE};
    UA_ByteString before = snapshot();
    ck_assert_uint_eq(update(&e.config, 3, refs, true), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(result.referencesResults[0], UA_STATUSCODE_GOOD);
    ck_assert(!result.changesApplied);
    UA_ByteString after = snapshot();
    ck_assert(UA_ByteString_equal(&before, &after));
    UA_ByteString_clear(&before);
    UA_ByteString_clear(&after);
    ck_assert_ptr_eq(reader()->connectedDataSet, _i ? sds : NULL);
    ck_assert_ptr_eq(sds->connectedReader, _i ? reader() : NULL);
    ck_assert_uint_eq(reader()->config.subscribedDataSet.target.targetVariables[0].
                      targetNodeId.identifier.numeric, _i ? 5002 : 5001);
} END_TEST

#ifdef UA_ENABLE_JSON_ENCODING
START_TEST(RemovedWriterDoesNotConstrainGroup) {
    Elements e;
    initElements(&e);
    UA_UadpDataSetWriterMessageDataType uadp = {0};
    UA_ExtensionObject_setValueNoDelete(&e.writer.messageSettings, &uadp,
                                        &UA_TYPES[UA_TYPES_UADPDATASETWRITERMESSAGEDATATYPE]);
    addAll(&e);
    UA_ByteString before = snapshot();
    UA_JsonWriterGroupMessageDataType json = {0};
    json.networkMessageContentMask = UA_JSONNETWORKMESSAGECONTENTMASK_NETWORKMESSAGEHEADER |
        UA_JSONNETWORKMESSAGECONTENTMASK_DATASETMESSAGEHEADER;
    UA_ExtensionObject_setValueNoDelete(&e.writerGroup.messageSettings, &json,
                                        &UA_TYPES[UA_TYPES_JSONWRITERGROUPMESSAGEDATATYPE]);
    UA_PubSubConfigurationRefDataType refs[] = {
        ref(REMOVE | WRITER, 0, 0, 0), ref(MODIFY | WRITERGROUP, 0, 0, 0),
        DUPLICATE};
    ck_assert_uint_eq(update(&e.config, 3, refs, true), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(result.referencesResults[1], UA_STATUSCODE_GOOD);
    UA_ByteString after = snapshot();
    ck_assert(UA_ByteString_equal(&before, &after));
    UA_ByteString_clear(&before);
    UA_ByteString_clear(&after);
    updateGood(&e.config, 2, refs, true);
    ck_assert_uint_eq(writerGroup()->config.encodingMimeType, UA_PUBSUB_ENCODING_JSON);
} END_TEST

/* The readers that are added with the group decide about its encoding */
START_TEST(SelectedReaderDeterminesEncoding) {
    Elements e;
    initElements(&e);
    e.config.subscribedDataSetsSize = 0;
    UA_ExtensionObject_setValueNoDelete(&e.reader.subscribedDataSet, &e.targets,
                                       &UA_TYPES[UA_TYPES_TARGETVARIABLESDATATYPE]);
    UA_JsonDataSetReaderMessageDataType json = {0};
    UA_ExtensionObject_setValueNoDelete(&e.reader.messageSettings, &json,
                                        &UA_TYPES[UA_TYPES_JSONDATASETREADERMESSAGEDATATYPE]);
    UA_PubSubConfigurationRefDataType refs[] = {
        ref(ADD | CONNECTION, 0, 0, 0), ref(ADD | READERGROUP, 0, 0, 0),
        ref(ADD | READER, 0, 0, 0)};
    updateGood(&e.config, _i ? 3 : 2, refs, true);
    ck_assert_uint_eq(readerGroup()->config.encodingMimeType,
                      _i ? UA_PUBSUB_ENCODING_JSON : UA_PUBSUB_ENCODING_UADP);
} END_TEST
#endif

/* Unique for the PublisherId, also across connections */
START_TEST(UniqueIdentifiers) {
    Elements e, second;
    initElements(&e);
    addAll(&e);
    initElements(&second);
    second.publisherId = 24;
    second.connection.name = UA_STRING("Second");
    UA_PubSubConfigurationRefDataType add[] = {
        ref(ADD | CONNECTION, 0, 0, 0), ref(ADD | WRITERGROUP, 0, 0, 0),
        ref(ADD | WRITER, 0, 0, 0)};
    updateGood(&second.config, 3, add, true);
    second.publisherId = e.publisherId;
    UA_ByteString before = snapshot();
    ck_assert_uint_eq(updateOne(&second.config, MODIFY | CONNECTION, true),
                      UA_STATUSCODE_BADCONFIGURATIONERROR);
    second.publisherId = 24;

    /* Change the id of a group and a writer */
    UA_WriterGroupDataType groups[2] = {e.writerGroup, e.writerGroup};
    UA_DataSetWriterDataType other = e.writer;
    e.connection.writerGroups = groups;
    e.connection.writerGroupsSize = 2;
    groups[1].name = UA_STRING("Other group");
    groups[1].writerGroupId = 101;
    groups[1].dataSetWriters = &other;
    other.name = UA_STRING("Other writer");
    other.dataSetWriterId = 201;
    UA_PubSubConfigurationRefDataType refs[] = {
        ref(ADD | WRITERGROUP, 0, 1, 0), ref(ADD | WRITER, 0, 1, 0)};
    updateGood(&e.config, 2, refs, true);
    groups[1].writerGroupId = 100;
    other.dataSetWriterId = 200;
    refs[0].configurationMask = MODIFY | WRITERGROUP;
    refs[1].configurationMask = MODIFY | WRITER;
    ck_assert_uint_eq(update(&e.config, 2, refs, false), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(result.referencesResults[0], UA_STATUSCODE_BADCONFIGURATIONERROR);
    ck_assert_uint_eq(result.referencesResults[1], UA_STATUSCODE_BADCONFIGURATIONERROR);

    /* The ids are free if their owners are removed by the same update */
    UA_PubSubConfigurationRefDataType replace[] = {
        refs[0], refs[1], ref(REMOVE | WRITERGROUP, 0, 0, 0)};
    updateGood(&e.config, 3, replace, true);
    ck_assert_uint_eq(updateOne(&second.config, REMOVE | CONNECTION, true), UA_STATUSCODE_GOOD);
    UA_ByteString_clear(&before);

    /* Existing duplicates from the C API do not prevent other changes */
    UA_WriterGroupConfig native = {0};
    native.name = UA_STRING("Native");
    native.writerGroupId = 100;
    native.publishingInterval = 100.0;
    ck_assert_uint_eq(UA_Server_addWriterGroup(server, connection()->head.identifier, &native, NULL),
                      UA_STATUSCODE_GOOD);
    groups[0] = groups[1];
    groups[0].publishingInterval = 77.0;
    ck_assert_uint_eq(updateOne(&e.config, MODIFY | WRITERGROUP, true), UA_STATUSCODE_GOOD);
} END_TEST

static UA_StatusCode
updateInSession(const UA_NodeId *session, const UA_PubSubConfiguration2DataType *config,
                size_t size, const UA_PubSubConfigurationRefDataType *refs) {
    ck_assert_uint_eq(UA_Server_pushSession(server, session), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(update(config, size, refs, true), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(UA_Server_popSession(server), UA_STATUSCODE_GOOD);
    return result.referencesResults[0];
}

START_TEST(ReservationsOfSessions) {
    Elements e;
    initElements(&e);
    addAll(&e);
    UA_PubSubManager *psm = getPSM(server);
    UA_NodeId owner, other;
    ck_assert_uint_eq(UA_Server_createSession(server, NULL, NULL, &owner), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(UA_Server_createSession(server, NULL, NULL, &other), UA_STATUSCODE_GOOD);
    UA_UInt16 *groups, *writers;
    lockServer(server);
    ck_assert_uint_eq(UA_PubSubManager_reserveIds(psm, owner, 1, 2, e.connection.transportProfileUri,
                                                  &groups, &writers), UA_STATUSCODE_GOOD);
    unlockServer(server);

    /* Another session cannot use the ids for a modification */
    UA_PubSubConfigurationRefDataType refs[] = {
        ref(MODIFY | WRITER, 0, 0, 0), DUPLICATE};
    e.writer.dataSetWriterId = writers[0];
    ck_assert_uint_eq(updateInSession(&other, &e.config, 1, refs), UA_STATUSCODE_BADUSERACCESSDENIED);
    ck_assert_uint_eq(writer()->config.dataSetWriterId, 200);
    /* Not used if the update is reverted */
    ck_assert_uint_eq(updateInSession(&owner, &e.config, 2, refs), UA_STATUSCODE_GOOD);
    ck_assert(!result.changesApplied);
    ck_assert_uint_eq(psm->reserveIdsSize, 3);
    ck_assert_uint_eq(updateInSession(&owner, &e.config, 1, refs), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(psm->reserveIdsSize, 2);
    ck_assert_uint_eq(writer()->config.dataSetWriterId, writers[0]);

    /* The reservation ends with the session */
    e.writer.dataSetWriterId = writers[1];
    ck_assert_uint_eq(UA_Server_closeSession(server, &owner), UA_STATUSCODE_GOOD);
    UA_Server_run_iterate(server, false);
    ck_assert_uint_eq(updateInSession(&other, &e.config, 1, refs), UA_STATUSCODE_GOOD);
    UA_free(groups);
    UA_free(writers);
    UA_NodeId_clear(&owner);
    UA_NodeId_clear(&other);
} END_TEST

START_TEST(ParentsInTheSameUpdate) {
    Elements e;
    initElements(&e);
    /* One of the operations for the parent has to succeed */
    UA_PubSubConfigurationRefDataType twice[] = {
        ref(ADD | CONNECTION, 0, 0, 0), ref(ADD | CONNECTION, 0, 0, 0),
        ref(ADD | WRITERGROUP, 0, 0, 0)};
    ck_assert_uint_eq(update(&e.config, 3, twice, false), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(result.referencesResults[0], UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(result.referencesResults[1], UA_STATUSCODE_BADBROWSENAMEDUPLICATED);
    ck_assert_uint_eq(result.referencesResults[2], UA_STATUSCODE_GOOD);

    /* Not even if a component with the name exists */
    UA_UInt32 parents[] = {ADD | WRITERGROUP, MATCH | WRITERGROUP, ADD | MATCH | WRITERGROUP,
                           ADD | REMOVE | WRITERGROUP, ADD | WRITERGROUP};
    for(size_t i = 0; i < 5; i++) {
        UA_PubSubConfigurationRefDataType refs[] = {
            ref(parents[i], 0, 0, i == 4 ? 1 : 0), ref(ADD | WRITER, 0, 0, 0)};
        ck_assert_uint_eq(update(&e.config, 2, refs, false), UA_STATUSCODE_GOOD);
        ck_assert_uint_ne(result.referencesResults[0], UA_STATUSCODE_GOOD);
        ck_assert_uint_eq(result.referencesResults[1], UA_STATUSCODE_BADNOTFOUND);
        ck_assert_uint_eq(writerGroup()->writersCount, 0);
    }
    /* Without an operation for the parent, only its name is relevant */
    e.writer.dataSetName = UA_STRING_NULL;
    ck_assert_uint_eq(updateOne(&e.config, ADD | WRITER, false), UA_STATUSCODE_GOOD);
} END_TEST

START_TEST(UnusedIndices) {
    Elements e;
    initElements(&e);
    addAll(&e);
    UA_ByteString before = snapshot();
    UA_PubSubConfigurationRefDataType refs[] = {
        ref(REMOVE | CONNECTION, 0, 0, 1), ref(REMOVE | CONNECTION, 0, 1, 0),
        ref(REMOVE | WRITERGROUP, 0, 0, 1), ref(REMOVE | READERGROUP, 0, 0, 1),
        ref(REMOVE | PUBLISHED, 1, 0, 0), ref(REMOVE | PUBLISHED, 0, 1, 0),
        ref(REMOVE | SUBSCRIBED, 1, 0, 0), ref(REMOVE | SUBSCRIBED, 0, 1, 0)};
    ck_assert_uint_eq(update(&e.config, 8, refs, false), UA_STATUSCODE_GOOD);
    ck_assert(!result.changesApplied);
    for(size_t i = 0; i < 8; i++)
        ck_assert_uint_eq(result.referencesResults[i], UA_STATUSCODE_BADINVALIDARGUMENT);
    UA_ByteString after = snapshot();
    ck_assert(UA_ByteString_equal(&before, &after));
    UA_ByteString_clear(&before);
    UA_ByteString_clear(&after);
} END_TEST

#ifdef UA_ENABLE_ENCRYPTION
/* The rollback has to bring back the policy and the keys of the group */
START_TEST(RollbackGroupSecurity) {
    UA_ServerConfig *sc = UA_Server_getConfig(server);
    sc->pubSubConfig.securityPolicies = (UA_PubSubSecurityPolicy*)
        UA_calloc(1, sizeof(UA_PubSubSecurityPolicy));
    ck_assert_ptr_nonnull(sc->pubSubConfig.securityPolicies);
    ck_assert_uint_eq(UA_PubSubSecurityPolicy_Aes128Ctr(
        sc->pubSubConfig.securityPolicies, sc->logging), UA_STATUSCODE_GOOD);
    sc->pubSubConfig.securityPoliciesSize = 1;
    Elements e;
    initElements(&e);
    if(_i == 1) {
        e.writerGroup.securityMode = UA_MESSAGESECURITYMODE_SIGNANDENCRYPT;
        e.readerGroup.securityMode = UA_MESSAGESECURITYMODE_SIGNANDENCRYPT;
        e.writerGroup.securityGroupId = e.readerGroup.securityGroupId = UA_STRING("A");
    }
    addAll(&e);
    UA_PubSubSecurityPolicy *policy = writerGroup()->config.securityPolicy;
    ck_assert_ptr_eq(policy, _i ? sc->pubSubConfig.securityPolicies : NULL);
#ifdef UA_ENABLE_PUBSUB_SKS
    UA_PubSubKeyStorage *keys = writerGroup()->keyStorage;
    ck_assert((keys != NULL) == (_i == 1));
#endif
    UA_ByteString before = snapshot();
    e.writerGroup.securityMode = UA_MESSAGESECURITYMODE_SIGN;
    e.readerGroup.securityMode = UA_MESSAGESECURITYMODE_SIGN;
    e.writerGroup.securityGroupId = e.readerGroup.securityGroupId = UA_STRING("B");
    UA_PubSubConfigurationRefDataType refs[] = {
        ref(MODIFY | WRITERGROUP, 0, 0, 0), ref(MODIFY | READERGROUP, 0, 0, 0),
        DUPLICATE};
    for(size_t i = 0; i < 2; i++) {
        ck_assert_uint_eq(update(&e.config, 3, refs, true), UA_STATUSCODE_GOOD);
        ck_assert_uint_eq(result.referencesResults[0], UA_STATUSCODE_GOOD);
        ck_assert_uint_eq(result.referencesResults[1], UA_STATUSCODE_GOOD);
        ck_assert(!result.changesApplied);
        UA_ByteString after = snapshot();
        ck_assert(UA_ByteString_equal(&before, &after));
        UA_ByteString_clear(&after);
        ck_assert_ptr_eq(writerGroup()->config.securityPolicy, policy);
        ck_assert_ptr_eq(readerGroup()->config.securityPolicy, policy);
#ifdef UA_ENABLE_PUBSUB_SKS
        ck_assert_ptr_eq(writerGroup()->keyStorage, keys);
        ck_assert_ptr_eq(readerGroup()->keyStorage, keys);
        ck_assert_ptr_eq(LIST_FIRST(&getPSM(server)->pubSubKeyList), keys);
        if(keys) {
            ck_assert_uint_eq(keys->referenceCount, 2);
            ck_assert_ptr_null(LIST_NEXT(keys, keyStorageList));
        }
#endif
    }
    UA_ByteString_clear(&before);
    updateGood(&e.config, 2, refs, true);
#ifdef UA_ENABLE_PUBSUB_SKS
    keys = writerGroup()->keyStorage;
    ck_assert_ptr_nonnull(keys);
    ck_assert_ptr_eq(LIST_FIRST(&getPSM(server)->pubSubKeyList), keys);
    ck_assert_uint_eq(keys->referenceCount, 2);
    ck_assert_ptr_null(LIST_NEXT(keys, keyStorageList));
#endif
    ck_assert_uint_eq(updateOne(&e.config, REMOVE | CONNECTION, true), UA_STATUSCODE_GOOD);
} END_TEST
#endif

#ifdef UA_ENABLE_MALLOC_SINGLETON
static size_t allocations, failAt;
static void *(*realMalloc)(size_t);
static void *(*realCalloc)(size_t, size_t);
static void *(*realRealloc)(void *, size_t);

static void *failingMalloc(size_t size) {
    return ++allocations == failAt ? NULL : realMalloc(size);
}
static void *failingCalloc(size_t count, size_t size) {
    return ++allocations == failAt ? NULL : realCalloc(count, size);
}
static void *failingRealloc(void *ptr, size_t size) {
    return ++allocations == failAt ? NULL : realRealloc(ptr, size);
}

/* Fail every allocation once. Either the complete update succeeds or the
 * previous configuration remains. */
START_TEST(FailedAllocations) {
    realMalloc = UA_mallocSingleton;
    realCalloc = UA_callocSingleton;
    realRealloc = UA_reallocSingleton;
    size_t reverted = 0;
    UA_Boolean fresh = true;
    for(failAt = 1;; failAt++) {
        if(!fresh) {
            teardownUpdate();
            setupUpdate();
        }
        Elements e, second;
        initElements(&e);
        initElements(&second);
        second.publisherId = 24;
        second.connection.name = UA_STRING("Second");
        if(fresh || TAILQ_EMPTY(&getPSM(server)->connections)) {
            UA_PubSubConfigurationRefDataType add[] = {
                ref(ADD | CONNECTION, 0, 0, 0), ref(ADD | WRITERGROUP, 0, 0, 0)};
            if(TAILQ_EMPTY(&getPSM(server)->connections)) {
                addAll(&e);
                updateGood(&second.config, 2, add, true);
            }
        }
        UA_KeyValuePair property = {UA_QUALIFIEDNAME(1, "key"), {0}};
        UA_Variant_setScalar(&property.value, &e.publisherId, &UA_TYPES[UA_TYPES_UINT32]);
        UA_PubSubConnectionDataType connections[3] = {e.connection, second.connection, e.connection};
        connections[2].name = UA_STRING_NULL;
        UA_Variant_init(&connections[2].publisherId);
        UA_PublishedDataSetDataType dataSets[2] = {e.published, e.published};
        dataSets[1].name = UA_STRING_NULL;
        e.config.connections = connections;
        e.config.connectionsSize = 3;
        e.config.publishedDataSets = dataSets;
        e.config.publishedDataSetsSize = 2;
        e.config.configurationProperties = &property;
        e.config.configurationPropertiesSize = 1;
        e.address.url = UA_STRING("opc.udp://224.0.0.23:4840/");
        e.field.name = UA_STRING("Renamed");
        e.subscribed.dataSetMetaData.description = UA_LOCALIZEDTEXT("", "Changed");
        UA_ExtensionObject_setValueNoDelete(&e.reader.subscribedDataSet, &e.targets,
                                           &UA_TYPES[UA_TYPES_TARGETVARIABLESDATATYPE]);
        UA_PubSubConfigurationRefDataType refs[] = {
            ref(REMOVE | CONNECTION, 1, 0, 0), ref(MODIFY | CONNECTION, 0, 0, 0),
            ref(MODIFY | WRITERGROUP, 0, 0, 0), ref(MODIFY | WRITER, 0, 0, 0),
            ref(MODIFY | READERGROUP, 0, 0, 0), ref(MODIFY | READER, 0, 0, 0),
            ref(MODIFY | PUBLISHED, 0, 0, 0), ref(MODIFY | SUBSCRIBED, 0, 0, 0),
            ref(ADD | CONNECTION, 2, 0, 0), ref(ADD | WRITERGROUP, 2, 0, 0),
            ref(ADD | PUBLISHED, 0, 0, 1)};
        UA_ByteString before = snapshot();
        UA_PubSubConfigurationUpdateResult_clear(&result);
        allocations = 0;
        UA_mallocSingleton = failingMalloc;
        UA_callocSingleton = failingCalloc;
        UA_reallocSingleton = failingRealloc;
        UA_StatusCode res = UA_Server_updatePubSubConfiguration(server, &e.config, 11, refs,
                                                                true, &result);
        UA_mallocSingleton = realMalloc;
        UA_callocSingleton = realCalloc;
        UA_reallocSingleton = realRealloc;
        if(allocations < failAt) {
            UA_ByteString_clear(&before);
            ck_assert_uint_eq(res, UA_STATUSCODE_GOOD);
            break;
        }
        fresh = !result.changesApplied;
        if(result.changesApplied) {
            /* Not every failure is relevant, for example of a log message */
            for(size_t i = 0; i < result.referencesResultsSize; i++)
                ck_assert_msg(result.referencesResults[i] == UA_STATUSCODE_GOOD,
                              "Allocation %u, reference %u: %s", (unsigned)failAt, (unsigned)i,
                              UA_StatusCode_name(result.referencesResults[i]));
            ck_assert_uint_eq(getPSM(server)->configurationProperties.mapSize, 1);
        } else {
            reverted++;
            UA_ByteString after = snapshot();
            ck_assert_msg(UA_ByteString_equal(&before, &after), "Allocation %u", (unsigned)failAt);
            UA_ByteString_clear(&after);
            ck_assert_uint_eq(getPSM(server)->configurationProperties.mapSize, 0);
        }
        UA_ByteString_clear(&before);
    }
    ck_assert(result.changesApplied);
    UA_LOG_INFO(UA_Server_getConfig(server)->logging, UA_LOGCATEGORY_PUBSUB,
                "%u allocations failed, %u updates were reverted",
                (unsigned)(failAt - 1), (unsigned)reverted);
    ck_assert_uint_gt(reverted, 100);
} END_TEST
#endif

int main(void) {
    Suite *s = suite_create("PubSub configuration update");
    TCase *tc;

    tc = tcase_create("Add and Match");
    tcase_add_checked_fixture(tc, setupUpdate, teardownUpdate);
    tcase_add_test(tc, AddInAnyOrder);
    tcase_add_loop_test(tc, ElementsBelowAreIgnored, 0, 2);
    tcase_add_test(tc, AddAssignsNamesAndIdentifiers);
    tcase_add_test(tc, AddWriterWithoutDataSet);
    tcase_add_loop_test(tc, InvalidReferences, 0, 2);
    tcase_add_test(tc, RejectUnusedIndices);
    tcase_add_test(tc, UnusedIndices);
    tcase_add_loop_test(tc, FailedParent, 0, 2);
    tcase_add_test(tc, FailedMatchBlocksChild);
    tcase_add_test(tc, ParentsInTheSameUpdate);
    tcase_add_loop_test(tc, MatchConnectionAndGroups, 0, 2);
    tcase_add_test(tc, MatchRespectsGroupHeader);
    tcase_add_test(tc, AddGroupIgnoresUnselectedReaders);
    tcase_add_test(tc, RejectDuplicateGroupId);
    tcase_add_test(tc, RejectDuplicateWriterIdAcrossGroups);
    tcase_add_test(tc, UniqueIdentifiers);
    tcase_add_loop_test(tc, RespectReservedIds, 0, 2);
    tcase_add_test(tc, ReservationsOfSessions);
#ifdef UA_ENABLE_JSON_ENCODING
    tcase_add_loop_test(tc, SelectedReaderDeterminesEncoding, 0, 2);
#endif
    suite_add_tcase(s, tc);

    tc = tcase_create("Modify and Remove");
    tcase_add_checked_fixture(tc, setupUpdate, teardownUpdate);
    tcase_add_loop_test(tc, ModifyKeepsIdentityAndRuntimeSettings, 0, 2);
    tcase_add_loop_test(tc, MetadataIsKept, 0, 2);
    tcase_add_loop_test(tc, VersionOfDataSet, 0, 2);
    tcase_add_test(tc, ModifyTemplateDataSet);
    tcase_add_loop_test(tc, ReservedGroupProperties, 0, 2);
    tcase_add_loop_test(tc, ModifyReaderMapping, 0, 2);
    tcase_add_test(tc, ModifyEnabledFlag);
    tcase_add_test(tc, ModifyWithoutMessageSettings);
    tcase_add_loop_test(tc, OtherComponentsKeepRunning, 0, 2);
    tcase_add_loop_test(tc, RemoveWithChildren, 0, 2);
    tcase_add_loop_test(tc, RemoveDataSetWithUsers, 0, 2);
    tcase_add_loop_test(tc, ReplaceWithSameName, 0, 2);
    tcase_add_loop_test(tc, ReplaceDataSetWithSameFieldId, 0, 2);
#ifdef UA_ENABLE_JSON_ENCODING
    tcase_add_test(tc, RemovedReaderDoesNotConstrainGroup);
    tcase_add_test(tc, RemovedWriterDoesNotConstrainGroup);
#endif
    suite_add_tcase(s, tc);

    tc = tcase_create("Complete Update");
    tcase_add_checked_fixture(tc, setupUpdate, teardownUpdate);
    tcase_set_timeout(tc, 120);
    tcase_add_test(tc, CompleteUpdateIsReverted);
    tcase_add_test(tc, RevertWithoutPermissions);
    tcase_add_test(tc, RollbackAtVersionLimit);
    tcase_add_test(tc, RollbackReaderOverride);
    tcase_add_loop_test(tc, RollbackReaderLink, 0, 2);
    tcase_add_test(tc, RollbackAfterSourceDisappears);
    tcase_add_test(tc, RollbackWithoutValidation);
    tcase_add_test(tc, RollbackTransportProfile);
    tcase_add_loop_test(tc, CallbackChangesConfiguration, 0, 2);
    tcase_add_loop_test(tc, StateCallbackChangesComponent, 0, 2);
    tcase_add_test(tc, UpdateDuringCreation);
#ifdef UA_ENABLE_ENCRYPTION
    tcase_add_loop_test(tc, RollbackGroupSecurity, 0, 2);
#endif
#ifdef UA_ENABLE_MALLOC_SINGLETON
    tcase_add_test(tc, PropertyAllocationPreservesConnection);
    tcase_add_test(tc, FailedAllocations);
#endif
    suite_add_tcase(s, tc);

    tc = tcase_create("Configuration");
    tcase_add_checked_fixture(tc, setupUpdate, teardownUpdate);
    tcase_add_test(tc, SaveReaderWithOwnTargets);
    tcase_add_loop_test(tc, VersionOfLoadedFile, 0, 2);
    tcase_add_test(tc, UpdateWhileDisabled);
    tcase_add_test(tc, TopLevelFields);
    tcase_add_test(tc, SaveAndLoad);
    tcase_add_loop_test(tc, LoadDiscardsIncompleteConfiguration, 0, 2);
#ifdef UA_ENABLE_PUBSUB_INFORMATIONMODEL
    tcase_add_test(tc, LoadAndDeleteMethods);
    tcase_add_loop_test(tc, DeleteMethodAndUpdate, 0, 3);
    tcase_add_loop_test(tc, DeleteMethodFromStateCallback, 0, 6);
#endif
#ifdef UA_ENABLE_ENCRYPTION
    tcase_add_test(tc, SecuredGroups);
#endif
    suite_add_tcase(s, tc);

    TCase *tc_file = tcase_create("File");
    tcase_add_checked_fixture(tc_file, setupFileValidation, teardown);
    tcase_add_test(tc_file, AmbiguousNames);
    tcase_add_loop_test(tc_file, FileNamespaces, 0, 3);
    tcase_add_loop_test(tc_file, ModifyReopensChannels, 0, 2);
    suite_add_tcase(s, tc_file);

    SRunner *sr = srunner_create(s);
    srunner_set_fork_status(sr, CK_NOFORK);
    srunner_run_all(sr, CK_NORMAL);
    int number_failed = srunner_ntests_failed(sr);
    srunner_free(sr);
    return (number_failed == 0) ? EXIT_SUCCESS : EXIT_FAILURE;
}
