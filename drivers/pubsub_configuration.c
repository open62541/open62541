/* This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/.
 *
 *    Copyright 2026 (c) o6 Automation GmbH (Author: Andreas Ebner)
 */

#include <open62541/driver/pubsub_configuration.h>

#if defined(UA_ENABLE_PUBSUB_FILE_CONFIG) && \
    defined(UA_ENABLE_PUBSUB_INFORMATIONMODEL) && \
    defined(UA_ENABLE_DRIVER_FILE_TRANSFER)

#include <open62541/driver/file_transfer.h>
#include <open62541/server_pubsub.h>

#include "driver_util.h"
#include "open62541_queue.h"

/* The PubSubConfiguration Object (Part 14, 9.1.3.7) is served by a file
 * transfer driver. The backend below generates the file for reading and keeps
 * the written content until CloseAndUpdate. */

#define CONFIGFILE_MAXSIZE_DEFAULT (16u << 20)
#define CONFIGFILE_WRITEMODE (UA_OPENFILEMODE_WRITE | UA_OPENFILEMODE_ERASEEXISTING)
#define CONFIGFILE_READWRITEMODE (UA_OPENFILEMODE_READ | UA_OPENFILEMODE_WRITE)

typedef struct ConfigFileHandle {
    LIST_ENTRY(ConfigFileHandle) entry;
    UA_UInt32 id;
    UA_ByteString content;
    size_t position;
} ConfigFileHandle;

typedef struct {
    UA_Driver drv; /* Must be the first member */
    UA_Driver *file; /* The file transfer driver. NULL if stopped. */
    LIST_HEAD(, ConfigFileHandle) handles;
    UA_UInt32 lastHandle;
    UA_UInt32 maxSize;
    UA_UInt64 size; /* Of the file at infoTime */
    UA_DateTime lastModified;
    UA_DateTime infoTime; /* Monotonic. Zero if not known. */
    UA_SavedMethod savedMethods[2];
    size_t installedMethods;
} ConfigFileDriver;

/**************************************
 * File Transfer Backend
 **************************************/

static ConfigFileHandle *
findConfigFileHandle(ConfigFileDriver *cd, UA_UInt32 id) {
    ConfigFileHandle *h;
    LIST_FOREACH(h, &cd->handles, entry) {
        if(h->id == id)
            return h;
    }
    return NULL;
}

static UA_StatusCode
configFileOpen(UA_FileTransferFileBackend *b, const UA_String path, UA_Byte mode,
               const UA_FileTransferOpenContext *context, UA_UInt32 *handle) {
    ConfigFileDriver *cd = (ConfigFileDriver*)b->context;
    if(mode != UA_OPENFILEMODE_READ && mode != CONFIGFILE_WRITEMODE &&
       mode != CONFIGFILE_READWRITEMODE)
        return UA_STATUSCODE_BADNOTSUPPORTED;
    ConfigFileHandle *h = (ConfigFileHandle*)UA_calloc(1, sizeof(ConfigFileHandle));
    if(!h)
        return UA_STATUSCODE_BADOUTOFMEMORY;
    if(mode & UA_OPENFILEMODE_READ) {
        UA_StatusCode res =
            UA_Server_writePubSubConfigurationToByteString(cd->drv.server, &h->content);
        if(res != UA_STATUSCODE_GOOD) {
            UA_free(h);
            return res;
        }
    }
    do {
        h->id = ++cd->lastHandle;
    } while(findConfigFileHandle(cd, h->id));
    LIST_INSERT_HEAD(&cd->handles, h, entry);
    cd->infoTime = 0;
    *handle = h->id;
    return UA_STATUSCODE_GOOD;
}

static UA_StatusCode
configFileClose(UA_FileTransferFileBackend *b, UA_UInt32 handle) {
    ConfigFileHandle *h = findConfigFileHandle((ConfigFileDriver*)b->context, handle);
    if(!h)
        return UA_STATUSCODE_BADINVALIDARGUMENT;
    LIST_REMOVE(h, entry);
    UA_ByteString_clear(&h->content);
    UA_free(h);
    return UA_STATUSCODE_GOOD;
}

