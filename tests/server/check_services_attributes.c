/* This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/. */

#include <open62541/server_config_default.h>

#include "server/ua_server_internal.h"
#include "server/ua_services.h"
#include "testing_clock.h"
#include "test_helpers.h"

#include <check.h>

/* Provide ck_assert_ptr_null / ck_assert_ptr_nonnull on top of older
 * libcheck (Ubuntu 20.04 ships 0.10.x where these shorthands are not
 * yet defined). The ck_assert_msg form compiles on every libcheck
 * version. */
#ifndef ck_assert_ptr_null
# define ck_assert_ptr_null(p) ck_assert_msg((p) == NULL, #p " != NULL")
#endif
#ifndef ck_assert_ptr_nonnull
# define ck_assert_ptr_nonnull(p) ck_assert_msg((p) != NULL, #p " == NULL")
#endif
#include <stdio.h>
#include <stdlib.h>
#include <time.h>
#include <math.h>

#ifdef __clang__
//required for ck_assert_ptr_eq and const casting
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wincompatible-pointer-types-discards-qualifiers"
#endif

static UA_Server *server = NULL;
static size_t callbackReadCount;

static UA_StatusCode
readCPUTemperature(UA_Server *server_,
                   const UA_NodeId *sessionId, void *sessionContext,
                   const UA_NodeId *nodeId, void *nodeContext,
                   UA_Boolean sourceTimeStamp, const UA_NumericRange *range,
                   UA_DataValue *dataValue) {
    UA_Float temp = 20.5f;
    UA_Variant_setScalarCopy(&dataValue->value, &temp, &UA_TYPES[UA_TYPES_FLOAT]);
    dataValue->hasValue = true;
    return UA_STATUSCODE_GOOD;
}

static UA_StatusCode
readCounted(UA_Server *server_,
            const UA_NodeId *sessionId, void *sessionContext,
            const UA_NodeId *nodeId, void *nodeContext,
            UA_Boolean sourceTimeStamp, const UA_NumericRange *range,
            UA_DataValue *dataValue) {
    callbackReadCount++;
    return UA_STATUSCODE_GOOD;
}

static void teardown(void) {
    UA_Server_delete(server);
}

static void setup(void) {
    server = UA_Server_newForUnitTest();
    ck_assert(server != NULL);
    callbackReadCount = 0;
    UA_StatusCode retval = UA_STATUSCODE_GOOD;

    /* VariableNode */
    UA_VariableAttributes vattr = UA_VariableAttributes_default;
    UA_Int32 myInteger = 42;
    UA_Variant_setScalar(&vattr.value, &myInteger, &UA_TYPES[UA_TYPES_INT32]);
    vattr.description = UA_LOCALIZEDTEXT("locale","the answer");
    vattr.displayName = UA_LOCALIZEDTEXT("locale","the answer");
    vattr.valueRank = UA_VALUERANK_ANY;
    UA_QualifiedName myIntegerName = UA_QUALIFIEDNAME(1, "the answer");
    UA_NodeId myIntegerNodeId = UA_NODEID_STRING(1, "the.answer");
    UA_NodeId parentNodeId = UA_NODEID_NUMERIC(0, UA_NS0ID_OBJECTSFOLDER);
    UA_NodeId parentReferenceNodeId = UA_NODEID_NUMERIC(0, UA_NS0ID_ORGANIZES);
    retval = UA_Server_addVariableNode(server, myIntegerNodeId, parentNodeId,
                                       parentReferenceNodeId, myIntegerName,
                                       UA_NODEID_NUMERIC(0, UA_NS0ID_BASEDATAVARIABLETYPE),
                                       vattr, NULL, NULL);
    ck_assert_int_eq(retval, UA_STATUSCODE_GOOD);

    /* Enum VariableNode */
    UA_MessageSecurityMode m = UA_MESSAGESECURITYMODE_SIGN;
    UA_Variant_setScalar(&vattr.value, &m, &UA_TYPES[UA_TYPES_MESSAGESECURITYMODE]);
    vattr.description = UA_LOCALIZEDTEXT("locale","the enum answer");
    vattr.displayName = UA_LOCALIZEDTEXT("locale","the enum answer");
    vattr.valueRank = UA_VALUERANK_SCALAR;
    vattr.dataType = UA_TYPES[UA_TYPES_MESSAGESECURITYMODE].typeId;
    retval = UA_Server_addVariableNode(server, UA_NODEID_STRING(1, "the.enum.answer"),
                                       parentNodeId, parentReferenceNodeId,
                                       UA_QUALIFIEDNAME(1, "the enum answer"),
                                       UA_NODEID_NUMERIC(0, UA_NS0ID_BASEDATAVARIABLETYPE),
                                       vattr, NULL, NULL);
    ck_assert_int_eq(retval, UA_STATUSCODE_GOOD);

    /* DataSource VariableNode */
    vattr = UA_VariableAttributes_default;
    UA_DataSource temperatureDataSource;
    temperatureDataSource.read = readCPUTemperature;
    temperatureDataSource.write = NULL;
    vattr.description = UA_LOCALIZEDTEXT("en-US","temperature");
    vattr.displayName = UA_LOCALIZEDTEXT("en-US","temperature");
    retval = UA_Server_addDataSourceVariableNode(server, UA_NODEID_STRING(1, "cpu.temperature"),
                                                 UA_NODEID_NUMERIC(0, UA_NS0ID_OBJECTSFOLDER),
                                                 UA_NODEID_NUMERIC(0, UA_NS0ID_ORGANIZES),
                                                 UA_QUALIFIEDNAME(1, "cpu temperature"),
                                                 UA_NODEID_NUMERIC(0, UA_NS0ID_BASEDATAVARIABLETYPE),
                                                 vattr, temperatureDataSource,
                                                 NULL, NULL);
    ck_assert_int_eq(retval, UA_STATUSCODE_GOOD);

    /* VariableNode with array */
    vattr = UA_VariableAttributes_default;
    UA_Int32 myIntegerArray[9] = {1,2,3,4,5,6,7,8,9};
    UA_Variant_setArray(&vattr.value, &myIntegerArray, 9, &UA_TYPES[UA_TYPES_INT32]);
    vattr.valueRank = UA_VALUERANK_ANY;
    UA_UInt32 myIntegerDimensions[2] = {3,3};
    vattr.value.arrayDimensions = myIntegerDimensions;
    vattr.value.arrayDimensionsSize = 2;
    vattr.displayName = UA_LOCALIZEDTEXT("locale","myarray");
    myIntegerName = UA_QUALIFIEDNAME(1, "myarray");
    myIntegerNodeId = UA_NODEID_STRING(1, "myarray");
    parentNodeId = UA_NODEID_NUMERIC(0, UA_NS0ID_OBJECTSFOLDER);
    parentReferenceNodeId = UA_NODEID_NUMERIC(0, UA_NS0ID_ORGANIZES);
    retval = UA_Server_addVariableNode(server, myIntegerNodeId, parentNodeId,
                                       parentReferenceNodeId, myIntegerName,
                                       UA_NODEID_NUMERIC(0, UA_NS0ID_BASEDATAVARIABLETYPE),
                                       vattr, NULL, NULL);
    ck_assert_int_eq(retval, UA_STATUSCODE_GOOD);

    /* ObjectNode */
    UA_ObjectAttributes obj_attr = UA_ObjectAttributes_default;
    obj_attr.description = UA_LOCALIZEDTEXT("en-US","Demo");
    obj_attr.displayName = UA_LOCALIZEDTEXT("en-US","Demo");
    retval = UA_Server_addObjectNode(server, UA_NODEID_NUMERIC(1, 50),
                                     UA_NODEID_NUMERIC(0, UA_NS0ID_OBJECTSFOLDER),
                                     UA_NODEID_NUMERIC(0, UA_NS0ID_ORGANIZES),
                                     UA_QUALIFIEDNAME(1, "Demo"),
                                     UA_NODEID_NUMERIC(0, UA_NS0ID_FOLDERTYPE),
                                     obj_attr, NULL, NULL);
    ck_assert_int_eq(retval, UA_STATUSCODE_GOOD);

    /* ViewNode */
    UA_ViewAttributes view_attr = UA_ViewAttributes_default;
    view_attr.description = UA_LOCALIZEDTEXT("en-US", "Viewtest");
    view_attr.displayName = UA_LOCALIZEDTEXT("en-US", "Viewtest");
    retval = UA_Server_addViewNode(server, UA_NODEID_NUMERIC(0, UA_NS0ID_VIEWNODE),
                                   UA_NODEID_NUMERIC(0, UA_NS0ID_VIEWSFOLDER),
                                   UA_NODEID_NUMERIC(0, UA_NS0ID_ORGANIZES),
                                   UA_QUALIFIEDNAME(0, "Viewtest"), view_attr, NULL, NULL);
    ck_assert_int_eq(retval, UA_STATUSCODE_GOOD);

    /* DataTypeNode */
    UA_DataTypeAttributes typeattr = UA_DataTypeAttributes_default;
    typeattr.displayName = UA_LOCALIZEDTEXT("en-US", "TestDataType");
    UA_Server_addDataTypeNode(server, UA_NODEID_NUMERIC(0, UA_NS0ID_ARGUMENT),
                                  UA_NODEID_NUMERIC(0, UA_NS0ID_BASEDATATYPE),
                                  UA_NODEID_NUMERIC(0, UA_NS0ID_HASSUBTYPE),
                                  UA_QUALIFIEDNAME(0, "Argument"), typeattr, NULL, NULL);

    /* MethodNode */
    UA_MethodAttributes ma = UA_MethodAttributes_default;
    ma.description = UA_LOCALIZEDTEXT("en-US", "Methodtest");
    ma.displayName = UA_LOCALIZEDTEXT("en-US", "Methodtest");
    retval = UA_Server_addMethodNode(server, UA_NODEID_NUMERIC(1, UA_NS0ID_METHODNODE),
                                     UA_NODEID_NUMERIC(0, UA_NS0ID_OBJECTSFOLDER),
                                     UA_NODEID_NUMERIC(0, UA_NS0ID_HASCOMPONENT),
                                     UA_QUALIFIEDNAME(0, "Methodtest"), ma,
                                     NULL, 0, NULL, 0, NULL, NULL, NULL);
    ck_assert_int_eq(retval, UA_STATUSCODE_GOOD);

    /* Variable node with localized DisplayName and Description */
    UA_VariableAttributes lvattr = UA_VariableAttributes_default;
    UA_Variant_setScalar(&vattr.value, &myInteger, &UA_TYPES[UA_TYPES_INT32]);
    lvattr.description = UA_LOCALIZEDTEXT("en-US","MyDescription");
    lvattr.displayName = UA_LOCALIZEDTEXT("en-US","MyDisplayName");
    lvattr.valueRank = UA_VALUERANK_ANY;
    UA_QualifiedName myLocalizedVarName = UA_QUALIFIEDNAME(1, "LocalizedAttributes");
    UA_NodeId myLocalizedVarNodeId = UA_NODEID_STRING(1, "localized.attrs");
    retval = UA_Server_addVariableNode(server, myLocalizedVarNodeId, parentNodeId,
                                       parentReferenceNodeId, myLocalizedVarName,
                                       UA_NODEID_NUMERIC(0, UA_NS0ID_BASEDATAVARIABLETYPE),
                                       lvattr, NULL, NULL);
    ck_assert_int_eq(retval, UA_STATUSCODE_GOOD);
}

static UA_Session *permissionSession;
static UA_UInt32 permissionMask;
static UA_Byte permissionAccessLevel;

static UA_UInt32
attributeUserRights(UA_Server *s, UA_AccessControl *ac, const UA_NodeId *sessionId,
                     void *sessionContext, const UA_NodeId *nodeId, void *nodeContext) {
    ck_assert(UA_NodeId_equal(sessionId, &permissionSession->sessionId));
    return permissionMask;
}

static UA_Byte
attributeUserAccess(UA_Server *s, UA_AccessControl *ac, const UA_NodeId *sessionId,
                    void *sessionContext, const UA_NodeId *nodeId, void *nodeContext) {
    ck_assert(UA_NodeId_equal(sessionId, &permissionSession->sessionId));
    return permissionAccessLevel;
}

static void
setupPermissionWrites(void) {
    setup();
    UA_Int32 numbers[9] = {1, 2, 3, 4, 5, 6, 7, 8, 9};
    UA_UInt32 dimensions[2] = {3, 3};
    UA_UInt32 bounds[2] = {0, 0};
    UA_VariableAttributes attr = UA_VariableAttributes_default;
    UA_Variant_setArray(&attr.value, numbers, 9, &UA_TYPES[UA_TYPES_INT32]);
    attr.value.arrayDimensions = dimensions;
    attr.value.arrayDimensionsSize = 2;
    attr.valueRank = 2;
    attr.arrayDimensions = bounds;
    attr.arrayDimensionsSize = 2;
    ck_assert_uint_eq(UA_Server_addVariableNode(server,
        UA_NODEID_STRING(1, "permission.array"),
        UA_NODEID_NUMERIC(0, UA_NS0ID_OBJECTSFOLDER),
        UA_NODEID_NUMERIC(0, UA_NS0ID_ORGANIZES),
        UA_QUALIFIEDNAME(1, "Permission array"),
        UA_NODEID_NUMERIC(0, UA_NS0ID_BASEDATAVARIABLETYPE), attr, NULL, NULL),
        UA_STATUSCODE_GOOD);

    /* Session creation requires a running server. Keep the fixture offline. */
    UA_ServerConfig *config = UA_Server_getConfig(server);
    config->tcpEnabled = false;
    ck_assert_uint_eq(UA_Server_run_startup(server), UA_STATUSCODE_GOOD);

    UA_CreateSessionRequest request;
    UA_CreateSessionRequest_init(&request);
    request.requestedSessionTimeout = 60000;
    lockServer(server);
    UA_StatusCode res = UA_Session_create(server, NULL, &request, &permissionSession);
    unlockServer(server);
    ck_assert_uint_eq(res, UA_STATUSCODE_GOOD);
    permissionMask = UA_UINT32_MAX;
    permissionAccessLevel = 0xff;
    config->accessControl.getUserRightsMask = attributeUserRights;
    config->accessControl.getUserAccessLevel = attributeUserAccess;
}

