/* This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/. */
#include <open62541/types.h>
#include <open62541/util.h>
#include <check.h>
#include <stdlib.h>

#ifdef UA_ENABLE_MALLOC_SINGLETON
static size_t allocationIndex, failingAllocation, live;
static void *owned[1024];

static void *
remember(void *ptr) {
    if(ptr) {
        for(size_t i = 0; i < 1024; i++) {
            if(!owned[i]) { owned[i] = ptr; live++; return ptr; }
        }
        ck_abort_msg("allocation tracker exhausted");
    }
    return ptr;
}
static void *testMalloc(size_t size) {
    return allocationIndex++ == failingAllocation ? NULL : remember(malloc(size));
}
static void *testCalloc(size_t count, size_t size) {
    return allocationIndex++ == failingAllocation ? NULL : remember(calloc(count, size));
}
static void testFree(void *ptr) {
    if(!ptr) return;
    for(size_t i = 0; i < 1024; i++) {
        if(owned[i] == ptr) { owned[i] = NULL; live--; free(ptr); return; }
    }
    ck_abort_msg("attempt to free borrowed storage");
}
static void *testRealloc(void *ptr, size_t size) {
    if(allocationIndex++ == failingAllocation) return NULL;
    if(!ptr) return remember(realloc(NULL, size));
    for(size_t i = 0; i < 1024; i++) {
        if(owned[i] == ptr) {
            void *next = realloc(ptr, size);
            if(next || size == 0) { owned[i] = next; if(!next) live--; }
            return next;
        }
    }
    ck_abort_msg("attempt to resize borrowed storage");
    return NULL;
}
static void setup(void) {
    allocationIndex = 0; failingAllocation = (size_t)-1; live = 0;
    memset(owned, 0, sizeof(owned));
    UA_mallocSingleton = testMalloc; UA_callocSingleton = testCalloc;
    UA_reallocSingleton = testRealloc; UA_freeSingleton = testFree;
}
static void teardown(void) {
    UA_mallocSingleton = malloc; UA_callocSingleton = calloc;
    UA_reallocSingleton = realloc; UA_freeSingleton = free;
    for(size_t i = 0; i < 1024; i++) free(owned[i]);
}

#ifdef UA_ENABLE_XML_ENCODING
START_TEST(xmlScalarVariantAllocationFailure) {
    UA_ByteString wire = UA_STRING("<Variant><Value><Int32>42</Int32></Value></Variant>");
    UA_Variant decoded;
    failingAllocation = 0;
    UA_StatusCode ret = UA_decodeXml(&wire, &decoded, &UA_TYPES[UA_TYPES_VARIANT], NULL);
    ck_assert_uint_eq(ret, UA_STATUSCODE_BADOUTOFMEMORY);
    ck_assert_ptr_null(decoded.data);
    ck_assert_uint_eq(live, 0);
} END_TEST
#endif
START_TEST(binaryUnknownTypeBodyFailure) {
    /* String NodeId "foo", followed by a one-byte binary body. The second
     * allocation is for the body, after the NodeId moves into the result. */
    UA_Byte bytes[] = {0x03, 0, 0, 3, 0, 0, 0, 'f', 'o', 'o',
                       0x01, 1, 0, 0, 0, 'x'};
    UA_ByteString wire = {sizeof(bytes), bytes};
    UA_ExtensionObject decoded;
    failingAllocation = 1;
    UA_StatusCode ret = UA_decodeBinary(&wire, &decoded,
                                       &UA_TYPES[UA_TYPES_EXTENSIONOBJECT], NULL);
    ck_assert_uint_eq(ret, UA_STATUSCODE_BADOUTOFMEMORY);
    ck_assert_uint_eq(live, 0);
} END_TEST