static UA_StatusCode
configFileRead(UA_FileTransferFileBackend *b, UA_UInt32 handle, UA_Int32 length,
               UA_ByteString *out) {
    ConfigFileHandle *h = findConfigFileHandle((ConfigFileDriver*)b->context, handle);
    if(!h || length < 0)
        return UA_STATUSCODE_BADINVALIDARGUMENT;
    size_t size = h->content.length - h->position;
    if(size > (size_t)length)
        size = (size_t)length;
    if(size == 0)
        return UA_STATUSCODE_GOOD;
    UA_StatusCode res = UA_ByteString_allocBuffer(out, size);
    if(res != UA_STATUSCODE_GOOD)
        return res;
    memcpy(out->data, &h->content.data[h->position], size);
    h->position += size;
    return UA_STATUSCODE_GOOD;
}

static UA_StatusCode
configFileWrite(UA_FileTransferFileBackend *b, UA_UInt32 handle, const UA_ByteString data) {
    ConfigFileDriver *cd = (ConfigFileDriver*)b->context;
    ConfigFileHandle *h = findConfigFileHandle(cd, handle);
    if(!h)
        return UA_STATUSCODE_BADINVALIDARGUMENT;
    if(data.length == 0)
        return UA_STATUSCODE_GOOD;
    if(h->position > cd->maxSize || data.length > cd->maxSize - h->position)
        return UA_STATUSCODE_BADRESOURCEUNAVAILABLE;
    size_t end = h->position + data.length;
    if(end > h->content.length) {
        UA_Byte *content = (UA_Byte*)UA_realloc(h->content.data, end);
        if(!content)
            return UA_STATUSCODE_BADOUTOFMEMORY;
        h->content.data = content;
        h->content.length = end;
    }
    memcpy(&h->content.data[h->position], data.data, data.length);
    h->position = end;
    return UA_STATUSCODE_GOOD;
}

static UA_StatusCode
configFileGetPosition(UA_FileTransferFileBackend *b, UA_UInt32 handle,
                      UA_UInt64 *position) {
    ConfigFileHandle *h = findConfigFileHandle((ConfigFileDriver*)b->context, handle);
    if(!h)
        return UA_STATUSCODE_BADINVALIDARGUMENT;
    *position = h->position;
    return UA_STATUSCODE_GOOD;
}

static UA_StatusCode
configFileSetPosition(UA_FileTransferFileBackend *b, UA_UInt32 handle,
                      UA_UInt64 position) {
    ConfigFileHandle *h = findConfigFileHandle((ConfigFileDriver*)b->context, handle);
    if(!h)
        return UA_STATUSCODE_BADINVALIDARGUMENT;
    h->position = (position < h->content.length) ? (size_t)position : h->content.length;
    return UA_STATUSCODE_GOOD;
}

static UA_StatusCode
updateFileInfo(ConfigFileDriver *cd) {
    /* The ConfigurationVersion is the time of the last change in seconds since
     * the year 2000 */
    UA_Server *server = cd->drv.server;
    UA_PubSubConfiguration2DataType config;
    UA_StatusCode res = UA_Server_getPubSubConfiguration(server, &config);
    if(res != UA_STATUSCODE_GOOD)
        return res;
    cd->lastModified = UA_DATETIME_UNIX_EPOCH +
        ((946684800LL + (UA_DateTime)config.configurationVersion) * UA_DATETIME_SEC);
    UA_PubSubConfiguration2DataType_clear(&config);

    UA_ByteString content;
    res = UA_Server_writePubSubConfigurationToByteString(server, &content);
    if(res != UA_STATUSCODE_GOOD)
        return res;
    cd->size = content.length;
    UA_ByteString_clear(&content);
    return UA_STATUSCODE_GOOD;
}

