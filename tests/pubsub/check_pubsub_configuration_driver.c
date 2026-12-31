/* This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/.
 *
 * Copyright 2026 (c) o6 Automation GmbH (Author: Andreas Ebner)
 */

/* The PubSubConfiguration file Object (Part 14, 9.1.3.7) */

#include <open62541/client_config_default.h>
#include <open62541/client_highlevel.h>
#include <open62541/driver/pubsub_configuration.h>

#include "pubsub_configuration_fixture.h"
#include "thread_wrapper.h"

#define FILEID(NAME) UA_NS0ID_PUBLISHSUBSCRIBE_PUBSUBCONFIGURATION_##NAME
#define ADD_CONNECTION (UA_PUBSUBCONFIGURATIONREFMASK_ELEMENTADD | \
                        UA_PUBSUBCONFIGURATIONREFMASK_REFERENCECONNECTION)

static UA_Driver *driver;
static UA_Client *client; /* Call the Methods locally if NULL */

static void
setupDriver(void) {
    client = NULL;
    server = UA_Server_newForUnitTest();
    ck_assert_ptr_nonnull(server);
    driver = UA_PubSubConfigurationDriver_new();
    ck_assert_ptr_nonnull(driver);
}

static void
startDriver(void) {
    ck_assert_uint_eq(UA_Server_addDriver(server, driver), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(UA_Server_run_startup(server), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(driver->state, UA_LIFECYCLESTATE_STARTED);
}

static void
setupStarted(void) {
    setupDriver();
    startDriver();
}

static UA_CallMethodResult
callMethod(UA_UInt32 method, size_t inputSize, UA_Variant *input) {
    UA_CallMethodRequest request;
    UA_CallMethodRequest_init(&request);
    request.objectId = UA_NODEID_NUMERIC(0, UA_NS0ID_PUBLISHSUBSCRIBE_PUBSUBCONFIGURATION);
    request.methodId = UA_NODEID_NUMERIC(0, method);
    request.inputArgumentsSize = inputSize;
    request.inputArguments = input;
    if(!client)
        return UA_Server_call(server, &request);
    UA_CallMethodResult result;
    UA_CallMethodResult_init(&result);
    result.statusCode = UA_Client_call(client, request.objectId, request.methodId, inputSize,
                                       input, &result.outputArgumentsSize,
                                       &result.outputArguments);
    return result;
}

static UA_StatusCode
openFile(UA_Byte mode, UA_UInt32 *handle) {
    UA_Variant input;
    UA_Variant_setScalar(&input, &mode, &UA_TYPES[UA_TYPES_BYTE]);
    UA_CallMethodResult res = callMethod(FILEID(OPEN), 1, &input);
    UA_StatusCode status = res.statusCode;
    if(status == UA_STATUSCODE_GOOD)
        *handle = *(UA_UInt32*)res.outputArguments[0].data;
    UA_CallMethodResult_clear(&res);
    return status;
}

/* Close, SetPosition and Write */
static UA_StatusCode
callHandle(UA_UInt32 method, UA_UInt32 handle, void *argument, const UA_DataType *type) {
    UA_Variant input[2];
    UA_Variant_setScalar(&input[0], &handle, &UA_TYPES[UA_TYPES_UINT32]);
    UA_Variant_setScalar(&input[1], argument, type);
    UA_CallMethodResult res = callMethod(method, argument ? 2 : 1, input);
    UA_StatusCode status = res.statusCode;
    UA_CallMethodResult_clear(&res);
    return status;
}

static UA_StatusCode
closeFile(UA_UInt32 handle) { return callHandle(FILEID(CLOSE), handle, NULL, NULL); }

static UA_StatusCode
writeFile(UA_UInt32 handle, UA_ByteString content) {
    return callHandle(FILEID(WRITE), handle, &content, &UA_TYPES[UA_TYPES_BYTESTRING]);
}

static UA_ByteString
readFile(UA_UInt32 handle) {
    UA_ByteString content = UA_BYTESTRING_NULL;
    while(true) {
        UA_Int32 length = 100; /* Several calls */
        UA_Variant input[2];
        UA_Variant_setScalar(&input[0], &handle, &UA_TYPES[UA_TYPES_UINT32]);
        UA_Variant_setScalar(&input[1], &length, &UA_TYPES[UA_TYPES_INT32]);
        UA_CallMethodResult res = callMethod(FILEID(READ), 2, input);
        ck_assert_uint_eq(res.statusCode, UA_STATUSCODE_GOOD);
        UA_ByteString *part = (UA_ByteString*)res.outputArguments[0].data;
        size_t size = part->length;
        if(size > 0) {
            content.data = (UA_Byte*)UA_realloc(content.data, content.length + size);
            ck_assert_ptr_nonnull(content.data);
            memcpy(&content.data[content.length], part->data, size);
            content.length += size;
        }
        UA_CallMethodResult_clear(&res);
        if(size == 0)
            return content;
    }
}

static UA_CallMethodResult
closeAndUpdate(UA_UInt32 method, UA_UInt32 handle, UA_Boolean complete, size_t size,
               UA_PubSubConfigurationRefDataType *refs) {
    UA_Variant input[3];
    UA_Variant_setScalar(&input[0], &handle, &UA_TYPES[UA_TYPES_UINT32]);
    UA_Variant_setScalar(&input[1], &complete, &UA_TYPES[UA_TYPES_BOOLEAN]);
    UA_Variant_setArray(&input[2], refs, size,
                        &UA_TYPES[UA_TYPES_PUBSUBCONFIGURATIONREFDATATYPE]);
    return callMethod(method, 3, input);
}

static UA_StatusCode
closeAndUpdateStatus(UA_UInt32 handle, size_t size, UA_PubSubConfigurationRefDataType *refs) {
    UA_CallMethodResult res = closeAndUpdate(FILEID(CLOSEANDUPDATE), handle, true, size, refs);
    UA_StatusCode status = res.statusCode;
    UA_CallMethodResult_clear(&res);
    return status;
}

/* A file with one connection */
static UA_ByteString
connectionFile(char *name) {
    UA_NetworkAddressUrlDataType address = {
        UA_STRING_NULL, UA_STRING("opc.udp://224.0.0.22:4840/")};
    UA_UInt32 publisherId = 23;
    UA_PubSubConnectionDataType connection;
    initFileConnection(&connection, &address, &publisherId);
    connection.name = UA_STRING(name);
    UA_PubSubConfiguration2DataType config;
    UA_PubSubConfiguration2DataType_init(&config);
    config.connectionsSize = 1;
    config.connections = &connection;
    UA_UABinaryFileDataType content;
    UA_UABinaryFileDataType_init(&content);
    UA_Variant_setScalar(&content.body, &config,
                         &UA_TYPES[UA_TYPES_PUBSUBCONFIGURATION2DATATYPE]);
    UA_ExtensionObject eo;
    UA_ExtensionObject_setValueNoDelete(&eo, &content, &UA_TYPES[UA_TYPES_UABINARYFILEDATATYPE]);
    UA_ByteString file = UA_BYTESTRING_NULL;
    ck_assert_uint_eq(UA_encodeBinary(&eo, &UA_TYPES[UA_TYPES_EXTENSIONOBJECT], &file, NULL),
                      UA_STATUSCODE_GOOD);
    return file;
}

static UA_PubSubConfigurationRefDataType addConnection = {ADD_CONNECTION, 0, 0, 0};

static UA_Variant
readProperty(char *name) {
    UA_Variant value;
    UA_Variant_init(&value);
    ck_assert_uint_eq(UA_Server_readObjectProperty(server,
        UA_NODEID_NUMERIC(0, UA_NS0ID_PUBLISHSUBSCRIBE_PUBSUBCONFIGURATION),
        UA_QUALIFIEDNAME(0, name), &value), UA_STATUSCODE_GOOD);
    return value;
}

START_TEST(ReadFile) {
    UA_ByteString expected;
    ck_assert_uint_eq(UA_Server_writePubSubConfigurationToByteString(server, &expected),
                      UA_STATUSCODE_GOOD);
    UA_UInt32 handle = 0;
    ck_assert_uint_eq(openFile(UA_OPENFILEMODE_READ, &handle), UA_STATUSCODE_GOOD);
    UA_ByteString content = readFile(handle);
    ck_assert(UA_ByteString_equal(&content, &expected));

    UA_Variant value = readProperty("Size");
    ck_assert(*(UA_UInt64*)value.data == expected.length);
    UA_Variant_clear(&value);
    value = readProperty("OpenCount");
    ck_assert_uint_eq(*(UA_UInt16*)value.data, 1);
    UA_Variant_clear(&value);
    value = readProperty("Writable");
    ck_assert(*(UA_Boolean*)value.data);
    UA_Variant_clear(&value);
    value = readProperty("MimeType");
    UA_String mimeType = UA_STRING("application/opcua+uabinary");
    ck_assert(UA_String_equal((UA_String*)value.data, &mimeType));
    UA_Variant_clear(&value);
    value = readProperty("LastModifiedTime");
    ck_assert(*(UA_DateTime*)value.data > UA_DATETIME_UNIX_EPOCH);
    ck_assert(*(UA_DateTime*)value.data <= UA_DateTime_now() + UA_DATETIME_SEC);
    UA_Variant_clear(&value);

    /* The file is not open for writing */
    ck_assert_uint_eq(closeAndUpdateStatus(handle, 1, &addConnection),
                      UA_STATUSCODE_BADINVALIDSTATE);
    ck_assert_uint_eq(closeFile(handle), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(closeAndUpdateStatus(handle, 1, &addConnection),
                      UA_STATUSCODE_BADINVALIDARGUMENT);
    UA_ByteString_clear(&content);
    UA_ByteString_clear(&expected);
} END_TEST

START_TEST(OpenModes) {
    UA_UInt32 handle = 0, second = 0;
    for(UA_Byte mode = 1; mode < 16; mode++) {
        UA_StatusCode res = openFile(mode, &handle);
        if(mode == 1 || mode == 3 || mode == 6) {
            ck_assert_uint_eq(res, UA_STATUSCODE_GOOD);
            ck_assert_uint_eq(closeFile(handle), UA_STATUSCODE_GOOD);
        } else {
            ck_assert_uint_ne(res, UA_STATUSCODE_GOOD);
        }
    }
    ck_assert_uint_eq(openFile(2, &handle), UA_STATUSCODE_BADNOTSUPPORTED);

    /* Several readers or one writer */
    ck_assert_uint_eq(openFile(1, &handle), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(openFile(1, &second), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(openFile(3, &second), UA_STATUSCODE_BADNOTWRITABLE);
    /* The remaining handle is closed with the server */
} END_TEST

START_TEST(WriteAndUpdate) {
    UA_ByteString file = connectionFile("From client");
    UA_UInt32 handle = 0;

    /* Close discards the content */
    ck_assert_uint_eq(openFile(6, &handle), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(writeFile(handle, file), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(closeFile(handle), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(getPSM(server)->connectionsSize, 0);

    /* Write in two parts. The Method of the type can be used as well. */
    ck_assert_uint_eq(openFile(6, &handle), UA_STATUSCODE_GOOD);
    UA_ByteString first = {10, file.data}, second = {file.length - 10, file.data + 10};
    ck_assert_uint_eq(writeFile(handle, first), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(writeFile(handle, second), UA_STATUSCODE_GOOD);
    UA_CallMethodResult res =
        closeAndUpdate(_i ? UA_NS0ID_PUBSUBCONFIGURATIONTYPE_CLOSEANDUPDATE :
                       FILEID(CLOSEANDUPDATE), handle, true, 1, &addConnection);
    ck_assert_uint_eq(res.statusCode, UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(res.outputArgumentsSize, 4);
    ck_assert(*(UA_Boolean*)res.outputArguments[0].data);
    ck_assert(UA_Variant_hasArrayType(&res.outputArguments[1], &UA_TYPES[UA_TYPES_STATUSCODE]));
    ck_assert_uint_eq(res.outputArguments[1].arrayLength, 1);
    ck_assert_uint_eq(*(UA_StatusCode*)res.outputArguments[1].data, UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(res.outputArguments[2].arrayLength, 0);
    ck_assert(UA_Variant_hasArrayType(&res.outputArguments[3], &UA_TYPES[UA_TYPES_NODEID]));
    UA_PubSubConnection *c = TAILQ_FIRST(&getPSM(server)->connections);
    ck_assert_ptr_nonnull(c);
    ck_assert(UA_NodeId_equal((UA_NodeId*)res.outputArguments[3].data, &c->head.identifier));
    UA_CallMethodResult_clear(&res);
    ck_assert_uint_eq(closeFile(handle), UA_STATUSCODE_BADINVALIDARGUMENT); /* Already closed */

    /* The result of the element is not an error of the Method */
    ck_assert_uint_eq(openFile(6, &handle), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(writeFile(handle, file), UA_STATUSCODE_GOOD);
    res = closeAndUpdate(FILEID(CLOSEANDUPDATE), handle, false, 1, &addConnection);
    ck_assert_uint_eq(res.statusCode, UA_STATUSCODE_GOOD);
    ck_assert(!*(UA_Boolean*)res.outputArguments[0].data);
    ck_assert_uint_eq(*(UA_StatusCode*)res.outputArguments[1].data,
                      UA_STATUSCODE_BADBROWSENAMEDUPLICATED);
    UA_CallMethodResult_clear(&res);
    UA_ByteString_clear(&file);
} END_TEST

/* The sequence from Part 14, 9.1.3.7.1. A shorter content leaves the end of the
 * old one in the file. */
START_TEST(ReadModifyWrite) {
    UA_ByteString file = connectionFile("A connection with quite a long name for the first file");
    UA_UInt32 handle = 0;
    ck_assert_uint_eq(openFile(6, &handle), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(writeFile(handle, file), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(closeAndUpdateStatus(handle, 1, &addConnection), UA_STATUSCODE_GOOD);
    UA_ByteString_clear(&file);

    ck_assert_uint_eq(openFile(3, &handle), UA_STATUSCODE_GOOD);
    UA_ByteString content = readFile(handle);
    file = connectionFile("Short");
    ck_assert_uint_gt(content.length, file.length);
    UA_UInt64 position = 0;
    ck_assert_uint_eq(callHandle(FILEID(SETPOSITION), handle, &position,
                                 &UA_TYPES[UA_TYPES_UINT64]), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(writeFile(handle, file), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(closeAndUpdateStatus(handle, 1, &addConnection), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(getPSM(server)->connectionsSize, 2);
    UA_ByteString_clear(&content);
    UA_ByteString_clear(&file);
} END_TEST

START_TEST(RejectedUpdateKeepsFileOpen) {
    UA_ByteString file = connectionFile("From client");
    UA_UInt32 handle = 0;
    ck_assert_uint_eq(openFile(6, &handle), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(closeAndUpdateStatus(handle, 1, &addConnection),
                      UA_STATUSCODE_BADTYPEMISMATCH); /* Empty */
    ck_assert_uint_eq(writeFile(handle, UA_BYTESTRING("garbage")), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(closeAndUpdateStatus(handle, 1, &addConnection),
                      UA_STATUSCODE_BADTYPEMISMATCH);
    ck_assert_uint_eq(closeAndUpdateStatus(handle, 0, NULL), UA_STATUSCODE_BADNOTHINGTODO);
    ck_assert_uint_eq(closeAndUpdateStatus(handle + 1, 1, &addConnection),
                      UA_STATUSCODE_BADINVALIDARGUMENT);
    UA_UInt64 position = 0;
    ck_assert_uint_eq(callHandle(FILEID(SETPOSITION), handle, &position,
                                 &UA_TYPES[UA_TYPES_UINT64]), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(writeFile(handle, file), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(closeAndUpdateStatus(handle, 1, &addConnection), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(getPSM(server)->connectionsSize, 1);
    UA_ByteString_clear(&file);
} END_TEST

START_TEST(DriverParameters) {
    UA_Boolean readOnly = true;
    UA_UInt32 maxSize = 20;
    ck_assert_uint_eq(_i ? UA_KeyValueMap_setScalar(&driver->params,
        UA_QUALIFIEDNAME(0, "read-only"), &readOnly, &UA_TYPES[UA_TYPES_BOOLEAN]) :
        UA_KeyValueMap_setScalar(&driver->params, UA_QUALIFIEDNAME(0, "max-file-size"),
                                 &maxSize, &UA_TYPES[UA_TYPES_UINT32]), UA_STATUSCODE_GOOD);
    startDriver();
    UA_UInt32 handle = 0;
    if(_i) {
        ck_assert_uint_eq(openFile(6, &handle), UA_STATUSCODE_BADNOTWRITABLE);
        ck_assert_uint_eq(openFile(1, &handle), UA_STATUSCODE_GOOD);
        return;
    }
    ck_assert_uint_eq(openFile(6, &handle), UA_STATUSCODE_GOOD);
    UA_ByteString data = UA_BYTESTRING("0123456789");
    ck_assert_uint_eq(writeFile(handle, data), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(writeFile(handle, data), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(writeFile(handle, data), UA_STATUSCODE_BADRESOURCEUNAVAILABLE);
} END_TEST

/* The nodes belong to the server again after the driver was removed */
START_TEST(RemoveAndAddDriver) {
    const UA_UInt32 nodes[3] = {UA_NS0ID_PUBLISHSUBSCRIBE_PUBSUBCONFIGURATION, FILEID(SIZE),
                                FILEID(CLOSEANDUPDATE)};
    UA_UInt32 handle = 0;
    for(size_t round = 0; round < 3; round++) {
        ck_assert_uint_eq(openFile(3, &handle), UA_STATUSCODE_GOOD);
        driver->stop(driver);
        ck_assert_uint_eq(driver->state, UA_LIFECYCLESTATE_STOPPED);
        ck_assert_uint_ne(closeFile(handle), UA_STATUSCODE_GOOD);
        ck_assert_uint_ne(closeAndUpdateStatus(handle, 1, &addConnection), UA_STATUSCODE_GOOD);
        for(size_t i = 0; i < 3; i++) {
            const void *owner = NULL;
            ck_assert_uint_eq(UA_Server_getNodeOwner(server, UA_NODEID_NUMERIC(0, nodes[i]),
                                                     &owner), UA_STATUSCODE_GOOD);
            ck_assert_ptr_eq(owner, server);
        }
        if(round == 0) {
            /* Restart the same driver */
            ck_assert_uint_eq(driver->start(driver), UA_STATUSCODE_GOOD);
            continue;
        }
        ck_assert_uint_eq(UA_Server_removeDriver(server, driver), UA_STATUSCODE_GOOD);
        ck_assert_uint_eq(driver->free(driver), UA_STATUSCODE_GOOD);
        driver = UA_PubSubConfigurationDriver_new();
        ck_assert_ptr_nonnull(driver);
        ck_assert_uint_eq(UA_Server_addDriver(server, driver), UA_STATUSCODE_GOOD);
    }

    /* The Object can only be served once */
    UA_Driver *other = UA_PubSubConfigurationDriver_new();
    ck_assert_ptr_nonnull(other);
    ck_assert_uint_ne(UA_Server_addDriver(server, other), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(other->free(other), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(openFile(1, &handle), UA_STATUSCODE_GOOD);
} END_TEST

static volatile UA_Boolean running;
static THREAD_HANDLE serverThread;

THREAD_CALLBACK(serverLoop) {
    while(running)
        UA_Server_run_iterate(server, true);
    return 0;
}

/* The arguments also pass the encoding and the checks of the Call Service */
START_TEST(UpdateWithClient) {
    running = true;
    THREAD_CREATE(serverThread, serverLoop);
    client = UA_Client_newForUnitTest();
    ck_assert_ptr_nonnull(client);
    ck_assert_uint_eq(UA_Client_connect(client, "opc.tcp://localhost:4840"), UA_STATUSCODE_GOOD);
    UA_ByteString file = connectionFile("Remote");
    UA_UInt32 handle = 0;
    ck_assert_uint_eq(openFile(6, &handle), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(writeFile(handle, file), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(closeAndUpdateStatus(handle, 0, NULL), UA_STATUSCODE_BADNOTHINGTODO);
    ck_assert_uint_eq(closeAndUpdateStatus(handle, 1, &addConnection), UA_STATUSCODE_GOOD);
    UA_ByteString_clear(&file);

    /* Rename it from the content that the server returns */
    ck_assert_uint_eq(openFile(1, &handle), UA_STATUSCODE_GOOD);
    file = readFile(handle);
    ck_assert_uint_eq(closeFile(handle), UA_STATUSCODE_GOOD);
    UA_ExtensionObject eo;
    ck_assert_uint_eq(UA_decodeBinary(&file, &eo, &UA_TYPES[UA_TYPES_EXTENSIONOBJECT], NULL),
                      UA_STATUSCODE_GOOD);
    UA_ByteString_clear(&file);
    ck_assert(UA_ExtensionObject_hasDecodedType(&eo, &UA_TYPES[UA_TYPES_UABINARYFILEDATATYPE]));
    UA_UABinaryFileDataType *content = (UA_UABinaryFileDataType*)eo.content.decoded.data;
    ck_assert(UA_Variant_hasScalarType(&content->body,
                                       &UA_TYPES[UA_TYPES_PUBSUBCONFIGURATION2DATATYPE]));
    UA_PubSubConfiguration2DataType *config =
        (UA_PubSubConfiguration2DataType*)content->body.data;
    ck_assert_uint_eq(config->connectionsSize, 1);
    UA_PubSubConfigurationRefDataType refs[2] = {
        {UA_PUBSUBCONFIGURATIONREFMASK_ELEMENTREMOVE |
         UA_PUBSUBCONFIGURATIONREFMASK_REFERENCECONNECTION, 0, 0, 0},
        {ADD_CONNECTION, 0, 1, 0}};
    ck_assert_uint_eq(UA_Array_appendCopy((void**)&config->connections, &config->connectionsSize,
        &config->connections[0], &UA_TYPES[UA_TYPES_PUBSUBCONNECTIONDATATYPE]), UA_STATUSCODE_GOOD);
    UA_String_clear(&config->connections[1].name);
    config->connections[1].name = UA_STRING_ALLOC("Renamed");
    ck_assert_uint_eq(UA_encodeBinary(&eo, &UA_TYPES[UA_TYPES_EXTENSIONOBJECT], &file, NULL),
                      UA_STATUSCODE_GOOD);
    UA_ExtensionObject_clear(&eo);
    ck_assert_uint_eq(openFile(6, &handle), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(writeFile(handle, file), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(closeAndUpdateStatus(handle, 2, refs), UA_STATUSCODE_GOOD);
    UA_ByteString_clear(&file);

    /* An open file is closed with the session */
    ck_assert_uint_eq(openFile(6, &handle), UA_STATUSCODE_GOOD);
    UA_Client_disconnect(client);
    UA_Client_delete(client);
    client = NULL;
    running = false;
    THREAD_JOIN(serverThread);
    for(size_t i = 0; i < 10; i++)
        UA_Server_run_iterate(server, false);
    ck_assert_uint_eq(openFile(6, &handle), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(getPSM(server)->connectionsSize, 1);
    UA_String renamed = UA_STRING("Renamed");
    ck_assert(UA_String_equal(&TAILQ_FIRST(&getPSM(server)->connections)->config.name, &renamed));
} END_TEST

/* A client reserves an id and then uses it in the same session */
START_TEST(ReserveIdWithClient) {
    UA_Server_getConfig(server)->pubSubConfig.enableInformationModelMethods = true;
    startDriver();
    running = true;
    THREAD_CREATE(serverThread, serverLoop);
    client = UA_Client_newForUnitTest();
    ck_assert_ptr_nonnull(client);
    ck_assert_uint_eq(UA_Client_connect(client, "opc.tcp://localhost:4840"), UA_STATUSCODE_GOOD);

    UA_NetworkAddressUrlDataType address = {
        UA_STRING_NULL, UA_STRING("opc.udp://224.0.0.22:4840/")};
    UA_UInt32 publisherId = 23;
    UA_PubSubConnectionDataType connection;
    initFileConnection(&connection, &address, &publisherId);
    UA_UInt16 groupIds = 1, writerIds = 0;
    UA_Variant input[3];
    UA_Variant_setScalar(&input[0], &connection.transportProfileUri, &UA_TYPES[UA_TYPES_STRING]);
    UA_Variant_setScalar(&input[1], &groupIds, &UA_TYPES[UA_TYPES_UINT16]);
    UA_Variant_setScalar(&input[2], &writerIds, &UA_TYPES[UA_TYPES_UINT16]);
    UA_CallMethodResult reserved =
        callMethod(UA_NS0ID_PUBLISHSUBSCRIBE_PUBSUBCONFIGURATION_RESERVEIDS, 3, input);
    ck_assert_uint_eq(reserved.statusCode, UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(reserved.outputArgumentsSize, 3);
    ck_assert_uint_eq(reserved.outputArguments[1].arrayLength, 1);
    UA_UInt16 id = *(UA_UInt16*)reserved.outputArguments[1].data;
    UA_CallMethodResult_clear(&reserved);

    UA_UadpWriterGroupMessageDataType settings = {0};
    UA_WriterGroupDataType group = {0};
    group.name = UA_STRING("Writers");
    group.writerGroupId = id;
    group.publishingInterval = 100.0;
    UA_ExtensionObject_setValueNoDelete(&group.messageSettings, &settings,
                                        &UA_TYPES[UA_TYPES_UADPWRITERGROUPMESSAGEDATATYPE]);
    connection.writerGroupsSize = 1;
    connection.writerGroups = &group;
    UA_PubSubConfiguration2DataType config = {0};
    config.connectionsSize = 1;
    config.connections = &connection;
    UA_UABinaryFileDataType content = {0};
    UA_Variant_setScalar(&content.body, &config, &UA_TYPES[UA_TYPES_PUBSUBCONFIGURATION2DATATYPE]);
    UA_ExtensionObject eo;
    UA_ExtensionObject_setValueNoDelete(&eo, &content, &UA_TYPES[UA_TYPES_UABINARYFILEDATATYPE]);
    UA_ByteString file = UA_BYTESTRING_NULL;
    ck_assert_uint_eq(UA_encodeBinary(&eo, &UA_TYPES[UA_TYPES_EXTENSIONOBJECT], &file, NULL),
                      UA_STATUSCODE_GOOD);
    UA_UInt32 handle = 0;
    ck_assert_uint_eq(openFile(6, &handle), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(writeFile(handle, file), UA_STATUSCODE_GOOD);
    UA_ByteString_clear(&file);
    UA_PubSubConfigurationRefDataType refs[2] = {
        addConnection, {UA_PUBSUBCONFIGURATIONREFMASK_ELEMENTADD |
                        UA_PUBSUBCONFIGURATIONREFMASK_REFERENCEWRITERGROUP, 0, 0, 0}};
    ck_assert_uint_eq(closeAndUpdateStatus(handle, 2, refs), UA_STATUSCODE_GOOD);

    UA_Client_disconnect(client);
    UA_Client_delete(client);
    client = NULL;
    running = false;
    THREAD_JOIN(serverThread);
    UA_PubSubManager *psm = getPSM(server);
    ck_assert_uint_eq(psm->connectionsSize, 1);
    ck_assert_uint_eq(LIST_FIRST(&TAILQ_FIRST(&psm->connections)->writerGroups)->
                      config.writerGroupId, id);
    ck_assert_uint_eq(psm->reserveIdsSize, 0);
} END_TEST

/* The online file must use the namespace table of this server. */
START_TEST(RejectForeignApplicationNamespace) {
    UA_NetworkAddressUrlDataType address = {
        UA_STRING_NULL, UA_STRING("opc.udp://224.0.0.22:4840/")};
    UA_UInt32 publisherId = 23;
    UA_PubSubConnectionDataType conn;
    initFileConnection(&conn, &address, &publisherId);
    UA_KeyValuePair property = {UA_QUALIFIEDNAME(1, "Example"), {0}};
    UA_Variant_setScalar(&property.value, &publisherId, &UA_TYPES[UA_TYPES_UINT32]);
    UA_PubSubConfiguration2DataType config = {0};
    config.connectionsSize = 1;
    config.connections = &conn;
    config.configurationPropertiesSize = 1;
    config.configurationProperties = &property;

    UA_String foreign = UA_STRING("urn:other:application");
    UA_UABinaryFileDataType content = {0};
    content.namespacesSize = 1;
    content.namespaces = &foreign;
    UA_Variant_setScalar(&content.body, &config,
                         &UA_TYPES[UA_TYPES_PUBSUBCONFIGURATION2DATATYPE]);
    UA_ExtensionObject eo;
    UA_ExtensionObject_setValueNoDelete(&eo, &content, &UA_TYPES[UA_TYPES_UABINARYFILEDATATYPE]);
    UA_ByteString file = UA_BYTESTRING_NULL;
    ck_assert_uint_eq(UA_encodeBinary(&eo, &UA_TYPES[UA_TYPES_EXTENSIONOBJECT], &file, NULL),
                      UA_STATUSCODE_GOOD);
    UA_UInt32 handle = 0;
    ck_assert_uint_eq(openFile(6, &handle), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(writeFile(handle, file), UA_STATUSCODE_GOOD);
    UA_ByteString_clear(&file);
    UA_StatusCode status = closeAndUpdateStatus(handle, 1, &addConnection);
    ck_assert_uint_eq(getPSM(server)->configurationProperties.mapSize, 0);
    ck_assert_uint_eq(getPSM(server)->connectionsSize, 0);
    ck_assert_uint_ne(status, UA_STATUSCODE_GOOD);
} END_TEST

int main(void) {
    Suite *s = suite_create("PubSub configuration driver");
    TCase *tc = tcase_create("File Object");
    tcase_add_checked_fixture(tc, setupStarted, teardown);
    tcase_add_test(tc, RejectForeignApplicationNamespace);
    tcase_add_test(tc, ReadFile);
    tcase_add_test(tc, OpenModes);
    tcase_add_loop_test(tc, WriteAndUpdate, 0, 2);
    tcase_add_test(tc, ReadModifyWrite);
    tcase_add_test(tc, RejectedUpdateKeepsFileOpen);
    tcase_add_test(tc, RemoveAndAddDriver);
    tcase_add_test(tc, UpdateWithClient);
    suite_add_tcase(s, tc);
    TCase *tc_params = tcase_create("Parameters");
    tcase_add_checked_fixture(tc_params, setupDriver, teardown);
    tcase_add_loop_test(tc_params, DriverParameters, 0, 2);
    tcase_add_test(tc_params, ReserveIdWithClient);
    suite_add_tcase(s, tc_params);

    SRunner *sr = srunner_create(s);
    srunner_set_fork_status(sr, CK_NOFORK);
    srunner_run_all(sr, CK_NORMAL);
    int number_failed = srunner_ntests_failed(sr);
    srunner_free(sr);
    return (number_failed == 0) ? EXIT_SUCCESS : EXIT_FAILURE;
}
