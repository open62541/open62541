/* This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/. */

#include "server/ua_server_internal.h"
#include "server/ua_services.h"
#include "test_helpers.h"

#include <check.h>
#include <stdlib.h>

static UA_Server *server;

static void
setup(void) {
    server = UA_Server_newForUnitTest();
    ck_assert_ptr_nonnull(server);
}

static void
teardown(void) {
    UA_Server_delete(server);
}

static UA_NodeId
addObject(UA_UInt32 id, UA_NodeId parent, UA_NodeId referenceType, UA_NodeId type) {
    UA_NodeId node = UA_NODEID_NUMERIC(1, id);
    ck_assert_uint_eq(UA_Server_addObjectNode(server, node, parent, referenceType,
                                            UA_QUALIFIEDNAME(1, "Object"), type,
                                            UA_ObjectAttributes_default, NULL, NULL),
                      UA_STATUSCODE_GOOD);
    return node;
}

static UA_NodeId
addObjectType(UA_UInt32 id, UA_NodeId parent, UA_Boolean isAbstract) {
    UA_ObjectTypeAttributes attr = UA_ObjectTypeAttributes_default;
    attr.isAbstract = isAbstract;
    UA_NodeId node = UA_NODEID_NUMERIC(1, id);
    ck_assert_uint_eq(UA_Server_addObjectTypeNode(server, node, parent, UA_NS0ID(HASSUBTYPE),
                                                UA_QUALIFIEDNAME(1, "ObjectType"),
                                                attr, NULL, NULL), UA_STATUSCODE_GOOD);
    return node;
}

static UA_ExpandedNodeId
expanded(UA_NodeId id) {
    UA_ExpandedNodeId result;
    UA_ExpandedNodeId_init(&result);
    result.nodeId = id;
    return result;
}