static void
teardownPermissionWrites(void) {
    ck_assert_uint_eq(UA_Server_run_shutdown(server), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(UA_Server_delete(server), UA_STATUSCODE_GOOD);
    permissionSession = NULL;
}

static UA_StatusCode
writeAsPermissionSession(UA_WriteValue *value) {
    UA_StatusCode result = UA_STATUSCODE_BADINTERNALERROR;
    lockServer(server);
    UA_Boolean done = Operation_Write(server, permissionSession, value, &result);
    unlockServer(server);
    ck_assert(done);
    return result;
}

static const struct {
    UA_UInt32 attribute, mask;
} permissionAttributes[] = {
    {UA_ATTRIBUTEID_DISPLAYNAME, UA_WRITEMASK_DISPLAYNAME},
    {UA_ATTRIBUTEID_DESCRIPTION, UA_WRITEMASK_DESCRIPTION},
    {UA_ATTRIBUTEID_WRITEMASK, UA_WRITEMASK_WRITEMASK},
    {UA_ATTRIBUTEID_DATATYPE, UA_WRITEMASK_DATATYPE},
    {UA_ATTRIBUTEID_VALUERANK, UA_WRITEMASK_VALUERANK},
    {UA_ATTRIBUTEID_ARRAYDIMENSIONS, UA_WRITEMASK_ARRAYDIMENSIONS},
    {UA_ATTRIBUTEID_ACCESSLEVEL, UA_WRITEMASK_ACCESSLEVEL},
    {UA_ATTRIBUTEID_ACCESSLEVELEX, UA_WRITEMASK_ACCESSLEVELEX},
    {UA_ATTRIBUTEID_MINIMUMSAMPLINGINTERVAL, UA_WRITEMASK_MINIMUMSAMPLINGINTERVAL},
    {UA_ATTRIBUTEID_HISTORIZING, UA_WRITEMASK_HISTORIZING},
    {UA_ATTRIBUTEID_ISABSTRACT, UA_WRITEMASK_ISABSTRACT},
    {UA_ATTRIBUTEID_SYMMETRIC, UA_WRITEMASK_SYMMETRIC},
    {UA_ATTRIBUTEID_INVERSENAME, UA_WRITEMASK_INVERSENAME},
    {UA_ATTRIBUTEID_CONTAINSNOLOOPS, UA_WRITEMASK_CONTAINSNOLOOPS},
    {UA_ATTRIBUTEID_EVENTNOTIFIER, UA_WRITEMASK_EVENTNOTIFIER},
    {UA_ATTRIBUTEID_EXECUTABLE, UA_WRITEMASK_EXECUTABLE},
};

START_TEST(attributeWritePermissionPreservesRejectedValue) {
    size_t index = (size_t)_i / 4;
    unsigned phase = (unsigned)_i % 4;
    UA_WriteValue value;
    UA_WriteValue_init(&value);
    value.nodeId = UA_NODEID_STRING(1, "the.answer");
    value.attributeId = permissionAttributes[index].attribute;
    value.value.hasValue = true;
    UA_LocalizedText text = UA_LOCALIZEDTEXT("locale", "changed text");
    UA_UInt32 mask = UA_WRITEMASK_DESCRIPTION;
    UA_NodeId dataType = UA_TYPES[UA_TYPES_INT32].typeId;
    UA_Int32 rank = UA_VALUERANK_SCALAR;
    UA_UInt32 dimensions[2] = {3, 3};
    UA_Byte access = UA_ACCESSLEVELMASK_READ | UA_ACCESSLEVELMASK_WRITE;
    UA_UInt32 accessEx = access | UA_ACCESSLEVELMASK_STATUSWRITE;
    UA_Double interval = 250;
    UA_Boolean enabled = true;
    switch(value.attributeId) {
    case UA_ATTRIBUTEID_DISPLAYNAME:
    case UA_ATTRIBUTEID_DESCRIPTION:
        UA_Variant_setScalar(&value.value.value, &text, &UA_TYPES[UA_TYPES_LOCALIZEDTEXT]);
        break;
    case UA_ATTRIBUTEID_WRITEMASK:
        UA_Variant_setScalar(&value.value.value, &mask, &UA_TYPES[UA_TYPES_UINT32]);
        break;
    case UA_ATTRIBUTEID_DATATYPE:
        UA_Variant_setScalar(&value.value.value, &dataType, &UA_TYPES[UA_TYPES_NODEID]);
        break;
    case UA_ATTRIBUTEID_VALUERANK:
        UA_Variant_setScalar(&value.value.value, &rank, &UA_TYPES[UA_TYPES_INT32]);
        break;
    case UA_ATTRIBUTEID_ARRAYDIMENSIONS:
        value.nodeId = UA_NODEID_STRING(1, "permission.array");
        UA_Variant_setArray(&value.value.value, dimensions, 2, &UA_TYPES[UA_TYPES_UINT32]);
        break;
    case UA_ATTRIBUTEID_ACCESSLEVEL:
        UA_Variant_setScalar(&value.value.value, &access, &UA_TYPES[UA_TYPES_BYTE]);
        break;
    case UA_ATTRIBUTEID_ACCESSLEVELEX:
        UA_Variant_setScalar(&value.value.value, &accessEx, &UA_TYPES[UA_TYPES_UINT32]);
        break;
    case UA_ATTRIBUTEID_MINIMUMSAMPLINGINTERVAL:
        UA_Variant_setScalar(&value.value.value, &interval, &UA_TYPES[UA_TYPES_DOUBLE]);
        break;
    case UA_ATTRIBUTEID_HISTORIZING:
        UA_Variant_setScalar(&value.value.value, &enabled, &UA_TYPES[UA_TYPES_BOOLEAN]);
        break;
    case UA_ATTRIBUTEID_ISABSTRACT:
        value.nodeId = UA_NODEID_NUMERIC(0, UA_NS0ID_BASEOBJECTTYPE);
        UA_Variant_setScalar(&value.value.value, &enabled, &UA_TYPES[UA_TYPES_BOOLEAN]);
        break;
    case UA_ATTRIBUTEID_SYMMETRIC:
        value.nodeId = UA_NODEID_NUMERIC(0, UA_NS0ID_ORGANIZES);
        UA_Variant_setScalar(&value.value.value, &enabled, &UA_TYPES[UA_TYPES_BOOLEAN]);
        break;
    case UA_ATTRIBUTEID_INVERSENAME:
        value.nodeId = UA_NODEID_NUMERIC(0, UA_NS0ID_ORGANIZES);
        UA_Variant_setScalar(&value.value.value, &text, &UA_TYPES[UA_TYPES_LOCALIZEDTEXT]);
        break;
    case UA_ATTRIBUTEID_CONTAINSNOLOOPS:
        value.nodeId = UA_NODEID_NUMERIC(0, UA_NS0ID_VIEWNODE);
        UA_Variant_setScalar(&value.value.value, &enabled, &UA_TYPES[UA_TYPES_BOOLEAN]);
        break;
    case UA_ATTRIBUTEID_EVENTNOTIFIER:
        value.nodeId = UA_NODEID_NUMERIC(1, 50);
        access = UA_EVENTNOTIFIER_SUBSCRIBE_TO_EVENT;
        UA_Variant_setScalar(&value.value.value, &access, &UA_TYPES[UA_TYPES_BYTE]);
        break;
    case UA_ATTRIBUTEID_EXECUTABLE:
        value.nodeId = UA_NODEID_NUMERIC(1, UA_NS0ID_METHODNODE);
        UA_Variant_setScalar(&value.value.value, &enabled, &UA_TYPES[UA_TYPES_BOOLEAN]);
        break;
    default:
        ck_abort_msg("Unexpected attribute");
    }
    /* Both the node and the user must allow the write. Once allowed, an
     * invalid value type must still leave the original attribute intact. */
    UA_UInt32 required = permissionAttributes[index].mask;
    ck_assert_uint_eq(UA_Server_writeWriteMask(server, value.nodeId,
        phase == 0 ? (UA_UINT32_MAX & ~required) : UA_UINT32_MAX), UA_STATUSCODE_GOOD);
    permissionMask = phase == 1 ? (UA_UINT32_MAX & ~required) : UA_UINT32_MAX;
    UA_ReadValueId read = {0};
    read.nodeId = value.nodeId;
    read.attributeId = value.attributeId;
    UA_DataValue before = UA_Server_read(server, &read, UA_TIMESTAMPSTORETURN_NEITHER);
    ck_assert_uint_eq(before.status, UA_STATUSCODE_GOOD);
    UA_String invalid = UA_STRING("invalid attribute type");
    if(phase == 3)
        UA_Variant_setScalar(&value.value.value, &invalid, &UA_TYPES[UA_TYPES_STRING]);
    UA_StatusCode expected = phase == 0 ? UA_STATUSCODE_BADNOTWRITABLE :
        (phase == 1 ? UA_STATUSCODE_BADUSERACCESSDENIED :
         (phase == 2 ? UA_STATUSCODE_GOOD : UA_STATUSCODE_BADTYPEMISMATCH));
    ck_assert_uint_eq(writeAsPermissionSession(&value), expected);
    UA_DataValue after = UA_Server_read(server, &read, UA_TIMESTAMPSTORETURN_NEITHER);
    ck_assert_uint_eq(after.status, UA_STATUSCODE_GOOD);
    ck_assert(UA_Variant_equal(&after.value, phase == 2 ? &value.value.value : &before.value));
    UA_DataValue_clear(&before);
    UA_DataValue_clear(&after);
} END_TEST

START_TEST(valueStatusAndTimestampNeedSeparatePermission) {
    UA_Boolean timestamp = _i >= 4;
    unsigned phase = (unsigned)_i % 4;
    UA_Byte permission = timestamp ? UA_ACCESSLEVELMASK_TIMESTAMPWRITE : UA_ACCESSLEVELMASK_STATUSWRITE;
    UA_Byte basicAccess = UA_ACCESSLEVELMASK_READ | UA_ACCESSLEVELMASK_WRITE;
    UA_WriteValue value;
    UA_WriteValue_init(&value);
    value.nodeId = UA_NODEID_STRING(1, "the.answer");
    value.attributeId = UA_ATTRIBUTEID_VALUE;
    UA_Int32 number = 99;
    value.value.hasValue = true;
    UA_Variant_setScalar(&value.value.value, &number, &UA_TYPES[UA_TYPES_INT32]);
    if(timestamp) {
        value.value.hasSourceTimestamp = true;
        value.value.sourceTimestamp = phase == 3 ? 0 : UA_DATETIME_UNIX_EPOCH + UA_DATETIME_SEC;
    } else {
        value.value.hasStatus = true;
        value.value.status = phase == 3 ? UA_STATUSCODE_GOOD : UA_STATUSCODE_BADOUTOFRANGE;
    }
    ck_assert_uint_eq(UA_Server_writeAccessLevel(server, value.nodeId,
        (UA_Byte)(basicAccess | ((phase == 1 || phase == 2) ? permission : 0))), UA_STATUSCODE_GOOD);
    permissionAccessLevel = (UA_Byte)(basicAccess | (phase == 2 ? permission : 0));
    UA_ReadValueId read = {0};
    read.nodeId = value.nodeId;
    read.attributeId = UA_ATTRIBUTEID_VALUE;
    UA_DataValue before = UA_Server_read(server, &read, UA_TIMESTAMPSTORETURN_SOURCE);
    UA_StatusCode expected = phase == 0 ? UA_STATUSCODE_BADWRITENOTSUPPORTED :
        (phase == 1 ? UA_STATUSCODE_BADUSERACCESSDENIED : UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(writeAsPermissionSession(&value), expected);
    UA_DataValue after = UA_Server_read(server, &read, UA_TIMESTAMPSTORETURN_SOURCE);
    ck_assert(after.hasValue);
    if(phase < 2) {
        ck_assert(UA_Variant_equal(&after.value, &before.value));
        ck_assert_uint_eq(after.status, before.status);
        ck_assert(after.sourceTimestamp == before.sourceTimestamp);
    } else {
        ck_assert(UA_Variant_equal(&after.value, &value.value.value));
        ck_assert_uint_eq(after.status, value.value.status);
        if(timestamp && phase == 2)
            ck_assert(after.sourceTimestamp == value.value.sourceTimestamp);
    }
    UA_DataValue_clear(&before);
    UA_DataValue_clear(&after);
} END_TEST

static UA_VariableNode* makeCompareSequence(void) {
    UA_VariableNode *node = (UA_VariableNode*)
        UA_NODESTORE_NEW(server, UA_NODECLASS_VARIABLE);

    UA_Int32 myInteger = 42;
    UA_Variant_setScalarCopy(&node->valueSource.internal.value.value,
                             &myInteger, &UA_TYPES[UA_TYPES_INT32]);
    node->valueSource.internal.value.hasValue = true;

    const UA_QualifiedName myIntegerName = UA_QUALIFIEDNAME(1, "the answer");
    UA_QualifiedName_copy(&myIntegerName, &node->head.browseName);

    const UA_LocalizedText myIntegerDisplName = UA_LOCALIZEDTEXT("locale", "the answer");
    UA_Node_insertOrUpdateDescription((UA_Node*)node, &myIntegerDisplName);
    UA_Node_insertOrUpdateDisplayName((UA_Node*)node, &myIntegerDisplName);

    const UA_NodeId myIntegerNodeId = UA_NODEID_STRING(1, "the.answer");
    UA_NodeId_copy(&myIntegerNodeId, &node->head.nodeId);

    return node;
}

START_TEST(ReadSingleAttributeValueWithoutTimestamp) {
    UA_ReadValueId rvi;
    UA_ReadValueId_init(&rvi);
    rvi.nodeId = UA_NODEID_STRING(1, "the.answer");
    rvi.attributeId = UA_ATTRIBUTEID_VALUE;

    UA_DataValue resp = UA_Server_read(server, &rvi, UA_TIMESTAMPSTORETURN_NEITHER);

    ck_assert_int_eq(resp.status, UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(0, resp.value.arrayLength);
    ck_assert(&UA_TYPES[UA_TYPES_INT32] == resp.value.type);
    ck_assert_int_eq(42, *(UA_Int32* )resp.value.data);
    UA_DataValue_clear(&resp);
} END_TEST

/* Variables under the Server object return the current time for the timestamps */
START_TEST(ReadSingleServerAttribute) {
    UA_fakeSleep(5000);

    UA_ReadValueId rvi;
    UA_ReadValueId_init(&rvi);
    rvi.nodeId = UA_NODEID_NUMERIC(0, UA_NS0ID_SERVER_SERVERSTATUS_BUILDINFO);
    rvi.attributeId = UA_ATTRIBUTEID_VALUE;

    UA_DataValue resp = UA_Server_read(server, &rvi, UA_TIMESTAMPSTORETURN_BOTH);

    ck_assert_int_eq(resp.status, UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(0, resp.value.arrayLength);
    //ck_assert_int_eq(resp.serverTimestamp, UA_DateTime_now());
    //ck_assert_int_eq(resp.sourceTimestamp, UA_DateTime_now());
    UA_DataValue_clear(&resp);
} END_TEST

START_TEST(ReadSingleDataSourceAttributeValueEmptyWithoutTimestamp) {
    UA_Variant empty;
    UA_Variant_init(&empty);
    UA_StatusCode ret =
        UA_Server_writeValue(server, UA_NODEID_STRING(1, "the.answer"), empty);
    ck_assert_int_eq(UA_STATUSCODE_GOOD, ret);

    UA_ReadValueId rvi;
    UA_ReadValueId_init(&rvi);
    rvi.nodeId = UA_NODEID_STRING(1, "the.answer");
    rvi.attributeId = UA_ATTRIBUTEID_VALUE;

    // read 1
    UA_DataValue resp = UA_Server_read(server, &rvi, UA_TIMESTAMPSTORETURN_NEITHER);
    ck_assert_int_eq(UA_STATUSCODE_GOOD, resp.status);
    ck_assert_int_eq(true, resp.hasValue);
    UA_DataValue_clear(&resp);

    // read 2
    ret = UA_Server_readValue(server, rvi.nodeId, &empty);
    ck_assert_int_eq(UA_STATUSCODE_GOOD, ret);
} END_TEST

START_TEST(ReadSingleAttributeValueRangeWithoutTimestamp) {
    UA_ReadValueId rvi;
    UA_ReadValueId_init(&rvi);
    rvi.nodeId = UA_NODEID_STRING(1, "myarray");
    rvi.indexRange = UA_STRING("1:2,0:1");
    rvi.attributeId = UA_ATTRIBUTEID_VALUE;

    UA_DataValue resp = UA_Server_read(server, &rvi, UA_TIMESTAMPSTORETURN_NEITHER);

    ck_assert_uint_eq(4, resp.value.arrayLength);
    ck_assert(&UA_TYPES[UA_TYPES_INT32] == resp.value.type);
    UA_DataValue_clear(&resp);
} END_TEST

START_TEST(ReadSingleAttributeNodeIdWithoutTimestamp) {
    UA_ReadValueId rvi;
    UA_ReadValueId_init(&rvi);
    rvi.nodeId = UA_NODEID_STRING(1, "the.answer");
    rvi.attributeId = UA_ATTRIBUTEID_NODEID;

    UA_DataValue resp = UA_Server_read(server, &rvi, UA_TIMESTAMPSTORETURN_NEITHER);

    const UA_NodeId myIntegerNodeId = UA_NODEID_STRING(1, "the.answer");
    ck_assert_uint_eq(0, resp.value.arrayLength);
    ck_assert(&UA_TYPES[UA_TYPES_NODEID] == resp.value.type);
    UA_NodeId* respval = (UA_NodeId*) resp.value.data;
    ck_assert_int_eq(1, respval->namespaceIndex);
    ck_assert(UA_String_equal(&myIntegerNodeId.identifier.string, &respval->identifier.string));
    UA_DataValue_clear(&resp);
} END_TEST

START_TEST(ReadSingleAttributeNodeClassWithoutTimestamp) {
    UA_ReadValueId rvi;
    UA_ReadValueId_init(&rvi);
    rvi.nodeId = UA_NODEID_STRING(1, "the.answer");
    rvi.attributeId = UA_ATTRIBUTEID_NODECLASS;

    UA_DataValue resp = UA_Server_read(server, &rvi, UA_TIMESTAMPSTORETURN_NEITHER);

    ck_assert_uint_eq(0, resp.value.arrayLength);
    ck_assert(&UA_TYPES[UA_TYPES_NODECLASS] == resp.value.type);
    ck_assert_int_eq(*(UA_Int32*)resp.value.data,UA_NODECLASS_VARIABLE);
    UA_DataValue_clear(&resp);
} END_TEST

START_TEST(ReadSingleAttributeBrowseNameWithoutTimestamp) {
    UA_ReadValueId rvi;
    UA_ReadValueId_init(&rvi);
    rvi.nodeId = UA_NODEID_STRING(1, "the.answer");
    rvi.attributeId = UA_ATTRIBUTEID_BROWSENAME;

    UA_DataValue resp = UA_Server_read(server, &rvi, UA_TIMESTAMPSTORETURN_NEITHER);

    UA_QualifiedName* respval = (UA_QualifiedName*) resp.value.data;
    const UA_QualifiedName myIntegerName = UA_QUALIFIEDNAME(1, "the answer");
    ck_assert_uint_eq(0, resp.value.arrayLength);
    ck_assert(&UA_TYPES[UA_TYPES_QUALIFIEDNAME] == resp.value.type);
    ck_assert_int_eq(1, respval->namespaceIndex);
    ck_assert(UA_String_equal(&myIntegerName.name, &respval->name));
    UA_DataValue_clear(&resp);
} END_TEST

START_TEST(ReadSingleAttributeDisplayNameWithoutTimestamp) {
    UA_ReadValueId rvi;
    UA_ReadValueId_init(&rvi);
    rvi.nodeId = UA_NODEID_STRING(1, "the.answer");
    rvi.attributeId = UA_ATTRIBUTEID_DISPLAYNAME;

    UA_DataValue resp = UA_Server_read(server, &rvi, UA_TIMESTAMPSTORETURN_NEITHER);

    UA_LocalizedText* respval = (UA_LocalizedText*) resp.value.data;
    const UA_LocalizedText comp = UA_LOCALIZEDTEXT("locale", "the answer");
    UA_VariableNode* compNode = makeCompareSequence();
    ck_assert_uint_eq(0, resp.value.arrayLength);
    ck_assert(&UA_TYPES[UA_TYPES_LOCALIZEDTEXT] == resp.value.type);
    ck_assert(UA_String_equal(&comp.text, &respval->text));
    UA_LocalizedText displayName =
        UA_Session_getNodeDisplayName(NULL, &compNode->head);
    ck_assert(UA_String_equal(&displayName.locale, &respval->locale));
    UA_DataValue_clear(&resp);
    UA_NODESTORE_DELETE(server, (UA_Node*)compNode);
} END_TEST

START_TEST(ReadDisplayNameWithTwoByteLocale) {
    UA_LocaleId *localeIds = (UA_LocaleId*)UA_Array_new(3, &UA_TYPES[UA_TYPES_STRING]);
    ck_assert(localeIds != NULL);
    localeIds[0] = UA_STRING_ALLOC("de");
    localeIds[1] = UA_STRING_ALLOC("fr");
    localeIds[2] = UA_STRING_ALLOC("it");
    server->adminSession.localeIds = localeIds;
    server->adminSession.localeIdsSize = 3;

    UA_LocalizedText germanDisplayName = UA_LOCALIZEDTEXT("de-DE", "die Antwort");
    UA_StatusCode retval = UA_Server_writeDisplayName(
        server, UA_NODEID_STRING(1, "the.answer"), germanDisplayName);
    ck_assert_int_eq(retval, UA_STATUSCODE_GOOD);

    UA_LocalizedText displayName;
    UA_LocalizedText_init(&displayName);
    retval = UA_Server_readDisplayName(server, UA_NODEID_STRING(1, "the.answer"),
                                       &displayName);
    ck_assert_int_eq(retval, UA_STATUSCODE_GOOD);
    ck_assert(UA_String_equal(&displayName.locale, &germanDisplayName.locale));
    ck_assert(UA_String_equal(&displayName.text, &germanDisplayName.text));
    UA_LocalizedText_clear(&displayName);
} END_TEST

START_TEST(ReadSingleAttributeDescriptionWithoutTimestamp) {
    UA_ReadValueId rvi;
    UA_ReadValueId_init(&rvi);
    rvi.nodeId = UA_NODEID_STRING(1, "the.answer");
    rvi.attributeId = UA_ATTRIBUTEID_DESCRIPTION;

    UA_DataValue resp = UA_Server_read(server, &rvi, UA_TIMESTAMPSTORETURN_NEITHER);

    UA_LocalizedText* respval = (UA_LocalizedText*) resp.value.data;
    UA_VariableNode* compNode = makeCompareSequence();
    ck_assert_uint_eq(0, resp.value.arrayLength);
    ck_assert(&UA_TYPES[UA_TYPES_LOCALIZEDTEXT] == resp.value.type);
    UA_LocalizedText description =
        UA_Session_getNodeDescription(NULL, &compNode->head);
    ck_assert(UA_String_equal(&description.locale, &respval->locale));
    ck_assert(UA_String_equal(&description.text, &respval->text));
    UA_DataValue_clear(&resp);
    UA_NODESTORE_DELETE(server, (UA_Node*)compNode);
} END_TEST

START_TEST(ReadSingleAttributeWriteMaskWithoutTimestamp) {
    UA_ReadValueId rvi;
    UA_ReadValueId_init(&rvi);
    rvi.nodeId = UA_NODEID_STRING(1, "the.answer");
    rvi.attributeId = UA_ATTRIBUTEID_WRITEMASK;

    UA_DataValue resp = UA_Server_read(server, &rvi, UA_TIMESTAMPSTORETURN_NEITHER);

    UA_UInt32* respval = (UA_UInt32*) resp.value.data;
    ck_assert_uint_eq(0, resp.value.arrayLength);
    ck_assert(&UA_TYPES[UA_TYPES_UINT32] == resp.value.type);
    ck_assert_int_eq(0,*respval);
    UA_DataValue_clear(&resp);
} END_TEST

START_TEST(ReadSingleAttributeUserWriteMaskWithoutTimestamp) {
    UA_ReadValueId rvi;
    UA_ReadValueId_init(&rvi);
    rvi.nodeId = UA_NODEID_STRING(1, "the.answer");
    rvi.attributeId = UA_ATTRIBUTEID_USERWRITEMASK;

    UA_DataValue resp = UA_Server_read(server, &rvi, UA_TIMESTAMPSTORETURN_NEITHER);

    /* Uncommented since the userwritemask is always 0xffffffff for the local admin user */
    /* UA_UInt32* respval = (UA_UInt32*) resp.value.data; */
    /* ck_assert_uint_eq(0, resp.value.arrayLength); */
    /* ck_assert_ptr_eq(&UA_TYPES[UA_TYPES_UINT32], resp.value.type); */
    /* ck_assert_int_eq(0,*respval); */
    UA_DataValue_clear(&resp);
} END_TEST

START_TEST(ReadSingleAttributeIsAbstractWithoutTimestamp) {
    UA_ReadValueId rvi;
    UA_ReadValueId_init(&rvi);
    rvi.nodeId = UA_NODEID_NUMERIC(0, UA_NS0ID_ORGANIZES);
    rvi.attributeId = UA_ATTRIBUTEID_ISABSTRACT;

    UA_DataValue resp = UA_Server_read(server, &rvi, UA_TIMESTAMPSTORETURN_NEITHER);

    ck_assert_uint_eq(0, resp.value.arrayLength);
    ck_assert(&UA_TYPES[UA_TYPES_BOOLEAN] == resp.value.type);
    ck_assert(*(UA_Boolean* )resp.value.data==false);
    UA_DataValue_clear(&resp);
} END_TEST

START_TEST(ReadSingleAttributeSymmetricWithoutTimestamp) {
    UA_ReadValueId rvi;
    UA_ReadValueId_init(&rvi);
    rvi.nodeId = UA_NODEID_NUMERIC(0, UA_NS0ID_ORGANIZES);
    rvi.attributeId = UA_ATTRIBUTEID_SYMMETRIC;

    UA_DataValue resp = UA_Server_read(server, &rvi, UA_TIMESTAMPSTORETURN_NEITHER);

    ck_assert_uint_eq(0, resp.value.arrayLength);
    ck_assert(&UA_TYPES[UA_TYPES_BOOLEAN] == resp.value.type);
    ck_assert(*(UA_Boolean* )resp.value.data==false);
    UA_DataValue_clear(&resp);
} END_TEST

START_TEST(ReadSingleAttributeInverseNameWithoutTimestamp) {
    UA_ReadValueId rvi;
    UA_ReadValueId_init(&rvi);
    rvi.nodeId = UA_NODEID_NUMERIC(0, UA_NS0ID_ORGANIZES);
    rvi.attributeId = UA_ATTRIBUTEID_INVERSENAME;

    UA_DataValue resp = UA_Server_read(server, &rvi, UA_TIMESTAMPSTORETURN_NEITHER);

    UA_LocalizedText* respval = (UA_LocalizedText*) resp.value.data;
    const UA_LocalizedText comp = UA_LOCALIZEDTEXT("", "OrganizedBy");
    ck_assert_uint_eq(0, resp.value.arrayLength);
    ck_assert(&UA_TYPES[UA_TYPES_LOCALIZEDTEXT] == resp.value.type);
    ck_assert(UA_String_equal(&comp.text, &respval->text));
    ck_assert(UA_String_equal(&comp.locale, &respval->locale));
    UA_DataValue_clear(&resp);
} END_TEST

START_TEST(ReadSingleAttributeContainsNoLoopsWithoutTimestamp) {
    UA_ReadValueId rvi;
    UA_ReadValueId_init(&rvi);
    rvi.nodeId = UA_NODEID_NUMERIC(0, UA_NS0ID_VIEWNODE);
    rvi.attributeId = UA_ATTRIBUTEID_CONTAINSNOLOOPS;

    UA_DataValue resp = UA_Server_read(server, &rvi, UA_TIMESTAMPSTORETURN_NEITHER);

    ck_assert_uint_eq(0, resp.value.arrayLength);
    ck_assert(&UA_TYPES[UA_TYPES_BOOLEAN] == resp.value.type);
    ck_assert(*(UA_Boolean* )resp.value.data==false);
    UA_DataValue_clear(&resp);
} END_TEST

START_TEST(ReadSingleAttributeEventNotifierWithoutTimestamp) {
    UA_ReadValueId rvi;
    UA_ReadValueId_init(&rvi);
    rvi.nodeId = UA_NODEID_NUMERIC(1, 50);
    rvi.attributeId = UA_ATTRIBUTEID_EVENTNOTIFIER;

    UA_DataValue resp = UA_Server_read(server, &rvi, UA_TIMESTAMPSTORETURN_NEITHER);

    ck_assert_int_eq(UA_STATUSCODE_GOOD, resp.status);
    ck_assert_uint_eq(0, resp.value.arrayLength);
    ck_assert(&UA_TYPES[UA_TYPES_BYTE] == resp.value.type);
    ck_assert_int_eq(*(UA_Byte*)resp.value.data, 0);
    UA_DataValue_clear(&resp);
} END_TEST

START_TEST(ReadSingleAttributeDataTypeWithoutTimestamp) {
    UA_ReadValueId rvi;
    UA_ReadValueId_init(&rvi);
    rvi.nodeId = UA_NODEID_STRING(1, "the.answer");
    rvi.attributeId = UA_ATTRIBUTEID_DATATYPE;

    UA_DataValue resp = UA_Server_read(server, &rvi, UA_TIMESTAMPSTORETURN_NEITHER);

    ck_assert_uint_eq(0, resp.value.arrayLength);
    ck_assert_int_eq(UA_STATUSCODE_GOOD, resp.status);
    ck_assert_int_eq(true, resp.hasValue);
    ck_assert(&UA_TYPES[UA_TYPES_NODEID] == resp.value.type);
    UA_NodeId* respval = (UA_NodeId*)resp.value.data;
    ck_assert_int_eq(respval->namespaceIndex,0);
    ck_assert_int_eq(respval->identifier.numeric, UA_NS0ID_BASEDATATYPE);
    UA_DataValue_clear(&resp);
} END_TEST

START_TEST(ReadSingleAttributeValueRankWithoutTimestamp) {
    UA_ReadValueId rvi;
    UA_ReadValueId_init(&rvi);
    rvi.nodeId = UA_NODEID_STRING(1, "the.answer");
    rvi.attributeId = UA_ATTRIBUTEID_VALUERANK;

    UA_DataValue resp = UA_Server_read(server, &rvi, UA_TIMESTAMPSTORETURN_NEITHER);

    ck_assert_uint_eq(0, resp.value.arrayLength);
    ck_assert(&UA_TYPES[UA_TYPES_INT32] == resp.value.type);
    ck_assert_int_eq(-2, *(UA_Int32* )resp.value.data);
    UA_DataValue_clear(&resp);
} END_TEST

START_TEST(ReadSingleAttributeArrayDimensionsWithoutTimestamp) {
    UA_ReadValueId rvi;
    UA_ReadValueId_init(&rvi);
    rvi.nodeId = UA_NODEID_STRING(1, "the.answer");
    rvi.attributeId = UA_ATTRIBUTEID_ARRAYDIMENSIONS;

    UA_DataValue resp = UA_Server_read(server, &rvi, UA_TIMESTAMPSTORETURN_NEITHER);

    ck_assert_uint_eq(0, resp.value.arrayLength);
    ck_assert(&UA_TYPES[UA_TYPES_UINT32] == resp.value.type);
    ck_assert_ptr_eq((UA_Int32*)resp.value.data,0);
    UA_DataValue_clear(&resp);
} END_TEST

START_TEST(ReadSingleAttributeAccessLevelWithoutTimestamp) {
    UA_ReadValueId rvi;
    UA_ReadValueId_init(&rvi);
    rvi.nodeId = UA_NODEID_STRING(1, "the.answer");
    rvi.attributeId = UA_ATTRIBUTEID_ACCESSLEVEL;

    UA_DataValue resp = UA_Server_read(server, &rvi, UA_TIMESTAMPSTORETURN_NEITHER);

    ck_assert_uint_eq(0, resp.value.arrayLength);
    ck_assert(&UA_TYPES[UA_TYPES_BYTE] == resp.value.type);
    // set by default
    ck_assert_int_eq(*(UA_Byte*)resp.value.data, UA_ACCESSLEVELMASK_READ |
                     UA_ACCESSLEVELMASK_STATUSWRITE | UA_ACCESSLEVELMASK_TIMESTAMPWRITE);
    UA_DataValue_clear(&resp);
} END_TEST

START_TEST(ReadSingleAttributeAccessLevelExWithoutTimestamp) {
    UA_ReadValueId rvi;
    UA_ReadValueId_init(&rvi);
    rvi.nodeId = UA_NODEID_STRING(1, "the.answer");
    rvi.attributeId = UA_ATTRIBUTEID_ACCESSLEVELEX;

    UA_DataValue resp = UA_Server_read(server, &rvi, UA_TIMESTAMPSTORETURN_NEITHER);

    ck_assert_uint_eq(0, resp.value.arrayLength);
    ck_assert(&UA_TYPES[UA_TYPES_UINT32] == resp.value.type);
    // set by default
    ck_assert_int_eq(*(UA_Byte*)resp.value.data, UA_ACCESSLEVELMASK_READ |
                     UA_ACCESSLEVELMASK_STATUSWRITE | UA_ACCESSLEVELMASK_TIMESTAMPWRITE);
    UA_DataValue_clear(&resp);
} END_TEST

START_TEST(ReadSingleAttributeUserAccessLevelWithoutTimestamp) {
    UA_ReadValueId rvi;
    UA_ReadValueId_init(&rvi);
    rvi.nodeId = UA_NODEID_STRING(1, "the.answer");
    rvi.attributeId = UA_ATTRIBUTEID_USERACCESSLEVEL;

    UA_DataValue resp = UA_Server_read(server, &rvi, UA_TIMESTAMPSTORETURN_NEITHER);

    /* Uncommented since the accesslevel is always 0xff for the local admin user */
    /* const UA_VariableNode* compNode = */
    /*     (const UA_VariableNode*)UA_NodeStore_getNode(server->nsCtx, &rvi.nodeId); */
    /* ck_assert_uint_eq(0, resp.value.arrayLength); */
    /* ck_assert_ptr_eq(&UA_TYPES[UA_TYPES_BYTE], resp.value.type); */
    /* ck_assert_int_eq(*(UA_Byte*)resp.value.data, compNode->accessLevel & 0xFF); // 0xFF is the default userAccessLevel */
    UA_DataValue_clear(&resp);
} END_TEST

START_TEST(ReadSingleAttributeMinimumSamplingIntervalWithoutTimestamp) {
    UA_ReadValueId rvi;
    UA_ReadValueId_init(&rvi);
    rvi.nodeId = UA_NODEID_STRING(1, "the.answer");
    rvi.attributeId = UA_ATTRIBUTEID_MINIMUMSAMPLINGINTERVAL;

    UA_DataValue resp = UA_Server_read(server, &rvi, UA_TIMESTAMPSTORETURN_NEITHER);

    UA_Double* respval = (UA_Double*) resp.value.data;
    UA_VariableNode *compNode = makeCompareSequence();
    UA_Double comp = (UA_Double) compNode->minimumSamplingInterval;
    ck_assert_uint_eq(0, resp.value.arrayLength);
    ck_assert(&UA_TYPES[UA_TYPES_DOUBLE] == resp.value.type);
    ck_assert(*respval == comp);
    UA_DataValue_clear(&resp);
    UA_NODESTORE_DELETE(server, (UA_Node*)compNode);
} END_TEST

START_TEST(ReadSingleAttributeHistorizingWithoutTimestamp) {
    UA_ReadValueId rvi;
    UA_ReadValueId_init(&rvi);
    rvi.nodeId = UA_NODEID_STRING(1, "the.answer");
    rvi.attributeId = UA_ATTRIBUTEID_HISTORIZING;

    UA_DataValue resp = UA_Server_read(server, &rvi, UA_TIMESTAMPSTORETURN_NEITHER);

    ck_assert_uint_eq(0, resp.value.arrayLength);
    ck_assert(&UA_TYPES[UA_TYPES_BOOLEAN] == resp.value.type);
    ck_assert(*(UA_Boolean*)resp.value.data==false);
    UA_DataValue_clear(&resp);
} END_TEST

START_TEST(ReadSingleAttributeExecutableWithoutTimestamp) {
    UA_ReadValueId rvi;
    UA_ReadValueId_init(&rvi);
    rvi.nodeId = UA_NODEID_NUMERIC(1, UA_NS0ID_METHODNODE);
    rvi.attributeId = UA_ATTRIBUTEID_EXECUTABLE;

    UA_DataValue resp = UA_Server_read(server, &rvi, UA_TIMESTAMPSTORETURN_NEITHER);

    ck_assert_int_eq(true, resp.hasValue);
    ck_assert_uint_eq(0, resp.value.arrayLength);
    ck_assert(&UA_TYPES[UA_TYPES_BOOLEAN] == resp.value.type);
    ck_assert(*(UA_Boolean*)resp.value.data==true);
    UA_DataValue_clear(&resp);
} END_TEST

START_TEST(ReadSingleAttributeUserExecutableWithoutTimestamp) {
    UA_ReadValueId rvi;
    UA_ReadValueId_init(&rvi);
    rvi.nodeId = UA_NODEID_NUMERIC(1, UA_NS0ID_METHODNODE);
    rvi.attributeId = UA_ATTRIBUTEID_USEREXECUTABLE;

    UA_DataValue resp = UA_Server_read(server, &rvi, UA_TIMESTAMPSTORETURN_NEITHER);

    /* Uncommented since userexecutable is always true for the local admin user */
    /* ck_assert_uint_eq(0, resp.value.arrayLength); */
    /* ck_assert_ptr_eq(&UA_TYPES[UA_TYPES_BOOLEAN], resp.value.type); */
    /* ck_assert(*(UA_Boolean*)resp.value.data==false); */
    UA_DataValue_clear(&resp);
} END_TEST

START_TEST(ReadSingleDataSourceAttributeValueWithoutTimestamp) {
    UA_ReadValueId rvi;
    UA_ReadValueId_init(&rvi);
    rvi.nodeId = UA_NODEID_STRING(1, "cpu.temperature");
    rvi.attributeId = UA_ATTRIBUTEID_VALUE;

    UA_DataValue resp = UA_Server_read(server, &rvi, UA_TIMESTAMPSTORETURN_NEITHER);

    ck_assert_int_eq(UA_STATUSCODE_GOOD, resp.status);
    UA_DataValue_clear(&resp);
} END_TEST

START_TEST(ReadSingleDataSourceAttributeDataTypeWithoutTimestamp) {
    UA_ReadValueId rvi;
    UA_ReadValueId_init(&rvi);
    rvi.nodeId = UA_NODEID_STRING(1, "cpu.temperature");
    rvi.attributeId = UA_ATTRIBUTEID_DATATYPE;

    UA_DataValue resp = UA_Server_read(server, &rvi, UA_TIMESTAMPSTORETURN_NEITHER);

    ck_assert_int_eq(UA_STATUSCODE_GOOD, resp.status);
    ck_assert_int_eq(resp.hasServerTimestamp, false);
    UA_DataValue_clear(&resp);
} END_TEST

START_TEST(ReadSingleDataSourceAttributeArrayDimensionsWithoutTimestamp) {
    UA_ReadValueId rvi;
    UA_ReadValueId_init(&rvi);
    rvi.nodeId = UA_NODEID_STRING(1, "cpu.temperature");
    rvi.attributeId = UA_ATTRIBUTEID_ARRAYDIMENSIONS;

    UA_DataValue resp = UA_Server_read(server, &rvi, UA_TIMESTAMPSTORETURN_NEITHER);

    ck_assert_int_eq(UA_STATUSCODE_GOOD, resp.status);
    UA_DataValue_clear(&resp);
} END_TEST

START_TEST(ReadSingleAttributeServerTimestampOnError) {
    UA_ReadValueId rvi;
    UA_ReadValueId_init(&rvi);
    rvi.nodeId = UA_NODEID_STRING(1, "the.answer");
    rvi.attributeId = UA_ATTRIBUTEID_NODEID;
    rvi.indexRange = UA_STRING("0:1");

    UA_DataValue resp = UA_Server_read(server, &rvi, UA_TIMESTAMPSTORETURN_BOTH);
    ck_assert_int_eq(UA_STATUSCODE_BADINDEXRANGENODATA, resp.status);
    ck_assert(resp.hasServerTimestamp);
    UA_DataValue_clear(&resp);

    UA_ReadValueId_init(&rvi);
    rvi.nodeId = UA_NODEID_STRING(1, "the.answer");
    rvi.attributeId = UA_ATTRIBUTEID_VALUE;
    rvi.dataEncoding.name = UA_STRING("invalid");

    resp = UA_Server_read(server, &rvi, UA_TIMESTAMPSTORETURN_BOTH);
    ck_assert_int_eq(UA_STATUSCODE_BADDATAENCODINGINVALID, resp.status);
    ck_assert(resp.hasServerTimestamp);
    UA_DataValue_clear(&resp);
} END_TEST

START_TEST(ReadSingleAttributeSourceTimestampOnValueError) {
    UA_ReadValueId rvi;
    UA_ReadValueId_init(&rvi);
    rvi.nodeId = UA_NODEID_STRING(1, "the.answer");
    rvi.attributeId = UA_ATTRIBUTEID_VALUE;
    rvi.dataEncoding.name = UA_STRING("invalid");

    UA_DataValue resp = UA_Server_read(server, &rvi, UA_TIMESTAMPSTORETURN_BOTH);
    ck_assert_int_eq(UA_STATUSCODE_BADDATAENCODINGINVALID, resp.status);
    ck_assert(resp.hasSourceTimestamp);
    UA_DataValue_clear(&resp);
} END_TEST

START_TEST(ReadSingleAttributeDataTypeDefinitionWithoutTimestamp) {
    UA_ReadValueId rvi;
    UA_ReadValueId_init(&rvi);
    rvi.nodeId = UA_NODEID_NUMERIC(0, UA_NS0ID_ARGUMENT);
    rvi.attributeId = UA_ATTRIBUTEID_DATATYPEDEFINITION;

    UA_DataValue resp = UA_Server_read(server, &rvi, UA_TIMESTAMPSTORETURN_NEITHER);


#ifdef UA_ENABLE_TYPEDESCRIPTION
    ck_assert_int_eq(UA_STATUSCODE_GOOD, resp.status);
    ck_assert(resp.value.type == &UA_TYPES[UA_TYPES_STRUCTUREDEFINITION]);
    UA_StructureDefinition *def = (UA_StructureDefinition*)resp.value.data;
    ck_assert_uint_eq(def->fieldsSize, 5);
#else
    ck_assert_int_eq(UA_STATUSCODE_BADATTRIBUTEIDINVALID, resp.status);
#endif
    UA_DataValue_clear(&resp);
} END_TEST

START_TEST(ReadSingleAttributeDataTypeDefinitionForSimpleType) {
    UA_ReadValueId rvi;
    UA_ReadValueId_init(&rvi);
    rvi.nodeId = UA_NODEID_NUMERIC(0, UA_NS0ID_INT32);
    rvi.attributeId = UA_ATTRIBUTEID_DATATYPEDEFINITION;

    UA_DataValue resp =
        UA_Server_read(server, &rvi, UA_TIMESTAMPSTORETURN_NEITHER);
    ck_assert_int_eq(UA_STATUSCODE_BADATTRIBUTEIDINVALID, resp.status);
    UA_DataValue_clear(&resp);
} END_TEST

#ifdef UA_ENABLE_TYPEDESCRIPTION
START_TEST(ReadStructureDataTypeDefinitionOwnsTransferredContent) {
    UA_ReadValueId rvi;
    UA_ReadValueId_init(&rvi);
    rvi.nodeId = UA_NODEID_NUMERIC(0, UA_NS0ID_ARGUMENT);
    rvi.attributeId = UA_ATTRIBUTEID_DATATYPEDEFINITION;

    UA_DataValue resp =
        UA_Server_read(server, &rvi, UA_TIMESTAMPSTORETURN_NEITHER);
    ck_assert_uint_eq(resp.status, UA_STATUSCODE_GOOD);
    ck_assert(resp.hasValue);
    ck_assert_ptr_eq(resp.value.type, &UA_TYPES[UA_TYPES_STRUCTUREDEFINITION]);

    UA_DataValue copy;
    UA_DataValue_init(&copy);
    ck_assert_uint_eq(UA_DataValue_copy(&resp, &copy), UA_STATUSCODE_GOOD);
    UA_DataValue_clear(&resp);

    ck_assert(copy.hasValue);
    ck_assert_ptr_eq(copy.value.type, &UA_TYPES[UA_TYPES_STRUCTUREDEFINITION]);
    UA_StructureDefinition *def = (UA_StructureDefinition*)copy.value.data;
    ck_assert_ptr_ne(def, NULL);
    ck_assert_uint_eq(def->fieldsSize, 5);
    ck_assert_ptr_ne(def->fields, NULL);
    UA_DataValue_clear(&copy);
} END_TEST

START_TEST(ReadStructureDataTypeDefinitionBaseDataType) {
    /* The BaseDataType is the direct supertype (Part 3 v1.05, 8.48) */
    UA_ReadValueId rvi;
    UA_ReadValueId_init(&rvi);
    rvi.nodeId = UA_NODEID_NUMERIC(0, UA_NS0ID_ARGUMENT);
    rvi.attributeId = UA_ATTRIBUTEID_DATATYPEDEFINITION;

    UA_DataValue resp =
        UA_Server_read(server, &rvi, UA_TIMESTAMPSTORETURN_NEITHER);
    ck_assert_uint_eq(resp.status, UA_STATUSCODE_GOOD);
    ck_assert_ptr_eq(resp.value.type, &UA_TYPES[UA_TYPES_STRUCTUREDEFINITION]);
    UA_StructureDefinition *def = (UA_StructureDefinition*)resp.value.data;
    UA_NodeId structure = UA_NODEID_NUMERIC(0, UA_NS0ID_STRUCTURE);
    ck_assert(UA_NodeId_equal(&def->baseDataType, &structure));
    UA_DataValue_clear(&resp);

#ifdef UA_GENERATED_NAMESPACE_ZERO_FULL
    /* UserNameIdentityToken is a subtype of UserIdentityToken */
    rvi.nodeId = UA_NODEID_NUMERIC(0, UA_NS0ID_USERNAMEIDENTITYTOKEN);
    resp = UA_Server_read(server, &rvi, UA_TIMESTAMPSTORETURN_NEITHER);
    ck_assert_uint_eq(resp.status, UA_STATUSCODE_GOOD);
    ck_assert_ptr_eq(resp.value.type, &UA_TYPES[UA_TYPES_STRUCTUREDEFINITION]);
    def = (UA_StructureDefinition*)resp.value.data;
    UA_NodeId userIdentityToken = UA_NODEID_NUMERIC(0, UA_NS0ID_USERIDENTITYTOKEN);
    ck_assert(UA_NodeId_equal(&def->baseDataType, &userIdentityToken));
    UA_DataValue_clear(&resp);
#endif
} END_TEST

START_TEST(ReadEnumDataTypeDefinitionOwnsTransferredContent) {
    UA_ReadValueId rvi;
    UA_ReadValueId_init(&rvi);
    rvi.nodeId = UA_TYPES[UA_TYPES_MESSAGESECURITYMODE].typeId;
    rvi.attributeId = UA_ATTRIBUTEID_DATATYPEDEFINITION;

    UA_DataValue resp =
        UA_Server_read(server, &rvi, UA_TIMESTAMPSTORETURN_NEITHER);
    ck_assert_uint_eq(resp.status, UA_STATUSCODE_GOOD);
    ck_assert(resp.hasValue);
    ck_assert_ptr_eq(resp.value.type, &UA_TYPES[UA_TYPES_ENUMDEFINITION]);

    UA_DataValue copy;
    UA_DataValue_init(&copy);
    ck_assert_uint_eq(UA_DataValue_copy(&resp, &copy), UA_STATUSCODE_GOOD);
    UA_DataValue_clear(&resp);

    ck_assert(copy.hasValue);
    ck_assert_ptr_eq(copy.value.type, &UA_TYPES[UA_TYPES_ENUMDEFINITION]);
    UA_EnumDefinition *def = (UA_EnumDefinition*)copy.value.data;
    ck_assert_ptr_ne(def, NULL);
    ck_assert_uint_gt(def->fieldsSize, 0);
    ck_assert_ptr_ne(def->fields, NULL);
    UA_DataValue_clear(&copy);
} END_TEST
#endif

START_TEST(ReadSingleAttributeOutOfRange) {
    static const UA_UInt32 attributeIds[] = {28, 0x80000000u, 0xffffffffu};
    UA_ReadValueId rvi;
    UA_ReadValueId_init(&rvi);
    rvi.nodeId = UA_NODEID_NUMERIC(0, UA_NS0ID_SERVER);
    rvi.attributeId = attributeIds[_i];

    UA_DataValue resp = UA_Server_read(server, &rvi,
                                       UA_TIMESTAMPSTORETURN_NEITHER);
    ck_assert(resp.hasStatus);
    ck_assert_uint_eq(resp.status, UA_STATUSCODE_BADATTRIBUTEIDINVALID);
    UA_DataValue_clear(&resp);
} END_TEST

static UA_DataValue staticVal;
static UA_DataValue *staticValPtr;

START_TEST(ReadSingleAttributeValueWithExternalSource) {
    UA_DataValue_init(&staticVal);
    UA_UInt32 v = 42;
    UA_Variant_setScalar(&staticVal.value, &v, &UA_TYPES[UA_TYPES_UINT32]);
    staticVal.hasValue = true;
    staticValPtr = &staticVal;

    UA_StatusCode res =
        UA_Server_setVariableNode_externalValueSource(server,
                                                      UA_NODEID_STRING(1, "the.answer"),
                                                      &staticValPtr, NULL);
    ck_assert_int_eq(res, UA_STATUSCODE_GOOD);

    UA_ReadValueId rvi;
    UA_ReadValueId_init(&rvi);
    rvi.nodeId = UA_NODEID_STRING(1, "the.answer");
    rvi.attributeId = UA_ATTRIBUTEID_VALUE;

    UA_DataValue resp = UA_Server_read(server, &rvi, UA_TIMESTAMPSTORETURN_NEITHER);

    ck_assert(UA_DataValue_equal(&staticVal, &resp));
    UA_DataValue_clear(&resp);
} END_TEST

/* Tests for writeValue method */

START_TEST(WriteSingleAttributeNodeId) {
    UA_WriteValue wValue;
    UA_WriteValue_init(&wValue);
    UA_NodeId id;
    UA_NodeId_init(&id);
    wValue.nodeId = UA_NODEID_STRING(1, "the.answer");
    wValue.attributeId = UA_ATTRIBUTEID_NODEID;
    wValue.value.hasValue = true;
    UA_Variant_setScalar(&wValue.value.value, &id, &UA_TYPES[UA_TYPES_NODEID]);
    UA_StatusCode retval = UA_Server_write(server, &wValue);
    ck_assert_int_eq(retval, UA_STATUSCODE_BADWRITENOTSUPPORTED);
} END_TEST

START_TEST(WriteSingleAttributeNodeclass) {
    UA_WriteValue wValue;
    UA_WriteValue_init(&wValue);
    wValue.nodeId = UA_NODEID_STRING(1, "the.answer");
    UA_NodeClass nc;
    UA_NodeClass_init(&nc);
    wValue.attributeId = UA_ATTRIBUTEID_NODECLASS;
    wValue.value.hasValue = true;
    UA_Variant_setScalar(&wValue.value.value, &nc, &UA_TYPES[UA_TYPES_NODECLASS]);
    UA_StatusCode retval = UA_Server_write(server, &wValue);
    ck_assert_int_eq(retval, UA_STATUSCODE_BADWRITENOTSUPPORTED);
} END_TEST

START_TEST(WriteSingleAttributeBrowseName) {
    UA_WriteValue wValue;
    UA_WriteValue_init(&wValue);
    UA_QualifiedName testValue = UA_QUALIFIEDNAME(1, "the.answer");
    UA_Variant_setScalar(&wValue.value.value, &testValue, &UA_TYPES[UA_TYPES_QUALIFIEDNAME]);
    wValue.nodeId = UA_NODEID_STRING(1, "the.answer");
    wValue.attributeId = UA_ATTRIBUTEID_BROWSENAME;
    wValue.value.hasValue = true;
    UA_StatusCode retval = UA_Server_write(server, &wValue);
    ck_assert_int_eq(retval, UA_STATUSCODE_BADWRITENOTSUPPORTED);
} END_TEST

START_TEST(WriteSingleAttributeDisplayName) {
    /* Write a new locale. The server continues to respond with the old locale. */
    UA_WriteValue wValue;
    UA_WriteValue_init(&wValue);
    UA_LocalizedText testValue = UA_LOCALIZEDTEXT("en-EN", "the.answer.123");
    UA_Variant_setScalar(&wValue.value.value, &testValue, &UA_TYPES[UA_TYPES_LOCALIZEDTEXT]);
    wValue.value.hasValue = true;
    wValue.nodeId = UA_NODEID_STRING(1, "the.answer");
    wValue.attributeId = UA_ATTRIBUTEID_DISPLAYNAME;
    UA_StatusCode retval = UA_Server_write(server, &wValue);
    ck_assert_int_eq(retval, UA_STATUSCODE_GOOD);

    /* Read back the display name and compare. We continue to receive the original locale. */
    UA_ReadValueId rvi;
    UA_ReadValueId_init(&rvi);
    rvi.nodeId = UA_NODEID_STRING(1, "the.answer");
    rvi.attributeId = UA_ATTRIBUTEID_DISPLAYNAME;
    UA_DataValue resp = UA_Server_read(server, &rvi, UA_TIMESTAMPSTORETURN_NEITHER);
    ck_assert(UA_Variant_hasScalarType(&resp.value, &UA_TYPES[UA_TYPES_LOCALIZEDTEXT]));
    ck_assert(UA_order(&testValue, resp.value.data, &UA_TYPES[UA_TYPES_LOCALIZEDTEXT]) != UA_ORDER_EQ);
    UA_DataValue_clear(&resp);

    /* Update the original locale. The server continues to respond with the old locale. */
    UA_WriteValue_init(&wValue);
    testValue = UA_LOCALIZEDTEXT("locale", "the.answer.123");
    UA_Variant_setScalar(&wValue.value.value, &testValue, &UA_TYPES[UA_TYPES_LOCALIZEDTEXT]);
    wValue.value.hasValue = true;
    wValue.nodeId = UA_NODEID_STRING(1, "the.answer");
    wValue.attributeId = UA_ATTRIBUTEID_DISPLAYNAME;
    retval = UA_Server_write(server, &wValue);
    ck_assert_int_eq(retval, UA_STATUSCODE_GOOD);

    /* Read back the new display name and compare */
    UA_ReadValueId_init(&rvi);
    rvi.nodeId = UA_NODEID_STRING(1, "the.answer");
    rvi.attributeId = UA_ATTRIBUTEID_DISPLAYNAME;
    resp = UA_Server_read(server, &rvi, UA_TIMESTAMPSTORETURN_NEITHER);
    ck_assert(UA_Variant_hasScalarType(&resp.value, &UA_TYPES[UA_TYPES_LOCALIZEDTEXT]));
    ck_assert(UA_order(&testValue, resp.value.data, &UA_TYPES[UA_TYPES_LOCALIZEDTEXT]) == UA_ORDER_EQ);
    UA_DataValue_clear(&resp);
} END_TEST

START_TEST(WriteSingleAttributeDescription) {
    UA_WriteValue wValue;
    UA_WriteValue_init(&wValue);
    UA_LocalizedText testValue = UA_LOCALIZEDTEXT("en-EN", "the.answer");
    UA_Variant_setScalar(&wValue.value.value, &testValue, &UA_TYPES[UA_TYPES_LOCALIZEDTEXT]);
    wValue.value.hasValue = true;
    wValue.nodeId = UA_NODEID_STRING(1, "the.answer");
    wValue.nodeId = UA_NODEID_STRING(1, "the.answer");
    wValue.attributeId = UA_ATTRIBUTEID_DESCRIPTION;
    wValue.value.hasValue = true;
    UA_StatusCode retval = UA_Server_write(server, &wValue);
    ck_assert_int_eq(retval, UA_STATUSCODE_GOOD);
} END_TEST

START_TEST(WriteSingleAttributeWriteMask) {
    UA_WriteValue wValue;
    UA_WriteValue_init(&wValue);
    UA_Int32 testValue = 0;
    UA_Variant_setScalar(&wValue.value.value, &testValue, &UA_TYPES[UA_TYPES_UINT32]);
    wValue.nodeId = UA_NODEID_STRING(1, "the.answer");
    wValue.nodeId = UA_NODEID_STRING(1, "the.answer");
    wValue.attributeId = UA_ATTRIBUTEID_WRITEMASK;
    wValue.value.hasValue = true;
    UA_StatusCode retval = UA_Server_write(server, &wValue);
    ck_assert_int_eq(retval, UA_STATUSCODE_GOOD);
} END_TEST

START_TEST(WriteSingleAttributeIsAbstract) {
    UA_WriteValue wValue;
    UA_WriteValue_init(&wValue);
    UA_Boolean testValue = true;
    UA_Variant_setScalar(&wValue.value.value, &testValue, &UA_TYPES[UA_TYPES_BOOLEAN]);
    wValue.nodeId = UA_NODEID_STRING(1, "the.answer");
    wValue.attributeId = UA_ATTRIBUTEID_ISABSTRACT;
    wValue.value.hasValue = true;
    UA_StatusCode retval = UA_Server_write(server, &wValue);
    ck_assert_int_eq(retval, UA_STATUSCODE_BADATTRIBUTEIDINVALID);
} END_TEST

START_TEST(WriteSingleAttributeSymmetric) {
    UA_WriteValue wValue;
    UA_WriteValue_init(&wValue);
    UA_Boolean testValue = true;
    UA_Variant_setScalar(&wValue.value.value, &testValue, &UA_TYPES[UA_TYPES_BOOLEAN]);
    wValue.nodeId = UA_NODEID_STRING(1, "the.answer");
    wValue.attributeId = UA_ATTRIBUTEID_SYMMETRIC;
    wValue.value.hasValue = true;
    UA_StatusCode retval = UA_Server_write(server, &wValue);
    ck_assert_int_eq(retval, UA_STATUSCODE_BADATTRIBUTEIDINVALID);
} END_TEST

START_TEST(WriteSingleAttributeInverseName) {
    UA_WriteValue wValue;
    UA_WriteValue_init(&wValue);
    UA_LocalizedText testValue = UA_LOCALIZEDTEXT("en-US", "not.the.answer");
    UA_Variant_setScalar(&wValue.value.value, &testValue, &UA_TYPES[UA_TYPES_LOCALIZEDTEXT]);
    wValue.nodeId = UA_NODEID_STRING(1, "the.answer");
    wValue.attributeId = UA_ATTRIBUTEID_INVERSENAME;
    wValue.value.hasValue = true;
    UA_StatusCode retval = UA_Server_write(server, &wValue);
    ck_assert_int_eq(retval, UA_STATUSCODE_BADATTRIBUTEIDINVALID);
} END_TEST

START_TEST(WriteSingleAttributeContainsNoLoops) {
    UA_WriteValue wValue;
    UA_WriteValue_init(&wValue);
    UA_Boolean testValue = true;
    UA_Variant_setScalar(&wValue.value.value, &testValue, &UA_TYPES[UA_TYPES_BOOLEAN]);
    wValue.nodeId = UA_NODEID_STRING(1, "the.answer");
    wValue.attributeId = UA_ATTRIBUTEID_CONTAINSNOLOOPS;
    wValue.value.hasValue = true;
    UA_StatusCode retval = UA_Server_write(server, &wValue);
    ck_assert_int_eq(retval, UA_STATUSCODE_BADATTRIBUTEIDINVALID);
} END_TEST

START_TEST(WriteSingleAttributeEventNotifier) {
    UA_WriteValue wValue;
    UA_WriteValue_init(&wValue);
    UA_Byte testValue = 0;
    UA_Variant_setScalar(&wValue.value.value, &testValue, &UA_TYPES[UA_TYPES_BYTE]);
    wValue.nodeId = UA_NODEID_STRING(1, "the.answer");
    wValue.attributeId = UA_ATTRIBUTEID_EVENTNOTIFIER;
    wValue.value.hasValue = true;
    UA_StatusCode retval = UA_Server_write(server, &wValue);
    ck_assert_int_eq(retval, UA_STATUSCODE_BADATTRIBUTEIDINVALID);
} END_TEST

START_TEST(WriteSingleAttributeValue) {
    UA_WriteValue wValue;
    UA_WriteValue_init(&wValue);
    UA_Int32 myInteger = 20;
    UA_Variant_setScalar(&wValue.value.value, &myInteger, &UA_TYPES[UA_TYPES_INT32]);
    wValue.value.hasValue = true;
    wValue.value.hasSourceTimestamp = true;
    wValue.value.sourceTimestamp = 1337;
    wValue.nodeId = UA_NODEID_STRING(1, "the.answer");
    wValue.attributeId = UA_ATTRIBUTEID_VALUE;
    UA_StatusCode retval = UA_Server_write(server, &wValue);
    ck_assert_int_eq(retval, UA_STATUSCODE_GOOD);

    UA_ReadValueId rvi;
    UA_ReadValueId_init(&rvi);
    rvi.nodeId = UA_NODEID_STRING(1, "the.answer");
    rvi.attributeId = UA_ATTRIBUTEID_VALUE;
    UA_DataValue resp = UA_Server_read(server, &rvi, UA_TIMESTAMPSTORETURN_BOTH);

    ck_assert_int_eq(retval, UA_STATUSCODE_GOOD);
    ck_assert(resp.hasValue);
    ck_assert(resp.hasSourceTimestamp);
    ck_assert_int_eq(resp.sourceTimestamp, 1337);
    ck_assert_int_eq(20, *(UA_Int32*)resp.value.data);
    UA_DataValue_clear(&resp);
} END_TEST

/* The ServerTimestamp during a Write Request shall be ignored. Instead the
 * server uses its own current time. */
START_TEST(WriteSingleAttributeValueWithServerTimestamp) {
    UA_fakeSleep(5000);

    UA_WriteValue wValue;
    UA_WriteValue_init(&wValue);
    UA_Int32 myInteger = 20;
    UA_Variant_setScalar(&wValue.value.value, &myInteger, &UA_TYPES[UA_TYPES_INT32]);
    wValue.value.hasValue = true;
    wValue.nodeId = UA_NODEID_STRING(1, "the.answer");
    wValue.attributeId = UA_ATTRIBUTEID_VALUE;
    wValue.value.hasServerTimestamp = true;
    wValue.value.serverTimestamp = 1337;
    UA_StatusCode retval = UA_Server_write(server, &wValue);
    ck_assert_int_eq(retval, UA_STATUSCODE_GOOD);

    UA_ReadValueId rvi;
    UA_ReadValueId_init(&rvi);
    rvi.nodeId = UA_NODEID_STRING(1, "the.answer");
    rvi.attributeId = UA_ATTRIBUTEID_VALUE;
    UA_DataValue resp = UA_Server_read(server, &rvi, UA_TIMESTAMPSTORETURN_SERVER);

    ck_assert_int_eq(retval, UA_STATUSCODE_GOOD);
    ck_assert(resp.hasValue);
    ck_assert_int_eq(20, *(UA_Int32*)resp.value.data);
    ck_assert(resp.hasServerTimestamp);
    //ck_assert_int_eq(resp.serverTimestamp, UA_DateTime_now());
    UA_DataValue_clear(&resp);
} END_TEST

START_TEST(WriteSingleAttributeValueEnum) {
    UA_WriteValue wValue;
    UA_WriteValue_init(&wValue);
    UA_Int32 myInteger = 4;
    UA_Variant_setScalar(&wValue.value.value, &myInteger, &UA_TYPES[UA_TYPES_INT32]);
    wValue.value.hasValue = true;
    wValue.nodeId = UA_NODEID_STRING(1, "the.enum.answer");
    wValue.attributeId = UA_ATTRIBUTEID_VALUE;
    UA_StatusCode retval = UA_Server_write(server, &wValue);
    ck_assert_int_eq(retval, UA_STATUSCODE_GOOD);

    UA_Variant_setScalar(&wValue.value.value, &myInteger, &UA_TYPES[UA_TYPES_MESSAGESECURITYMODE]);
    retval = UA_Server_write(server, &wValue);
    ck_assert_int_eq(retval, UA_STATUSCODE_GOOD);

    UA_ReadValueId rvi;
    UA_ReadValueId_init(&rvi);
    rvi.nodeId = UA_NODEID_STRING(1, "the.enum.answer");
    rvi.attributeId = UA_ATTRIBUTEID_VALUE;
    UA_DataValue resp = UA_Server_read(server, &rvi, UA_TIMESTAMPSTORETURN_NEITHER);

    ck_assert_int_eq(retval, UA_STATUSCODE_GOOD);
    ck_assert(resp.hasValue);
    ck_assert_int_eq(4, *(UA_Int32*)resp.value.data);
    UA_DataValue_clear(&resp);
} END_TEST

/* Writing a ByteString into a byte array */
START_TEST(WriteSingleAttributeStringToByteArray) {
    UA_WriteValue wValue;
    UA_WriteValue_init(&wValue);

    UA_VariableAttributes vattr = UA_VariableAttributes_default;
    UA_Byte testArray[4] = {1,2,3,4};
    UA_UInt32 testArrayDims[1] = {4};
    UA_Variant_setArray(&vattr.value, testArray, 4, &UA_TYPES[UA_TYPES_BYTE]);
    vattr.value.arrayDimensions = testArrayDims;
    vattr.value.arrayDimensionsSize = 1;
    vattr.description = UA_LOCALIZEDTEXT("locale","test array");
    vattr.displayName = UA_LOCALIZEDTEXT("locale","test array");
    vattr.valueRank = UA_VALUERANK_ONE_DIMENSION;
    vattr.arrayDimensions = testArrayDims;
    vattr.arrayDimensionsSize = 1;
    vattr.dataType = UA_TYPES[UA_TYPES_BYTE].typeId;
    UA_QualifiedName arrayName = UA_QUALIFIEDNAME(1, "test array");
    UA_NodeId arrayNodeId = UA_NODEID_STRING(1, "test.array");
    UA_NodeId parentNodeId = UA_NODEID_NUMERIC(0, UA_NS0ID_OBJECTSFOLDER);
    UA_NodeId parentReferenceNodeId = UA_NODEID_NUMERIC(0, UA_NS0ID_ORGANIZES);
    UA_StatusCode retval =
        UA_Server_addVariableNode(server, arrayNodeId, parentNodeId,
                                  parentReferenceNodeId, arrayName,
                                  UA_NODEID_NUMERIC(0, UA_NS0ID_BASEDATAVARIABLETYPE),
                                  vattr, NULL, NULL);
    ck_assert_int_eq(retval, UA_STATUSCODE_GOOD);

    UA_String testString = UA_STRING("open");
    UA_Variant_setScalar(&wValue.value.value, &testString, &UA_TYPES[UA_TYPES_BYTESTRING]);
    wValue.value.hasValue = true;
    wValue.nodeId = UA_NODEID_STRING(1, "test.array");
    wValue.attributeId = UA_ATTRIBUTEID_VALUE;
    retval = UA_Server_write(server, &wValue);
    ck_assert_int_eq(retval, UA_STATUSCODE_GOOD);

    UA_ReadValueId rvi;
    UA_ReadValueId_init(&rvi);
    rvi.nodeId = UA_NODEID_STRING(1, "test.array");
    rvi.attributeId = UA_ATTRIBUTEID_VALUE;
    UA_DataValue resp = UA_Server_read(server, &rvi, UA_TIMESTAMPSTORETURN_NEITHER);
    ck_assert_int_eq(resp.status, UA_STATUSCODE_GOOD);
    ck_assert(resp.hasValue);
    ck_assert(UA_Variant_hasArrayType(&resp.value, &UA_TYPES[UA_TYPES_BYTE]));

    UA_Byte *arr = (UA_Byte*)resp.value.data;
    arr[0] = 'o';
    arr[1] = 'p';

    UA_DataValue_clear(&resp);
} END_TEST

START_TEST(WriteSingleAttributeValueRangeFromScalar) {
    UA_WriteValue wValue;
    UA_WriteValue_init(&wValue);
    UA_Int32 myInteger = 20;
    UA_Variant_setScalar(&wValue.value.value, &myInteger, &UA_TYPES[UA_TYPES_INT32]);
    wValue.value.hasValue = true;
    wValue.nodeId = UA_NODEID_STRING(1, "myarray");
    wValue.indexRange = UA_STRING("0,0");
    wValue.attributeId = UA_ATTRIBUTEID_VALUE;
    UA_StatusCode retval = UA_Server_write(server, &wValue);
    ck_assert_int_eq(retval, UA_STATUSCODE_GOOD);
} END_TEST

START_TEST(WriteSingleAttributeValueRangeFromArray) {
    UA_WriteValue wValue;
    UA_WriteValue_init(&wValue);
    UA_Int32 myInteger = 20;
    UA_Variant_setArray(&wValue.value.value, &myInteger, 1, &UA_TYPES[UA_TYPES_INT32]);
    wValue.value.hasValue = true;
    wValue.nodeId = UA_NODEID_STRING(1, "myarray");
    wValue.indexRange = UA_STRING("0,0");
    wValue.attributeId = UA_ATTRIBUTEID_VALUE;
    UA_StatusCode retval = UA_Server_write(server, &wValue);
    ck_assert_int_eq(retval, UA_STATUSCODE_GOOD);
} END_TEST

START_TEST(WriteSingleAttributeValueRangeExceedsArray) {
    /* The range is reduced to 0:2,0:1 (3x3 array), so 12 elements don't fit */
    UA_Int32 values[12] = {0};
    UA_WriteValue wValue;
    UA_WriteValue_init(&wValue);
    UA_Variant_setArray(&wValue.value.value, values, 12, &UA_TYPES[UA_TYPES_INT32]);
    wValue.value.hasValue = true;
    wValue.nodeId = UA_NODEID_STRING(1, "myarray");
    wValue.indexRange = UA_STRING("0:5,0:1");
    wValue.attributeId = UA_ATTRIBUTEID_VALUE;
    UA_StatusCode retval = UA_Server_write(server, &wValue);
    ck_assert_int_eq(retval, UA_STATUSCODE_BADINDEXRANGEINVALID);
} END_TEST

START_TEST(WriteSingleAttributeDataType) {
    UA_WriteValue wValue;
    UA_WriteValue_init(&wValue);
    UA_NodeId typeId;
    UA_NodeId_init(&typeId);
    wValue.nodeId = UA_NODEID_STRING(1, "the.answer");
    wValue.attributeId = UA_ATTRIBUTEID_DATATYPE;
    wValue.value.hasValue = true;
    UA_Variant_setScalar(&wValue.value.value, &typeId, &UA_TYPES[UA_TYPES_NODEID]);
    UA_StatusCode retval = UA_Server_write(server, &wValue);
    ck_assert_int_eq(retval, UA_STATUSCODE_BADTYPEMISMATCH);
} END_TEST

START_TEST(WriteSingleAttributeValueRank) {
    UA_WriteValue wValue;
    UA_WriteValue_init(&wValue);
    UA_Int32 testValue = -1;
    UA_Variant_setScalar(&wValue.value.value, &testValue, &UA_TYPES[UA_TYPES_INT32]);
    wValue.nodeId = UA_NODEID_STRING(1, "the.answer");
    wValue.attributeId = UA_ATTRIBUTEID_VALUERANK;
    wValue.value.hasValue = true;
    UA_StatusCode retval = UA_Server_write(server, &wValue);
    // Returns attributeInvalid, since variant/value may be writable
    ck_assert_int_eq(retval, UA_STATUSCODE_GOOD);
} END_TEST

START_TEST(WriteSingleAttributeValueRankRejectsUndefined) {
    /* A ValueRank below ScalarOrOneDimension (-3) is not defined by Part 3
     * (5.6.5). writeValueRank() applies the new ValueRank without calling
     * compatibleValueRankArrayDimensions() when the Variable has no value and
     * no ArrayDimensions. A VariableType with ValueRank = ANY (-2) accepts
     * every value in compatibleValueRanks(), so the undefined -4 and -5 were
     * stored on the "no value" fast path. */
    UA_VariableTypeAttributes vtAttr = UA_VariableTypeAttributes_default;
    vtAttr.displayName = UA_LOCALIZEDTEXT("en-US", "any rank type");
    vtAttr.dataType = UA_TYPES[UA_TYPES_VARIANT].typeId;
    vtAttr.valueRank = UA_VALUERANK_ANY;
    UA_NodeId vtId;
    UA_NodeId_init(&vtId);
    UA_StatusCode retval =
        UA_Server_addVariableTypeNode(server, UA_NODEID_STRING(1, "any.rank.type"),
                                      UA_NODEID_NUMERIC(0, UA_NS0ID_BASEVARIABLETYPE),
                                      UA_NODEID_NUMERIC(0, UA_NS0ID_HASSUBTYPE),
                                      UA_QUALIFIEDNAME(1, "any rank type"),
                                      UA_NODEID_NUMERIC(0, UA_NS0ID_BASEVARIABLETYPE),
                                      vtAttr, NULL, &vtId);
    ck_assert_int_eq(retval, UA_STATUSCODE_GOOD);

    /* Variable with no value: writeValueRank takes the "no value" fast path. */
    UA_VariableAttributes vAttr = UA_VariableAttributes_default;
    vAttr.displayName = UA_LOCALIZEDTEXT("en-US", "any rank value");
    vAttr.dataType = UA_TYPES[UA_TYPES_VARIANT].typeId;
    vAttr.valueRank = UA_VALUERANK_ANY;
    UA_NodeId vid;
    UA_NodeId_init(&vid);
    retval = UA_Server_addVariableNode(server, UA_NODEID_STRING(1, "any.rank.value"),
                                       UA_NODEID_NUMERIC(0, UA_NS0ID_OBJECTSFOLDER),
                                       UA_NODEID_NUMERIC(0, UA_NS0ID_ORGANIZES),
                                       UA_QUALIFIEDNAME(1, "any rank value"),
                                       vtId, vAttr, NULL, &vid);
    ck_assert_int_eq(retval, UA_STATUSCODE_GOOD);

    /* Undefined ValueRanks must be rejected and must not be stored. */
    UA_Int32 undefinedRanks[] = {-4, -5};
    for(size_t i = 0; i < 2; i++) {
        retval = UA_Server_writeValueRank(server, vid, undefinedRanks[i]);
        ck_assert_int_eq(retval, UA_STATUSCODE_BADTYPEMISMATCH);

        UA_Int32 stored = 0;
        retval = UA_Server_readValueRank(server, vid, &stored);
        ck_assert_int_eq(retval, UA_STATUSCODE_GOOD);
        ck_assert_int_eq(stored, UA_VALUERANK_ANY);
    }

    /* Defined ranks are still accepted on the same path. */
    UA_Int32 definedRanks[] = {UA_VALUERANK_SCALAR_OR_ONE_DIMENSION,
                               UA_VALUERANK_SCALAR};
    for(size_t i = 0; i < 2; i++) {
        retval = UA_Server_writeValueRank(server, vid, definedRanks[i]);
        ck_assert_int_eq(retval, UA_STATUSCODE_GOOD);

        UA_Int32 stored = 0;
        retval = UA_Server_readValueRank(server, vid, &stored);
        ck_assert_int_eq(retval, UA_STATUSCODE_GOOD);
        ck_assert_int_eq(stored, definedRanks[i]);
    }

    UA_NodeId_clear(&vtId);
    UA_NodeId_clear(&vid);
} END_TEST

START_TEST(WriteSingleAttributeArrayDimensions) {
    UA_WriteValue wValue;
    UA_WriteValue_init(&wValue);
    UA_UInt32 testValue[] = {1,1,1};
    UA_Variant_setArray(&wValue.value.value, &testValue, 3, &UA_TYPES[UA_TYPES_UINT32]);
    wValue.nodeId = UA_NODEID_STRING(1, "the.answer");
    wValue.attributeId = UA_ATTRIBUTEID_ARRAYDIMENSIONS;
    wValue.value.hasValue = true;
    UA_StatusCode retval = UA_Server_write(server, &wValue);
    // Returns attributeInvalid, since variant/value may be writable
    ck_assert_int_eq(retval, UA_STATUSCODE_BADTYPEMISMATCH);
} END_TEST

START_TEST(WriteSingleAttributeAccessLevel) {
    UA_WriteValue wValue;
    UA_WriteValue_init(&wValue);
    UA_Byte testValue = 0;
    UA_Variant_setScalar(&wValue.value.value, &testValue, &UA_TYPES[UA_TYPES_BYTE]);
    wValue.nodeId = UA_NODEID_STRING(1, "the.answer");
    wValue.attributeId = UA_ATTRIBUTEID_ACCESSLEVEL;
    wValue.value.hasValue = true;
    UA_StatusCode retval = UA_Server_write(server, &wValue);
    ck_assert_int_eq(retval, UA_STATUSCODE_GOOD);
} END_TEST

START_TEST(WriteSingleAttributeAccessLevelEx) {
    UA_WriteValue wValue;
    UA_WriteValue_init(&wValue);
    UA_UInt32 testValue = 0;
    UA_Variant_setScalar(&wValue.value.value, &testValue, &UA_TYPES[UA_TYPES_UINT32]);
    wValue.nodeId = UA_NODEID_STRING(1, "the.answer");
    wValue.attributeId = UA_ATTRIBUTEID_ACCESSLEVELEX;
    wValue.value.hasValue = true;
    UA_StatusCode retval = UA_Server_write(server, &wValue);
    ck_assert_int_eq(retval, UA_STATUSCODE_GOOD);
} END_TEST

START_TEST(WriteSingleAttributeMinimumSamplingInterval) {
    UA_WriteValue wValue;
    UA_WriteValue_init(&wValue);
    UA_Double testValue = 0.0;
    UA_Variant_setScalar(&wValue.value.value, &testValue, &UA_TYPES[UA_TYPES_DOUBLE]);
    wValue.nodeId = UA_NODEID_STRING(1, "the.answer");
    wValue.attributeId = UA_ATTRIBUTEID_MINIMUMSAMPLINGINTERVAL;
    wValue.value.hasValue = true;
    UA_StatusCode retval = UA_Server_write(server, &wValue);
    ck_assert_int_eq(retval, UA_STATUSCODE_GOOD);
} END_TEST

START_TEST(WriteSingleAttributeHistorizing) {
    UA_WriteValue wValue;
    UA_WriteValue_init(&wValue);
    UA_Boolean testValue = true;
    UA_Variant_setScalar(&wValue.value.value, &testValue, &UA_TYPES[UA_TYPES_BOOLEAN]);
    wValue.nodeId = UA_NODEID_STRING(1, "the.answer");
    wValue.attributeId = UA_ATTRIBUTEID_HISTORIZING;
    wValue.value.hasValue = true;
    UA_StatusCode retval = UA_Server_write(server, &wValue);
    ck_assert_int_eq(retval, UA_STATUSCODE_GOOD);
} END_TEST

START_TEST(WriteSingleAttributeExecutable) {
    UA_WriteValue wValue;
    UA_WriteValue_init(&wValue);
    UA_Boolean testValue = true;
    UA_Variant_setScalar(&wValue.value.value, &testValue, &UA_TYPES[UA_TYPES_BOOLEAN]);
    wValue.nodeId = UA_NODEID_STRING(1, "the.answer");
    wValue.attributeId = UA_ATTRIBUTEID_EXECUTABLE;
    wValue.value.hasValue = true;
    UA_StatusCode retval = UA_Server_write(server, &wValue);
    ck_assert_int_eq(retval, UA_STATUSCODE_BADATTRIBUTEIDINVALID);
} END_TEST

START_TEST(WriteSingleDataSourceAttributeValue) {
    UA_WriteValue wValue;
    UA_WriteValue_init(&wValue);
    UA_Int32 testValue = 0;
    UA_Variant_setScalar(&wValue.value.value, &testValue, &UA_TYPES[UA_TYPES_INT32]);
    wValue.nodeId = UA_NODEID_STRING(1, "cpu.temperature");
    wValue.attributeId = UA_ATTRIBUTEID_VALUE;
    wValue.value.hasValue = true;
    UA_StatusCode retval = UA_Server_write(server, &wValue);
    ck_assert_int_eq(retval, UA_STATUSCODE_BADWRITENOTSUPPORTED);
} END_TEST

START_TEST(SwitchDataSourceToInternalDoesNotRead) {
    const UA_NodeId nodeId = UA_NODEID_STRING(1, "cpu.temperature");
    UA_CallbackValueSource source = {readCounted, NULL};
    UA_StatusCode res = UA_Server_setVariableNode_callbackValueSource(
        server, nodeId, source);
    ck_assert_uint_eq(res, UA_STATUSCODE_GOOD);

    res = UA_Server_setVariableNode_internalValueSource(
        server, nodeId, NULL, NULL);
    ck_assert_uint_eq(res, UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(callbackReadCount, 0);
} END_TEST

START_TEST(CheckDisplayNameLocalization) {
    /* Add a german localization for the DisplayName attribute */
    UA_WriteValue wValue;
    UA_WriteValue_init(&wValue);
    UA_LocalizedText germanDisplayName = UA_LOCALIZEDTEXT("de-DE", "MeinAnzeigeName");
    UA_Variant_setScalar(&wValue.value.value, &germanDisplayName, &UA_TYPES[UA_TYPES_LOCALIZEDTEXT]);
    wValue.nodeId = UA_NODEID_STRING(1, "localized.attrs");
    wValue.attributeId = UA_ATTRIBUTEID_DISPLAYNAME;
    wValue.value.hasValue = true;
    UA_StatusCode retval = UA_Server_write(server, &wValue);
    ck_assert_int_eq(retval, UA_STATUSCODE_GOOD);

    /* Check the original english value fallback */
    UA_LocalizedText lt;
    UA_LocalizedText_init(&lt);
    retval = UA_Server_readDisplayName(server, wValue.nodeId, &lt);
    ck_assert_int_eq(retval, UA_STATUSCODE_GOOD);

    UA_LocalizedText expectedEnglishValue = UA_LOCALIZEDTEXT("en-US", "MyDisplayName");
    ck_assert(UA_String_equal(&lt.locale, &expectedEnglishValue.locale));
    ck_assert(UA_String_equal(&lt.text, &expectedEnglishValue.text));
    UA_LocalizedText_clear(&lt);

    /* Check the new german value */
    server->adminSession.localeIdsSize = 1;
    server->adminSession.localeIds = UA_LocaleId_new();
    *server->adminSession.localeIds = UA_STRING_ALLOC("de-DE");

    retval = UA_Server_readDisplayName(server, wValue.nodeId, &lt);
    ck_assert_int_eq(retval, UA_STATUSCODE_GOOD);

    ck_assert(UA_String_equal(&lt.locale, &germanDisplayName.locale));
    ck_assert(UA_String_equal(&lt.text, &germanDisplayName.text));
    UA_LocalizedText_clear(&lt);

    /* Requesting de-CH should return de-DE if only de-DE is available */
    UA_LocaleId_clear(server->adminSession.localeIds);
    *server->adminSession.localeIds = UA_STRING_ALLOC("de-CH");

    retval = UA_Server_readDisplayName(server, wValue.nodeId, &lt);
    ck_assert_int_eq(retval, UA_STATUSCODE_GOOD);

    ck_assert(UA_String_equal(&lt.locale, &germanDisplayName.locale));
    ck_assert(UA_String_equal(&lt.text, &germanDisplayName.text));
    UA_LocalizedText_clear(&lt);
} END_TEST

START_TEST(CheckDescriptionLocalization) {
    /* Add a german localization for the Description attribute */
    UA_WriteValue wValue;
    UA_WriteValue_init(&wValue);
    UA_LocalizedText germanDescription = UA_LOCALIZEDTEXT("de-DE", "MeineBeschreibung");
    UA_Variant_setScalar(&wValue.value.value, &germanDescription, &UA_TYPES[UA_TYPES_LOCALIZEDTEXT]);
    wValue.nodeId = UA_NODEID_STRING(1, "localized.attrs");
    wValue.attributeId = UA_ATTRIBUTEID_DESCRIPTION;
    wValue.value.hasValue = true;
    UA_StatusCode retval = UA_Server_write(server, &wValue);
    ck_assert_int_eq(retval, UA_STATUSCODE_GOOD);

    /* Check the original english value */
    UA_LocalizedText lt;
    UA_LocalizedText_init(&lt);
    retval = UA_Server_readDescription(server, wValue.nodeId, &lt);
    ck_assert_int_eq(retval, UA_STATUSCODE_GOOD);

    UA_LocalizedText expectedEnglishValue = UA_LOCALIZEDTEXT("en-US", "MyDescription");
    ck_assert(UA_String_equal(&lt.locale, &expectedEnglishValue.locale));
    ck_assert(UA_String_equal(&lt.text, &expectedEnglishValue.text));
    UA_LocalizedText_clear(&lt);

    /* Check the new german value */
    server->adminSession.localeIdsSize = 1;
    server->adminSession.localeIds = UA_LocaleId_new();
    *server->adminSession.localeIds = UA_STRING_ALLOC("de-DE");

    retval = UA_Server_readDescription(server, wValue.nodeId, &lt);
    ck_assert_int_eq(retval, UA_STATUSCODE_GOOD);

    ck_assert(UA_String_equal(&lt.locale, &germanDescription.locale));
    ck_assert(UA_String_equal(&lt.text, &germanDescription.text));
    UA_LocalizedText_clear(&lt);

    /* Requesting de-CH should return de-DE if only de-DE is available */
    UA_LocaleId_clear(server->adminSession.localeIds);
    *server->adminSession.localeIds = UA_STRING_ALLOC("de-CH");

    retval = UA_Server_readDescription(server, wValue.nodeId, &lt);
    ck_assert_int_eq(retval, UA_STATUSCODE_GOOD);

    ck_assert(UA_String_equal(&lt.locale, &germanDescription.locale));
    ck_assert(UA_String_equal(&lt.text, &germanDescription.text));
    UA_LocalizedText_clear(&lt);
} END_TEST

/* A null and an empty locale are the same (Part 3, 8.4). A DisplayName written
 * with a null locale is removed by an empty text with the "" locale. */
START_TEST(CheckNullAndEmptyLocale) {
    UA_WriteValue wValue;
    UA_WriteValue_init(&wValue);
    UA_LocalizedText noLocale;
    UA_LocalizedText_init(&noLocale);
    noLocale.text = UA_STRING("NoLocaleName");
    UA_Variant_setScalar(&wValue.value.value, &noLocale,
                         &UA_TYPES[UA_TYPES_LOCALIZEDTEXT]);
    wValue.nodeId = UA_NODEID_STRING(1, "localized.attrs");
    wValue.attributeId = UA_ATTRIBUTEID_DISPLAYNAME;
    wValue.value.hasValue = true;
    UA_StatusCode retval = UA_Server_write(server, &wValue);
    ck_assert_int_eq(retval, UA_STATUSCODE_GOOD);

    UA_LocalizedText emptyLocale = UA_LOCALIZEDTEXT("", "");
    UA_Variant_setScalar(&wValue.value.value, &emptyLocale,
                         &UA_TYPES[UA_TYPES_LOCALIZEDTEXT]);
    retval = UA_Server_write(server, &wValue);
    ck_assert_int_eq(retval, UA_STATUSCODE_GOOD);

    /* Only the original en-US DisplayName is left */
    const UA_Node *node = UA_NODESTORE_GET(server, &wValue.nodeId);
    ck_assert_ptr_nonnull(node);
    const UA_LocalizedTextListEntry *entry = node->head.displayName;
    ck_assert_ptr_nonnull(entry);
    UA_String enUS = UA_STRING("en-US");
    ck_assert(UA_String_equal(&entry->localizedText.locale, &enUS));
    ck_assert_ptr_null(entry->next);
    UA_NODESTORE_RELEASE(server, node);
} END_TEST

/* --- Extended coverage tests --- */

START_TEST(ReadObjectProperty) {
    /* Read the "ServerArray" property from the Server object */
    UA_Variant value;
    UA_Variant_init(&value);
    UA_StatusCode retval =
        UA_Server_readObjectProperty(server,
                                     UA_NODEID_NUMERIC(0, UA_NS0ID_SERVER),
                                     UA_QUALIFIEDNAME(0, "ServerArray"),
                                     &value);
    ck_assert_int_eq(retval, UA_STATUSCODE_GOOD);
    ck_assert(value.type == &UA_TYPES[UA_TYPES_STRING]);
    UA_Variant_clear(&value);
} END_TEST

START_TEST(ReadObjectProperty_NotFound) {
    /* Try to read a non-existent property */
    UA_Variant value;
    UA_Variant_init(&value);
    UA_StatusCode retval =
        UA_Server_readObjectProperty(server,
                                     UA_NODEID_NUMERIC(0, UA_NS0ID_SERVER),
                                     UA_QUALIFIEDNAME(0, "NonExistentProperty"),
                                     &value);
    ck_assert_int_ne(retval, UA_STATUSCODE_GOOD);
} END_TEST

START_TEST(WriteObjectProperty) {
    /* First add an object with a property we can write */
    UA_ObjectAttributes oAttr = UA_ObjectAttributes_default;
    oAttr.displayName = UA_LOCALIZEDTEXT("en-US", "TestObj");
    UA_NodeId objId = UA_NODEID_STRING(1, "testobj.prop");
    UA_StatusCode retval =
        UA_Server_addObjectNode(server, objId,
                                UA_NODEID_NUMERIC(0, UA_NS0ID_OBJECTSFOLDER),
                                UA_NODEID_NUMERIC(0, UA_NS0ID_ORGANIZES),
                                UA_QUALIFIEDNAME(1, "TestObj"),
                                UA_NODEID_NUMERIC(0, UA_NS0ID_BASEOBJECTTYPE),
                                oAttr, NULL, NULL);
    ck_assert_int_eq(retval, UA_STATUSCODE_GOOD);

    /* Add a variable property */
    UA_VariableAttributes vAttr = UA_VariableAttributes_default;
    UA_Int32 val = 100;
    UA_Variant_setScalar(&vAttr.value, &val, &UA_TYPES[UA_TYPES_INT32]);
    vAttr.accessLevel = UA_ACCESSLEVELMASK_READ | UA_ACCESSLEVELMASK_WRITE;
    UA_NodeId propId;
    retval = UA_Server_addVariableNode(server, UA_NODEID_NULL, objId,
                                       UA_NODEID_NUMERIC(0, UA_NS0ID_HASPROPERTY),
                                       UA_QUALIFIEDNAME(1, "MyProp"),
                                       UA_NODEID_NUMERIC(0, UA_NS0ID_PROPERTYTYPE),
                                       vAttr, NULL, &propId);
    ck_assert_int_eq(retval, UA_STATUSCODE_GOOD);

    /* Write via writeObjectProperty */
    UA_Int32 newVal = 200;
    UA_Variant wVar;
    UA_Variant_setScalar(&wVar, &newVal, &UA_TYPES[UA_TYPES_INT32]);
    retval = UA_Server_writeObjectProperty(server, objId,
                                           UA_QUALIFIEDNAME(1, "MyProp"), wVar);
    ck_assert_int_eq(retval, UA_STATUSCODE_GOOD);

    /* Read back and verify */
    UA_Variant rVar;
    UA_Variant_init(&rVar);
    retval = UA_Server_readObjectProperty(server, objId,
                                          UA_QUALIFIEDNAME(1, "MyProp"), &rVar);
    ck_assert_int_eq(retval, UA_STATUSCODE_GOOD);
    ck_assert_int_eq(*(UA_Int32 *)rVar.data, 200);
    UA_Variant_clear(&rVar);
} END_TEST

START_TEST(WriteObjectProperty_NotFound) {
    UA_Int32 val = 42;
    UA_Variant wVar;
    UA_Variant_setScalar(&wVar, &val, &UA_TYPES[UA_TYPES_INT32]);
    UA_StatusCode retval =
        UA_Server_writeObjectProperty(server,
                                      UA_NODEID_NUMERIC(0, UA_NS0ID_SERVER),
                                      UA_QUALIFIEDNAME(0, "NonExistentProp"),
                                      wVar);
    ck_assert_int_ne(retval, UA_STATUSCODE_GOOD);
} END_TEST

START_TEST(WriteObjectProperty_Scalar) {
    /* Add object + property */
    UA_ObjectAttributes oAttr = UA_ObjectAttributes_default;
    oAttr.displayName = UA_LOCALIZEDTEXT("en-US", "TestObjScalar");
    UA_NodeId objId = UA_NODEID_STRING(1, "testobj.scalar");
    UA_StatusCode retval =
        UA_Server_addObjectNode(server, objId,
                                UA_NODEID_NUMERIC(0, UA_NS0ID_OBJECTSFOLDER),
                                UA_NODEID_NUMERIC(0, UA_NS0ID_ORGANIZES),
                                UA_QUALIFIEDNAME(1, "TestObjScalar"),
                                UA_NODEID_NUMERIC(0, UA_NS0ID_BASEOBJECTTYPE),
                                oAttr, NULL, NULL);
    ck_assert_int_eq(retval, UA_STATUSCODE_GOOD);

    UA_VariableAttributes vAttr = UA_VariableAttributes_default;
    UA_Double dval = 3.14;
    UA_Variant_setScalar(&vAttr.value, &dval, &UA_TYPES[UA_TYPES_DOUBLE]);
    vAttr.accessLevel = UA_ACCESSLEVELMASK_READ | UA_ACCESSLEVELMASK_WRITE;
    retval = UA_Server_addVariableNode(server, UA_NODEID_NULL, objId,
                                       UA_NODEID_NUMERIC(0, UA_NS0ID_HASPROPERTY),
                                       UA_QUALIFIEDNAME(1, "DoubleProp"),
                                       UA_NODEID_NUMERIC(0, UA_NS0ID_PROPERTYTYPE),
                                       vAttr, NULL, NULL);
    ck_assert_int_eq(retval, UA_STATUSCODE_GOOD);

    /* Write scalar via writeObjectProperty_scalar */
    UA_Double newDval = 2.718;
    retval = UA_Server_writeObjectProperty_scalar(
        server, objId, UA_QUALIFIEDNAME(1, "DoubleProp"),
        &newDval, &UA_TYPES[UA_TYPES_DOUBLE]);
    ck_assert_int_eq(retval, UA_STATUSCODE_GOOD);

    /* Read back */
    UA_Variant rVar;
    UA_Variant_init(&rVar);
    retval = UA_Server_readObjectProperty(server, objId,
                                          UA_QUALIFIEDNAME(1, "DoubleProp"), &rVar);
    ck_assert_int_eq(retval, UA_STATUSCODE_GOOD);
    ck_assert((*(UA_Double *)rVar.data) - 2.718 < 1e-10 &&
              (*(UA_Double *)rVar.data) - 2.718 > -1e-10);
    UA_Variant_clear(&rVar);
} END_TEST

START_TEST(WriteDataValue) {
    /* Write a full DataValue with status and timestamps */
    UA_NodeId nodeId = UA_NODEID_STRING(1, "the.answer");
    UA_DataValue dv;
    UA_DataValue_init(&dv);
    UA_Int32 val = 99;
    UA_Variant_setScalar(&dv.value, &val, &UA_TYPES[UA_TYPES_INT32]);
    dv.hasValue = true;
    dv.status = UA_STATUSCODE_GOOD;
    dv.hasStatus = true;
    dv.sourceTimestamp = UA_DateTime_now();
    dv.hasSourceTimestamp = true;
    UA_StatusCode retval = UA_Server_writeDataValue(server, nodeId, dv);
    ck_assert_int_eq(retval, UA_STATUSCODE_GOOD);

    /* Read back the value */
    UA_Variant rVar;
    UA_Variant_init(&rVar);
    retval = UA_Server_readValue(server, nodeId, &rVar);
    ck_assert_int_eq(retval, UA_STATUSCODE_GOOD);
    ck_assert_int_eq(*(UA_Int32 *)rVar.data, 99);
    UA_Variant_clear(&rVar);
} END_TEST

START_TEST(WriteDataValueUncertainStatus) {
    /* Write a value with uncertain status and verify it can be read back.
     * Previously, readWithReadValue treated any non-good status as error. */
    UA_NodeId nodeId = UA_NODEID_STRING(1, "the.answer");
    UA_DataValue dv;
    UA_DataValue_init(&dv);
    UA_Int32 val = 42;
    UA_Variant_setScalar(&dv.value, &val, &UA_TYPES[UA_TYPES_INT32]);
    dv.hasValue = true;
    dv.status = UA_STATUSCODE_UNCERTAININITIALVALUE;
    dv.hasStatus = true;
    UA_StatusCode retval = UA_Server_writeDataValue(server, nodeId, dv);
    ck_assert_int_eq(retval, UA_STATUSCODE_GOOD);

    /* Read back - should succeed despite uncertain status */
    UA_Variant rVar;
    UA_Variant_init(&rVar);
    retval = UA_Server_readValue(server, nodeId, &rVar);
    ck_assert_int_eq(retval, UA_STATUSCODE_GOOD);
    ck_assert_int_eq(*(UA_Int32 *)rVar.data, 42);
    UA_Variant_clear(&rVar);
} END_TEST

START_TEST(WriteDisplayName_Success) {
    UA_NodeId nodeId = UA_NODEID_STRING(1, "the.answer");
    /* Use same locale as the original node ("locale") so it updates
     * the existing entry rather than adding a new locale */
    UA_LocalizedText dn = UA_LOCALIZEDTEXT("locale", "NewDisplayName");
    UA_StatusCode retval = UA_Server_writeDisplayName(server, nodeId, dn);
    ck_assert_int_eq(retval, UA_STATUSCODE_GOOD);

    UA_LocalizedText readDn;
    retval = UA_Server_readDisplayName(server, nodeId, &readDn);
    ck_assert_int_eq(retval, UA_STATUSCODE_GOOD);
    UA_LocalizedText expected = UA_LOCALIZEDTEXT("locale", "NewDisplayName");
    ck_assert(UA_String_equal(&readDn.text, &expected.text));
    UA_LocalizedText_clear(&readDn);
} END_TEST

START_TEST(WriteDescription_Success) {
    UA_NodeId nodeId = UA_NODEID_STRING(1, "the.answer");
    /* Use same locale as the original node ("locale") so it updates
     * the existing entry rather than adding a new locale */
    UA_LocalizedText desc = UA_LOCALIZEDTEXT("locale", "NewDescription");
    UA_StatusCode retval = UA_Server_writeDescription(server, nodeId, desc);
    ck_assert_int_eq(retval, UA_STATUSCODE_GOOD);

    UA_LocalizedText readDesc;
    retval = UA_Server_readDescription(server, nodeId, &readDesc);
    ck_assert_int_eq(retval, UA_STATUSCODE_GOOD);
    UA_LocalizedText expected = UA_LOCALIZEDTEXT("locale", "NewDescription");
    ck_assert(UA_String_equal(&readDesc.text, &expected.text));
    UA_LocalizedText_clear(&readDesc);
} END_TEST

START_TEST(WriteWriteMask_Success) {
    /* Write the WriteMask on the test object node */
    UA_NodeId nodeId = UA_NODEID_NUMERIC(1, 50);
    UA_StatusCode retval = UA_Server_writeWriteMask(server, nodeId,
                                                    UA_WRITEMASK_DISPLAYNAME);
    ck_assert_int_eq(retval, UA_STATUSCODE_GOOD);

    UA_UInt32 wm;
    retval = UA_Server_readWriteMask(server, nodeId, &wm);
    ck_assert_int_eq(retval, UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(wm & UA_WRITEMASK_DISPLAYNAME, UA_WRITEMASK_DISPLAYNAME);
} END_TEST

START_TEST(WriteEventNotifier_Success) {
    /* Write EventNotifier on the Server object */
    UA_NodeId nodeId = UA_NODEID_NUMERIC(0, UA_NS0ID_SERVER);
    UA_Byte en = UA_EVENTNOTIFIER_SUBSCRIBE_TO_EVENT;
    UA_StatusCode retval = UA_Server_writeEventNotifier(server, nodeId, en);
    ck_assert_int_eq(retval, UA_STATUSCODE_GOOD);

    UA_Byte readEn;
    retval = UA_Server_readEventNotifier(server, nodeId, &readEn);
    ck_assert_int_eq(retval, UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(readEn, UA_EVENTNOTIFIER_SUBSCRIBE_TO_EVENT);
} END_TEST

START_TEST(WriteMinimumSamplingInterval_Success) {
    UA_NodeId nodeId = UA_NODEID_STRING(1, "the.answer");
    UA_Double msi = 500.0;
    UA_StatusCode retval =
        UA_Server_writeMinimumSamplingInterval(server, nodeId, msi);
    ck_assert_int_eq(retval, UA_STATUSCODE_GOOD);

    UA_Double readMsi;
    retval = UA_Server_readMinimumSamplingInterval(server, nodeId, &readMsi);
    ck_assert_int_eq(retval, UA_STATUSCODE_GOOD);
    ck_assert(readMsi == 500.0);
} END_TEST

START_TEST(WriteHistorizing_Success) {
    UA_NodeId nodeId = UA_NODEID_STRING(1, "the.answer");
    UA_StatusCode retval = UA_Server_writeHistorizing(server, nodeId, true);
    ck_assert_int_eq(retval, UA_STATUSCODE_GOOD);

    UA_Boolean hist;
    retval = UA_Server_readHistorizing(server, nodeId, &hist);
    ck_assert_int_eq(retval, UA_STATUSCODE_GOOD);
    ck_assert(hist == true);
} END_TEST

START_TEST(WriteAccessLevel_Success) {
    UA_NodeId nodeId = UA_NODEID_STRING(1, "the.answer");
    UA_Byte al = UA_ACCESSLEVELMASK_READ | UA_ACCESSLEVELMASK_WRITE;
    UA_StatusCode retval = UA_Server_writeAccessLevel(server, nodeId, al);
    ck_assert_int_eq(retval, UA_STATUSCODE_GOOD);

    UA_Byte readAl;
    retval = UA_Server_readAccessLevel(server, nodeId, &readAl);
    ck_assert_int_eq(retval, UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(readAl, al);
} END_TEST

START_TEST(WriteAccessLevelEx_Success) {
    UA_NodeId nodeId = UA_NODEID_STRING(1, "the.answer");
    UA_UInt32 alEx = UA_ACCESSLEVELMASK_READ | UA_ACCESSLEVELMASK_WRITE;
    UA_StatusCode retval = UA_Server_writeAccessLevelEx(server, nodeId, alEx);
    ck_assert_int_eq(retval, UA_STATUSCODE_GOOD);

    UA_UInt32 readAlEx;
    retval = UA_Server_readAccessLevelEx(server, nodeId, &readAlEx);
    ck_assert_int_eq(retval, UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(readAlEx, alEx);
} END_TEST

START_TEST(WriteExecutable_Success) {
    UA_NodeId nodeId = UA_NODEID_NUMERIC(1, UA_NS0ID_METHODNODE);
    UA_StatusCode retval = UA_Server_writeExecutable(server, nodeId, false);
    ck_assert_int_eq(retval, UA_STATUSCODE_GOOD);

    UA_Boolean exec;
    retval = UA_Server_readExecutable(server, nodeId, &exec);
    ck_assert_int_eq(retval, UA_STATUSCODE_GOOD);
    ck_assert(exec == false);

    /* Restore */
    retval = UA_Server_writeExecutable(server, nodeId, true);
    ck_assert_int_eq(retval, UA_STATUSCODE_GOOD);
} END_TEST

START_TEST(WriteIsAbstract_Success) {
    /* Write IsAbstract on the BaseObjectType (which is abstract) */
    UA_NodeId nodeId = UA_NODEID_NUMERIC(0, UA_NS0ID_BASEOBJECTTYPE);
    UA_Boolean isAbstract;
    UA_StatusCode retval = UA_Server_readIsAbstract(server, nodeId, &isAbstract);
    ck_assert_int_eq(retval, UA_STATUSCODE_GOOD);

    /* Write the opposite value */
    UA_Boolean newVal = !isAbstract;
    retval = UA_Server_writeIsAbstract(server, nodeId, newVal);
    ck_assert_int_eq(retval, UA_STATUSCODE_GOOD);

    UA_Boolean readBack;
    retval = UA_Server_readIsAbstract(server, nodeId, &readBack);
    ck_assert_int_eq(retval, UA_STATUSCODE_GOOD);
    ck_assert(readBack == newVal);

    /* Restore */
    retval = UA_Server_writeIsAbstract(server, nodeId, isAbstract);
    ck_assert_int_eq(retval, UA_STATUSCODE_GOOD);
} END_TEST

START_TEST(WriteInverseName_Success) {
    /* Write InverseName on a ReferenceType node */
    UA_NodeId refTypeId = UA_NODEID_NUMERIC(0, UA_NS0ID_ORGANIZES);
    UA_LocalizedText inv = UA_LOCALIZEDTEXT("en-US", "OrganizedBy");
    UA_StatusCode retval = UA_Server_writeInverseName(server, refTypeId, inv);
    ck_assert_int_eq(retval, UA_STATUSCODE_GOOD);

    UA_LocalizedText readInv;
    retval = UA_Server_readInverseName(server, refTypeId, &readInv);
    ck_assert_int_eq(retval, UA_STATUSCODE_GOOD);
    UA_LocalizedText expected = UA_LOCALIZEDTEXT("en-US", "OrganizedBy");
    ck_assert(UA_String_equal(&readInv.text, &expected.text));
    UA_LocalizedText_clear(&readInv);
} END_TEST

START_TEST(ReadSingleAttributeValue_InvalidNode) {
    /* Read value of a non-existent node */
    UA_Variant value;
    UA_Variant_init(&value);
    UA_StatusCode retval =
        UA_Server_readValue(server, UA_NODEID_NUMERIC(1, 99999), &value);
    ck_assert_int_ne(retval, UA_STATUSCODE_GOOD);
} END_TEST

START_TEST(WriteSingleAttributeValue_InvalidNode) {
    /* Write value to a non-existent node */
    UA_Int32 val = 42;
    UA_Variant wVar;
    UA_Variant_setScalar(&wVar, &val, &UA_TYPES[UA_TYPES_INT32]);
    UA_StatusCode retval =
        UA_Server_writeValue(server, UA_NODEID_NUMERIC(1, 99999), wVar);
    ck_assert_int_ne(retval, UA_STATUSCODE_GOOD);
} END_TEST

/* ==== Additional error-path / edge-case coverage ==== */

START_TEST(ReadUnknownAttribute_returnsError) {
    /* Reading an attribute on a non-existent node returns BADNODEIDUNKNOWN. */
    UA_Variant val;
    UA_Variant_init(&val);
    UA_StatusCode retval = UA_Server_readValue(
        server, UA_NODEID_NUMERIC(1, 99999), &val);
    ck_assert_int_eq(retval, UA_STATUSCODE_BADNODEIDUNKNOWN);
} END_TEST

START_TEST(ReadAccessLevel_adminSession_isFull) {
    /* The public UA_Server_readAccessLevel goes through readWithSession,
     * which calls getAccessLevel. The exact value returned depends on the
     * node's accessLevel attribute. We just confirm the read succeeds and
     * covers the getAccessLevel path. */
    UA_Byte al = 0;
    UA_StatusCode retval = UA_Server_readAccessLevel(
        server, UA_NODEID_STRING(1, "the.answer"), &al);
    ck_assert_int_eq(retval, UA_STATUSCODE_GOOD);
} END_TEST

START_TEST(WriteObjectProperty_scalar_NotFound_returnsError) {
    /* writeObjectProperty_scalar must return an error if the property does
     * not exist; the non-scalar variant is already covered, this exercises
     * the scalar dispatch path. */
    UA_Int32 val = 42;
    UA_StatusCode retval = UA_Server_writeObjectProperty_scalar(
        server, UA_NODEID_NUMERIC(0, UA_NS0ID_SERVER),
        UA_QUALIFIEDNAME(0, "NoSuchPropertyScalar"),
        &val, &UA_TYPES[UA_TYPES_INT32]);
    ck_assert_int_ne(retval, UA_STATUSCODE_GOOD);
} END_TEST

START_TEST(ReadSingleAttributeRange_invalidNode_returnsError) {
    /* Reading an attribute on a non-existent node should return
     * BADNODEIDUNKNOWN. This exercises the nodestore-miss path in
     * Operation_Read. */
    UA_ReadValueId rvi;
    UA_ReadValueId_init(&rvi);
    rvi.nodeId = UA_NODEID_NUMERIC(1, 999999);
    rvi.attributeId = UA_ATTRIBUTEID_VALUE;

    UA_DataValue dv = UA_Server_read(server, &rvi, UA_TIMESTAMPSTORETURN_NEITHER);
    ck_assert_int_eq((int)dv.status, (int)UA_STATUSCODE_BADNODEIDUNKNOWN);
    UA_DataValue_clear(&dv);
} END_TEST

START_TEST(ReadSingleAttributeInvalidAttributeId_returnsError) {
    /* Reading with an attribute id that has no implementation path returns
     * BADATTRIBUTEIDINVALID. */
    UA_ReadValueId rvi;
    UA_ReadValueId_init(&rvi);
    rvi.nodeId = UA_NODEID_STRING(1, "the.answer");
    rvi.attributeId = (UA_AttributeId)9999;

    UA_DataValue dv = UA_Server_read(server, &rvi, UA_TIMESTAMPSTORETURN_NEITHER);
    ck_assert_int_eq((int)dv.status, (int)UA_STATUSCODE_BADATTRIBUTEIDINVALID);
    UA_DataValue_clear(&dv);
} END_TEST
START_TEST(ReadSingleAttributeUserWriteMaskViaPublicAPI) {
    /* Read the user write mask via the public UA_Server_readWriteMask API.
     * This exercises the same getUserWriteMask path as a regular attribute
     * read. */
    UA_UInt32 mask = 0;
    UA_StatusCode retval = UA_Server_readWriteMask(
        server, UA_NODEID_STRING(1, "the.answer"), &mask);
    ck_assert_uint_eq(retval, UA_STATUSCODE_GOOD);
    /* Don't assert on the value -- just that the path executes. */
} END_TEST

START_TEST(ReadSingleAttributeInverseNameOnNonReference) {
    /* Reading the InverseName attribute on a non-reference-typed node
     * returns BADATTRIBUTEIDINVALID. This covers the attributeId-out-of-range
     * and "not supported" branches in the read dispatch. */
    UA_LocalizedText inv;
    UA_LocalizedText_init(&inv);
    UA_StatusCode retval = UA_Server_readInverseName(
        server, UA_NODEID_STRING(1, "the.answer"), &inv);
    ck_assert_uint_ne(retval, UA_STATUSCODE_GOOD);
} END_TEST

START_TEST(ReadSingleAttributeContainsNoLoopsOnNonReference) {
    /* Same idea for ContainsNoLoops on a non-reference node. */
    UA_Boolean b = false;
    UA_StatusCode retval = UA_Server_readContainsNoLoops(
        server, UA_NODEID_STRING(1, "the.answer"), &b);
    ck_assert_uint_ne(retval, UA_STATUSCODE_GOOD);
} END_TEST

START_TEST(ReadSingleAttributeSymmetricOnNonReference) {
    /* Symmetric is a reference-typed attribute. Reading it on a non-reference
     * node hits the same reject branch as the others. */
    UA_Boolean b = false;
    UA_StatusCode retval = UA_Server_readSymmetric(
        server, UA_NODEID_STRING(1, "the.answer"), &b);
    ck_assert_uint_ne(retval, UA_STATUSCODE_GOOD);
} END_TEST

START_TEST(ReadSingleAttributeIsAbstractOnNonAbstract) {
    /* IsAbstract is only valid for object / reference / variable types.
     * Reading it on a regular variable node returns BADATTRIBUTEIDINVALID. */
    UA_Boolean b = false;
    UA_StatusCode retval = UA_Server_readIsAbstract(
        server, UA_NODEID_STRING(1, "the.answer"), &b);
    ck_assert_uint_ne(retval, UA_STATUSCODE_GOOD);
} END_TEST

/* Records the attribute mask of the first getNode call, which is the call
 * that looks up the node of the Read operation */
static const UA_Node *
(*originalGetNode)(UA_Nodestore *ns, const UA_NodeId *nodeId,
                   UA_UInt32 attributeMask, UA_ReferenceTypeSet references,
                   UA_BrowseDirection referenceDirections);
static UA_Boolean attributeMaskRecorded;
static UA_UInt32 recordedAttributeMask;

static const UA_Node *
recordAttributeMaskGetNode(UA_Nodestore *ns, const UA_NodeId *nodeId,
                           UA_UInt32 attributeMask,
                           UA_ReferenceTypeSet references,
                           UA_BrowseDirection referenceDirections) {
    if(!attributeMaskRecorded) {
        recordedAttributeMask = attributeMask;
        attributeMaskRecorded = true;
    }
    return originalGetNode(ns, nodeId, attributeMask, references,
                           referenceDirections);
}

/* The Read service tells the Nodestore which attribute is read, so that a
 * Nodestore can return a node with only that attribute */
START_TEST(ReadRequestsAttributeFromNodestore) {
    static const struct {
        UA_UInt32 attributeId;
        UA_UInt32 attributeMask;
    } expected[] = {
        {UA_ATTRIBUTEID_NODEID, UA_NODEATTRIBUTESMASK_NODEID},
        {UA_ATTRIBUTEID_NODECLASS, UA_NODEATTRIBUTESMASK_NODECLASS},
        {UA_ATTRIBUTEID_BROWSENAME, UA_NODEATTRIBUTESMASK_BROWSENAME},
        {UA_ATTRIBUTEID_DISPLAYNAME, UA_NODEATTRIBUTESMASK_DISPLAYNAME},
        {UA_ATTRIBUTEID_DESCRIPTION, UA_NODEATTRIBUTESMASK_DESCRIPTION},
        {UA_ATTRIBUTEID_WRITEMASK, UA_NODEATTRIBUTESMASK_WRITEMASK},
        {UA_ATTRIBUTEID_USERWRITEMASK, UA_NODEATTRIBUTESMASK_USERWRITEMASK},
        {UA_ATTRIBUTEID_ISABSTRACT, UA_NODEATTRIBUTESMASK_ISABSTRACT},
        {UA_ATTRIBUTEID_SYMMETRIC, UA_NODEATTRIBUTESMASK_SYMMETRIC},
        {UA_ATTRIBUTEID_INVERSENAME, UA_NODEATTRIBUTESMASK_INVERSENAME},
        {UA_ATTRIBUTEID_CONTAINSNOLOOPS, UA_NODEATTRIBUTESMASK_CONTAINSNOLOOPS},
        {UA_ATTRIBUTEID_EVENTNOTIFIER, UA_NODEATTRIBUTESMASK_EVENTNOTIFIER},
        {UA_ATTRIBUTEID_VALUE, UA_NODEATTRIBUTESMASK_VALUE},
        {UA_ATTRIBUTEID_DATATYPE, UA_NODEATTRIBUTESMASK_DATATYPE},
        {UA_ATTRIBUTEID_VALUERANK, UA_NODEATTRIBUTESMASK_VALUERANK},
        {UA_ATTRIBUTEID_ARRAYDIMENSIONS, UA_NODEATTRIBUTESMASK_ARRAYDIMENSIONS},
        {UA_ATTRIBUTEID_ACCESSLEVEL, UA_NODEATTRIBUTESMASK_ACCESSLEVEL},
        {UA_ATTRIBUTEID_USERACCESSLEVEL, UA_NODEATTRIBUTESMASK_USERACCESSLEVEL},
        {UA_ATTRIBUTEID_MINIMUMSAMPLINGINTERVAL,
         UA_NODEATTRIBUTESMASK_MINIMUMSAMPLINGINTERVAL},
        {UA_ATTRIBUTEID_HISTORIZING, UA_NODEATTRIBUTESMASK_HISTORIZING},
        {UA_ATTRIBUTEID_EXECUTABLE, UA_NODEATTRIBUTESMASK_EXECUTABLE},
        {UA_ATTRIBUTEID_USEREXECUTABLE, UA_NODEATTRIBUTESMASK_USEREXECUTABLE},
        {UA_ATTRIBUTEID_DATATYPEDEFINITION, UA_NODEATTRIBUTESMASK_DATATYPEDEFINITION},
        {UA_ATTRIBUTEID_ROLEPERMISSIONS, UA_NODEATTRIBUTESMASK_ROLEPERMISSIONS},
        /* In 1.5 these derived attributes use the underlying stored fields. */
        {UA_ATTRIBUTEID_USERROLEPERMISSIONS, UA_NODEATTRIBUTESMASK_ROLEPERMISSIONS},
        {UA_ATTRIBUTEID_ACCESSRESTRICTIONS, UA_NODEATTRIBUTESMASK_ACCESSRESTRICTIONS},
        {UA_ATTRIBUTEID_ACCESSLEVELEX, UA_NODEATTRIBUTESMASK_ACCESSLEVEL},
        {UA_ATTRIBUTEID_INVALID, UA_NODEATTRIBUTESMASK_NONE},
        {28, UA_NODEATTRIBUTESMASK_NONE},
        {0x80000000u, UA_NODEATTRIBUTESMASK_NONE},
        {0xffffffffu, UA_NODEATTRIBUTESMASK_NONE}
    };

    UA_Nodestore *ns = UA_Server_getConfig(server)->nodestore;
    originalGetNode = ns->getNode;
    ns->getNode = recordAttributeMaskGetNode;

    UA_ReadValueId rvi;
    UA_ReadValueId_init(&rvi);
    rvi.nodeId = UA_NODEID_STRING(1, "the.answer");
    for(size_t i = 0; i < sizeof(expected) / sizeof(expected[0]); i++) {
        rvi.attributeId = expected[i].attributeId;
        attributeMaskRecorded = false;
        UA_DataValue dv = UA_Server_read(server, &rvi, UA_TIMESTAMPSTORETURN_NEITHER);
        UA_DataValue_clear(&dv);
        ck_assert(attributeMaskRecorded);
        ck_assert_uint_eq(recordedAttributeMask, expected[i].attributeMask);
    }

    ns->getNode = originalGetNode;
} END_TEST

/* AccessLevel vs. UserAccessLevel precedence. The admin session bypasses both
 * checks, so these tests go through a regular (non-admin) session. The
 * UserAccessLevel returned by the AccessControl plugin is set per test. */
static UA_Byte testUserAccessLevel = 0xFF;

static UA_Byte
getTestUserAccessLevel(UA_Server *server_, UA_AccessControl *ac,
                       const UA_NodeId *sessionId, void *sessionContext,
                       const UA_NodeId *nodeId, void *nodeContext) {
    return testUserAccessLevel;
}

#define accessLevelNodeId UA_NODEID_STRING(1, "accesslevel.var")

static void
addAccessLevelVariable(UA_Byte accessLevel, UA_Byte userAccessLevel) {
    UA_VariableAttributes vattr = UA_VariableAttributes_default;
    UA_Int32 v = 42;
    UA_Variant_setScalar(&vattr.value, &v, &UA_TYPES[UA_TYPES_INT32]);
    vattr.accessLevel = accessLevel;
    vattr.displayName = UA_LOCALIZEDTEXT("en-US", "accesslevel");
    UA_StatusCode retval =
        UA_Server_addVariableNode(server, accessLevelNodeId,
                                  UA_NODEID_NUMERIC(0, UA_NS0ID_OBJECTSFOLDER),
                                  UA_NODEID_NUMERIC(0, UA_NS0ID_ORGANIZES),
                                  UA_QUALIFIEDNAME(1, "accesslevel"),
                                  UA_NODEID_NUMERIC(0, UA_NS0ID_BASEDATAVARIABLETYPE),
                                  vattr, NULL, NULL);
    ck_assert_uint_eq(retval, UA_STATUSCODE_GOOD);

    testUserAccessLevel = userAccessLevel;
    UA_Server_getConfig(server)->accessControl.getUserAccessLevel = getTestUserAccessLevel;
}

static UA_StatusCode
readValueAsUser(void) {
    UA_Session session;
    UA_Session_init(&session);
    UA_ReadValueId rvi;
    UA_ReadValueId_init(&rvi);
    rvi.nodeId = accessLevelNodeId;
    rvi.attributeId = UA_ATTRIBUTEID_VALUE;
    lockServer(server);
    UA_DataValue dv = readWithSession(server, &session, &rvi,
                                      UA_TIMESTAMPSTORETURN_NEITHER);
    UA_Session_clear(&session, server);
    unlockServer(server);
    UA_StatusCode res = dv.hasStatus ? dv.status : UA_STATUSCODE_GOOD;
    if(res == UA_STATUSCODE_GOOD)
        ck_assert(dv.hasValue);
    UA_DataValue_clear(&dv);
    return res;
}

static UA_StatusCode
writeValueAsUser(UA_StatusCode status, UA_DateTime sourceTimestamp) {
    UA_Session session;
    UA_Session_init(&session);
    UA_Int32 v = 23;
    UA_WriteValue wv;
    UA_WriteValue_init(&wv);
    wv.nodeId = accessLevelNodeId;
    wv.attributeId = UA_ATTRIBUTEID_VALUE;
    UA_Variant_setScalar(&wv.value.value, &v, &UA_TYPES[UA_TYPES_INT32]);
    wv.value.hasValue = true;
    if(status != UA_STATUSCODE_GOOD) {
        wv.value.hasStatus = true;
        wv.value.status = status;
    }
    if(sourceTimestamp != 0) {
        wv.value.hasSourceTimestamp = true;
        wv.value.sourceTimestamp = sourceTimestamp;
    }
    UA_StatusCode res = UA_STATUSCODE_GOOD;
    lockServer(server);
    Operation_Write(server, &session, &wv, &res);
    UA_Session_clear(&session, server);
    unlockServer(server);
    return res;
}

START_TEST(ReadValue_AccessLevelNotReadable) {
    /* AccessLevel denies reading -> Bad_NotReadable, regardless of the
     * UserAccessLevel */
    addAccessLevelVariable(UA_ACCESSLEVELMASK_WRITE, 0xFF);
    ck_assert_uint_eq(readValueAsUser(), UA_STATUSCODE_BADNOTREADABLE);
    testUserAccessLevel = 0;
    ck_assert_uint_eq(readValueAsUser(), UA_STATUSCODE_BADNOTREADABLE);
} END_TEST

START_TEST(ReadValue_UserAccessLevelNotReadable) {
    addAccessLevelVariable(UA_ACCESSLEVELMASK_READ, UA_ACCESSLEVELMASK_WRITE);
    ck_assert_uint_eq(readValueAsUser(), UA_STATUSCODE_BADUSERACCESSDENIED);
} END_TEST

START_TEST(ReadValue_Readable) {
    addAccessLevelVariable(UA_ACCESSLEVELMASK_READ, UA_ACCESSLEVELMASK_READ);
    ck_assert_uint_eq(readValueAsUser(), UA_STATUSCODE_GOOD);
} END_TEST

START_TEST(WriteValue_AccessLevelNotWritable) {
    /* AccessLevel denies writing -> Bad_NotWritable, regardless of the
     * UserAccessLevel */
    addAccessLevelVariable(UA_ACCESSLEVELMASK_READ, 0xFF);
    ck_assert_uint_eq(writeValueAsUser(UA_STATUSCODE_GOOD, 0),
                      UA_STATUSCODE_BADNOTWRITABLE);
    testUserAccessLevel = 0;
    ck_assert_uint_eq(writeValueAsUser(UA_STATUSCODE_GOOD, 0),
                      UA_STATUSCODE_BADNOTWRITABLE);
} END_TEST

START_TEST(WriteValue_UserAccessLevelNotWritable) {
    addAccessLevelVariable(UA_ACCESSLEVELMASK_READ | UA_ACCESSLEVELMASK_WRITE,
                           UA_ACCESSLEVELMASK_READ);
    ck_assert_uint_eq(writeValueAsUser(UA_STATUSCODE_GOOD, 0),
                      UA_STATUSCODE_BADUSERACCESSDENIED);
} END_TEST

START_TEST(WriteValue_Writable) {
    addAccessLevelVariable(UA_ACCESSLEVELMASK_READ | UA_ACCESSLEVELMASK_WRITE,
                           UA_ACCESSLEVELMASK_READ | UA_ACCESSLEVELMASK_WRITE);
    ck_assert_uint_eq(writeValueAsUser(UA_STATUSCODE_GOOD, 0), UA_STATUSCODE_GOOD);
} END_TEST

START_TEST(WriteValue_StatusWrite) {
    const UA_Byte rw = UA_ACCESSLEVELMASK_READ | UA_ACCESSLEVELMASK_WRITE;
    /* AccessLevel lacks StatusWrite */
    addAccessLevelVariable(rw, 0xFF);
    ck_assert_uint_eq(writeValueAsUser(UA_STATUSCODE_UNCERTAIN, 0),
                      UA_STATUSCODE_BADWRITENOTSUPPORTED);

    /* AccessLevel allows StatusWrite, UserAccessLevel does not */
    UA_Byte al = rw | UA_ACCESSLEVELMASK_STATUSWRITE;
    ck_assert_uint_eq(UA_Server_writeAccessLevel(server, accessLevelNodeId, al),
                      UA_STATUSCODE_GOOD);
    testUserAccessLevel = rw;
    ck_assert_uint_eq(writeValueAsUser(UA_STATUSCODE_UNCERTAIN, 0),
                      UA_STATUSCODE_BADUSERACCESSDENIED);

    /* Both allow StatusWrite */
    testUserAccessLevel = al;
    ck_assert_uint_eq(writeValueAsUser(UA_STATUSCODE_UNCERTAIN, 0),
                      UA_STATUSCODE_GOOD);
} END_TEST

START_TEST(DataTypeAttributeRejectsInvalidNodeId) {
    /* A variable constrained by BaseDataType with no value: compatibleDataTypes()
     * accepts any non-null NodeId and the current-value check is skipped, which
     * is exactly the case where the missing NodeClass check shows. Previously an
     * unknown NodeId or an Object node was stored in the attribute. */
    UA_VariableAttributes attr = UA_VariableAttributes_default;
    attr.displayName = UA_LOCALIZEDTEXT("en-US", "datatype probe");
    attr.valueRank = UA_VALUERANK_SCALAR;
    attr.dataType = UA_NODEID_NUMERIC(0, UA_NS0ID_BASEDATATYPE);
    attr.accessLevel = UA_ACCESSLEVELMASK_READ | UA_ACCESSLEVELMASK_WRITE;
    UA_NodeId id;
    UA_NodeId_init(&id);
    UA_StatusCode res = UA_Server_addVariableNode(
        server, UA_NODEID_STRING(1, "datatype.probe"),
        UA_NODEID_NUMERIC(0, UA_NS0ID_OBJECTSFOLDER),
        UA_NODEID_NUMERIC(0, UA_NS0ID_ORGANIZES),
        UA_QUALIFIEDNAME(1, "datatype probe"),
        UA_NODEID_NUMERIC(0, UA_NS0ID_BASEDATAVARIABLETYPE),
        attr, NULL, &id);
    ck_assert_uint_eq(res, UA_STATUSCODE_GOOD);

    UA_ReadValueId read;
    UA_ReadValueId_init(&read);
    read.nodeId = id;
    read.attributeId = UA_ATTRIBUTEID_DATATYPE;
    UA_DataValue before =
        UA_Server_read(server, &read, UA_TIMESTAMPSTORETURN_NEITHER);
    ck_assert_uint_eq(before.status, UA_STATUSCODE_GOOD);

    UA_NodeId invalid[2];
    invalid[0] = UA_NODEID_NUMERIC(1, 9999);                   /* unknown node */
    invalid[1] = UA_NODEID_NUMERIC(0, UA_NS0ID_OBJECTSFOLDER); /* not a DataType */

    for(size_t i = 0; i < 2; i++) {
        UA_WriteValue wv;
        UA_WriteValue_init(&wv);
        wv.nodeId = id;
        wv.attributeId = UA_ATTRIBUTEID_DATATYPE;
        UA_Variant_setScalar(&wv.value.value, &invalid[i],
                             &UA_TYPES[UA_TYPES_NODEID]);
        wv.value.hasValue = true;
        ck_assert_uint_eq(UA_Server_write(server, &wv),
                          UA_STATUSCODE_BADTYPEMISMATCH);

        UA_DataValue after =
            UA_Server_read(server, &read, UA_TIMESTAMPSTORETURN_NEITHER);
        ck_assert_uint_eq(after.status, UA_STATUSCODE_GOOD);
        ck_assert(UA_Variant_equal(&after.value, &before.value));
        UA_DataValue_clear(&after);
    }

    /* Control: Int32 is an existing DataType node and matches the value. */
    UA_NodeId int32 = UA_TYPES[UA_TYPES_INT32].typeId;
    UA_WriteValue wv;
    UA_WriteValue_init(&wv);
    wv.nodeId = id;
    wv.attributeId = UA_ATTRIBUTEID_DATATYPE;
    UA_Variant_setScalar(&wv.value.value, &int32, &UA_TYPES[UA_TYPES_NODEID]);
    wv.value.hasValue = true;
    ck_assert_uint_eq(UA_Server_write(server, &wv), UA_STATUSCODE_GOOD);

    UA_DataValue after =
        UA_Server_read(server, &read, UA_TIMESTAMPSTORETURN_NEITHER);
    ck_assert_uint_eq(after.status, UA_STATUSCODE_GOOD);
    ck_assert(UA_NodeId_equal((UA_NodeId*)after.value.data, &int32));
    UA_DataValue_clear(&after);
    UA_DataValue_clear(&before);
    UA_NodeId_clear(&id);
} END_TEST

START_TEST(AddVariableChecksEffectiveDataType) {
    UA_NodeId node = UA_NODEID_NUMERIC(1, 9310);
    UA_VariableAttributes attr = UA_VariableAttributes_default;
    attr.dataType = UA_NS0ID(BASEOBJECTTYPE);
    ck_assert_uint_eq(UA_Server_addVariableNode(
        server, node, UA_NS0ID(OBJECTSFOLDER), UA_NS0ID(ORGANIZES),
        UA_QUALIFIEDNAME(1, "Variable"), UA_NS0ID(BASEDATAVARIABLETYPE),
        attr, NULL, NULL), UA_STATUSCODE_BADTYPEMISMATCH);

    attr.dataType = UA_NODEID_NULL;
    ck_assert_uint_eq(UA_Server_addVariableNode(
        server, node, UA_NS0ID(OBJECTSFOLDER), UA_NS0ID(ORGANIZES),
        UA_QUALIFIEDNAME(1, "Variable"), UA_NS0ID(BASEDATAVARIABLETYPE),
        attr, NULL, NULL), UA_STATUSCODE_GOOD);
    UA_NodeId effective;
    UA_NodeId_init(&effective);
    UA_NodeId base = UA_NS0ID(BASEDATATYPE);
    ck_assert_uint_eq(UA_Server_readDataType(server, node, &effective), UA_STATUSCODE_GOOD);
    ck_assert(UA_NodeId_equal(&effective, &base));
    UA_NodeId_clear(&effective);
} END_TEST

START_TEST(WriteValue_TimestampWrite) {
    const UA_Byte rw = UA_ACCESSLEVELMASK_READ | UA_ACCESSLEVELMASK_WRITE;
    const UA_DateTime ts = UA_DateTime_now();
    /* AccessLevel lacks TimestampWrite */
    addAccessLevelVariable(rw, 0xFF);
    ck_assert_uint_eq(writeValueAsUser(UA_STATUSCODE_GOOD, ts),
                      UA_STATUSCODE_BADWRITENOTSUPPORTED);

    /* AccessLevel allows TimestampWrite, UserAccessLevel does not */
    UA_Byte al = rw | UA_ACCESSLEVELMASK_TIMESTAMPWRITE;
    ck_assert_uint_eq(UA_Server_writeAccessLevel(server, accessLevelNodeId, al),
                      UA_STATUSCODE_GOOD);
    testUserAccessLevel = rw;
    ck_assert_uint_eq(writeValueAsUser(UA_STATUSCODE_GOOD, ts),
                      UA_STATUSCODE_BADUSERACCESSDENIED);

    /* Both allow TimestampWrite */
    testUserAccessLevel = al;
    ck_assert_uint_eq(writeValueAsUser(UA_STATUSCODE_GOOD, ts), UA_STATUSCODE_GOOD);
} END_TEST

START_TEST(MinimumSamplingIntervalInvalidValueRejectedOnWrite) {
    /* MinimumSamplingInterval is a Duration: -1 (indeterminate) or a
     * non-negative finite value. An accepted +inf later propagates into the
     * sampling interval of MonitoredItems and makes their creation fail with
     * BadInternalError. */
    UA_NodeId id = UA_NODEID_STRING(1, "the.answer");
    /* Non-const: UA_Variant_setScalar takes an unqualified pointer and a
     * cast from const would trip -Werror=cast-qual in the CI matrix. */
    UA_Double invalid[] = {INFINITY, NAN, -5.0, -0.5};
    for(size_t i = 0; i < sizeof(invalid) / sizeof(invalid[0]); i++) {
        UA_WriteValue wv;
        UA_WriteValue_init(&wv);
        wv.nodeId = id;
        wv.attributeId = UA_ATTRIBUTEID_MINIMUMSAMPLINGINTERVAL;
        UA_Variant_setScalar(&wv.value.value, (void*)&invalid[i],
                             &UA_TYPES[UA_TYPES_DOUBLE]);
        wv.value.hasValue = true;
        ck_assert_uint_eq(UA_Server_write(server, &wv),
                          UA_STATUSCODE_BADOUTOFRANGE);
        UA_Double back = -123.0;
        ck_assert_uint_eq(UA_Server_readMinimumSamplingInterval(server, id, &back),
                          UA_STATUSCODE_GOOD);
        ck_assert(back == 0.0);
    }

    /* Indeterminate, continuous, and a positive interval remain valid. */
    UA_Double valid[] = {-1.0, 0.0, 250.0};
    for(size_t i = 0; i < sizeof(valid) / sizeof(valid[0]); i++) {
        UA_WriteValue wv;
        UA_WriteValue_init(&wv);
        wv.nodeId = id;
        wv.attributeId = UA_ATTRIBUTEID_MINIMUMSAMPLINGINTERVAL;
        UA_Variant_setScalar(&wv.value.value, (void*)&valid[i],
                             &UA_TYPES[UA_TYPES_DOUBLE]);
        wv.value.hasValue = true;
        ck_assert_uint_eq(UA_Server_write(server, &wv), UA_STATUSCODE_GOOD);
        UA_Double back = -123.0;
        ck_assert_uint_eq(UA_Server_readMinimumSamplingInterval(server, id, &back),
                          UA_STATUSCODE_GOOD);
        ck_assert(back == valid[i]);
    }
} END_TEST

START_TEST(MinimumSamplingIntervalInvalidValueRejectedOnAddNode) {
    const UA_Double invalid[] = {INFINITY, NAN, -5.0};
    for(size_t i = 0; i < sizeof(invalid) / sizeof(invalid[0]); i++) {
        UA_VariableAttributes attr = UA_VariableAttributes_default;
        attr.minimumSamplingInterval = invalid[i];
        attr.displayName = UA_LOCALIZEDTEXT("en-US", "msi invalid");
        UA_NodeId outId;
        UA_NodeId_init(&outId);
        UA_StatusCode res = UA_Server_addVariableNode(
            server, UA_NODEID_NUMERIC(1, 9300),
            UA_NODEID_NUMERIC(0, UA_NS0ID_OBJECTSFOLDER),
            UA_NODEID_NUMERIC(0, UA_NS0ID_ORGANIZES),
            UA_QUALIFIEDNAME(1, "msi invalid"),
            UA_NODEID_NUMERIC(0, UA_NS0ID_BASEDATAVARIABLETYPE),
            attr, NULL, &outId);
        ck_assert_uint_eq(res, UA_STATUSCODE_BADOUTOFRANGE);
        UA_NodeId check;
        UA_NodeId_init(&check);
        ck_assert_uint_eq(UA_Server_readNodeId(
                              server, UA_NODEID_NUMERIC(1, 9300), &check),
                          UA_STATUSCODE_BADNODEIDUNKNOWN);
        UA_NodeId_clear(&check);
        UA_NodeId_clear(&outId);
    }

    const UA_Double valid[] = {-1.0, 0.0, 250.0};
    for(size_t i = 0; i < sizeof(valid) / sizeof(valid[0]); i++) {
        UA_VariableAttributes attr = UA_VariableAttributes_default;
        attr.minimumSamplingInterval = valid[i];
        attr.displayName = UA_LOCALIZEDTEXT("en-US", "msi valid");
        UA_NodeId id = UA_NODEID_NUMERIC(1, 9301 + (UA_UInt32)i);
        ck_assert_uint_eq(UA_Server_addVariableNode(
            server, id, UA_NODEID_NUMERIC(0, UA_NS0ID_OBJECTSFOLDER),
            UA_NODEID_NUMERIC(0, UA_NS0ID_ORGANIZES),
            UA_QUALIFIEDNAME(1, "msi valid"),
            UA_NODEID_NUMERIC(0, UA_NS0ID_BASEDATAVARIABLETYPE),
            attr, NULL, NULL), UA_STATUSCODE_GOOD);
        UA_Double back = -123.0;
        ck_assert_uint_eq(UA_Server_readMinimumSamplingInterval(server, id, &back),
                          UA_STATUSCODE_GOOD);
        ck_assert(back == valid[i]);
    }
} END_TEST

static Suite * testSuite_services_attributes(void) {
    Suite *s = suite_create("services_attributes_read");

    TCase *tc_readSingleAttributes = tcase_create("readSingleAttributes");
    tcase_add_checked_fixture(tc_readSingleAttributes, setup, teardown);
    tcase_add_test(tc_readSingleAttributes, ReadSingleAttributeValueWithoutTimestamp);
    tcase_add_test(tc_readSingleAttributes, ReadSingleServerAttribute);
    tcase_add_test(tc_readSingleAttributes, ReadSingleAttributeValueRangeWithoutTimestamp);
    tcase_add_test(tc_readSingleAttributes, ReadSingleAttributeNodeIdWithoutTimestamp);
    tcase_add_test(tc_readSingleAttributes, ReadSingleAttributeNodeClassWithoutTimestamp);
    tcase_add_test(tc_readSingleAttributes, ReadSingleAttributeBrowseNameWithoutTimestamp);
    tcase_add_test(tc_readSingleAttributes, ReadSingleAttributeDisplayNameWithoutTimestamp);
    tcase_add_test(tc_readSingleAttributes, ReadDisplayNameWithTwoByteLocale);
    tcase_add_test(tc_readSingleAttributes, ReadSingleAttributeDescriptionWithoutTimestamp);
    tcase_add_test(tc_readSingleAttributes, ReadSingleAttributeWriteMaskWithoutTimestamp);
    tcase_add_test(tc_readSingleAttributes, ReadSingleAttributeUserWriteMaskWithoutTimestamp);
    tcase_add_test(tc_readSingleAttributes, ReadSingleAttributeIsAbstractWithoutTimestamp);
    tcase_add_test(tc_readSingleAttributes, ReadSingleAttributeSymmetricWithoutTimestamp);
    tcase_add_test(tc_readSingleAttributes, ReadSingleAttributeInverseNameWithoutTimestamp);
    tcase_add_test(tc_readSingleAttributes, ReadSingleAttributeContainsNoLoopsWithoutTimestamp);
    tcase_add_test(tc_readSingleAttributes, ReadSingleAttributeEventNotifierWithoutTimestamp);
    tcase_add_test(tc_readSingleAttributes, ReadSingleAttributeDataTypeWithoutTimestamp);
    tcase_add_test(tc_readSingleAttributes, ReadSingleAttributeValueRankWithoutTimestamp);
    tcase_add_test(tc_readSingleAttributes, ReadSingleAttributeArrayDimensionsWithoutTimestamp);
    tcase_add_test(tc_readSingleAttributes, ReadSingleAttributeAccessLevelWithoutTimestamp);
    tcase_add_test(tc_readSingleAttributes, ReadSingleAttributeAccessLevelExWithoutTimestamp);
    tcase_add_test(tc_readSingleAttributes, ReadSingleAttributeUserAccessLevelWithoutTimestamp);
    tcase_add_test(tc_readSingleAttributes, ReadSingleAttributeMinimumSamplingIntervalWithoutTimestamp);
    tcase_add_test(tc_readSingleAttributes, ReadSingleAttributeHistorizingWithoutTimestamp);
    tcase_add_test(tc_readSingleAttributes, ReadSingleAttributeExecutableWithoutTimestamp);
    tcase_add_test(tc_readSingleAttributes, ReadSingleAttributeUserExecutableWithoutTimestamp);
    tcase_add_test(tc_readSingleAttributes, ReadSingleDataSourceAttributeValueWithoutTimestamp);
    tcase_add_test(tc_readSingleAttributes, ReadSingleDataSourceAttributeValueEmptyWithoutTimestamp);
    tcase_add_test(tc_readSingleAttributes, ReadSingleDataSourceAttributeDataTypeWithoutTimestamp);
    tcase_add_test(tc_readSingleAttributes, ReadSingleDataSourceAttributeArrayDimensionsWithoutTimestamp);
    tcase_add_test(tc_readSingleAttributes, ReadSingleAttributeServerTimestampOnError);
    tcase_add_test(tc_readSingleAttributes, ReadSingleAttributeSourceTimestampOnValueError);
    tcase_add_test(tc_readSingleAttributes, ReadSingleAttributeDataTypeDefinitionWithoutTimestamp);
    tcase_add_test(tc_readSingleAttributes,
                   ReadSingleAttributeDataTypeDefinitionForSimpleType);
#ifdef UA_ENABLE_TYPEDESCRIPTION
    tcase_add_test(tc_readSingleAttributes,
                   ReadStructureDataTypeDefinitionOwnsTransferredContent);
    tcase_add_test(tc_readSingleAttributes,
                   ReadEnumDataTypeDefinitionOwnsTransferredContent);
    tcase_add_test(tc_readSingleAttributes,
                   ReadStructureDataTypeDefinitionBaseDataType);
#endif
    tcase_add_test(tc_readSingleAttributes, ReadSingleAttributeValueWithExternalSource);
    tcase_add_loop_test(tc_readSingleAttributes, ReadSingleAttributeOutOfRange, 0, 3);

    suite_add_tcase(s, tc_readSingleAttributes);

    TCase *tc_writeSingleAttributes = tcase_create("writeSingleAttributes");
    tcase_add_checked_fixture(tc_writeSingleAttributes, setup, teardown);
    tcase_add_test(tc_writeSingleAttributes, WriteSingleAttributeNodeId);
    tcase_add_test(tc_writeSingleAttributes, WriteSingleAttributeNodeclass);
    tcase_add_test(tc_writeSingleAttributes, WriteSingleAttributeBrowseName);
    tcase_add_test(tc_writeSingleAttributes, WriteSingleAttributeDisplayName);
    tcase_add_test(tc_writeSingleAttributes, WriteSingleAttributeDescription);
    tcase_add_test(tc_writeSingleAttributes, WriteSingleAttributeWriteMask);
    tcase_add_test(tc_writeSingleAttributes, WriteSingleAttributeIsAbstract);
    tcase_add_test(tc_writeSingleAttributes, WriteSingleAttributeSymmetric);
    tcase_add_test(tc_writeSingleAttributes, WriteSingleAttributeInverseName);
    tcase_add_test(tc_writeSingleAttributes, WriteSingleAttributeContainsNoLoops);
    tcase_add_test(tc_writeSingleAttributes, WriteSingleAttributeEventNotifier);
    tcase_add_test(tc_writeSingleAttributes, WriteSingleAttributeValue);
    tcase_add_test(tc_writeSingleAttributes, WriteSingleAttributeValueWithServerTimestamp);
    tcase_add_test(tc_writeSingleAttributes, WriteSingleAttributeValueEnum);
    tcase_add_test(tc_writeSingleAttributes, WriteSingleAttributeStringToByteArray);
    tcase_add_test(tc_writeSingleAttributes, WriteSingleAttributeDataType);
    tcase_add_test(tc_writeSingleAttributes, WriteSingleAttributeValueRangeFromScalar);
    tcase_add_test(tc_writeSingleAttributes, WriteSingleAttributeValueRangeFromArray);
    tcase_add_test(tc_writeSingleAttributes, WriteSingleAttributeValueRangeExceedsArray);
    tcase_add_test(tc_writeSingleAttributes, WriteSingleAttributeValueRank);
    tcase_add_test(tc_writeSingleAttributes, WriteSingleAttributeValueRankRejectsUndefined);
    tcase_add_test(tc_writeSingleAttributes, WriteSingleAttributeArrayDimensions);
    tcase_add_test(tc_writeSingleAttributes, WriteSingleAttributeAccessLevel);
    tcase_add_test(tc_writeSingleAttributes, WriteSingleAttributeAccessLevelEx);
    tcase_add_test(tc_writeSingleAttributes, WriteSingleAttributeMinimumSamplingInterval);
    tcase_add_test(tc_writeSingleAttributes, WriteSingleAttributeHistorizing);
    tcase_add_test(tc_writeSingleAttributes, WriteSingleAttributeExecutable);
    tcase_add_test(tc_writeSingleAttributes, WriteSingleDataSourceAttributeValue);
    tcase_add_test(tc_writeSingleAttributes,
                   SwitchDataSourceToInternalDoesNotRead);

    suite_add_tcase(s, tc_writeSingleAttributes);

    TCase *tc_minimumSamplingInterval =
        tcase_create("minimumSamplingInterval");
    tcase_add_checked_fixture(tc_minimumSamplingInterval, setup, teardown);
    tcase_add_test(tc_minimumSamplingInterval,
                   MinimumSamplingIntervalInvalidValueRejectedOnWrite);
    tcase_add_test(tc_minimumSamplingInterval,
                   MinimumSamplingIntervalInvalidValueRejectedOnAddNode);
    suite_add_tcase(s, tc_minimumSamplingInterval);

    TCase *tc_permissions = tcase_create("Attribute write permissions");
    tcase_add_checked_fixture(tc_permissions, setupPermissionWrites, teardownPermissionWrites);
    tcase_add_loop_test(tc_permissions, attributeWritePermissionPreservesRejectedValue,
                       0, 4 * (int)(sizeof(permissionAttributes) / sizeof(permissionAttributes[0])));
    tcase_add_loop_test(tc_permissions, valueStatusAndTimestampNeedSeparatePermission, 0, 8);
    suite_add_tcase(s, tc_permissions);

    TCase *tc_dataType = tcase_create("dataTypeAttribute");
    tcase_add_checked_fixture(tc_dataType, setup, teardown);
    tcase_add_test(tc_dataType, DataTypeAttributeRejectsInvalidNodeId);
    tcase_add_test(tc_dataType, AddVariableChecksEffectiveDataType);
    suite_add_tcase(s, tc_dataType);

    TCase *tc_localization = tcase_create("localization");
    tcase_add_checked_fixture(tc_localization, setup, teardown);
    tcase_add_test(tc_localization, CheckDisplayNameLocalization);
    tcase_add_test(tc_localization, CheckDescriptionLocalization);
    tcase_add_test(tc_localization, CheckNullAndEmptyLocale);
    suite_add_tcase(s, tc_localization);

    TCase *tc_ext = tcase_create("extendedCoverage");
    tcase_add_checked_fixture(tc_ext, setup, teardown);
    tcase_add_test(tc_ext, ReadObjectProperty);
    tcase_add_test(tc_ext, ReadObjectProperty_NotFound);
    tcase_add_test(tc_ext, WriteObjectProperty);
    tcase_add_test(tc_ext, WriteObjectProperty_NotFound);
    tcase_add_test(tc_ext, WriteObjectProperty_Scalar);
    tcase_add_test(tc_ext, WriteDataValue);
    tcase_add_test(tc_ext, WriteDataValueUncertainStatus);
    tcase_add_test(tc_ext, WriteDisplayName_Success);
    tcase_add_test(tc_ext, WriteDescription_Success);
    tcase_add_test(tc_ext, WriteWriteMask_Success);
    tcase_add_test(tc_ext, WriteEventNotifier_Success);
    tcase_add_test(tc_ext, WriteMinimumSamplingInterval_Success);
    tcase_add_test(tc_ext, WriteHistorizing_Success);
    tcase_add_test(tc_ext, WriteAccessLevel_Success);
    tcase_add_test(tc_ext, WriteAccessLevelEx_Success);
    tcase_add_test(tc_ext, WriteExecutable_Success);
    tcase_add_test(tc_ext, WriteIsAbstract_Success);
    tcase_add_test(tc_ext, WriteInverseName_Success);
    tcase_add_test(tc_ext, ReadSingleAttributeValue_InvalidNode);
    tcase_add_test(tc_ext, WriteSingleAttributeValue_InvalidNode);
    suite_add_tcase(s, tc_ext);

    /* Additional error-path / edge-case coverage for src/server/ua_services_attribute.c.
     * The setup() fixture already installs a server, a variable, an enum variable,
     * a data-source variable, an array variable and a Demo object with three
     * properties (Integer, Float, String), so we can drive the public read/write
     * surface end-to-end. */
    TCase *tc_attr_edge = tcase_create("Attribute edge cases");
    tcase_add_checked_fixture(tc_attr_edge, setup, teardown);
    tcase_add_test(tc_attr_edge, ReadUnknownAttribute_returnsError);
    tcase_add_test(tc_attr_edge, ReadAccessLevel_adminSession_isFull);
    tcase_add_test(tc_attr_edge, WriteObjectProperty_scalar_NotFound_returnsError);
    tcase_add_test(tc_attr_edge, ReadSingleAttributeRange_invalidNode_returnsError);
    tcase_add_test(tc_attr_edge, ReadSingleAttributeInvalidAttributeId_returnsError);
    tcase_add_test(tc_attr_edge, ReadSingleAttributeUserWriteMaskViaPublicAPI);
    tcase_add_test(tc_attr_edge, ReadSingleAttributeInverseNameOnNonReference);
    tcase_add_test(tc_attr_edge, ReadSingleAttributeContainsNoLoopsOnNonReference);
    tcase_add_test(tc_attr_edge, ReadSingleAttributeSymmetricOnNonReference);
    tcase_add_test(tc_attr_edge, ReadSingleAttributeIsAbstractOnNonAbstract);
    suite_add_tcase(s, tc_attr_edge);

    TCase *tc_attributeMask = tcase_create("attributeMask");
    tcase_add_checked_fixture(tc_attributeMask, setup, teardown);
    tcase_add_test(tc_attributeMask, ReadRequestsAttributeFromNodestore);
    suite_add_tcase(s, tc_attributeMask);

    TCase *tc_accessLevel = tcase_create("accessLevel");
    tcase_add_checked_fixture(tc_accessLevel, setup, teardown);
    tcase_add_test(tc_accessLevel, ReadValue_AccessLevelNotReadable);
    tcase_add_test(tc_accessLevel, ReadValue_UserAccessLevelNotReadable);
    tcase_add_test(tc_accessLevel, ReadValue_Readable);
    tcase_add_test(tc_accessLevel, WriteValue_AccessLevelNotWritable);
    tcase_add_test(tc_accessLevel, WriteValue_UserAccessLevelNotWritable);
    tcase_add_test(tc_accessLevel, WriteValue_Writable);
    tcase_add_test(tc_accessLevel, WriteValue_StatusWrite);
    tcase_add_test(tc_accessLevel, WriteValue_TimestampWrite);
    suite_add_tcase(s, tc_accessLevel);

    return s;
}

int main(void) {

    int number_failed = 0;
    Suite *s;
    s = testSuite_services_attributes();
    SRunner *sr = srunner_create(s);
    srunner_set_fork_status(sr, CK_NOFORK);
    srunner_run_all(sr, CK_NORMAL);

    number_failed += srunner_ntests_failed(sr);
    srunner_free(sr);
    return (number_failed == 0) ? EXIT_SUCCESS : EXIT_FAILURE;
}


#ifdef __clang__
#pragma clang diagnostic pop
#endif
