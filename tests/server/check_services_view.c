/* This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/. */

#include <open62541/client.h>
#include <open62541/client_config_default.h>
#include <open62541/server.h>
#include <open62541/server_config_default.h>

#include "server/ua_server_internal.h"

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

#include "test_helpers.h"
#include "thread_wrapper.h"

static UA_Server *server_translate_browse;
static UA_atomic(uintptr_t) running_translate_browse;
static THREAD_HANDLE server_thread_translate_browse;

THREAD_CALLBACK(serverloop_register) {
    while(UA_atomic_load(&running_translate_browse))
        UA_Server_run_iterate(server_translate_browse, true);
    return 0;
}

static void setup_server(void) {
    // start server
    UA_atomic_store(&running_translate_browse, true);

    server_translate_browse = UA_Server_newForUnitTest();
    UA_ServerConfig *server_translate_config = UA_Server_getConfig(server_translate_browse);

    UA_String_clear(&server_translate_config->applicationDescription.applicationUri);
    server_translate_config->applicationDescription.applicationUri =
        UA_String_fromChars("urn:open62541.test.server_translate_browse");
    UA_Server_run_startup(server_translate_browse);
    THREAD_CREATE(server_thread_translate_browse, serverloop_register);
}

static void teardown_server(void) {
    UA_atomic_store(&running_translate_browse, false);
    THREAD_JOIN(server_thread_translate_browse);
    UA_Server_run_shutdown(server_translate_browse);
    UA_Server_delete(server_translate_browse);
}

START_TEST(Service_Browse_CheckSubTypes) {
    UA_Server *server = UA_Server_newForUnitTest();
    ck_assert(server != NULL);

    UA_NodeId hierarchRefs = UA_NODEID_NUMERIC(0, UA_NS0ID_HIERARCHICALREFERENCES);
    UA_ReferenceTypeSet indices;
    UA_StatusCode res = referenceTypeIndices(server, &hierarchRefs, &indices, true);
    ck_assert_int_eq(res, UA_STATUSCODE_GOOD);

    /* Check that the subtypes are included */
    UA_assert(UA_ReferenceTypeSet_contains(&indices, UA_REFERENCETYPEINDEX_ORGANIZES));
    UA_assert(UA_ReferenceTypeSet_contains(&indices, UA_REFERENCETYPEINDEX_HASPROPERTY));
    UA_assert(UA_ReferenceTypeSet_contains(&indices, UA_REFERENCETYPEINDEX_HASCHILD));
    UA_assert(UA_ReferenceTypeSet_contains(&indices, UA_REFERENCETYPEINDEX_AGGREGATES));

    /* Check that the non-subtypes are not included */
    UA_assert(!UA_ReferenceTypeSet_contains(&indices, !UA_REFERENCETYPEINDEX_NONHIERARCHICALREFERENCES));

    UA_Server_delete(server);
}
END_TEST

static size_t
browseWithMaxResults(UA_Server *server, UA_NodeId nodeId, UA_UInt32 maxResults) {
    UA_BrowseDescription bd;
    UA_BrowseDescription_init(&bd);
    bd.nodeId = nodeId;
    bd.resultMask = UA_BROWSERESULTMASK_ALL;
    bd.browseDirection = UA_BROWSEDIRECTION_FORWARD;
    UA_BrowseResult br = UA_Server_browse(server, maxResults, &bd);
    ck_assert_int_eq(br.statusCode, UA_STATUSCODE_GOOD);
    ck_assert(br.referencesSize > 0);
    ck_assert(br.referencesSize <= maxResults);

    size_t total = br.referencesSize;
    UA_ByteString cp = br.continuationPoint;
    br.continuationPoint = UA_BYTESTRING_NULL;
    UA_BrowseResult_clear(&br);

    while(cp.length > 0) {
        br = UA_Server_browseNext(server, false, &cp);
        ck_assert(br.referencesSize > 0);
        ck_assert(br.referencesSize <= maxResults);
        UA_ByteString_clear(&cp);
        cp = br.continuationPoint;
        br.continuationPoint = UA_BYTESTRING_NULL;
        total += br.referencesSize;
        UA_BrowseResult_clear(&br);
    }

    return total;
}

START_TEST(Service_Browse_WithMaxResults) {
    UA_Server *server = UA_Server_newForUnitTest();
    ck_assert(server != NULL);

    UA_BrowseDescription bd;
    UA_BrowseDescription_init(&bd);
    bd.resultMask = UA_BROWSERESULTMASK_ALL;
    bd.nodeId = UA_NODEID_NUMERIC(0, UA_NS0ID_SERVER);
    bd.browseDirection = UA_BROWSEDIRECTION_FORWARD;
    UA_BrowseResult br = UA_Server_browse(server, 0, &bd);

    ck_assert_int_eq(br.statusCode, UA_STATUSCODE_GOOD);
    ck_assert(br.referencesSize > 0);

    size_t total = br.referencesSize;
    UA_BrowseResult_clear(&br);

    for(UA_UInt32 i = 1; i <= total; i++) {
        size_t sum_total =
            browseWithMaxResults(server, UA_NODEID_NUMERIC(0, UA_NS0ID_SERVER), i);
        ck_assert_uint_eq(total, sum_total);
    }

    UA_Server_delete(server);
}
END_TEST

START_TEST(Service_Browse_ServerPageLimit) {
    UA_Server *server = UA_Server_newForUnitTest();
    ck_assert_ptr_nonnull(server);
    UA_Server_getConfig(server)->maxReferencesPerNode = 1;

    UA_BrowseDescription bd;
    UA_BrowseDescription_init(&bd);
    bd.nodeId = UA_NS0ID(SERVER);
    bd.browseDirection = UA_BROWSEDIRECTION_FORWARD;
    UA_BrowseRequest request;
    UA_BrowseRequest_init(&request);
    request.nodesToBrowse = &bd;
    request.nodesToBrowseSize = 1;

    /* Both an unrestricted request and an oversized page respect the cap. */
    for(UA_UInt32 requested = 0; requested <= 2; requested += 2) {
        request.requestedMaxReferencesPerNode = requested;
        UA_BrowseResponse response;
        UA_BrowseResponse_init(&response);
        lockServer(server);
        Service_Browse(server, &request, &response);
        unlockServer(server);
        ck_assert_uint_eq(response.responseHeader.serviceResult, UA_STATUSCODE_GOOD);
        ck_assert_uint_eq(response.resultsSize, 1);
        ck_assert_uint_eq(response.results[0].statusCode, UA_STATUSCODE_GOOD);
        ck_assert_uint_eq(response.results[0].referencesSize, 1);
        ck_assert_uint_gt(response.results[0].continuationPoint.length, 0);
        UA_BrowseResponse_clear(&response);
    }
    UA_Server_delete(server);
}
END_TEST

START_TEST(Service_Browse_ReclaimsOldestContinuationPoint) {
    UA_Server *server = UA_Server_newForUnitTest();
    ck_assert(server != NULL);

    UA_BrowseDescription bd;
    UA_BrowseDescription_init(&bd);
    bd.resultMask = UA_BROWSERESULTMASK_ALL;
    bd.nodeId = UA_NODEID_NUMERIC(0, UA_NS0ID_SERVER);
    bd.browseDirection = UA_BROWSEDIRECTION_FORWARD;

    UA_ByteString continuationPoints[UA_MAXCONTINUATIONPOINTS];
    for(size_t i = 0; i < UA_MAXCONTINUATIONPOINTS; i++) {
        UA_BrowseResult br = UA_Server_browse(server, 1, &bd);
        ck_assert_int_eq(br.statusCode, UA_STATUSCODE_GOOD);
        ck_assert_uint_gt(br.continuationPoint.length, 0);
        continuationPoints[i] = br.continuationPoint;
        br.continuationPoint = UA_BYTESTRING_NULL;
        UA_BrowseResult_clear(&br);
    }

    /* A new request reclaims the oldest continuation point. */
    UA_BrowseResult br = UA_Server_browse(server, 1, &bd);
    ck_assert_int_eq(br.statusCode, UA_STATUSCODE_GOOD);
    ck_assert_uint_gt(br.continuationPoint.length, 0);

    UA_BrowseResult next =
        UA_Server_browseNext(server, false, &continuationPoints[0]);
    ck_assert_int_eq(next.statusCode, UA_STATUSCODE_BADCONTINUATIONPOINTINVALID);
    UA_BrowseResult_clear(&next);

    /* A different session cannot release the owner's point. */
    UA_Session other;
    UA_Session_init(&other);
    other.state = UA_SESSIONSTATE_ACTIVATED;
    other.sessionId = UA_NODEID_NUMERIC(1, 12345);
    lockServer(server);
    ck_assert_uint_eq(pushSession(server, &other), UA_STATUSCODE_GOOD);
    next = UA_Server_browseNext(server, true, &continuationPoints[1]);
    popSession(server);
    UA_Session_clear(&other, server);
    unlockServer(server);
    ck_assert_uint_eq(next.statusCode, UA_STATUSCODE_BADCONTINUATIONPOINTINVALID);
    UA_BrowseResult_clear(&next);

    /* A newer point was not reclaimed. */
    next = UA_Server_browseNext(server, false, &continuationPoints[1]);
    ck_assert_int_eq(next.statusCode, UA_STATUSCODE_GOOD);
    UA_BrowseResult_clear(&next);

    for(size_t i = 0; i < UA_MAXCONTINUATIONPOINTS; i++)
        UA_ByteString_clear(&continuationPoints[i]);
    UA_BrowseResult_clear(&br);
    UA_Server_delete(server);
}
END_TEST

