/* This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/. */

#include <open62541/server_config_default.h>

#include "server/ua_server_internal.h"
#include "server/ua_services.h"
#include "test_helpers.h"

#include <check.h>
#include <stdio.h>
#include <stdlib.h>
#include <time.h>

static UA_Server *server = NULL;
static void *sessionCalled = (void *)1;
static void *nodeCalled = (void *)2;
static UA_Int32 handleCalled = 0;

typedef enum {
    EARLY_TEST_NONE,
    EARLY_TEST_PHASES,
    EARLY_TEST_AUTO_CHILD,
    EARLY_TEST_PRECREATE_CHILD
} EarlyTestMode;

static EarlyTestMode earlyTestMode;
static UA_NodeId earlyTargetId;
static UA_NodeId earlyChildId;
static UA_UInt32 earlySequence;
static UA_UInt32 rootEarlySequence;
static UA_UInt32 typeEarlySequence;
static UA_UInt32 childEarlySequence;
static UA_UInt32 childConstructorSequence;
static UA_UInt32 rootConstructorSequence;
static UA_UInt32 typeConstructorSequence;
static void *lateConstructorContext;
static UA_Boolean earlyChildWasAbsent;
static UA_Boolean constructorSawChild;
static UA_Boolean earlyConstructorReplacesNodeClass;

static void
countWarnings(void *context, UA_LogLevel level, UA_LogCategory category,
              const char *msg, va_list args) {
    (void)category;
    (void)msg;
    (void)args;
    if(level == UA_LOGLEVEL_WARNING)
        (*(size_t*)context)++;
}

static UA_Boolean
nodeHasBrowseName(UA_Server *server_, const UA_NodeId *nodeId,
                  const UA_QualifiedName *expected) {
    UA_QualifiedName browseName;
    UA_QualifiedName_init(&browseName);
    UA_StatusCode retval = UA_Server_readBrowseName(server_, *nodeId, &browseName);
    UA_Boolean equal = (retval == UA_STATUSCODE_GOOD &&
                        UA_QualifiedName_equal(&browseName, expected));
    UA_QualifiedName_clear(&browseName);
    return equal;
}

static UA_Boolean
targetHasChild(UA_Server *server_, UA_NodeId *childId) {
    UA_QualifiedName path = UA_QUALIFIEDNAME(1, "Value");
    UA_BrowsePathResult result =
        UA_Server_browseSimplifiedBrowsePath(server_, earlyTargetId, 1, &path);
    UA_Boolean found = (result.statusCode == UA_STATUSCODE_GOOD &&
                        result.targetsSize == 1);
    if(found && childId)
        UA_NodeId_copy(&result.targets[0].targetId.nodeId, childId);
    UA_BrowsePathResult_clear(&result);
    return found;
}

static UA_StatusCode
earlyInstantiationMethod(UA_Server *server_,
                         const UA_NodeId *sessionId, void *sessionContext,
                         const UA_NodeId *nodeId, void **nodeContext) {
    (void)sessionId;
    (void)sessionContext;

    if(earlyTestMode == EARLY_TEST_NONE)
        return UA_STATUSCODE_GOOD;

    if(UA_NodeId_equal(nodeId, &earlyTargetId)) {
        rootEarlySequence = ++earlySequence;
        if(earlyTestMode == EARLY_TEST_PHASES) {
            if(*nodeContext != (void*)0x11)
                return UA_STATUSCODE_BADINTERNALERROR;
            *nodeContext = (void*)0x22;
        }
        return UA_STATUSCODE_GOOD;
    }

    if(earlyTestMode == EARLY_TEST_AUTO_CHILD) {
        UA_QualifiedName expected = UA_QUALIFIEDNAME(1, "Value");
        if(nodeHasBrowseName(server_, nodeId, &expected))
            childEarlySequence = ++earlySequence;
    }
    return UA_STATUSCODE_GOOD;
}

static UA_StatusCode
lateInstantiationMethod(UA_Server *server_,
                        const UA_NodeId *sessionId, void *sessionContext,
                        const UA_NodeId *nodeId, void **nodeContext) {
    (void)sessionId;
    (void)sessionContext;

    if(earlyTestMode == EARLY_TEST_NONE)
        return UA_STATUSCODE_GOOD;

    if(UA_NodeId_equal(nodeId, &earlyTargetId)) {
        rootConstructorSequence = ++earlySequence;
        lateConstructorContext = *nodeContext;
        if(earlyTestMode == EARLY_TEST_PRECREATE_CHILD)
            constructorSawChild = targetHasChild(server_, NULL);
        return UA_STATUSCODE_GOOD;
    }

    if(earlyTestMode == EARLY_TEST_AUTO_CHILD) {
        UA_QualifiedName expected = UA_QUALIFIEDNAME(1, "Value");
        if(nodeHasBrowseName(server_, nodeId, &expected))
            childConstructorSequence = ++earlySequence;
    }
    return UA_STATUSCODE_GOOD;
}

static UA_StatusCode
typeEarlyInstantiationMethod(UA_Server *server_,
                             const UA_NodeId *sessionId, void *sessionContext,
                             const UA_NodeId *typeNodeId, void *typeNodeContext,
                             const UA_NodeId *nodeId, void **nodeContext) {
    (void)sessionId;
    (void)sessionContext;
    (void)typeNodeId;
    (void)typeNodeContext;

    if(!UA_NodeId_equal(nodeId, &earlyTargetId))
        return UA_STATUSCODE_GOOD;

    typeEarlySequence = ++earlySequence;
    if(earlyTestMode == EARLY_TEST_PHASES) {
        if(*nodeContext != (void*)0x22)
            return UA_STATUSCODE_BADINTERNALERROR;
        *nodeContext = (void*)0x33;
    } else if(earlyTestMode == EARLY_TEST_PRECREATE_CHILD) {
        earlyChildWasAbsent = !targetHasChild(server_, NULL);
        UA_VariableAttributes attr = UA_VariableAttributes_default;
        attr.displayName = UA_LOCALIZEDTEXT("en-US", "Value");
        return UA_Server_addVariableNode(
            server_, earlyChildId, *nodeId,
            UA_NODEID_NUMERIC(0, UA_NS0ID_HASCOMPONENT),
            UA_QUALIFIEDNAME(1, "Value"),
            UA_NODEID_NUMERIC(0, UA_NS0ID_BASEDATAVARIABLETYPE),
            attr, NULL, NULL);
    }
    return UA_STATUSCODE_GOOD;
}

static UA_StatusCode
typeLateInstantiationMethod(UA_Server *server_,
                            const UA_NodeId *sessionId, void *sessionContext,
                            const UA_NodeId *typeNodeId, void *typeNodeContext,
                            const UA_NodeId *nodeId, void **nodeContext) {
    (void)server_;
    (void)sessionId;
    (void)sessionContext;
    (void)typeNodeId;
    (void)typeNodeContext;

    if(UA_NodeId_equal(nodeId, &earlyTargetId)) {
        typeConstructorSequence = ++earlySequence;
        lateConstructorContext = *nodeContext;
    }
    return UA_STATUSCODE_GOOD;
}

static UA_StatusCode
globalInstantiationMethod(UA_Server *server_,
                          const UA_NodeId *sessionId, void *sessionContext,
                          const UA_NodeId *nodeId, void **nodeContext) {
    sessionCalled = sessionContext;
    nodeCalled = *nodeContext;
    handleCalled++;
    return UA_STATUSCODE_GOOD;
}

static UA_StatusCode
replaceVariableWithObjectEarly(UA_Server *server_,
                               const UA_NodeId *sessionId, void *sessionContext,
                               const UA_NodeId *nodeId, void **nodeContext) {
    (void)sessionId;
    (void)sessionContext;
    (void)nodeContext;
    if(!earlyConstructorReplacesNodeClass ||
       !UA_NodeId_equal(nodeId, &earlyTargetId))
        return UA_STATUSCODE_GOOD;

    earlyConstructorReplacesNodeClass = false;
    UA_StatusCode res = UA_Server_deleteNode(server_, *nodeId, true);
    if(res != UA_STATUSCODE_GOOD)
        return res;

    UA_ObjectAttributes attr = UA_ObjectAttributes_default;
    attr.displayName = UA_LOCALIZEDTEXT("en-US", "replacement object");
    return UA_Server_addObjectNode(
        server_, *nodeId, UA_NS0ID(OBJECTSFOLDER), UA_NS0ID(ORGANIZES),
        UA_QUALIFIEDNAME(1, "replacement object"), UA_NS0ID(BASEOBJECTTYPE),
        attr, NULL, NULL);
}

static UA_GlobalNodeLifecycle lifecycle;

static void setup(void) {
    server = UA_Server_newForUnitTest();
    ck_assert(server != NULL);
    UA_ServerConfig *config = UA_Server_getConfig(server);

    lifecycle.constructor = globalInstantiationMethod;
    lifecycle.destructor = NULL;
    lifecycle.createOptionalChild = NULL;
    lifecycle.generateChildNodeId = NULL;
    lifecycle.earlyConstructor = NULL;
    config->nodeLifecycle = &lifecycle;

    earlyTestMode = EARLY_TEST_NONE;
    earlyTargetId = UA_NODEID_NULL;
    earlyChildId = UA_NODEID_NULL;
    earlySequence = 0;
    rootEarlySequence = 0;
    typeEarlySequence = 0;
    childEarlySequence = 0;
    childConstructorSequence = 0;
    rootConstructorSequence = 0;
    typeConstructorSequence = 0;
    lateConstructorContext = NULL;
    earlyChildWasAbsent = false;
    constructorSawChild = false;
    earlyConstructorReplacesNodeClass = false;

    UA_Server_setAdminSessionContext(server, (void *)0x3);
}

static void teardown(void) {
    UA_Server_delete(server);
}

START_TEST(AddVariableNode) {
    /* Add a variable node to the address space */
    UA_VariableAttributes attr = UA_VariableAttributes_default;
    UA_Int32 myInteger = 42;
    UA_Variant_setScalar(&attr.value, &myInteger, &UA_TYPES[UA_TYPES_INT32]);
    attr.description = UA_LOCALIZEDTEXT("en-US","the answer");
    attr.displayName = UA_LOCALIZEDTEXT("en-US","the answer");
    UA_NodeId myIntegerNodeId = UA_NODEID_STRING(1, "the.answer");
    UA_QualifiedName myIntegerName = UA_QUALIFIEDNAME(1, "the answer");
    UA_NodeId parentNodeId = UA_NODEID_NUMERIC(0, UA_NS0ID_OBJECTSFOLDER);
    UA_NodeId parentReferenceNodeId = UA_NODEID_NUMERIC(0, UA_NS0ID_ORGANIZES);
    ck_assert_ptr_eq(sessionCalled, (void *)1);
    ck_assert_ptr_eq(nodeCalled, (void *)2);
    UA_StatusCode res =
        UA_Server_addVariableNode(server, myIntegerNodeId, parentNodeId,
                                  parentReferenceNodeId, myIntegerName,
                                  UA_NODEID_NUMERIC(0, UA_NS0ID_BASEDATAVARIABLETYPE),
                                  attr, (void *)4, NULL);
    ck_assert_int_eq(UA_STATUSCODE_GOOD, res);
    ck_assert_ptr_eq(sessionCalled, (void *)3);
    ck_assert_ptr_eq(nodeCalled, (void *)4);
} END_TEST

START_TEST(EarlyConstructorReplacesVariableWithObject) {
    earlyTargetId = UA_NODEID_STRING(1, "early-replaces-class");
    earlyConstructorReplacesNodeClass = true;
    lifecycle.earlyConstructor = replaceVariableWithObjectEarly;

    UA_VariableAttributes attr = UA_VariableAttributes_default;
    attr.displayName = UA_LOCALIZEDTEXT("en-US", "original variable");
    UA_StatusCode res = UA_Server_addVariableNode(
        server, earlyTargetId, UA_NS0ID(OBJECTSFOLDER), UA_NS0ID(ORGANIZES),
        UA_QUALIFIEDNAME(1, "original variable"), UA_NS0ID(BASEDATAVARIABLETYPE),
        attr, NULL, NULL);
    ck_assert_uint_eq(res, UA_STATUSCODE_BADNODECLASSINVALID);
} END_TEST

START_TEST(ValueRankConstraintAcceptsEquality) {
    const UA_Int32 ranks[] = {
        UA_VALUERANK_SCALAR_OR_ONE_DIMENSION,
        UA_VALUERANK_ANY,
        UA_VALUERANK_SCALAR,
        UA_VALUERANK_ONE_OR_MORE_DIMENSIONS,
        UA_VALUERANK_ONE_DIMENSION,
        UA_VALUERANK_TWO_DIMENSIONS
    };
    for(size_t i = 0; i < sizeof(ranks) / sizeof(ranks[0]); i++)
        ck_assert(compatibleValueRanks(ranks[i], ranks[i]));
} END_TEST

START_TEST(AddVariableNode_ValueRankZero) {
    UA_VariableAttributes attr = UA_VariableAttributes_default;
    attr.displayName = UA_LOCALIZEDTEXT("en-US", "Array ValueRank 0");
    attr.accessLevel = UA_ACCESSLEVELMASK_READ | UA_ACCESSLEVELMASK_WRITE;

    /* Set the variable value constraints */
    attr.dataType = UA_TYPES[UA_TYPES_DOUBLE].typeId;
    attr.valueRank = UA_VALUERANK_ONE_OR_MORE_DIMENSIONS;

    /* Set the value */
    UA_UInt32 arrayDims[1] = {2};
    UA_Double zero[2] = {0.0, 0.0};
    UA_Variant_setArray(&attr.value, zero, 2, &UA_TYPES[UA_TYPES_DOUBLE]);
    attr.value.arrayDimensions = arrayDims;
    attr.value.arrayDimensionsSize = 1;

    UA_NodeId myNodeId = UA_NODEID_STRING(1, "array0");
    UA_QualifiedName myName = UA_QUALIFIEDNAME(1, "array0");
    UA_NodeId parentNodeId = UA_NODEID_NUMERIC(0, UA_NS0ID_OBJECTSFOLDER);
    UA_NodeId parentReferenceNodeId = UA_NODEID_NUMERIC(0, UA_NS0ID_ORGANIZES);
    UA_StatusCode res =
        UA_Server_addVariableNode(server, myNodeId, parentNodeId,
                                  parentReferenceNodeId, myName,
                                  UA_NODEID_NUMERIC(0, UA_NS0ID_BASEDATAVARIABLETYPE),
                                  attr, NULL, NULL);
    ck_assert_int_eq(UA_STATUSCODE_GOOD, res);
} END_TEST

START_TEST(AddVariableNode_EmptyValueWithNonZeroValueRank) {
    UA_VariableAttributes vattr = UA_VariableAttributes_default;
    /* VariableNode with zero (unlimited dimensions */
    vattr = UA_VariableAttributes_default;
    UA_Variant_clear(&vattr.value);
    vattr.valueRank = 2;
    UA_UInt32 myIntegerDimensions2[2] = {0, 2};
    vattr.arrayDimensions = myIntegerDimensions2;
    vattr.arrayDimensionsSize = 2;
    vattr.dataType = UA_NODEID_NUMERIC(0, UA_NS0ID_INT32);
    vattr.displayName = UA_LOCALIZEDTEXT("en-US", "myarraydims");
    UA_QualifiedName myIntegerName = UA_QUALIFIEDNAME(1, "myarraydims");
    UA_NodeId myIntegerNodeId = UA_NODEID_STRING(1, "myarraydims");
    UA_NodeId parentNodeId = UA_NODEID_NUMERIC(0, UA_NS0ID_OBJECTSFOLDER);
    UA_NodeId parentReferenceNodeId = UA_NODEID_NUMERIC(0, UA_NS0ID_ORGANIZES);
    UA_StatusCode retval = UA_Server_addVariableNode(server, myIntegerNodeId, parentNodeId,
                                                     parentReferenceNodeId, myIntegerName,
                                                     UA_NODEID_NUMERIC(0, UA_NS0ID_BASEDATAVARIABLETYPE),
                                                     vattr, NULL, NULL);
    ck_assert_int_eq(retval, UA_STATUSCODE_GOOD);
} END_TEST

START_TEST(AddVariableNode_Matrix) {
    /* Add a variable node to the address space */
    UA_VariableAttributes attr = UA_VariableAttributes_default;
    attr.displayName = UA_LOCALIZEDTEXT("en-US", "Double Matrix");
    attr.accessLevel = UA_ACCESSLEVELMASK_READ | UA_ACCESSLEVELMASK_WRITE;

    attr.dataType = UA_TYPES[UA_TYPES_DOUBLE].typeId;
    attr.valueRank = UA_VALUERANK_TWO_DIMENSIONS;
    UA_UInt32 arrayDims[2] = {2, 2};
    attr.arrayDimensions = arrayDims;
    attr.arrayDimensionsSize = 2;
    UA_Double zero[4] = {0.0, 0.0, 0.0, 0.0};
    UA_Variant_setArray(&attr.value, zero, 4, &UA_TYPES[UA_TYPES_DOUBLE]);
    attr.value.arrayDimensions = arrayDims;
    attr.value.arrayDimensionsSize = 2;

    UA_NodeId myIntegerNodeId = UA_NODEID_STRING(1, "double.matrix");
    UA_QualifiedName myIntegerName = UA_QUALIFIEDNAME(1, "double matrix");
    UA_NodeId parentNodeId = UA_NODEID_NUMERIC(0, UA_NS0ID_OBJECTSFOLDER);
    UA_NodeId parentReferenceNodeId = UA_NODEID_NUMERIC(0, UA_NS0ID_ORGANIZES);
    UA_StatusCode res =
        UA_Server_addVariableNode(server, myIntegerNodeId, parentNodeId,
                                  parentReferenceNodeId, myIntegerName,
                                  UA_NODEID_NUMERIC(0, UA_NS0ID_BASEDATAVARIABLETYPE),
                                  attr, NULL, NULL);
    ck_assert_int_eq(UA_STATUSCODE_GOOD, res);
} END_TEST

START_TEST(AddVariableNode_ExtensionObject) {
        /* Add a variable node to the address space */
        UA_VariableAttributes attr = UA_VariableAttributes_default;
        attr.displayName = UA_LOCALIZEDTEXT("en-US","the extensionobject");

        /* Set an ExtensionObject with an unknown binary encoding */
        UA_ExtensionObject myExtensionObject;
        UA_ExtensionObject_init(&myExtensionObject);
        myExtensionObject.encoding = UA_EXTENSIONOBJECT_ENCODED_BYTESTRING;
        myExtensionObject.content.encoded.typeId = UA_NODEID_NUMERIC(5, 1234);
        UA_ByteString byteString = UA_BYTESTRING("String Payload as a ByteString extension");
        myExtensionObject.content.encoded.body = byteString;
        UA_Variant_setScalar(&attr.value, &myExtensionObject, &UA_TYPES[UA_TYPES_EXTENSIONOBJECT]);

        UA_NodeId myEONodeId = UA_NODEID_STRING(1, "the.extensionobject");
        UA_QualifiedName myEOName = UA_QUALIFIEDNAME(1, "the extensionobject");
        UA_NodeId parentNodeId = UA_NODEID_NUMERIC(0, UA_NS0ID_OBJECTSFOLDER);
        UA_NodeId parentReferenceNodeId = UA_NODEID_NUMERIC(0, UA_NS0ID_ORGANIZES);
        UA_StatusCode res =
            UA_Server_addVariableNode(server, myEONodeId, parentNodeId,
                                      parentReferenceNodeId, myEOName,
                                      UA_NODEID_NUMERIC(0, UA_NS0ID_BASEDATAVARIABLETYPE),
                                      attr, NULL, NULL);
        ck_assert_int_eq(UA_STATUSCODE_GOOD, res);
    } END_TEST


static UA_NodeId pointTypeId;

static void
addVariableTypeNode(void) {
    UA_VariableTypeAttributes vtAttr = UA_VariableTypeAttributes_default;
    vtAttr.dataType = UA_TYPES[UA_TYPES_DOUBLE].typeId;
    vtAttr.valueRank = UA_VALUERANK_ONE_DIMENSION;
    UA_UInt32 arrayDims[1] = {2};
    vtAttr.arrayDimensions = arrayDims;
    vtAttr.arrayDimensionsSize = 1;
    vtAttr.displayName = UA_LOCALIZEDTEXT("en-US", "2DPoint Type");

    /* a matching default value is required */
    UA_Double zero[2] = {0.0, 0.0};
    UA_Variant_setArray(&vtAttr.value, zero, 2, &UA_TYPES[UA_TYPES_DOUBLE]);

    UA_StatusCode res =
        UA_Server_addVariableTypeNode(server, UA_NODEID_NULL,
                                      UA_NODEID_NUMERIC(0, UA_NS0ID_BASEDATAVARIABLETYPE),
                                      UA_NODEID_NUMERIC(0, UA_NS0ID_HASSUBTYPE),
                                      UA_QUALIFIEDNAME(1, "2DPoint Type"), UA_NODEID_NULL,
                                      vtAttr, NULL, &pointTypeId);
    ck_assert_int_eq(UA_STATUSCODE_GOOD, res);
}

START_TEST(InstantiateVariableTypeNode) {
    addVariableTypeNode();

    /* Prepare the node attributes */
    UA_UInt32 arrayDims[1] = {2};
    UA_VariableAttributes vAttr = UA_VariableAttributes_default;
    vAttr.dataType = UA_TYPES[UA_TYPES_DOUBLE].typeId;
    vAttr.valueRank = UA_VALUERANK_ONE_DIMENSION;
    vAttr.arrayDimensions = arrayDims;
    vAttr.arrayDimensionsSize = 1;
    vAttr.displayName = UA_LOCALIZEDTEXT("en-US", "2DPoint Variable");
    vAttr.accessLevel = UA_ACCESSLEVELMASK_READ | UA_ACCESSLEVELMASK_WRITE;
    /* vAttr.value is left empty, the server instantiates with the default value */

    /* Add the node */
    UA_NodeId pointVariableId;
    UA_StatusCode res =
        UA_Server_addVariableNode(server, UA_NODEID_NULL,
                                  UA_NODEID_NUMERIC(0, UA_NS0ID_OBJECTSFOLDER),
                                  UA_NODEID_NUMERIC(0, UA_NS0ID_HASCOMPONENT),
                                  UA_QUALIFIEDNAME(1, "2DPoint Type"), pointTypeId,
                                  vAttr, NULL, &pointVariableId);
    ck_assert_int_eq(UA_STATUSCODE_GOOD, res);

    /* Was the value instantiated? */
    UA_Variant val;
    UA_Server_readValue(server, pointVariableId, &val);
    ck_assert(val.type != NULL);

    UA_Variant_clear(&val);
} END_TEST

START_TEST(InstantiateVariableTypeNodeWrongDims) {
    addVariableTypeNode();

    /* Prepare the node attributes */
    UA_UInt32 arrayDims[1] = {3}; /* This will fail as the dimensions are too big */
    UA_VariableAttributes vAttr = UA_VariableAttributes_default;
    vAttr.dataType = UA_TYPES[UA_TYPES_DOUBLE].typeId;
    vAttr.valueRank = UA_VALUERANK_ONE_DIMENSION;
    vAttr.arrayDimensions = arrayDims;
    vAttr.arrayDimensionsSize = 1;
    vAttr.displayName = UA_LOCALIZEDTEXT("en-US", "2DPoint Variable");
    vAttr.accessLevel = UA_ACCESSLEVELMASK_READ | UA_ACCESSLEVELMASK_WRITE;
    /* vAttr.value is left empty, the server instantiates with the default value */

    /* Add the node */
    UA_StatusCode res =
        UA_Server_addVariableNode(server, UA_NODEID_NULL,
                                  UA_NODEID_NUMERIC(0, UA_NS0ID_OBJECTSFOLDER),
                                  UA_NODEID_NUMERIC(0, UA_NS0ID_HASCOMPONENT),
                                  UA_QUALIFIEDNAME(1, "2DPoint Type"), pointTypeId,
                                  vAttr, NULL, NULL);
    ck_assert_int_eq(UA_STATUSCODE_BADTYPEMISMATCH, res);
} END_TEST

START_TEST(InstantiateVariableTypeNodeLessDims) {
    addVariableTypeNode();

    /* Prepare the node attributes */
    UA_UInt32 arrayDims[1] = {1}; /* This will match as the dimension
                                   * constraints are an upper bound */
    UA_VariableAttributes vAttr = UA_VariableAttributes_default;
    vAttr.dataType = UA_TYPES[UA_TYPES_DOUBLE].typeId;
    vAttr.valueRank = UA_VALUERANK_ONE_DIMENSION;
    vAttr.arrayDimensions = arrayDims;
    vAttr.arrayDimensionsSize = 1;
    vAttr.displayName = UA_LOCALIZEDTEXT("en-US", "2DPoint Variable");
    vAttr.accessLevel = UA_ACCESSLEVELMASK_READ | UA_ACCESSLEVELMASK_WRITE;

    /* vAttr.value is left empty, the server tries to instantiate with the
     * default value from the VariableType. This will fail. Then the server
     * tries to auto-generate a matching zero-value of the correct
     * dimensions. */

    size_t warnings = 0;
    UA_Logger captureLogger = {countWarnings, &warnings, NULL};
    UA_ServerConfig *config = UA_Server_getConfig(server);
    UA_Logger *originalLogger = config->logging;
    config->logging = &captureLogger;

    /* Add the node */
    UA_StatusCode res =
        UA_Server_addVariableNode(server, UA_NODEID_NULL,
                                  UA_NODEID_NUMERIC(0, UA_NS0ID_OBJECTSFOLDER),
                                  UA_NODEID_NUMERIC(0, UA_NS0ID_HASCOMPONENT),
                                  UA_QUALIFIEDNAME(1, "2DPoint Type"), pointTypeId,
                                  vAttr, NULL, NULL);
    config->logging = originalLogger;
    ck_assert_int_eq(UA_STATUSCODE_GOOD, res);
    ck_assert_uint_eq(warnings, 0);
} END_TEST

