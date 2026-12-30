/* This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/.
 *
 * Copyright (c) 2017 - 2018 Fraunhofer IOSB (Author: Andreas Ebner)
 * Copyright 2026 (c) o6 Automation GmbH (Author: Andreas Ebner)
 */

#include <open62541/server_config_default.h>
#include <open62541/server_pubsub.h>

#include "ua_server_internal.h"
#include "ua_pubsub_internal.h"
#include "test_helpers.h"
#include "testing_clock.h"

#include <check.h>
#include <stdlib.h>

UA_Server *server = NULL;

static void setup(void) {
    server = UA_Server_newForUnitTest();
    ck_assert(server != NULL);
    UA_Server_run_startup(server);
}

static void teardown(void) {
    UA_Server_run_shutdown(server);
    UA_Server_delete(server);
}

START_TEST(AddPDSWithMinimalValidConfiguration){
    UA_PubSubManager *psm = getPSM(server);
    UA_StatusCode retVal = UA_STATUSCODE_GOOD;
    UA_PublishedDataSetConfig pdsConfig;
    memset(&pdsConfig, 0, sizeof(UA_PublishedDataSetConfig));
    pdsConfig.publishedDataSetType = UA_PUBSUB_DATASET_PUBLISHEDITEMS;
    pdsConfig.name = UA_STRING("TEST PDS 1");
    retVal |= UA_Server_addPublishedDataSet(server, &pdsConfig, NULL).addResult;
    ck_assert_uint_eq(psm->publishedDataSetsSize, 1);
    ck_assert_int_eq(retVal, UA_STATUSCODE_GOOD);
    UA_NodeId newPDSNodeID;
    pdsConfig.name = UA_STRING("TEST PDS 2");
    retVal |= UA_Server_addPublishedDataSet(server, &pdsConfig, &newPDSNodeID).addResult;
    ck_assert_uint_eq(psm->publishedDataSetsSize, 2);
    ck_assert_int_eq(newPDSNodeID.identifierType, UA_NODEIDTYPE_NUMERIC);
    ck_assert_int_ne(newPDSNodeID.identifier.numeric, 0);
    ck_assert_int_eq(retVal, UA_STATUSCODE_GOOD);
} END_TEST

START_TEST(AddRemoveAddPDSWithMinimalValidConfiguration){
    UA_PubSubManager *psm = getPSM(server);
    UA_StatusCode retVal = UA_STATUSCODE_GOOD;
    UA_PublishedDataSetConfig pdsConfig;
    memset(&pdsConfig, 0, sizeof(UA_PublishedDataSetConfig));
    pdsConfig.publishedDataSetType = UA_PUBSUB_DATASET_PUBLISHEDITEMS;
    pdsConfig.name = UA_STRING("TEST PDS 1");
    UA_NodeId newPDSNodeID;
    retVal |= UA_Server_addPublishedDataSet(server, &pdsConfig, &newPDSNodeID).addResult;
    ck_assert_uint_eq(psm->publishedDataSetsSize, 1);
    ck_assert_int_eq(retVal, UA_STATUSCODE_GOOD);
    retVal |= UA_Server_removePublishedDataSet(server, newPDSNodeID);
    ck_assert_uint_eq(psm->publishedDataSetsSize, 0);
    ck_assert_int_eq(retVal, UA_STATUSCODE_GOOD);
    retVal |= UA_Server_addPublishedDataSet(server, &pdsConfig, &newPDSNodeID).addResult;
    ck_assert_uint_eq(psm->publishedDataSetsSize, 1);
    ck_assert_int_eq(retVal, UA_STATUSCODE_GOOD);
} END_TEST

START_TEST(AddPDSWithNullConfig){
    UA_PubSubManager *psm = getPSM(server);
    UA_StatusCode retVal = UA_STATUSCODE_GOOD;
    retVal |= UA_Server_addPublishedDataSet(server, NULL, NULL).addResult;
    ck_assert_uint_eq(psm->publishedDataSetsSize, 0);
    ck_assert_int_ne(retVal, UA_STATUSCODE_GOOD);
} END_TEST

START_TEST(AddPDSWithUnsupportedType){
    UA_PubSubManager *psm = getPSM(server);
    UA_StatusCode retVal = UA_STATUSCODE_GOOD;
    UA_PublishedDataSetConfig pdsConfig;
    memset(&pdsConfig, 0, sizeof(UA_PublishedDataSetConfig));
    pdsConfig.name = UA_STRING("TEST PDS 1");
    pdsConfig.publishedDataSetType = UA_PUBSUB_DATASET_PUBLISHEDEVENTS;
    retVal = UA_Server_addPublishedDataSet(server, &pdsConfig, NULL).addResult;
    ck_assert_uint_eq(psm->publishedDataSetsSize, 0);
    ck_assert_int_eq(retVal, UA_STATUSCODE_BADINVALIDARGUMENT);
    pdsConfig.publishedDataSetType = UA_PUBSUB_DATASET_PUBLISHEDEVENTS_TEMPLATE;
    retVal = UA_Server_addPublishedDataSet(server, &pdsConfig, NULL).addResult;
    ck_assert_uint_eq(psm->publishedDataSetsSize, 0);
    ck_assert_int_eq(retVal, UA_STATUSCODE_BADINVALIDARGUMENT);
} END_TEST

START_TEST(TemplateFieldsShareContractWithUniqueHandles) {
    UA_PublishedVariableDataType variables[2] = {0};
    UA_FieldMetaData fields[2];
    for(size_t i = 0; i < 2; i++) {
        variables[i].publishedVariable = UA_NODEID_NUMERIC(0, UA_NS0ID_SERVER_SERVERSTATUS_SECONDSTILLSHUTDOWN);
        variables[i].attributeId = UA_ATTRIBUTEID_VALUE;
        UA_FieldMetaData_init(&fields[i]);
        fields[i].name = UA_STRING(i ? "Second" : "First");
        fields[i].dataSetFieldId = UA_Guid_random();
        fields[i].dataType = UA_NODEID_NUMERIC(0, UA_NS0ID_UINT32);
        fields[i].builtInType = UA_NS0ID_UINT32;
        fields[i].valueRank = UA_VALUERANK_SCALAR;
    }
    UA_PublishedDataSetConfig config = {0};
    config.publishedDataSetType = UA_PUBSUB_DATASET_PUBLISHEDITEMS_TEMPLATE;
    config.config.itemsTemplate.variablesToAddSize = 2;
    config.config.itemsTemplate.variablesToAdd = variables;
    config.config.itemsTemplate.metaData.fieldsSize = 2;
    config.config.itemsTemplate.metaData.fields = fields;
    config.config.itemsTemplate.metaData.configurationVersion.majorVersion = 1;
    config.config.itemsTemplate.metaData.configurationVersion.minorVersion = 1;
    UA_NodeId handles[4];
    for(size_t i = 0; i < 2; i++) {
        config.name = UA_STRING(i ? "Second" : "First");
        UA_NodeId id;
        ck_assert_uint_eq(UA_Server_addPublishedDataSet(server, &config, &id).addResult,
                          UA_STATUSCODE_GOOD);
        UA_PublishedDataSet *pds = UA_PublishedDataSet_find(getPSM(server), id);
        ck_assert(UA_DataSetMetaDataType_equal(&pds->dataSetMetaData, &config.config.itemsTemplate.metaData));
        UA_DataSetField *field = TAILQ_FIRST(&pds->fields);
        for(size_t j = 0; j < 2; j++) {
            ck_assert_ptr_nonnull(field);
            ck_assert(UA_FieldMetaData_equal(&pds->dataSetMetaData.fields[j], &fields[j]));
            UA_DataSetFieldConfig restored;
            ck_assert_uint_eq(UA_Server_getDataSetFieldConfig(server, field->identifier,
                                                             &restored), UA_STATUSCODE_GOOD);
            ck_assert(UA_Guid_equal(&restored.field.variable.dataSetFieldId,
                                    &fields[j].dataSetFieldId));
            UA_DataSetFieldConfig_clear(&restored);
            handles[i * 2 + j] = field->identifier;
            for(size_t k = 0; k < i * 2 + j; k++)
                ck_assert(!UA_NodeId_equal(&handles[k], &field->identifier));
            ck_assert_ptr_eq(UA_DataSetField_find(getPSM(server), field->identifier), field);
            field = TAILQ_NEXT(field, listEntry);
        }
    }
    ck_assert_uint_eq(UA_Server_removeDataSetField(server, handles[3]).result, UA_STATUSCODE_GOOD);
    ck_assert_ptr_nonnull(UA_DataSetField_find(getPSM(server), handles[1]));
} END_TEST

static UA_NodeId
addTemplate(UA_PublishedVariableDataType *variable) {
    variable->publishedVariable =
        UA_NODEID_NUMERIC(0, UA_NS0ID_SERVER_SERVERSTATUS_SECONDSTILLSHUTDOWN);
    variable->attributeId = UA_ATTRIBUTEID_VALUE;
    UA_FieldMetaData field = {0};
    field.name = UA_STRING("Countdown");
    field.dataType = UA_NODEID_NUMERIC(0, UA_NS0ID_UINT32);
    field.builtInType = UA_NS0ID_UINT32;
    field.valueRank = UA_VALUERANK_SCALAR;
    UA_PublishedDataSetConfig config = {0};
    config.name = UA_STRING("Template");
    config.sessionId = UA_NODEID_STRING(1, "session");
    config.context = variable;
    config.publishedDataSetType = UA_PUBSUB_DATASET_PUBLISHEDITEMS_TEMPLATE;
    UA_PublishedDataItemsTemplateConfig *t = &config.config.itemsTemplate;
    t->variablesToAddSize = 1;
    t->variablesToAdd = variable;
    t->metaData.name = UA_STRING("Schema");
    t->metaData.fieldsSize = 1;
    t->metaData.fields = &field;
    UA_NodeId id;
    ck_assert_uint_eq(UA_Server_addPublishedDataSet(server, &config, &id).addResult,
                      UA_STATUSCODE_GOOD);
    return id;
}