static UA_StatusCode
configFileGetInfo(UA_FileTransferFileBackend *b, const UA_String path,
                  UA_FileTransferFileInfo *info) {
    /* The driver also gets the info to check the access of every Read and Write.
     * Do not generate the file each time while it is open. */
    ConfigFileDriver *cd = (ConfigFileDriver*)b->context;
    UA_EventLoop *el = UA_Server_getConfig(cd->drv.server)->eventLoop;
    UA_DateTime now = el->dateTime_nowMonotonic(el);
    if(LIST_EMPTY(&cd->handles) || cd->infoTime == 0 ||
       now - cd->infoTime >= UA_DATETIME_SEC) {
        UA_StatusCode res = updateFileInfo(cd);
        if(res != UA_STATUSCODE_GOOD)
            return res;
        cd->infoTime = now;
    }
    info->size = cd->size;
    info->lastModified = cd->lastModified;
    memcpy(info->name, "PubSubConfiguration", sizeof("PubSubConfiguration"));
    /* Part 5, 12.36 */
    memcpy(info->mimeType, "application/opcua+uabinary",
           sizeof("application/opcua+uabinary"));
    info->accessRights = UA_FILEACCESS_READ | UA_FILEACCESS_WRITE;
    return UA_STATUSCODE_GOOD;
}

/**************************************
 * CloseAndUpdate Method
 **************************************/

static UA_StatusCode
closeAndUpdateConfiguration(UA_Server *server, const UA_NodeId *sessionId,
                            void *sessionContext, const UA_NodeId *methodId,
                            void *methodContext, const UA_NodeId *objectId,
                            void *objectContext, size_t inputSize, const UA_Variant *input,
                            size_t outputSize, UA_Variant *output) {
    ConfigFileDriver *cd = (ConfigFileDriver*)methodContext;
    if(!cd->file)
        return UA_STATUSCODE_BADINVALIDSTATE;
    if(inputSize != 3 || outputSize != 4 ||
       !UA_Variant_hasScalarType(&input[0], &UA_TYPES[UA_TYPES_UINT32]) ||
       !UA_Variant_hasScalarType(&input[1], &UA_TYPES[UA_TYPES_BOOLEAN]))
        return UA_STATUSCODE_BADINVALIDARGUMENT;

    UA_UInt32 fileHandle = *(const UA_UInt32*)input[0].data;
    UA_Byte mode = 0;
    UA_UInt32 backendHandle = 0;
    UA_StatusCode res = UA_FileTransferDriver_getHandleInfo(cd->file, *objectId, sessionId,
                                                            fileHandle, &mode, &backendHandle);
    if(res != UA_STATUSCODE_GOOD)
        return res;
    if(!(mode & UA_OPENFILEMODE_WRITE))
        return UA_STATUSCODE_BADINVALIDSTATE;
    if(input[2].arrayLength == 0)
        return UA_STATUSCODE_BADNOTHINGTODO;
    if(!UA_Variant_hasArrayType(&input[2],
                                &UA_TYPES[UA_TYPES_PUBSUBCONFIGURATIONREFDATATYPE]))
        return UA_STATUSCODE_BADINVALIDARGUMENT;
    ConfigFileHandle *h = findConfigFileHandle(cd, backendHandle);
    if(!h)
        return UA_STATUSCODE_BADINTERNALERROR;

    UA_PubSubConfiguration2DataType config;
    res = UA_Server_decodePubSubConfiguration(server, h->content, &config);
    if(res != UA_STATUSCODE_GOOD)
        return res;
    UA_PubSubConfigurationUpdateResult result;
    res = UA_Server_updatePubSubConfiguration(server, &config, input[2].arrayLength,
              (const UA_PubSubConfigurationRefDataType*)input[2].data,
              *(const UA_Boolean*)input[1].data, &result);
    UA_PubSubConfiguration2DataType_clear(&config);
    if(res == UA_STATUSCODE_GOOD) {
        UA_FileTransferDriver_closeHandle(cd->file, *objectId, sessionId, fileHandle);
        res = UA_Variant_setScalarCopy(&output[0], &result.changesApplied,
                                       &UA_TYPES[UA_TYPES_BOOLEAN]);
        res |= UA_Variant_setArrayCopy(&output[1], result.referencesResults,
                                       result.referencesResultsSize,
                                       &UA_TYPES[UA_TYPES_STATUSCODE]);
        res |= UA_Variant_setArrayCopy(&output[2], result.configurationValues,
                                       result.configurationValuesSize,
                                       &UA_TYPES[UA_TYPES_PUBSUBCONFIGURATIONVALUEDATATYPE]);
        res |= UA_Variant_setArrayCopy(&output[3], result.configurationObjects,
                                       result.configurationObjectsSize,
                                       &UA_TYPES[UA_TYPES_NODEID]);
    }
    UA_PubSubConfigurationUpdateResult_clear(&result);
    return res;
}