/* Exercise all empty representations: null, sentinel and owned storage. */
static UA_String
emptyString(int mode) {
    if(mode == 0)
        return UA_STRING_NULL;
    if(mode == 1) {
        UA_String s = {0, (UA_Byte*)UA_EMPTY_ARRAY_SENTINEL};
        return s;
    }
    return UA_STRING_ALLOC("");
}

START_TEST(stringAppendEmptyOwnership) {
    UA_String s = emptyString(_i);
    ck_assert_uint_eq(UA_String_append(&s, UA_STRING("abc")), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(s.length, 3);
    ck_assert_mem_eq(s.data, "abc", 4);
    UA_String_clear(&s);
    ck_assert_uint_eq(live, 0);
} END_TEST

START_TEST(stringFormatEmptyOwnership) {
    UA_String s = emptyString(_i);
    for(size_t i = 0; i < 3; i++) {
        ck_assert_uint_eq(UA_String_format(&s, "%s", ""), UA_STATUSCODE_GOOD);
        ck_assert_uint_eq(s.length, 0);
        ck_assert_ptr_nonnull(s.data);
        ck_assert_uint_eq(s.data[0], 0);
        ck_assert_uint_eq(live, 1);
    }
    ck_assert_uint_eq(UA_String_format(&s, "%s", "abc"), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(s.length, 3);
    ck_assert_mem_eq(s.data, "abc", 4);
    UA_String_clear(&s);
    ck_assert_uint_eq(live, 0);
} END_TEST

START_TEST(stringAllocationFailure) {
    failingAllocation = allocationIndex;
    UA_String s = UA_STRING_ALLOC(_i ? "abc" : "");
    ck_assert_uint_eq(s.length, 0);
    ck_assert_ptr_null(s.data);
    ck_assert_uint_eq(live, 0);

    UA_String src = UA_STRING(_i ? "abc" : "");
    failingAllocation = allocationIndex;
    ck_assert_uint_eq(UA_String_copy(&src, &s), UA_STATUSCODE_BADOUTOFMEMORY);
    ck_assert_uint_eq(s.length, 0);
    ck_assert_ptr_null(s.data);
    ck_assert_uint_eq(live, 0);
} END_TEST

START_TEST(stringMutationAllocationFailure) {
    UA_String s = emptyString(_i % 3);
    UA_Byte *original = s.data;
    size_t originalLive = live;
    failingAllocation = allocationIndex;
    UA_StatusCode res = (_i < 3) ? UA_String_append(&s, UA_STRING("abc")) :
        UA_String_format(&s, "%s", "abc");
    ck_assert_uint_eq(res, UA_STATUSCODE_BADOUTOFMEMORY);
    ck_assert_uint_eq(s.length, 0);
    ck_assert_ptr_eq(s.data, original);
    ck_assert_uint_eq(live, originalLive);
    UA_String_clear(&s);
    ck_assert_uint_eq(live, 0);
} END_TEST

START_TEST(structureArrayCopyRollback) {
    typedef struct {
        UA_String first;
        size_t itemsSize;
        UA_String *items;
    } Record;
    UA_DataTypeMember members[] = {
        {UA_TYPENAME("First") &UA_TYPES[UA_TYPES_STRING], 0, false, false},
        {UA_TYPENAME("Items") &UA_TYPES[UA_TYPES_STRING],
         offsetof(Record, itemsSize) - sizeof(UA_String), true, _i != 0}
    };
    UA_DataType type;
    memset(&type, 0, sizeof(type));
#ifdef UA_ENABLE_TYPEDESCRIPTION
    type.typeName = "ArrayCopyRollback";
#endif
    type.typeKind = _i ? UA_DATATYPEKIND_OPTSTRUCT : UA_DATATYPEKIND_STRUCTURE;
    type.memSize = sizeof(Record);
    type.membersSize = 2;
    type.members = members;

    UA_String items[] = {UA_STRING("en"), UA_STRING("de")};
    Record src = {UA_STRING("first"), 2, items};
    Record dst;
    ck_assert_uint_eq(UA_copy(&src, &dst, &type), UA_STATUSCODE_GOOD);
    size_t count = allocationIndex;
    ck_assert_uint_gt(count, 0);
    ck_assert_uint_eq(dst.itemsSize, src.itemsSize);
    ck_assert_ptr_ne(dst.items, src.items);
    ck_assert(UA_equal(&src, &dst, &type));
    UA_clear(&dst, &type);
    ck_assert_uint_eq(live, 0);

    for(size_t failure = 0; failure < count; failure++) {
        allocationIndex = 0;
        failingAllocation = failure;
        ck_assert_uint_eq(UA_copy(&src, &dst, &type), UA_STATUSCODE_BADOUTOFMEMORY);
        /* If the first string fails, the later array can still succeed.
         * Rollback must free its elements, not just the array container. */
        ck_assert_uint_eq(live, 0);
        ck_assert_ptr_null(dst.first.data);
        ck_assert_ptr_null(dst.items);
        ck_assert_uint_eq(src.itemsSize, 2);
        ck_assert_ptr_eq(src.items, items);

        failingAllocation = (size_t)-1;
        ck_assert_uint_eq(UA_copy(&src, &dst, &type), UA_STATUSCODE_GOOD);
        ck_assert(UA_equal(&src, &dst, &type));
        UA_clear(&dst, &type);
        ck_assert_uint_eq(live, 0);
    }
} END_TEST

#ifdef UA_TYPES_STRUCTUREDESCRIPTION
static UA_StatusCode
operation(int mode) {
    typedef struct { UA_UInt32 number; UA_String text; } Record;
    UA_DataTypeMember members[] = {
        {UA_TYPENAME("Number") &UA_TYPES[UA_TYPES_UINT32], 0, false, false},
        {UA_TYPENAME("Text") &UA_TYPES[UA_TYPES_STRING],
         offsetof(Record, text) - sizeof(UA_UInt32), false, false}};
    UA_DataType type;
    memset(&type, 0, sizeof(type));
#ifdef UA_ENABLE_TYPEDESCRIPTION
    type.typeName = "AllocationProbe";
#endif
    type.typeId = UA_NODEID_STRING(1, "ProbeType");
    type.binaryEncodingId = UA_NODEID_STRING(1, "Probe.Binary");
    type.xmlEncodingId = UA_NODEID_STRING(1, "Probe.XML");
    type.typeKind = UA_DATATYPEKIND_STRUCTURE; type.memSize = sizeof(Record);
    type.membersSize = 2; type.members = members;
    if(mode == 0) {
        UA_DataType copy;
        UA_StatusCode res = UA_DataType_copy(&type, &copy);
        if(res == UA_STATUSCODE_GOOD) {
#ifdef UA_ENABLE_TYPEDESCRIPTION
            ck_assert_str_eq(copy.typeName, "AllocationProbe");
            ck_assert_str_eq(copy.members[1].memberName, "Text");
#endif
            ck_assert(UA_NodeId_equal(&type.typeId, &copy.typeId));
            ck_assert_ptr_ne(type.typeId.identifier.string.data, copy.typeId.identifier.string.data);
        }
        UA_DataType_clear(&copy);
        return res;
    }
    if(mode == 3) {
        UA_StructureDescription description;
        UA_StructureDescription_init(&description);
        description.dataTypeId = type.typeId;
        description.name = UA_QUALIFIEDNAME(0, "Unsupported");
        description.structureDefinition.structureType = UA_STRUCTURETYPE_STRUCTUREWITHSUBTYPEDVALUES;
        UA_ExtensionObject object;
        UA_ExtensionObject_setValueNoDelete(&object, &description, &UA_TYPES[UA_TYPES_STRUCTUREDESCRIPTION]);
        UA_DataType output;
        UA_StatusCode res = UA_DataType_fromDescription(&output, &object, NULL);
        ck_assert_uint_ne(res, UA_STATUSCODE_GOOD);
        ck_assert(UA_NodeId_isNull(&output.typeId));
        UA_DataType_clear(&output);
        return res;
    }
    if(mode == 2) {
        type.typeKind = UA_DATATYPEKIND_ENUM; type.memSize = sizeof(UA_Int32);
        members[0].memberType = (const UA_DataType*)(intptr_t)-7;
        members[1].memberType = (const UA_DataType*)(intptr_t)42;
    }
    UA_ExtensionObject description;
    UA_StatusCode res = UA_DataType_toDescription(&type, &description);
    if(res == UA_STATUSCODE_GOOD) {
#ifdef UA_ENABLE_TYPEDESCRIPTION
        UA_String expected = UA_STRING("Text");
        if(mode == 2) {
            UA_EnumDescription *d = (UA_EnumDescription*)description.content.decoded.data;
            ck_assert(UA_String_equal(&d->enumDefinition.fields[1].name, &expected));
        } else {
            UA_StructureDescription *d = (UA_StructureDescription*)description.content.decoded.data;
            ck_assert(UA_String_equal(&d->structureDefinition.fields[1].name, &expected));
        }
#endif
    }
    UA_ExtensionObject_clear(&description);
    return res;
}

START_TEST(everyAllocationCanFail) {
    UA_StatusCode result = operation(_i);
    ck_assert_uint_eq(result, _i == 3 ? UA_STATUSCODE_BADNOTIMPLEMENTED : UA_STATUSCODE_GOOD);
    size_t count = allocationIndex;
    ck_assert_uint_gt(count, 0);
    ck_assert_uint_eq(live, 0);
    for(size_t failure = 0; failure < count; failure++) {
        allocationIndex = 0; failingAllocation = failure;
        result = operation(_i);
        ck_assert_uint_eq(result, UA_STATUSCODE_BADOUTOFMEMORY);
        ck_assert_uint_eq(live, 0);
    }
} END_TEST
#endif
#endif

int main(void) {
    Suite *s = suite_create("Datatype allocation failures");
    TCase *tc = tcase_create("Ownership and description conversion");
#if defined(UA_ENABLE_MALLOC_SINGLETON) && defined(UA_TYPES_STRUCTUREDESCRIPTION)
    tcase_add_checked_fixture(tc, setup, teardown);
    tcase_add_loop_test(tc, everyAllocationCanFail, 0, 4);
#endif
    suite_add_tcase(s, tc);
#ifdef UA_ENABLE_MALLOC_SINGLETON
    TCase *strings = tcase_create("String ownership and allocation failures");
    tcase_add_checked_fixture(strings, setup, teardown);
#ifdef UA_ENABLE_XML_ENCODING
    tcase_add_test(strings, xmlScalarVariantAllocationFailure);
#endif
    tcase_add_test(strings, binaryUnknownTypeBodyFailure);
    tcase_add_loop_test(strings, stringAppendEmptyOwnership, 0, 3);
    tcase_add_loop_test(strings, stringFormatEmptyOwnership, 0, 3);
    tcase_add_loop_test(strings, stringAllocationFailure, 0, 2);
    tcase_add_loop_test(strings, stringMutationAllocationFailure, 0, 6);
    suite_add_tcase(s, strings);
    TCase *structures = tcase_create("Structured-copy rollback");
    tcase_add_checked_fixture(structures, setup, teardown);
    tcase_add_loop_test(structures, structureArrayCopyRollback, 0, 2);
    suite_add_tcase(s, structures);
#endif
    SRunner *runner = srunner_create(s);
    srunner_set_fork_status(runner, CK_NOFORK);
    srunner_run_all(runner, CK_NORMAL);
    int failed = srunner_ntests_failed(runner);
    srunner_free(runner);
    return failed ? EXIT_FAILURE : EXIT_SUCCESS;
}