START_TEST(TemplateReflectsFieldEdits) {
    UA_PublishedVariableDataType variable = {0};
    UA_NodeId id = addTemplate(&variable);
    UA_PublishedDataSet *pds = UA_PublishedDataSet_find(getPSM(server), id);
    UA_NodeId old = TAILQ_FIRST(&pds->fields)->identifier;
    /* A null id in a supplied schema stays null. */
    UA_DataSetFieldConfig restored;
    ck_assert_uint_eq(UA_Server_getDataSetFieldConfig(server, old, &restored), UA_STATUSCODE_GOOD);
    ck_assert(UA_Guid_equal(&restored.field.variable.dataSetFieldId, &UA_GUID_NULL));
    UA_DataSetFieldConfig_clear(&restored);
    ck_assert_uint_eq(UA_Server_removeDataSetField(server, old).result, UA_STATUSCODE_GOOD);

    /* A read-modify-write of the session must not resurrect a removed field. */
    UA_PublishedDataSetConfig config;
    ck_assert_uint_eq(UA_Server_getPublishedDataSetConfig(server, id, &config),
                      UA_STATUSCODE_GOOD);
    UA_NodeId_clear(&config.sessionId);
    ck_assert_uint_eq(UA_Server_updatePublishedDataSetConfig(server, id, &config),
                      UA_STATUSCODE_GOOD);
    UA_PublishedDataSetConfig_clear(&config);
    UA_DataSetMetaDataType metadata;
    ck_assert_uint_eq(UA_Server_getPublishedDataSetMetaData(server, id, &metadata),
                      UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(metadata.fieldsSize, 0);
    UA_DataSetMetaDataType_clear(&metadata);

    UA_DataSetFieldConfig field;
    memset(&field, 0, sizeof(field));
    variable.samplingIntervalHint = 42;
    field.field.variable.publishParameters = variable;
    field.field.variable.fieldNameAlias = UA_STRING("New");
    UA_NodeId handle;
    ck_assert_uint_eq(UA_Server_addDataSetField(server, id, &field, &handle).result,
                      UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(UA_Server_getPublishedDataSetConfig(server, id, &config),
                      UA_STATUSCODE_GOOD);
    UA_PublishedDataItemsTemplateConfig *t = &config.config.itemsTemplate;
    ck_assert_uint_eq(t->variablesToAddSize, 1);
    ck_assert(UA_PublishedVariableDataType_equal(&variable, t->variablesToAdd));
    ck_assert_uint_eq(UA_Server_getPublishedDataSetMetaData(server, id, &metadata),
                      UA_STATUSCODE_GOOD);
    ck_assert(UA_DataSetMetaDataType_equal(&metadata, &t->metaData));

    /* A local append generates one FieldId for both public views. */
    ck_assert_uint_eq(UA_Server_getDataSetFieldConfig(server, handle, &restored),
                      UA_STATUSCODE_GOOD);
    ck_assert(UA_Guid_equal(&field.field.variable.dataSetFieldId, &UA_GUID_NULL));
    ck_assert(!UA_Guid_equal(&metadata.fields[0].dataSetFieldId, &UA_GUID_NULL));
    ck_assert(UA_Guid_equal(&restored.field.variable.dataSetFieldId,
                            &metadata.fields[0].dataSetFieldId));
    UA_DataSetFieldConfig_clear(&restored);
    UA_DataSetMetaDataType_clear(&metadata);
    UA_PublishedDataSetConfig_clear(&config);
} END_TEST

START_TEST(TemplateArrayContract) {
    /* Rank zero allows concrete array ranks. Zero lengths are wildcards. */
    UA_UInt32 values[2] = {11, 22};
    UA_UInt32 limit = (_i == 1) ? 0 : 2;
    UA_VariableAttributes attr = UA_VariableAttributes_default;
    attr.dataType = UA_TYPES[UA_TYPES_UINT32].typeId;
    attr.valueRank = (_i == 0 || _i == 3) ?
        UA_VALUERANK_ONE_OR_MORE_DIMENSIONS : UA_VALUERANK_ONE_DIMENSION;
    if(attr.valueRank == UA_VALUERANK_ONE_DIMENSION) {
        attr.arrayDimensionsSize = 1;
        attr.arrayDimensions = &limit;
    }
    UA_Variant_setArray(&attr.value, values, 2, &UA_TYPES[UA_TYPES_UINT32]);
    UA_NodeId source;
    ck_assert_uint_eq(UA_Server_addVariableNode(server, UA_NODEID_NULL,
        UA_NODEID_NUMERIC(0, UA_NS0ID_OBJECTSFOLDER), UA_NODEID_NUMERIC(0, UA_NS0ID_ORGANIZES),
        UA_QUALIFIEDNAME(1, "Array"), UA_NODEID_NUMERIC(0, UA_NS0ID_BASEDATAVARIABLETYPE),
        attr, NULL, &source), UA_STATUSCODE_GOOD);

    UA_PublishedVariableDataType variable = {0};
    UA_NodeId id = addTemplate(&variable);
    UA_PublishedDataSetConfig config;
    ck_assert_uint_eq(UA_Server_getPublishedDataSetConfig(server, id, &config),
                      UA_STATUSCODE_GOOD);
    UA_PublishedDataItemsTemplateConfig *t = &config.config.itemsTemplate;
    t->variablesToAdd[0].publishedVariable = source;
    UA_FieldMetaData *field = t->metaData.fields;
    if(_i != 3)
        field->valueRank = UA_VALUERANK_ONE_DIMENSION;
    /* Without ArrayDimensions in the schema only the rank is checked */
    if(_i < 3) {
        field->arrayDimensions = UA_UInt32_new();
        ck_assert_ptr_nonnull(field->arrayDimensions);
        field->arrayDimensionsSize = 1;
        field->arrayDimensions[0] = (_i == 2) ? 3 : 2;
    }
    UA_StatusCode expected = (_i < 2 || _i == 4) ? UA_STATUSCODE_GOOD : UA_STATUSCODE_BADTYPEMISMATCH;
    ck_assert_uint_eq(UA_Server_updatePublishedDataSetConfig(server, id, &config), expected);
    UA_DataSetMetaDataType actual;
    ck_assert_uint_eq(UA_Server_getPublishedDataSetMetaData(server, id, &actual),
                      UA_STATUSCODE_GOOD);
    if(expected == UA_STATUSCODE_GOOD) {
        ck_assert_uint_gt(actual.configurationVersion.majorVersion, 0);
        ck_assert_uint_eq(actual.configurationVersion.minorVersion,
                          actual.configurationVersion.majorVersion);
        t->metaData.configurationVersion = actual.configurationVersion;
        ck_assert(UA_DataSetMetaDataType_equal(&actual, &t->metaData));
    } else
        ck_assert_int_eq(actual.fields[0].valueRank, UA_VALUERANK_SCALAR);
    UA_DataSetMetaDataType_clear(&actual);
    UA_PublishedDataSetConfig_clear(&config);
} END_TEST

static UA_Byte
denySourceRead(UA_Server *s, UA_AccessControl *ac, const UA_NodeId *sessionId,
               void *context, const UA_NodeId *nodeId, void *nodeContext) {
    return 0;
}

START_TEST(TemplateSettingsPreserveHandles) {
    UA_PublishedVariableDataType variable = {0};
    UA_NodeId id = addTemplate(&variable);
    UA_DataSetFieldConfig field;
    memset(&field, 0, sizeof(field));
    field.field.variable.publishParameters = variable;
    field.field.variable.fieldNameAlias = UA_STRING("Extra");
    UA_NodeId handle;
    ck_assert_uint_eq(UA_Server_addDataSetField(server, id, &field, &handle).result,
                      UA_STATUSCODE_GOOD);

    UA_PublishedDataSetConfig config;
    ck_assert_uint_eq(UA_Server_getPublishedDataSetConfig(server, id, &config),
                      UA_STATUSCODE_GOOD);
    UA_NodeId_clear(&config.sessionId);
    UA_NodeId session;
    ck_assert_uint_eq(UA_Server_createSession(server, NULL, NULL, &session), UA_STATUSCODE_GOOD);
    config.sessionId = session;
    config.context = &field;
    UA_Server_getConfig(server)->accessControl.getUserAccessLevel = denySourceRead;
    ck_assert_uint_eq(UA_Server_pushSession(server, &session), UA_STATUSCODE_GOOD);
    UA_StatusCode denied = UA_Server_updatePublishedDataSetConfig(server, id, &config);
    ck_assert_uint_eq(UA_Server_popSession(server), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(denied, UA_STATUSCODE_BADUSERACCESSDENIED);
    UA_PublishedDataSet *pds = UA_PublishedDataSet_find(getPSM(server), id);
    ck_assert_ptr_eq(pds->config.context, &variable);
    ck_assert_uint_eq(UA_Server_updatePublishedDataSetConfig(server, id, &config),
                      UA_STATUSCODE_GOOD);
    UA_ConfigurationVersionDataType version = config.config.itemsTemplate.metaData.configurationVersion;
    ck_assert(UA_ConfigurationVersionDataType_equal(&pds->dataSetMetaData.configurationVersion,
                                                   &version));
    ck_assert_ptr_eq(pds->config.context, &field);
    ck_assert(UA_NodeId_equal(&pds->config.sessionId, &session));
    UA_DataSetFieldConfig restored;
    ck_assert_uint_eq(UA_Server_getDataSetFieldConfig(server, handle, &restored),
                      UA_STATUSCODE_GOOD);
    UA_DataSetFieldConfig_clear(&restored);

    /* A source change with identical metadata is still a replacement. */
    config.config.itemsTemplate.variablesToAdd[1].samplingIntervalHint = 42;
    ck_assert_uint_eq(UA_Server_updatePublishedDataSetConfig(server, id, &config),
                      UA_STATUSCODE_GOOD);
    ck_assert_uint_gt(pds->dataSetMetaData.configurationVersion.majorVersion,
                      version.minorVersion);
    ck_assert_uint_eq(UA_Server_getDataSetFieldConfig(server, handle, &restored),
                      UA_STATUSCODE_BADNOTFOUND);
    UA_PublishedDataSetConfig_clear(&config);
    ck_assert_uint_eq(UA_Server_closeSession(server, &session), UA_STATUSCODE_GOOD);
} END_TEST

static UA_DateTime
versionTestNow(UA_EventLoop *el) {
    /* 2000-01-01 00:00:01.999 UTC */
    return UA_DateTime_fromUnixTime(946684801) + 999 * UA_DATETIME_MSEC;
}

START_TEST(ConfigurationVersionInSeconds) {
    UA_EventLoop *el = UA_Server_getConfig(server)->eventLoop;
    UA_DateTime (*saved)(UA_EventLoop*) = el->dateTime_now;
    el->dateTime_now = versionTestNow;
    UA_PublishedDataSetConfig config = {0};
    config.name = UA_STRING("Epoch");
    UA_AddPublishedDataSetResult r = UA_Server_addPublishedDataSet(server, &config, NULL);
    el->dateTime_now = saved;
    ck_assert_uint_eq(r.addResult, UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(r.configurationVersion.majorVersion, 1);
    ck_assert_uint_eq(r.configurationVersion.minorVersion, 1);
} END_TEST

/* Templates without a version start with the current time. An unchanged layout
 * accepts a newer version only if it is consistent. */
START_TEST(TemplateConfigurationVersion) {
    static const UA_UInt32 supplied[4][2] = {{0, 1}, {1, 0}, {1, 1}, {1, 2}};
    UA_PublishedVariableDataType variable = {0};
    UA_NodeId id = addTemplate(&variable);
    UA_PublishedDataSetConfig config;
    ck_assert_uint_eq(UA_Server_getPublishedDataSetConfig(server, id, &config),
                      UA_STATUSCODE_GOOD);
    UA_ConfigurationVersionDataType *v =
        &config.config.itemsTemplate.metaData.configurationVersion;
    UA_ConfigurationVersionDataType expected = *v;
    ck_assert_uint_gt(v->majorVersion, 0);
    ck_assert_uint_eq(v->minorVersion, v->majorVersion);

    v->majorVersion += supplied[_i][0];
    v->minorVersion += supplied[_i][1];
    if(_i != 1)
        expected = *v;
    ck_assert_uint_eq(UA_Server_updatePublishedDataSetConfig(server, id, &config),
                      UA_STATUSCODE_GOOD);
    UA_PublishedDataSetConfig_clear(&config);
    UA_DataSetMetaDataType md;
    ck_assert_uint_eq(UA_Server_getPublishedDataSetMetaData(server, id, &md), UA_STATUSCODE_GOOD);
    ck_assert(UA_ConfigurationVersionDataType_equal(&md.configurationVersion, &expected));
    UA_DataSetMetaDataType_clear(&md);
} END_TEST

START_TEST(ImportedConfigurationVersion) {
    UA_PublishedVariableDataType variable = {0};
    UA_NodeId id = addTemplate(&variable);
    UA_PublishedDataSetConfig config;
    ck_assert_uint_eq(UA_Server_getPublishedDataSetConfig(server, id, &config),
                      UA_STATUSCODE_GOOD);
    UA_ConfigurationVersionDataType *v =
        &config.config.itemsTemplate.metaData.configurationVersion;
    v->majorVersion = 100;
    v->minorVersion = UA_UINT32_MAX - 1;
    ck_assert_uint_eq(UA_Server_updatePublishedDataSetConfig(server, id, &config),
                      UA_STATUSCODE_GOOD);
    UA_PublishedDataSetConfig_clear(&config);

    UA_DataSetFieldConfig field;
    memset(&field, 0, sizeof(field));
    field.field.variable.publishParameters = variable;
    UA_NodeId handle;
    UA_DataSetFieldResult r = UA_Server_addDataSetField(server, id, &field, &handle);
    ck_assert_uint_eq(r.result, UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(r.configurationVersion.majorVersion, 100);
    ck_assert_uint_eq(r.configurationVersion.minorVersion, UA_UINT32_MAX);

    /* No newer VersionTime is representable. Neither edit may wrap to zero. */
    ck_assert_uint_eq(UA_Server_removeDataSetField(server, handle).result,
                      UA_STATUSCODE_BADOUTOFRANGE);
    ck_assert_uint_eq(UA_Server_addDataSetField(server, id, &field, NULL).result,
                      UA_STATUSCODE_BADOUTOFRANGE);
    /* Replacing a live layout also needs a representable newer version. */
    UA_PublishedDataSetConfig plain = {0};
    plain.name = UA_STRING("Template");
    ck_assert_uint_eq(UA_Server_updatePublishedDataSetConfig(server, id, &plain),
                      UA_STATUSCODE_BADOUTOFRANGE);
    UA_DataSetMetaDataType md;
    ck_assert_uint_eq(UA_Server_getPublishedDataSetMetaData(server, id, &md), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(md.fieldsSize, 2);
    ck_assert(UA_ConfigurationVersionDataType_equal(&md.configurationVersion,
                                                   &r.configurationVersion));
    UA_DataSetMetaDataType_clear(&md);
} END_TEST

START_TEST(FieldEditsWithinOneClockTick) {
    UA_PublishedDataSetConfig config = {0};
    config.name = UA_STRING("Version");
    UA_NodeId id;
    UA_AddPublishedDataSetResult created = UA_Server_addPublishedDataSet(server, &config, &id);
    ck_assert_uint_eq(created.addResult, UA_STATUSCODE_GOOD);
    UA_DataSetFieldConfig field;
    memset(&field, 0, sizeof(field));
    field.field.variable.publishParameters.publishedVariable =
        UA_NODEID_NUMERIC(0, UA_NS0ID_SERVER_SERVERSTATUS_SECONDSTILLSHUTDOWN);
    field.field.variable.publishParameters.attributeId = UA_ATTRIBUTEID_VALUE;
    UA_NodeId handle;
    UA_DataSetFieldResult added = UA_Server_addDataSetField(server, id, &field, &handle);
    ck_assert_uint_eq(added.result, UA_STATUSCODE_GOOD);
    UA_DataSetFieldResult removed = UA_Server_removeDataSetField(server, handle);
    ck_assert_uint_eq(removed.result, UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(added.configurationVersion.majorVersion,
                      created.configurationVersion.majorVersion);
    ck_assert_uint_gt(added.configurationVersion.minorVersion,
                      created.configurationVersion.minorVersion);
    ck_assert_uint_gt(removed.configurationVersion.majorVersion,
                      added.configurationVersion.minorVersion);
    ck_assert_uint_eq(removed.configurationVersion.minorVersion,
                      removed.configurationVersion.majorVersion);
    UA_DataSetMetaDataType metadata;
    ck_assert_uint_eq(UA_Server_getPublishedDataSetMetaData(server, id, &metadata),
                      UA_STATUSCODE_GOOD);
    ck_assert(UA_ConfigurationVersionDataType_equal(&metadata.configurationVersion,
                                                   &removed.configurationVersion));
    UA_DataSetMetaDataType_clear(&metadata);
} END_TEST

START_TEST(TemplateToPlainPreservesIdentity) {
    UA_PublishedVariableDataType variable = {0};
    UA_NodeId id = addTemplate(&variable);
    UA_PubSubManager *psm = getPSM(server);
    UA_PublishedDataSet *pds = UA_PublishedDataSet_find(psm, id);
    UA_NodeId old = TAILQ_FIRST(&pds->fields)->identifier;
    UA_PublishedDataSetConfig plain = {0};
    plain.name = UA_STRING("Template");
    plain.publishedDataSetType = UA_PUBSUB_DATASET_PUBLISHEDITEMS;
    ck_assert_uint_eq(UA_Server_updatePublishedDataSetConfig(server, id, &plain),
                      UA_STATUSCODE_GOOD);
    ck_assert_ptr_eq(UA_PublishedDataSet_find(psm, id), pds);
    ck_assert_uint_eq(psm->publishedDataSetsSize, 1);
    ck_assert_ptr_null(UA_DataSetField_find(psm, old));
    UA_DataSetMetaDataType metadata;
    ck_assert_uint_eq(UA_Server_getPublishedDataSetMetaData(server, id, &metadata),
                      UA_STATUSCODE_GOOD);
    ck_assert(UA_String_equal(&metadata.name, &plain.name));
    ck_assert_uint_eq(metadata.fieldsSize, 0);
    UA_DataSetMetaDataType_clear(&metadata);
} END_TEST

START_TEST(PublishedDataSetFieldLimit) {
    UA_PublishedVariableDataType variable = {0};
    UA_NodeId id = addTemplate(&variable);
    UA_PublishedDataSet *pds = UA_PublishedDataSet_find(getPSM(server), id);
    UA_DataSetField *first = TAILQ_FIRST(&pds->fields);

    /* Reject the count before reading or copying any fields. */
    UA_PublishedDataSetConfig oversized = {0};
    oversized.name = UA_STRING("Template");
    oversized.publishedDataSetType = UA_PUBSUB_DATASET_PUBLISHEDITEMS_TEMPLATE;
    UA_PublishedDataItemsTemplateConfig *t = &oversized.config.itemsTemplate;
    t->variablesToAddSize = (size_t)UA_UINT16_MAX + 1;
    t->metaData.fieldsSize = t->variablesToAddSize;
    ck_assert_uint_eq(UA_Server_updatePublishedDataSetConfig(server, id, &oversized),
                      UA_STATUSCODE_BADOUTOFRANGE);
    ck_assert_ptr_eq(TAILQ_FIRST(&pds->fields), first);
    ck_assert_uint_eq(pds->dataSetMetaData.fieldsSize, 1);

    /* Exercise the incremental limit without creating 65535 nodes. */
    UA_PublishedDataSet full;
    memset(&full, 0, sizeof(full));
    full.config.publishedDataSetType = UA_PUBSUB_DATASET_PUBLISHEDITEMS;
    full.dataSetMetaData.fieldsSize = UA_UINT16_MAX;
    lockServer(server);
    UA_DataSetFieldResult result =
        UA_DataSetField_create(getPSM(server), &full, &first->config, NULL);
    unlockServer(server);
    ck_assert_uint_eq(result.result, UA_STATUSCODE_BADOUTOFRANGE);
    ck_assert_uint_eq(full.dataSetMetaData.fieldsSize, UA_UINT16_MAX);
} END_TEST

START_TEST(TemplateCopyOwnsItsMembers) {
    UA_PublishedVariableDataType variable = {0};
    variable.indexRange = UA_STRING("0:1");
    UA_NodeId id = addTemplate(&variable);
    UA_PublishedDataSet *pds = UA_PublishedDataSet_find(getPSM(server), id);
    UA_PublishedDataSetConfig dst;
    ck_assert_uint_eq(UA_Server_getPublishedDataSetConfig(server, id, &dst), UA_STATUSCODE_GOOD);
    ck_assert_ptr_eq(dst.context, &variable);
    ck_assert(UA_NodeId_equal(&dst.sessionId, &pds->config.sessionId));
    ck_assert_ptr_ne(dst.sessionId.identifier.string.data, pds->config.sessionId.identifier.string.data);
    UA_PublishedDataItemsTemplateConfig *copy = &dst.config.itemsTemplate;
    ck_assert_ptr_ne(copy->metaData.name.data, pds->dataSetMetaData.name.data);
    ck_assert_uint_eq(copy->variablesToAddSize, 1);
    ck_assert_ptr_ne(copy->variablesToAdd->indexRange.data,
                     TAILQ_FIRST(&pds->fields)->config.field.variable.publishParameters.indexRange.data);
    ck_assert_uint_eq(UA_Server_removePublishedDataSet(server, id), UA_STATUSCODE_GOOD);
    UA_String schema = UA_STRING("Schema");
    ck_assert(UA_String_equal(&copy->metaData.name, &schema));
    ck_assert(UA_String_equal(&copy->variablesToAdd->indexRange, &variable.indexRange));
    ck_assert_ptr_ne(copy->variablesToAdd->indexRange.data, variable.indexRange.data);
    UA_PublishedDataSetConfig_clear(&dst);
} END_TEST

#ifdef UA_ENABLE_MALLOC_SINGLETON
static void *
failVariableArray(size_t count, size_t size) {
    if(size == sizeof(UA_PublishedVariableDataType))
        return NULL;
    return calloc(count, size);
}

static void *
failMetadataAppend(void *ptr, size_t size) {
    if(size == 2 * sizeof(UA_FieldMetaData))
        return NULL;
    return realloc(ptr, size);
}

START_TEST(TemplateDoesNotAppendMetadata) {
    UA_PublishedVariableDataType variable = {0};
    UA_NodeId id = addTemplate(&variable);
    UA_PublishedDataSet *pds = UA_PublishedDataSet_find(getPSM(server), id);
    UA_DataSetField *first = TAILQ_FIRST(&pds->fields);
    UA_PublishedVariableDataType variables[2] = {variable, variable};
    UA_FieldMetaData fields[2] = {pds->dataSetMetaData.fields[0], pds->dataSetMetaData.fields[0]};
    fields[1].name = UA_STRING("Second");
    fields[1].fieldFlags = UA_DATASETFIELDFLAGS_PROMOTEDFIELD;
    UA_PublishedDataSetConfig config = {0};
    config.name = UA_STRING("Template");
    config.publishedDataSetType = UA_PUBSUB_DATASET_PUBLISHEDITEMS_TEMPLATE;
    UA_PublishedDataItemsTemplateConfig *t = &config.config.itemsTemplate;
    t->variablesToAddSize = 2;
    t->variablesToAdd = variables;
    t->metaData.fieldsSize = 2;
    t->metaData.fields = fields;
    t->metaData.configurationVersion.majorVersion = 31;
    t->metaData.configurationVersion.minorVersion = 45;

    /* A rejected second field must leave the original contract intact. */
    fields[1].builtInType = UA_NS0ID_BOOLEAN;
    ck_assert_uint_eq(UA_Server_updatePublishedDataSetConfig(server, id, &config),
                      UA_STATUSCODE_BADTYPEMISMATCH);
    ck_assert_ptr_eq(TAILQ_FIRST(&pds->fields), first);
    ck_assert_uint_eq(pds->dataSetMetaData.fieldsSize, 1);
    fields[1].builtInType = UA_NS0ID_UINT32;
    void *(*saved)(void*, size_t) = UA_reallocSingleton;
    UA_reallocSingleton = failMetadataAppend;
    UA_StatusCode res = UA_Server_updatePublishedDataSetConfig(server, id, &config);
    UA_reallocSingleton = saved;
    ck_assert_uint_eq(res, UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(pds->dataSetMetaData.fieldsSize, 2);
    ck_assert_uint_eq(pds->promotedFieldsCount, 1);
    ck_assert(UA_ConfigurationVersionDataType_equal(&pds->dataSetMetaData.configurationVersion,
                                                   &t->metaData.configurationVersion));
    UA_String second = UA_STRING("Second");
    ck_assert(UA_String_equal(&pds->dataSetMetaData.fields[1].name, &second));
} END_TEST

START_TEST(MetadataAppendFailurePreservesFields) {
    UA_PublishedVariableDataType variable = {0};
    UA_NodeId id = addTemplate(&variable);
    UA_PublishedDataSet *pds = UA_PublishedDataSet_find(getPSM(server), id);
    UA_DataSetField *first = TAILQ_FIRST(&pds->fields);
    UA_DataSetFieldConfig field = first->config;
    field.field.variable.promotedField = true;
    void *(*saved)(void*, size_t) = UA_reallocSingleton;
    UA_reallocSingleton = failMetadataAppend;
    UA_DataSetFieldResult result = UA_Server_addDataSetField(server, id, &field, NULL);
    UA_reallocSingleton = saved;
    ck_assert_uint_eq(result.result, UA_STATUSCODE_BADOUTOFMEMORY);
    ck_assert_uint_eq(pds->dataSetMetaData.fieldsSize, 1);
    ck_assert_uint_eq(pds->promotedFieldsCount, 0);
    ck_assert_ptr_eq(TAILQ_FIRST(&pds->fields), first);
    ck_assert_ptr_null(TAILQ_NEXT(first, listEntry));
    ck_assert_uint_eq(UA_Server_addDataSetField(server, id, &field, NULL).result,
                      UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(pds->dataSetMetaData.fieldsSize, 2);
    ck_assert_uint_eq(pds->promotedFieldsCount, 1);
} END_TEST

START_TEST(TemplateCopyFailureLeavesSourceIntact) {
    UA_PublishedVariableDataType variable = {0};
    UA_NodeId id = addTemplate(&variable);
    UA_PublishedDataSetConfig dst;
    void *(*saved)(size_t, size_t) = UA_callocSingleton;
    UA_callocSingleton = failVariableArray;
    UA_StatusCode res = UA_Server_getPublishedDataSetConfig(server, id, &dst);
    UA_callocSingleton = saved;
    ck_assert_uint_eq(res, UA_STATUSCODE_BADOUTOFMEMORY);
    UA_PublishedDataSetConfig_clear(&dst);
    ck_assert_uint_eq(UA_Server_getPublishedDataSetConfig(server, id, &dst), UA_STATUSCODE_GOOD);
    UA_PublishedDataSetConfig_clear(&dst);
} END_TEST
#endif

START_TEST(GetPDSConfigurationAndCompareValues){
    UA_PubSubManager *psm = getPSM(server);
    UA_StatusCode retVal = UA_STATUSCODE_GOOD;
    UA_PublishedDataSetConfig pdsConfig;
    memset(&pdsConfig, 0, sizeof(UA_PublishedDataSetConfig));
    pdsConfig.publishedDataSetType = UA_PUBSUB_DATASET_PUBLISHEDITEMS;
    pdsConfig.name = UA_STRING("TEST PDS 1");
    UA_NodeId pdsIdentifier;
    retVal |= UA_Server_addPublishedDataSet(server, &pdsConfig, &pdsIdentifier).addResult;
    ck_assert_uint_eq(psm->publishedDataSetsSize, 1);
    ck_assert_int_eq(retVal, UA_STATUSCODE_GOOD);
    UA_PublishedDataSetConfig pdsConfigCopy;
    memset(&pdsConfigCopy, 0, sizeof(UA_PublishedDataSetConfig));
        UA_Server_getPublishedDataSetConfig(server, pdsIdentifier, &pdsConfigCopy);
    ck_assert_int_eq(UA_String_equal(&pdsConfig.name, &pdsConfigCopy.name), UA_TRUE);
    UA_PublishedDataSetConfig_clear(&pdsConfigCopy);
} END_TEST

/* ---------------------------------------------------------------------------
 * Additional coverage tests:
 * Additional coverage tests (Phase A4):
 *  - findByName / find for unknown ids
 *  - DataSetField add/remove for the VARIABLE type, with slot reuse
 *  - DataSetField rejected for the EVENT type
 *  - removePublishedDataSet on unknown id returns BADNOTFOUND
 *  - getPublishedDataSetConfig invalid-arg paths
 *  - custom dataSetMetaData survives roundtrip
 * ------------------------------------------------------------------------- */

START_TEST(FindPDSByNameAndById_UnknownReturnsNull) {
    UA_PubSubManager *psm = getPSM(server);
    UA_PublishedDataSet *pds =
        UA_PublishedDataSet_findByName(psm, UA_STRING("does-not-exist"));
    ck_assert_ptr_eq(pds, NULL);
    pds = UA_PublishedDataSet_find(psm, UA_NODEID_NUMERIC(0, UA_UINT32_MAX));
    ck_assert_ptr_eq(pds, NULL);
} END_TEST

START_TEST(RemovePublishedDataSetUnknownReturnsBadNotFound) {
    UA_StatusCode retVal =
        UA_Server_removePublishedDataSet(server,
                                         UA_NODEID_NUMERIC(0, UA_UINT32_MAX));
    ck_assert_int_eq(retVal, UA_STATUSCODE_BADNOTFOUND);
} END_TEST

/* The first fallback and a bad RawData sample need the same field shape.
 * The default owns its dimensions independently of the configuration. */
START_TEST(DefaultFieldShape) {
    UA_FieldMetaData field = {0};
    field.dataType = UA_TYPES[UA_TYPES_INT32].typeId;
    UA_Variant value = {0};
    field.valueRank = UA_VALUERANK_SCALAR;
    ck_assert_uint_eq(UA_PubSubField_defaultValue(server, &field, &value), UA_STATUSCODE_GOOD);
    ck_assert(UA_Variant_hasScalarType(&value, &UA_TYPES[UA_TYPES_INT32]));
    ck_assert_int_eq(*(UA_Int32*)value.data, 0);

    UA_UInt32 dims[] = {2, 3};
    field.valueRank = 2;
    field.arrayDimensions = dims;
    field.arrayDimensionsSize = 2;
    ck_assert_uint_eq(UA_PubSubField_defaultValue(server, &field, &value), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(value.arrayLength, 6);
    ck_assert_uint_eq(value.arrayDimensionsSize, 2);
    dims[0] = 0;
    ck_assert_uint_eq(value.arrayDimensions[0], 2);
    ck_assert_uint_eq(value.arrayDimensions[1], 3);
    for(size_t i = 0; i < value.arrayLength; i++)
        ck_assert_int_eq(((UA_Int32*)value.data)[i], 0);
    ck_assert_uint_eq(UA_PubSubField_defaultValue(server, &field, &value), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(value.arrayLength, 0);
    ck_assert_uint_eq(value.arrayDimensions[0], 0);
    UA_Variant_clear(&value);
} END_TEST

/* Only the runtime handle identifies which of these fields to remove.
 * Exercise both a shared explicit FieldId and an omitted template FieldId. */
START_TEST(RemoveFieldWithRepeatedId) {
    UA_PublishedVariableDataType variables[3];
    UA_FieldMetaData fields[3];
    UA_Guid shared = _i ? UA_Guid_random() : UA_GUID_NULL;
    for(size_t i = 0; i < 3; i++) {
        UA_PublishedVariableDataType_init(&variables[i]);
        variables[i].publishedVariable =
            UA_NODEID_NUMERIC(0, UA_NS0ID_SERVER_SERVERSTATUS_SECONDSTILLSHUTDOWN);
        variables[i].attributeId = UA_ATTRIBUTEID_VALUE;
        UA_FieldMetaData_init(&fields[i]);
        fields[i].name = UA_STRING(i == 0 ? "A" : (i == 1 ? "B" : "C"));
        fields[i].dataSetFieldId = shared;
        fields[i].dataType = UA_NODEID_NUMERIC(0, UA_NS0ID_UINT32);
        fields[i].builtInType = UA_NS0ID_UINT32;
        fields[i].valueRank = UA_VALUERANK_SCALAR;
    }
    fields[1].fieldFlags = UA_DATASETFIELDFLAGS_PROMOTEDFIELD;
    UA_PublishedDataSetConfig config = {0};
    config.name = UA_STRING("Repeated");
    config.publishedDataSetType = UA_PUBSUB_DATASET_PUBLISHEDITEMS_TEMPLATE;
    UA_PublishedDataItemsTemplateConfig *t = &config.config.itemsTemplate;
    t->variablesToAddSize = 3;
    t->variablesToAdd = variables;
    t->metaData.fieldsSize = 3;
    t->metaData.fields = fields;
    UA_NodeId id;
    ck_assert_uint_eq(UA_Server_addPublishedDataSet(server, &config, &id).addResult,
                      UA_STATUSCODE_GOOD);
    UA_PublishedDataSet *pds = UA_PublishedDataSet_find(getPSM(server), id);
    if(_i == 2) {
        /* After replacement only the committed fields can be removed. The
         * staged DataSet is gone and the live DataSet retains its address. */
        UA_NodeId old = TAILQ_FIRST(&pds->fields)->identifier;
        fields[0].name = UA_STRING("Replacement");
        ck_assert_uint_eq(UA_Server_updatePublishedDataSetConfig(server, id, &config),
                          UA_STATUSCODE_GOOD);
        ck_assert_ptr_eq(UA_PublishedDataSet_find(getPSM(server), id), pds);
        ck_assert_uint_eq(UA_Server_removeDataSetField(server, old).result,
                          UA_STATUSCODE_BADNOTFOUND);
        UA_DataSetField *field;
        TAILQ_FOREACH(field, &pds->fields, listEntry)
            ck_assert_ptr_eq(field->publishedDataSet, pds);
    }
    UA_DataSetField *first = TAILQ_FIRST(&pds->fields);
    UA_NodeId middle = TAILQ_NEXT(first, listEntry)->identifier;
    ck_assert_uint_eq(UA_Server_removeDataSetField(server, middle).result, UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(pds->promotedFieldsCount, 0);
    UA_DataSetMetaDataType remaining;
    ck_assert_uint_eq(UA_Server_getPublishedDataSetMetaData(server, id, &remaining),
                      UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(remaining.fieldsSize, 2);
    ck_assert(UA_FieldMetaData_equal(&remaining.fields[0], &fields[0]));
    ck_assert(UA_FieldMetaData_equal(&remaining.fields[1], &fields[2]));
    UA_DataSetMetaDataType_clear(&remaining);
} END_TEST

START_TEST(DataSetFieldAddRemoveSlotReuse) {
    UA_PubSubManager *psm = getPSM(server);
    UA_PublishedDataSetConfig pdsConfig;
    memset(&pdsConfig, 0, sizeof(pdsConfig));
    pdsConfig.publishedDataSetType = UA_PUBSUB_DATASET_PUBLISHEDITEMS;
    pdsConfig.name = UA_STRING("PDS-Slots");
    UA_NodeId pdsId;
    UA_StatusCode rv =
        UA_Server_addPublishedDataSet(server, &pdsConfig, &pdsId).addResult;
    ck_assert_int_eq(rv, UA_STATUSCODE_GOOD);
    UA_PublishedDataSet *pds = UA_PublishedDataSet_find(psm, pdsId);
    ck_assert_ptr_ne(pds, NULL);
    ck_assert_uint_eq(pds->dataSetMetaData.fieldsSize, 0);

    UA_DataSetFieldConfig f;
    memset(&f, 0, sizeof(f));
    f.dataSetFieldType = UA_PUBSUB_DATASETFIELD_VARIABLE;
    f.field.variable.publishParameters.publishedVariable =
        UA_NODEID_NUMERIC(0, UA_NS0ID_SERVER_SERVERSTATUS_STATE);
    f.field.variable.publishParameters.attributeId = UA_ATTRIBUTEID_VALUE;

    UA_NodeId f1, f2, f3;
    f.field.variable.fieldNameAlias = UA_STRING("alias1");
    rv = UA_Server_addDataSetField(server, pdsId, &f, &f1).result;
    ck_assert_int_eq(rv, UA_STATUSCODE_GOOD);
    f.field.variable.fieldNameAlias = UA_STRING("alias2");
    rv = UA_Server_addDataSetField(server, pdsId, &f, &f2).result;
    ck_assert_int_eq(rv, UA_STATUSCODE_GOOD);
    f.field.variable.fieldNameAlias = UA_STRING("alias3");
    rv = UA_Server_addDataSetField(server, pdsId, &f, &f3).result;
    ck_assert_int_eq(rv, UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(pds->dataSetMetaData.fieldsSize, 3);

    /* Remove middle field, then re-add → the count round-trips */
    rv = UA_Server_removeDataSetField(server, f2).result;
    ck_assert_int_eq(rv, UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(pds->dataSetMetaData.fieldsSize, 2);
    f.field.variable.fieldNameAlias = UA_STRING("alias2-new");
    rv = UA_Server_addDataSetField(server, pdsId, &f, &f2).result;
    ck_assert_int_eq(rv, UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(pds->dataSetMetaData.fieldsSize, 3);

    /* Remove on an unknown nodeid */
    rv = UA_Server_removeDataSetField(server,
                                      UA_NODEID_NUMERIC(0, UA_UINT32_MAX)).result;
    ck_assert_int_ne(rv, UA_STATUSCODE_GOOD);

    /* Removing the PDS clears all attached fields */
    rv = UA_Server_removePublishedDataSet(server, pdsId);
    ck_assert_int_eq(rv, UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(psm->publishedDataSetsSize, 0);
} END_TEST

START_TEST(AddDataSetFieldEventTypeRejected) {
    UA_PublishedDataSetConfig pdsConfig;
    memset(&pdsConfig, 0, sizeof(pdsConfig));
    pdsConfig.publishedDataSetType = UA_PUBSUB_DATASET_PUBLISHEDITEMS;
    pdsConfig.name = UA_STRING("PDS-NoEvents");
    UA_NodeId pdsId;
    UA_StatusCode rv =
        UA_Server_addPublishedDataSet(server, &pdsConfig, &pdsId).addResult;
    ck_assert_int_eq(rv, UA_STATUSCODE_GOOD);

    UA_DataSetFieldConfig f;
    memset(&f, 0, sizeof(f));
    f.dataSetFieldType = UA_PUBSUB_DATASETFIELD_EVENT;
    rv = UA_Server_addDataSetField(server, pdsId, &f, NULL).result;
    /* Events are not supported on a PUBLISHEDITEMS PDS - must fail */
    ck_assert_int_ne(rv, UA_STATUSCODE_GOOD);

    UA_Server_removePublishedDataSet(server, pdsId);
} END_TEST

START_TEST(AddDataSetFieldNullConfigReturnsBadInvalidArgument) {
    UA_PublishedDataSetConfig pdsConfig;
    memset(&pdsConfig, 0, sizeof(pdsConfig));
    pdsConfig.publishedDataSetType = UA_PUBSUB_DATASET_PUBLISHEDITEMS;
    pdsConfig.name = UA_STRING("PDS-NullFieldCfg");
    UA_NodeId pdsId;
    UA_StatusCode rv =
        UA_Server_addPublishedDataSet(server, &pdsConfig, &pdsId).addResult;
    ck_assert_int_eq(rv, UA_STATUSCODE_GOOD);

    rv = UA_Server_addDataSetField(server, pdsId, NULL, NULL).result;
    ck_assert_int_eq(rv, UA_STATUSCODE_BADINVALIDARGUMENT);

    UA_Server_removePublishedDataSet(server, pdsId);
} END_TEST

START_TEST(AddDataSetFieldVariableInvalidSourceNodeReturnsError) {
    UA_PublishedDataSetConfig pdsConfig;
    memset(&pdsConfig, 0, sizeof(pdsConfig));
    pdsConfig.publishedDataSetType = UA_PUBSUB_DATASET_PUBLISHEDITEMS;
    pdsConfig.name = UA_STRING("PDS-BadSourceNode");
    UA_NodeId pdsId;
    UA_StatusCode rv =
        UA_Server_addPublishedDataSet(server, &pdsConfig, &pdsId).addResult;
    ck_assert_int_eq(rv, UA_STATUSCODE_GOOD);

    UA_DataSetFieldConfig f;
    memset(&f, 0, sizeof(f));
    f.dataSetFieldType = UA_PUBSUB_DATASETFIELD_VARIABLE;
    f.field.variable.fieldNameAlias = UA_STRING("bad-source");
    f.field.variable.publishParameters.publishedVariable =
        UA_NODEID_NUMERIC(42, UA_UINT32_MAX);
    f.field.variable.publishParameters.attributeId = UA_ATTRIBUTEID_VALUE;

    rv = UA_Server_addDataSetField(server, pdsId, &f, NULL).result;
    ck_assert_int_ne(rv, UA_STATUSCODE_GOOD);

    UA_Server_removePublishedDataSet(server, pdsId);
} END_TEST

START_TEST(AddDataSetFieldRejectedWhenPDSInUse) {
    UA_PublishedDataSetConfig pdsConfig;
    memset(&pdsConfig, 0, sizeof(pdsConfig));
    pdsConfig.publishedDataSetType = UA_PUBSUB_DATASET_PUBLISHEDITEMS;
    pdsConfig.name = UA_STRING("PDS-InUse");
    UA_NodeId pdsId;
    UA_StatusCode rv =
        UA_Server_addPublishedDataSet(server, &pdsConfig, &pdsId).addResult;
    ck_assert_int_eq(rv, UA_STATUSCODE_GOOD);

    UA_PubSubConnectionConfig cc;
    memset(&cc, 0, sizeof(cc));
    cc.name = UA_STRING("Conn-InUse");
    UA_NetworkAddressUrlDataType networkAddressUrl =
        {UA_STRING_NULL, UA_STRING("opc.udp://224.0.0.22:4840/")};
    UA_Variant_setScalar(&cc.address, &networkAddressUrl,
                         &UA_TYPES[UA_TYPES_NETWORKADDRESSURLDATATYPE]);
    cc.transportProfileUri =
        UA_STRING("http://opcfoundation.org/UA-Profile/Transport/pubsub-udp-uadp");
    UA_NodeId connId;
    rv = UA_Server_addPubSubConnection(server, &cc, &connId);
    ck_assert_int_eq(rv, UA_STATUSCODE_GOOD);

    UA_WriterGroupConfig wgc;
    memset(&wgc, 0, sizeof(wgc));
    wgc.name = UA_STRING("WG-InUse");
    wgc.publishingInterval = 100;
    UA_NodeId wgId;
    rv = UA_Server_addWriterGroup(server, connId, &wgc, &wgId);
    ck_assert_int_eq(rv, UA_STATUSCODE_GOOD);

    UA_DataSetWriterConfig dswc;
    memset(&dswc, 0, sizeof(dswc));
    dswc.name = UA_STRING("DSW-InUse");
    dswc.dataSetWriterId = 1;
    rv = UA_Server_addDataSetWriter(server, wgId, pdsId, &dswc, NULL);
    ck_assert_int_eq(rv, UA_STATUSCODE_GOOD);

    UA_PubSubManager *psm = getPSM(server);
    UA_PublishedDataSet *pds = UA_PublishedDataSet_find(psm, pdsId);
    ck_assert_ptr_ne(pds, NULL);
    pds->configurationFreezeCounter = 1;

    UA_DataSetFieldConfig f;
    memset(&f, 0, sizeof(f));
    f.dataSetFieldType = UA_PUBSUB_DATASETFIELD_VARIABLE;
    f.field.variable.fieldNameAlias = UA_STRING("blocked-by-freeze");
    f.field.variable.publishParameters.publishedVariable =
        UA_NODEID_NUMERIC(0, UA_NS0ID_SERVER_SERVERSTATUS_STATE);
    f.field.variable.publishParameters.attributeId = UA_ATTRIBUTEID_VALUE;

    rv = UA_Server_addDataSetField(server, pdsId, &f, NULL).result;
    ck_assert_int_eq(rv, UA_STATUSCODE_BADCONFIGURATIONERROR);

    pds->configurationFreezeCounter = 0;
    UA_Server_removePublishedDataSet(server, pdsId);
} END_TEST

static UA_NodeId
addTestPds(const char *name) {
    UA_PublishedDataSetConfig pdsConfig;
    memset(&pdsConfig, 0, sizeof(pdsConfig));
    pdsConfig.publishedDataSetType = UA_PUBSUB_DATASET_PUBLISHEDITEMS;
    pdsConfig.name = UA_STRING((char*)(uintptr_t)name);
    UA_NodeId pdsId;
    UA_StatusCode rv =
        UA_Server_addPublishedDataSet(server, &pdsConfig, &pdsId).addResult;
    ck_assert_int_eq(rv, UA_STATUSCODE_GOOD);
    return pdsId;
}

static UA_NodeId
addTestConnection(void) {
    UA_PubSubConnectionConfig cc;
    memset(&cc, 0, sizeof(cc));
    cc.name = UA_STRING("Conn-Remove");
    UA_NetworkAddressUrlDataType networkAddressUrl =
        {UA_STRING_NULL, UA_STRING("opc.udp://224.0.0.22:4840/")};
    UA_Variant_setScalar(&cc.address, &networkAddressUrl,
                         &UA_TYPES[UA_TYPES_NETWORKADDRESSURLDATATYPE]);
    cc.transportProfileUri =
        UA_STRING("http://opcfoundation.org/UA-Profile/Transport/pubsub-udp-uadp");
    UA_NodeId connId;
    UA_StatusCode rv = UA_Server_addPubSubConnection(server, &cc, &connId);
    ck_assert_int_eq(rv, UA_STATUSCODE_GOOD);
    return connId;
}

static UA_NodeId
addTestWriterGroup(UA_NodeId connId, const char *name, UA_UInt16 id) {
    UA_WriterGroupConfig wgc;
    memset(&wgc, 0, sizeof(wgc));
    wgc.name = UA_STRING((char*)(uintptr_t)name);
    wgc.writerGroupId = id;
    wgc.publishingInterval = 100;
    UA_NodeId wgId;
    UA_StatusCode rv = UA_Server_addWriterGroup(server, connId, &wgc, &wgId);
    ck_assert_int_eq(rv, UA_STATUSCODE_GOOD);
    return wgId;
}

static UA_NodeId
addTestWriter(UA_NodeId wgId, UA_NodeId pdsId, const char *name, UA_UInt16 id) {
    UA_DataSetWriterConfig dswc;
    memset(&dswc, 0, sizeof(dswc));
    dswc.name = UA_STRING((char*)(uintptr_t)name);
    dswc.dataSetWriterId = id;
    UA_NodeId dswId;
    UA_StatusCode rv = UA_Server_addDataSetWriter(server, wgId, pdsId, &dswc, &dswId);
    ck_assert_int_eq(rv, UA_STATUSCODE_GOOD);
    return dswId;
}

typedef struct {
    UA_NodeId dataSetId;
    UA_DataSetFieldResult inner;
    UA_NodeId writer;
} NestedFieldEdit;

static void
appendOnRead(UA_Server *s, const UA_NodeId *sessionId, void *sessionContext,
             const UA_NodeId *nodeId, void *nodeContext,
             const UA_NumericRange *range, const UA_DataValue *value) {
    NestedFieldEdit *edit = (NestedFieldEdit*)nodeContext;
    UA_DataSetFieldConfig field;
    memset(&field, 0, sizeof(field));
    field.field.variable.fieldNameAlias = UA_STRING("Inner");
    field.field.variable.publishParameters.publishedVariable =
        UA_NS0ID(SERVER_SERVERSTATUS_SECONDSTILLSHUTDOWN);
    field.field.variable.publishParameters.attributeId = UA_ATTRIBUTEID_VALUE;
    edit->inner = UA_Server_addDataSetField(s, edit->dataSetId, &field, NULL);
    if(!UA_NodeId_isNull(&edit->writer))
        ck_assert_uint_eq(UA_Server_enableDataSetWriter(s, edit->writer), UA_STATUSCODE_GOOD);
}

static UA_NodeId
addReadSource(void *context, UA_ValueSourceNotifications n) {
    UA_VariableAttributes attr = UA_VariableAttributes_default;
    attr.dataType = UA_NS0ID(INT32);
    attr.valueRank = UA_VALUERANK_SCALAR;
    UA_Int32 initial = 10;
    UA_Variant_setScalar(&attr.value, &initial, &UA_TYPES[UA_TYPES_INT32]);
    UA_NodeId source;
    ck_assert_uint_eq(UA_Server_addVariableNode(server, UA_NODEID_NULL,
        UA_NS0ID(OBJECTSFOLDER), UA_NS0ID(ORGANIZES), UA_QUALIFIEDNAME(1, "Source"),
        UA_NS0ID(BASEDATAVARIABLETYPE), attr, context, &source), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(UA_Server_setVariableNode_internalValueSource(server, source, NULL, &n),
                      UA_STATUSCODE_GOOD);
    return source;
}

static void
createDataSetOnRead(UA_Server *s, const UA_NodeId *sessionId, void *sessionContext,
                    const UA_NodeId *nodeId, void *nodeContext,
                    const UA_NumericRange *range, const UA_DataValue *value) {
    UA_PublishedDataSetConfig config = {0};
    config.name = UA_STRING("Nested");
    UA_NodeId *id = (UA_NodeId*)nodeContext;
    ck_assert_uint_eq(UA_Server_addPublishedDataSet(s, &config, id).addResult, UA_STATUSCODE_GOOD);
}

START_TEST(ReentrantTemplateCreation) {
    UA_NodeId nested = UA_NODEID_NULL;
    UA_ValueSourceNotifications n = {createDataSetOnRead, NULL};
    UA_PublishedVariableDataType var = {0};
    var.publishedVariable = addReadSource(&nested, n);
    var.attributeId = UA_ATTRIBUTEID_VALUE;
    UA_FieldMetaData schema = {0};
    schema.dataType = UA_NS0ID(INT32);
    schema.builtInType = UA_NS0ID_INT32;
    schema.valueRank = UA_VALUERANK_SCALAR;
    UA_PublishedDataSetConfig config = {0};
    config.name = UA_STRING("Nested");
    config.publishedDataSetType = UA_PUBSUB_DATASET_PUBLISHEDITEMS_TEMPLATE;
    UA_PublishedDataItemsTemplateConfig *t = &config.config.itemsTemplate;
    t->variablesToAddSize = 1;
    t->variablesToAdd = &var;
    t->metaData.fieldsSize = 1;
    t->metaData.fields = &schema;

    /* The source read registers a DataSet before the template is ready. */
    UA_NodeId session;
    ck_assert_uint_eq(UA_Server_createSession(server, NULL, NULL, &session), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(UA_Server_pushSession(server, &session), UA_STATUSCODE_GOOD);
    UA_AddPublishedDataSetResult r = UA_Server_addPublishedDataSet(server, &config, NULL);
    ck_assert_uint_eq(UA_Server_popSession(server), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(UA_Server_closeSession(server, &session), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(r.addResult, UA_STATUSCODE_BADBROWSENAMEDUPLICATED);
    ck_assert_uint_eq(getPSM(server)->publishedDataSetsSize, 1);
    ck_assert_ptr_nonnull(UA_PublishedDataSet_find(getPSM(server), nested));
} END_TEST

static void
removeDataSetOnRead(UA_Server *s, const UA_NodeId *sessionId, void *sessionContext,
                    const UA_NodeId *nodeId, void *nodeContext,
                    const UA_NumericRange *range, const UA_DataValue *value) {
    ck_assert_uint_eq(UA_Server_removePublishedDataSet(s, *(UA_NodeId*)nodeContext),
                      UA_STATUSCODE_GOOD);
}

/* The source read removes the DataSet that is being edited */
START_TEST(RemoveDataSetDuringFieldAppend) {
    UA_PublishedDataSetConfig config = {0};
    config.name = UA_STRING("Removed");
    UA_NodeId id, out = UA_NODEID_NULL, session;
    ck_assert_uint_eq(UA_Server_addPublishedDataSet(server, &config, &id).addResult,
                      UA_STATUSCODE_GOOD);
    UA_ValueSourceNotifications n = {removeDataSetOnRead, NULL};
    UA_DataSetFieldConfig field;
    memset(&field, 0, sizeof(field));
    field.field.variable.fieldNameAlias = UA_STRING("Outer");
    field.field.variable.publishParameters.publishedVariable = addReadSource(&id, n);
    field.field.variable.publishParameters.attributeId = UA_ATTRIBUTEID_VALUE;
    ck_assert_uint_eq(UA_Server_createSession(server, NULL, NULL, &session), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(UA_Server_pushSession(server, &session), UA_STATUSCODE_GOOD);
    UA_StatusCode res;
    if(_i == 0) {
        res = UA_Server_addDataSetField(server, id, &field, &out).result;
    } else {
        UA_FieldMetaData schema = {0};
        schema.dataType = UA_NS0ID(INT32);
        schema.builtInType = UA_NS0ID_INT32;
        schema.valueRank = UA_VALUERANK_SCALAR;
        config.publishedDataSetType = UA_PUBSUB_DATASET_PUBLISHEDITEMS_TEMPLATE;
        UA_PublishedDataItemsTemplateConfig *t = &config.config.itemsTemplate;
        t->variablesToAddSize = 1;
        t->variablesToAdd = &field.field.variable.publishParameters;
        t->metaData.fieldsSize = 1;
        t->metaData.fields = &schema;
        res = UA_Server_updatePublishedDataSetConfig(server, id, &config);
    }
    ck_assert_uint_eq(UA_Server_popSession(server), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(UA_Server_closeSession(server, &session), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(res, _i ? UA_STATUSCODE_BADINVALIDSTATE : UA_STATUSCODE_BADNOTFOUND);
    ck_assert(UA_NodeId_isNull(&out));
    ck_assert_ptr_null(UA_PublishedDataSet_find(getPSM(server), id));
} END_TEST

START_TEST(ReentrantFieldAppend) {
    NestedFieldEdit edit = {0};
    UA_PublishedDataSetConfig config = {0};
    config.name = UA_STRING("Nested");
    UA_AddPublishedDataSetResult r = UA_Server_addPublishedDataSet(server, &config, &edit.dataSetId);
    ck_assert_uint_eq(r.addResult, UA_STATUSCODE_GOOD);
    UA_PublishedDataSet *pds = UA_PublishedDataSet_find(getPSM(server), edit.dataSetId);
    if(_i == 1)
        pds->dataSetMetaData.configurationVersion.minorVersion = UA_UINT32_MAX - 1;

    if(_i == 2) {
        UA_NodeId group = addTestWriterGroup(addTestConnection(), "Nested WG", 1);
        edit.writer = addTestWriter(group, edit.dataSetId, "Nested writer", 1);
    }

    UA_ValueSourceNotifications n = {appendOnRead, NULL};
    UA_NodeId source = addReadSource(&edit, n);

    /* A non-admin source check calls onRead before the outer field is installed. */
    UA_NodeId session;
    ck_assert_uint_eq(UA_Server_createSession(server, NULL, NULL, &session), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(UA_Server_pushSession(server, &session), UA_STATUSCODE_GOOD);
    UA_DataSetFieldConfig field;
    memset(&field, 0, sizeof(field));
    field.field.variable.fieldNameAlias = UA_STRING("Outer");
    field.field.variable.publishParameters.publishedVariable = source;
    field.field.variable.publishParameters.attributeId = UA_ATTRIBUTEID_VALUE;
    UA_DataSetFieldResult outer = {0};
    if(_i == 3) {
        /* A staged replacement cannot discard a nested field addition. */
        UA_FieldMetaData schema = {0};
        schema.dataType = UA_NS0ID(INT32);
        schema.builtInType = UA_NS0ID_INT32;
        schema.valueRank = UA_VALUERANK_SCALAR;
        config.publishedDataSetType = UA_PUBSUB_DATASET_PUBLISHEDITEMS_TEMPLATE;
        UA_PublishedDataItemsTemplateConfig *t = &config.config.itemsTemplate;
        t->variablesToAddSize = 1;
        t->variablesToAdd = &field.field.variable.publishParameters;
        t->metaData.fieldsSize = 1;
        t->metaData.fields = &schema;
        outer.result = UA_Server_updatePublishedDataSetConfig(server, edit.dataSetId, &config);
    } else {
        outer = UA_Server_addDataSetField(server, edit.dataSetId, &field, NULL);
    }
    ck_assert_uint_eq(UA_Server_popSession(server), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(UA_Server_closeSession(server, &session), UA_STATUSCODE_GOOD);

    ck_assert_uint_eq(edit.inner.result, UA_STATUSCODE_GOOD);
    UA_DataSetMetaDataType *md = &pds->dataSetMetaData;
    UA_String inner = UA_STRING("Inner");
    ck_assert_uint_eq(md->fieldsSize, _i ? 1 : 2);
    ck_assert(UA_String_equal(&md->fields[0].name, &inner));
    if(_i) {
        UA_StatusCode expected = (_i == 1) ? UA_STATUSCODE_BADOUTOFRANGE :
            (_i == 2) ? UA_STATUSCODE_BADCONFIGURATIONERROR : UA_STATUSCODE_BADINVALIDSTATE;
        ck_assert_uint_eq(outer.result, expected);
        ck_assert(UA_ConfigurationVersionDataType_equal(&md->configurationVersion,
                                                       &edit.inner.configurationVersion));
        if(_i == 1)
            ck_assert_uint_eq(md->configurationVersion.minorVersion, UA_UINT32_MAX);
        ck_assert_ptr_null(TAILQ_NEXT(TAILQ_FIRST(&pds->fields), listEntry));
    } else {
        ck_assert_uint_eq(outer.result, UA_STATUSCODE_GOOD);
        ck_assert_uint_gt(outer.configurationVersion.minorVersion,
                          edit.inner.configurationVersion.minorVersion);
        ck_assert_uint_eq(outer.configurationVersion.majorVersion, r.configurationVersion.majorVersion);
        ck_assert(UA_ConfigurationVersionDataType_equal(&md->configurationVersion,
                                                       &outer.configurationVersion));
        ck_assert(UA_String_equal(&md->fields[1].name, &field.field.variable.fieldNameAlias));
    }
} END_TEST

/* A disabled writer in an enabled WriterGroup does not freeze the PDS, but it
 * cannot be removed. The PDS must then stay, the writer keeps pointing to it. */
START_TEST(RemovePdsWithWriterInEnabledGroupFails) {
    UA_PubSubManager *psm = getPSM(server);
    UA_NodeId pdsId = addTestPds("PDS-Remove");
    UA_NodeId connId = addTestConnection();
    UA_NodeId wgId = addTestWriterGroup(connId, "WG-Remove", 1);
    UA_NodeId dswId = addTestWriter(wgId, pdsId, "DSW-Remove", 1);

    UA_StatusCode rv = UA_Server_enableWriterGroup(server, wgId);
    ck_assert_int_eq(rv, UA_STATUSCODE_GOOD);
    UA_PublishedDataSet *pds = UA_PublishedDataSet_find(psm, pdsId);
    ck_assert_ptr_nonnull(pds);
    ck_assert_uint_eq(pds->configurationFreezeCounter, 0);

    rv = UA_Server_removePublishedDataSet(server, pdsId);
    ck_assert_int_eq(rv, UA_STATUSCODE_BADINVALIDSTATE);
    ck_assert_uint_eq(psm->publishedDataSetsSize, 1);
    UA_DataSetWriter *dsw = UA_DataSetWriter_find(psm, dswId);
    ck_assert_ptr_nonnull(dsw);
    ck_assert_ptr_eq(dsw->connectedDataSet, pds);

    /* Enabling the writer freezes the (still valid) PDS */
    rv = UA_Server_enableDataSetWriter(server, dswId);
    ck_assert_int_eq(rv, UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(pds->configurationFreezeCounter, 1);

    /* With the writer and the group disabled the removal succeeds */
    UA_Server_disableDataSetWriter(server, dswId);
    UA_Server_disableWriterGroup(server, wgId);
    rv = UA_Server_removePublishedDataSet(server, pdsId);
    ck_assert_int_eq(rv, UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(psm->publishedDataSetsSize, 0);
    ck_assert_ptr_null(UA_DataSetWriter_find(psm, dswId));
    UA_WriterGroup *wg = UA_WriterGroup_find(psm, wgId);
    ck_assert_ptr_nonnull(wg);
    ck_assert_uint_eq(wg->writersCount, 0);
} END_TEST

static UA_StatusCode
vetoWriterRemoval(UA_Server *s, const UA_NodeId id,
                  const UA_PubSubComponentType componentType,
                  UA_Boolean remove) {
    if(remove && componentType == UA_PUBSUBCOMPONENT_DATASETWRITER)
        return UA_STATUSCODE_BADUSERACCESSDENIED;
    return UA_STATUSCODE_GOOD;
}

/* A vetoed writer removal stops the PDS removal. The PDS is not freed. */
START_TEST(RemovePdsStopsOnVetoedWriterRemoval) {
    UA_PubSubManager *psm = getPSM(server);
    UA_NodeId pdsId = addTestPds("PDS-Veto");
    UA_NodeId connId = addTestConnection();
    UA_NodeId wgId = addTestWriterGroup(connId, "WG-Veto", 1);
    UA_NodeId dswId = addTestWriter(wgId, pdsId, "DSW-Veto", 1);

    UA_ServerConfig *sc = UA_Server_getConfig(server);
    sc->pubSubConfig.componentLifecycleCallback = vetoWriterRemoval;
    UA_StatusCode rv = UA_Server_removePublishedDataSet(server, pdsId);
    sc->pubSubConfig.componentLifecycleCallback = NULL;

    ck_assert_int_eq(rv, UA_STATUSCODE_BADUSERACCESSDENIED);
    UA_PublishedDataSet *pds = UA_PublishedDataSet_find(psm, pdsId);
    ck_assert_ptr_nonnull(pds);
    UA_DataSetWriter *dsw = UA_DataSetWriter_find(psm, dswId);
    ck_assert_ptr_nonnull(dsw);
    ck_assert_ptr_eq(dsw->connectedDataSet, pds);
} END_TEST

static unsigned writerApprovals;
static UA_StatusCode
rejectSecondWriter(UA_Server *s, UA_NodeId id, UA_PubSubComponentType type,
                   UA_Boolean removing) {
    if(removing && type == UA_PUBSUBCOMPONENT_DATASETWRITER && ++writerApprovals == 2)
        return UA_STATUSCODE_BADUSERACCESSDENIED;
    return UA_STATUSCODE_GOOD;
}

START_TEST(RemovePdsChecksAllWritersBeforeDetach) {
    UA_PubSubManager *psm = getPSM(server);
    UA_NodeId pds = addTestPds("shared");
    UA_NodeId c = addTestConnection();
    UA_NodeId first = addTestWriter(addTestWriterGroup(c, "A", 1), pds, "one", 1);
    UA_NodeId second = addTestWriter(addTestWriterGroup(c, "B", 2), pds, "two", 2);
    writerApprovals = 0;
    UA_Server_getConfig(server)->pubSubConfig.componentLifecycleCallback = rejectSecondWriter;
    ck_assert_uint_eq(UA_Server_removePublishedDataSet(server, pds),
                      UA_STATUSCODE_BADUSERACCESSDENIED);
    ck_assert_uint_eq(writerApprovals, 2);
    ck_assert_ptr_nonnull(UA_DataSetWriter_find(psm, first));
    ck_assert_ptr_nonnull(UA_DataSetWriter_find(psm, second));
    ck_assert_uint_eq(UA_Server_removePublishedDataSet(server, pds), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(writerApprovals, 4);
    ck_assert_ptr_null(UA_DataSetWriter_find(psm, first));
    ck_assert_ptr_null(UA_DataSetWriter_find(psm, second));
    UA_Server_getConfig(server)->pubSubConfig.componentLifecycleCallback = NULL;
} END_TEST

/* The removal takes all connected writers along, over several groups, and
 * leaves the writers of other PDS in place */
START_TEST(RemovePdsRemovesWritersInDisabledGroups) {
    UA_PubSubManager *psm = getPSM(server);
    UA_NodeId pdsA = addTestPds("PDS-A");
    UA_NodeId pdsB = addTestPds("PDS-B");
    UA_NodeId connId = addTestConnection();
    UA_NodeId wg1 = addTestWriterGroup(connId, "WG-1", 1);
    UA_NodeId wg2 = addTestWriterGroup(connId, "WG-2", 2);
    UA_NodeId dswA1 = addTestWriter(wg1, pdsA, "DSW-A1", 1);
    UA_NodeId dswA2 = addTestWriter(wg2, pdsA, "DSW-A2", 1);
    UA_NodeId dswB = addTestWriter(wg2, pdsB, "DSW-B", 2);

    UA_StatusCode rv = UA_Server_removePublishedDataSet(server, pdsA);
    ck_assert_int_eq(rv, UA_STATUSCODE_GOOD);
    ck_assert_ptr_null(UA_PublishedDataSet_find(psm, pdsA));
    ck_assert_ptr_null(UA_DataSetWriter_find(psm, dswA1));
    ck_assert_ptr_null(UA_DataSetWriter_find(psm, dswA2));
    UA_DataSetWriter *writerB = UA_DataSetWriter_find(psm, dswB);
    ck_assert_ptr_nonnull(writerB);
    ck_assert_ptr_eq(writerB->connectedDataSet,
                     UA_PublishedDataSet_find(psm, pdsB));
} END_TEST

static UA_StatusCode
addUnicastWriterGroup(UA_NodeId connId, UA_NodeId *out) {
    UA_WriterGroupConfig wgc;
    memset(&wgc, 0, sizeof(wgc));
    wgc.name = UA_STRING("WG-Unicast-Remove");
    wgc.writerGroupId = 1;
    wgc.publishingInterval = 100;
    wgc.encodingMimeType = UA_PUBSUB_ENCODING_UADP;
    UA_DatagramWriterGroupTransport2DataType transport;
    memset(&transport, 0, sizeof(transport));
    UA_NetworkAddressUrlDataType address =
        {UA_STRING_NULL, UA_STRING("opc.udp://127.0.0.1:4841/")};
    UA_ExtensionObject_setValue(&transport.address, &address,
                               &UA_TYPES[UA_TYPES_NETWORKADDRESSURLDATATYPE]);
    UA_ExtensionObject_setValue(&wgc.transportSettings, &transport,
                               &UA_TYPES[UA_TYPES_DATAGRAMWRITERGROUPTRANSPORT2DATATYPE]);
    return UA_Server_addWriterGroup(server, connId, &wgc, out);
}

static UA_NodeId
addTestUnicastWriterGroup(UA_NodeId connId) {
    UA_NodeId wgId;
    ck_assert_uint_eq(addUnicastWriterGroup(connId, &wgId), UA_STATUSCODE_GOOD);
    return wgId;
}

static void
iteratePubSub(void) {
    for(size_t i = 0; i < 10; i++) {
        UA_fakeSleep(10);
        UA_Server_run_iterate(server, false);
    }
}

static UA_NodeId rejectedGroup;
static size_t rollbackTransitions;

static void
countRollbackTransitions(UA_Server *s, UA_NodeId id, UA_PubSubState *target) {
    rollbackTransitions++;
}

static UA_StatusCode
rejectPendingGroup(UA_Server *s, UA_NodeId id, UA_PubSubComponentType type,
                UA_Boolean removing) {
    ck_assert(!removing);
    ck_assert_uint_eq(type, UA_PUBSUBCOMPONENT_WRITERGROUP);
    rejectedGroup = id;
    ck_assert_uint_eq(UA_Server_enableAllPubSubComponents(s), UA_STATUSCODE_BADINVALIDSTATE);
    UA_WriterGroup *wg = UA_WriterGroup_find(getPSM(s), id);
    ck_assert_uint_eq(wg->head.state, UA_PUBSUBSTATE_DISABLED);
    ck_assert_uint_eq(wg->sendChannel, 0);
    s->config.pubSubConfig.beforeStateChangeCallback = countRollbackTransitions;
    return UA_STATUSCODE_BADINVALIDSTATE;
}

/* Even bulk enable during registration cannot open a dedicated channel.
 * A veto has no asynchronous cleanup and never refreshes the parent. */
START_TEST(VetoPreventsWriterGroupActivation) {
    UA_NodeId connId = addTestConnection();
    UA_PubSubManager *psm = getPSM(server);
    rollbackTransitions = 0;
    server->config.pubSubConfig.componentLifecycleCallback = rejectPendingGroup;
    UA_StatusCode res = addUnicastWriterGroup(connId, NULL);
    server->config.pubSubConfig.componentLifecycleCallback = NULL;
    ck_assert_uint_eq(res, UA_STATUSCODE_BADINVALIDSTATE);
    ck_assert_ptr_null(UA_WriterGroup_find(psm, rejectedGroup));
    iteratePubSub();
    ck_assert_ptr_null(psm->deleteList);
    server->config.pubSubConfig.beforeStateChangeCallback = NULL;
    ck_assert_ptr_null(UA_WriterGroup_find(psm, rejectedGroup));
    ck_assert_uint_eq(rollbackTransitions, 0);
    ck_assert_uint_eq(UA_Server_removePubSubConnection(server, connId), UA_STATUSCODE_GOOD);
} END_TEST

static size_t writerRemovalVetoes;
static size_t writerRemovalNotifications;
static size_t groupRemovalNotifications;

static UA_StatusCode
countAndVetoWriterRemoval(UA_Server *s, const UA_NodeId id,
                         const UA_PubSubComponentType componentType,
                         UA_Boolean remove) {
    if(!remove)
        return UA_STATUSCODE_GOOD;
    if(componentType == UA_PUBSUBCOMPONENT_WRITERGROUP)
        groupRemovalNotifications++;
    if(componentType == UA_PUBSUBCOMPONENT_DATASETWRITER) {
        writerRemovalNotifications++;
        if(writerRemovalVetoes > 0) {
            writerRemovalVetoes--;
            return UA_STATUSCODE_BADUSERACCESSDENIED;
        }
    }
    return UA_STATUSCODE_GOOD;
}

static void
setWriterRemovalVetoes(size_t count) {
    writerRemovalVetoes = count;
    writerRemovalNotifications = 0;
    groupRemovalNotifications = 0;
    UA_Server_getConfig(server)->pubSubConfig.componentLifecycleCallback =
        countAndVetoWriterRemoval;
}

#ifdef UA_ENABLE_PUBSUB_INFORMATIONMODEL
static UA_Boolean
denyNodeDeletion(UA_Server *s, UA_AccessControl *ac, const UA_NodeId *sessionId,
                  void *context, const UA_DeleteNodesItem *item) {
    return context && !UA_NodeId_equal((const UA_NodeId*)context, &item->nodeId);
}

/* A caller may create or replace a DataSet without permission to delete
 * existing nodes. Neither a failed template nor a staging node may remain. */
START_TEST(TemplateCleanupWithoutDeleteRights) {
    UA_NodeId session;
    ck_assert_uint_eq(UA_Server_createSession(server, NULL, NULL, &session), UA_STATUSCODE_GOOD);
    UA_Server_getConfig(server)->accessControl.allowDeleteNode = denyNodeDeletion;
    ck_assert_uint_eq(UA_Server_pushSession(server, &session), UA_STATUSCODE_GOOD);

    UA_PublishedVariableDataType variable = {0};
    variable.publishedVariable = UA_NODEID_NUMERIC(0, UA_NS0ID_SERVER_SERVERSTATUS_SECONDSTILLSHUTDOWN);
    variable.attributeId = UA_ATTRIBUTEID_VALUE;
    UA_FieldMetaData field = {0};
    field.name = UA_STRING("Countdown");
    field.dataType = UA_NODEID_NUMERIC(0, UA_NS0ID_UINT32);
    field.valueRank = UA_VALUERANK_SCALAR;
    field.builtInType = UA_NS0ID_DOUBLE; /* Deliberate mismatch */
    UA_PublishedDataSetConfig config = {0};
    config.name = UA_STRING("Template");
    config.publishedDataSetType = UA_PUBSUB_DATASET_PUBLISHEDITEMS_TEMPLATE;
    UA_PublishedDataItemsTemplateConfig *t = &config.config.itemsTemplate;
    t->variablesToAddSize = 1;
    t->variablesToAdd = &variable;
    t->metaData.fieldsSize = 1;
    t->metaData.fields = &field;
    UA_PubSubManager *psm = getPSM(server);
    ck_assert_uint_eq(UA_Server_addPublishedDataSet(server, &config, NULL).addResult,
                      UA_STATUSCODE_BADTYPEMISMATCH);
    ck_assert_uint_eq(psm->publishedDataSetsSize, 0);

    UA_NodeId id = addTestPds("Template");
    field.builtInType = UA_NS0ID_UINT32;
    ck_assert_uint_eq(UA_Server_updatePublishedDataSetConfig(server, id, &config),
                      UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(psm->publishedDataSetsSize, 1);
    field.builtInType = UA_NS0ID_DOUBLE;
    ck_assert_uint_eq(UA_Server_updatePublishedDataSetConfig(server, id, &config),
                      UA_STATUSCODE_BADTYPEMISMATCH);
    ck_assert_uint_eq(psm->publishedDataSetsSize, 1);
    ck_assert_uint_eq(UA_PublishedDataSet_find(psm, id)->dataSetMetaData.fields[0].builtInType,
                      UA_NS0ID_UINT32);
    ck_assert_uint_eq(UA_Server_removePublishedDataSet(server, id),
                      UA_STATUSCODE_BADUSERACCESSDENIED);
    ck_assert_uint_eq(UA_Server_popSession(server), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(UA_Server_closeSession(server, &session), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(UA_Server_removePublishedDataSet(server, id), UA_STATUSCODE_GOOD);
} END_TEST

/* A late veto keeps earlier siblings registered, including their nodes. */
START_TEST(ConnectionRemovalStopsOnWriterVeto) {
    UA_NodeId pdsId = addTestPds("PDS");
    UA_NodeId connId = addTestConnection();
    UA_NodeId kept = addTestWriterGroup(connId, "Kept", 1);
    addTestWriter(kept, pdsId, "Writer", 1);
    UA_NodeId released = addTestWriterGroup(connId, "Released", 2);
    UA_ServerConfig *sc = UA_Server_getConfig(server);
    sc->pubSubConfig.componentLifecycleCallback = vetoWriterRemoval;
    ck_assert_uint_eq(UA_Server_removePubSubConnection(server, connId),
                      UA_STATUSCODE_BADUSERACCESSDENIED);
    sc->pubSubConfig.componentLifecycleCallback = NULL;
    UA_NodeClass cls;
    ck_assert_ptr_nonnull(UA_WriterGroup_find(getPSM(server), released));
    ck_assert_uint_eq(UA_Server_readNodeClass(server, released, &cls), UA_STATUSCODE_GOOD);
    ck_assert_ptr_nonnull(UA_WriterGroup_find(getPSM(server), kept));
    ck_assert_uint_eq(UA_Server_readNodeClass(server, kept, &cls), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(UA_Server_removePubSubConnection(server, connId), UA_STATUSCODE_GOOD);
} END_TEST

START_TEST(DeniedRemovalPreservesWriters) {
    UA_NodeId pdsId = addTestPds("PDS");
    UA_NodeId connId = addTestConnection();
    UA_NodeId wgId = addTestWriterGroup(connId, "WG", 1);
    UA_NodeId first = addTestWriter(wgId, pdsId, "First", 1);
    UA_NodeId second = addTestWriter(wgId, pdsId, "Second", 2);

    /* A group lock must preserve its writers. A veto on the first writer
     * must also preserve the second, which heads the removal list. */
    UA_NodeId session;
    UA_StatusCode expected;
    if(_i == 0) {
        expected = UA_STATUSCODE_BADNODELETERIGHTS;
        ck_assert_uint_eq(UA_Server_pushNodeOwner(server, server->pubSubDriver), UA_STATUSCODE_GOOD);
        ck_assert_uint_eq(UA_Server_setNodeLocks(server, wgId, UA_NODELOCK_DELETE),
                          UA_STATUSCODE_GOOD);
        ck_assert_uint_eq(UA_Server_popNodeOwner(server), UA_STATUSCODE_GOOD);
    } else {
        expected = UA_STATUSCODE_BADUSERACCESSDENIED;
        ck_assert_uint_eq(UA_Server_createSession(server, &first, NULL, &session), UA_STATUSCODE_GOOD);
        UA_Server_getConfig(server)->accessControl.allowDeleteNode = denyNodeDeletion;
        ck_assert_uint_eq(UA_Server_pushSession(server, &session), UA_STATUSCODE_GOOD);
        ck_assert_uint_eq(UA_Server_removePublishedDataSet(server, pdsId), expected);
    }
    ck_assert_uint_eq(UA_Server_removeWriterGroup(server, wgId), expected);
    ck_assert_uint_eq(UA_Server_removePubSubConnection(server, connId), expected);
    if(_i == 0) {
        ck_assert_uint_eq(UA_Server_pushNodeOwner(server, server->pubSubDriver), UA_STATUSCODE_GOOD);
        ck_assert_uint_eq(UA_Server_setNodeLocks(server, wgId, 0), UA_STATUSCODE_GOOD);
        ck_assert_uint_eq(UA_Server_popNodeOwner(server), UA_STATUSCODE_GOOD);
    } else {
        ck_assert_uint_eq(UA_Server_popSession(server), UA_STATUSCODE_GOOD);
        ck_assert_uint_eq(UA_Server_closeSession(server, &session), UA_STATUSCODE_GOOD);
    }

    UA_NodeClass cls;
    ck_assert_ptr_nonnull(UA_DataSetWriter_find(getPSM(server), first));
    ck_assert_ptr_nonnull(UA_DataSetWriter_find(getPSM(server), second));
    ck_assert_uint_eq(UA_Server_readNodeClass(server, first, &cls), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(UA_Server_readNodeClass(server, second, &cls), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(UA_Server_removePubSubConnection(server, connId), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(UA_Server_readNodeClass(server, wgId, &cls), UA_STATUSCODE_BADNODEIDUNKNOWN);
    ck_assert_uint_eq(UA_Server_readNodeClass(server, first, &cls), UA_STATUSCODE_BADNODEIDUNKNOWN);
    ck_assert_uint_eq(UA_Server_readNodeClass(server, second, &cls), UA_STATUSCODE_BADNODEIDUNKNOWN);
    ck_assert_uint_eq(UA_Server_readNodeClass(server, pdsId, &cls), UA_STATUSCODE_GOOD);
} END_TEST

START_TEST(DeferredWriterGroupDeleteChecksCaller) {
    UA_PubSubManager *psm = getPSM(server);
    UA_NodeId connId = addTestConnection();
    UA_NodeId wgId = addTestUnicastWriterGroup(connId);
    ck_assert_uint_eq(UA_Server_enableAllPubSubComponents(server), UA_STATUSCODE_GOOD);
    iteratePubSub();
    UA_WriterGroup *wg = UA_WriterGroup_find(psm, wgId);
    ck_assert(wg && wg->sendChannel != 0);

    UA_NodeId session;
    ck_assert_uint_eq(UA_Server_createSession(server, &wgId, NULL, &session), UA_STATUSCODE_GOOD);
    UA_Server_getConfig(server)->accessControl.allowDeleteNode = denyNodeDeletion;
    ck_assert_uint_eq(UA_Server_pushSession(server, &session), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(UA_Server_removeWriterGroup(server, wgId), UA_STATUSCODE_BADUSERACCESSDENIED);
    ck_assert_uint_eq(UA_Server_popSession(server), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(UA_Server_closeSession(server, &session), UA_STATUSCODE_GOOD);

    /* A denied request leaves the socket open and the group running. */
    iteratePubSub();
    ck_assert_ptr_eq(UA_WriterGroup_find(psm, wgId), wg);
    ck_assert(wg->sendChannel != 0);
    UA_NodeClass cls;
    ck_assert_uint_eq(UA_Server_readNodeClass(server, wgId, &cls), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(UA_Server_removeWriterGroup(server, wgId), UA_STATUSCODE_GOOD);
} END_TEST
#endif

/* Even an admin veto needs a new request. An independent channel close
 * only acknowledges shutdown and cannot resume management. */
START_TEST(WriterGroupVetoRequiresExplicitRetry) {
    UA_PubSubManager *psm = getPSM(server);
    UA_NodeId pdsId = addTestPds("PDS-Deferred-Veto");
    UA_NodeId connId = addTestConnection();
    UA_NodeId wgId = addTestUnicastWriterGroup(connId);
    UA_NodeId dswId = addTestWriter(wgId, pdsId, "DSW-Deferred-Veto", 1);
    ck_assert_int_eq(UA_Server_enableAllPubSubComponents(server), UA_STATUSCODE_GOOD);
    iteratePubSub();
    UA_WriterGroup *wg = UA_WriterGroup_find(psm, wgId);
    UA_PublishedDataSet *pds = UA_PublishedDataSet_find(psm, pdsId);
    ck_assert(wg->sendChannel != 0);
    ck_assert_uint_eq(pds->configurationFreezeCounter, 1);

    setWriterRemovalVetoes(1);
    ck_assert_int_eq(UA_Server_removeWriterGroup(server, wgId),
                     UA_STATUSCODE_BADUSERACCESSDENIED);
    ck_assert_uint_ne(wg->sendChannel, 0);
    ck_assert_uint_eq(wg->writersCount, 1);
    ck_assert_uint_eq(UA_Server_disableWriterGroup(server, wgId), UA_STATUSCODE_GOOD);
    iteratePubSub();
    ck_assert_uint_eq(writerRemovalNotifications, 1);
    ck_assert_ptr_nonnull(UA_DataSetWriter_find(psm, dswId));
    ck_assert_uint_eq(UA_Server_removeWriterGroup(server, wgId), UA_STATUSCODE_GOOD);
    iteratePubSub();
    ck_assert_ptr_null(UA_WriterGroup_find(psm, wgId));
    ck_assert_ptr_null(UA_DataSetWriter_find(psm, dswId));
    ck_assert_uint_eq(groupRemovalNotifications, 2);
    ck_assert_uint_eq(writerRemovalNotifications, 2);
    ck_assert_uint_eq(pds->configurationFreezeCounter, 0);
    ck_assert_int_eq(UA_Server_removePublishedDataSet(server, pdsId), UA_STATUSCODE_GOOD);
    UA_Server_getConfig(server)->pubSubConfig.componentLifecycleCallback = NULL;
} END_TEST

/* A persistent child veto must retain both parent and child, with or without a
 * deferred channel close. An explicit retry completes the approved deletion. */
START_TEST(WriterGroupDeletePreservesVetoedWriter) {
    UA_PubSubManager *psm = getPSM(server);
    UA_NodeId pdsId = addTestPds("PDS-Persistent-Veto");
    UA_NodeId connId = addTestConnection();
    UA_NodeId wgId = (_i == 0) ? addTestWriterGroup(connId, "WG-Veto", 1) :
        addTestUnicastWriterGroup(connId);
    UA_NodeId dswId = addTestWriter(wgId, pdsId, "DSW-Persistent-Veto", 1);
    ck_assert_int_eq(UA_Server_enableAllPubSubComponents(server), UA_STATUSCODE_GOOD);
    iteratePubSub();
    UA_WriterGroup *wg = UA_WriterGroup_find(psm, wgId);
    if(_i != 0)
        ck_assert(wg->sendChannel != 0);
    setWriterRemovalVetoes(100);
    ck_assert_int_eq(UA_Server_removeWriterGroup(server, wgId),
                     UA_STATUSCODE_BADUSERACCESSDENIED);
    iteratePubSub();
    ck_assert_ptr_eq(UA_WriterGroup_find(psm, wgId), wg);
    ck_assert_uint_eq(UA_Server_disableWriterGroup(server, wgId), UA_STATUSCODE_GOOD);
    iteratePubSub();
    ck_assert_uint_eq(wg->sendChannel, 0);
    ck_assert_uint_eq(wg->writersCount, 1);
    UA_DataSetWriter *dsw = UA_DataSetWriter_find(psm, dswId);
    ck_assert_ptr_nonnull(dsw);
    ck_assert_ptr_eq(dsw->linkedWriterGroup, wg);
    UA_PublishedDataSet *pds = UA_PublishedDataSet_find(psm, pdsId);
    ck_assert_uint_eq(pds->configurationFreezeCounter, 1);
    ck_assert_int_eq(UA_Server_removeWriterGroup(server, wgId),
                     UA_STATUSCODE_BADUSERACCESSDENIED);
    ck_assert_ptr_eq(UA_WriterGroup_find(psm, wgId), wg);

    writerRemovalVetoes = 0;
    ck_assert_int_eq(UA_Server_removeWriterGroup(server, wgId), UA_STATUSCODE_GOOD);
    ck_assert_ptr_null(UA_WriterGroup_find(psm, wgId));
    ck_assert_ptr_null(UA_DataSetWriter_find(psm, dswId));
    ck_assert_uint_eq(groupRemovalNotifications, 3);
    ck_assert_uint_eq(pds->configurationFreezeCounter, 0);
    ck_assert_int_eq(UA_Server_removePublishedDataSet(server, pdsId), UA_STATUSCODE_GOOD);
    UA_Server_getConfig(server)->pubSubConfig.componentLifecycleCallback = NULL;
} END_TEST

START_TEST(DeferredWriterGroupDeleteRejectsNewWriters) {
    UA_PubSubManager *psm = getPSM(server);
    UA_NodeId pdsId = addTestPds("PDS-Late-Writer");
    UA_NodeId connId = addTestConnection();
    UA_NodeId wgId = addTestUnicastWriterGroup(connId);
    ck_assert_int_eq(UA_Server_enableAllPubSubComponents(server), UA_STATUSCODE_GOOD);
    iteratePubSub();
    UA_WriterGroup *wg = UA_WriterGroup_find(psm, wgId);
    ck_assert(wg->sendChannel != 0);
    setWriterRemovalVetoes(0);
    ck_assert_int_eq(UA_Server_removeWriterGroup(server, wgId), UA_STATUSCODE_GOOD);
    ck_assert_ptr_null(UA_WriterGroup_find(psm, wgId));
    ck_assert_ptr_nonnull(psm->deleteList);

    UA_DataSetWriterConfig dswc;
    memset(&dswc, 0, sizeof(dswc));
    dswc.name = UA_STRING("DSW-Late");
    dswc.dataSetWriterId = 1;
    ck_assert_int_eq(UA_Server_addDataSetWriter(server, wgId, pdsId, &dswc, NULL),
                     UA_STATUSCODE_BADNOTFOUND);
    ck_assert_uint_eq(UA_PubSubConnection_find(psm, connId)->writerGroupsSize, 0);
    ck_assert_uint_eq(UA_PublishedDataSet_find(psm, pdsId)->configurationFreezeCounter, 0);
    ck_assert_int_eq(UA_Server_removeWriterGroup(server, wgId), UA_STATUSCODE_BADNOTFOUND);
    iteratePubSub();
    ck_assert_ptr_null(UA_WriterGroup_find(psm, wgId));
    ck_assert_uint_eq(groupRemovalNotifications, 1);
    ck_assert_uint_eq(writerRemovalNotifications, 0);
    ck_assert_int_eq(UA_Server_removePublishedDataSet(server, pdsId), UA_STATUSCODE_GOOD);
    UA_Server_getConfig(server)->pubSubConfig.componentLifecycleCallback = NULL;
} END_TEST

/* A retained group has no open socket after its close callback. It must not
 * prevent the PubSubManager from completing a stop request. */
START_TEST(DeferredWriterGroupVetoCompletesManagerStop) {
    UA_PubSubManager *psm = getPSM(server);
    UA_PubSubConnectionConfig cc;
    memset(&cc, 0, sizeof(cc));
    cc.name = UA_STRING("Conn-Unicast-Only");
    cc.transportProfileUri =
        UA_STRING("http://opcfoundation.org/UA-Profile/Transport/pubsub-udp-uadp");
    UA_NetworkAddressUrlDataType address =
        {UA_STRING_NULL, UA_STRING("opc.udp://localhost:4840/")};
    UA_Variant_setScalar(&cc.address, &address,
                         &UA_TYPES[UA_TYPES_NETWORKADDRESSURLDATATYPE]);
    UA_NodeId connId;
    ck_assert_int_eq(UA_Server_addPubSubConnection(server, &cc, &connId), UA_STATUSCODE_GOOD);
    UA_NodeId pdsId = addTestPds("PDS-Stop-Veto");
    UA_NodeId wgId = addTestUnicastWriterGroup(connId);
    addTestWriter(wgId, pdsId, "DSW-Stop-Veto", 1);
    ck_assert_int_eq(UA_Server_enableAllPubSubComponents(server), UA_STATUSCODE_GOOD);
    iteratePubSub();
    UA_WriterGroup *wg = UA_WriterGroup_find(psm, wgId);
    ck_assert(wg->sendChannel != 0);
    UA_PubSubConnection *conn = UA_PubSubConnection_find(psm, connId);
    ck_assert_uint_eq(conn->sendChannel, 0);
    ck_assert_uint_eq(conn->recvChannels.size, 0);

    setWriterRemovalVetoes(100);
    ck_assert_int_eq(UA_Server_removeWriterGroup(server, wgId),
                     UA_STATUSCODE_BADUSERACCESSDENIED);
    ck_assert_uint_eq(UA_Server_disableWriterGroup(server, wgId), UA_STATUSCODE_GOOD);
    lockServer(server);
    UA_PubSubManager_asyncStop(psm);
    unlockServer(server);
    ck_assert_int_eq(psm->drv.state, UA_LIFECYCLESTATE_STOPPING);
    iteratePubSub();
    ck_assert_ptr_eq(UA_WriterGroup_find(psm, wgId), wg);
    ck_assert_uint_eq(wg->sendChannel, 0);
    ck_assert_int_eq(psm->drv.state, UA_LIFECYCLESTATE_STOPPED);

    writerRemovalVetoes = 0;
    ck_assert_int_eq(UA_Server_removeWriterGroup(server, wgId), UA_STATUSCODE_GOOD);
    ck_assert_int_eq(UA_Server_removePublishedDataSet(server, pdsId), UA_STATUSCODE_GOOD);
    UA_Server_getConfig(server)->pubSubConfig.componentLifecycleCallback = NULL;
} END_TEST

START_TEST(GetPublishedDataSetConfigInvalidArgs) {
    /* unknown id */
    UA_PublishedDataSetConfig copy;
    memset(&copy, 0, sizeof(copy));
    UA_StatusCode rv =
        UA_Server_getPublishedDataSetConfig(server,
                                            UA_NODEID_NUMERIC(0, UA_UINT32_MAX),
                                            &copy);
    ck_assert_int_ne(rv, UA_STATUSCODE_GOOD);

    /* NULL output pointer */
    UA_PublishedDataSetConfig pdsConfig;
    memset(&pdsConfig, 0, sizeof(pdsConfig));
    pdsConfig.publishedDataSetType = UA_PUBSUB_DATASET_PUBLISHEDITEMS;
    pdsConfig.name = UA_STRING("PDS-GetCfg");
    UA_NodeId pdsId;
    rv = UA_Server_addPublishedDataSet(server, &pdsConfig, &pdsId).addResult;
    ck_assert_int_eq(rv, UA_STATUSCODE_GOOD);
    rv = UA_Server_getPublishedDataSetConfig(server, pdsId, NULL);
    ck_assert_int_ne(rv, UA_STATUSCODE_GOOD);
    UA_Server_removePublishedDataSet(server, pdsId);
} END_TEST

int main(void) {
    TCase *tc_add_pubsub_pds_minimal_config = tcase_create("Create PubSub PublishedDataItem with minimal valid config");
    tcase_add_checked_fixture(tc_add_pubsub_pds_minimal_config, setup, teardown);
    tcase_add_test(tc_add_pubsub_pds_minimal_config, AddPDSWithMinimalValidConfiguration);
    tcase_add_test(tc_add_pubsub_pds_minimal_config, AddRemoveAddPDSWithMinimalValidConfiguration);

    TCase *tc_add_pubsub_pds_invalid_config = tcase_create("Create PubSub PublishedDataItem with minimal invalid config");
    tcase_add_checked_fixture(tc_add_pubsub_pds_invalid_config, setup, teardown);
    tcase_add_test(tc_add_pubsub_pds_invalid_config, AddPDSWithNullConfig);
    tcase_add_test(tc_add_pubsub_pds_invalid_config, AddPDSWithUnsupportedType);

    TCase *tc_add_pubsub_pds_handling_utils = tcase_create("PubSub PublishedDataSet handling");
    tcase_add_checked_fixture(tc_add_pubsub_pds_handling_utils, setup, teardown);
    tcase_add_test(tc_add_pubsub_pds_handling_utils, GetPDSConfigurationAndCompareValues);
    tcase_add_test(tc_add_pubsub_pds_handling_utils, TemplateReflectsFieldEdits);
    tcase_add_loop_test(tc_add_pubsub_pds_handling_utils, TemplateArrayContract, 0, 5);
    tcase_add_test(tc_add_pubsub_pds_handling_utils, TemplateSettingsPreserveHandles);
    tcase_add_test(tc_add_pubsub_pds_handling_utils, FieldEditsWithinOneClockTick);
    tcase_add_test(tc_add_pubsub_pds_handling_utils, ConfigurationVersionInSeconds);
    tcase_add_loop_test(tc_add_pubsub_pds_handling_utils, TemplateConfigurationVersion, 0, 4);
    tcase_add_test(tc_add_pubsub_pds_handling_utils, ImportedConfigurationVersion);
    tcase_add_test(tc_add_pubsub_pds_handling_utils, ReentrantTemplateCreation);
    tcase_add_loop_test(tc_add_pubsub_pds_handling_utils, ReentrantFieldAppend, 0, 4);
    tcase_add_loop_test(tc_add_pubsub_pds_handling_utils, RemoveDataSetDuringFieldAppend, 0, 2);
    tcase_add_test(tc_add_pubsub_pds_handling_utils, TemplateToPlainPreservesIdentity);
    tcase_add_test(tc_add_pubsub_pds_handling_utils, PublishedDataSetFieldLimit);
    tcase_add_test(tc_add_pubsub_pds_handling_utils, TemplateCopyOwnsItsMembers);
    tcase_add_test(tc_add_pubsub_pds_handling_utils, TemplateFieldsShareContractWithUniqueHandles);
#ifdef UA_ENABLE_MALLOC_SINGLETON
    tcase_add_test(tc_add_pubsub_pds_handling_utils, TemplateCopyFailureLeavesSourceIntact);
    tcase_add_test(tc_add_pubsub_pds_handling_utils, MetadataAppendFailurePreservesFields);
    tcase_add_test(tc_add_pubsub_pds_handling_utils, TemplateDoesNotAppendMetadata);
#endif
    //tcase_add_test(tc_add_pubsub_connections_maximal_config, GetMaximalConnectionConfigurationAndCompareValues);

    TCase *tc_pds_extra = tcase_create("PubSub PDS extra coverage");
    tcase_add_checked_fixture(tc_pds_extra, setup, teardown);
    tcase_add_test(tc_pds_extra, FindPDSByNameAndById_UnknownReturnsNull);
    tcase_add_test(tc_pds_extra, RemovePublishedDataSetUnknownReturnsBadNotFound);
    tcase_add_test(tc_pds_extra, DefaultFieldShape);
    tcase_add_test(tc_pds_extra, DataSetFieldAddRemoveSlotReuse);
    tcase_add_loop_test(tc_pds_extra, RemoveFieldWithRepeatedId, 0, 3);
    tcase_add_test(tc_pds_extra, AddDataSetFieldEventTypeRejected);
    tcase_add_test(tc_pds_extra, AddDataSetFieldNullConfigReturnsBadInvalidArgument);
    tcase_add_test(tc_pds_extra, AddDataSetFieldVariableInvalidSourceNodeReturnsError);
    tcase_add_test(tc_pds_extra, AddDataSetFieldRejectedWhenPDSInUse);
    tcase_add_test(tc_pds_extra, GetPublishedDataSetConfigInvalidArgs);
    tcase_add_test(tc_pds_extra, RemovePdsWithWriterInEnabledGroupFails);
    tcase_add_test(tc_pds_extra, RemovePdsStopsOnVetoedWriterRemoval);
    tcase_add_test(tc_pds_extra, RemovePdsChecksAllWritersBeforeDetach);
    tcase_add_test(tc_pds_extra, RemovePdsRemovesWritersInDisabledGroups);
#ifdef UA_ENABLE_PUBSUB_INFORMATIONMODEL
    tcase_add_test(tc_pds_extra, TemplateCleanupWithoutDeleteRights);
    tcase_add_test(tc_pds_extra, ConnectionRemovalStopsOnWriterVeto);
    tcase_add_loop_test(tc_pds_extra, DeniedRemovalPreservesWriters, 0, 2);
    tcase_add_test(tc_pds_extra, DeferredWriterGroupDeleteChecksCaller);
#endif
    tcase_add_test(tc_pds_extra, VetoPreventsWriterGroupActivation);
    tcase_add_test(tc_pds_extra, WriterGroupVetoRequiresExplicitRetry);
    tcase_add_loop_test(tc_pds_extra, WriterGroupDeletePreservesVetoedWriter, 0, 2);
    tcase_add_test(tc_pds_extra, DeferredWriterGroupDeleteRejectsNewWriters);
    tcase_add_test(tc_pds_extra, DeferredWriterGroupVetoCompletesManagerStop);

    Suite *s = suite_create("PubSub PublishedDataSets handling");
    suite_add_tcase(s, tc_add_pubsub_pds_minimal_config);
    suite_add_tcase(s, tc_add_pubsub_pds_invalid_config);
    suite_add_tcase(s, tc_add_pubsub_pds_handling_utils);
    suite_add_tcase(s, tc_pds_extra);


    //suite_add_tcase(s, tc_add_pubsub_connections_maximal_config);
    //suite_add_tcase(s, tc_decode);

    SRunner *sr = srunner_create(s);
    srunner_set_fork_status(sr, CK_NOFORK);
    srunner_run_all(sr,CK_NORMAL);
    int number_failed = srunner_ntests_failed(sr);
    srunner_free(sr);
    return (number_failed == 0) ? EXIT_SUCCESS : EXIT_FAILURE;
}