/* Clients can also call the Method of the ObjectType */
static const UA_DriverMethod configFileMethods[2] = {
    {UA_NS0ID_PUBLISHSUBSCRIBE_PUBSUBCONFIGURATION_CLOSEANDUPDATE, closeAndUpdateConfiguration},
    {UA_NS0ID_PUBSUBCONFIGURATIONTYPE_CLOSEANDUPDATE, closeAndUpdateConfiguration}
};

/**************************************
 * Driver Lifecycle
 **************************************/

/* The Object and its mandatory Properties. The file transfer driver adds and
 * removes the optional Properties. */
static const UA_UInt32 configFileNodes[5] = {
    UA_NS0ID_PUBLISHSUBSCRIBE_PUBSUBCONFIGURATION,
    UA_NS0ID_PUBLISHSUBSCRIBE_PUBSUBCONFIGURATION_SIZE,
    UA_NS0ID_PUBLISHSUBSCRIBE_PUBSUBCONFIGURATION_WRITABLE,
    UA_NS0ID_PUBLISHSUBSCRIBE_PUBSUBCONFIGURATION_USERWRITABLE,
    UA_NS0ID_PUBLISHSUBSCRIBE_PUBSUBCONFIGURATION_OPENCOUNT
};

/* Transfer the nodes to the current owner. Skip those that the previous owner
 * no longer has. */
static UA_StatusCode
transferConfigFileNodes(UA_Server *server, const void *previous, UA_Boolean skip) {
    for(size_t i = 0; i < 5; i++) {
        UA_StatusCode res = UA_Server_transferNodeOwnership(
            server, UA_NODEID_NUMERIC(0, configFileNodes[i]), previous);
        if(res != UA_STATUSCODE_GOOD &&
           (!skip || (res != UA_STATUSCODE_BADINVALIDSTATE &&
                      res != UA_STATUSCODE_BADNODEIDUNKNOWN)))
            return res;
    }
    return UA_STATUSCODE_GOOD;
}

/* Can be called again after a failure */
static UA_StatusCode
stopConfigFile(ConfigFileDriver *cd) {
    UA_Server *server = cd->drv.server;
    if(!server)
        return UA_STATUSCODE_GOOD;
    UA_StatusCode res = driverSetMethods(server, configFileMethods, 0, cd,
                                         cd->savedMethods, &cd->installedMethods);
    UA_Driver *file = cd->file;
    if(res != UA_STATUSCODE_GOOD || !file)
        return res;
    if(file->state != UA_LIFECYCLESTATE_STOPPED)
        file->stop(file);
    /* Return the nodes before the driver deletes everything it owns */
    UA_DRIVER_WITH_OWNER(server, server, res, transferConfigFileNodes(server, file, true));
    if(res == UA_STATUSCODE_GOOD)
        res = UA_Server_removeDriver(server, file);
    if(res == UA_STATUSCODE_GOOD || res == UA_STATUSCODE_BADNOTFOUND)
        res = file->free(file);
    if(res == UA_STATUSCODE_GOOD)
        cd->file = NULL;
    return res;
}