START_TEST(VariableTypeRestrictionGetsMatchingDefaultValue) {
    UA_Double parentDefault = 42.0;
    UA_VariableTypeAttributes parentAttr = UA_VariableTypeAttributes_default;
    parentAttr.displayName = UA_LOCALIZEDTEXT("en-US", "Number Parent");
    parentAttr.dataType = UA_NODEID_NUMERIC(0, UA_NS0ID_NUMBER);
    parentAttr.valueRank = UA_VALUERANK_ANY;
    UA_Variant_setScalar(&parentAttr.value, &parentDefault,
                         &UA_TYPES[UA_TYPES_DOUBLE]);

    UA_NodeId parentId;
    UA_StatusCode res =
        UA_Server_addVariableTypeNode(server, UA_NODEID_NULL,
                                      UA_NODEID_NUMERIC(0, UA_NS0ID_BASEDATAVARIABLETYPE),
                                      UA_NODEID_NUMERIC(0, UA_NS0ID_HASSUBTYPE),
                                      UA_QUALIFIEDNAME(1, "Number Parent"), UA_NODEID_NULL,
                                      parentAttr, NULL, &parentId);
    ck_assert_uint_eq(res, UA_STATUSCODE_GOOD);

    UA_VariableTypeAttributes childAttr = UA_VariableTypeAttributes_default;
    childAttr.displayName = UA_LOCALIZEDTEXT("en-US", "Float Child");
    childAttr.dataType = UA_TYPES[UA_TYPES_FLOAT].typeId;
    childAttr.valueRank = UA_VALUERANK_ANY;

    size_t warnings = 0;
    UA_Logger captureLogger = {countWarnings, &warnings, NULL};
    UA_ServerConfig *config = UA_Server_getConfig(server);
    UA_Logger *originalLogger = config->logging;
    config->logging = &captureLogger;

    UA_NodeId childId;
    res = UA_Server_addVariableTypeNode(server, UA_NODEID_NULL, parentId,
                                        UA_NODEID_NUMERIC(0, UA_NS0ID_HASSUBTYPE),
                                        UA_QUALIFIEDNAME(1, "Float Child"), UA_NODEID_NULL,
                                        childAttr, NULL, &childId);
    config->logging = originalLogger;
    ck_assert_uint_eq(res, UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(warnings, 0);

    UA_Variant value;
    UA_Variant_init(&value);
    res = UA_Server_readValue(server, childId, &value);
    ck_assert_uint_eq(res, UA_STATUSCODE_GOOD);
    ck_assert(UA_Variant_hasScalarType(&value, &UA_TYPES[UA_TYPES_FLOAT]));
    ck_assert(*(UA_Float*)value.data == 0.0f);
    UA_Variant_clear(&value);
} END_TEST

START_TEST(AddVariableNodeAdjustsEnumWireType) {
    UA_Int32 rawValue = UA_APPLICATIONTYPE_SERVER;
    UA_VariableAttributes attr = UA_VariableAttributes_default;
    attr.displayName = UA_LOCALIZEDTEXT("en-US", "Application Type");
    attr.dataType = UA_TYPES[UA_TYPES_APPLICATIONTYPE].typeId;
    UA_Variant_setScalar(&attr.value, &rawValue, &UA_TYPES[UA_TYPES_INT32]);

    UA_NodeId nodeId;
    UA_StatusCode res =
        UA_Server_addNode_begin(server, UA_NODECLASS_VARIABLE, UA_NODEID_NULL,
                                UA_NODEID_NUMERIC(0, UA_NS0ID_OBJECTSFOLDER),
                                UA_NODEID_NUMERIC(0, UA_NS0ID_HASCOMPONENT),
                                UA_QUALIFIEDNAME(1, "Application Type"),
                                UA_NODEID_NUMERIC(0, UA_NS0ID_BASEDATAVARIABLETYPE),
                                &attr, &UA_TYPES[UA_TYPES_VARIABLEATTRIBUTES],
                                NULL, &nodeId);
    ck_assert_uint_eq(res, UA_STATUSCODE_GOOD);

    UA_Variant value;
    UA_Variant_init(&value);
    res = UA_Server_readValue(server, nodeId, &value);
    ck_assert_uint_eq(res, UA_STATUSCODE_GOOD);
    ck_assert(UA_Variant_hasScalarType(&value,
                                      &UA_TYPES[UA_TYPES_APPLICATIONTYPE]));
    ck_assert_int_eq(*(UA_ApplicationType*)value.data,
                     UA_APPLICATIONTYPE_SERVER);
    UA_Variant_clear(&value);

    res = UA_Server_addNode_finish(server, nodeId);
    ck_assert_uint_eq(res, UA_STATUSCODE_GOOD);

    rawValue = UA_APPLICATIONTYPE_CLIENT;
    res = UA_Server_writeValue(server, nodeId, attr.value);
    ck_assert_uint_eq(res, UA_STATUSCODE_GOOD);
    res = UA_Server_readValue(server, nodeId, &value);
    ck_assert_uint_eq(res, UA_STATUSCODE_GOOD);
    ck_assert(UA_Variant_hasScalarType(&value, &UA_TYPES[UA_TYPES_APPLICATIONTYPE]));
    ck_assert_int_eq(*(UA_ApplicationType*)value.data, UA_APPLICATIONTYPE_CLIENT);
    UA_Variant_clear(&value);
} END_TEST

START_TEST(AddVariableNodeInheritsEnumDataType) {
    UA_Int32 rawValue = UA_IDTYPE_NUMERIC;
    UA_VariableTypeAttributes typeAttr = UA_VariableTypeAttributes_default;
    typeAttr.dataType = UA_TYPES[UA_TYPES_IDTYPE].typeId;
    typeAttr.valueRank = UA_VALUERANK_SCALAR;
    UA_Variant_setScalar(&typeAttr.value, &rawValue, &UA_TYPES[UA_TYPES_INT32]);

    UA_NodeId typeId;
    UA_StatusCode res = UA_Server_addVariableTypeNode(
        server, UA_NODEID_NULL, UA_NODEID_NUMERIC(0, UA_NS0ID_BASEDATAVARIABLETYPE),
        UA_NODEID_NUMERIC(0, UA_NS0ID_HASSUBTYPE), UA_QUALIFIEDNAME(1, "IdTypeVariable"),
        UA_NODEID_NULL, typeAttr, NULL, &typeId);
    ck_assert_uint_eq(res, UA_STATUSCODE_GOOD);

    UA_VariableAttributes attr = UA_VariableAttributes_default;
    attr.dataType = UA_NODEID_NULL;
    attr.valueRank = UA_VALUERANK_SCALAR;
    rawValue = UA_IDTYPE_STRING;
    UA_Variant_setScalar(&attr.value, &rawValue, &UA_TYPES[UA_TYPES_INT32]);

    UA_NodeId nodeId;
    res = UA_Server_addVariableNode(
        server, UA_NODEID_NULL, UA_NODEID_NUMERIC(0, UA_NS0ID_OBJECTSFOLDER),
        UA_NODEID_NUMERIC(0, UA_NS0ID_HASCOMPONENT), UA_QUALIFIEDNAME(1, "Id"),
        typeId, attr, NULL, &nodeId);
    ck_assert_uint_eq(res, UA_STATUSCODE_GOOD);

    UA_Variant value;
    UA_Variant_init(&value);
    res = UA_Server_readValue(server, nodeId, &value);
    ck_assert_uint_eq(res, UA_STATUSCODE_GOOD);
    ck_assert(UA_Variant_hasScalarType(&value, &UA_TYPES[UA_TYPES_IDTYPE]));
    ck_assert_int_eq(*(UA_IdType*)value.data, UA_IDTYPE_STRING);
    UA_Variant_clear(&value);
} END_TEST

START_TEST(AddVariableNodeAdjustsEnumArrayWireType) {
    UA_Int32 rawValues[2] = {UA_IDTYPE_NUMERIC, UA_IDTYPE_STRING};
    UA_VariableAttributes attr = UA_VariableAttributes_default;
    attr.displayName = UA_LOCALIZEDTEXT("en-US", "Id Types");
    attr.dataType = UA_TYPES[UA_TYPES_IDTYPE].typeId;
    attr.valueRank = UA_VALUERANK_ONE_OR_MORE_DIMENSIONS;
    UA_Variant_setArray(&attr.value, rawValues, 2, &UA_TYPES[UA_TYPES_INT32]);

    UA_NodeId nodeId;
    UA_StatusCode res =
        UA_Server_addVariableNode(server, UA_NODEID_NULL,
                                  UA_NODEID_NUMERIC(0, UA_NS0ID_OBJECTSFOLDER),
                                  UA_NODEID_NUMERIC(0, UA_NS0ID_HASCOMPONENT),
                                  UA_QUALIFIEDNAME(1, "Id Types"),
                                  UA_NODEID_NUMERIC(0, UA_NS0ID_BASEDATAVARIABLETYPE),
                                  attr, NULL, &nodeId);
    ck_assert_uint_eq(res, UA_STATUSCODE_GOOD);

    UA_Variant value;
    UA_Variant_init(&value);
    res = UA_Server_readValue(server, nodeId, &value);
    ck_assert_uint_eq(res, UA_STATUSCODE_GOOD);
    ck_assert(UA_Variant_hasArrayType(&value, &UA_TYPES[UA_TYPES_IDTYPE]));
    ck_assert_uint_eq(value.arrayLength, 2);
    ck_assert_int_eq(((UA_IdType*)value.data)[1], UA_IDTYPE_STRING);
    UA_Variant_clear(&value);
} END_TEST

#ifdef UA_GENERATED_NAMESPACE_ZERO_FULL
/* Namespace zero is loaded from the nodeset XML, which stores enumeration
 * values as Int32. See #8317. */
START_TEST(Ns0EnumValueHasEnumType) {
    UA_Variant value;
    UA_Variant_init(&value);
    UA_StatusCode res =
        UA_Server_readValue(server,
            UA_NODEID_NUMERIC(0, UA_NS0ID_OPCUANAMESPACEMETADATA_STATICNODEIDTYPES),
            &value);
    ck_assert_uint_eq(res, UA_STATUSCODE_GOOD);
    ck_assert(UA_Variant_hasArrayType(&value, &UA_TYPES[UA_TYPES_IDTYPE]));
    UA_Variant_clear(&value);
} END_TEST
#endif

START_TEST(AbstractVariableTypeBelowHierarchicalParent) {
    UA_ObjectTypeAttributes objectTypeAttr = UA_ObjectTypeAttributes_default;
    objectTypeAttr.displayName = UA_LOCALIZEDTEXT("en-US", "ContainerType");
    UA_NodeId objectTypeId;
    UA_StatusCode res =
        UA_Server_addObjectTypeNode(server, UA_NODEID_NULL,
                                    UA_NODEID_NUMERIC(0, UA_NS0ID_BASEOBJECTTYPE),
                                    UA_NODEID_NUMERIC(0, UA_NS0ID_HASSUBTYPE),
                                    UA_QUALIFIEDNAME(1, "ContainerType"),
                                    objectTypeAttr, NULL, &objectTypeId);
    ck_assert_uint_eq(res, UA_STATUSCODE_GOOD);

    UA_VariableAttributes variableAttr = UA_VariableAttributes_default;
    variableAttr.displayName = UA_LOCALIZEDTEXT("en-US", "PropertyContainer");
    UA_NodeId propertyId;
    res = UA_Server_addVariableNode(server, UA_NODEID_NULL, objectTypeId,
                                    UA_NODEID_NUMERIC(0, UA_NS0ID_HASPROPERTY),
                                    UA_QUALIFIEDNAME(1, "PropertyContainer"),
                                    UA_NODEID_NUMERIC(0, UA_NS0ID_BASEDATAVARIABLETYPE),
                                    variableAttr, NULL, &propertyId);
    ck_assert_uint_eq(res, UA_STATUSCODE_GOOD);

    variableAttr.displayName = UA_LOCALIZEDTEXT("en-US", "NestedAbstract");
    res = UA_Server_addVariableNode(server, UA_NODEID_NULL, propertyId,
                                    UA_NODEID_NUMERIC(0, UA_NS0ID_HASPROPERTY),
                                    UA_QUALIFIEDNAME(1, "NestedAbstract"),
                                    UA_NODEID_NUMERIC(0, UA_NS0ID_BASEDATAVARIABLETYPE),
                                    variableAttr, NULL, NULL);
    ck_assert_uint_eq(res, UA_STATUSCODE_GOOD);
} END_TEST

START_TEST(AddComplexTypeWithInheritance) {
    /* add a variable node to the address space */

    /* Node UA_NS0ID_SERVERTYPE is not available in the minimal NS0 */
#ifdef UA_GENERATED_NAMESPACE_ZERO
    UA_ObjectAttributes attr = UA_ObjectAttributes_default;
    attr.description = UA_LOCALIZEDTEXT("en-US","fakeServerStruct");
    attr.displayName = UA_LOCALIZEDTEXT("en-US","fakeServerStruct");

    UA_NodeId myObjectNodeId = UA_NODEID_STRING(1, "the.fake.Server.Struct");
    UA_QualifiedName myObjectName = UA_QUALIFIEDNAME(1, "the.fake.Server.Struct");
    UA_NodeId parentNodeId = UA_NODEID_NUMERIC(0, UA_NS0ID_OBJECTSFOLDER);
    UA_NodeId parentReferenceNodeId = UA_NODEID_NUMERIC(0, UA_NS0ID_ORGANIZES);
    UA_StatusCode res =
        UA_Server_addObjectNode(server, myObjectNodeId, parentNodeId,
                                parentReferenceNodeId, myObjectName,
                                UA_NODEID_NUMERIC(0, UA_NS0ID_SERVERTYPE), attr,
                                &handleCalled, NULL);
    ck_assert_int_eq(UA_STATUSCODE_GOOD, res);
    ck_assert_int_gt(handleCalled, 0); // Should be 58, but may depend on NS0 XML detail
#endif
} END_TEST

START_TEST(AddNodeTwiceGivesError) {
    /* add a variable node to the address space */
    UA_VariableAttributes attr = UA_VariableAttributes_default;
    UA_Int32 myInteger = 42;
    UA_Variant_setScalar(&attr.value, &myInteger, &UA_TYPES[UA_TYPES_INT32]);
    attr.description = UA_LOCALIZEDTEXT("en-US","the answer");
    attr.displayName = UA_LOCALIZEDTEXT("en-US","the answer");
    UA_NodeId myIntegerNodeId = UA_NODEID_STRING(1, "the.answer");
    UA_QualifiedName myIntegerName = UA_QUALIFIEDNAME(1, "the answer");
    UA_NodeId parentNodeId = UA_NODEID_NUMERIC(0, UA_NS0ID_OBJECTSFOLDER);
    UA_NodeId parentReferenceNodeId = UA_NODEID_NUMERIC(0, UA_NS0ID_ORGANIZES);
    UA_StatusCode res =
        UA_Server_addVariableNode(server, myIntegerNodeId, parentNodeId,
                                  parentReferenceNodeId, myIntegerName,
                                  UA_NODEID_NUMERIC(0, UA_NS0ID_BASEDATAVARIABLETYPE),
                                  attr, NULL, NULL);
    ck_assert_int_eq(UA_STATUSCODE_GOOD, res);
    res = UA_Server_addVariableNode(server, myIntegerNodeId, parentNodeId,
                                    parentReferenceNodeId, myIntegerName,
                                    UA_NODEID_NUMERIC(0, UA_NS0ID_BASEDATAVARIABLETYPE),
                                    attr, NULL, NULL);
    ck_assert_int_eq(res, UA_STATUSCODE_BADNODEIDEXISTS);
} END_TEST

START_TEST(AddMethodNode_ArgumentIdExists) {
    UA_Argument arg;
    UA_Argument_init(&arg);
    arg.dataType = UA_NS0ID(INT32);
    UA_NodeId methodId = UA_NODEID_STRING(1, "Method");
    UA_NodeId outId = UA_NODEID_NULL;
    UA_StatusCode res = UA_Server_addMethodNodeEx(
        server, methodId, UA_NS0ID(OBJECTSFOLDER), UA_NS0ID(HASCOMPONENT),
        UA_QUALIFIEDNAME(1, "Method"), UA_MethodAttributes_default, NULL,
        1, &arg, UA_NS0ID(OBJECTSFOLDER), NULL, 0, NULL, UA_NODEID_NULL, NULL,
        NULL, &outId);
    ck_assert_uint_eq(res, UA_STATUSCODE_BADNODEIDEXISTS);
    ck_assert(UA_NodeId_isNull(&outId));
    UA_NodeClass nc;
    ck_assert_uint_eq(UA_Server_readNodeClass(server, methodId, &nc),
                      UA_STATUSCODE_BADNODEIDUNKNOWN);
} END_TEST

static UA_StatusCode
addUnattachedMethod(UA_UInt32 identifier) {
    UA_MethodAttributes attr = UA_MethodAttributes_default;
    attr.displayName = UA_LOCALIZEDTEXT("en-US", "UnattachedMethod");
    return UA_Server_addMethodNode(server, UA_NODEID_NUMERIC(1, identifier),
                                   UA_NODEID_NULL, UA_NODEID_NULL,
                                   UA_QUALIFIEDNAME(1, "UnattachedMethod"), attr,
                                   NULL, 0, NULL, 0, NULL, NULL, NULL);
}

START_TEST(UnattachedMethodRuleDefaultWarnsAndAccepts) {
    size_t warnings = 0;
    UA_Logger captureLogger = {countWarnings, &warnings, NULL};
    UA_ServerConfig *config = UA_Server_getConfig(server);
    UA_Logger *originalLogger = config->logging;
    config->logging = &captureLogger;

    UA_StatusCode res = addUnattachedMethod(80601);

    config->logging = originalLogger;
    ck_assert_uint_eq(res, UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(warnings, 1);
}
END_TEST

START_TEST(UnattachedMethodRuleAbortRejects) {
    UA_Server_getConfig(server)->allowUnattachedMethods = UA_RULEHANDLING_ABORT;
    UA_StatusCode res = addUnattachedMethod(80602);
    ck_assert_uint_eq(res, UA_STATUSCODE_BADPARENTNODEIDINVALID);
}
END_TEST

START_TEST(UnattachedMethodRuleWarnsAndAccepts) {
    size_t warnings = 0;
    UA_Logger captureLogger = {countWarnings, &warnings, NULL};
    UA_ServerConfig *config = UA_Server_getConfig(server);
    config->allowUnattachedMethods = UA_RULEHANDLING_WARN;
    UA_Logger *originalLogger = config->logging;
    config->logging = &captureLogger;

    UA_StatusCode res = addUnattachedMethod(80603);

    config->logging = originalLogger;
    ck_assert_uint_eq(res, UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(warnings, 1);
}
END_TEST

START_TEST(UnattachedMethodRuleAcceptIsSilent) {
    size_t warnings = 0;
    UA_Logger captureLogger = {countWarnings, &warnings, NULL};
    UA_ServerConfig *config = UA_Server_getConfig(server);
    config->allowUnattachedMethods = UA_RULEHANDLING_ACCEPT;
    UA_Logger *originalLogger = config->logging;
    config->logging = &captureLogger;

    UA_StatusCode res = addUnattachedMethod(80604);

    config->logging = originalLogger;
    ck_assert_uint_eq(res, UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(warnings, 0);
}
END_TEST

static UA_Boolean constructorCalled = false;

static UA_StatusCode
objectConstructor(UA_Server *server_,
                  const UA_NodeId *sessionId, void *sessionContext,
                  const UA_NodeId *typeId, void *typeContext,
                  const UA_NodeId *nodeId, void **nodeContext) {
    constructorCalled = true;
    return UA_STATUSCODE_GOOD;
}

START_TEST(AddObjectWithConstructor) {
    /* Add an object type */
    UA_NodeId objecttypeid = UA_NODEID_NUMERIC(0, 13371337);
    UA_ObjectTypeAttributes attr = UA_ObjectTypeAttributes_default;
    attr.displayName = UA_LOCALIZEDTEXT("en-US","my objecttype");
    UA_StatusCode res =
        UA_Server_addObjectTypeNode(server, objecttypeid,
                                    UA_NODEID_NUMERIC(0, UA_NS0ID_BASEOBJECTTYPE),
                                    UA_NODEID_NUMERIC(0, UA_NS0ID_HASSUBTYPE),
                                    UA_QUALIFIEDNAME(0, "myobjecttype"), attr,
                                    NULL, NULL);
    ck_assert_int_eq(res, UA_STATUSCODE_GOOD);

    /* Add a constructor to the object type */
    UA_NodeTypeLifecycle lifecycle = {0};
    lifecycle.constructor = objectConstructor;
    lifecycle.destructor = NULL;
    res = UA_Server_setNodeTypeLifecycle(server, objecttypeid, lifecycle);
    ck_assert_int_eq(res, UA_STATUSCODE_GOOD);

    /* Add an object of the type */
    UA_ObjectAttributes attr2 = UA_ObjectAttributes_default;
    attr2.displayName = UA_LOCALIZEDTEXT("en-US","my object");
    res = UA_Server_addObjectNode(server, UA_NODEID_NULL,
                                  UA_NODEID_NUMERIC(0, UA_NS0ID_OBJECTSFOLDER),
                                  UA_NODEID_NUMERIC(0, UA_NS0ID_HASCOMPONENT),
                                  UA_QUALIFIEDNAME(0, "MyObjectNode"), objecttypeid,
                                  attr2, NULL, NULL);
    ck_assert_int_eq(res, UA_STATUSCODE_GOOD);

    /* Verify that the constructor was called */
    ck_assert_int_eq(constructorCalled, true);
} END_TEST

/* Count expensive full-node reads for the type whose lifecycle is used.
 * A storage backend can otherwise materialize every inverse HasTypeDefinition
 * reference just to retrieve one destructor callback. */
static UA_NodeId watchedType;
static size_t fullTypeReads, lifecycleTypeReads;
static const UA_Node *(*originalGetNode)(UA_Nodestore*, const UA_NodeId*,
                                       UA_UInt32, UA_ReferenceTypeSet, UA_BrowseDirection);
static const UA_Node *(*originalGetNodeFromPtr)(UA_Nodestore*, UA_NodePointer,
                                              UA_UInt32, UA_ReferenceTypeSet,
                                              UA_BrowseDirection);

static void
countTypeRead(const UA_Node *node, UA_UInt32 mask, UA_BrowseDirection direction) {
    if(!node || !UA_NodeId_equal(&node->head.nodeId, &watchedType))
        return;
    if(mask == ~(UA_UInt32)0 && direction == UA_BROWSEDIRECTION_BOTH)
        fullTypeReads++;
    if(mask == UA_NODEATTRIBUTESMASK_NODEID && direction == UA_BROWSEDIRECTION_INVALID)
        lifecycleTypeReads++;
}

static const UA_Node *
countingGetNode(UA_Nodestore *ns, const UA_NodeId *id, UA_UInt32 mask,
                UA_ReferenceTypeSet refs, UA_BrowseDirection direction) {
    const UA_Node *node = originalGetNode(ns, id, mask, refs, direction);
    countTypeRead(node, mask, direction);
    return node;
}

static const UA_Node *
countingGetNodeFromPtr(UA_Nodestore *ns, UA_NodePointer ptr, UA_UInt32 mask,
                       UA_ReferenceTypeSet refs, UA_BrowseDirection direction) {
    const UA_Node *node = originalGetNodeFromPtr(ns, ptr, mask, refs, direction);
    countTypeRead(node, mask, direction);
    return node;
}

static unsigned destructorCalls;

static void
objectDestructor(UA_Server *server_,
                 const UA_NodeId *sessionId, void *sessionContext,
                 const UA_NodeId *typeId, void *typeContext,
                 const UA_NodeId *nodeId, void **nodeContext) {
    ck_assert_uint_eq(destructorCalls, 0);
    destructorCalls++;
}

static void
globalDestructor(UA_Server *server_,
                 const UA_NodeId *sessionId, void *sessionContext,
                 const UA_NodeId *nodeId, void *nodeContext) {
    ck_assert_uint_eq(destructorCalls, 1);
    destructorCalls++;
}

START_TEST(DeleteObjectWithDestructor) {
    /* Add an object type */
    UA_NodeId objecttypeid = UA_NODEID_NUMERIC(0, 13371337);
    UA_ObjectTypeAttributes attr = UA_ObjectTypeAttributes_default;
    attr.displayName = UA_LOCALIZEDTEXT("en-US","my objecttype");
    UA_StatusCode res =
        UA_Server_addObjectTypeNode(server, objecttypeid,
                                    UA_NODEID_NUMERIC(0, UA_NS0ID_BASEOBJECTTYPE),
                                    UA_NODEID_NUMERIC(0, UA_NS0ID_HASSUBTYPE),
                                    UA_QUALIFIEDNAME(0, "myobjecttype"), attr, NULL, NULL);
    ck_assert_int_eq(res, UA_STATUSCODE_GOOD);

    /* Add a destructor to the object type */
    UA_NodeTypeLifecycle lifecycle = {0};
    lifecycle.constructor = NULL;
    lifecycle.destructor = objectDestructor;
    res = UA_Server_setNodeTypeLifecycle(server, objecttypeid, lifecycle);
    ck_assert_int_eq(res, UA_STATUSCODE_GOOD);

    /* Add an object of the type */
    UA_NodeId objectid = UA_NODEID_NUMERIC(0, 23372337);
    UA_ObjectAttributes attr2 = UA_ObjectAttributes_default;
    attr2.displayName = UA_LOCALIZEDTEXT("en-US","my object");
    res = UA_Server_addObjectNode(server, objectid,
                                  UA_NODEID_NUMERIC(0, UA_NS0ID_OBJECTSFOLDER),
                                  UA_NODEID_NUMERIC(0, UA_NS0ID_HASCOMPONENT),
                                  UA_QUALIFIEDNAME(0, "MyObject"), objecttypeid,
                                  attr2, NULL, NULL);
    ck_assert_int_eq(res, UA_STATUSCODE_GOOD);

    /* Deleting an instance only needs lifecycle state from its type. */
    UA_Nodestore *ns = UA_Server_getConfig(server)->nodestore;
    if(_i == 1) {
        /* Custom nodestores can supply nodes without construction state. */
        UA_Node *node;
        ck_assert_uint_eq(ns->getNodeCopy(ns, &objectid, &node), UA_STATUSCODE_GOOD);
        node->head.constructed = false;
        ck_assert_ptr_null(node->head.context);
        ck_assert_uint_eq(ns->replaceNode(ns, node), UA_STATUSCODE_GOOD);
    }
    originalGetNode = ns->getNode;
    originalGetNodeFromPtr = ns->getNodeFromPtr;
    ns->getNode = countingGetNode;
    ns->getNodeFromPtr = countingGetNodeFromPtr;
    watchedType = objecttypeid;
    fullTypeReads = lifecycleTypeReads = 0;
    destructorCalls = 0;
    UA_Server_getConfig(server)->nodeLifecycle->destructor = globalDestructor;
    res = UA_Server_deleteNode(server, objectid, true);
    UA_Server_getConfig(server)->nodeLifecycle->destructor = NULL;
    ns->getNode = originalGetNode;
    ns->getNodeFromPtr = originalGetNodeFromPtr;
    ck_assert_uint_eq(res, UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(destructorCalls, 2);
    ck_assert_uint_eq(fullTypeReads, 0);
    ck_assert_uint_gt(lifecycleTypeReads, 0);
} END_TEST

START_TEST(DeleteObjectAndReferences) {
    /* Add an object of the type */
    UA_ObjectAttributes attr = UA_ObjectAttributes_default;
    attr.displayName = UA_LOCALIZEDTEXT("en-US","my object");
    UA_NodeId objectid = UA_NODEID_NUMERIC(0, 23372337);
    UA_StatusCode res;
    res = UA_Server_addObjectNode(server, objectid,
                                  UA_NODEID_NUMERIC(0, UA_NS0ID_OBJECTSFOLDER),
                                  UA_NODEID_NUMERIC(0, UA_NS0ID_HASCOMPONENT),
                                  UA_QUALIFIEDNAME(0, "MyObject"),
                                  UA_NODEID_NUMERIC(0, UA_NS0ID_BASEOBJECTTYPE),
                                  attr, NULL, NULL);
    ck_assert_int_eq(res, UA_STATUSCODE_GOOD);

    /* Verify that we have a reference to the node from the objects folder */
    UA_BrowseDescription bd;
    UA_BrowseDescription_init(&bd);
    bd.nodeId = UA_NODEID_NUMERIC(0, UA_NS0ID_OBJECTSFOLDER);
    bd.referenceTypeId = UA_NODEID_NUMERIC(0, UA_NS0ID_HASCOMPONENT);
    bd.browseDirection = UA_BROWSEDIRECTION_FORWARD;

    UA_BrowseResult br = UA_Server_browse(server, 0, &bd);
    ck_assert_int_eq(br.statusCode, UA_STATUSCODE_GOOD);
    size_t refCount = 0;
    for(size_t i = 0; i < br.referencesSize; ++i) {
        if(UA_NodeId_equal(&br.references[i].nodeId.nodeId, &objectid))
            refCount++;
    }
    ck_assert_uint_eq(refCount, 1);
    UA_BrowseResult_clear(&br);

    /* Delete the object */
    UA_Server_deleteNode(server, objectid, true);

    /* Browse again, this time we expect that no reference is found */
    br = UA_Server_browse(server, 0, &bd);
    ck_assert_int_eq(br.statusCode, UA_STATUSCODE_GOOD);
    refCount = 0;
    for(size_t i = 0; i < br.referencesSize; ++i) {
        if(UA_NodeId_equal(&br.references[i].nodeId.nodeId, &objectid))
            refCount++;
    }
    ck_assert_uint_eq(refCount, 0);
    UA_BrowseResult_clear(&br);

    /* Add an object the second time */
    attr = UA_ObjectAttributes_default;
    attr.displayName = UA_LOCALIZEDTEXT("en-US","my object");
    objectid = UA_NODEID_NUMERIC(0, 23372337);
    res = UA_Server_addObjectNode(server, objectid,
                                  UA_NODEID_NUMERIC(0, UA_NS0ID_OBJECTSFOLDER),
                                  UA_NODEID_NUMERIC(0, UA_NS0ID_HASCOMPONENT),
                                  UA_QUALIFIEDNAME(0, "MyObject"),
                                  UA_NODEID_NUMERIC(0, UA_NS0ID_BASEOBJECTTYPE),
                                  attr, NULL, NULL);
    ck_assert_int_eq(res, UA_STATUSCODE_GOOD);

    /* Browse again, this time we expect that a single reference to the node is found */
    refCount = 0;
    br = UA_Server_browse(server, 0, &bd);
    ck_assert_int_eq(br.statusCode, UA_STATUSCODE_GOOD);
    for(size_t i = 0; i < br.referencesSize; ++i) {
        if(UA_NodeId_equal(&br.references[i].nodeId.nodeId, &objectid))
            refCount++;
    }
    ck_assert_uint_eq(refCount, 1);
    UA_BrowseResult_clear(&br);
} END_TEST


/* Example taken from tutorial_server_object.c */
START_TEST(InstantiateObjectType) {
    /* Define the object type */
    UA_NodeId pumpTypeId = {1, UA_NODEIDTYPE_NUMERIC, {1001}};

    UA_StatusCode retval;

    /* Define the object type for "Device" */
    UA_NodeId deviceTypeId; /* get the nodeid assigned by the server */
    UA_ObjectTypeAttributes dtAttr = UA_ObjectTypeAttributes_default;
    dtAttr.displayName = UA_LOCALIZEDTEXT("en-US", "DeviceType");
    retval = UA_Server_addObjectTypeNode(server, UA_NODEID_NULL,
                                         UA_NODEID_NUMERIC(0, UA_NS0ID_BASEOBJECTTYPE),
                                         UA_NODEID_NUMERIC(0, UA_NS0ID_HASSUBTYPE),
                                         UA_QUALIFIEDNAME(1, "DeviceType"), dtAttr,
                                         NULL, &deviceTypeId);
    ck_assert_int_eq(retval, UA_STATUSCODE_GOOD);

    UA_VariableAttributes mnAttr = UA_VariableAttributes_default;
    mnAttr.displayName = UA_LOCALIZEDTEXT("en-US", "ManufacturerName");
    UA_NodeId manufacturerNameId;
    retval = UA_Server_addVariableNode(server, UA_NODEID_NULL, deviceTypeId,
                                       UA_NODEID_NUMERIC(0, UA_NS0ID_HASCOMPONENT),
                                       UA_QUALIFIEDNAME(1, "ManufacturerName"),
                                       UA_NODEID_NUMERIC(0, UA_NS0ID_BASEDATAVARIABLETYPE),
                                       mnAttr, NULL, &manufacturerNameId);
    ck_assert_int_eq(retval, UA_STATUSCODE_GOOD);

    /* UA_NS0ID_MODELLINGRULE_MANDATORY is not available in Minimal Nodeset */
#ifdef UA_GENERATED_NAMESPACE_ZERO
    /* Make the manufacturer name mandatory */
    retval = UA_Server_addReference(server, manufacturerNameId,
                                    UA_NODEID_NUMERIC(0, UA_NS0ID_HASMODELLINGRULE),
                                    UA_EXPANDEDNODEID_NUMERIC(0, UA_NS0ID_MODELLINGRULE_MANDATORY), true);
    ck_assert_int_eq(retval, UA_STATUSCODE_GOOD);
#endif

    UA_VariableAttributes modelAttr = UA_VariableAttributes_default;
    modelAttr.displayName = UA_LOCALIZEDTEXT("en-US", "ModelName");
    retval = UA_Server_addVariableNode(server, UA_NODEID_NULL, deviceTypeId,
                                       UA_NODEID_NUMERIC(0, UA_NS0ID_HASCOMPONENT),
                                       UA_QUALIFIEDNAME(1, "ModelName"),
                                       UA_NODEID_NUMERIC(0, UA_NS0ID_BASEDATAVARIABLETYPE),
                                       modelAttr, NULL, NULL);
    ck_assert_int_eq(retval, UA_STATUSCODE_GOOD);

    /* Define the object type for "Pump" */
    UA_ObjectTypeAttributes ptAttr = UA_ObjectTypeAttributes_default;
    ptAttr.displayName = UA_LOCALIZEDTEXT("en-US", "PumpType");
    retval = UA_Server_addObjectTypeNode(server, pumpTypeId, deviceTypeId,
                                         UA_NODEID_NUMERIC(0, UA_NS0ID_HASSUBTYPE),
                                         UA_QUALIFIEDNAME(1, "PumpType"), ptAttr,
                                         NULL, NULL);
    ck_assert_int_eq(retval, UA_STATUSCODE_GOOD);

    UA_VariableAttributes statusAttr = UA_VariableAttributes_default;
    statusAttr.displayName = UA_LOCALIZEDTEXT("en-US", "Status");
    statusAttr.valueRank = UA_VALUERANK_SCALAR;
    UA_NodeId statusId;
    retval = UA_Server_addVariableNode(server, UA_NODEID_NULL, pumpTypeId,
                                       UA_NODEID_NUMERIC(0, UA_NS0ID_HASCOMPONENT),
                                       UA_QUALIFIEDNAME(1, "Status"),
                                       UA_NODEID_NUMERIC(0, UA_NS0ID_BASEDATAVARIABLETYPE),
                                       statusAttr, NULL, &statusId);
    ck_assert_int_eq(retval, UA_STATUSCODE_GOOD);

/* UA_NS0ID_MODELLINGRULE_MANDATORY is not available in Minimal Nodeset */
#ifdef UA_GENERATED_NAMESPACE_ZERO
    /* Make the status variable mandatory */
    retval = UA_Server_addReference(server, statusId,
                                    UA_NODEID_NUMERIC(0, UA_NS0ID_HASMODELLINGRULE),
                                    UA_EXPANDEDNODEID_NUMERIC(0, UA_NS0ID_MODELLINGRULE_MANDATORY), true);
    ck_assert_int_eq(retval, UA_STATUSCODE_GOOD);
#endif

    UA_VariableAttributes rpmAttr = UA_VariableAttributes_default;
    rpmAttr.displayName = UA_LOCALIZEDTEXT("en-US", "MotorRPM");
    rpmAttr.valueRank = UA_VALUERANK_SCALAR;
    retval = UA_Server_addVariableNode(server, UA_NODEID_NULL, pumpTypeId,
                                       UA_NODEID_NUMERIC(0, UA_NS0ID_HASCOMPONENT),
                                       UA_QUALIFIEDNAME(1, "MotorRPMs"),
                                       UA_NODEID_NUMERIC(0, UA_NS0ID_BASEDATAVARIABLETYPE),
                                       rpmAttr, NULL, NULL);
    ck_assert_int_eq(retval, UA_STATUSCODE_GOOD);

    /* Instantiate the variable */
    UA_ObjectAttributes oAttr = UA_ObjectAttributes_default;
    oAttr.displayName = UA_LOCALIZEDTEXT("en-US", "MyPump");
    retval = UA_Server_addObjectNode(server, UA_NODEID_NULL,
                                     UA_NODEID_NUMERIC(0, UA_NS0ID_OBJECTSFOLDER),
                                     UA_NODEID_NUMERIC(0, UA_NS0ID_ORGANIZES),
                                     UA_QUALIFIEDNAME(1, "MyPump"),
                                     pumpTypeId, /* this refers to the object type
                                                    identifier */
                                     oAttr, NULL, NULL);
    ck_assert_int_eq(retval, UA_STATUSCODE_GOOD);
} END_TEST

#ifdef UA_GENERATED_NAMESPACE_ZERO
START_TEST(InstantiateAllChildrenWithBrowseLimit) {
    UA_NodeId typeId;
    ck_assert_uint_eq(UA_Server_addObjectTypeNode(server, UA_NODEID_NULL,
        UA_NS0ID(BASEOBJECTTYPE), UA_NS0ID(HASSUBTYPE), UA_QUALIFIEDNAME(1, "PairType"),
        UA_ObjectTypeAttributes_default, NULL, &typeId), UA_STATUSCODE_GOOD);
    UA_QualifiedName names[2] = {UA_QUALIFIEDNAME(1, "Left"), UA_QUALIFIEDNAME(1, "Right")};
    for(size_t i = 0; i < 2; i++) {
        UA_NodeId child;
        ck_assert_uint_eq(UA_Server_addObjectNode(server, UA_NODEID_NULL, typeId,
            UA_NS0ID(HASCOMPONENT), names[i], UA_NS0ID(BASEOBJECTTYPE),
            UA_ObjectAttributes_default, NULL, &child), UA_STATUSCODE_GOOD);
        ck_assert_uint_eq(UA_Server_addReference(server, child, UA_NS0ID(HASMODELLINGRULE),
            UA_EXPANDEDNODEID_NUMERIC(0, UA_NS0ID_MODELLINGRULE_MANDATORY), true),
            UA_STATUSCODE_GOOD);
        UA_NodeId_clear(&child);
    }

    /* A one-reference page must not truncate type instantiation. */
    UA_Server_getConfig(server)->maxReferencesPerNode = 1;
    UA_NodeId instance;
    ck_assert_uint_eq(UA_Server_addObjectNode(server, UA_NODEID_NULL,
        UA_NS0ID(OBJECTSFOLDER), UA_NS0ID(ORGANIZES), UA_QUALIFIEDNAME(1, "Pair"),
        typeId, UA_ObjectAttributes_default, NULL, &instance), UA_STATUSCODE_GOOD);

    UA_NodeId children[2];
    for(size_t i = 0; i < 2; i++) {
        UA_BrowsePathResult path = UA_Server_browseSimplifiedBrowsePath(server, instance,
                                                                       1, &names[i]);
        ck_assert_uint_eq(path.statusCode, UA_STATUSCODE_GOOD);
        ck_assert_uint_eq(path.targetsSize, 1);
        ck_assert_uint_eq(UA_NodeId_copy(&path.targets[0].targetId.nodeId, &children[i]),
                          UA_STATUSCODE_GOOD);
        UA_BrowsePathResult_clear(&path);
    }
    ck_assert_uint_eq(server->adminSession.continuationPointsSize, 0);

    /* Ordinary Browse still returns a continuation point for the same children. */
    UA_BrowseDescription bd;
    UA_BrowseDescription_init(&bd);
    bd.nodeId = instance;
    bd.referenceTypeId = UA_NS0ID(HASCOMPONENT);
    bd.browseDirection = UA_BROWSEDIRECTION_FORWARD;
    UA_BrowseResult page = UA_Server_browse(server, 0, &bd);
    ck_assert_uint_eq(page.statusCode, UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(page.referencesSize, 1);
    ck_assert(page.continuationPoint.length > 0);
    UA_BrowseResult next = UA_Server_browseNext(server, false, &page.continuationPoint);
    ck_assert_uint_eq(next.statusCode, UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(next.referencesSize, 1);
    ck_assert_uint_eq(next.continuationPoint.length, 0);
    UA_BrowseResult_clear(&page);
    UA_BrowseResult_clear(&next);

    ck_assert_uint_eq(UA_Server_deleteNode(server, instance, true), UA_STATUSCODE_GOOD);
    for(size_t i = 0; i < 2; i++) {
        UA_NodeClass nc;
        ck_assert_uint_eq(UA_Server_readNodeClass(server, children[i], &nc),
                          UA_STATUSCODE_BADNODEIDUNKNOWN);
        UA_NodeId_clear(&children[i]);
    }
    UA_NodeId_clear(&instance);
    UA_NodeId_clear(&typeId);
} END_TEST
#endif

static UA_NodeId
addEarlyConstructorTestType(UA_Boolean withMandatoryChild) {
    UA_NodeId typeId = UA_NODEID_NUMERIC(1, 80701);
    UA_ObjectTypeAttributes typeAttr = UA_ObjectTypeAttributes_default;
    typeAttr.displayName = UA_LOCALIZEDTEXT("en-US", "EarlyConstructorType");
    UA_StatusCode retval =
        UA_Server_addObjectTypeNode(server, typeId,
                                    UA_NODEID_NUMERIC(0, UA_NS0ID_BASEOBJECTTYPE),
                                    UA_NODEID_NUMERIC(0, UA_NS0ID_HASSUBTYPE),
                                    UA_QUALIFIEDNAME(1, "EarlyConstructorType"),
                                    typeAttr, NULL, NULL);
    ck_assert_uint_eq(retval, UA_STATUSCODE_GOOD);

    if(!withMandatoryChild)
        return typeId;

#ifdef UA_GENERATED_NAMESPACE_ZERO
    UA_VariableAttributes childAttr = UA_VariableAttributes_default;
    childAttr.displayName = UA_LOCALIZEDTEXT("en-US", "Value");
    UA_NodeId declarationId = UA_NODEID_NUMERIC(1, 80702);
    retval = UA_Server_addVariableNode(
        server, declarationId, typeId,
        UA_NODEID_NUMERIC(0, UA_NS0ID_HASCOMPONENT),
        UA_QUALIFIEDNAME(1, "Value"),
        UA_NODEID_NUMERIC(0, UA_NS0ID_BASEDATAVARIABLETYPE),
        childAttr, NULL, NULL);
    ck_assert_uint_eq(retval, UA_STATUSCODE_GOOD);
    retval = UA_Server_addReference(
        server, declarationId,
        UA_NODEID_NUMERIC(0, UA_NS0ID_HASMODELLINGRULE),
        UA_EXPANDEDNODEID_NUMERIC(0, UA_NS0ID_MODELLINGRULE_MANDATORY), true);
    ck_assert_uint_eq(retval, UA_STATUSCODE_GOOD);
#endif
    return typeId;
}

START_TEST(EarlyConstructorRunsDuringBegin) {
    UA_NodeId typeId = addEarlyConstructorTestType(false);
    UA_NodeTypeLifecycle typeLifecycle = {0};
    typeLifecycle.earlyConstructor = typeEarlyInstantiationMethod;
    typeLifecycle.constructor = typeLateInstantiationMethod;
    UA_StatusCode retval =
        UA_Server_setNodeTypeLifecycle(server, typeId, typeLifecycle);
    ck_assert_uint_eq(retval, UA_STATUSCODE_GOOD);

    lifecycle.earlyConstructor = earlyInstantiationMethod;
    lifecycle.constructor = lateInstantiationMethod;
    earlyTestMode = EARLY_TEST_PHASES;
    earlyTargetId = UA_NODEID_NUMERIC(1, 80710);

    UA_ObjectAttributes attr = UA_ObjectAttributes_default;
    attr.displayName = UA_LOCALIZEDTEXT("en-US", "EarlyObject");
    UA_NodeId addedId;
    retval = UA_Server_addNode_begin(
        server, UA_NODECLASS_OBJECT, earlyTargetId,
        UA_NODEID_NUMERIC(0, UA_NS0ID_OBJECTSFOLDER),
        UA_NODEID_NUMERIC(0, UA_NS0ID_HASCOMPONENT),
        UA_QUALIFIEDNAME(1, "EarlyObject"),
        typeId,
        &attr, &UA_TYPES[UA_TYPES_OBJECTATTRIBUTES], (void*)0x11, &addedId);
    ck_assert_uint_eq(retval, UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(rootEarlySequence, 1);
    ck_assert_uint_eq(typeEarlySequence, 2);
    ck_assert_uint_eq(rootConstructorSequence, 0);
    ck_assert_uint_eq(typeConstructorSequence, 0);

    void *nodeContext = NULL;
    retval = UA_Server_getNodeContext(server, addedId, &nodeContext);
    ck_assert_uint_eq(retval, UA_STATUSCODE_GOOD);
    ck_assert_ptr_eq(nodeContext, (void*)0x33);

    retval = UA_Server_addNode_finish(server, addedId);
    ck_assert_uint_eq(retval, UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(rootConstructorSequence, 3);
    ck_assert_uint_eq(typeConstructorSequence, 4);
    ck_assert_ptr_eq(lateConstructorContext, (void*)0x33);
} END_TEST

START_TEST(EarlyConstructorRunsForInstantiatedChildren) {
#ifdef UA_GENERATED_NAMESPACE_ZERO
    UA_NodeId typeId = addEarlyConstructorTestType(true);
    lifecycle.earlyConstructor = earlyInstantiationMethod;
    lifecycle.constructor = lateInstantiationMethod;
    earlyTestMode = EARLY_TEST_AUTO_CHILD;
    earlyTargetId = UA_NODEID_NUMERIC(1, 80720);

    UA_ObjectAttributes attr = UA_ObjectAttributes_default;
    attr.displayName = UA_LOCALIZEDTEXT("en-US", "EarlyObject");
    UA_StatusCode retval = UA_Server_addObjectNode(
        server, earlyTargetId, UA_NODEID_NUMERIC(0, UA_NS0ID_OBJECTSFOLDER),
        UA_NODEID_NUMERIC(0, UA_NS0ID_HASCOMPONENT),
        UA_QUALIFIEDNAME(1, "EarlyObject"), typeId, attr, NULL, NULL);
    ck_assert_uint_eq(retval, UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(rootEarlySequence, 1);
    ck_assert_uint_eq(childEarlySequence, 2);
    ck_assert_uint_eq(childConstructorSequence, 3);
    ck_assert_uint_eq(rootConstructorSequence, 4);
#endif
} END_TEST

START_TEST(EarlyConstructorRunsForVariableType) {
    UA_NodeId typeId = UA_NODEID_NUMERIC(1, 80740);
    UA_VariableTypeAttributes typeAttr = UA_VariableTypeAttributes_default;
    typeAttr.displayName = UA_LOCALIZEDTEXT("en-US", "EarlyVariableType");
    typeAttr.dataType = UA_TYPES[UA_TYPES_INT32].typeId;
    typeAttr.valueRank = UA_VALUERANK_SCALAR;
    UA_Int32 value = 0;
    UA_Variant_setScalar(&typeAttr.value, &value, &UA_TYPES[UA_TYPES_INT32]);
    UA_StatusCode retval = UA_Server_addVariableTypeNode(
        server, typeId,
        UA_NODEID_NUMERIC(0, UA_NS0ID_BASEDATAVARIABLETYPE),
        UA_NODEID_NUMERIC(0, UA_NS0ID_HASSUBTYPE),
        UA_QUALIFIEDNAME(1, "EarlyVariableType"), UA_NODEID_NULL,
        typeAttr, NULL, NULL);
    ck_assert_uint_eq(retval, UA_STATUSCODE_GOOD);

    UA_NodeTypeLifecycle typeLifecycle = {0};
    typeLifecycle.earlyConstructor = typeEarlyInstantiationMethod;
    retval = UA_Server_setNodeTypeLifecycle(server, typeId, typeLifecycle);
    ck_assert_uint_eq(retval, UA_STATUSCODE_GOOD);

    /* Editing the VariableType must retain its lifecycle. */
    UA_LocalizedText displayName =
        UA_LOCALIZEDTEXT("en-US", "EditedEarlyVariableType");
    retval = UA_Server_writeDisplayName(server, typeId, displayName);
    ck_assert_uint_eq(retval, UA_STATUSCODE_GOOD);

    lifecycle.earlyConstructor = earlyInstantiationMethod;
    earlyTestMode = EARLY_TEST_PHASES;
    earlyTargetId = UA_NODEID_NUMERIC(1, 80741);

    UA_VariableAttributes attr = UA_VariableAttributes_default;
    attr.displayName = UA_LOCALIZEDTEXT("en-US", "EarlyVariable");
    attr.dataType = UA_TYPES[UA_TYPES_INT32].typeId;
    attr.valueRank = UA_VALUERANK_SCALAR;
    UA_Variant_setScalar(&attr.value, &value, &UA_TYPES[UA_TYPES_INT32]);
    retval = UA_Server_addVariableNode(
        server, earlyTargetId,
        UA_NODEID_NUMERIC(0, UA_NS0ID_OBJECTSFOLDER),
        UA_NODEID_NUMERIC(0, UA_NS0ID_HASCOMPONENT),
        UA_QUALIFIEDNAME(1, "EarlyVariable"), typeId,
        attr, (void*)0x11, NULL);
    ck_assert_uint_eq(retval, UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(rootEarlySequence, 1);
    ck_assert_uint_eq(typeEarlySequence, 2);

    void *nodeContext = NULL;
    retval = UA_Server_getNodeContext(server, earlyTargetId, &nodeContext);
    ck_assert_uint_eq(retval, UA_STATUSCODE_GOOD);
    ck_assert_ptr_eq(nodeContext, (void*)0x33);
} END_TEST

START_TEST(EarlyConstructorCanPrecreateMandatoryChild) {
#ifdef UA_GENERATED_NAMESPACE_ZERO
    UA_NodeId typeId = addEarlyConstructorTestType(true);
    UA_NodeTypeLifecycle typeLifecycle = {0};
    typeLifecycle.earlyConstructor = typeEarlyInstantiationMethod;
    UA_StatusCode retval =
        UA_Server_setNodeTypeLifecycle(server, typeId, typeLifecycle);
    ck_assert_uint_eq(retval, UA_STATUSCODE_GOOD);

    lifecycle.earlyConstructor = earlyInstantiationMethod;
    lifecycle.constructor = lateInstantiationMethod;
    earlyTestMode = EARLY_TEST_PRECREATE_CHILD;
    earlyTargetId = UA_NODEID_NUMERIC(1, 80730);
    earlyChildId = UA_NODEID_NUMERIC(1, 80731);

    UA_ObjectAttributes attr = UA_ObjectAttributes_default;
    attr.displayName = UA_LOCALIZEDTEXT("en-US", "EarlyObject");
    retval = UA_Server_addObjectNode(
        server, earlyTargetId, UA_NODEID_NUMERIC(0, UA_NS0ID_OBJECTSFOLDER),
        UA_NODEID_NUMERIC(0, UA_NS0ID_HASCOMPONENT),
        UA_QUALIFIEDNAME(1, "EarlyObject"), typeId, attr, NULL, NULL);
    ck_assert_uint_eq(retval, UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(rootEarlySequence, 1);
    ck_assert_uint_eq(typeEarlySequence, 2);
    ck_assert(earlyChildWasAbsent);
    ck_assert(constructorSawChild);

    UA_NodeId resolvedChild = UA_NODEID_NULL;
    ck_assert(targetHasChild(server, &resolvedChild));
    ck_assert(UA_NodeId_equal(&resolvedChild, &earlyChildId));
    UA_NodeId_clear(&resolvedChild);
#endif
} END_TEST

#ifdef UA_GENERATED_NAMESPACE_ZERO
static UA_NodeId
browseMethodChild(UA_NodeId parent, UA_NodeId refType, UA_QualifiedName name) {
    UA_RelativePathElement element;
    UA_RelativePathElement_init(&element);
    element.referenceTypeId = refType;
    element.targetName = name;
    UA_BrowsePath path = {parent, {1, &element}};
    UA_BrowsePathResult result = UA_Server_translateBrowsePathToNodeIds(server, &path);
    ck_assert_uint_eq(result.statusCode, UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(result.targetsSize, 1);
    UA_NodeId id;
    ck_assert_uint_eq(UA_NodeId_copy(&result.targets[0].targetId.nodeId, &id),
                      UA_STATUSCODE_GOOD);
    UA_BrowsePathResult_clear(&result);
    return id;
}
#endif

START_TEST(CopyMethodsOnInstancesIsConfigurable) {
#ifdef UA_GENERATED_NAMESPACE_ZERO
    UA_NodeId typeId = UA_NODEID_NUMERIC(1, 80801);
    UA_ObjectTypeAttributes typeAttr = UA_ObjectTypeAttributes_default;
    typeAttr.displayName = UA_LOCALIZEDTEXT("en-US", "MethodOwnerType");
    UA_StatusCode retval =
        UA_Server_addObjectTypeNode(server, typeId,
                                    UA_NODEID_NUMERIC(0, UA_NS0ID_BASEOBJECTTYPE),
                                    UA_NODEID_NUMERIC(0, UA_NS0ID_HASSUBTYPE),
                                    UA_QUALIFIEDNAME(1, "MethodOwnerType"),
                                    typeAttr, NULL, NULL);
    ck_assert_uint_eq(retval, UA_STATUSCODE_GOOD);

    UA_NodeId methodId = UA_NODEID_NUMERIC(1, 80802);
    UA_MethodAttributes methodAttr = UA_MethodAttributes_default;
    methodAttr.displayName = UA_LOCALIZEDTEXT("en-US", "Run");
    methodAttr.executable = true;
    methodAttr.userExecutable = true;
    UA_Argument arg;
    UA_Argument_init(&arg);
    arg.name = UA_STRING("value");
    arg.dataType = UA_TYPES[UA_TYPES_UINT32].typeId;
    arg.valueRank = UA_VALUERANK_SCALAR;
    retval = UA_Server_addNode_begin(
        server, UA_NODECLASS_METHOD, methodId, typeId, UA_NS0ID(HASCOMPONENT),
        UA_QUALIFIEDNAME(1, "Run"), UA_NODEID_NULL,
        (const UA_NodeAttributes*)&methodAttr, &UA_TYPES[UA_TYPES_METHODATTRIBUTES],
        NULL, NULL);
    ck_assert_uint_eq(retval, UA_STATUSCODE_GOOD);

    UA_QualifiedName optionalName = UA_QUALIFIEDNAME(1, "value");
    UA_VariableAttributes var = UA_VariableAttributes_default;
    var.dataType = arg.dataType;
    UA_UInt32 initial = 1;
    UA_Variant_setScalar(&var.value, &initial, &UA_TYPES[UA_TYPES_UINT32]);
    retval = UA_Server_addVariableNode(
        server, UA_NODEID_NULL, methodId, UA_NS0ID(HASOPTIONALINPUTARGUMENTDESCRIPTION),
        optionalName, UA_NS0ID(BASEDATAVARIABLETYPE), var, NULL, NULL);
    ck_assert_uint_eq(retval, UA_STATUSCODE_GOOD);

    retval = UA_Server_addMethodNode_finish(server, methodId, NULL, 1, &arg, 1, &arg);
    ck_assert_uint_eq(retval, UA_STATUSCODE_GOOD);
    retval = UA_Server_addReference(
        server, methodId,
        UA_NODEID_NUMERIC(0, UA_NS0ID_HASMODELLINGRULE),
        UA_EXPANDEDNODEID_NUMERIC(0, UA_NS0ID_MODELLINGRULE_MANDATORY), true);
    ck_assert_uint_eq(retval, UA_STATUSCODE_GOOD);

    UA_ObjectAttributes objectAttr = UA_ObjectAttributes_default;
    objectAttr.displayName = UA_LOCALIZEDTEXT("en-US", "Owner");
    UA_QualifiedName path = UA_QUALIFIEDNAME(1, "Run");

    UA_NodeId sharedOwner = UA_NODEID_NUMERIC(1, 80803);
    retval = UA_Server_addObjectNode(
        server, sharedOwner, UA_NODEID_NUMERIC(0, UA_NS0ID_OBJECTSFOLDER),
        UA_NODEID_NUMERIC(0, UA_NS0ID_HASCOMPONENT),
        UA_QUALIFIEDNAME(1, "SharedOwner"), typeId,
        objectAttr, NULL, NULL);
    ck_assert_uint_eq(retval, UA_STATUSCODE_GOOD);
    UA_NodeId sharedMethod = browseMethodChild(sharedOwner, UA_NS0ID(HASCOMPONENT), path);
    ck_assert(UA_NodeId_equal(&sharedMethod, &methodId));
    UA_NodeId_clear(&sharedMethod);

    /* Replacing the declaration's callback must not affect new instances. */
    UA_NodeId inputId = browseMethodChild(methodId, UA_NS0ID(HASPROPERTY),
                                          UA_QUALIFIEDNAME(0, "InputArguments"));
    ck_assert_uint_eq(UA_Server_setNodeLocks(server, inputId, 0), UA_STATUSCODE_GOOD);
    UA_CallbackValueSource empty = {NULL, NULL};
    retval = UA_Server_setVariableNode_callbackValueSource(server, inputId, empty);
    ck_assert_uint_eq(retval, UA_STATUSCODE_GOOD);
    UA_NodeId_clear(&inputId);

    UA_Server_getConfig(server)->copyMethodsOnInstances = true;
    UA_NodeId methods[3] = {methodId, UA_NODEID_NULL, UA_NODEID_NULL};
    for(size_t i = 1; i < 3; i++) {
        UA_NodeId owner = UA_NODEID_NUMERIC(1, 80803 + (UA_UInt32)i);
        retval = UA_Server_addObjectNode(
            server, owner, UA_NS0ID(OBJECTSFOLDER), UA_NS0ID(HASCOMPONENT),
            UA_QUALIFIEDNAME(1, "CopiedOwner"), typeId, objectAttr, NULL, NULL);
        ck_assert_uint_eq(retval, UA_STATUSCODE_GOOD);
        methods[i] = browseMethodChild(owner, UA_NS0ID(HASCOMPONENT), path);
        ck_assert(!UA_NodeId_equal(&methods[i], &methodId));
    }

    UA_QualifiedName names[3] = {UA_QUALIFIEDNAME(0, "InputArguments"),
                                 UA_QUALIFIEDNAME(0, "OutputArguments"), optionalName};
    for(size_t n = 0; n < 3; n++) {
        UA_NodeId children[3];
        UA_NodeId refType = n < 2 ? UA_NS0ID(HASPROPERTY) :
            UA_NS0ID(HASOPTIONALINPUTARGUMENTDESCRIPTION);
        for(size_t i = 0; i < 3; i++)
            children[i] = browseMethodChild(methods[i], refType, names[n]);
        ck_assert(!UA_NodeId_equal(&children[0], &children[1]));
        ck_assert(!UA_NodeId_equal(&children[0], &children[2]));
        ck_assert(!UA_NodeId_equal(&children[1], &children[2]));

        /* Each instance exposes its own signature via a locked read callback. */
        if(n < 2) {
            for(size_t i = 1; i < 3; i++) {
                UA_NodeLockMask locks;
                ck_assert_uint_eq(UA_Server_getNodeLocks(server, children[i], &locks),
                                  UA_STATUSCODE_GOOD);
                ck_assert(locks & UA_NODELOCK_CALLBACKS);
                UA_Variant value;
                ck_assert_uint_eq(UA_Server_readValue(server, children[i], &value),
                                  UA_STATUSCODE_GOOD);
                ck_assert(UA_Variant_hasArrayType(&value, &UA_TYPES[UA_TYPES_ARGUMENT]));
                ck_assert_uint_eq(value.arrayLength, 1);
                const UA_Argument *actual = (const UA_Argument*)value.data;
                ck_assert(UA_NodeId_equal(&actual->dataType, &arg.dataType));
                ck_assert(UA_String_equal(&actual->name, &arg.name));
                UA_Variant_clear(&value);
            }
        }
        for(size_t i = 0; i < 3; i++)
            UA_NodeId_clear(&children[i]);
    }
    ck_assert_uint_eq(UA_Server_deleteNode(server, methods[1], true), UA_STATUSCODE_GOOD);
    UA_NodeId_clear(&methods[1]);
    UA_NodeId_clear(&methods[2]);
#endif
} END_TEST

START_TEST(RecursiveMandatoryChildDepthIsLimited) {
#ifdef UA_GENERATED_NAMESPACE_ZERO
    UA_NodeId typeId = UA_NODEID_NUMERIC(1, 80901);
    UA_VariableTypeAttributes typeAttr = UA_VariableTypeAttributes_default;
    typeAttr.displayName = UA_LOCALIZEDTEXT("en-US", "RecursiveType");
    typeAttr.dataType = UA_TYPES[UA_TYPES_INT32].typeId;
    typeAttr.valueRank = UA_VALUERANK_SCALAR;
    UA_Int32 value = 0;
    UA_Variant_setScalar(&typeAttr.value, &value, &UA_TYPES[UA_TYPES_INT32]);
    UA_StatusCode retval =
        UA_Server_addVariableTypeNode(server, typeId,
                                      UA_NODEID_NUMERIC(0, UA_NS0ID_BASEDATAVARIABLETYPE),
                                      UA_NODEID_NUMERIC(0, UA_NS0ID_HASSUBTYPE),
                                      UA_QUALIFIEDNAME(1, "RecursiveType"),
                                      UA_NODEID_NULL, typeAttr, NULL, NULL);
    ck_assert_uint_eq(retval, UA_STATUSCODE_GOOD);

    /* Add a child with the recursive type. It becomes dangerous only after
     * the Mandatory modelling rule is attached. */
    UA_NodeId childId = UA_NODEID_NUMERIC(1, 80902);
    UA_VariableAttributes childAttr = UA_VariableAttributes_default;
    childAttr.displayName = UA_LOCALIZEDTEXT("en-US", "RecursiveChild");
    childAttr.dataType = UA_TYPES[UA_TYPES_INT32].typeId;
    childAttr.valueRank = UA_VALUERANK_SCALAR;
    UA_Variant_setScalar(&childAttr.value, &value, &UA_TYPES[UA_TYPES_INT32]);
    retval =
        UA_Server_addVariableNode(server, childId, typeId,
                                  UA_NODEID_NUMERIC(0, UA_NS0ID_HASCOMPONENT),
                                  UA_QUALIFIEDNAME(1, "RecursiveChild"), typeId,
                                  childAttr, NULL, NULL);
    ck_assert_uint_eq(retval, UA_STATUSCODE_GOOD);

    retval =
        UA_Server_addReference(server, childId,
                               UA_NODEID_NUMERIC(0, UA_NS0ID_HASMODELLINGRULE),
                               UA_EXPANDEDNODEID_NUMERIC(
                                   0, UA_NS0ID_MODELLINGRULE_MANDATORY),
                               true);
    ck_assert_uint_eq(retval, UA_STATUSCODE_GOOD);

    UA_NodeId instanceId = UA_NODEID_NUMERIC(1, 80903);
    UA_VariableAttributes instanceAttr = UA_VariableAttributes_default;
    instanceAttr.displayName = UA_LOCALIZEDTEXT("en-US", "RecursiveInstance");
    instanceAttr.dataType = UA_TYPES[UA_TYPES_INT32].typeId;
    instanceAttr.valueRank = UA_VALUERANK_SCALAR;
    UA_Variant_setScalar(&instanceAttr.value, &value, &UA_TYPES[UA_TYPES_INT32]);
    retval =
        UA_Server_addVariableNode(server, instanceId,
                                  UA_NODEID_NUMERIC(0, UA_NS0ID_OBJECTSFOLDER),
                                  UA_NODEID_NUMERIC(0, UA_NS0ID_HASCOMPONENT),
                                  UA_QUALIFIEDNAME(1, "RecursiveInstance"), typeId,
                                  instanceAttr, NULL, NULL);
    ck_assert_uint_eq(retval, UA_STATUSCODE_BADTYPEDEFINITIONINVALID);
    ck_assert_uint_eq(server->nodeInstantiationDepth, 0);

    /* The failed top-level node and its recursively copied children are
     * removed while the error unwinds. */
    UA_NodeClass nodeClass;
    retval = UA_Server_readNodeClass(server, instanceId, &nodeClass);
    ck_assert_uint_eq(retval, UA_STATUSCODE_BADNODEIDUNKNOWN);
#endif
} END_TEST

START_TEST(ObjectWithDynamicVariableChild) {
    /* Add a ServerRedundancyType object */
    UA_ObjectAttributes attr = UA_ObjectAttributes_default;
    attr.displayName = UA_LOCALIZEDTEXT("en-US","my object with variable child");

    UA_NodeId newObjectId;
    UA_NodeId_init(&newObjectId);

    UA_StatusCode res = UA_Server_addObjectNode(server, UA_NODEID_NULL,
                                  UA_NODEID_NUMERIC(0, UA_NS0ID_OBJECTSFOLDER),
                                  UA_NODEID_NUMERIC(0, UA_NS0ID_HASCOMPONENT),
                                  UA_QUALIFIEDNAME(0, "MyObjectWithVariableChild"), UA_NODEID_NUMERIC(0, UA_NS0ID_SERVERREDUNDANCYTYPE),
                                  attr, NULL, &newObjectId);
    ck_assert_int_eq(res, UA_STATUSCODE_GOOD);

    UA_BrowsePath bp;
    UA_BrowsePath_init(&bp);
    bp.startingNode = newObjectId;
    bp.relativePath.elementsSize = 1;

    UA_RelativePathElement bpe;
    UA_RelativePathElement_init(&bpe);
    bpe.targetName = UA_QUALIFIEDNAME(0, "RedundancySupport");
    bpe.referenceTypeId = UA_NODEID_NUMERIC(0, UA_NS0ID_HASPROPERTY);
    bp.relativePath.elements = &bpe;

    UA_BrowsePathResult bpr = UA_Server_translateBrowsePathToNodeIds(server, &bp);

    ck_assert_uint_eq(bpr.targetsSize, 1);

    UA_WriteValue wv;
    UA_WriteValue_init(&wv);
    wv.nodeId = bpr.targets->targetId.nodeId;
    wv.attributeId = UA_ATTRIBUTEID_VALUE;
    wv.value.hasValue = UA_TRUE;
    UA_Int32 rt = 1;
    UA_Variant_setScalar(&wv.value.value, &rt, &UA_TYPES[UA_TYPES_INT32]);
    wv.value.hasSourceTimestamp = UA_TRUE;
    wv.value.sourceTimestamp = 12345;

    res = UA_Server_write(server, &wv);
    ck_assert_int_eq(res, UA_STATUSCODE_GOOD);

    UA_ReadValueId rvi;
    UA_ReadValueId_init(&rvi);
    rvi.nodeId = bpr.targets->targetId.nodeId;
    rvi.attributeId = UA_ATTRIBUTEID_VALUE;
    UA_DataValue dv = UA_Server_read(server, &rvi, UA_TIMESTAMPSTORETURN_BOTH);
    ck_assert(dv.hasSourceTimestamp == UA_TRUE);
    ck_assert_int_eq(dv.sourceTimestamp, 12345);

    UA_BrowsePathResult_clear(&bpr);
    UA_DataValue_clear(&dv);
} END_TEST

static UA_NodeId
findReference(const UA_NodeId sourceId, const UA_NodeId refTypeId) {
    UA_BrowseDescription * bDesc = UA_BrowseDescription_new();
    UA_NodeId_copy(&sourceId, &bDesc->nodeId);
    bDesc->browseDirection = UA_BROWSEDIRECTION_FORWARD;
    bDesc->includeSubtypes = true;
    bDesc->resultMask = UA_BROWSERESULTMASK_REFERENCETYPEID;
    UA_BrowseResult bRes = UA_Server_browse(server, 0, bDesc);
    ck_assert(bRes.statusCode == UA_STATUSCODE_GOOD);

    UA_NodeId outNodeId = UA_NODEID_NULL;
    for(size_t i = 0; i < bRes.referencesSize; i++) {
        UA_ReferenceDescription rDesc = bRes.references[i];
        if(UA_NodeId_equal(&rDesc.referenceTypeId, &refTypeId)) {
            UA_NodeId_copy(&rDesc.nodeId.nodeId, &outNodeId);
            break;
        }
    }

    UA_BrowseDescription_clear(bDesc);
    UA_BrowseDescription_delete(bDesc);
    UA_BrowseResult_clear(&bRes);
    return outNodeId;
}

static UA_NodeId
registerRefType(char *forwName, char *invName) {
    UA_NodeId outNodeId;
    UA_ReferenceTypeAttributes refattr = UA_ReferenceTypeAttributes_default;
    refattr.displayName = UA_LOCALIZEDTEXT(NULL, forwName);
    refattr.inverseName = UA_LOCALIZEDTEXT(NULL, invName );
    UA_QualifiedName browseName = UA_QUALIFIEDNAME(1, forwName);
    UA_StatusCode st =
        UA_Server_addReferenceTypeNode(server, UA_NODEID_NULL,
                                       UA_NODEID_NUMERIC(0, UA_NS0ID_NONHIERARCHICALREFERENCES),
                                       UA_NODEID_NUMERIC(0, UA_NS0ID_HASSUBTYPE),
                                       browseName, refattr, NULL, &outNodeId);
    ck_assert(st == UA_STATUSCODE_GOOD);
    return outNodeId;
}

static UA_NodeId
addObjInstance(const UA_NodeId parentNodeId, char *dispName) {
    UA_NodeId outNodeId;
    UA_ObjectAttributes oAttr = UA_ObjectAttributes_default;
    oAttr.displayName = UA_LOCALIZEDTEXT(NULL, dispName);
    UA_QualifiedName browseName = UA_QUALIFIEDNAME(1, dispName);
    UA_StatusCode st =
        UA_Server_addObjectNode(server, UA_NODEID_NULL,
                                parentNodeId, UA_NODEID_NUMERIC(0, UA_NS0ID_HASCOMPONENT),
                                browseName, UA_NODEID_NUMERIC(0, UA_NS0ID_BASEOBJECTTYPE),
                                oAttr, NULL, &outNodeId);
    ck_assert(st == UA_STATUSCODE_GOOD);
    return outNodeId;
}

START_TEST(AddDoubleReference) {
    // create two different reference types
    UA_NodeId ref1TypeId = registerRefType("HasRef1", "IsRefOf1");
    UA_NodeId ref2TypeId = registerRefType("HasRef2", "IsRefOf2");

    // create two different object instances
    UA_NodeId objectsNodeId = UA_NODEID_NUMERIC(0, UA_NS0ID_OBJECTSFOLDER);
    UA_NodeId sourceId = addObjInstance(objectsNodeId, "obj1");
    UA_NodeId targetId = addObjInstance(objectsNodeId, "obj2");

    // connect them twice, one time per reference type
    UA_ExpandedNodeId targetExpId;
    targetExpId.nodeId       = targetId;
    targetExpId.namespaceUri = UA_STRING_NULL;
    targetExpId.serverIndex  = 0;
    UA_StatusCode st;
    st = UA_Server_addReference(server, sourceId, ref1TypeId, targetExpId, true);
    ck_assert(st == UA_STATUSCODE_GOOD);
    st = UA_Server_addReference(server, sourceId, ref2TypeId, targetExpId, true);
    ck_assert(st == UA_STATUSCODE_GOOD);
    /* repetition fails */
    st = UA_Server_addReference(server, sourceId, ref2TypeId, targetExpId, true);
    ck_assert(st != UA_STATUSCODE_GOOD);

    // check references where added
    UA_NodeId targetCheckId;
    targetCheckId = findReference(sourceId, ref1TypeId);
    ck_assert(UA_NodeId_equal(&targetCheckId, &targetId));
    targetCheckId = findReference(sourceId, ref2TypeId);
    ck_assert(UA_NodeId_equal(&targetCheckId, &targetId));


} END_TEST

/* --- Extended coverage tests --- */

START_TEST(AddObjectNode_InvalidParent) {
    UA_ObjectAttributes oAttr = UA_ObjectAttributes_default;
    oAttr.displayName = UA_LOCALIZEDTEXT("en-US", "InvalidParentObj");
    UA_NodeId outId = UA_NODEID_NULL;
    UA_StatusCode retval =
        UA_Server_addObjectNode(server, UA_NODEID_NULL,
                                UA_NODEID_NUMERIC(1, 99999), /* non-existent parent */
                                UA_NODEID_NUMERIC(0, UA_NS0ID_HASCOMPONENT),
                                UA_QUALIFIEDNAME(1, "InvalidParentObj"),
                                UA_NODEID_NUMERIC(0, UA_NS0ID_BASEOBJECTTYPE),
                                oAttr, NULL, &outId);
    ck_assert_int_ne(retval, UA_STATUSCODE_GOOD);
    /* The inserted node is rolled back. The output must not name it. */
    ck_assert(UA_NodeId_isNull(&outId));
} END_TEST

START_TEST(AddVariableNode_WrongDataType) {
    /* Add a variable with a value that doesn't match the DataType */
    UA_VariableAttributes attr = UA_VariableAttributes_default;
    UA_Int32 myInt = 42;
    UA_Variant_setScalar(&attr.value, &myInt, &UA_TYPES[UA_TYPES_INT32]);
    attr.dataType = UA_TYPES[UA_TYPES_DOUBLE].typeId; /* mismatch */
    attr.valueRank = UA_VALUERANK_SCALAR;
    UA_StatusCode retval =
        UA_Server_addVariableNode(server, UA_NODEID_NULL,
                                  UA_NODEID_NUMERIC(0, UA_NS0ID_OBJECTSFOLDER),
                                  UA_NODEID_NUMERIC(0, UA_NS0ID_ORGANIZES),
                                  UA_QUALIFIEDNAME(1, "WrongDataTypeVar"),
                                  UA_NODEID_NUMERIC(0, UA_NS0ID_BASEDATAVARIABLETYPE),
                                  attr, NULL, NULL);
    ck_assert_int_ne(retval, UA_STATUSCODE_GOOD);
} END_TEST

START_TEST(AddVariableTypeNode) {
    UA_VariableTypeAttributes attr = UA_VariableTypeAttributes_default;
    attr.displayName = UA_LOCALIZEDTEXT("en-US", "TestVarType");
    attr.dataType = UA_TYPES[UA_TYPES_INT32].typeId;
    attr.valueRank = UA_VALUERANK_SCALAR;
    UA_NodeId outId;
    UA_StatusCode retval =
        UA_Server_addVariableTypeNode(server, UA_NODEID_NULL,
                                      UA_NODEID_NUMERIC(0, UA_NS0ID_BASEDATAVARIABLETYPE),
                                      UA_NODEID_NUMERIC(0, UA_NS0ID_HASSUBTYPE),
                                      UA_QUALIFIEDNAME(1, "TestVarType"),
                                      UA_NODEID_NUMERIC(0, UA_NS0ID_BASEDATAVARIABLETYPE),
                                      attr, NULL, &outId);
    ck_assert_int_eq(retval, UA_STATUSCODE_GOOD);

    /* Read back to verify */
    UA_NodeClass nc;
    retval = UA_Server_readNodeClass(server, outId, &nc);
    ck_assert_int_eq(retval, UA_STATUSCODE_GOOD);
    ck_assert_int_eq(nc, UA_NODECLASS_VARIABLETYPE);
} END_TEST

START_TEST(AddDataTypeNode) {
    UA_DataTypeAttributes attr = UA_DataTypeAttributes_default;
    attr.displayName = UA_LOCALIZEDTEXT("en-US", "TestDataType");
    UA_NodeId outId;
    UA_StatusCode retval =
        UA_Server_addDataTypeNode(server, UA_NODEID_NULL,
                                  UA_NODEID_NUMERIC(0, UA_NS0ID_BASEDATATYPE),
                                  UA_NODEID_NUMERIC(0, UA_NS0ID_HASSUBTYPE),
                                  UA_QUALIFIEDNAME(1, "TestDataType"),
                                  attr, NULL, &outId);
    ck_assert_int_eq(retval, UA_STATUSCODE_GOOD);

    UA_NodeClass nc;
    retval = UA_Server_readNodeClass(server, outId, &nc);
    ck_assert_int_eq(retval, UA_STATUSCODE_GOOD);
    ck_assert_int_eq(nc, UA_NODECLASS_DATATYPE);
} END_TEST

START_TEST(AddReferenceTypeNode) {
    UA_ReferenceTypeAttributes attr = UA_ReferenceTypeAttributes_default;
    attr.displayName = UA_LOCALIZEDTEXT("en-US", "TestRefType");
    attr.inverseName = UA_LOCALIZEDTEXT("en-US", "TestRefTypeInverse");
    attr.isAbstract = false;
    attr.symmetric = false;
    UA_NodeId outId;
    UA_StatusCode retval =
        UA_Server_addReferenceTypeNode(server, UA_NODEID_NULL,
                                       UA_NODEID_NUMERIC(0, UA_NS0ID_NONHIERARCHICALREFERENCES),
                                       UA_NODEID_NUMERIC(0, UA_NS0ID_HASSUBTYPE),
                                       UA_QUALIFIEDNAME(1, "TestRefType"),
                                       attr, NULL, &outId);
    ck_assert_int_eq(retval, UA_STATUSCODE_GOOD);

    UA_NodeClass nc;
    retval = UA_Server_readNodeClass(server, outId, &nc);
    ck_assert_int_eq(retval, UA_STATUSCODE_GOOD);
    ck_assert_int_eq(nc, UA_NODECLASS_REFERENCETYPE);
} END_TEST

START_TEST(AddViewNode) {
    UA_ViewAttributes attr = UA_ViewAttributes_default;
    attr.displayName = UA_LOCALIZEDTEXT("en-US", "TestView");
    UA_NodeId outId;
    UA_StatusCode retval =
        UA_Server_addViewNode(server, UA_NODEID_NULL,
                              UA_NODEID_NUMERIC(0, UA_NS0ID_VIEWSFOLDER),
                              UA_NODEID_NUMERIC(0, UA_NS0ID_ORGANIZES),
                              UA_QUALIFIEDNAME(1, "TestView"),
                              attr, NULL, &outId);
    ck_assert_int_eq(retval, UA_STATUSCODE_GOOD);

    UA_NodeClass nc;
    retval = UA_Server_readNodeClass(server, outId, &nc);
    ck_assert_int_eq(retval, UA_STATUSCODE_GOOD);
    ck_assert_int_eq(nc, UA_NODECLASS_VIEW);
} END_TEST

START_TEST(DeleteNode_InvalidId) {
    /* Delete a non-existent node */
    UA_StatusCode retval =
        UA_Server_deleteNode(server, UA_NODEID_NUMERIC(1, 99999), true);
    ck_assert_int_ne(retval, UA_STATUSCODE_GOOD);
} END_TEST

START_TEST(DeleteNode_KeepReferences) {
    /* Add an object node, then delete without removing references */
    UA_ObjectAttributes oAttr = UA_ObjectAttributes_default;
    oAttr.displayName = UA_LOCALIZEDTEXT("en-US", "ToDeleteKeep");
    UA_NodeId outId;
    UA_StatusCode retval =
        UA_Server_addObjectNode(server, UA_NODEID_NULL,
                                UA_NODEID_NUMERIC(0, UA_NS0ID_OBJECTSFOLDER),
                                UA_NODEID_NUMERIC(0, UA_NS0ID_ORGANIZES),
                                UA_QUALIFIEDNAME(1, "ToDeleteKeep"),
                                UA_NODEID_NUMERIC(0, UA_NS0ID_BASEOBJECTTYPE),
                                oAttr, NULL, &outId);
    ck_assert_int_eq(retval, UA_STATUSCODE_GOOD);

    /* Delete with deleteTargetReferences=false */
    retval = UA_Server_deleteNode(server, outId, false);
    ck_assert_int_eq(retval, UA_STATUSCODE_GOOD);

    /* Verify node is gone */
    UA_NodeClass nc;
    retval = UA_Server_readNodeClass(server, outId, &nc);
    ck_assert_int_ne(retval, UA_STATUSCODE_GOOD);
} END_TEST


START_TEST(DeleteReference) {
    /* Add two objects and a reference between them */
    UA_NodeId objectsNodeId = UA_NODEID_NUMERIC(0, UA_NS0ID_OBJECTSFOLDER);
    UA_NodeId sourceId = addObjInstance(objectsNodeId, "delRefSource");
    UA_NodeId targetId = addObjInstance(objectsNodeId, "delRefTarget");

    UA_NodeId refTypeId = registerRefType("HasDelRef", "IsDelRefOf");
    UA_ExpandedNodeId targetExpId;
    targetExpId.nodeId = targetId;
    targetExpId.namespaceUri = UA_STRING_NULL;
    targetExpId.serverIndex = 0;

    UA_StatusCode st =
        UA_Server_addReference(server, sourceId, refTypeId, targetExpId, true);
    ck_assert_int_eq(st, UA_STATUSCODE_GOOD);

    /* Delete the reference */
    st = UA_Server_deleteReference(server, sourceId, refTypeId, true,
                                   targetExpId, true);
    ck_assert_int_eq(st, UA_STATUSCODE_GOOD);

    /* Verify it's gone by trying to delete again */
    st = UA_Server_deleteReference(server, sourceId, refTypeId, true,
                                   targetExpId, true);
    ck_assert_int_ne(st, UA_STATUSCODE_GOOD);
} END_TEST

START_TEST(AddReference_InvalidRefType) {
    UA_NodeId objectsNodeId = UA_NODEID_NUMERIC(0, UA_NS0ID_OBJECTSFOLDER);
    UA_NodeId sourceId = addObjInstance(objectsNodeId, "refSrc");
    UA_NodeId targetId = addObjInstance(objectsNodeId, "refTgt");

    UA_ExpandedNodeId targetExpId;
    targetExpId.nodeId = targetId;
    targetExpId.namespaceUri = UA_STRING_NULL;
    targetExpId.serverIndex = 0;

    /* Use an invalid (non-existent) reference type */
    UA_StatusCode st =
        UA_Server_addReference(server, sourceId,
                               UA_NODEID_NUMERIC(1, 99999),
                               targetExpId, true);
    ck_assert_int_ne(st, UA_STATUSCODE_GOOD);
} END_TEST

START_TEST(AddReference_AbstractRefType_rejected) {
    /* Part 3: references with an abstract ReferenceType shall not be added.
     * AddNodes already rejects an abstract parent reference; AddReferences
     * must reject the same types. */
    UA_NodeId objectsNodeId = UA_NODEID_NUMERIC(0, UA_NS0ID_OBJECTSFOLDER);
    UA_NodeId sourceId = addObjInstance(objectsNodeId, "absRefSrc");
    UA_NodeId targetId = addObjInstance(objectsNodeId, "absRefTgt");

    UA_ExpandedNodeId targetExpId;
    UA_ExpandedNodeId_init(&targetExpId);
    targetExpId.nodeId = targetId;

    const UA_UInt32 abstractRefs[] = {
        UA_NS0ID_REFERENCES,
        UA_NS0ID_HIERARCHICALREFERENCES,
        UA_NS0ID_HASCHILD,
        UA_NS0ID_AGGREGATES
    };
    for(size_t i = 0; i < sizeof(abstractRefs) / sizeof(abstractRefs[0]); i++) {
        UA_StatusCode st =
            UA_Server_addReference(server, sourceId,
                                   UA_NODEID_NUMERIC(0, abstractRefs[i]),
                                   targetExpId, true);
        ck_assert_uint_eq(st, UA_STATUSCODE_BADREFERENCENOTALLOWED);
    }

    /* Control: a concrete reference type is accepted. */
    UA_StatusCode st =
        UA_Server_addReference(server, sourceId,
                               UA_NODEID_NUMERIC(0, UA_NS0ID_ORGANIZES),
                               targetExpId, true);
    ck_assert_uint_eq(st, UA_STATUSCODE_GOOD);
} END_TEST

START_TEST(AddReference_InvalidTargetNodeClass) {
    UA_NodeId refTypeId = registerRefType("HasTypedRef", "IsTypedRefOf");
    UA_NodeId objectsNodeId = UA_NODEID_NUMERIC(0, UA_NS0ID_OBJECTSFOLDER);
    UA_NodeId sourceId = addObjInstance(objectsNodeId, "typedRefSrc");
    UA_NodeId targetId = addObjInstance(objectsNodeId, "typedRefTgt");

    UA_AddReferencesItem item;
    UA_AddReferencesItem_init(&item);
    item.sourceNodeId = sourceId;
    item.referenceTypeId = refTypeId;
    item.isForward = true;
    item.targetNodeId.nodeId = targetId;
    item.targetNodeClass = UA_NODECLASS_VARIABLE;

    UA_AddReferencesRequest request;
    UA_AddReferencesRequest_init(&request);
    request.referencesToAddSize = 1;
    request.referencesToAdd = &item;

    UA_AddReferencesResponse response;
    UA_AddReferencesResponse_init(&response);

    lockServer(server);
    Service_AddReferences(server, &request, &response);
    unlockServer(server);

    ck_assert_uint_eq(response.responseHeader.serviceResult, UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(response.resultsSize, 1);
    ck_assert_uint_eq(response.results[0], UA_STATUSCODE_BADNODECLASSINVALID);

    UA_NodeId targetCheckId = findReference(sourceId, refTypeId);
    ck_assert(UA_NodeId_isNull(&targetCheckId));

    UA_AddReferencesResponse_clear(&response);
} END_TEST

START_TEST(AddReference_NonRefTypeAsRefType_rejected) {
    /* src/server/ua_services_nodemanagement.c:2284-2291:
     *   if(refType->head.nodeClass != UA_NODECLASS_REFERENCETYPE) {
     *     *retval = UA_STATUSCODE_BADREFERENCETYPEIDINVALID;
     * Use a Variable node as the refType argument. */
    UA_NodeId objectsNodeId = UA_NODEID_NUMERIC(0, UA_NS0ID_OBJECTSFOLDER);
    UA_NodeId sourceId = addObjInstance(objectsNodeId, "refSrcNR");
    UA_NodeId targetId = addObjInstance(objectsNodeId, "refTgtNR");

    /* Add a Variable node to be used as a (non-)refType */
    UA_VariableAttributes vAttr = UA_VariableAttributes_default;
    UA_Int32 val = 1;
    UA_Variant_setScalar(&vAttr.value, &val, &UA_TYPES[UA_TYPES_INT32]);
    UA_NodeId varId;
    UA_StatusCode st = UA_Server_addVariableNode(
        server, UA_NODEID_NULL, objectsNodeId,
        UA_NODEID_NUMERIC(0, UA_NS0ID_ORGANIZES),
        UA_QUALIFIEDNAME(1, "NotARefType"),
        UA_NODEID_NUMERIC(0, UA_NS0ID_BASEDATAVARIABLETYPE),
        vAttr, NULL, &varId);
    ck_assert_uint_eq(st, UA_STATUSCODE_GOOD);

    UA_ExpandedNodeId targetExpId;
    targetExpId.nodeId = targetId;
    targetExpId.namespaceUri = UA_STRING_NULL;
    targetExpId.serverIndex = 0;

    st = UA_Server_addReference(server, sourceId, varId, targetExpId, true);
    ck_assert_uint_eq(st, UA_STATUSCODE_BADREFERENCETYPEIDINVALID);
} END_TEST

START_TEST(AddReference_SourceNodeUnknown_rejected) {
    /* src/server/ua_services_nodemanagement.c:2328-2332:
     *   if(!sourceNode) { *retval = UA_STATUSCODE_BADSOURCENODEIDINVALID; }
     * Use a known refType + known target, but a non-existent source. */
    UA_NodeId objectsNodeId = UA_NODEID_NUMERIC(0, UA_NS0ID_OBJECTSFOLDER);
    UA_NodeId targetId = addObjInstance(objectsNodeId, "refTgtSU");
    UA_NodeId refTypeId = registerRefType("HasSrcUnk", "IsSrcUnkOf");

    UA_ExpandedNodeId targetExpId;
    targetExpId.nodeId = targetId;
    targetExpId.namespaceUri = UA_STRING_NULL;
    targetExpId.serverIndex = 0;

    UA_StatusCode st = UA_Server_addReference(
        server, UA_NODEID_NUMERIC(1, 99999), refTypeId, targetExpId, true);
    ck_assert_uint_eq(st, UA_STATUSCODE_BADSOURCENODEIDINVALID);
} END_TEST

START_TEST(AddReference_TargetNodeUnknown_rejected) {
    /* src/server/ua_services_nodemanagement.c:2313-2318:
     *   if(!targetNode) { *retval = UA_STATUSCODE_BADTARGETNODEIDINVALID; }
     * A local target that does not exist. */
    UA_NodeId objectsNodeId = UA_NODEID_NUMERIC(0, UA_NS0ID_OBJECTSFOLDER);
    UA_NodeId sourceId = addObjInstance(objectsNodeId, "refSrcTU");
    UA_NodeId refTypeId = registerRefType("HasTgtUnk", "IsTgtUnkOf");

    UA_ExpandedNodeId targetExpId;
    targetExpId.nodeId = UA_NODEID_NUMERIC(1, 88888);
    targetExpId.namespaceUri = UA_STRING_NULL;
    targetExpId.serverIndex = 0;

    UA_StatusCode st = UA_Server_addReference(
        server, sourceId, refTypeId, targetExpId, true);
    ck_assert_uint_eq(st, UA_STATUSCODE_BADTARGETNODEIDINVALID);
} END_TEST

START_TEST(AddReference_SourceEqualsTarget_rejected) {
    /* Local self-references must not return Good without adding a reference.
     * Existing node -> BadInvalidSelfReference after existence validation. */
    UA_NodeId objectsNodeId = UA_NODEID_NUMERIC(0, UA_NS0ID_OBJECTSFOLDER);
    UA_NodeId sourceId = addObjInstance(objectsNodeId, "refSrcET");
    UA_NodeId refTypeId = registerRefType("HasEqTgt", "IsEqTgtOf");

    UA_ExpandedNodeId targetExpId;
    targetExpId.nodeId = sourceId;
    targetExpId.namespaceUri = UA_STRING_NULL;
    targetExpId.serverIndex = 0;

    UA_StatusCode st = UA_Server_addReference(
        server, sourceId, refTypeId, targetExpId, (UA_Boolean)_i);
    ck_assert_uint_eq(st, UA_STATUSCODE_BADINVALIDSELFREFERENCE);

    UA_BrowseDescription bd;
    UA_BrowseDescription_init(&bd);
    bd.nodeId = sourceId;
    bd.referenceTypeId = refTypeId;
    bd.browseDirection = UA_BROWSEDIRECTION_BOTH;
    UA_BrowseResult br = UA_Server_browse(server, 0, &bd);
    ck_assert_uint_eq(br.statusCode, UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(br.referencesSize, 0);
    UA_BrowseResult_clear(&br);
} END_TEST

START_TEST(AddReference_SourceEqualsTarget_unknownNode_rejected) {
    /* Self-reference on a non-existent NodeId must report the missing node,
     * not Good (issue #8114). */
    UA_NodeId missingId = UA_NODEID_NUMERIC(1, 77777);
    UA_NodeId refTypeId = registerRefType("HasEqMiss", "IsEqMissOf");

    UA_ExpandedNodeId targetExpId;
    targetExpId.nodeId = missingId;
    targetExpId.namespaceUri = UA_STRING_NULL;
    targetExpId.serverIndex = 0;

    UA_StatusCode st = UA_Server_addReference(
        server, missingId, refTypeId, targetExpId, (UA_Boolean)_i);
    ck_assert_uint_eq(st, UA_STATUSCODE_BADSOURCENODEIDINVALID);
} END_TEST

START_TEST(AddReferences_SelfReferences_batch) {
    UA_NodeId sourceId = addObjInstance(UA_NODEID_NUMERIC(0, UA_NS0ID_OBJECTSFOLDER),
                                        "selfRefBatch");
    UA_NodeId refTypeId = registerRefType("HasSelfRefBatch", "IsSelfRefBatchOf");

    UA_AddReferencesItem items[3];
    for(size_t i = 0; i < 3; i++) {
        UA_AddReferencesItem_init(&items[i]);
        items[i].sourceNodeId = sourceId;
        items[i].referenceTypeId = refTypeId;
        items[i].isForward = (UA_Boolean)_i;
        items[i].targetNodeId.nodeId = sourceId;
    }
    items[1].sourceNodeId = UA_NODEID_NUMERIC(1, 77777);
    items[1].targetNodeId.nodeId = items[1].sourceNodeId;
    /* The same NodeId on a different server is not a local self-reference. */
    items[2].targetNodeId.serverIndex = 1;

    UA_AddReferencesRequest request;
    UA_AddReferencesRequest_init(&request);
    request.referencesToAddSize = 3;
    request.referencesToAdd = items;
    UA_AddReferencesResponse response;
    UA_AddReferencesResponse_init(&response);

    lockServer(server);
    Service_AddReferences(server, &request, &response);
    unlockServer(server);

    ck_assert_uint_eq(response.responseHeader.serviceResult, UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(response.resultsSize, 3);
    ck_assert_uint_eq(response.results[0], UA_STATUSCODE_BADINVALIDSELFREFERENCE);
    ck_assert_uint_eq(response.results[1], UA_STATUSCODE_BADSOURCENODEIDINVALID);
    ck_assert_uint_eq(response.results[2], UA_STATUSCODE_GOOD);
    UA_AddReferencesResponse_clear(&response);

    /* Only the remote reference is present. Its target has no local attributes. */
    UA_BrowseDescription bd;
    UA_BrowseDescription_init(&bd);
    bd.nodeId = sourceId;
    bd.referenceTypeId = refTypeId;
    bd.browseDirection = UA_BROWSEDIRECTION_BOTH;
    bd.resultMask = UA_BROWSERESULTMASK_ALL;
    UA_BrowseResult br = UA_Server_browse(server, 0, &bd);
    ck_assert_uint_eq(br.statusCode, UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(br.referencesSize, 1);
    UA_ReferenceDescription *rd = &br.references[0];
    ck_assert(UA_ExpandedNodeId_equal(&rd->nodeId, &items[2].targetNodeId));
    ck_assert(UA_NodeId_equal(&rd->referenceTypeId, &refTypeId));
    ck_assert_uint_eq(rd->isForward, (UA_Boolean)_i);
    ck_assert_uint_eq(rd->nodeClass, UA_NODECLASS_UNSPECIFIED);
    ck_assert_uint_eq(rd->browseName.name.length, 0);
    UA_BrowseResult_clear(&br);

    UA_StatusCode st = UA_Server_deleteReference(server, sourceId, refTypeId,
                                                 (UA_Boolean)_i,
                                                 items[2].targetNodeId, false);
    ck_assert_uint_eq(st, UA_STATUSCODE_GOOD);
    br = UA_Server_browse(server, 0, &bd);
    ck_assert_uint_eq(br.statusCode, UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(br.referencesSize, 0);
    UA_BrowseResult_clear(&br);
} END_TEST

/* Reproduction from PR #8886: add, browse and delete a remote reference, with
 * each edit repeated. */
START_TEST(RemoteReference_repeatedAddAndDelete) {
    UA_NodeId sourceId = addObjInstance(UA_NS0ID(OBJECTSFOLDER), "remoteRepeat");
    UA_ExpandedNodeId remote = UA_EXPANDEDNODEID_NUMERIC(1, 7001);
    remote.serverIndex = 1;

    ck_assert_uint_eq(UA_Server_addReference(server, sourceId, UA_NS0ID(HASCOMPONENT),
                                             remote, true), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(UA_Server_addReference(server, sourceId, UA_NS0ID(HASCOMPONENT),
                                             remote, true),
                      UA_STATUSCODE_BADDUPLICATEREFERENCENOTALLOWED);

    /* The reference is reported once, independent of the result mask */
    const UA_UInt32 masks[2] = {UA_BROWSERESULTMASK_NONE, UA_BROWSERESULTMASK_ALL};
    UA_BrowseDescription bd;
    UA_BrowseDescription_init(&bd);
    bd.nodeId = sourceId;
    bd.referenceTypeId = UA_NS0ID(HASCOMPONENT);
    bd.browseDirection = UA_BROWSEDIRECTION_FORWARD;
    for(size_t i = 0; i < 2; i++) {
        bd.resultMask = masks[i];
        UA_BrowseResult br = UA_Server_browse(server, 0, &bd);
        ck_assert_uint_eq(br.statusCode, UA_STATUSCODE_GOOD);
        ck_assert_uint_eq(br.referencesSize, 1);
        ck_assert(UA_ExpandedNodeId_equal(&br.references[0].nodeId, &remote));
        UA_BrowseResult_clear(&br);
    }

    ck_assert_uint_eq(UA_Server_deleteReference(server, sourceId, UA_NS0ID(HASCOMPONENT),
                                                true, remote, true), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(UA_Server_deleteReference(server, sourceId, UA_NS0ID(HASCOMPONENT),
                                                true, remote, true),
                      UA_STATUSCODE_UNCERTAINREFERENCENOTDELETED);
} END_TEST

/* A remote HasProperty parent has an unknown NodeClass. It must not be taken
 * for the parent Method of an argument property. */
START_TEST(AddNode_RemoteParentKeepsVariableDynamic) {
    UA_NodeId varId;
    UA_VariableAttributes attr = UA_VariableAttributes_default;
    ck_assert_uint_eq(UA_Server_addNode_begin(
        server, UA_NODECLASS_VARIABLE, UA_NODEID_NULL, UA_NS0ID(OBJECTSFOLDER),
        UA_NS0ID(ORGANIZES), UA_QUALIFIEDNAME(1, "RemoteParentVar"),
        UA_NS0ID(BASEDATAVARIABLETYPE), &attr, &UA_TYPES[UA_TYPES_VARIABLEATTRIBUTES],
        NULL, &varId), UA_STATUSCODE_GOOD);
    UA_ExpandedNodeId parent = UA_EXPANDEDNODEID_NUMERIC(1, 1000);
    parent.serverIndex = 1;
    ck_assert_uint_eq(UA_Server_addReference(server, varId, UA_NS0ID(HASPROPERTY),
                                             parent, false), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(UA_Server_addNode_finish(server, varId), UA_STATUSCODE_GOOD);

    lockServer(server);
    const UA_Node *node = UA_NODESTORE_GET(server, &varId);
    ck_assert_ptr_nonnull(node);
    UA_Boolean isDynamic = node->variableNode.isDynamic;
    UA_NODESTORE_RELEASE(server, node);
    unlockServer(server);
    ck_assert(isDynamic);
} END_TEST

/* Stored remote targets are returned once each across BrowseNext. Few targets
 * are stored in an array, many in a tree. */
START_TEST(Browse_StoredRemoteTargets_paged) {
    const UA_UInt32 targets = (_i == 0) ? 3 : 40;
    UA_NodeId sourceId = addObjInstance(UA_NS0ID(OBJECTSFOLDER), "remotePaged");
    UA_NodeId refTypeId = registerRefType("HasRemotePaged", "IsRemotePagedOf");
    for(UA_UInt32 i = 0; i < targets; i++) {
        /* String identifiers need a deep copy in the continuation point */
        char id[32];
        snprintf(id, sizeof(id), "remote-target-%u", (unsigned)i);
        UA_ExpandedNodeId target = UA_EXPANDEDNODEID_STRING(1, id);
        target.serverIndex = i + 1;
        ck_assert_uint_eq(UA_Server_addReference(server, sourceId, refTypeId,
                                                 target, true), UA_STATUSCODE_GOOD);
    }
    /* Mix in a local target */
    ck_assert_uint_eq(UA_Server_addReference(server, sourceId, refTypeId,
                                             UA_NS0EXID(VIEWSFOLDER), true),
                      UA_STATUSCODE_GOOD);

    UA_BrowseDescription bd;
    UA_BrowseDescription_init(&bd);
    bd.nodeId = sourceId;
    bd.referenceTypeId = refTypeId;
    bd.browseDirection = UA_BROWSEDIRECTION_FORWARD;
    bd.resultMask = UA_BROWSERESULTMASK_ALL;

    UA_Boolean seen[41] = {false};
    UA_UInt32 total = 0;
    UA_BrowseResult br = UA_Server_browse(server, 1, &bd);
    while(true) {
        ck_assert_uint_eq(br.statusCode, UA_STATUSCODE_GOOD);
        ck_assert_uint_eq(br.referencesSize, 1);
        UA_UInt32 index = br.references[0].nodeId.serverIndex;
        ck_assert_uint_le(index, targets);
        ck_assert(!seen[index]);
        seen[index] = true;
        total++;
        if(br.continuationPoint.length == 0)
            break;
        UA_BrowseResult next =
            UA_Server_browseNext(server, false, &br.continuationPoint);
        UA_BrowseResult_clear(&br);
        br = next;
    }
    UA_BrowseResult_clear(&br);
    ck_assert_uint_eq(total, targets + 1);
} END_TEST

START_TEST(DeleteReference_InvalidRefType_rejected) {
    /* src/server/ua_services_nodemanagement.c:2444-2446 and 2449-2452:
     *   if(!refType) { *retval = UA_STATUSCODE_BADREFERENCETYPEIDINVALID; }
     *   if(refType->head.nodeClass != UA_NODECLASS_REFERENCETYPE) { ... } */
    UA_NodeId objectsNodeId = UA_NODEID_NUMERIC(0, UA_NS0ID_OBJECTSFOLDER);
    UA_NodeId sourceId = addObjInstance(objectsNodeId, "delRefSrcIR");
    UA_NodeId targetId = addObjInstance(objectsNodeId, "delRefTgtIR");

    UA_ExpandedNodeId targetExpId;
    targetExpId.nodeId = targetId;
    targetExpId.namespaceUri = UA_STRING_NULL;
    targetExpId.serverIndex = 0;

    /* Unknown refType */
    UA_StatusCode st = UA_Server_deleteReference(
        server, sourceId, UA_NODEID_NUMERIC(1, 77777), true,
        targetExpId, false);
    ck_assert_uint_eq(st, UA_STATUSCODE_BADREFERENCETYPEIDINVALID);

    /* Non-ReferenceType node used as refType */
    UA_VariableAttributes vAttr = UA_VariableAttributes_default;
    UA_Int32 val = 1;
    UA_Variant_setScalar(&vAttr.value, &val, &UA_TYPES[UA_TYPES_INT32]);
    UA_NodeId varId;
    st = UA_Server_addVariableNode(
        server, UA_NODEID_NULL, objectsNodeId,
        UA_NODEID_NUMERIC(0, UA_NS0ID_ORGANIZES),
        UA_QUALIFIEDNAME(1, "NotARefTypeForDel"),
        UA_NODEID_NUMERIC(0, UA_NS0ID_BASEDATAVARIABLETYPE),
        vAttr, NULL, &varId);
    ck_assert_uint_eq(st, UA_STATUSCODE_GOOD);

    st = UA_Server_deleteReference(
        server, sourceId, varId, true, targetExpId, false);
    ck_assert_uint_eq(st, UA_STATUSCODE_BADREFERENCETYPEIDINVALID);
} END_TEST

START_TEST(DeleteReference_SourceNodeUnknown_rejected) {
    /* src/server/ua_services_nodemanagement.c:2468-2470:
     *   if(!firstNode) { *retval = UA_STATUSCODE_BADNODEIDUNKNOWN; } */
    UA_NodeId objectsNodeId = UA_NODEID_NUMERIC(0, UA_NS0ID_OBJECTSFOLDER);
    UA_NodeId targetId = addObjInstance(objectsNodeId, "delRefTgtSU");
    UA_NodeId refTypeId = registerRefType("HasDelSU", "IsDelSUOf");

    UA_ExpandedNodeId targetExpId;
    targetExpId.nodeId = targetId;
    targetExpId.namespaceUri = UA_STRING_NULL;
    targetExpId.serverIndex = 0;

    UA_StatusCode st = UA_Server_deleteReference(
        server, UA_NODEID_NUMERIC(1, 66666), refTypeId, true,
        targetExpId, false);
    ck_assert_uint_eq(st, UA_STATUSCODE_BADNODEIDUNKNOWN);
} END_TEST

START_TEST(DeleteReference_BidirectionalSecondDirection) {
    /* src/server/ua_services_nodemanagement.c:2475-2491:
     *   if(!item->deleteBidirectional || item->targetNodeId.serverIndex != 0)
     *     return;
     *   if(UA_ExpandedNodeId_isLocal(&item->targetNodeId)) {
     *     secondNode = UA_NODESTORE_GET_EDIT_SELECTIVE(...);
     *     ...
     *     UA_Node_deleteReference(secondNode, ...);
     *   }
     * Verify that deleteBidirectional=true on a local target exercises
     * the second-direction delete. The existing DeleteReference test
     * asserts GOOD but does not check the second-direction branch. */
    UA_NodeId objectsNodeId = UA_NODEID_NUMERIC(0, UA_NS0ID_OBJECTSFOLDER);
    UA_NodeId sourceId = addObjInstance(objectsNodeId, "delRefBiSrc");
    UA_NodeId targetId = addObjInstance(objectsNodeId, "delRefBiTgt");
    UA_NodeId refTypeId = registerRefType("HasBiDel", "IsBiDelOf");

    UA_ExpandedNodeId targetExpId;
    targetExpId.nodeId = targetId;
    targetExpId.namespaceUri = UA_STRING_NULL;
    targetExpId.serverIndex = 0;

    /* Add bidirectional reference (deleteBidirectional=true means add
     * also goes the other way) */
    UA_StatusCode st = UA_Server_addReference(
        server, sourceId, refTypeId, targetExpId, true);
    ck_assert_uint_eq(st, UA_STATUSCODE_GOOD);

    /* Now delete with deleteBidirectional=true -- second direction
     * branch should be hit */
    st = UA_Server_deleteReference(
        server, sourceId, refTypeId, true, targetExpId, true);
    ck_assert_uint_eq(st, UA_STATUSCODE_GOOD);

    /* A second delete should fail since neither direction exists */
    st = UA_Server_deleteReference(
        server, sourceId, refTypeId, true, targetExpId, true);
    ck_assert_uint_ne(st, UA_STATUSCODE_GOOD);
} END_TEST

/* Nodestore reference hooks. The test hooks record their calls and, depending
 * on the test, add or delete the reference through the editable node of the
 * default nodestore, decline with BADNOTSUPPORTED, or fail for one node. */
static UA_Boolean hooksNotSupported;
static UA_NodeId hooksFailNode;
static size_t hooksAdds, hooksDeletes;

static UA_NodeId hooksSource, hooksTarget, hooksRefType;
static UA_ExpandedNodeId hooksTargetExp;

static UA_StatusCode
hooksEditNode(UA_Nodestore *ns, const UA_NodeId *nodeId, UA_Byte refTypeIndex,
              UA_Boolean isForward, const UA_ExpandedNodeId *target,
              UA_UInt32 targetNameHash, UA_Boolean add) {
    UA_Node *node = ns->getEditNode(ns, nodeId, 0, UA_REFTYPESET(refTypeIndex),
                                    isForward ? UA_BROWSEDIRECTION_FORWARD :
                                                UA_BROWSEDIRECTION_INVERSE);
    if(!node)
        return UA_STATUSCODE_BADNODEIDUNKNOWN;
    UA_StatusCode res = add ?
        UA_Node_addReference(node, refTypeIndex, isForward, target, targetNameHash) :
        UA_Node_deleteReference(node, refTypeIndex, isForward, target);
    ns->releaseNode(ns, node);
    return res;
}

static UA_StatusCode
hooksEditReference(UA_Nodestore *ns, const UA_NodeId *nodeId, UA_Byte refTypeIndex,
                   UA_Boolean isForward, const UA_ExpandedNodeId *target,
                   UA_UInt32 targetNameHash, UA_Boolean add) {
    if(add)
        hooksAdds++;
    else
        hooksDeletes++;
    if(UA_NodeId_equal(nodeId, &hooksFailNode))
        return UA_STATUSCODE_BADOUTOFMEMORY;
    if(hooksNotSupported)
        return UA_STATUSCODE_BADNOTSUPPORTED;
    return hooksEditNode(ns, nodeId, refTypeIndex, isForward, target,
                         targetNameHash, add);
}

/* Add the nodes first: AddNodes adds references, which would run the hooks */
static void
setupReferenceHookNodes(void) {
    UA_NodeId objects = UA_NODEID_NUMERIC(0, UA_NS0ID_OBJECTSFOLDER);
    hooksSource = addObjInstance(objects, "hooksSrc");
    hooksTarget = addObjInstance(objects, "hooksTgt");
    hooksRefType = registerRefType("HasHooksRef", "IsHooksRefOf");
    UA_ExpandedNodeId_init(&hooksTargetExp);
    hooksTargetExp.nodeId = hooksTarget;
}

static void
setupReferenceHooks(void) {
    setupReferenceHookNodes();
    UA_Nodestore *ns = UA_Server_getConfig(server)->nodestore;
    ns->editReference = hooksEditReference;
    hooksNotSupported = false;
    hooksFailNode = UA_NODEID_NULL;
    hooksAdds = hooksDeletes = 0;
}

/* Does the node reference the target in the given direction? */
static UA_Boolean
hasReference(const UA_NodeId nodeId, const UA_NodeId refTypeId,
             const UA_NodeId targetId, UA_BrowseDirection direction) {
    UA_BrowseDescription bd;
    UA_BrowseDescription_init(&bd);
    bd.nodeId = nodeId;
    bd.referenceTypeId = refTypeId;
    bd.browseDirection = direction;
    UA_BrowseResult br = UA_Server_browse(server, 0, &bd);
    ck_assert_uint_eq(br.statusCode, UA_STATUSCODE_GOOD);
    UA_Boolean found = false;
    for(size_t i = 0; i < br.referencesSize; i++) {
        if(UA_NodeId_equal(&br.references[i].nodeId.nodeId, &targetId))
            found = true;
    }
    UA_BrowseResult_clear(&br);
    return found;
}

START_TEST(ReferenceHooks_AddDispatchesToEditReference) {
    setupReferenceHooks();
    UA_StatusCode st =
        UA_Server_addReference(server, hooksSource, hooksRefType, hooksTargetExp, true);
    ck_assert_uint_eq(st, UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(hooksAdds, 2); /* both directions */
    ck_assert_uint_eq(hooksDeletes, 0);
    ck_assert(hasReference(hooksSource, hooksRefType, hooksTarget,
                           UA_BROWSEDIRECTION_FORWARD));
    ck_assert(hasReference(hooksTarget, hooksRefType, hooksSource,
                           UA_BROWSEDIRECTION_INVERSE));
} END_TEST

START_TEST(ReferenceHooks_NotSupportedUsesEditableNode) {
    setupReferenceHooks();
    hooksNotSupported = true;
    UA_StatusCode st =
        UA_Server_addReference(server, hooksSource, hooksRefType, hooksTargetExp, true);
    ck_assert_uint_eq(st, UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(hooksAdds, 2);
    ck_assert(hasReference(hooksSource, hooksRefType, hooksTarget,
                           UA_BROWSEDIRECTION_FORWARD));
    ck_assert(hasReference(hooksTarget, hooksRefType, hooksSource,
                           UA_BROWSEDIRECTION_INVERSE));
} END_TEST

/* The second direction fails: the server deletes the first direction again */
START_TEST(ReferenceHooks_RollbackDeletesFirstDirection) {
    setupReferenceHooks();
    hooksFailNode = hooksTarget;
    UA_StatusCode st =
        UA_Server_addReference(server, hooksSource, hooksRefType, hooksTargetExp, true);
    ck_assert_uint_eq(st, UA_STATUSCODE_BADOUTOFMEMORY);
    ck_assert_uint_eq(hooksAdds, 2);
    ck_assert_uint_eq(hooksDeletes, 1);
    ck_assert(!hasReference(hooksSource, hooksRefType, hooksTarget,
                            UA_BROWSEDIRECTION_FORWARD));
} END_TEST

START_TEST(ReferenceHooks_DeleteDispatchesToEditReference) {
    setupReferenceHooks();
    UA_StatusCode st =
        UA_Server_addReference(server, hooksSource, hooksRefType, hooksTargetExp, true);
    ck_assert_uint_eq(st, UA_STATUSCODE_GOOD);
    st = UA_Server_deleteReference(server, hooksSource, hooksRefType, true,
                                   hooksTargetExp, true);
    ck_assert_uint_eq(st, UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(hooksDeletes, 2); /* both directions */
    ck_assert(!hasReference(hooksSource, hooksRefType, hooksTarget,
                            UA_BROWSEDIRECTION_FORWARD));
    ck_assert(!hasReference(hooksTarget, hooksRefType, hooksSource,
                            UA_BROWSEDIRECTION_INVERSE));
} END_TEST

/* The source holds the reference but the target lost its inverse. Adding the
 * reference again fails for the target: the reference of the source existed
 * before and must stay. */
START_TEST(ReferenceHooks_FailedAddKeepsExistingReference) {
    setupReferenceHooks();
    UA_StatusCode st =
        UA_Server_addReference(server, hooksSource, hooksRefType, hooksTargetExp, true);
    ck_assert_uint_eq(st, UA_STATUSCODE_GOOD);
    UA_ExpandedNodeId sourceExpId;
    UA_ExpandedNodeId_init(&sourceExpId);
    sourceExpId.nodeId = hooksSource;
    st = UA_Server_deleteReference(server, hooksTarget, hooksRefType, false,
                                   sourceExpId, false);
    ck_assert_uint_eq(st, UA_STATUSCODE_GOOD);
    ck_assert(hasReference(hooksSource, hooksRefType, hooksTarget,
                           UA_BROWSEDIRECTION_FORWARD));
    ck_assert(!hasReference(hooksTarget, hooksRefType, hooksSource,
                            UA_BROWSEDIRECTION_INVERSE));

    hooksFailNode = hooksTarget;
    hooksDeletes = 0;
    st = UA_Server_addReference(server, hooksSource, hooksRefType, hooksTargetExp, true);
    ck_assert_uint_eq(st, UA_STATUSCODE_BADOUTOFMEMORY);
    ck_assert_uint_eq(hooksDeletes, 0);
    ck_assert(hasReference(hooksSource, hooksRefType, hooksTarget,
                           UA_BROWSEDIRECTION_FORWARD));
} END_TEST

/* A duplicate is reported with the status code of the editable-node path. The
 * rollback must not remove the reference that existed before. */
START_TEST(ReferenceHooks_DuplicateKeepsReference) {
    setupReferenceHooks();
    UA_StatusCode st =
        UA_Server_addReference(server, hooksSource, hooksRefType, hooksTargetExp, true);
    ck_assert_uint_eq(st, UA_STATUSCODE_GOOD);
    st = UA_Server_addReference(server, hooksSource, hooksRefType, hooksTargetExp, true);
    ck_assert_uint_eq(st, UA_STATUSCODE_BADDUPLICATEREFERENCENOTALLOWED);
    ck_assert(hasReference(hooksSource, hooksRefType, hooksTarget,
                           UA_BROWSEDIRECTION_FORWARD));
    ck_assert(hasReference(hooksTarget, hooksRefType, hooksSource,
                           UA_BROWSEDIRECTION_INVERSE));
} END_TEST

/* Additional references supplied by the test nodestore. Deletes leave a hole
 * so outstanding positions remain valid. */
typedef struct {
    UA_NodeId source;
    UA_ExpandedNodeId target;
    UA_Byte referenceTypeIndex;
    UA_Boolean isForward;
    UA_UInt32 nameHash;
} ShadowReference;

static ShadowReference shadowRefs[35];
static size_t shadowSize, shadowBrowseCalls;

static UA_StatusCode
shadowEdit(UA_Nodestore *ns, const UA_NodeId *source, UA_Byte ri,
           UA_Boolean isForward, const UA_ExpandedNodeId *target,
           UA_UInt32 nameHash, UA_Boolean add) {
    if(!UA_NodeId_equal(ns->getReferenceTypeId(ns, ri), &hooksRefType))
        return UA_STATUSCODE_BADNOTSUPPORTED;
    ck_assert(source->identifierType == UA_NODEIDTYPE_NUMERIC);
    ck_assert(target->nodeId.identifierType == UA_NODEIDTYPE_NUMERIC);
    ck_assert(UA_ExpandedNodeId_isLocal(target));
    for(size_t i = 0; i < shadowSize; i++) {
        ShadowReference *r = &shadowRefs[i];
        if(r->isForward != isForward || !UA_NodeId_equal(&r->source, source) ||
           !UA_ExpandedNodeId_equal(&r->target, target))
            continue;
        if(add)
            return UA_STATUSCODE_BADDUPLICATEREFERENCENOTALLOWED;
        r->source = UA_NODEID_NULL;
        return UA_STATUSCODE_GOOD;
    }
    if(!add)
        return UA_STATUSCODE_BADNOTSUPPORTED; /* May be a node reference */
    ck_assert_uint_lt(shadowSize, sizeof(shadowRefs) / sizeof(shadowRefs[0]));
    ShadowReference *r = &shadowRefs[shadowSize++];
    r->source = *source;
    r->target = *target;
    r->referenceTypeIndex = ri;
    r->isForward = isForward;
    r->nameHash = nameHash;
    return UA_STATUSCODE_GOOD;
}

static UA_StatusCode
shadowBrowse(UA_Nodestore *ns, const UA_NodeId *nodeId,
             const UA_ReferenceTypeSet *types, UA_BrowseDirection direction,
             UA_Guid *position, size_t slots, UA_NodeReferenceKind *kind) {
    shadowBrowseCalls++;
    ck_assert_uint_gt(slots, 0);
    size_t start = position->data1;
    *position = UA_GUID_NULL;
    if(start && start >= shadowSize)
        return UA_STATUSCODE_BADCONTINUATIONPOINTINVALID;
    for(size_t i = start; i < shadowSize; i++) {
        ShadowReference *r = &shadowRefs[i];
        if(!UA_NodeId_equal(&r->source, nodeId) ||
           !UA_ReferenceTypeSet_contains(types, r->referenceTypeIndex) ||
           (direction == UA_BROWSEDIRECTION_FORWARD && !r->isForward) ||
           (direction == UA_BROWSEDIRECTION_INVERSE && r->isForward))
            continue;
        if(kind->targetsSize == slots ||
           (kind->targetsSize && (kind->isInverse == r->isForward ||
                                  kind->referenceTypeIndex != r->referenceTypeIndex))) {
            position->data1 = (UA_UInt32)i;
            break;
        }
        kind->isInverse = !r->isForward;
        kind->referenceTypeIndex = r->referenceTypeIndex;
        UA_ReferenceTarget *t = &kind->targets.array[kind->targetsSize++];
        UA_NodePointer id = UA_NodePointer_fromExpandedNodeId(&r->target);
        ck_assert_uint_eq(UA_NodePointer_copy(id, &t->targetId), UA_STATUSCODE_GOOD);
        t->targetNameHash = r->nameHash;
    }
    return UA_STATUSCODE_GOOD;
}

static void
addShadowTestReference(UA_NodeId source, UA_ExpandedNodeId target) {
    UA_StatusCode res = UA_Server_addReference(server, source, hooksRefType, target, true);
    ck_assert_uint_eq(res, UA_STATUSCODE_GOOD);
}

static void
setupShadowReferences(void) {
    setupReferenceHookNodes();
    /* Two native references on the first source and none on the second. */
    addShadowTestReference(hooksSource, UA_NS0EXID(OBJECTTYPESFOLDER));
    addShadowTestReference(hooksSource, UA_NS0EXID(REFERENCETYPESFOLDER));

    /* Start recording edits on the already configured default nodestore. */
    shadowSize = 0;
    UA_Nodestore *ns = UA_Server_getConfig(server)->nodestore;
    ns->editReference = shadowEdit;
    addShadowTestReference(hooksSource, UA_NS0EXID(DATATYPESFOLDER));
    addShadowTestReference(hooksSource, UA_NS0EXID(VARIABLETYPESFOLDER));
    addShadowTestReference(hooksTarget, UA_NS0EXID(VIEWSFOLDER));
    addShadowTestReference(hooksTarget, UA_NS0EXID(DATATYPESFOLDER));
    ck_assert_uint_eq(shadowSize, 8); /* Both directions of each edit */

    /* The additional references are invisible until the browse hook is installed. */
    ck_assert(!hasReference(hooksSource, hooksRefType, UA_NS0ID(DATATYPESFOLDER),
                            UA_BROWSEDIRECTION_FORWARD));
    ns->getAdditionalReferences = shadowBrowse;
    shadowBrowseCalls = 0;
}

static UA_BrowseDescription
shadowQuery(UA_NodeId source) {
    UA_BrowseDescription bd;
    UA_BrowseDescription_init(&bd);
    bd.nodeId = source;
    bd.referenceTypeId = hooksRefType;
    bd.browseDirection = UA_BROWSEDIRECTION_FORWARD;
    bd.resultMask = UA_BROWSERESULTMASK_BROWSENAME | UA_BROWSERESULTMASK_ISFORWARD;
    return bd;
}

static void
nextShadowPage(UA_BrowseResult *page) {
    ck_assert_uint_gt(page->continuationPoint.length, 0);
    UA_BrowseResult next = UA_Server_browseNext(server, false, &page->continuationPoint);
    UA_BrowseResult_clear(page);
    ck_assert_uint_eq(next.statusCode, UA_STATUSCODE_GOOD);
    *page = next;
}

static void
checkShadowTarget(const UA_BrowseResult *page, size_t index, UA_UInt32 targetId) {
    UA_ExpandedNodeId target = UA_EXPANDEDNODEID_NUMERIC(0, targetId);
    ck_assert_uint_eq(page->statusCode, UA_STATUSCODE_GOOD);
    ck_assert_uint_lt(index, page->referencesSize);
    ck_assert(UA_ExpandedNodeId_equal(&page->references[index].nodeId, &target));
}

START_TEST(ShadowBrowse_NativeThenShadow) {
    setupShadowReferences();
    UA_BrowseDescription bd = shadowQuery(hooksSource);
    UA_BrowseResult page = UA_Server_browse(server, 3, &bd);
    ck_assert_uint_eq(page.statusCode, UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(page.referencesSize, 3);
    checkShadowTarget(&page, 0, UA_NS0ID_OBJECTTYPESFOLDER);
    checkShadowTarget(&page, 1, UA_NS0ID_REFERENCETYPESFOLDER);
    checkShadowTarget(&page, 2, UA_NS0ID_DATATYPESFOLDER);
    UA_QualifiedName name = UA_QUALIFIEDNAME(0, "DataTypes");
    ck_assert(UA_QualifiedName_equal(&page.references[2].browseName, &name));
    ck_assert(page.references[2].isForward);
    ck_assert_uint_eq(shadowBrowseCalls, 1);
    nextShadowPage(&page);
    ck_assert_uint_eq(page.referencesSize, 1);
    checkShadowTarget(&page, 0, UA_NS0ID_VARIABLETYPESFOLDER);
    ck_assert_uint_eq(page.continuationPoint.length, 0);
    UA_BrowseResult_clear(&page);
} END_TEST

START_TEST(ShadowBrowse_PathsAndRecursion) {
    setupShadowReferences();
    UA_QualifiedName name = UA_QUALIFIEDNAME(0, "DataTypes");
    UA_NodeId dataTypes = UA_NS0ID(DATATYPESFOLDER);
    UA_RelativePathElement steps[2] = {
        {hooksRefType, false, false, name},
        {hooksRefType, true, false, UA_QUALIFIEDNAME(1, "hooksTgt")}
    };
    UA_BrowsePath path = {hooksSource, {2, steps}};
    UA_BrowsePathResult result = UA_Server_translateBrowsePathToNodeIds(server, &path);
    ck_assert_uint_eq(result.statusCode, UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(result.targetsSize, 1);
    ck_assert(UA_NodeId_equal(&result.targets[0].targetId.nodeId, &hooksTarget));
    UA_BrowsePathResult_clear(&result);

    lockServer(server);
    UA_NodeId id;
    ck_assert_uint_eq(browseSingleTarget(server, hooksSource, hooksRefType, name, &id),
                      UA_STATUSCODE_GOOD);
    ck_assert(UA_NodeId_equal(&id, &dataTypes));
    UA_NodeId_clear(&id);
    UA_ReferenceTypeSet refs;
    ck_assert_uint_eq(referenceTypeIndices(server, &hooksRefType, &refs, false),
                      UA_STATUSCODE_GOOD);
    ck_assert(isNodeInTree(server, &dataTypes, &hooksTarget, &refs));
    unlockServer(server);

    UA_BrowseDescription bd = shadowQuery(hooksSource);
    UA_ExpandedNodeId *nodes = NULL;
    size_t size = 0;
    ck_assert_uint_eq(UA_Server_browseRecursive(server, &bd, &size, &nodes),
                      UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(size, 4);
    UA_Array_delete(nodes, size, &UA_TYPES[UA_TYPES_EXPANDEDNODEID]);
} END_TEST

static UA_StatusCode
failShadowResume(UA_Nodestore *ns, const UA_NodeId *nodeId,
                 const UA_ReferenceTypeSet *types, UA_BrowseDirection direction,
                 UA_Guid *position, size_t slots, UA_NodeReferenceKind *kind) {
    if(position->data1) {
        *position = UA_GUID_NULL;
        return UA_STATUSCODE_BADCONTINUATIONPOINTINVALID;
    }
    return shadowBrowse(ns, nodeId, types, direction, position, 1, kind);
}

START_TEST(ShadowBrowse_TypeDefinition) {
    setupReferenceHookNodes();
    shadowSize = 0;
    hooksRefType = UA_NS0ID(HASTYPEDEFINITION);
    UA_Nodestore *ns = UA_Server_getConfig(server)->nodestore;
    ns->editReference = shadowEdit;
    ns->getAdditionalReferences = shadowBrowse;
    UA_NodeId obj = addObjInstance(hooksSource, "ExtraType");
    UA_NodeId type = UA_NODEID_NULL;
    UA_NodeId expected = UA_NS0ID(BASEOBJECTTYPE);
    ck_assert_uint_eq(UA_Server_getNodeType(server, obj, &type), UA_STATUSCODE_GOOD);
    ck_assert(UA_NodeId_equal(&type, &expected));
    UA_NodeId_clear(&type);
    UA_BrowseDescription bd = shadowQuery(hooksSource);
    bd.referenceTypeId = UA_NS0ID(HASCOMPONENT);
    bd.resultMask = UA_BROWSERESULTMASK_TYPEDEFINITION;
    UA_BrowseResult br = UA_Server_browse(server, 0, &bd);
    ck_assert_uint_eq(br.statusCode, UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(br.referencesSize, 1);
    ck_assert(UA_NodeId_equal(&br.references[0].typeDefinition.nodeId, &expected));
    UA_BrowseResult_clear(&br);
} END_TEST

static void
countShadowDestructor(UA_Server *s, const UA_NodeId *sessionId, void *sessionContext,
                      const UA_NodeId *id, void *context) {
    ck_assert_ptr_ne(context, NULL);
    ++*(unsigned*)context;
}

/* Fail just the type lookup. Hierarchical traversal still works. */
static UA_StatusCode
failTypeLookup(UA_Nodestore *ns, const UA_NodeId *id, const UA_ReferenceTypeSet *types,
               UA_BrowseDirection direction, UA_Guid *token, size_t slots,
               UA_NodeReferenceKind *kind) {
    if(direction == UA_BROWSEDIRECTION_FORWARD &&
       UA_ReferenceTypeSet_contains(types, UA_REFERENCETYPEINDEX_HASTYPEDEFINITION))
        return UA_STATUSCODE_BADCOMMUNICATIONERROR;
    return shadowBrowse(ns, id, types, direction, token, slots, kind);
}

START_TEST(ShadowBrowse_TypeLookupFailure) {
    setupReferenceHookNodes();
    shadowSize = 0;
    hooksRefType = UA_NS0ID(HASTYPEDEFINITION);
    UA_Nodestore *ns = UA_Server_getConfig(server)->nodestore;
    ns->editReference = shadowEdit;
    ns->getAdditionalReferences = shadowBrowse;
    UA_NodeId id;
    UA_ObjectAttributes attr = UA_ObjectAttributes_default;
    ck_assert_uint_eq(UA_Server_addNode_begin(server, UA_NODECLASS_OBJECT, UA_NODEID_NULL,
        hooksSource, UA_NS0ID(HASCOMPONENT), UA_QUALIFIEDNAME(1, "ExtraType"),
        UA_NS0ID(BASEOBJECTTYPE), &attr, &UA_TYPES[UA_TYPES_OBJECTATTRIBUTES], NULL, &id),
        UA_STATUSCODE_GOOD);
    ns->getAdditionalReferences = failTypeLookup;
    UA_NodeId type = UA_NODEID_NULL;
    ck_assert_uint_eq(UA_Server_getNodeType(server, id, &type), UA_STATUSCODE_BADCOMMUNICATIONERROR);
    ck_assert_uint_eq(UA_Server_addNode_finish(server, id), UA_STATUSCODE_BADCOMMUNICATIONERROR);
    ns->getAdditionalReferences = shadowBrowse;
    ck_assert_uint_eq(UA_Server_addNode_finish(server, id), UA_STATUSCODE_GOOD);

    UA_VariableAttributes var = UA_VariableAttributes_default;
    var.dataType = UA_NS0ID(UINT32);
    UA_UInt32 initial = 1;
    UA_Variant_setScalar(&var.value, &initial, &UA_TYPES[UA_TYPES_UINT32]);
    UA_NodeId child;
    ck_assert_uint_eq(UA_Server_addVariableNode(server, UA_NODEID_NULL, id,
        UA_NS0ID(HASCOMPONENT), UA_QUALIFIEDNAME(1, "Value"), UA_NS0ID(BASEDATAVARIABLETYPE),
        var, NULL, &child), UA_STATUSCODE_GOOD);
    ns->getAdditionalReferences = failTypeLookup;
    ck_assert_uint_eq(UA_Server_writeValueRank(server, child, UA_VALUERANK_SCALAR),
                      UA_STATUSCODE_BADCOMMUNICATIONERROR);

    /* Only the parent has a stored type. A failed type lookup on a child
     * must not interrupt destruction or skip the global destructor. */
    UA_NodeId nodes[] = {hooksSource, id, child};
    unsigned calls[] = {0, 0, 0};
    for(size_t i = 0; i < 3; i++)
        ck_assert_uint_eq(UA_Server_setNodeContext(server, nodes[i], &calls[i]),
                          UA_STATUSCODE_GOOD);
    lifecycle.destructor = countShadowDestructor;
    ck_assert_uint_eq(UA_Server_deleteNode(server, hooksSource, true), UA_STATUSCODE_GOOD);
    lifecycle.destructor = NULL;
    for(size_t i = 0; i < 3; i++) {
        UA_NodeClass cl;
        ck_assert_uint_eq(calls[i], 1);
        ck_assert_uint_eq(UA_Server_readNodeClass(server, nodes[i], &cl),
                          UA_STATUSCODE_BADNODEIDUNKNOWN);
    }
} END_TEST

static void
addRefDuringDelete(UA_Server *s, const UA_NodeId *sessionId, void *sessionContext,
                   const UA_NodeId *id, void *context) {
    if(UA_NodeId_equal(id, &hooksSource))
        addShadowTestReference(hooksTarget, UA_EXPANDEDNODEID_NODEID(hooksSource));
}

START_TEST(ShadowBrowse_DeleteLateReference) {
    setupReferenceHookNodes();
    shadowSize = 0;
    UA_Nodestore *ns = UA_Server_getConfig(server)->nodestore;
    ns->editReference = shadowEdit;
    ns->getAdditionalReferences = shadowBrowse;
    lifecycle.destructor = addRefDuringDelete;
    ck_assert_uint_eq(UA_Server_deleteNode(server, hooksSource, true), UA_STATUSCODE_GOOD);
    lifecycle.destructor = NULL;

    /* The surviving node must lose the link added by the destructor. */
    ck_assert_uint_eq(shadowSize, 2);
    ck_assert(UA_NodeId_equal(&shadowRefs[0].target.nodeId, &hooksSource));
    ck_assert(UA_NodeId_isNull(&shadowRefs[0].source));
} END_TEST

static UA_StatusCode
failInverseParent(UA_Nodestore *ns, const UA_NodeId *id, const UA_ReferenceTypeSet *types,
                  UA_BrowseDirection direction, UA_Guid *token, size_t slots,
                  UA_NodeReferenceKind *kind) {
    if(UA_NodeId_equal(id, &hooksTarget) && direction == UA_BROWSEDIRECTION_INVERSE &&
       UA_ReferenceTypeSet_contains(types, UA_REFERENCETYPEINDEX_HASCOMPONENT))
        return UA_STATUSCODE_BADCOMMUNICATIONERROR;
    return UA_STATUSCODE_GOOD;
}

START_TEST(ShadowBrowse_DeleteParentLookupFailure) {
    hooksSource = addObjInstance(UA_NS0ID(OBJECTSFOLDER), "parent");
    hooksTarget = addObjInstance(hooksSource, "child");
    UA_Nodestore *ns = UA_Server_getConfig(server)->nodestore;
    ns->getAdditionalReferences = failInverseParent;
    unsigned calls = 0;
    ck_assert_uint_eq(UA_Server_setNodeContext(server, hooksSource, &calls), UA_STATUSCODE_GOOD);
    lifecycle.destructor = countShadowDestructor;
    ck_assert_uint_eq(UA_Server_deleteNode(server, hooksSource, true),
                      UA_STATUSCODE_BADCOMMUNICATIONERROR);
    lifecycle.destructor = NULL;
    ck_assert_uint_eq(calls, 0);
    ns->getAdditionalReferences = NULL;
    UA_NodeClass cl;
    ck_assert_uint_eq(UA_Server_readNodeClass(server, hooksSource, &cl), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(UA_Server_readNodeClass(server, hooksTarget, &cl), UA_STATUSCODE_GOOD);
} END_TEST

static UA_StatusCode
makeChildAndFail(UA_Server *s, const UA_NodeId *sessionId, void *sessionContext,
                 const UA_NodeId *id, void **context) {
    if(!UA_NodeId_equal(id, &hooksSource))
        return UA_STATUSCODE_GOOD;
    hooksTarget = addObjInstance(hooksSource, "child");
    UA_Server_getConfig(s)->nodestore->getAdditionalReferences = failInverseParent;
    return UA_STATUSCODE_BADINVALIDSTATE;
}

START_TEST(ShadowBrowse_RollbackParentLookupFailure) {
    hooksSource = UA_NODEID_NUMERIC(1, 905001);
    lifecycle.earlyConstructor = makeChildAndFail;
    UA_StatusCode res = UA_Server_addObjectNode(server, hooksSource, UA_NS0ID(OBJECTSFOLDER),
        UA_NS0ID(ORGANIZES), UA_QUALIFIEDNAME(1, "Failed"), UA_NS0ID(BASEOBJECTTYPE),
        UA_ObjectAttributes_default, NULL, NULL);
    lifecycle.earlyConstructor = NULL;
    UA_Server_getConfig(server)->nodestore->getAdditionalReferences = NULL;
    ck_assert_uint_eq(res, UA_STATUSCODE_BADINVALIDSTATE);

    /* Discard the unfinished root. The child may have another parent. */
    UA_NodeClass cl;
    ck_assert_uint_eq(UA_Server_readNodeClass(server, hooksSource, &cl),
                      UA_STATUSCODE_BADNODEIDUNKNOWN);
    ck_assert_uint_eq(UA_Server_readNodeClass(server, hooksTarget, &cl), UA_STATUSCODE_GOOD);
} END_TEST

/* Stored instances remain visible even when additional references fail. */
static UA_StatusCode
failRollbackSubtypeLookup(UA_Nodestore *ns, const UA_NodeId *id,
                   const UA_ReferenceTypeSet *types, UA_BrowseDirection direction,
                   UA_Guid *token, size_t slots, UA_NodeReferenceKind *kind) {
    if(UA_NodeId_equal(id, &hooksSource))
        return UA_STATUSCODE_BADCOMMUNICATIONERROR;
    return UA_STATUSCODE_GOOD;
}

START_TEST(ShadowBrowse_RollbackTypeLookupFailure) {
    hooksSource = UA_NODEID_NUMERIC(1, 905002);
    UA_Nodestore *ns = UA_Server_getConfig(server)->nodestore;
    ns->getAdditionalReferences = failRollbackSubtypeLookup;
    ck_assert_uint_eq(UA_Server_addObjectTypeNode(server, hooksSource, UA_NS0ID(BASEOBJECTTYPE),
        UA_NS0ID(HASSUBTYPE), UA_QUALIFIEDNAME(1, "FailedType"),
        UA_ObjectTypeAttributes_default, NULL, NULL), UA_STATUSCODE_BADCOMMUNICATIONERROR);
    ns->getAdditionalReferences = NULL;
    UA_NodeClass cl;
    ck_assert_uint_eq(UA_Server_readNodeClass(server, hooksSource, &cl),
                      UA_STATUSCODE_BADNODEIDUNKNOWN);
    ck_assert_uint_eq(UA_Server_addObjectTypeNode(server, hooksSource, UA_NS0ID(BASEOBJECTTYPE),
        UA_NS0ID(HASSUBTYPE), UA_QUALIFIEDNAME(1, "FailedType"),
        UA_ObjectTypeAttributes_default, NULL, NULL), UA_STATUSCODE_GOOD);
} END_TEST

static UA_StatusCode
addInstanceAndFail(UA_Server *s, const UA_NodeId *sessionId, void *sessionContext,
                    const UA_NodeId *id, void **context) {
    if(!UA_NodeId_equal(id, &hooksSource))
        return UA_STATUSCODE_GOOD;
    ck_assert_uint_eq(UA_Server_addObjectNode(s, UA_NODEID_NULL, UA_NS0ID(OBJECTSFOLDER),
        UA_NS0ID(ORGANIZES), UA_QUALIFIEDNAME(1, "Instance"), hooksSource,
        UA_ObjectAttributes_default, NULL, &hooksTarget), UA_STATUSCODE_GOOD);
    UA_Server_getConfig(s)->nodestore->getAdditionalReferences = failRollbackSubtypeLookup;
    return UA_STATUSCODE_BADINVALIDSTATE;
}

START_TEST(ShadowBrowse_RollbackTypeKeepsInstances) {
    hooksSource = UA_NODEID_NUMERIC(1, 905003);
    lifecycle.earlyConstructor = addInstanceAndFail;
    ck_assert_uint_eq(UA_Server_addObjectTypeNode(server, hooksSource, UA_NS0ID(BASEOBJECTTYPE),
        UA_NS0ID(HASSUBTYPE), UA_QUALIFIEDNAME(1, "UsedType"),
        UA_ObjectTypeAttributes_default, NULL, NULL), UA_STATUSCODE_BADINVALIDSTATE);
    lifecycle.earlyConstructor = NULL;
    UA_Server_getConfig(server)->nodestore->getAdditionalReferences = NULL;
    UA_NodeClass cl;
    ck_assert_uint_eq(UA_Server_readNodeClass(server, hooksSource, &cl), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(UA_Server_readNodeClass(server, hooksTarget, &cl), UA_STATUSCODE_GOOD);
} END_TEST

START_TEST(ShadowBrowse_DeleteResumeFailure) {
    setupShadowReferences();
    UA_Nodestore *ns = UA_Server_getConfig(server)->nodestore;
    ns->getAdditionalReferences = failShadowResume;
    unsigned calls = 0;
    ck_assert_uint_eq(UA_Server_setNodeContext(server, hooksSource, &calls), UA_STATUSCODE_GOOD);
    lifecycle.destructor = countShadowDestructor;
    ck_assert_uint_eq(UA_Server_checkDeleteNode(server, hooksSource, true), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(calls, 0);
    ck_assert_uint_eq(UA_Server_deleteNode(server, hooksSource, true), UA_STATUSCODE_GOOD);
    lifecycle.destructor = NULL;
    ck_assert_uint_eq(calls, 1);
    UA_NodeClass cl;
    ck_assert_uint_eq(UA_Server_readNodeClass(server, hooksSource, &cl),
                      UA_STATUSCODE_BADNODEIDUNKNOWN);

    /* The second page failed. Inspect the first page's reverse link and
     * the stored links directly since Browse hides missing targets. */
    ck_assert(UA_NodeId_isNull(&shadowRefs[1].source));
    UA_NodeId folder = UA_NS0ID(OBJECTTYPESFOLDER);
    const UA_Node *node = UA_NODESTORE_GET(server, &folder);
    ck_assert_ptr_ne(node, NULL);
    UA_ExpandedNodeId target = UA_EXPANDEDNODEID_NODEID(hooksSource);
    for(size_t i = 0; i < node->head.referencesSize; i++)
        ck_assert_ptr_eq(UA_NodeReferenceKind_findTarget(&node->head.references[i], &target), NULL);
    UA_NODESTORE_RELEASE(server, node);
} END_TEST

/* Resuming after an edit would invalidate this nodestore's position. */
static UA_StatusCode
resumeUntilEdit(UA_Nodestore *ns, const UA_NodeId *id, const UA_ReferenceTypeSet *types,
                UA_BrowseDirection direction, UA_Guid *token, size_t slots,
                UA_NodeReferenceKind *kind) {
    if(token->data1) {
        for(size_t i = 0; i < shadowSize; i++) {
            if(UA_NodeId_isNull(&shadowRefs[i].source)) {
                *token = UA_GUID_NULL;
                return UA_STATUSCODE_BADCONTINUATIONPOINTINVALID;
            }
        }
    }
    return shadowBrowse(ns, id, types, direction, token, 1, kind);
}

START_TEST(ShadowBrowse_DeleteInvalidatesContinuation) {
    setupShadowReferences();
    UA_Nodestore *ns = UA_Server_getConfig(server)->nodestore;
    ns->getAdditionalReferences = resumeUntilEdit;
    /* Each page holds just one link. Removal must consume the last page
     * before the first edit, including when removing inverse references. */
    ck_assert_uint_eq(UA_Server_deleteNode(server, hooksSource, true), UA_STATUSCODE_GOOD);
    size_t removed = 0;
    for(size_t i = 0; i < shadowSize; ++i) {
        if(UA_NodeId_isNull(&shadowRefs[i].source)) {
            ck_assert(UA_NodeId_equal(&shadowRefs[i].target.nodeId, &hooksSource));
            ++removed;
        }
    }
    ck_assert_uint_eq(removed, 2);
} END_TEST

START_TEST(ShadowBrowse_DeleteMethod) {
    setupReferenceHookNodes();
    shadowSize = 0;
    hooksRefType = UA_NS0ID(HASPROPERTY);
    UA_Nodestore *ns = UA_Server_getConfig(server)->nodestore;
    ns->editReference = shadowEdit;
    ns->getAdditionalReferences = shadowBrowse;
    UA_NodeId method, input;
    UA_Argument arg;
    UA_Argument_init(&arg);
    arg.dataType = UA_NS0ID(UINT32);
    arg.valueRank = UA_VALUERANK_SCALAR;
    ck_assert_uint_eq(UA_Server_addMethodNodeEx(server, UA_NODEID_NULL, hooksSource,
        UA_NS0ID(HASCOMPONENT), UA_QUALIFIEDNAME(1, "Method"), UA_MethodAttributes_default,
        NULL, 1, &arg, UA_NODEID_NULL, &input, 0, NULL, UA_NODEID_NULL, NULL, NULL, &method),
        UA_STATUSCODE_GOOD);
    UA_NodeClass nodeClass;
    ck_assert_uint_eq(UA_Server_readNodeClass(server, input, &nodeClass), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(UA_Server_deleteNode(server, method, true), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(UA_Server_readNodeClass(server, input, &nodeClass),
                      UA_STATUSCODE_BADNODEIDUNKNOWN);
} END_TEST

START_TEST(ShadowBrowse_DeleteSharedChild) {
    setupReferenceHookNodes();
    UA_NodeId child = addObjInstance(hooksSource, "Shared");
    shadowSize = 0;
    hooksRefType = UA_NS0ID(ORGANIZES);
    UA_Nodestore *ns = UA_Server_getConfig(server)->nodestore;
    ns->editReference = shadowEdit;
    ns->getAdditionalReferences = shadowBrowse;
    addShadowTestReference(hooksTarget, UA_EXPANDEDNODEID_NODEID(child));

    /* The other parent exists only via the additional-reference hook. */
    ck_assert_uint_eq(UA_Server_deleteNode(server, hooksSource, true), UA_STATUSCODE_GOOD);
    UA_NodeClass nodeClass;
    ck_assert_uint_eq(UA_Server_readNodeClass(server, child, &nodeClass), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(UA_Server_deleteNode(server, child, true), UA_STATUSCODE_GOOD);
    /* Check storage directly. Browse would hide a dangling target. */
    for(size_t i = 0; i < shadowSize; ++i)
        ck_assert(!UA_NodeId_equal(&shadowRefs[i].source, &hooksTarget));
} END_TEST

START_TEST(ShadowBrowse_LateMatch) {
    setupShadowReferences();
    /* The first chunk has only hash collisions. Exercise owned target
     * cleanup both on resume and after an early stop in the last chunk. */
    ShadowReference match = shadowRefs[0];
    shadowSize = 34;
    for(size_t i = 0; i < shadowSize; ++i) {
        shadowRefs[i] = match;
        shadowRefs[i].target = UA_EXPANDEDNODEID_STRING(1, "unresolved");
    }
    shadowRefs[32] = match;
    UA_NodeId id;
    lockServer(server);
    ck_assert_uint_eq(browseSingleTarget(server, hooksSource, hooksRefType,
        UA_QUALIFIEDNAME(0, "DataTypes"), &id), UA_STATUSCODE_GOOD);
    unlockServer(server);
    ck_assert(UA_NodeId_equal(&id, &match.target.nodeId));
    ck_assert_uint_eq(shadowBrowseCalls, 2);
    UA_NodeId_clear(&id);
} END_TEST

/* A failed lookup must block the edit and preserve the backend error. */
static UA_StatusCode
failSubtypeLookup(UA_Nodestore *ns, const UA_NodeId *id, const UA_ReferenceTypeSet *types,
                  UA_BrowseDirection direction, UA_Guid *token, size_t capacity,
                  UA_NodeReferenceKind *kind) {
    if(UA_NodeId_equal(id, &hooksSource) && direction != UA_BROWSEDIRECTION_INVERSE &&
       UA_ReferenceTypeSet_contains(types, UA_REFERENCETYPEINDEX_HASSUBTYPE))
        return UA_STATUSCODE_BADCOMMUNICATIONERROR;
    return UA_STATUSCODE_GOOD;
}

START_TEST(ReferenceHooks_PropagateLookupFailure) {
    UA_Nodestore *ns = UA_Server_getConfig(server)->nodestore;
    hooksSource = UA_NODEID_NUMERIC(1, 998421);
    UA_VariableAttributes attr = UA_VariableAttributes_default;
    attr.dataType = UA_NS0ID(UINT32);
    UA_UInt32 number = 42;
    UA_Variant_setScalar(&attr.value, &number, &UA_TYPES[UA_TYPES_UINT32]);
    ns->getAdditionalReferences = failSubtypeLookup;
    ck_assert_uint_eq(UA_Server_addVariableNode(server, hooksSource, UA_NS0ID(OBJECTSFOLDER),
        UA_NS0ID(ORGANIZES), UA_QUALIFIEDNAME(1, "Value"), UA_NS0ID(BASEDATAVARIABLETYPE),
        attr, NULL, NULL), UA_STATUSCODE_BADCOMMUNICATIONERROR);
    ns->getAdditionalReferences = NULL;

    UA_NodeClass nodeClass;
    ck_assert_uint_eq(UA_Server_readNodeClass(server, hooksSource, &nodeClass),
                      UA_STATUSCODE_BADNODEIDUNKNOWN);

    hooksSource = UA_NODEID_NUMERIC(1, 998422);
    UA_VariableTypeAttributes type = UA_VariableTypeAttributes_default;
    type.dataType = UA_NS0ID(UINT32);
    ck_assert_uint_eq(UA_Server_addVariableTypeNode(server, hooksSource,
        UA_NS0ID(BASEDATAVARIABLETYPE), UA_NS0ID(HASSUBTYPE), UA_QUALIFIEDNAME(1, "ValueType"),
        UA_NS0ID(BASEDATAVARIABLETYPE), type, NULL, NULL), UA_STATUSCODE_GOOD);
    ns->getAdditionalReferences = failSubtypeLookup;
    ck_assert_uint_eq(UA_Server_writeValueRank(server, hooksSource, UA_VALUERANK_SCALAR),
                      UA_STATUSCODE_BADCOMMUNICATIONERROR);
    ck_assert_uint_eq(UA_Server_deleteNode(server, hooksSource, true),
                      UA_STATUSCODE_BADCOMMUNICATIONERROR);
    ns->getAdditionalReferences = NULL;
    ck_assert_uint_eq(UA_Server_deleteNode(server, hooksSource, true), UA_STATUSCODE_GOOD);
} END_TEST

START_TEST(ShadowBrowse_StopOrPropagate) {
    setupShadowReferences();
    UA_Server_getConfig(server)->nodestore->getAdditionalReferences = failShadowResume;
    UA_NodeId id;
    lockServer(server);
    /* A stored match never calls the hook. A match in the first chunk does
     * not resume. Looking for the second must propagate the plugin error. */
    ck_assert_uint_eq(browseSingleTarget(server, hooksSource, hooksRefType,
        UA_QUALIFIEDNAME(0, "ObjectTypes"), &id), UA_STATUSCODE_GOOD);
    UA_NodeId_clear(&id);
    ck_assert_uint_eq(shadowBrowseCalls, 0);
    ck_assert_uint_eq(browseSingleTarget(server, hooksSource, hooksRefType,
        UA_QUALIFIEDNAME(0, "DataTypes"), &id), UA_STATUSCODE_GOOD);
    UA_NodeId_clear(&id);
    ck_assert_uint_eq(shadowBrowseCalls, 1);
    ck_assert_uint_eq(browseSingleTarget(server, hooksSource, hooksRefType,
        UA_QUALIFIEDNAME(0, "VariableTypes"), &id), UA_STATUSCODE_BADCONTINUATIONPOINTINVALID);
    unlockServer(server);
    UA_RelativePathElement step = {hooksRefType, false, false, UA_QUALIFIEDNAME(0, "DataTypes")};
    UA_BrowsePath path = {hooksSource, {1, &step}};
    UA_BrowsePathResult result = UA_Server_translateBrowsePathToNodeIds(server, &path);
    ck_assert_uint_eq(result.statusCode, UA_STATUSCODE_BADCONTINUATIONPOINTINVALID);
    ck_assert_uint_eq(result.targetsSize, 0);
    UA_BrowsePathResult_clear(&result);
} END_TEST

static UA_StatusCode
shadowMethod(UA_Server *s, const UA_NodeId *sessionId, void *sessionContext,
             const UA_NodeId *methodId, void *methodContext,
             const UA_NodeId *objectId, void *objectContext,
             size_t inputSize, const UA_Variant *input,
             size_t outputSize, UA_Variant *output) {
    *(size_t*)methodContext = inputSize;
    return UA_STATUSCODE_GOOD;
}

START_TEST(ShadowBrowse_Method) {
    setupReferenceHookNodes();
    shadowSize = 0;
    UA_Nodestore *ns = UA_Server_getConfig(server)->nodestore;
    ns->editReference = shadowEdit;
    ns->getAdditionalReferences = shadowBrowse;
    hooksRefType = UA_NS0ID(HASCOMPONENT);
    UA_MethodAttributes attr = UA_MethodAttributes_default;
    attr.executable = true;
    UA_CallMethodRequest req;
    UA_CallMethodRequest_init(&req);
    req.objectId = hooksSource;
    size_t received = SIZE_MAX;
    ck_assert_uint_eq(UA_Server_addNode_begin(server, UA_NODECLASS_METHOD,
        UA_NODEID_NULL, hooksSource, hooksRefType, UA_QUALIFIEDNAME(1, "Compute"),
        UA_NODEID_NULL, (const UA_NodeAttributes*)&attr, &UA_TYPES[UA_TYPES_METHODATTRIBUTES],
        &received, &req.methodId), UA_STATUSCODE_GOOD);
    UA_Argument arg;
    UA_Argument_init(&arg);
    arg.name = UA_STRING("value");
    arg.dataType = UA_NS0ID(UINT32);
    arg.valueRank = UA_VALUERANK_SCALAR;
#ifdef UA_GENERATED_NAMESPACE_ZERO_FULL
    hooksRefType = UA_NS0ID(HASOPTIONALINPUTARGUMENTDESCRIPTION);
    UA_VariableAttributes va = UA_VariableAttributes_default;
    va.dataType = arg.dataType;
    UA_UInt32 initial = 1;
    UA_Variant_setScalar(&va.value, &initial, &UA_TYPES[UA_TYPES_UINT32]);
    ck_assert_uint_eq(UA_Server_addVariableNode(server, UA_NODEID_NULL, req.methodId,
        hooksRefType, UA_QUALIFIEDNAME(1, "value"), UA_NS0ID(BASEDATAVARIABLETYPE),
        va, NULL, NULL), UA_STATUSCODE_GOOD);
#endif
    hooksRefType = UA_NS0ID(HASPROPERTY);
    /* Finish must discover the existing output via the hook while adding
     * the input from the definition. */
    UA_VariableAttributes output = UA_VariableAttributes_default;
    output.dataType = UA_NS0ID(ARGUMENT);
    output.valueRank = UA_VALUERANK_ONE_DIMENSION;
    UA_UInt32 dimension = 1;
    output.arrayDimensions = &dimension;
    output.arrayDimensionsSize = 1;
    UA_Variant_setArray(&output.value, &arg, 1, &UA_TYPES[UA_TYPES_ARGUMENT]);
    ck_assert_uint_eq(UA_Server_addVariableNode(server, UA_NODEID_NULL, req.methodId,
        hooksRefType, UA_QUALIFIEDNAME(0, "OutputArguments"), UA_NS0ID(PROPERTYTYPE),
        output, NULL, NULL), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(UA_Server_addMethodNode_finish(server, req.methodId, shadowMethod,
                                                     1, &arg, 0, NULL), UA_STATUSCODE_GOOD);
    UA_Variant value;
    UA_Variant_init(&value);
    ck_assert_uint_eq(UA_Server_readObjectProperty(server, req.methodId,
        UA_QUALIFIEDNAME(0, "InputArguments"), &value), UA_STATUSCODE_GOOD);
    ck_assert(UA_Variant_hasArrayType(&value, &UA_TYPES[UA_TYPES_ARGUMENT]));
    ck_assert_uint_eq(value.arrayLength, 1);
    UA_Variant_clear(&value);

    /* With the injected HasComponent hidden, the method is unrelated. */
    ns->getAdditionalReferences = NULL;
    UA_CallMethodResult result = UA_Server_call(server, &req);
    ck_assert_uint_eq(result.statusCode, UA_STATUSCODE_BADMETHODINVALID);
    UA_CallMethodResult_clear(&result);
    ns->getAdditionalReferences = shadowBrowse;
#ifdef UA_GENERATED_NAMESPACE_ZERO_FULL
    result = UA_Server_call(server, &req);
    ck_assert_uint_eq(result.statusCode, UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(received, 0);
    UA_CallMethodResult_clear(&result);
#endif
    UA_UInt32 input = 42;
    UA_Variant_setScalar(&value, &input, &UA_TYPES[UA_TYPES_UINT32]);
    req.inputArguments = &value;
    req.inputArgumentsSize = 1;
    result = UA_Server_call(server, &req);
    ck_assert_uint_eq(result.statusCode, UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(received, 1);
    ck_assert_uint_eq(result.outputArgumentsSize, 1);
    UA_CallMethodResult_clear(&result);
    UA_NodeId_clear(&req.methodId);
} END_TEST

START_TEST(ShadowBrowse_RemoteTarget) {
    setupShadowReferences();
    /* The backend knows the ExpandedNodeId of a remote node. */
    ShadowReference *ref = &shadowRefs[shadowSize++];
    *ref = shadowRefs[0];
    ref->target = UA_EXPANDEDNODEID_STRING(0, "remote");
    ref->target.serverIndex = 1;
    ref->nameHash = 0;

    UA_BrowseDescription bd = shadowQuery(hooksSource);
    bd.resultMask = UA_BROWSERESULTMASK_ALL;
    UA_BrowseResult page = UA_Server_browse(server, 0, &bd);
    ck_assert_uint_eq(page.statusCode, UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(page.referencesSize, 5);
    UA_ReferenceDescription *rd = &page.references[4];
    ck_assert(UA_ExpandedNodeId_equal(&rd->nodeId, &ref->target));
    ck_assert(UA_NodeId_equal(&rd->referenceTypeId, &hooksRefType));
    ck_assert(rd->isForward);
    ck_assert_uint_eq(rd->nodeClass, UA_NODECLASS_UNSPECIFIED);
    UA_BrowseResult_clear(&page);
} END_TEST

static const UA_Node *
checkClassFilterRead(UA_Nodestore *ns, UA_NodePointer target, UA_UInt32 attributes,
                     UA_ReferenceTypeSet references, UA_BrowseDirection direction) {
    ck_assert(attributes & UA_NODEATTRIBUTESMASK_NODECLASS);
    return originalGetNodeFromPtr(ns, target, attributes, references, direction);
}

START_TEST(ShadowBrowse_FilteredChunks) {
    setupShadowReferences();
    addShadowTestReference(hooksTarget, UA_NS0EXID(SERVER_SERVERSTATUS_CURRENTTIME));
    UA_BrowseDescription bd = shadowQuery(hooksTarget);
    bd.nodeClassMask = UA_NODECLASS_VARIABLE;
    bd.resultMask = 0;
    UA_Nodestore *ns = UA_Server_getConfig(server)->nodestore;
    originalGetNodeFromPtr = ns->getNodeFromPtr;
    ns->getNodeFromPtr = checkClassFilterRead;
    UA_BrowseResult page = UA_Server_browse(server, 1, &bd);
    ns->getNodeFromPtr = originalGetNodeFromPtr;
    /* Two single-target chunks are Objects. The third fills the same page. */
    ck_assert_uint_eq(page.referencesSize, 1);
    checkShadowTarget(&page, 0, UA_NS0ID_SERVER_SERVERSTATUS_CURRENTTIME);
    ck_assert_uint_eq(page.references[0].nodeClass, UA_NODECLASS_UNSPECIFIED);
    ck_assert_uint_eq(page.continuationPoint.length, 0);
    UA_BrowseResult_clear(&page);
} END_TEST

START_TEST(ShadowBrowse_MultipleKindsAcrossPages) {
    /* Organizes and HasTypeDefinition are outside the requested type set. */
    UA_NodeId source;
    ck_assert_uint_eq(UA_Server_addObjectNode(
        server, UA_NODEID_NULL, UA_NS0ID(OBJECTSFOLDER), UA_NS0ID(ORGANIZES),
        UA_QUALIFIEDNAME(1, "Source"), UA_NS0ID(BASEOBJECTTYPE),
        UA_ObjectAttributes_default, NULL, &source), UA_STATUSCODE_GOOD);
    shadowSize = 35;
    for(size_t i = 0; i < shadowSize; i++) {
        ShadowReference *r = &shadowRefs[i];
        r->source = source;
        r->target = UA_EXPANDEDNODEID_NUMERIC(1, (UA_UInt32)i + 1);
        r->target.serverIndex = 1;
        r->isForward = i < 33;
        r->referenceTypeIndex = r->isForward ? UA_REFERENCETYPEINDEX_HASCOMPONENT :
                                               UA_REFERENCETYPEINDEX_HASORDEREDCOMPONENT;
        r->nameHash = 0;
    }
    UA_Server_getConfig(server)->nodestore->getAdditionalReferences = shadowBrowse;
    UA_BrowseDescription bd;
    UA_BrowseDescription_init(&bd);
    bd.nodeId = source;
    bd.referenceTypeId = UA_NS0ID(HASCOMPONENT);
    bd.includeSubtypes = true;
    bd.browseDirection = UA_BROWSEDIRECTION_BOTH;
    bd.resultMask = UA_BROWSERESULTMASK_REFERENCETYPEID | UA_BROWSERESULTMASK_ISFORWARD;
    UA_BrowseResult page = UA_Server_browse(server, 34, &bd);
    ck_assert_uint_eq(page.statusCode, UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(page.referencesSize, 34);
    for(size_t i = 0; i < shadowSize; i++) {
        if(i == 34) {
            nextShadowPage(&page);
            ck_assert_uint_eq(page.referencesSize, 1);
            ck_assert_uint_eq(page.continuationPoint.length, 0);
        }
        const UA_ReferenceDescription *rd = &page.references[i == 34 ? 0 : i];
        UA_NodeId expectedType = (i < 33) ? UA_NS0ID(HASCOMPONENT) :
                                            UA_NS0ID(HASORDEREDCOMPONENT);
        ck_assert(UA_ExpandedNodeId_equal(&rd->nodeId, &shadowRefs[i].target));
        ck_assert(UA_NodeId_equal(&rd->referenceTypeId, &expectedType));
        ck_assert_uint_eq(rd->isForward, i < 33);
    }
    UA_BrowseResult_clear(&page);
    UA_NodeId_clear(&source);
} END_TEST

START_TEST(ShadowBrowse_BrowseAll) {
    setupShadowReferences();
    UA_BrowseDescription bd = shadowQuery(hooksSource);
    lockServer(server);
    UA_BrowseResult result = browseAll(server, &bd);
    unlockServer(server);
    ck_assert_uint_eq(result.statusCode, UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(result.referencesSize, 4);
    checkShadowTarget(&result, 2, UA_NS0ID_DATATYPESFOLDER);
    checkShadowTarget(&result, 3, UA_NS0ID_VARIABLETYPESFOLDER);
    ck_assert_uint_eq(result.continuationPoint.length, 0);
    UA_BrowseResult_clear(&result);
} END_TEST

START_TEST(ShadowBrowse_InterleavedContinuations) {
    setupShadowReferences();
    UA_BrowseDescription a = shadowQuery(hooksSource);
    UA_BrowseResult first = UA_Server_browse(server, 1, &a);
    ck_assert_uint_eq(first.referencesSize, 1);
    nextShadowPage(&first); /* Last native reference exactly fills the page */
    ck_assert_uint_eq(first.referencesSize, 1);
    ck_assert_uint_eq(shadowBrowseCalls, 0);
    UA_BrowseDescription b = shadowQuery(hooksTarget);
    UA_BrowseResult second = UA_Server_browse(server, 1, &b);
    ck_assert_uint_eq(second.referencesSize, 1);
    checkShadowTarget(&second, 0, UA_NS0ID_VIEWSFOLDER);

    nextShadowPage(&first); /* First call on A still has an empty backend token */
    ck_assert_uint_eq(first.referencesSize, 1);
    checkShadowTarget(&first, 0, UA_NS0ID_DATATYPESFOLDER);
    nextShadowPage(&second);
    ck_assert_uint_eq(second.referencesSize, 1);
    checkShadowTarget(&second, 0, UA_NS0ID_DATATYPESFOLDER);
    ck_assert_uint_eq(second.continuationPoint.length, 0);
    nextShadowPage(&first);
    ck_assert_uint_eq(first.referencesSize, 1);
    checkShadowTarget(&first, 0, UA_NS0ID_VARIABLETYPESFOLDER);
    ck_assert_uint_eq(first.continuationPoint.length, 0);
    UA_BrowseResult_clear(&first);
    UA_BrowseResult_clear(&second);
} END_TEST

START_TEST(ShadowBrowse_DeleteAndRelease) {
    setupShadowReferences();
    UA_BrowseDescription bd = shadowQuery(UA_NS0ID(DATATYPESFOLDER));
    bd.browseDirection = UA_BROWSEDIRECTION_INVERSE;
    UA_BrowseResult page = UA_Server_browse(server, 1, &bd);
    ck_assert_uint_eq(page.referencesSize, 1);
    ck_assert(UA_NodeId_equal(&page.references[0].nodeId.nodeId, &hooksSource));
    ck_assert(!page.references[0].isForward);
    ck_assert_uint_gt(page.continuationPoint.length, 0);
    UA_BrowseResult release = UA_Server_browseNext(server, true, &page.continuationPoint);
    ck_assert_uint_eq(release.statusCode, UA_STATUSCODE_GOOD);
    UA_BrowseResult_clear(&release);
    release = UA_Server_browseNext(server, false, &page.continuationPoint);
    ck_assert_uint_eq(release.statusCode, UA_STATUSCODE_BADCONTINUATIONPOINTINVALID);
    ck_assert_uint_eq(shadowBrowseCalls, 1);
    UA_BrowseResult_clear(&release);
    UA_BrowseResult_clear(&page);

    ck_assert_uint_eq(UA_Server_deleteReference(server, hooksSource, hooksRefType, true,
                                                UA_NS0EXID(DATATYPESFOLDER), true), UA_STATUSCODE_GOOD);
    page = UA_Server_browse(server, 0, &bd);
    ck_assert_uint_eq(page.referencesSize, 1);
    ck_assert(UA_NodeId_equal(&page.references[0].nodeId.nodeId, &hooksTarget));
    UA_BrowseResult_clear(&page);

    ck_assert_uint_eq(UA_Server_deleteReference(server, hooksSource, hooksRefType, true,
                                                UA_NS0EXID(VARIABLETYPESFOLDER), true), UA_STATUSCODE_GOOD);
    bd = shadowQuery(hooksSource);
    page = UA_Server_browse(server, 2, &bd);
    ck_assert_uint_eq(page.referencesSize, 2);
    nextShadowPage(&page); /* All additional references were deleted */
    ck_assert_uint_eq(page.referencesSize, 0);
    ck_assert_uint_eq(page.continuationPoint.length, 0);
    UA_BrowseResult_clear(&page);
} END_TEST

START_TEST(ShadowBrowse_InvalidateBackendToken) {
    setupShadowReferences();
    UA_BrowseDescription bd = shadowQuery(hooksTarget);
    UA_BrowseResult page = UA_Server_browse(server, 1, &bd);
    ck_assert_uint_eq(page.statusCode, UA_STATUSCODE_GOOD);
    ck_assert_uint_gt(page.continuationPoint.length, 0);

    /* Discard the shadow list while the server still holds a backend token. */
    shadowSize = 0;
    UA_BrowseResult next = UA_Server_browseNext(server, false, &page.continuationPoint);
    ck_assert_uint_eq(next.statusCode, UA_STATUSCODE_BADCONTINUATIONPOINTINVALID);
    ck_assert_uint_eq(next.referencesSize, 0);
    ck_assert_uint_eq(next.continuationPoint.length, 0);
    UA_BrowseResult_clear(&next);
    next = UA_Server_browseNext(server, false, &page.continuationPoint);
    ck_assert_uint_eq(next.statusCode, UA_STATUSCODE_BADCONTINUATIONPOINTINVALID);
    ck_assert_uint_eq(shadowBrowseCalls, 2); /* Second BrowseNext never reaches the hook */
    UA_BrowseResult_clear(&next);
    UA_BrowseResult_clear(&page);
} END_TEST

START_TEST(SetNodeTypeLifecycle) {
    /* Set a lifecycle callback on BaseObjectType */
    UA_NodeTypeLifecycle nlc;
    memset(&nlc, 0, sizeof(UA_NodeTypeLifecycle));
    nlc.constructor = NULL;
    nlc.destructor = NULL;
    UA_StatusCode retval =
        UA_Server_setNodeTypeLifecycle(server,
                                       UA_NODEID_NUMERIC(0, UA_NS0ID_BASEOBJECTTYPE),
                                       nlc);
    ck_assert_int_eq(retval, UA_STATUSCODE_GOOD);

    /* Setting lifecycle on a non-type node should fail */
    retval = UA_Server_setNodeTypeLifecycle(server,
                                            UA_NODEID_NUMERIC(0, UA_NS0ID_OBJECTSFOLDER),
                                            nlc);
    ck_assert_int_ne(retval, UA_STATUSCODE_GOOD);
} END_TEST

START_TEST(SetAdminSessionContext) {
    void *ctx = (void *)0x42;
    UA_Server_setAdminSessionContext(server, ctx);
    /* Verify by constructor being called on next node creation */
    UA_ObjectAttributes oAttr = UA_ObjectAttributes_default;
    oAttr.displayName = UA_LOCALIZEDTEXT("en-US", "CtxTestObj");
    UA_StatusCode retval =
        UA_Server_addObjectNode(server, UA_NODEID_NULL,
                                UA_NODEID_NUMERIC(0, UA_NS0ID_OBJECTSFOLDER),
                                UA_NODEID_NUMERIC(0, UA_NS0ID_ORGANIZES),
                                UA_QUALIFIEDNAME(1, "CtxTestObj"),
                                UA_NODEID_NUMERIC(0, UA_NS0ID_BASEOBJECTTYPE),
                                oAttr, NULL, NULL);
    ck_assert_int_eq(retval, UA_STATUSCODE_GOOD);
    /* The globalInstantiationMethod should have been called with session ctx */
    ck_assert_ptr_eq(sessionCalled, ctx);
} END_TEST

static size_t externalReads;
static size_t externalWrites;

static void
externalOnRead(UA_Server *s, const UA_NodeId *sessionId, void *sessionContext,
               const UA_NodeId *nodeId, void *nodeContext,
               const UA_NumericRange *range, const UA_DataValue *value) {
    externalReads++;
}

static void
externalOnWrite(UA_Server *s, const UA_NodeId *sessionId, void *sessionContext,
                const UA_NodeId *nodeId, void *nodeContext,
                const UA_NumericRange *range, const UA_DataValue *data) {
    externalWrites++;
}

START_TEST(SetVariableValueSource) {
    /* Add a variable node */
    UA_VariableAttributes attr = UA_VariableAttributes_default;
    UA_Int32 myInt = 42;
    UA_Variant_setScalar(&attr.value, &myInt, &UA_TYPES[UA_TYPES_INT32]);
    attr.accessLevel = UA_ACCESSLEVELMASK_READ | UA_ACCESSLEVELMASK_WRITE;
    UA_NodeId varId;
    UA_StatusCode retval =
        UA_Server_addVariableNode(server, UA_NODEID_NULL,
                                  UA_NODEID_NUMERIC(0, UA_NS0ID_OBJECTSFOLDER),
                                  UA_NODEID_NUMERIC(0, UA_NS0ID_ORGANIZES),
                                  UA_QUALIFIEDNAME(1, "ValueSourceVar"),
                                  UA_NODEID_NUMERIC(0, UA_NS0ID_BASEDATAVARIABLETYPE),
                                  attr, NULL, &varId);
    ck_assert_int_eq(retval, UA_STATUSCODE_GOOD);

    /* Set an external value source */
    UA_DataValue *externalValuePtr = UA_DataValue_new();
    UA_DataValue_init(externalValuePtr);
    UA_Variant_setScalarCopy(&externalValuePtr->value, &myInt,
                             &UA_TYPES[UA_TYPES_INT32]);
    externalValuePtr->hasValue = true;
    UA_ValueSourceNotifications notifications = {externalOnRead, externalOnWrite};
    retval = UA_Server_setVariableNode_externalValueSource(server, varId,
                                                           &externalValuePtr,
                                                           &notifications);
    ck_assert_int_eq(retval, UA_STATUSCODE_GOOD);

    /* Reading and writing use the notifications of the external source */
    externalReads = 0;
    externalWrites = 0;
    UA_Variant out;
    retval = UA_Server_readValue(server, varId, &out);
    ck_assert_int_eq(retval, UA_STATUSCODE_GOOD);
    UA_Variant_clear(&out);
    ck_assert_uint_eq(externalReads, 1);

    UA_Int32 newInt = 43;
    UA_Variant in;
    UA_Variant_setScalar(&in, &newInt, &UA_TYPES[UA_TYPES_INT32]);
    retval = UA_Server_writeValue(server, varId, in);
    ck_assert_int_eq(retval, UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(externalWrites, 1);
    ck_assert(UA_Variant_hasScalarType(&externalValuePtr->value,
                                       &UA_TYPES[UA_TYPES_INT32]));
    ck_assert_int_eq(*(UA_Int32*)externalValuePtr->value.data, 43);

    UA_DataValue_delete(externalValuePtr);
} END_TEST

/* === Context API tests === */

START_TEST(Context_GetSetNodeContext) {
    /* Add a variable node with context */
    UA_VariableAttributes attr = UA_VariableAttributes_default;
    UA_Int32 myInt = 42;
    UA_Variant_setScalar(&attr.value, &myInt, &UA_TYPES[UA_TYPES_INT32]);
    attr.displayName = UA_LOCALIZEDTEXT("en-US", "CtxTestVar");
    UA_NodeId varId = UA_NODEID_STRING(1, "ctx.testvar");
    int nodeCtx = 12345;
    UA_StatusCode retval =
        UA_Server_addVariableNode(server, varId,
                                  UA_NODEID_NUMERIC(0, UA_NS0ID_OBJECTSFOLDER),
                                  UA_NODEID_NUMERIC(0, UA_NS0ID_ORGANIZES),
                                  UA_QUALIFIEDNAME(1, "CtxTestVar"),
                                  UA_NODEID_NUMERIC(0, UA_NS0ID_BASEDATAVARIABLETYPE),
                                  attr, &nodeCtx, NULL);
    ck_assert_int_eq(retval, UA_STATUSCODE_GOOD);

    /* Get node context - should return what we set */
    void *ctx = NULL;
    retval = UA_Server_getNodeContext(server, varId, &ctx);
    ck_assert_int_eq(retval, UA_STATUSCODE_GOOD);
    ck_assert_ptr_eq(ctx, &nodeCtx);

    /* Set node context to a different value */
    int newCtx = 67890;
    retval = UA_Server_setNodeContext(server, varId, &newCtx);
    ck_assert_int_eq(retval, UA_STATUSCODE_GOOD);

    /* Verify the context was updated */
    ctx = NULL;
    retval = UA_Server_getNodeContext(server, varId, &ctx);
    ck_assert_int_eq(retval, UA_STATUSCODE_GOOD);
    ck_assert_ptr_eq(ctx, &newCtx);
} END_TEST

START_TEST(Context_SetNodeContext_InvalidNodeId) {
    /* Setting context on a non-existent node should fail */
    int ctx = 0;
    UA_StatusCode retval =
        UA_Server_setNodeContext(server, UA_NODEID_NUMERIC(1, 99999), &ctx);
    ck_assert_int_eq(retval, UA_STATUSCODE_BADNODEIDINVALID);
} END_TEST

START_TEST(Context_GetNodeContext_UnknownNodeId) {
    /* Getting context from a non-existent node should fail */
    void *ctx = NULL;
    UA_StatusCode retval =
        UA_Server_getNodeContext(server, UA_NODEID_NUMERIC(1, 99999), &ctx);
    ck_assert_int_eq(retval, UA_STATUSCODE_BADNODEIDUNKNOWN);
} END_TEST

START_TEST(FindChildByBrowsename_NotFound) {
    /* Look for a child that doesn't exist under the Objects folder */
    UA_NodeId outChildId;
    UA_QualifiedName nonExistentName = UA_QUALIFIEDNAME(0, "NonExistentChild_XYZ_123");
    UA_StatusCode retval =
        findChildByBrowsename(server,
                              UA_NODEID_NUMERIC(0, UA_NS0ID_OBJECTSFOLDER),
                              UA_NODECLASS_OBJECT,
                              UA_REFERENCETYPEINDEX_ORGANIZES,
                              &nonExistentName, &outChildId);
    ck_assert_int_eq(retval, UA_STATUSCODE_BADNOTFOUND);
} END_TEST

/* ==== Service_AddNodes / Service_DeleteNodes maxNodes guard ==== */

START_TEST(Service_AddNodes_maxNodesPerNodeManagement_exceeded) {
    /* src/server/ua_services_nodemanagement.c:1703-1706:
     *   if(maxNodesPerNodeManagement != 0 &&
     *      request->nodesToAddSize > maxNodesPerNodeManagement) {
     *     response->responseHeader.serviceResult = UA_STATUSCODE_BADTOOMANYOPERATIONS;
     *     return true;
     *   }
     * White-box: set maxNodesPerNodeManagement = 2 and call
     * Service_AddNodes directly with 3 items. The early-return
     * branch is never reached by any existing test (the default
     * maxNodesPerNodeManagement is 0 = unlimited). */
    UA_ServerConfig *cfg = UA_Server_getConfig(server);
    UA_UInt32 origLimit = cfg->maxNodesPerNodeManagement;
    cfg->maxNodesPerNodeManagement = 2;

    UA_AddNodesRequest request;
    UA_AddNodesRequest_init(&request);
    request.nodesToAddSize = 3; /* exceeds 2 */
    request.nodesToAdd = (UA_AddNodesItem*)
        UA_Array_new(3, &UA_TYPES[UA_TYPES_ADDNODESITEM]);

    UA_AddNodesResponse response;
    UA_AddNodesResponse_init(&response);

    lockServer(server);
    UA_Boolean ok = Service_AddNodes(server, &request, &response);
    unlockServer(server);

    ck_assert(ok);
    ck_assert_uint_eq(response.responseHeader.serviceResult,
                      UA_STATUSCODE_BADTOOMANYOPERATIONS);
    /* No items were processed */
    ck_assert_uint_eq(response.resultsSize, 0);

    /* Restore the limit and clean up */
    cfg->maxNodesPerNodeManagement = origLimit;
    UA_Array_delete(request.nodesToAdd, 3, &UA_TYPES[UA_TYPES_ADDNODESITEM]);
    UA_AddNodesResponse_clear(&response);
} END_TEST

START_TEST(Service_AddNodes_maxNodesPerNodeManagement_atLimit) {
    /* The boundary case: exactly maxNodesPerNodeManagement items is
     * NOT rejected; the check is strictly greater-than. */
    UA_ServerConfig *cfg = UA_Server_getConfig(server);
    UA_UInt32 origLimit = cfg->maxNodesPerNodeManagement;
    cfg->maxNodesPerNodeManagement = 2;

    UA_AddNodesRequest request;
    UA_AddNodesRequest_init(&request);
    request.nodesToAddSize = 2; /* exactly at limit */
    request.nodesToAdd = (UA_AddNodesItem*)
        UA_Array_new(2, &UA_TYPES[UA_TYPES_ADDNODESITEM]);
    for(size_t i = 0; i < 2; i++) {
        UA_AddNodesItem_init(&request.nodesToAdd[i]);
    }

    UA_AddNodesResponse response;
    UA_AddNodesResponse_init(&response);

    lockServer(server);
    UA_Boolean ok = Service_AddNodes(server, &request, &response);
    unlockServer(server);

    ck_assert(ok);
    /* The overall serviceResult is GOOD (no early return); the
     * per-item results carry the actual add errors. */
    ck_assert_uint_eq(response.responseHeader.serviceResult,
                      UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(response.resultsSize, 2);

    cfg->maxNodesPerNodeManagement = origLimit;
    UA_Array_delete(request.nodesToAdd, 2, &UA_TYPES[UA_TYPES_ADDNODESITEM]);
    UA_AddNodesResponse_clear(&response);
} END_TEST

START_TEST(Service_DeleteNodes_maxNodesPerNodeManagement_exceeded) {
    /* src/server/ua_services_nodemanagement.c:2211-2214: the same
     * guard for DeleteNodesRequest. */
    UA_ServerConfig *cfg = UA_Server_getConfig(server);
    UA_UInt32 origLimit = cfg->maxNodesPerNodeManagement;
    cfg->maxNodesPerNodeManagement = 2;

    UA_DeleteNodesRequest request;
    UA_DeleteNodesRequest_init(&request);
    request.nodesToDeleteSize = 3;
    request.nodesToDelete = (UA_DeleteNodesItem*)
        UA_Array_new(3, &UA_TYPES[UA_TYPES_DELETENODESITEM]);

    UA_DeleteNodesResponse response;
    UA_DeleteNodesResponse_init(&response);

    lockServer(server);
    UA_Boolean ok = Service_DeleteNodes(server, &request, &response);
    unlockServer(server);

    ck_assert(ok);
    ck_assert_uint_eq(response.responseHeader.serviceResult,
                      UA_STATUSCODE_BADTOOMANYOPERATIONS);
    ck_assert_uint_eq(response.resultsSize, 0);

    cfg->maxNodesPerNodeManagement = origLimit;
    UA_Array_delete(request.nodesToDelete, 3,
                    &UA_TYPES[UA_TYPES_DELETENODESITEM]);
    UA_DeleteNodesResponse_clear(&response);
} END_TEST

static struct {
    unsigned mode, generated;
    unsigned globalConstructed[2], typeConstructed[2];
    unsigned globalDestroyed[2], typeDestroyed[2];
} rollback;
static UA_GlobalNodeLifecycle rollbackLifecycle;

static int
rollbackNodeIndex(const UA_NodeId *nodeId) {
    UA_NodeId parent = UA_NODEID_NUMERIC(1, 50810);
    UA_NodeId child = UA_NODEID_STRING(1, "rollback-child");
    if(UA_NodeId_equal(nodeId, &parent))
        return 0;
    return UA_NodeId_equal(nodeId, &child) ? 1 : -1;
}

static UA_StatusCode
rollbackChildId(UA_Server *s, const UA_NodeId *sessionId, void *sessionContext,
                const UA_NodeId *source, const UA_NodeId *parent,
                const UA_NodeId *referenceType, UA_NodeId *target) {
    ck_assert_ptr_eq(s, server);
    UA_NodeId expectedSource = UA_NODEID_NUMERIC(1, 50802);
    UA_NodeId expectedReference = UA_NODEID_NUMERIC(0, UA_NS0ID_HASCOMPONENT);
    ck_assert(UA_NodeId_equal(source, &expectedSource));
    ck_assert(UA_NodeId_equal(referenceType, &expectedReference));
    ck_assert_int_eq(rollbackNodeIndex(parent), 0);
    rollback.generated++;
    *target = UA_NODEID_STRING_ALLOC(1, "rollback-child");
    ck_assert_ptr_nonnull(target->identifier.string.data);
    return rollback.mode == 0 ? UA_STATUSCODE_BADUSERACCESSDENIED : UA_STATUSCODE_GOOD;
}

static UA_StatusCode
rollbackGlobalConstructor(UA_Server *s, const UA_NodeId *sessionId, void *sessionContext,
                          const UA_NodeId *nodeId, void **context) {
    int index = rollbackNodeIndex(nodeId);
    if(index < 0)
        return UA_STATUSCODE_GOOD;
    rollback.globalConstructed[index]++;
    if(rollback.mode == 3 && index == 0)
        return UA_STATUSCODE_BADUSERACCESSDENIED;
    ck_assert_ptr_null(*context);
    unsigned *owned = (unsigned *)UA_malloc(sizeof(unsigned));
    ck_assert_ptr_nonnull(owned);
    *owned = (unsigned)index;
    *context = owned;
    return UA_STATUSCODE_GOOD;
}

static void
rollbackGlobalDestructor(UA_Server *s, const UA_NodeId *sessionId, void *sessionContext,
                         const UA_NodeId *nodeId, void *context) {
    int index = rollbackNodeIndex(nodeId);
    if(index < 0 || !context)
        return;
    ck_assert_uint_eq(*(unsigned *)context, (unsigned)index);
    rollback.globalDestroyed[index]++;
    UA_free(context);
}

static UA_StatusCode
rollbackTypeConstructor(UA_Server *s, const UA_NodeId *sessionId, void *sessionContext,
                        const UA_NodeId *typeId, void *typeContext,
                        const UA_NodeId *nodeId, void **context) {
    int index = rollbackNodeIndex(nodeId);
    if(index < 0)
        return UA_STATUSCODE_GOOD;
    ck_assert_ptr_nonnull(*context);
    ck_assert_uint_eq(*(unsigned *)*context, (unsigned)index);
    UA_NodeId expectedType = UA_NODEID_NUMERIC(1, index == 0 ? 50800 : 50801);
    ck_assert(UA_NodeId_equal(typeId, &expectedType));
    rollback.typeConstructed[index]++;
    if((rollback.mode == 1 && index == 0) || (rollback.mode == 4 && index == 1))
        return UA_STATUSCODE_BADUSERACCESSDENIED;
    if(rollback.mode == 2 && index == 0) {
        /* The node disappears during the application callback. Finalizing its
         * context must fail and unwind both completed constructors. */
        ck_assert_uint_eq(UA_Server_deleteNode(s, *nodeId, true), UA_STATUSCODE_GOOD);
    }
    return UA_STATUSCODE_GOOD;
}

static void
rollbackTypeDestructor(UA_Server *s, const UA_NodeId *sessionId, void *sessionContext,
                       const UA_NodeId *typeId, void *typeContext,
                       const UA_NodeId *nodeId, void **context) {
    int index = rollbackNodeIndex(nodeId);
    if(index < 0 || !*context)
        return;
    ck_assert_uint_eq(*(unsigned *)*context, (unsigned)index);
    rollback.typeDestroyed[index]++;
}

static void
setupConstructionRollback(void) {
    server = UA_Server_newForUnitTest();
    ck_assert_ptr_nonnull(server);
    memset(&rollback, 0, sizeof(rollback));
    UA_NodeId objectType = UA_NODEID_NUMERIC(1, 50800);
    UA_NodeId variableType = UA_NODEID_NUMERIC(1, 50801);
    UA_NodeId declaration = UA_NODEID_NUMERIC(1, 50802);
    ck_assert_uint_eq(UA_Server_addObjectTypeNode(server, objectType,
        UA_NODEID_NUMERIC(0, UA_NS0ID_BASEOBJECTTYPE),
        UA_NODEID_NUMERIC(0, UA_NS0ID_HASSUBTYPE), UA_QUALIFIEDNAME(1, "RollbackType"),
        UA_ObjectTypeAttributes_default, NULL, NULL), UA_STATUSCODE_GOOD);
    UA_VariableTypeAttributes typeAttr = UA_VariableTypeAttributes_default;
    typeAttr.dataType = UA_TYPES[UA_TYPES_INT32].typeId;
    typeAttr.valueRank = UA_VALUERANK_SCALAR;
    UA_Int32 number = 42;
    UA_Variant_setScalar(&typeAttr.value, &number, &UA_TYPES[UA_TYPES_INT32]);
    ck_assert_uint_eq(UA_Server_addVariableTypeNode(server, variableType,
        UA_NODEID_NUMERIC(0, UA_NS0ID_BASEDATAVARIABLETYPE),
        UA_NODEID_NUMERIC(0, UA_NS0ID_HASSUBTYPE), UA_QUALIFIEDNAME(1, "RollbackValueType"),
        UA_NODEID_NUMERIC(0, UA_NS0ID_BASEDATAVARIABLETYPE), typeAttr, NULL, NULL),
        UA_STATUSCODE_GOOD);
    UA_VariableAttributes attr = UA_VariableAttributes_default;
    attr.dataType = typeAttr.dataType;
    attr.valueRank = UA_VALUERANK_SCALAR;
    UA_Variant_setScalar(&attr.value, &number, &UA_TYPES[UA_TYPES_INT32]);
    ck_assert_uint_eq(UA_Server_addVariableNode(server, declaration, objectType,
        UA_NODEID_NUMERIC(0, UA_NS0ID_HASCOMPONENT), UA_QUALIFIEDNAME(1, "Value"),
        variableType, attr, NULL, NULL), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(UA_Server_addReference(server, declaration,
        UA_NODEID_NUMERIC(0, UA_NS0ID_HASMODELLINGRULE),
        UA_EXPANDEDNODEID_NUMERIC(0, UA_NS0ID_MODELLINGRULE_MANDATORY), true), UA_STATUSCODE_GOOD);
    UA_NodeTypeLifecycle typeLifecycle = {0};
    typeLifecycle.constructor = rollbackTypeConstructor;
    typeLifecycle.destructor = rollbackTypeDestructor;
    ck_assert_uint_eq(UA_Server_setNodeTypeLifecycle(server, objectType, typeLifecycle),
                      UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(UA_Server_setNodeTypeLifecycle(server, variableType, typeLifecycle),
                      UA_STATUSCODE_GOOD);
    memset(&rollbackLifecycle, 0, sizeof(rollbackLifecycle));
    rollbackLifecycle.generateChildNodeId = rollbackChildId;
    rollbackLifecycle.constructor = rollbackGlobalConstructor;
    rollbackLifecycle.destructor = rollbackGlobalDestructor;
    UA_Server_getConfig(server)->nodeLifecycle = &rollbackLifecycle;
}

static UA_StatusCode
addRollbackObject(void) {
    return UA_Server_addObjectNode(server, UA_NODEID_NUMERIC(1, 50810),
        UA_NODEID_NUMERIC(0, UA_NS0ID_OBJECTSFOLDER),
        UA_NODEID_NUMERIC(0, UA_NS0ID_ORGANIZES), UA_QUALIFIEDNAME(1, "Rollback instance"),
        UA_NODEID_NUMERIC(1, 50800), UA_ObjectAttributes_default, NULL, NULL);
}

START_TEST(NodeConstructionFailureCleansUpAndAllowsRetry) {
    rollback.mode = (unsigned)_i;
    UA_StatusCode expected = _i == 2 ? UA_STATUSCODE_BADNODEIDUNKNOWN :
        UA_STATUSCODE_BADUSERACCESSDENIED;
    ck_assert_uint_eq(addRollbackObject(), expected);
    ck_assert_uint_eq(rollback.generated, 1);
    static const unsigned globals[5][2] = {{0, 0}, {1, 1}, {1, 1}, {0, 1}, {0, 1}};
    static const unsigned locals[5][2] = {{0, 0}, {0, 1}, {1, 1}, {0, 1}, {0, 0}};
    for(size_t i = 0; i < 2; i++) {
        ck_assert_uint_eq(rollback.globalDestroyed[i], globals[_i][i]);
        ck_assert_uint_eq(rollback.typeDestroyed[i], locals[_i][i]);
    }
    UA_NodeClass nodeClass;
    ck_assert_uint_eq(UA_Server_readNodeClass(server, UA_NODEID_NUMERIC(1, 50810), &nodeClass),
                      UA_STATUSCODE_BADNODEIDUNKNOWN);
    ck_assert_uint_eq(UA_Server_readNodeClass(server, UA_NODEID_STRING(1, "rollback-child"), &nodeClass),
                      UA_STATUSCODE_BADNODEIDUNKNOWN);
    ck_assert_uint_eq(UA_Server_readNodeClass(server, UA_NODEID_NUMERIC(1, 50802), &nodeClass),
                      UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(nodeClass, UA_NODECLASS_VARIABLE);

    /* Retry the same identifiers after removing the failure. The declaration
     * and mandatory reference must still produce an intact child. */
    memset(&rollback, 0, sizeof(rollback));
    rollback.mode = 5;
    ck_assert_uint_eq(addRollbackObject(), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(rollback.generated, 1);
    UA_QualifiedName path = UA_QUALIFIEDNAME(1, "Value");
    UA_BrowsePathResult child = UA_Server_browseSimplifiedBrowsePath(
        server, UA_NODEID_NUMERIC(1, 50810), 1, &path);
    ck_assert_uint_eq(child.statusCode, UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(child.targetsSize, 1);
    UA_NodeId expectedChild = UA_NODEID_STRING(1, "rollback-child");
    ck_assert(UA_NodeId_equal(&child.targets[0].targetId.nodeId, &expectedChild));
    UA_BrowsePathResult_clear(&child);
    UA_Variant value;
    UA_Variant_init(&value);
    ck_assert_uint_eq(UA_Server_readValue(server, expectedChild, &value), UA_STATUSCODE_GOOD);
    ck_assert(UA_Variant_hasScalarType(&value, &UA_TYPES[UA_TYPES_INT32]));
    ck_assert_int_eq(*(UA_Int32 *)value.data, 42);
    UA_Variant_clear(&value);
    for(size_t i = 0; i < 2; i++) {
        ck_assert_uint_eq(rollback.globalConstructed[i], 1);
        ck_assert_uint_eq(rollback.typeConstructed[i], 1);
        ck_assert_uint_eq(rollback.globalDestroyed[i], 0);
        ck_assert_uint_eq(rollback.typeDestroyed[i], 0);
    }
    ck_assert_uint_eq(UA_Server_deleteNode(server, UA_NODEID_NUMERIC(1, 50810), true), UA_STATUSCODE_GOOD);
    for(size_t i = 0; i < 2; i++) {
        ck_assert_uint_eq(rollback.globalDestroyed[i], 1);
        ck_assert_uint_eq(rollback.typeDestroyed[i], 1);
    }
    ck_assert_uint_eq(UA_Server_readNodeClass(server, expectedChild, &nodeClass), UA_STATUSCODE_BADNODEIDUNKNOWN);
} END_TEST

int main(void) {
    Suite *s = suite_create("services_nodemanagement");

    TCase *tc_addnodes = tcase_create("addnodes");
    tcase_add_checked_fixture(tc_addnodes, setup, teardown);
    tcase_add_test(tc_addnodes, AddVariableNode);
    tcase_add_test(tc_addnodes, EarlyConstructorReplacesVariableWithObject);
    tcase_add_test(tc_addnodes, ValueRankConstraintAcceptsEquality);
    tcase_add_test(tc_addnodes, AddVariableNode_ValueRankZero);
    tcase_add_test(tc_addnodes, AddVariableNode_EmptyValueWithNonZeroValueRank);
    tcase_add_test(tc_addnodes, AddVariableNode_Matrix);
    tcase_add_test(tc_addnodes, AddVariableNode_ExtensionObject);
    tcase_add_test(tc_addnodes, InstantiateVariableTypeNode);
    tcase_add_test(tc_addnodes, InstantiateVariableTypeNodeWrongDims);
    tcase_add_test(tc_addnodes, InstantiateVariableTypeNodeLessDims);
    tcase_add_test(tc_addnodes, VariableTypeRestrictionGetsMatchingDefaultValue);
    tcase_add_test(tc_addnodes, AddVariableNodeAdjustsEnumWireType);
    tcase_add_test(tc_addnodes, AddVariableNodeInheritsEnumDataType);
    tcase_add_test(tc_addnodes, AddVariableNodeAdjustsEnumArrayWireType);
#ifdef UA_GENERATED_NAMESPACE_ZERO_FULL
    tcase_add_test(tc_addnodes, Ns0EnumValueHasEnumType);
#endif
    tcase_add_test(tc_addnodes, AbstractVariableTypeBelowHierarchicalParent);
    tcase_add_test(tc_addnodes, AddComplexTypeWithInheritance);
    tcase_add_test(tc_addnodes, AddNodeTwiceGivesError);
    tcase_add_test(tc_addnodes, AddMethodNode_ArgumentIdExists);
    tcase_add_test(tc_addnodes, UnattachedMethodRuleDefaultWarnsAndAccepts);
    tcase_add_test(tc_addnodes, UnattachedMethodRuleAbortRejects);
    tcase_add_test(tc_addnodes, UnattachedMethodRuleWarnsAndAccepts);
    tcase_add_test(tc_addnodes, UnattachedMethodRuleAcceptIsSilent);
    tcase_add_test(tc_addnodes, AddObjectWithConstructor);
    tcase_add_test(tc_addnodes, InstantiateObjectType);
#ifdef UA_GENERATED_NAMESPACE_ZERO
    tcase_add_test(tc_addnodes, InstantiateAllChildrenWithBrowseLimit);
#endif
    tcase_add_test(tc_addnodes, EarlyConstructorRunsDuringBegin);
    tcase_add_test(tc_addnodes, EarlyConstructorRunsForInstantiatedChildren);
    tcase_add_test(tc_addnodes, EarlyConstructorRunsForVariableType);
    tcase_add_test(tc_addnodes, EarlyConstructorCanPrecreateMandatoryChild);
    tcase_add_test(tc_addnodes, CopyMethodsOnInstancesIsConfigurable);
    tcase_add_test(tc_addnodes, RecursiveMandatoryChildDepthIsLimited);
    tcase_add_test(tc_addnodes, ObjectWithDynamicVariableChild);
    tcase_add_test(tc_addnodes, Service_AddNodes_maxNodesPerNodeManagement_exceeded);
    tcase_add_test(tc_addnodes, Service_AddNodes_maxNodesPerNodeManagement_atLimit);
    suite_add_tcase(s, tc_addnodes);

    TCase *tc_deletenodes = tcase_create("deletenodes");
    tcase_add_checked_fixture(tc_deletenodes, setup, teardown);
    tcase_add_loop_test(tc_deletenodes, DeleteObjectWithDestructor, 0, 2);
    tcase_add_test(tc_deletenodes, DeleteObjectAndReferences);
    tcase_add_test(tc_deletenodes, Service_DeleteNodes_maxNodesPerNodeManagement_exceeded);
    suite_add_tcase(s, tc_deletenodes);

    TCase *tc_addreferences = tcase_create("addreferences");
    tcase_add_checked_fixture(tc_addreferences, setup, teardown);
    tcase_add_test(tc_addreferences, AddDoubleReference);
    tcase_add_test(tc_addreferences, DeleteReference);
    tcase_add_test(tc_addreferences, AddReference_InvalidRefType);
    tcase_add_test(tc_addreferences, AddReference_AbstractRefType_rejected);
    tcase_add_test(tc_addreferences, AddReference_InvalidTargetNodeClass);
    tcase_add_test(tc_addreferences, AddReference_NonRefTypeAsRefType_rejected);
    tcase_add_test(tc_addreferences, AddReference_SourceNodeUnknown_rejected);
    tcase_add_test(tc_addreferences, AddReference_TargetNodeUnknown_rejected);
    tcase_add_loop_test(tc_addreferences, AddReference_SourceEqualsTarget_rejected, 0, 2);
    tcase_add_loop_test(tc_addreferences, AddReference_SourceEqualsTarget_unknownNode_rejected, 0, 2);
    tcase_add_loop_test(tc_addreferences, AddReferences_SelfReferences_batch, 0, 2);
    tcase_add_loop_test(tc_addreferences, Browse_StoredRemoteTargets_paged, 0, 2);
    tcase_add_test(tc_addreferences, RemoteReference_repeatedAddAndDelete);
    tcase_add_test(tc_addreferences, AddNode_RemoteParentKeepsVariableDynamic);
    tcase_add_test(tc_addreferences, DeleteReference_InvalidRefType_rejected);
    tcase_add_test(tc_addreferences, DeleteReference_SourceNodeUnknown_rejected);
    tcase_add_test(tc_addreferences, DeleteReference_BidirectionalSecondDirection);
    suite_add_tcase(s, tc_addreferences);

    TCase *tc_referencehooks = tcase_create("referencehooks");
    tcase_add_checked_fixture(tc_referencehooks, setup, teardown);
    tcase_add_test(tc_referencehooks, ReferenceHooks_AddDispatchesToEditReference);
    tcase_add_test(tc_referencehooks, ReferenceHooks_NotSupportedUsesEditableNode);
    tcase_add_test(tc_referencehooks, ReferenceHooks_RollbackDeletesFirstDirection);
    tcase_add_test(tc_referencehooks, ReferenceHooks_DeleteDispatchesToEditReference);
    tcase_add_test(tc_referencehooks, ReferenceHooks_DuplicateKeepsReference);
    tcase_add_test(tc_referencehooks, ReferenceHooks_FailedAddKeepsExistingReference);
    tcase_add_test(tc_referencehooks, ShadowBrowse_NativeThenShadow);
    tcase_add_test(tc_referencehooks, ShadowBrowse_FilteredChunks);
    tcase_add_test(tc_referencehooks, ShadowBrowse_MultipleKindsAcrossPages);
    tcase_add_test(tc_referencehooks, ShadowBrowse_BrowseAll);
    tcase_add_test(tc_referencehooks, ShadowBrowse_PathsAndRecursion);
    tcase_add_test(tc_referencehooks, ShadowBrowse_TypeDefinition);
    tcase_add_test(tc_referencehooks, ShadowBrowse_TypeLookupFailure);
    tcase_add_test(tc_referencehooks, ShadowBrowse_DeleteLateReference);
    tcase_add_test(tc_referencehooks, ShadowBrowse_DeleteParentLookupFailure);
    tcase_add_test(tc_referencehooks, ShadowBrowse_RollbackParentLookupFailure);
    tcase_add_test(tc_referencehooks, ShadowBrowse_RollbackTypeLookupFailure);
    tcase_add_test(tc_referencehooks, ShadowBrowse_RollbackTypeKeepsInstances);
    tcase_add_test(tc_referencehooks, ShadowBrowse_DeleteResumeFailure);
    tcase_add_test(tc_referencehooks, ShadowBrowse_DeleteInvalidatesContinuation);
    tcase_add_test(tc_referencehooks, ShadowBrowse_DeleteMethod);
    tcase_add_test(tc_referencehooks, ShadowBrowse_DeleteSharedChild);
    tcase_add_test(tc_referencehooks, ShadowBrowse_LateMatch);
    tcase_add_test(tc_referencehooks, ReferenceHooks_PropagateLookupFailure);
    tcase_add_test(tc_referencehooks, ShadowBrowse_StopOrPropagate);
    tcase_add_test(tc_referencehooks, ShadowBrowse_Method);
    tcase_add_test(tc_referencehooks, ShadowBrowse_RemoteTarget);
    tcase_add_test(tc_referencehooks, ShadowBrowse_InterleavedContinuations);
    tcase_add_test(tc_referencehooks, ShadowBrowse_DeleteAndRelease);
    tcase_add_test(tc_referencehooks, ShadowBrowse_InvalidateBackendToken);
    suite_add_tcase(s, tc_referencehooks);

    TCase *tc_ext = tcase_create("extendedCoverage");
    tcase_add_checked_fixture(tc_ext, setup, teardown);
    tcase_add_test(tc_ext, AddObjectNode_InvalidParent);
    tcase_add_test(tc_ext, AddVariableNode_WrongDataType);
    tcase_add_test(tc_ext, AddVariableTypeNode);
    tcase_add_test(tc_ext, AddDataTypeNode);
    tcase_add_test(tc_ext, AddReferenceTypeNode);
    tcase_add_test(tc_ext, AddViewNode);
    tcase_add_test(tc_ext, DeleteNode_InvalidId);
    tcase_add_test(tc_ext, DeleteNode_KeepReferences);
    tcase_add_test(tc_ext, SetNodeTypeLifecycle);
    tcase_add_test(tc_ext, SetAdminSessionContext);
    tcase_add_test(tc_ext, SetVariableValueSource);
    tcase_add_test(tc_ext, Context_GetSetNodeContext);
    tcase_add_test(tc_ext, Context_SetNodeContext_InvalidNodeId);
    tcase_add_test(tc_ext, Context_GetNodeContext_UnknownNodeId);
    tcase_add_test(tc_ext, FindChildByBrowsename_NotFound);
    suite_add_tcase(s, tc_ext);

    TCase *tc_rollback = tcase_create("Node construction rollback");
    tcase_add_checked_fixture(tc_rollback, setupConstructionRollback, teardown);
    tcase_add_loop_test(tc_rollback, NodeConstructionFailureCleansUpAndAllowsRetry, 0, 5);
    suite_add_tcase(s, tc_rollback);

    SRunner *sr = srunner_create(s);
    srunner_set_fork_status(sr, CK_NOFORK);
    srunner_run_all(sr, CK_NORMAL);
    int number_failed = srunner_ntests_failed(sr);
    srunner_free(sr);
    return (number_failed == 0) ? EXIT_SUCCESS : EXIT_FAILURE;
}