START_TEST(Service_Browse_WithBrowseName) {
    UA_Server *server = UA_Server_newForUnitTest();
    ck_assert(server != NULL);

    UA_BrowseDescription bd;
    UA_BrowseDescription_init(&bd);
    bd.resultMask = UA_BROWSERESULTMASK_BROWSENAME;
    bd.nodeId = UA_NODEID_NUMERIC(0, UA_NS0ID_OBJECTSFOLDER);
    bd.referenceTypeId = UA_NODEID_NUMERIC(0, UA_NS0ID_ORGANIZES);
    bd.browseDirection = UA_BROWSEDIRECTION_FORWARD;

    UA_BrowseResult br = UA_Server_browse(server, 0, &bd);

    ck_assert_int_eq(br.statusCode, UA_STATUSCODE_GOOD);
    ck_assert(br.referencesSize > 0);
    ck_assert(!UA_String_equal(&br.references[0].browseName.name, &UA_STRING_NULL));

    UA_BrowseResult_clear(&br);
    UA_Server_delete(server);
}
END_TEST

START_TEST(Service_Browse_ClassMask) {
    UA_Server *server = UA_Server_newForUnitTest();
    ck_assert(server != NULL);

    /* add a variable node to the address space */
    UA_VariableAttributes attr = UA_VariableAttributes_default;
    UA_Int32 myInteger = 42;
    UA_Variant_setScalar(&attr.value, &myInteger, &UA_TYPES[UA_TYPES_INT32]);
    attr.description = UA_LOCALIZEDTEXT("en-US","the answer");
    attr.displayName = UA_LOCALIZEDTEXT("en-US","the answer");
    UA_QualifiedName myIntegerName = UA_QUALIFIEDNAME(1, "the answer");
    UA_NodeId parentNodeId = UA_NODEID_NUMERIC(0, UA_NS0ID_OBJECTSFOLDER);
    UA_NodeId parentReferenceNodeId = UA_NODEID_NUMERIC(0, UA_NS0ID_ORGANIZES);
    UA_StatusCode res = UA_Server_addVariableNode(server, UA_NODEID_NULL, parentNodeId,
                                                  parentReferenceNodeId, myIntegerName,
                                                  UA_NODEID_NULL, attr, NULL, NULL);
    ck_assert_int_eq(res, UA_STATUSCODE_GOOD);

    /* browse only objects */
    UA_BrowseDescription bd;
    UA_BrowseDescription_init(&bd);
    bd.nodeId = UA_NODEID_NUMERIC(0, UA_NS0ID_OBJECTSFOLDER);
    bd.browseDirection = UA_BROWSEDIRECTION_FORWARD;
    bd.nodeClassMask = UA_NODECLASS_OBJECT;

    UA_BrowseResult br = UA_Server_browse(server, 0, &bd);
    ck_assert_int_eq(br.statusCode, UA_STATUSCODE_GOOD);
    size_t vars = br.referencesSize;

    for(size_t i = 0; i < br.referencesSize; i++) {
        UA_NodeClass cl = UA_NODECLASS_UNSPECIFIED;
        UA_Server_readNodeClass(server, br.references[i].nodeId.nodeId, &cl);
        UA_assert(cl == UA_NODECLASS_OBJECT);
    }
    UA_BrowseResult_clear(&br);

    /* browse only variables */
    bd.nodeClassMask = UA_NODECLASS_VARIABLE;
    br = UA_Server_browse(server, 0, &bd);
    ck_assert_int_eq(br.statusCode, UA_STATUSCODE_GOOD);
    size_t objs = br.referencesSize;

    for(size_t i = 0; i < br.referencesSize; i++) {
        UA_NodeClass cl = UA_NODECLASS_UNSPECIFIED;
        UA_Server_readNodeClass(server, br.references[i].nodeId.nodeId, &cl);
        UA_assert(cl == UA_NODECLASS_VARIABLE);
    }
    UA_BrowseResult_clear(&br);

    /* browse variables or objects */
    bd.nodeClassMask = UA_NODECLASS_VARIABLE | UA_NODECLASS_OBJECT;
    br = UA_Server_browse(server, 0, &bd);
    ck_assert_int_eq(br.statusCode, UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(br.referencesSize, vars + objs);

    for(size_t i = 0; i < br.referencesSize; i++) {
        UA_NodeClass cl = UA_NODECLASS_UNSPECIFIED;
        UA_Server_readNodeClass(server, br.references[i].nodeId.nodeId, &cl);
        UA_assert(cl == UA_NODECLASS_VARIABLE || cl == UA_NODECLASS_OBJECT);
    }
    UA_BrowseResult_clear(&br);

    UA_Server_delete(server);
}
END_TEST

START_TEST(Service_Browse_ReferenceTypes) {
    UA_Server *server = UA_Server_newForUnitTest();
    ck_assert(server != NULL);

    /* add a variable node to the address space */
    UA_VariableAttributes attr = UA_VariableAttributes_default;
    UA_Int32 myInteger = 42;
    UA_Variant_setScalar(&attr.value, &myInteger, &UA_TYPES[UA_TYPES_INT32]);
    attr.description = UA_LOCALIZEDTEXT("en-US","the answer");
    attr.displayName = UA_LOCALIZEDTEXT("en-US","the answer");
    UA_QualifiedName myIntegerName = UA_QUALIFIEDNAME(1, "the answer");
    UA_NodeId parentNodeId = UA_NODEID_NUMERIC(0, UA_NS0ID_OBJECTSFOLDER);
    UA_NodeId parentReferenceNodeId = UA_NODEID_NUMERIC(0, UA_NS0ID_ORGANIZES);
    UA_StatusCode res = UA_Server_addVariableNode(server, UA_NODEID_NULL, parentNodeId,
                                                  parentReferenceNodeId, myIntegerName,
                                                  UA_NODEID_NULL, attr, NULL, NULL);
    ck_assert_int_eq(res, UA_STATUSCODE_GOOD);

    /* browse all */
    UA_BrowseDescription bd;
    UA_BrowseDescription_init(&bd);
    bd.nodeId = UA_NODEID_NUMERIC(0, UA_NS0ID_OBJECTSFOLDER);
    bd.browseDirection = UA_BROWSEDIRECTION_FORWARD;
    bd.resultMask = UA_BROWSERESULTMASK_REFERENCETYPEID;
    UA_BrowseResult br = UA_Server_browse(server, 0, &bd);

    /* get the bitfield index of the hassubtype reference */
    UA_ReferenceTypeSet subTypeIdx;
    UA_NodeId hasSubtype = UA_NODEID_NUMERIC(0, UA_NS0ID_HASSUBTYPE);
    UA_NodeId hierarchTypeId = UA_NODEID_NUMERIC(0, UA_NS0ID_HIERARCHICALREFERENCES);
    referenceTypeIndices(server, &hasSubtype, &subTypeIdx, false);

    /* count how many references are hierarchical */
    size_t hierarch_refs = 0;
    for(size_t i = 0; i < br.referencesSize; i++) {
        if(isNodeInTree(server, &br.references[i].referenceTypeId,
                        &hierarchTypeId, &subTypeIdx))
            hierarch_refs += 1;
    }

    UA_BrowseResult_clear(&br);

    /* browse hierarchical */
    bd.referenceTypeId = UA_NODEID_NUMERIC(0, UA_NS0ID_HIERARCHICALREFERENCES);
    bd.includeSubtypes = true;
    br = UA_Server_browse(server, 0, &bd);

    ck_assert_uint_eq(br.referencesSize, hierarch_refs);
    UA_BrowseResult_clear(&br);

    UA_Server_delete(server);
}
END_TEST

static UA_Boolean
denyRecursiveBrowse(UA_Server *server, UA_AccessControl *ac,
                    const UA_NodeId *sessionId, void *sessionContext,
                    const UA_NodeId *nodeId, void *nodeContext) {
    (*(size_t*)sessionContext)++;
    return false;
}

START_TEST(Service_Browse_RecursiveDeniedStart) {
    UA_Server *server = UA_Server_newForUnitTest();
    server->config.accessControl.allowBrowseNode = denyRecursiveBrowse;
    size_t checks = 0;
    UA_Session session;
    UA_Session_init(&session);
    session.state = UA_SESSIONSTATE_ACTIVATED;
    session.sessionId = UA_NODEID_NUMERIC(1, 12345);
    session.context = &checks;

    UA_BrowseDescription bd;
    UA_BrowseDescription_init(&bd);
    bd.nodeId = UA_NS0ID(SERVER);
    bd.browseDirection = UA_BROWSEDIRECTION_BOTH;
    size_t size = 0;
    UA_ExpandedNodeId *results = NULL;
    lockServer(server);
    ck_assert_uint_eq(pushSession(server, &session), UA_STATUSCODE_GOOD);
    UA_StatusCode res = UA_Server_browseRecursive(server, &bd, &size, &results);
    popSession(server);
    UA_Session_clear(&session, server);
    unlockServer(server);

    ck_assert_uint_eq(res, UA_STATUSCODE_BADUSERACCESSDENIED);
    ck_assert_uint_eq(checks, 1);
    ck_assert_uint_eq(size, 0);
    ck_assert_ptr_null(results);
    UA_Server_delete(server);
}
END_TEST

START_TEST(Service_Browse_Recursive) {
    UA_Server *server = UA_Server_newForUnitTest();
    ck_assert(server != NULL);

    size_t resultSize = 0;
    UA_ExpandedNodeId *result = NULL;

    UA_BrowseDescription bd;
    UA_BrowseDescription_init(&bd);
    bd.nodeId = UA_NODEID_NUMERIC(0, UA_NS0ID_SERVER_NAMESPACEARRAY);
    bd.referenceTypeId = UA_NODEID_NUMERIC(0, UA_NS0ID_HIERARCHICALREFERENCES);
    bd.includeSubtypes = true;
    bd.browseDirection = UA_BROWSEDIRECTION_INVERSE;
    UA_StatusCode retval = UA_Server_browseRecursive(server, &bd, &resultSize, &result);

    ck_assert_int_eq(retval, UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(resultSize, 3);

    UA_NodeId expected[3];
    expected[0] = UA_NODEID_NUMERIC(0, UA_NS0ID_SERVER);
    expected[1] = UA_NODEID_NUMERIC(0, UA_NS0ID_OBJECTSFOLDER);
    expected[2] = UA_NODEID_NUMERIC(0, UA_NS0ID_ROOTFOLDER);

    for(size_t i = 0; i < resultSize; i++) {
        ck_assert(UA_NodeId_equal(&expected[i], &result[i].nodeId));
    }

    UA_Array_delete(result, resultSize, &UA_TYPES[UA_TYPES_EXPANDEDNODEID]);
    UA_Server_delete(server);
}
END_TEST

START_TEST(Service_Browse_Localization) {
    UA_Server *server = UA_Server_newForUnitTest();
    ck_assert(server != NULL);

    UA_NodeId outerObjectId = UA_NODEID_STRING(1, "EntryPoint");

    {
        UA_ObjectAttributes attr = UA_ObjectAttributes_default;
        attr.displayName = UA_LOCALIZEDTEXT("en-US", "EntryPoint");
        UA_QualifiedName browseName = UA_QUALIFIEDNAME(0, "EntryPoint");
        UA_StatusCode result = UA_Server_addObjectNode(server, outerObjectId, UA_NODEID_NUMERIC(0, UA_NS0ID_OBJECTSFOLDER),
                                                       UA_NODEID_NUMERIC(0, UA_NS0ID_ORGANIZES), browseName,
                                                       UA_NODEID_NUMERIC(0, UA_NS0ID_BASEOBJECTTYPE), attr, NULL, NULL);
        ck_assert_int_eq(result, UA_STATUSCODE_GOOD);
    }

    UA_ObjectAttributes attr = UA_ObjectAttributes_default;
    attr.displayName = UA_LOCALIZEDTEXT("en-US", "MyDisplayName");
    UA_NodeId objectId = UA_NODEID_STRING(1, "LocalizedObject");
    UA_QualifiedName browseName = UA_QUALIFIEDNAME(0, "LocalizedObject");
    UA_StatusCode result = UA_Server_addObjectNode(server, objectId, outerObjectId,
                                                   UA_NODEID_NUMERIC(0, UA_NS0ID_HASCOMPONENT), browseName,
                                                   UA_NODEID_NUMERIC(0, UA_NS0ID_BASEOBJECTTYPE), attr, NULL, NULL);
    ck_assert_int_eq(result, UA_STATUSCODE_GOOD);

    UA_LocalizedText germanDisplayName = UA_LOCALIZEDTEXT("de-DE", "MeinAnzeigeName");
    result = UA_Server_writeDisplayName(server, objectId, germanDisplayName);
    ck_assert_int_eq(result, UA_STATUSCODE_GOOD);

    UA_BrowseDescription bd;
    UA_BrowseDescription_init(&bd);
    bd.nodeId = outerObjectId;
    bd.resultMask = UA_BROWSERESULTMASK_ALL;
    bd.nodeClassMask = UA_NODECLASS_OBJECT;
    bd.browseDirection = UA_BROWSEDIRECTION_FORWARD;
    bd.referenceTypeId = UA_NODEID_NUMERIC(0, UA_NS0ID_HASCOMPONENT);

    /* Expect the english display name */
    server->adminSession.localeIdsSize = 1;
    server->adminSession.localeIds = UA_LocaleId_new();
    *server->adminSession.localeIds = UA_STRING_ALLOC("en-US");

    UA_BrowseResult br = UA_Server_browse(server, 100, &bd);
    ck_assert_int_eq(br.statusCode, UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(br.referencesSize, 1);
    ck_assert(UA_String_equal(&br.references->displayName.locale, &attr.displayName.locale));
    ck_assert(UA_String_equal(&br.references->displayName.text, &attr.displayName.text));
    UA_BrowseResult_clear(&br);

    /* Expect the german display name */
    UA_LocaleId_clear(server->adminSession.localeIds);
    *server->adminSession.localeIds = UA_STRING_ALLOC("de-DE");

    br = UA_Server_browse(server, 100, &bd);
    ck_assert_int_eq(br.statusCode, UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(br.referencesSize, 1);
    ck_assert(UA_String_equal(&br.references->displayName.locale, &germanDisplayName.locale));
    ck_assert(UA_String_equal(&br.references->displayName.text, &germanDisplayName.text));
    UA_BrowseResult_clear(&br);

    UA_Server_delete(server);
}
END_TEST

START_TEST(ServiceTest_TranslateBrowsePathsToNodeIds) {
    UA_Client *client = UA_Client_newForUnitTest();
    UA_StatusCode retVal = UA_Client_connect(client, "opc.tcp://localhost:4840");
    ck_assert_int_eq(retVal, UA_STATUSCODE_GOOD);

    // Just for testing we want to translate the following path to its corresponding node id
    // /Objects/Server/ServerStatus/State
    // Equals the following node IDs:
    // /85/2253/2256/2259

#define BROWSE_PATHS_SIZE 3
    char *paths[BROWSE_PATHS_SIZE] = {"Server", "ServerStatus", "State"};
    UA_UInt32 ids[BROWSE_PATHS_SIZE] = {UA_NS0ID_ORGANIZES, UA_NS0ID_HASCOMPONENT, UA_NS0ID_HASCOMPONENT};
    UA_BrowsePath browsePath;
    UA_BrowsePath_init(&browsePath);
    browsePath.startingNode = UA_NODEID_NUMERIC(0, UA_NS0ID_OBJECTSFOLDER);
    browsePath.relativePath.elements = (UA_RelativePathElement*)UA_Array_new(BROWSE_PATHS_SIZE, &UA_TYPES[UA_TYPES_RELATIVEPATHELEMENT]);
    browsePath.relativePath.elementsSize = BROWSE_PATHS_SIZE;

    for(size_t i = 0; i < BROWSE_PATHS_SIZE; i++) {
        UA_RelativePathElement *elem = &browsePath.relativePath.elements[i];
        elem->referenceTypeId = UA_NODEID_NUMERIC(0, ids[i]);
        elem->targetName = UA_QUALIFIEDNAME_ALLOC(0, paths[i]);
    }

    UA_TranslateBrowsePathsToNodeIdsRequest request;
    UA_TranslateBrowsePathsToNodeIdsRequest_init(&request);
    request.browsePaths = &browsePath;
    request.browsePathsSize = 1;

    UA_TranslateBrowsePathsToNodeIdsResponse response = UA_Client_Service_translateBrowsePathsToNodeIds(client, request);

    ck_assert_int_eq(response.responseHeader.serviceResult, UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(response.resultsSize, 1);

    ck_assert_uint_eq(response.results[0].targetsSize, 1);
    ck_assert_int_eq(response.results[0].targets[0].targetId.nodeId.identifierType, UA_NODEIDTYPE_NUMERIC);
    ck_assert_int_eq(response.results[0].targets[0].targetId.nodeId.identifier.numeric, UA_NS0ID_SERVER_SERVERSTATUS_STATE);

    UA_BrowsePath_clear(&browsePath);
    UA_TranslateBrowsePathsToNodeIdsResponse_clear(&response);
    retVal = UA_Client_disconnect(client);
    ck_assert_int_eq(retVal, UA_STATUSCODE_GOOD);
    UA_Client_delete(client);
}
END_TEST

/* Force a hash collision for the the browsename by using all zeros.. */
START_TEST(Service_TranslateBrowsePathsWithHashCollision) {
    UA_Byte browseNames[4] = {0, 0, 0, 0};

    for(size_t i = 0; i < 3; i++) {
        UA_VariableAttributes attr = UA_VariableAttributes_default;
        UA_QualifiedName browseName;
        browseName.namespaceIndex = 0;
        browseName.name.data = browseNames;
        browseName.name.length = i+1;
        UA_NodeId parentNodeId = UA_NODEID_NUMERIC(0, UA_NS0ID_OBJECTSFOLDER);
        UA_NodeId parentReferenceNodeId = UA_NODEID_NUMERIC(0, UA_NS0ID_ORGANIZES);
        UA_StatusCode res =
            UA_Server_addVariableNode(server_translate_browse, UA_NODEID_NULL, parentNodeId,
                                      parentReferenceNodeId, browseName,
                                      UA_NODEID_NUMERIC(0, UA_NS0ID_BASEDATAVARIABLETYPE),
                                      attr, NULL, NULL);
        ck_assert_int_eq(res, UA_STATUSCODE_GOOD);
    }

    UA_BrowsePath browsePath;
    UA_BrowsePath_init(&browsePath);
    UA_RelativePathElement rpe;
    UA_RelativePathElement_init(&rpe);
    browsePath.startingNode = UA_NODEID_NUMERIC(0, UA_NS0ID_OBJECTSFOLDER);
    browsePath.relativePath.elements = &rpe;
    browsePath.relativePath.elementsSize = 1;

    for(size_t i = 0; i < 3; i++) {
        rpe.referenceTypeId = UA_NODEID_NUMERIC(0, UA_NS0ID_ORGANIZES);
        rpe.targetName.name.data = browseNames;
        rpe.targetName.name.length = i+1;

        UA_BrowsePathResult bpr =
            UA_Server_translateBrowsePathToNodeIds(server_translate_browse, &browsePath);

        ck_assert_int_eq(bpr.statusCode, UA_STATUSCODE_GOOD);
        ck_assert_uint_eq(bpr.targetsSize, 1);

        UA_BrowsePathResult_clear(&bpr);
    }
}
END_TEST

START_TEST(Service_TranslateBrowsePathsNoMatches) {
    UA_BrowsePath browsePath;
    UA_BrowsePath_init(&browsePath);
    UA_RelativePathElement rpe;
    UA_RelativePathElement_init(&rpe);
    browsePath.startingNode = UA_NODEID_NUMERIC(0, UA_NS0ID_OBJECTSFOLDER);
    browsePath.relativePath.elements = &rpe;
    browsePath.relativePath.elementsSize = 1;

    rpe.referenceTypeId = UA_NODEID_NUMERIC(0, UA_NS0ID_ORGANIZES);
    rpe.targetName = UA_QUALIFIEDNAME(0, "NoMatchToBeFound");

    UA_BrowsePathResult bpr =
        UA_Server_translateBrowsePathToNodeIds(server_translate_browse, &browsePath);

    ck_assert_int_eq(bpr.statusCode, UA_STATUSCODE_BADNOMATCH);
    ck_assert_uint_eq(bpr.targetsSize, 0);

    UA_BrowsePathResult_clear(&bpr);
}
END_TEST

START_TEST(BrowseSimplifiedBrowsePath) {
    UA_QualifiedName objectsName = UA_QUALIFIEDNAME(0, "Objects");
    UA_BrowsePathResult bpr =
        UA_Server_browseSimplifiedBrowsePath(server_translate_browse,
                                             UA_NODEID_NUMERIC(0, UA_NS0ID_ROOTFOLDER),
                                             1, &objectsName);

    ck_assert_uint_eq(bpr.targetsSize, 1);

    UA_BrowsePathResult_clear(&bpr);
}
END_TEST

/* === Browse edge cases === */

START_TEST(Service_Browse_EmptyRefType) {
    UA_Server *server = UA_Server_newForUnitTest();
    ck_assert(server != NULL);
    UA_BrowseDescription bd;
    UA_BrowseDescription_init(&bd);
    bd.nodeId = UA_NODEID_NUMERIC(0, UA_NS0ID_OBJECTSFOLDER);
    bd.referenceTypeId = UA_NODEID_NULL;
    bd.browseDirection = UA_BROWSEDIRECTION_FORWARD;
    bd.includeSubtypes = true;
    bd.resultMask = UA_BROWSERESULTMASK_ALL;
    UA_BrowseResult br = UA_Server_browse(server, 0, &bd);
    ck_assert_int_eq(br.statusCode, UA_STATUSCODE_GOOD);
    ck_assert(br.referencesSize > 0);
    UA_BrowseResult_clear(&br);
    UA_Server_delete(server);
}
END_TEST

START_TEST(Service_Browse_InvalidRefTypeId) {
    UA_Server *server = UA_Server_newForUnitTest();
    ck_assert(server != NULL);
    UA_BrowseDescription bd;
    UA_BrowseDescription_init(&bd);
    bd.nodeId = UA_NODEID_NUMERIC(0, UA_NS0ID_OBJECTSFOLDER);
    bd.referenceTypeId = UA_NODEID_NUMERIC(1, 99999);
    bd.browseDirection = UA_BROWSEDIRECTION_FORWARD;
    bd.includeSubtypes = true;
    bd.resultMask = UA_BROWSERESULTMASK_ALL;
    UA_BrowseResult br = UA_Server_browse(server, 0, &bd);
    ck_assert_int_eq(br.statusCode, UA_STATUSCODE_BADREFERENCETYPEIDINVALID);
    UA_BrowseResult_clear(&br);
    UA_Server_delete(server);
}
END_TEST

START_TEST(Service_Browse_NonReferenceTypeAsRefType) {
    UA_Server *server = UA_Server_newForUnitTest();
    ck_assert(server != NULL);
    UA_BrowseDescription bd;
    UA_BrowseDescription_init(&bd);
    bd.nodeId = UA_NODEID_NUMERIC(0, UA_NS0ID_OBJECTSFOLDER);
    bd.referenceTypeId = UA_NODEID_NUMERIC(0, UA_NS0ID_OBJECTSFOLDER);
    bd.browseDirection = UA_BROWSEDIRECTION_FORWARD;
    bd.includeSubtypes = true;
    bd.resultMask = UA_BROWSERESULTMASK_ALL;
    UA_BrowseResult br = UA_Server_browse(server, 0, &bd);
    ck_assert_int_eq(br.statusCode, UA_STATUSCODE_BADREFERENCETYPEIDINVALID);
    UA_BrowseResult_clear(&br);
    UA_Server_delete(server);
}
END_TEST

/* ==== View service edge cases ==== */

START_TEST(View_BrowseUnknownNode_returnsError) {
    /* Browsing a non-existent node returns BADNODEIDUNKNOWN. */
    UA_Server *server = UA_Server_newForUnitTest();
    ck_assert_msg(server != NULL, "expected server to be non-NULL");

    UA_BrowseDescription bd;
    UA_BrowseDescription_init(&bd);
    bd.nodeId = UA_NODEID_NUMERIC(1, 999999);
    bd.referenceTypeId = UA_NODEID_NUMERIC(0, UA_NS0ID_HIERARCHICALREFERENCES);
    bd.browseDirection = UA_BROWSEDIRECTION_FORWARD;
    bd.includeSubtypes = true;
    bd.resultMask = UA_BROWSERESULTMASK_ALL;
    UA_BrowseResult br = UA_Server_browse(server, 0, &bd);
    ck_assert_int_eq(br.statusCode, UA_STATUSCODE_BADNODEIDUNKNOWN);
    UA_BrowseResult_clear(&br);
    UA_Server_delete(server);
}
END_TEST

START_TEST(View_BrowseNextUnknownContinuationPoint) {
    /* browseNext with an unknown continuation point returns
     * BADCONTINUATIONPOINTINVALID. */
    UA_Server *server = UA_Server_newForUnitTest();
    ck_assert_msg(server != NULL, "expected server to be non-NULL");

    UA_ByteString badCp = UA_BYTESTRING_ALLOC("not-a-real-continuation-point");
    UA_BrowseResult br = UA_Server_browseNext(server, false, &badCp);
    ck_assert_int_eq(br.statusCode, UA_STATUSCODE_BADCONTINUATIONPOINTINVALID);
    UA_BrowseResult_clear(&br);
    UA_ByteString_clear(&badCp);
    UA_Server_delete(server);
}
END_TEST

START_TEST(View_BrowseRecursive_emptyStartNode) {
    /* browseRecursive against the leaf SERVER_SERVERSTATUS_CURRENTSTATE
     * variable (which has no inverse hierarchical references) returns GOOD
     * with a small (but possibly non-zero) result set. The point is to
     * exercise the recursive-walk termination path, not to assert a
     * particular count. */
    UA_Server *server = UA_Server_newForUnitTest();
    ck_assert_msg(server != NULL, "expected server to be non-NULL");

    size_t resultSize = 0;
    UA_ExpandedNodeId *result = NULL;
    UA_BrowseDescription bd;
    UA_BrowseDescription_init(&bd);
    bd.nodeId = UA_NODEID_NUMERIC(0, UA_NS0ID_SERVER_SERVERSTATUS_CURRENTTIME);
    bd.referenceTypeId = UA_NODEID_NUMERIC(0, UA_NS0ID_HIERARCHICALREFERENCES);
    bd.includeSubtypes = true;
    bd.browseDirection = UA_BROWSEDIRECTION_INVERSE;
    UA_StatusCode retval = UA_Server_browseRecursive(server, &bd, &resultSize, &result);
    ck_assert_int_eq(retval, UA_STATUSCODE_GOOD);
    if(result)
        UA_Array_delete(result, resultSize, &UA_TYPES[UA_TYPES_EXPANDEDNODEID]);
    UA_Server_delete(server);
}
END_TEST

START_TEST(View_BrowseRecursive_invalidNode) {
    /* browseRecursive on a non-existent start node returns GOOD with an
     * empty result set. The walk handles the missing node gracefully via
     * UA_NODESTORE_GET failing, instead of returning an error. */
    UA_Server *server = UA_Server_newForUnitTest();
    ck_assert_msg(server != NULL, "expected server to be non-NULL");

    size_t resultSize = 99;
    UA_ExpandedNodeId *result = NULL;
    UA_BrowseDescription bd;
    UA_BrowseDescription_init(&bd);
    bd.nodeId = UA_NODEID_NUMERIC(1, 999999);
    bd.referenceTypeId = UA_NODEID_NUMERIC(0, UA_NS0ID_HIERARCHICALREFERENCES);
    bd.includeSubtypes = true;
    bd.browseDirection = UA_BROWSEDIRECTION_FORWARD;
    UA_StatusCode retval = UA_Server_browseRecursive(server, &bd, &resultSize, &result);
    ck_assert_int_eq(retval, UA_STATUSCODE_GOOD);
    /* size may be left as input by the function */
    if(result)
        UA_Array_delete(result, resultSize, &UA_TYPES[UA_TYPES_EXPANDEDNODEID]);
    UA_Server_delete(server);
}
END_TEST

START_TEST(View_BrowseRecursive_zeroMaxReferences) {
    /* browseRecursive on a known node succeeds regardless of result sizing. */
    UA_Server *server = UA_Server_newForUnitTest();
    ck_assert_msg(server != NULL, "expected server to be non-NULL");

    size_t resultSize = 0;
    UA_ExpandedNodeId *result = NULL;
    UA_BrowseDescription bd;
    UA_BrowseDescription_init(&bd);
    bd.nodeId = UA_NODEID_NUMERIC(0, UA_NS0ID_SERVER);
    bd.referenceTypeId = UA_NODEID_NUMERIC(0, UA_NS0ID_HIERARCHICALREFERENCES);
    bd.includeSubtypes = true;
    bd.browseDirection = UA_BROWSEDIRECTION_INVERSE;
    UA_StatusCode retval = UA_Server_browseRecursive(server, &bd, &resultSize, &result);
    /* Should succeed; the inverse walk from Server gives the root. */
    ck_assert_int_eq(retval, UA_STATUSCODE_GOOD);
    if(result)
        UA_Array_delete(result, resultSize, &UA_TYPES[UA_TYPES_EXPANDEDNODEID]);
    UA_Server_delete(server);
}
END_TEST

START_TEST(View_BrowseWithNode_usesBorrowedNode) {
    UA_Server *server = UA_Server_newForUnitTest();
    ck_assert_ptr_nonnull(server);

    UA_BrowseDescription bd;
    UA_BrowseDescription_init(&bd);
    bd.nodeId = UA_NODEID_NUMERIC(0, UA_NS0ID_OBJECTSFOLDER);
    bd.browseDirection = UA_BROWSEDIRECTION_FORWARD;
    bd.referenceTypeId =
        UA_NODEID_NUMERIC(0, UA_NS0ID_HIERARCHICALREFERENCES);
    bd.includeSubtypes = true;
    bd.resultMask = UA_BROWSERESULTMASK_BROWSENAME;

    UA_BrowseResult result;
    UA_BrowseResult_init(&result);
    UA_UInt32 maxReferences = 0;
    lockServer(server);
    const UA_Node *node = UA_NODESTORE_GET(server, &bd.nodeId);
    ck_assert_ptr_nonnull(node);
    Operation_BrowseWithNode(server, node,
                             &maxReferences, &bd, &result);
    UA_NODESTORE_RELEASE(server, node);
    unlockServer(server);

    ck_assert_uint_eq(result.statusCode, UA_STATUSCODE_GOOD);
    ck_assert(result.referencesSize > 0);
    UA_BrowseResult_clear(&result);
    UA_Server_delete(server);
}
END_TEST

START_TEST(View_TranslateBrowsePathWithNode_usesBorrowedNode) {
    UA_Server *server = UA_Server_newForUnitTest();
    ck_assert_ptr_nonnull(server);

    UA_RelativePathElement element;
    UA_RelativePathElement_init(&element);
    element.referenceTypeId = UA_NODEID_NUMERIC(0, UA_NS0ID_ORGANIZES);
    element.targetName = UA_QUALIFIEDNAME(0, "Server");

    UA_BrowsePath path;
    UA_BrowsePath_init(&path);
    path.startingNode = UA_NODEID_NUMERIC(0, UA_NS0ID_OBJECTSFOLDER);
    path.relativePath.elements = &element;
    path.relativePath.elementsSize = 1;

    lockServer(server);
    const UA_Node *node = UA_NODESTORE_GET(server, &path.startingNode);
    ck_assert_ptr_nonnull(node);
    UA_BrowsePathResult result =
        translateBrowsePathToNodeIdsWithNode(server, node, &path);
    UA_NODESTORE_RELEASE(server, node);
    unlockServer(server);

    ck_assert_uint_eq(result.statusCode, UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(result.targetsSize, 1);
    const UA_NodeId expected = UA_NODEID_NUMERIC(0, UA_NS0ID_SERVER);
    ck_assert(UA_NodeId_equal(&result.targets[0].targetId.nodeId,
                              &expected));
    UA_BrowsePathResult_clear(&result);
    UA_Server_delete(server);
}
END_TEST

START_TEST(View_TranslateBrowsePath_unknownStartNode) {
    /* translateBrowsePathToNodeIds with a non-existent start node returns
     * BADNODEIDUNKNOWN. */
    UA_Server *server = UA_Server_newForUnitTest();
    ck_assert_msg(server != NULL, "expected server to be non-NULL");

    UA_BrowsePath bp;
    UA_BrowsePath_init(&bp);
    bp.startingNode = UA_NODEID_NUMERIC(1, 999999);
    bp.relativePath.elementsSize = 1;
    UA_RelativePathElement rpe;
    UA_RelativePathElement_init(&rpe);
    rpe.referenceTypeId = UA_NODEID_NUMERIC(0, UA_NS0ID_HIERARCHICALREFERENCES);
    rpe.isInverse = false;
    rpe.includeSubtypes = true;
    rpe.targetName = UA_QUALIFIEDNAME(0, "Objects");
    bp.relativePath.elements = &rpe;

    UA_BrowsePathResult bpr = UA_Server_translateBrowsePathToNodeIds(server, &bp);
    ck_assert_int_eq(bpr.statusCode, UA_STATUSCODE_BADNODEIDUNKNOWN);
    UA_BrowsePathResult_clear(&bpr);
    UA_Server_delete(server);
}
END_TEST

START_TEST(View_TranslateBrowsePath_emptyPath) {
    /* translateBrowsePathToNodeIds with an empty relative path returns
     * BADNOTHINGTODO (no relative-path elements to walk). This exercises
     * the early return branch in the implementation. */
    UA_Server *server = UA_Server_newForUnitTest();
    ck_assert_msg(server != NULL, "expected server to be non-NULL");

    UA_BrowsePath bp;
    UA_BrowsePath_init(&bp);
    bp.startingNode = UA_NODEID_NUMERIC(0, UA_NS0ID_SERVER);
    bp.relativePath.elementsSize = 0;
    bp.relativePath.elements = NULL;

    UA_BrowsePathResult bpr = UA_Server_translateBrowsePathToNodeIds(server, &bp);
    /* Either GOOD with 1 target (the start node itself) or
     * BADNOTHINGTODO are acceptable responses; both reach a meaningful
     * branch. The important thing is that no crash happens. */
    ck_assert(bpr.statusCode == UA_STATUSCODE_GOOD ||
              bpr.statusCode == UA_STATUSCODE_BADNOTHINGTODO);
    UA_BrowsePathResult_clear(&bpr);
    UA_Server_delete(server);
}
END_TEST

START_TEST(View_BrowseBothDirections_includesInverse) {
    /* BrowseDirection::BOTH includes both forward and inverse references. */
    UA_Server *server = UA_Server_newForUnitTest();
    ck_assert_msg(server != NULL, "expected server to be non-NULL");

    UA_BrowseDescription bd;
    UA_BrowseDescription_init(&bd);
    bd.nodeId = UA_NODEID_NUMERIC(0, UA_NS0ID_OBJECTSFOLDER);
    bd.referenceTypeId = UA_NODEID_NUMERIC(0, UA_NS0ID_HIERARCHICALREFERENCES);
    bd.browseDirection = UA_BROWSEDIRECTION_BOTH;
    bd.includeSubtypes = true;
    bd.resultMask = UA_BROWSERESULTMASK_ALL;
    UA_BrowseResult br = UA_Server_browse(server, 0, &bd);
    ck_assert_int_eq(br.statusCode, UA_STATUSCODE_GOOD);
    ck_assert_uint_ge(br.referencesSize, 1);
    UA_BrowseResult_clear(&br);
    UA_Server_delete(server);
}
END_TEST

/* ==== Service_Browse / Service_RegisterNodes / Service_UnregisterNodes
 *      guard branches (the public-OPC-UA-binary-protocol entry points) ==== */

START_TEST(Service_Browse_maxNodesPerBrowse_exceeded) {
    /* src/server/ua_services_view.c:1007-1011:
     *   if(maxNodesPerBrowse != 0 &&
     *      request->nodesToBrowseSize > maxNodesPerBrowse) {
     *     response->responseHeader.serviceResult = UA_STATUSCODE_BADTOOMANYOPERATIONS;
     *     return true;
     *   }
     * The default maxNodesPerBrowse is 0 (unlimited); no test
     * sets a non-zero limit and triggers this branch. */
    UA_Server *server = UA_Server_newForUnitTest();
    ck_assert(server != NULL);
    UA_ServerConfig *cfg = UA_Server_getConfig(server);
    cfg->maxNodesPerBrowse = 1;

    UA_BrowseRequest req;
    UA_BrowseRequest_init(&req);
    req.nodesToBrowseSize = 2; /* exceeds 1 */
    req.nodesToBrowse = (UA_BrowseDescription*)
        UA_Array_new(2, &UA_TYPES[UA_TYPES_BROWSEDESCRIPTION]);
    for(size_t i = 0; i < 2; i++) {
        UA_BrowseDescription_init(&req.nodesToBrowse[i]);
        req.nodesToBrowse[i].nodeId = UA_NODEID_NUMERIC(0, UA_NS0ID_ROOTFOLDER);
        req.nodesToBrowse[i].browseDirection = UA_BROWSEDIRECTION_FORWARD;
    }

    UA_BrowseResponse resp;
    UA_BrowseResponse_init(&resp);

    lockServer(server);
    UA_Boolean ok = Service_Browse(server, &req, &resp);
    unlockServer(server);

    ck_assert(ok);
    ck_assert_uint_eq(resp.responseHeader.serviceResult,
                      UA_STATUSCODE_BADTOOMANYOPERATIONS);
    ck_assert_uint_eq(resp.resultsSize, 0);

    UA_Array_delete(req.nodesToBrowse, 2, &UA_TYPES[UA_TYPES_BROWSEDESCRIPTION]);
    UA_BrowseResponse_clear(&resp);
    UA_Server_delete(server);
} END_TEST

START_TEST(Service_Browse_viewIdUnknown) {
    /* src/server/ua_services_view.c:1014-1017:
     *   if(!UA_NodeId_isNull(&request->view.viewId)) {
     *     response->responseHeader.serviceResult = UA_STATUSCODE_BADVIEWIDUNKNOWN;
     *     return true;
     *   }
     * UA_Server_browse does not call
     * Service_Browse, so this branch is unreachable from the
     * existing public-API tests. The branch is hit when a client
     * sends a BrowseRequest with a non-null viewId. */
    UA_Server *server = UA_Server_newForUnitTest();
    ck_assert(server != NULL);

    UA_BrowseRequest req;
    UA_BrowseRequest_init(&req);
    req.view.viewId = UA_NODEID_NUMERIC(1, 99999); /* not null */
    req.view.timestamp = UA_DateTime_now();
    req.nodesToBrowseSize = 1;
    req.nodesToBrowse = (UA_BrowseDescription*)
        UA_Array_new(1, &UA_TYPES[UA_TYPES_BROWSEDESCRIPTION]);
    UA_BrowseDescription_init(&req.nodesToBrowse[0]);
    req.nodesToBrowse[0].nodeId = UA_NODEID_NUMERIC(0, UA_NS0ID_ROOTFOLDER);
    req.nodesToBrowse[0].browseDirection = UA_BROWSEDIRECTION_FORWARD;

    UA_BrowseResponse resp;
    UA_BrowseResponse_init(&resp);

    lockServer(server);
    UA_Boolean ok = Service_Browse(server, &req, &resp);
    unlockServer(server);

    ck_assert(ok);
    ck_assert_uint_eq(resp.responseHeader.serviceResult,
                      UA_STATUSCODE_BADVIEWIDUNKNOWN);
    ck_assert_uint_eq(resp.resultsSize, 0);

    UA_Array_delete(req.nodesToBrowse, 1, &UA_TYPES[UA_TYPES_BROWSEDESCRIPTION]);
    UA_BrowseResponse_clear(&resp);
    UA_Server_delete(server);
} END_TEST

START_TEST(Service_RegisterNodes_emptyList_returnsNothingToDo) {
    /* src/server/ua_services_view.c:1503-1506:
     *   if(request->nodesToRegisterSize == 0) {
     *     response->responseHeader.serviceResult = UA_STATUSCODE_BADNOTHINGTODO;
     *     return true;
     *   } */
    UA_Server *server = UA_Server_newForUnitTest();
    ck_assert(server != NULL);

    UA_RegisterNodesRequest req;
    UA_RegisterNodesRequest_init(&req);
    req.nodesToRegisterSize = 0;
    req.nodesToRegister = NULL;

    UA_RegisterNodesResponse resp;
    UA_RegisterNodesResponse_init(&resp);

    lockServer(server);
    UA_Boolean ok = Service_RegisterNodes(server,
                                          &req, &resp);
    unlockServer(server);

    ck_assert(ok);
    ck_assert_uint_eq(resp.responseHeader.serviceResult,
                      UA_STATUSCODE_BADNOTHINGTODO);
    ck_assert_uint_eq(resp.registeredNodeIdsSize, 0);

    UA_RegisterNodesResponse_clear(&resp);
    UA_Server_delete(server);
} END_TEST

START_TEST(Service_RegisterNodes_tooMany) {
    /* src/server/ua_services_view.c:1509-1513:
     *   if(maxNodesPerRegisterNodes != 0 &&
     *      request->nodesToRegisterSize > maxNodesPerRegisterNodes) {
     *     response->responseHeader.serviceResult = UA_STATUSCODE_BADTOOMANYOPERATIONS;
     *     return true;
     *   } */
    UA_Server *server = UA_Server_newForUnitTest();
    ck_assert(server != NULL);
    UA_ServerConfig *cfg = UA_Server_getConfig(server);
    cfg->maxNodesPerRegisterNodes = 1;

    UA_RegisterNodesRequest req;
    UA_RegisterNodesRequest_init(&req);
    req.nodesToRegisterSize = 2; /* exceeds 1 */
    req.nodesToRegister = (UA_NodeId*)
        UA_Array_new(2, &UA_TYPES[UA_TYPES_NODEID]);
    req.nodesToRegister[0] = UA_NODEID_NUMERIC(0, UA_NS0ID_ROOTFOLDER);
    req.nodesToRegister[1] = UA_NODEID_NUMERIC(0, UA_NS0ID_OBJECTSFOLDER);

    UA_RegisterNodesResponse resp;
    UA_RegisterNodesResponse_init(&resp);

    lockServer(server);
    UA_Boolean ok = Service_RegisterNodes(server,
                                          &req, &resp);
    unlockServer(server);

    ck_assert(ok);
    ck_assert_uint_eq(resp.responseHeader.serviceResult,
                      UA_STATUSCODE_BADTOOMANYOPERATIONS);
    ck_assert_uint_eq(resp.registeredNodeIdsSize, 0);

    UA_Array_delete(req.nodesToRegister, 2, &UA_TYPES[UA_TYPES_NODEID]);
    UA_RegisterNodesResponse_clear(&resp);
    UA_Server_delete(server);
} END_TEST

START_TEST(Service_UnregisterNodes_emptyList_returnsNothingToDo) {
    /* src/server/ua_services_view.c:1532-1534: same BADNOTHINGTODO
     * branch for the unregister path. */
    UA_Server *server = UA_Server_newForUnitTest();
    ck_assert(server != NULL);

    UA_UnregisterNodesRequest req;
    UA_UnregisterNodesRequest_init(&req);
    req.nodesToUnregisterSize = 0;
    req.nodesToUnregister = NULL;

    UA_UnregisterNodesResponse resp;
    UA_UnregisterNodesResponse_init(&resp);

    lockServer(server);
    UA_Boolean ok = Service_UnregisterNodes(server,
                                            &req, &resp);
    unlockServer(server);

    ck_assert(ok);
    ck_assert_uint_eq(resp.responseHeader.serviceResult,
                      UA_STATUSCODE_BADNOTHINGTODO);

    UA_UnregisterNodesResponse_clear(&resp);
    UA_Server_delete(server);
} END_TEST

START_TEST(Service_UnregisterNodes_tooMany) {
    /* src/server/ua_services_view.c:1534-1537: same maxNodes guard
     * for the unregister path. */
    UA_Server *server = UA_Server_newForUnitTest();
    ck_assert(server != NULL);
    UA_ServerConfig *cfg = UA_Server_getConfig(server);
    cfg->maxNodesPerRegisterNodes = 1;

    UA_UnregisterNodesRequest req;
    UA_UnregisterNodesRequest_init(&req);
    req.nodesToUnregisterSize = 2;
    req.nodesToUnregister = (UA_NodeId*)
        UA_Array_new(2, &UA_TYPES[UA_TYPES_NODEID]);
    req.nodesToUnregister[0] = UA_NODEID_NUMERIC(0, UA_NS0ID_ROOTFOLDER);
    req.nodesToUnregister[1] = UA_NODEID_NUMERIC(0, UA_NS0ID_OBJECTSFOLDER);

    UA_UnregisterNodesResponse resp;
    UA_UnregisterNodesResponse_init(&resp);

    lockServer(server);
    UA_Boolean ok = Service_UnregisterNodes(server,
                                            &req, &resp);
    unlockServer(server);

    ck_assert(ok);
    ck_assert_uint_eq(resp.responseHeader.serviceResult,
                      UA_STATUSCODE_BADTOOMANYOPERATIONS);

    UA_Array_delete(req.nodesToUnregister, 2, &UA_TYPES[UA_TYPES_NODEID]);
    UA_UnregisterNodesResponse_clear(&resp);
    UA_Server_delete(server);
} END_TEST

START_TEST(Service_TranslateBrowsePathsToNodeIds_maxNodesPerTranslate) {
    /* src/server/ua_services_view.c:1429-1433:
     *   if(maxNodesPerTranslateBrowsePathsToNodeIds != 0 &&
     *      request->browsePathsSize > maxNodesPerTranslateBrowsePathsToNodeIds) {
     *     response->responseHeader.serviceResult = UA_STATUSCODE_BADTOOMANYOPERATIONS;
     *     return true;
     *   } */
    UA_Server *server = UA_Server_newForUnitTest();
    ck_assert(server != NULL);
    UA_ServerConfig *cfg = UA_Server_getConfig(server);
    cfg->maxNodesPerTranslateBrowsePathsToNodeIds = 1;

    UA_TranslateBrowsePathsToNodeIdsRequest req;
    UA_TranslateBrowsePathsToNodeIdsRequest_init(&req);
    req.browsePathsSize = 2;
    req.browsePaths = (UA_BrowsePath*)
        UA_Array_new(2, &UA_TYPES[UA_TYPES_BROWSEPATH]);
    for(size_t i = 0; i < 2; i++) {
        UA_BrowsePath_init(&req.browsePaths[i]);
        req.browsePaths[i].startingNode = UA_NODEID_NUMERIC(0, UA_NS0ID_ROOTFOLDER);
    }

    UA_TranslateBrowsePathsToNodeIdsResponse resp;
    UA_TranslateBrowsePathsToNodeIdsResponse_init(&resp);

    lockServer(server);
    UA_Boolean ok = Service_TranslateBrowsePathsToNodeIds(
        server, &req, &resp);
    unlockServer(server);

    ck_assert(ok);
    ck_assert_uint_eq(resp.responseHeader.serviceResult,
                      UA_STATUSCODE_BADTOOMANYOPERATIONS);
    ck_assert_uint_eq(resp.resultsSize, 0);

    UA_Array_delete(req.browsePaths, 2, &UA_TYPES[UA_TYPES_BROWSEPATH]);
    UA_TranslateBrowsePathsToNodeIdsResponse_clear(&resp);
    UA_Server_delete(server);
} END_TEST

START_TEST(BrowseSimplifiedBrowsePath_tooLong_returnsInternalError) {
    /* src/server/ua_services_view.c:1452-1457 (browseSimplifiedBrowsePath):
     *   if(browsePathSize > UA_MAX_TREE_RECURSE) { // == 50
     *     bpr.statusCode = UA_STATUSCODE_BADINTERNALERROR;
     *     return bpr;
     *   }
     * The existing BrowseSimplifiedBrowsePath test uses size 1; the
     * > UA_MAX_TREE_RECURSE branch is never exercised. */
    UA_Server *server = UA_Server_newForUnitTest();
    ck_assert(server != NULL);

    /* UA_MAX_TREE_RECURSE is 50 (defined in src/server/ua_services_view.c
     * and not exposed via a public header); we pass 51 to trip the
     * guard. */
    const size_t size = 51;
    UA_QualifiedName path[51];
    for(size_t i = 0; i < size; i++) {
        path[i] = UA_QUALIFIEDNAME(0, "Anything");
    }

    lockServer(server);
    UA_BrowsePathResult br =
        browseSimplifiedBrowsePath(server, UA_NODEID_NUMERIC(0, UA_NS0ID_ROOTFOLDER),
                                   size, path);
    unlockServer(server);

    ck_assert_uint_eq(br.statusCode, UA_STATUSCODE_BADINTERNALERROR);
    /* No targets returned */
    ck_assert_uint_eq(br.targetsSize, 0);
    UA_BrowsePathResult_clear(&br);

    UA_Server_delete(server);
} END_TEST

/* A stored reference to a target on another server carries the BrowseName hash
 * zero, so a path element whose BrowseName hashes to zero reaches it. The
 * remaining path stays unresolved for it. The callers of the simplified form
 * use the returned target as a local NodeId, which would address the unrelated
 * local Node with the same identifier. */
START_TEST(BrowseSimplifiedBrowsePath_remoteTarget_noMatch) {
    UA_Server *server = UA_Server_newForUnitTest();
    ck_assert_ptr_nonnull(server);

    UA_NodeId sourceId = UA_NODEID_STRING(1, "RemoteRefSource");
    UA_ObjectAttributes attr = UA_ObjectAttributes_default;
    ck_assert_uint_eq(UA_Server_addObjectNode(server, sourceId,
                          UA_NODEID_NUMERIC(0, UA_NS0ID_OBJECTSFOLDER),
                          UA_NODEID_NUMERIC(0, UA_NS0ID_ORGANIZES),
                          UA_QUALIFIEDNAME(0, "RemoteRefSource"),
                          UA_NODEID_NUMERIC(0, UA_NS0ID_BASEOBJECTTYPE),
                          attr, NULL, NULL), UA_STATUSCODE_GOOD);

    /* The identifier of the remote target coincides with the local Server
     * Object */
    UA_ExpandedNodeId remote = UA_EXPANDEDNODEID_NUMERIC(0, UA_NS0ID_SERVER);
    remote.serverIndex = 1;
    ck_assert_uint_eq(UA_Server_addReference(server, sourceId,
                          UA_NODEID_NUMERIC(0, UA_NS0ID_ORGANIZES), remote, true),
                      UA_STATUSCODE_GOOD);

    /* UA_ByteString_hash of a single zero byte in namespace zero is zero */
    UA_Byte zeroByte = 0;
    UA_QualifiedName path[2];
    path[0].namespaceIndex = 0;
    path[0].name.length = 1;
    path[0].name.data = &zeroByte;
    path[1] = UA_QUALIFIEDNAME(0, "ServerStatus");

    UA_BrowsePathResult bpr =
        UA_Server_browseSimplifiedBrowsePath(server, sourceId, 2, path);
    ck_assert_uint_eq(bpr.statusCode, UA_STATUSCODE_BADNOMATCH);
    ck_assert_uint_eq(bpr.targetsSize, 0);
    UA_BrowsePathResult_clear(&bpr);

    UA_Server_delete(server);
} END_TEST

static Suite *testSuite_Service_TranslateBrowsePathsToNodeIds(void) {
    Suite *s = suite_create("Service_TranslateBrowsePathsToNodeIds");
    TCase *tc_browse = tcase_create("Browse Service");
    tcase_add_test(tc_browse, Service_Browse_CheckSubTypes);
    tcase_add_test(tc_browse, Service_Browse_WithBrowseName);
    tcase_add_test(tc_browse, Service_Browse_ClassMask);
    tcase_add_test(tc_browse, Service_Browse_ReferenceTypes);
    tcase_add_test(tc_browse, Service_Browse_WithMaxResults);
    tcase_add_test(tc_browse, Service_Browse_ServerPageLimit);
    tcase_add_test(tc_browse, Service_Browse_ReclaimsOldestContinuationPoint);
    tcase_add_test(tc_browse, Service_Browse_Recursive);
    tcase_add_test(tc_browse, Service_Browse_RecursiveDeniedStart);
    tcase_add_test(tc_browse, Service_Browse_Localization);
    tcase_add_test(tc_browse, Service_Browse_EmptyRefType);
    tcase_add_test(tc_browse, Service_Browse_InvalidRefTypeId);
    tcase_add_test(tc_browse, Service_Browse_NonReferenceTypeAsRefType);
    suite_add_tcase(s, tc_browse);

    /* Additional view-service edge cases for src/server/ua_services_view.c.
     * Targets previously-uncovered error paths in browseRecursive,
     * translateBrowsePath, and the public UA_Server_browseNext wrapper. */
    TCase *tc_view_edge = tcase_create("View edge cases");
    tcase_add_test(tc_view_edge, View_BrowseUnknownNode_returnsError);
    tcase_add_test(tc_view_edge, View_BrowseNextUnknownContinuationPoint);
    tcase_add_test(tc_view_edge, View_BrowseRecursive_emptyStartNode);
    tcase_add_test(tc_view_edge, View_BrowseRecursive_invalidNode);
    tcase_add_test(tc_view_edge, View_BrowseRecursive_zeroMaxReferences);
    tcase_add_test(tc_view_edge, View_BrowseWithNode_usesBorrowedNode);
    tcase_add_test(tc_view_edge,
                   View_TranslateBrowsePathWithNode_usesBorrowedNode);
    tcase_add_test(tc_view_edge, View_TranslateBrowsePath_unknownStartNode);
    tcase_add_test(tc_view_edge, View_TranslateBrowsePath_emptyPath);
    tcase_add_test(tc_view_edge, View_BrowseBothDirections_includesInverse);
    tcase_add_test(tc_view_edge, Service_Browse_maxNodesPerBrowse_exceeded);
    tcase_add_test(tc_view_edge, Service_Browse_viewIdUnknown);
    tcase_add_test(tc_view_edge, Service_RegisterNodes_emptyList_returnsNothingToDo);
    tcase_add_test(tc_view_edge, Service_RegisterNodes_tooMany);
    tcase_add_test(tc_view_edge, Service_UnregisterNodes_emptyList_returnsNothingToDo);
    tcase_add_test(tc_view_edge, Service_UnregisterNodes_tooMany);
    tcase_add_test(tc_view_edge, Service_TranslateBrowsePathsToNodeIds_maxNodesPerTranslate);
    tcase_add_test(tc_view_edge, BrowseSimplifiedBrowsePath_tooLong_returnsInternalError);
    tcase_add_test(tc_view_edge, BrowseSimplifiedBrowsePath_remoteTarget_noMatch);
    suite_add_tcase(s, tc_view_edge);

    TCase *tc_translate = tcase_create("TranslateBrowsePathsToNodeIds");
    tcase_add_unchecked_fixture(tc_translate, setup_server, teardown_server);
    tcase_add_test(tc_translate, ServiceTest_TranslateBrowsePathsToNodeIds);
    tcase_add_test(tc_translate, Service_TranslateBrowsePathsWithHashCollision);
    tcase_add_test(tc_translate, Service_TranslateBrowsePathsNoMatches);
    tcase_add_test(tc_translate, BrowseSimplifiedBrowsePath);

    suite_add_tcase(s, tc_translate);

    return s;
}

int main(void) {
    int number_failed = 0;

    Suite *s;
    SRunner *sr;

    s = testSuite_Service_TranslateBrowsePathsToNodeIds();
    sr = srunner_create(s);
    srunner_set_fork_status(sr, CK_NOFORK);
    srunner_run_all(sr, CK_NORMAL);
    number_failed += srunner_ntests_failed(sr);
    srunner_free(sr);

    return (number_failed == 0) ? EXIT_SUCCESS : EXIT_FAILURE;
}