static UA_StatusCode
startConfigFile(ConfigFileDriver *cd) {
    UA_Server *server = cd->drv.server;
    UA_FileTransferFileBackend backend;
    memset(&backend, 0, sizeof(UA_FileTransferFileBackend));
    backend.context = cd;
    backend.open = configFileOpen;
    backend.close = configFileClose;
    backend.read = configFileRead;
    backend.write = configFileWrite;
    backend.getPosition = configFileGetPosition;
    backend.setPosition = configFileSetPosition;
    backend.getInfo = configFileGetInfo;
    UA_FileTransferNodeDescription description;
    memset(&description, 0, sizeof(UA_FileTransferNodeDescription));
    description.nodeId = UA_NODEID_NUMERIC(0, configFileNodes[0]);
    UA_StatusCode res = UA_FileTransferDriver_newFile(server, &backend, UA_STRING_NULL,
                                                      &description, NULL, &cd->file);
    if(res != UA_STATUSCODE_GOOD)
        return res;
    UA_Driver *file = cd->file;
    res = UA_KeyValueMap_merge(&file->params, &cd->drv.params);
    if(res != UA_STATUSCODE_GOOD)
        return res;

    /* Only a registered driver can own nodes. But on a running server, addDriver
     * also starts the driver. */
    UA_StatusCode (*start)(UA_Driver*) = file->start;
    file->start = NULL;
    res = UA_Server_addDriver(server, file);
    file->start = start;
    if(res == UA_STATUSCODE_GOOD)
        UA_DRIVER_WITH_OWNER(server, file, res,
                             transferConfigFileNodes(server, server, false));
    if(res == UA_STATUSCODE_GOOD)
        res = file->start(file);
    if(res == UA_STATUSCODE_GOOD)
        res = driverSetMethods(server, configFileMethods, 2, cd,
                               cd->savedMethods, &cd->installedMethods);
    return res;
}

static void
ConfigFileDriver_stop(UA_Driver *drv) {
    UA_StatusCode res = stopConfigFile((ConfigFileDriver*)drv);
    if(res != UA_STATUSCODE_GOOD)
        UA_LOG_WARNING(UA_Server_getConfig(drv->server)->logging, UA_LOGCATEGORY_SERVER,
                       "PubSubConfiguration: Cleanup deferred: %s", UA_StatusCode_name(res));
    drv->state = UA_LIFECYCLESTATE_STOPPED;
}

static UA_StatusCode
ConfigFileDriver_start(UA_Driver *drv) {
    ConfigFileDriver *cd = (ConfigFileDriver*)drv;
    if(drv->state != UA_LIFECYCLESTATE_STOPPED)
        return UA_STATUSCODE_BADINVALIDSTATE;
    UA_StatusCode res = stopConfigFile(cd); /* Finish a deferred cleanup */
    if(res != UA_STATUSCODE_GOOD)
        return res;
    const UA_UInt32 *maxSize = (const UA_UInt32*)
        UA_KeyValueMap_getScalar(&drv->params, UA_QUALIFIEDNAME(0, "max-file-size"),
                                 &UA_TYPES[UA_TYPES_UINT32]);
    cd->maxSize = maxSize ? *maxSize : CONFIGFILE_MAXSIZE_DEFAULT;
    res = startConfigFile(cd);
    if(res != UA_STATUSCODE_GOOD) {
        UA_LOG_ERROR(UA_Server_getConfig(drv->server)->logging, UA_LOGCATEGORY_SERVER,
                     "PubSubConfiguration: The Object cannot be served (%s). The driver "
                     "needs PubSub and the full Namespace Zero.", UA_StatusCode_name(res));
        ConfigFileDriver_stop(drv);
        return res;
    }
    drv->state = UA_LIFECYCLESTATE_STARTED;
    return UA_STATUSCODE_GOOD;
}

static UA_StatusCode
ConfigFileDriver_free(UA_Driver *drv) {
    if(drv->state != UA_LIFECYCLESTATE_STOPPED)
        return UA_STATUSCODE_BADINTERNALERROR;
    UA_StatusCode res = stopConfigFile((ConfigFileDriver*)drv);
    if(res != UA_STATUSCODE_GOOD)
        return res;
    UA_KeyValueMap_clear(&drv->params);
    UA_free(drv);
    return UA_STATUSCODE_GOOD;
}

UA_Driver *
UA_PubSubConfigurationDriver_new(void) {
    ConfigFileDriver *cd = (ConfigFileDriver*)UA_calloc(1, sizeof(ConfigFileDriver));
    if(!cd)
        return NULL;
    cd->drv.name = UA_STRING("pubsub-configuration");
    cd->drv.start = ConfigFileDriver_start;
    cd->drv.stop = ConfigFileDriver_stop;
    cd->drv.free = ConfigFileDriver_free;
    LIST_INIT(&cd->handles);
    return &cd->drv;
}

#endif