static UA_StatusCode
linkNodes(UA_NodeId source, UA_NodeId referenceType, UA_NodeId target, UA_Boolean forward) {
    UA_AddReferencesItem item;
    UA_AddReferencesItem_init(&item);
    item.sourceNodeId = source;
    item.referenceTypeId = referenceType;
    item.targetNodeId = expanded(target);
    item.isForward = forward;
    UA_AddReferencesRequest request;
    UA_AddReferencesRequest_init(&request);
    request.referencesToAdd = &item;
    request.referencesToAddSize = 1;
    UA_AddReferencesResponse response;
    UA_AddReferencesResponse_init(&response);
    lockServer(server);
    Service_AddReferences(server, &server->adminSession, &request, &response);
    unlockServer(server);
    ck_assert_uint_eq(response.responseHeader.serviceResult, UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(response.resultsSize, 1);
    UA_StatusCode status = response.results[0];
    UA_AddReferencesResponse_clear(&response);
    return status;
}

START_TEST(ReferenceCardinality) {
    UA_NodeId type = addObjectType(60001, UA_NS0ID(BASEOBJECTTYPE), false);
    UA_NodeId object = addObject(60002, UA_NS0ID(OBJECTSFOLDER), UA_NS0ID(ORGANIZES), type);
    ck_assert_uint_eq(linkNodes(object, UA_NS0ID(HASTYPEDEFINITION), UA_NS0ID(FOLDERTYPE), true),
                      UA_STATUSCODE_BADREFERENCENOTALLOWED);
    ck_assert_uint_eq(UA_Server_deleteReference(server, type, UA_NS0ID(HASTYPEDEFINITION),
                                                false, expanded(object), false),
                      UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(linkNodes(object, UA_NS0ID(HASTYPEDEFINITION), type, true),
                      UA_STATUSCODE_GOOD);

    ck_assert_uint_eq(linkNodes(UA_NS0ID(HASPROPERTY), UA_NS0ID(HASSUBTYPE),
                               UA_NS0ID(HASCOMPONENT), false),
                      UA_STATUSCODE_BADREFERENCENOTALLOWED);
    ck_assert_uint_eq(linkNodes(UA_NS0ID(AGGREGATES), UA_NS0ID(HASSUBTYPE),
                               UA_NS0ID(HASPROPERTY), true),
                      UA_STATUSCODE_BADDUPLICATEREFERENCENOTALLOWED);
} END_TEST

START_TEST(OrganizesAndEncoding) {
    UA_NodeId object = addObject(60001, UA_NS0ID(OBJECTSFOLDER),
                                 UA_NS0ID(ORGANIZES), UA_NS0ID(BASEOBJECTTYPE));
    UA_NodeId type = addObjectType(60002, UA_NS0ID(BASEOBJECTTYPE), false);
    ck_assert_uint_eq(linkNodes(type, UA_NS0ID(ORGANIZES), object, true), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(linkNodes(object, UA_NS0ID(ORGANIZES), UA_NS0ID(INT32), false),
                      UA_STATUSCODE_BADREFERENCENOTALLOWED);
    UA_NodeId encoding = addObject(60003, UA_NS0ID(OBJECTSFOLDER),
                                   UA_NS0ID(ORGANIZES), UA_NS0ID(DATATYPEENCODINGTYPE));
    UA_NodeId structure = UA_NODEID_NUMERIC(1, 60004);
    ck_assert_uint_eq(UA_Server_addDataTypeNode(server, structure, UA_NS0ID(STRUCTURE),
                                              UA_NS0ID(HASSUBTYPE), UA_QUALIFIEDNAME(1, "Structure"),
                                              UA_DataTypeAttributes_default, NULL, NULL),
                      UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(linkNodes(encoding, UA_NS0ID(HASENCODING), structure, false),
                      UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(linkNodes(structure, UA_NS0ID(HASENCODING), object, true),
                      UA_STATUSCODE_BADREFERENCENOTALLOWED);

    UA_NodeId abstract = UA_NODEID_NUMERIC(1, 60007);
    UA_DataTypeAttributes attributes = UA_DataTypeAttributes_default;
    attributes.isAbstract = true;
    ck_assert_uint_eq(UA_Server_addDataTypeNode(server, abstract, UA_NS0ID(STRUCTURE),
                                              UA_NS0ID(HASSUBTYPE), UA_QUALIFIEDNAME(1, "Abstract"),
                                              attributes, NULL, NULL), UA_STATUSCODE_GOOD);
    UA_NodeId otherEncoding = addObject(60008, UA_NS0ID(OBJECTSFOLDER),
                                        UA_NS0ID(ORGANIZES), UA_NS0ID(DATATYPEENCODINGTYPE));
    ck_assert_uint_eq(linkNodes(abstract, UA_NS0ID(HASENCODING), otherEncoding, true),
                      UA_STATUSCODE_BADREFERENCENOTALLOWED);
    ck_assert_uint_eq(linkNodes(otherEncoding, UA_NS0ID(HASENCODING), abstract, false),
                      UA_STATUSCODE_BADREFERENCENOTALLOWED);
    ck_assert_uint_eq(UA_Server_addReference(server, abstract, UA_NS0ID(HASENCODING),
                                            expanded(otherEncoding), true),
                      UA_STATUSCODE_GOOD);
} END_TEST

START_TEST(EncodingHasOneOwner) {
    UA_NodeId first = UA_NODEID_NUMERIC(1, 60001);
    UA_NodeId second = UA_NODEID_NUMERIC(1, 60002);
    ck_assert_uint_eq(UA_Server_addDataTypeNode(
        server, first, UA_NS0ID(STRUCTURE), UA_NS0ID(HASSUBTYPE),
        UA_QUALIFIEDNAME(1, "First"), UA_DataTypeAttributes_default, NULL, NULL),
        UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(UA_Server_addDataTypeNode(
        server, second, UA_NS0ID(STRUCTURE), UA_NS0ID(HASSUBTYPE),
        UA_QUALIFIEDNAME(1, "Second"), UA_DataTypeAttributes_default, NULL, NULL),
        UA_STATUSCODE_GOOD);

    UA_NodeId encoding = addObject(60003, UA_NS0ID(OBJECTSFOLDER),
                                   UA_NS0ID(ORGANIZES), UA_NS0ID(DATATYPEENCODINGTYPE));
    UA_NodeId otherEncoding = addObject(60004, UA_NS0ID(OBJECTSFOLDER),
                                        UA_NS0ID(ORGANIZES), UA_NS0ID(DATATYPEENCODINGTYPE));
    UA_NodeId hasEncoding = UA_NS0ID(HASENCODING);
    ck_assert_uint_eq(linkNodes(first, hasEncoding, encoding, true), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(linkNodes(second, hasEncoding, encoding, true),
                      UA_STATUSCODE_BADREFERENCENOTALLOWED);
    ck_assert_uint_eq(linkNodes(encoding, hasEncoding, second, false),
                      UA_STATUSCODE_BADREFERENCENOTALLOWED);
    ck_assert_uint_eq(linkNodes(encoding, hasEncoding, first, false),
                      UA_STATUSCODE_BADDUPLICATEREFERENCENOTALLOWED);
    ck_assert_uint_eq(linkNodes(otherEncoding, hasEncoding, first, false),
                      UA_STATUSCODE_GOOD);

    UA_BrowseDescription browse;
    UA_BrowseDescription_init(&browse);
    browse.nodeId = encoding;
    browse.referenceTypeId = hasEncoding;
    browse.browseDirection = UA_BROWSEDIRECTION_INVERSE;
    UA_BrowseResult result = UA_Server_browse(server, 0, &browse);
    ck_assert_uint_eq(result.statusCode, UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(result.referencesSize, 1);
    ck_assert(UA_NodeId_equal(&result.references[0].nodeId.nodeId, &first));
    UA_BrowseResult_clear(&result);
} END_TEST

#ifdef UA_GENERATED_NAMESPACE_ZERO_FULL
START_TEST(PreserveLegacyNamespaceZeroEncoding) {
    UA_BrowseDescription browse;
    UA_BrowseDescription_init(&browse);
    browse.nodeId = UA_NS0ID(FILTEROPERAND);
    browse.referenceTypeId = UA_NS0ID(HASENCODING);
    browse.browseDirection = UA_BROWSEDIRECTION_FORWARD;
    UA_BrowseResult result = UA_Server_browse(server, 0, &browse);
    ck_assert_uint_eq(result.statusCode, UA_STATUSCODE_GOOD);
    UA_ExpandedNodeId binary = expanded(UA_NS0ID(FILTEROPERAND_ENCODING_DEFAULTBINARY));
    UA_Boolean found = false;
    for(size_t i = 0; i < result.referencesSize; ++i) {
        if(UA_ExpandedNodeId_equal(&result.references[i].nodeId, &binary))
            found = true;
    }
    UA_BrowseResult_clear(&result);
    ck_assert(found);

    UA_NodeId encoding = addObject(60001, UA_NS0ID(OBJECTSFOLDER),
                                   UA_NS0ID(ORGANIZES), UA_NS0ID(DATATYPEENCODINGTYPE));
    ck_assert_uint_eq(linkNodes(browse.nodeId, UA_NS0ID(HASENCODING), encoding, true),
                      UA_STATUSCODE_BADREFERENCENOTALLOWED);
} END_TEST
#endif

START_TEST(ModellingRuleAndInterface) {
    UA_NodeId type = addObjectType(60001, UA_NS0ID(BASEOBJECTTYPE), false);
    UA_NodeId child = addObject(60002, type, UA_NS0ID(HASCOMPONENT), UA_NS0ID(BASEOBJECTTYPE));
    ck_assert_uint_eq(linkNodes(child, UA_NS0ID(HASMODELLINGRULE),
                               UA_NS0ID(MODELLINGRULE_MANDATORY), true), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(linkNodes(UA_NS0ID(MODELLINGRULE_OPTIONAL), UA_NS0ID(HASMODELLINGRULE),
                               child, false), UA_STATUSCODE_BADREFERENCENOTALLOWED);

    UA_NodeId iface = addObjectType(60003, UA_NS0ID(BASEINTERFACETYPE), true);
    UA_NodeId other = addObjectType(60004, UA_NS0ID(BASEINTERFACETYPE), true);
    ck_assert_uint_eq(linkNodes(iface, UA_NS0ID(HASINTERFACE), type, false), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(linkNodes(iface, UA_NS0ID(HASINTERFACE), other, true),
                      UA_STATUSCODE_BADREFERENCENOTALLOWED);
    ck_assert_uint_eq(linkNodes(type, UA_NS0ID(HASINTERFACE), UA_NS0ID(BASEINTERFACETYPE), true),
                      UA_STATUSCODE_BADREFERENCENOTALLOWED);
} END_TEST

START_TEST(AddInEndpoints) {
    UA_NodeId hostType = addObjectType(60001, UA_NS0ID(BASEOBJECTTYPE), false);
    UA_NodeId addInType = addObjectType(60002, UA_NS0ID(BASEOBJECTTYPE), false);
    UA_QualifiedName defaultName = UA_QUALIFIEDNAME(1, "Object");
    UA_VariableAttributes name = UA_VariableAttributes_default;
    name.dataType = UA_TYPES[UA_TYPES_QUALIFIEDNAME].typeId;
    name.valueRank = UA_VALUERANK_SCALAR;
    UA_Variant_setScalar(&name.value, &defaultName, &UA_TYPES[UA_TYPES_QUALIFIEDNAME]);
    ck_assert_uint_eq(UA_Server_addVariableNode(
        server, UA_NODEID_NULL, addInType, UA_NS0ID(HASPROPERTY),
        UA_QUALIFIEDNAME(0, "DefaultInstanceBrowseName"), UA_NS0ID(PROPERTYTYPE),
        name, NULL, NULL), UA_STATUSCODE_GOOD);

    UA_NodeId folder = UA_NS0ID(OBJECTSFOLDER);
    UA_NodeId organizes = UA_NS0ID(ORGANIZES);
    UA_NodeId host = addObject(60003, folder, organizes, hostType);
    UA_NodeId addIn = addObject(60004, folder, organizes, addInType);
    UA_NodeId declaration = addObject(60005, folder, organizes, addInType);
    UA_NodeId hasAddIn = UA_NS0ID(HASADDIN);
    ck_assert_uint_eq(linkNodes(host, hasAddIn, addIn, true), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(linkNodes(declaration, hasAddIn, hostType, false),
                      UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(linkNodes(UA_NS0ID(INT32), hasAddIn, addIn, true),
                      UA_STATUSCODE_BADREFERENCENOTALLOWED);
    ck_assert_uint_eq(linkNodes(addInType, hasAddIn, host, false),
                      UA_STATUSCODE_BADREFERENCENOTALLOWED);
} END_TEST

#ifdef UA_ENABLE_SUBSCRIPTIONS_EVENTS
static UA_NodeId
addNotifier(UA_UInt32 id) {
    UA_NodeId node = UA_NODEID_NUMERIC(1, id);
    UA_ObjectAttributes attr = UA_ObjectAttributes_default;
    attr.eventNotifier = UA_EVENTNOTIFIER_SUBSCRIBE_TO_EVENT;
    ck_assert_uint_eq(UA_Server_addObjectNode(
        server, node, UA_NS0ID(OBJECTSFOLDER), UA_NS0ID(ORGANIZES),
        UA_QUALIFIEDNAME(1, "Notifier"), UA_NS0ID(BASEOBJECTTYPE), attr, NULL, NULL),
        UA_STATUSCODE_GOOD);
    return node;
}

START_TEST(NotifierTargets) {
    UA_NodeId source = addNotifier(60001);
    UA_NodeId forwardTarget = addNotifier(60002);
    UA_NodeId inverseTarget = addNotifier(60003);
    UA_NodeId ordinary = addObject(60004, UA_NS0ID(OBJECTSFOLDER),
                                   UA_NS0ID(ORGANIZES), UA_NS0ID(BASEOBJECTTYPE));
    UA_NodeId hasNotifier = UA_NS0ID(HASNOTIFIER);
    ck_assert_uint_eq(linkNodes(source, hasNotifier, forwardTarget, true),
                      UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(linkNodes(inverseTarget, hasNotifier, source, false),
                      UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(linkNodes(source, hasNotifier, UA_NS0ID(BASEOBJECTTYPE), true),
                      UA_STATUSCODE_BADREFERENCENOTALLOWED);
    ck_assert_uint_eq(linkNodes(ordinary, hasNotifier, source, false),
                      UA_STATUSCODE_BADREFERENCENOTALLOWED);

    /* The native API retains its existing behavior for model loading. */
    ck_assert_uint_eq(UA_Server_addReference(server, source, hasNotifier,
                                            expanded(ordinary), true),
                      UA_STATUSCODE_GOOD);
} END_TEST

#endif

int main(void) {
    Suite *suite = suite_create("Reference model constraints");
    TCase *tc = tcase_create("Address space");
    tcase_add_checked_fixture(tc, setup, teardown);
    tcase_add_test(tc, ReferenceCardinality);
    tcase_add_test(tc, OrganizesAndEncoding);
    tcase_add_test(tc, EncodingHasOneOwner);
#ifdef UA_GENERATED_NAMESPACE_ZERO_FULL
    tcase_add_test(tc, PreserveLegacyNamespaceZeroEncoding);
#endif
    tcase_add_test(tc, ModellingRuleAndInterface);
    tcase_add_test(tc, AddInEndpoints);
#ifdef UA_ENABLE_SUBSCRIPTIONS_EVENTS
    tcase_add_test(tc, NotifierTargets);
#endif
    suite_add_tcase(suite, tc);
    SRunner *runner = srunner_create(suite);
    srunner_run_all(runner, CK_NORMAL);
    int failed = srunner_ntests_failed(runner);
    srunner_free(runner);
    return failed == 0 ? EXIT_SUCCESS : EXIT_FAILURE;
}
