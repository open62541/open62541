/* This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/.
 *
 *    Copyright 2014-2018 (c) Fraunhofer IOSB (Author: Julius Pfrommer)
 *    Copyright 2014-2017 (c) Florian Palm
 *    Copyright 2015-2016 (c) Sten Grüner
 *    Copyright 2015-2016 (c) Chris Iatrou
 *    Copyright 2015 (c) LEvertz
 *    Copyright 2015-2016 (c) Oleksiy Vasylyev
 *    Copyright 2016 (c) Julian Grothoff
 *    Copyright 2016-2017 (c) Stefan Profanter, fortiss GmbH
 *    Copyright 2016 (c) Lorenz Haas
 *    Copyright 2017 (c) frax2222
 *    Copyright 2017 (c) Mark Giraud, Fraunhofer IOSB
 *    Copyright 2018 (c) Hilscher Gesellschaft für Systemautomation mbH (Author: Martin Lang)
 *    Copyright 2019 (c) Kalycito Infotech Private Limited
 *    Copyright 2021 (c) Fraunhofer IOSB (Author: Jan Hermes)
 *    Copyright 2022-2025 (c) Fraunhofer IOSB (Author: Andreas Ebner)
 *    Copyright 2024 (c) Fraunhofer IOSB (Author: Noel Graf)
 *    Copyright 2026 (c) o6 Automation GmbH (Author: Julius Pfrommer)
 *    Copyright 2026 (c) o6 Automation GmbH (Author: Andreas Ebner)
 */

#include "ua_server_internal.h"

#ifdef UA_ENABLE_SUBSCRIPTIONS
#include "ua_subscription.h"
#endif

#ifdef UA_ENABLE_NODESET_INJECTOR
#include "open62541/nodesetinjector.h"
#endif

#ifdef UA_ENABLE_ENCRYPTION
#include "open62541/plugin/certificategroup_default.h"
#endif

#define STARTCHANNELID 1
#define STARTTOKENID 1

/**********************/
/* Namespace Handling */
/**********************/

/* The NS1 Uri can be changed by the user to some custom string. This method is
 * called to initialize the NS1 Uri if it is not set before to the default
 * Application URI.
 *
 * This is done as soon as the Namespace Array is read or written via node value
 * read / write services, or UA_Server_addNamespace, or UA_Server_getNamespaceByIndex
 * UA_Server_getNamespaceByName or UA_Server_run_startup is called.
 *
 * Therefore one has to set the custom NS1 URI before one of the previously
 * mentioned steps. */

void
setupNs1Uri(UA_Server *server) {
    if(!server->namespaces[1].data) {
        UA_String_copy(&server->config.applicationDescription.applicationUri,
                       &server->namespaces[1]);
    }
}

UA_UInt16 addNamespace(UA_Server *server, const UA_String name) {
    /* ensure that the uri for ns1 is set up from the app description */
    setupNs1Uri(server);

    /* Check if the namespace already exists in the server's namespace array */
    for(size_t i = 0; i < server->namespacesSize; ++i) {
        if(UA_String_equal(&name, &server->namespaces[i]))
            return (UA_UInt16) i;
    }

    /* Make the array bigger */
    UA_String *newNS = (UA_String*)UA_realloc(server->namespaces,
                                              sizeof(UA_String) * (server->namespacesSize + 1));
    UA_CHECK_MEM(newNS, return 0);

    server->namespaces = newNS;

    /* Copy the namespace string */
    UA_StatusCode retval = UA_String_copy(&name, &server->namespaces[server->namespacesSize]);
    UA_CHECK_STATUS(retval, return 0);

    /* Announce the change (otherwise, the array appears unchanged) */
    ++server->namespacesSize;
    return (UA_UInt16)(server->namespacesSize - 1);
}

UA_UInt16 UA_Server_addNamespace(UA_Server *server, const char* name) {
    /* Override const attribute to get string (dirty hack) */
    UA_String nameString;
    nameString.length = strlen(name);
    nameString.data = (UA_Byte*)(uintptr_t)name;
    lockServer(server);
    UA_UInt16 retVal = addNamespace(server, nameString);
    unlockServer(server);
    return retVal;
}

UA_ServerConfig*
UA_Server_getConfig(UA_Server *server) {
    UA_CHECK_MEM(server, return NULL);
    return &server->config;
}

UA_StatusCode
getNamespaceByName(UA_Server *server, const UA_String namespaceUri,
                   UA_UInt16 *foundIndex) {
    /* ensure that the uri for ns1 is set up from the app description */
    setupNs1Uri(server);
    UA_StatusCode res = UA_STATUSCODE_BADNOTFOUND;
    for(size_t idx = 0; idx < server->namespacesSize; idx++) {
        if(UA_String_equal(&server->namespaces[idx], &namespaceUri)) {
            (*foundIndex) = (UA_UInt16)idx;
            res = UA_STATUSCODE_GOOD;
            break;
        }
    }
    return res;
}

UA_StatusCode
getNamespaceByIndex(UA_Server *server, const UA_UInt16 namespaceIndex,
                   UA_String *foundUri) {
    /* ensure that the uri for ns1 is set up from the app description */
    setupNs1Uri(server);
    UA_StatusCode res = UA_STATUSCODE_BADNOTFOUND;
    if(namespaceIndex >= server->namespacesSize)
        return res;
    res = UA_String_copy(&server->namespaces[namespaceIndex], foundUri);
    return res;
}

UA_StatusCode
UA_Server_getNamespaceByName(UA_Server *server, const UA_String namespaceUri,
                             UA_UInt16 *foundIndex) {
    lockServer(server);
    UA_StatusCode res = getNamespaceByName(server, namespaceUri, foundIndex);
    unlockServer(server);
    return res;
}

UA_StatusCode
UA_Server_getNamespaceByIndex(UA_Server *server, const UA_UInt16 namespaceIndex,
                              UA_String *foundUri) {
    lockServer(server);
    UA_StatusCode res = getNamespaceByIndex(server, namespaceIndex, foundUri);
    unlockServer(server);
    return res;
}

UA_StatusCode
UA_Server_forEachChildNodeCall(UA_Server *server, UA_NodeId parentNodeId,
                               UA_ServerNodeIteratorCallback callback,
                               void *handle) {
    UA_BrowseDescription bd;
    UA_BrowseDescription_init(&bd);
    bd.nodeId = parentNodeId;
    bd.browseDirection = UA_BROWSEDIRECTION_BOTH;
    bd.resultMask = UA_BROWSERESULTMASK_REFERENCETYPEID | UA_BROWSERESULTMASK_ISFORWARD;

    UA_BrowseResult br = UA_Server_browse(server, 0, &bd);
    UA_StatusCode res = br.statusCode;
    UA_CHECK_STATUS(res, goto cleanup);

    for(size_t i = 0; i < br.referencesSize; i++) {
        if(!UA_ExpandedNodeId_isLocal(&br.references[i].nodeId))
            continue;
        lockServer(server);
        UA_SESSION_CALLBACK(server,
            res = callback(br.references[i].nodeId.nodeId, !br.references[i].isForward,
                           br.references[i].referenceTypeId, handle));
        unlockServer(server);
        UA_CHECK_STATUS(res, goto cleanup);
    }
cleanup:
    UA_BrowseResult_clear(&br);
    return res;
}

/***********/
/* Drivers */
/***********/

static size_t
findOwnerSlot(UA_Server *server, const void *driver) {
    for(size_t i = UA_NODEOWNER_FIRSTDRIVER; i < UA_MAX_NODE_OWNERS; i++) {
        if(server->nodeOwners[i].owner == driver)
            return i;
    }
    return UA_MAX_NODE_OWNERS;
}

UA_StatusCode
getDriverOwnerIndex(UA_Server *server, const UA_Driver *driver, UA_Byte *index) {
    UA_LOCK_ASSERT(&server->serviceMutex);
    size_t i = findOwnerSlot(server, driver);
    if(i == UA_MAX_NODE_OWNERS || !server->nodeOwners[i].registered)
        return UA_STATUSCODE_BADINVALIDSTATE;
    *index = (UA_Byte)i;
    return UA_STATUSCODE_GOOD;
}

UA_StatusCode
UA_Server_pushNodeOwner(UA_Server *server, const void *owner) {
    lockServer(server);
    if(server->ownerStackDepth >= UA_NODEOWNERSTACK_MAX) {
        UA_LOG_WARNING(server->config.logging, UA_LOGCATEGORY_SERVER,
                       "Cannot push node owner: stack limit of %u reached",
                       (unsigned)UA_NODEOWNERSTACK_MAX);
        unlockServer(server);
        return UA_STATUSCODE_BADTOOMANYOPERATIONS;
    }

    /* Detached drivers can still unlock their nodes. Acquisition is checked
     * separately at insertion and transfer. Pin the slot until pop. */
    size_t index = UA_NODEOWNER_APPLICATION;
    if(owner) {
        index = (owner == server) ? UA_NODEOWNER_SERVER : findOwnerSlot(server, owner);
        if(index == UA_MAX_NODE_OWNERS) {
            UA_LOG_WARNING(server->config.logging, UA_LOGCATEGORY_SERVER,
                           "Cannot push node owner: unknown driver");
            unlockServer(server);
            return UA_STATUSCODE_BADINVALIDSTATE;
        }
    }
    retainNodeOwner(server, (UA_Byte)index);
    server->ownerStack[server->ownerStackDepth++] = server->currentOwner;
    server->currentOwner = (UA_Byte)index;
    return UA_STATUSCODE_GOOD;
}

static void
popNodeOwner(UA_Server *server) {
    releaseNodeOwner(server, server->currentOwner);
    server->currentOwner = server->ownerStack[--server->ownerStackDepth];
    unlockServer(server); /* Release the matching public push */
}

void
unwindNodeOwners(UA_Server *server) {
    while(server->ownerStackDepth > server->ownerPopLimit)
        popNodeOwner(server);
}

UA_StatusCode
UA_Server_popNodeOwner(UA_Server *server) {
    lockServer(server);
    if(server->ownerStackDepth <= server->ownerPopLimit) {
        UA_LOG_WARNING(server->config.logging, UA_LOGCATEGORY_SERVER,
                       "Cannot pop node owner: no push in this scope");
        unlockServer(server);
        return UA_STATUSCODE_BADINVALIDSTATE;
    }
    popNodeOwner(server);
    unlockServer(server);
    return UA_STATUSCODE_GOOD;
}

const void *
UA_Server_getCurrentNodeOwner(UA_Server *server) {
    lockServer(server);
    const void *owner = nodeOwnerPointer(server, server->currentOwner);
    unlockServer(server);
    return owner;
}

static UA_StatusCode
registerOwner(UA_Server *server, UA_Driver *drv) {
    size_t i = findOwnerSlot(server, drv);
    if(i == UA_MAX_NODE_OWNERS)
        i = findOwnerSlot(server, NULL);
    if(i == UA_MAX_NODE_OWNERS) {
        UA_LOG_ERROR(server->config.logging, UA_LOGCATEGORY_SERVER,
                     "Cannot add the driver \"%S\". All %u driver owner slots are in use "
                     "(UA_MAX_NODE_OWNERS=%u)", drv->name,
                     (unsigned)(UA_MAX_NODE_OWNERS - UA_NODEOWNER_FIRSTDRIVER),
                     (unsigned)UA_MAX_NODE_OWNERS);
        return UA_STATUSCODE_BADRESOURCEUNAVAILABLE;
    }
    server->nodeOwners[i].owner = drv;
    server->nodeOwners[i].registered = true;
    retainNodeOwner(server, (UA_Byte)i);
    return UA_STATUSCODE_GOOD;
}

static UA_StatusCode
detachDriver(UA_Server *server, UA_Driver *drv, UA_Boolean freeDriver) {
    /* A start callback may have registered other drivers or detached itself. */
    UA_Driver **link = &server->drivers;
    while(*link && *link != drv)
        link = &(*link)->next;
    if(!*link)
        return UA_STATUSCODE_BADNOTFOUND;

    UA_Byte index;
    UA_StatusCode res = getDriverOwnerIndex(server, drv, &index);
    if(res != UA_STATUSCODE_GOOD)
        return res;

    *link = drv->next;
    server->nodeOwners[index].registered = false;
    if(freeDriver) {
        /* Keep the owner slot until the driver has cleaned up its nodes. */
        UA_SESSION_CALLBACK(server, res = drv->free(drv));
        if(res != UA_STATUSCODE_GOOD) {
            server->nodeOwners[index].registered = true;
            drv->next = server->drivers;
            server->drivers = drv;
            return res;
        }
    }
    releaseNodeOwner(server, index);
    return UA_STATUSCODE_GOOD;
}

static UA_StatusCode
addDriver(UA_Server *server, UA_Driver *drv) {
    UA_LOCK_ASSERT(&server->serviceMutex);

    if(!drv) {
        UA_LOG_ERROR(server->config.logging, UA_LOGCATEGORY_SERVER,
                     "Cannot register a NULL driver");
        return UA_STATUSCODE_BADINTERNALERROR;
    }

    /* Generic drivers may have multiple instances; other types are singletons.
     * Never link an instance twice, which would create a cycle in the list. */
    for(UA_Driver *registered = server->drivers; registered;
        registered = registered->next) {
        if(registered == drv) {
            UA_LOG_ERROR(server->config.logging, UA_LOGCATEGORY_SERVER,
                         "Cannot add the driver \"%S\". It is already registered", drv->name);
            return UA_STATUSCODE_BADALREADYEXISTS;
        }
        if(drv->driverType == UA_DRIVERTYPE_GENERIC ||
           registered->driverType != drv->driverType)
            continue;
        UA_LOG_ERROR(server->config.logging, UA_LOGCATEGORY_SERVER,
                     "Cannot add the driver \"%S\". A driver of the same "
                     "type is already configured", drv->name);
        return UA_STATUSCODE_BADALREADYEXISTS;
    }

    /* If undefined, set the backpointer to the current server */
    if(!drv->server)
        drv->server = server;

    /* Check that the driver is not configured for a different server */
    if(drv->server != server) {
        UA_LOG_ERROR(server->config.logging, UA_LOGCATEGORY_SERVER,
                     "Cannot add the driver \"%S\". "
                     "It is configured for a different server",
                     drv->name);
        return UA_STATUSCODE_BADINTERNALERROR;
    }

    UA_StatusCode res = registerOwner(server, drv);
    if(res != UA_STATUSCODE_GOOD)
        return res;

    /* Add to the linked list */
    drv->next = server->drivers;
    server->drivers = drv;

    /* Start the component if the server is started */
    if(server->state == UA_LIFECYCLESTATE_STARTED && drv->start) {
        UA_SESSION_CALLBACK(server, res = drv->start(drv));
        if(res != UA_STATUSCODE_GOOD) {
            UA_LOG_ERROR(server->config.logging, UA_LOGCATEGORY_SERVER,
                         "Cannot add the driver \"%S\". Its start callback returned %s (0x%08x)",
                         drv->name, UA_StatusCode_name(res), (unsigned)res);
            /* Keep the server backpointer for cleanup after partial startup. */
            UA_StatusCode detached = detachDriver(server, drv, false);
            if(detached == UA_STATUSCODE_GOOD || detached == UA_STATUSCODE_BADNOTFOUND)
                drv->next = NULL;
            return res;
        }
    }

    return UA_STATUSCODE_GOOD;
}

/* The server owns its freshly allocated built-ins even if registration fails. */
static UA_StatusCode
addBuiltInDriver(UA_Server *server, UA_Driver **field) {
    UA_StatusCode res = addDriver(server, *field);
    if(res != UA_STATUSCODE_GOOD && *field) {
        (*field)->free(*field);
        *field = NULL;
    }
    return res;
}

UA_StatusCode
UA_Server_addDriver(UA_Server *server, UA_Driver *drv) {
    lockServer(server);
    UA_StatusCode res = addDriver(server, drv);
    unlockServer(server);
    return res;
}

UA_StatusCode
UA_Server_removeDriver(UA_Server *server, UA_Driver *drv) {
    lockServer(server);

    if(drv->state != UA_LIFECYCLESTATE_STOPPED) {
        UA_LOG_ERROR(server->config.logging, UA_LOGCATEGORY_SERVER,
                     "Cannot remove the driver \"%S\". "
                     "It is not fully stopped.", drv->name);
        unlockServer(server);
        return UA_STATUSCODE_BADINTERNALERROR;
    }

    UA_StatusCode res = detachDriver(server, drv, false);
    unlockServer(server);
    return res;
}

UA_Driver *
UA_Server_getDrivers(UA_Server *server) {
    return server->drivers;
}

static void
stopDrivers(UA_Server *server) {
    for(UA_Driver *drv = server->drivers; drv; drv = drv->next) {
        UA_SESSION_CALLBACK(server, drv->stop(drv));
    }
}

static UA_Boolean
driversStopped(UA_Server *server) {
    /* Check if there are remaining drivers that did not fully stop */
    for(UA_Driver *drv = server->drivers; drv; drv = drv->next) {
        if(drv->state != UA_LIFECYCLESTATE_STOPPED)
            return false;
    }
    return true;
}

static UA_Boolean
testStoppedCondition(UA_Server *server) {
    return server->sessionCount == 0 && server->sessionCleanupPending == 0 &&
        driversStopped(server);
}

/* Check completion without iterating the EventLoop. The caller holds the
 * server lock. */
static void
finishShutdown(UA_Server *server) {
    UA_LOCK_ASSERT(&server->serviceMutex);
    if(!testStoppedCondition(server))
        return;

    /* Only stop the EventLoop if it is coupled to the server lifecycle. */
    if(!server->config.externalEventLoop) {
        UA_EventLoop *el = server->config.eventLoop;
        if(el->state == UA_EVENTLOOPSTATE_STARTED)
            el->stop(el);
        if(el->state != UA_EVENTLOOPSTATE_STOPPED &&
           el->state != UA_EVENTLOOPSTATE_FRESH)
            return;
    }
    setServerLifecycleState(server, UA_LIFECYCLESTATE_STOPPED);
}

/* Initiate shutdown, including after a failed startup. */
static void
stopServer(UA_Server *server) {
    UA_LOCK_ASSERT(&server->serviceMutex);

    /* Set to stopping and notify the application */
    setServerLifecycleState(server, UA_LIFECYCLESTATE_STOPPING);

    /* Stop the regular housekeeping tasks */
    if(server->houseKeepingCallbackId != 0) {
        removeCallback(server, server->houseKeepingCallbackId);
        server->houseKeepingCallbackId = 0;
    }

    stopDrivers(server);

    /* No new Sessions can be created after entering STOPPING. Close the
     * remaining Sessions now so their delayed cleanup can run before the
     * EventLoop stops. */
    session_list_entry *entry;
    while((entry = LIST_FIRST(&server->sessions)))
        UA_Session_remove(server, &entry->session, UA_SHUTDOWNREASON_CLOSE);
}

/********************/
/* Server Lifecycle */
/********************/

/* The server needs to be stopped before it can be deleted */
UA_StatusCode
UA_Server_delete(UA_Server *server) {
    if(!server)
        return UA_STATUSCODE_BADINTERNALERROR;

    lockServer(server);
    if(server->sessionPopLimit || server->sessionStackDepth > 0 || server->ownerStackDepth > 0) {
        UA_LOG_WARNING(server->config.logging, UA_LOGCATEGORY_SERVER,
                       "Cannot delete the server inside a session or owner scope");
        unlockServer(server);
        return UA_STATUSCODE_BADINVALIDSTATE;
    }
    if(server->state != UA_LIFECYCLESTATE_STOPPED ||
       server->sessionCleanupPending != 0 || !driversStopped(server)) {
        UA_LOG_ERROR(server->config.logging, UA_LOGCATEGORY_SERVER,
                     "The server must be fully stopped before it can be deleted");
        unlockServer(server);
        return UA_STATUSCODE_BADINTERNALERROR;
    }
    /* Prevent reentrant lifecycle calls and new operation storage during
     * teardown. The driver list still owns the drained async manager. */
    server->state = UA_LIFECYCLESTATE_STOPPING;
    server->asyncManager.driver.server = NULL;

    /* Finish cleanup of sessions created before startup without scheduling
     * callbacks on an EventLoop that can outlive the server. */
    session_list_entry *entry;
    while((entry = LIST_FIRST(&server->sessions)))
        UA_Session_remove(server, &entry->session, UA_SHUTDOWNREASON_CLOSE);
#ifdef UA_ENABLE_SUBSCRIPTIONS
    /* Remove subscriptions without a session */
    UA_Subscription *sub, *sub_tmp;
    LIST_FOREACH_SAFE(sub, &server->subscriptions, serverListEntry, sub_tmp) {
        UA_Subscription_delete(server, sub, true);
    }

#endif

    /* Drivers can still access the address space and admin session during free. */
    while(server->drivers) {
        UA_assert(server->drivers->state == UA_LIFECYCLESTATE_STOPPED);
        UA_StatusCode res = detachDriver(server, server->drivers, true);
        if(res != UA_STATUSCODE_GOOD) {
            server->state = UA_LIFECYCLESTATE_STOPPED;
            unlockServer(server);
            return res;
        }
    }

    UA_Array_delete(server->namespaces, server->namespacesSize, &UA_TYPES[UA_TYPES_STRING]);

#ifdef UA_ENABLE_SUBSCRIPTIONS_EVENTS
    UA_assert(server->modelChangeDepth == 0);
    UA_ModelChangeAccumulator_clear(&server->modelChanges);
#endif

    /* Clean up the Admin Session */
    UA_Session_clear(&server->adminSession, server);
#ifdef UA_ENABLE_SUBSCRIPTIONS
    server->adminSubscription = NULL;
    UA_assert(server->monitoredItemsSize == 0);
    UA_assert(server->subscriptionsSize == 0);
#endif

    UA_assert(TAILQ_EMPTY(&server->channels));

    unlockServer(server); /* The timer has its own mutex */

    /* Clean up internal RBAC state (before config clear) */
#ifdef UA_ENABLE_RBAC
    UA_Server_cleanupRBAC(server);
#endif

    /* Clean up Discovery entries  */
    /* Remove registered servers. Don't notify the application here */
    RegisteredServerRecord *rs, *rs_tmp;
    LIST_FOREACH_SAFE(rs, &server->registeredServers, pointers, rs_tmp) {
        LIST_REMOVE(rs, pointers);
        UA_RegisteredServer_clear(&rs->registeredServer);
        UA_String_clear(&rs->mdnsServerName);
        UA_free(rs);
    }
    server->registeredServersSize = 0;

    /* Remove ServersOnNetwork */
    UA_Array_delete(server->serversOnNetwork,
                    server->serversOnNetworkSize,
                    &UA_TYPES[UA_TYPES_SERVERONNETWORK]);
    server->serversOnNetwork = NULL;
    server->serversOnNetworkSize = 0;

    /* Clean up the config */
    UA_ServerConfig_clear(&server->config);

#if UA_MULTITHREADING >= 100
    UA_LOCK_DESTROY(&server->serviceMutex);
#endif

    /* Clean up the custom datatypes */
    if(server->customTypes_internal != NULL) {
        for(size_t i = 0; i < server->customTypes_internalSize; i++) {
            UA_DataTypeArray *curr = &server->customTypes_internal[i];
            for(size_t j = 0; j < curr->typesSize; j++)
                UA_DataType_clear((UA_DataType*)(uintptr_t)&curr->types[j]);
            UA_free((void*)(uintptr_t)curr->types);
        }
        UA_free(server->customTypes_internal);
    }

    /* Delete the server itself and return */
    UA_free(server);
    return UA_STATUSCODE_GOOD;
}

/* Regular house-keeping tasks. Removing unused and timed-out channels and
 * sessions. */
static void
serverHouseKeeping(UA_Server *server, void *_) {
    lockServer(server);
    UA_EventLoop *el = server->config.eventLoop;
    cleanupSessions(server, el->dateTime_nowMonotonic(el));
    cleanupRegisteredServers(server);
    unlockServer(server);
}

/********************/
/* Server Lifecycle */
/********************/

static
UA_INLINE
UA_Boolean UA_Server_NodestoreIsConfigured(UA_Server *server) {
    return (server->config.nodestore && server->config.nodestore->getNode);
}

static UA_Server *
UA_Server_init(UA_Server *server) {
    UA_StatusCode res = UA_STATUSCODE_GOOD;
    UA_CHECK_FATAL(UA_Server_NodestoreIsConfigured(server), goto cleanup,
                   server->config.logging, UA_LOGCATEGORY_SERVER,
                   "No Nodestore configured in the server");

    /* Init start time to zero, the actual start time will be sampled in
     * UA_Server_run_startup() */
    server->startTime = 0;

    /* Set a seed for non-cyptographic randomness */
#ifndef UA_ENABLE_DETERMINISTIC_RNG
    UA_random_seed((UA_UInt64)UA_DateTime_now());
#endif

    UA_LOCK_INIT(&server->serviceMutex);
    lockServer(server);

    /* Initialize the adminSession */
    UA_Session_init(&server->adminSession);
    server->adminSession.state = UA_SESSIONSTATE_ACTIVATED;
    server->adminSession.sessionId.identifierType = UA_NODEIDTYPE_GUID;
    server->adminSession.sessionId.identifier.guid.data1 = 1;
    server->adminSession.validTill = UA_INT64_MAX;
    server->adminSession.sessionName = UA_STRING_ALLOC("Administrator");

#ifdef UA_ENABLE_SUBSCRIPTIONS_EVENTS
    UA_ModelChangeAccumulator_init(&server->modelChanges);
    server->modelChangeSuppressionDepth = 1;
#endif

#ifdef UA_ENABLE_SUBSCRIPTIONS
    /* Initialize the adminSubscription */
    server->adminSubscription = UA_Subscription_new();
    UA_CHECK_MEM(server->adminSubscription, goto cleanup);
    UA_Session_attachSubscription(&server->adminSession, server->adminSubscription);
#endif

    /* Create Namespaces 0 and 1
     * Ns1 will be filled later with the uri from the app description */
    server->namespaces = (UA_String *)UA_Array_new(2, &UA_TYPES[UA_TYPES_STRING]);
    UA_CHECK_MEM(server->namespaces, goto cleanup);

    server->namespaces[0] = UA_STRING_ALLOC("http://opcfoundation.org/UA/");
    server->namespaces[1] = UA_STRING_NULL;
    server->namespacesSize = 2;

    /* Initialize Session Management */
    LIST_INIT(&server->sessions);
    ZIP_INIT(&server->sessionsById);
    ZIP_INIT(&server->sessionsByToken);
    server->sessionCount = 0;

    /* Initialize SecureChannel */
    TAILQ_INIT(&server->channels);
    /* TODO: use an ID that is likely to be unique after a restart */
    server->nextChannelId = STARTCHANNELID;
    server->lastTokenId = STARTTOKENID;

    UA_AsyncManager_init(&server->asyncManager, server);
    res = addDriver(server, &server->asyncManager.driver);
    UA_CHECK_STATUS(res, goto cleanup);

    /* Initialize namespace 0 */
#if defined(UA_GENERATED_NAMESPACE_ZERO) || defined(UA_NAMESPACE_ZERO_MINIMAL)
    /* Generate NS0 nodes at runtime or create the minimal NS0 */
    UA_WITH_NODEOWNER(server, UA_NODEOWNER_SERVER, res = initNS0(server));
#else
    /* NONE configuration: NS0 pre-loaded by external nodestore (e.g., ROM).
     * Only connect data sources for dynamic values like ServerTime, ServerStatus, etc. */
    UA_WITH_NODEOWNER(server, UA_NODEOWNER_SERVER, res = initNS0_dataSources(server));
#endif
    UA_CHECK_STATUS(res, goto cleanup);

#ifdef UA_ENABLE_NODESET_INJECTOR
    res = UA_Server_injectNodesets(server);
    UA_CHECK_STATUS(res, goto cleanup);
#endif

    res = writeNs0ServerProfileArray(server, false);
    UA_CHECK_STATUS(res, goto cleanup);

#ifdef UA_ENABLE_RBAC
    UA_WITH_NODEOWNER(server, UA_NODEOWNER_SERVER, res = initNS0RBAC(server));
    UA_CHECK_STATUS(res, goto cleanup);

    /* Initialize RBAC: copy config presets into internal array */
    res = UA_Server_initRBAC(server);
    UA_CHECK_STATUS(res, goto cleanup);
#endif

    /* Initialize the binary protocol support */
    server->binaryDriver = UA_BinaryProtocolManager_new();
    res = addBuiltInDriver(server, &server->binaryDriver);
    UA_CHECK_STATUS(res, goto cleanup);

    /* Initialize OPC UA Binary over WebSockets */
    server->webSocketDriver = UA_WebSocketProtocolManager_new();
    res = addBuiltInDriver(server, &server->webSocketDriver);
    UA_CHECK_STATUS(res, goto cleanup);

    server->httpDriver = UA_HttpProtocolManager_new();
    res = addBuiltInDriver(server, &server->httpDriver);
    UA_CHECK_STATUS(res, goto cleanup);

    /* Initialize the reverse connect binary protocol support */
    server->reverseBinaryDriver = UA_ReverseBinaryProtocolManager_new();
    res = addBuiltInDriver(server, &server->reverseBinaryDriver);
    UA_CHECK_STATUS(res, goto cleanup);

    /* Initialized Discovery */
    server->discoveryDriver = UA_DiscoveryManager_new();
    res = addBuiltInDriver(server, &server->discoveryDriver);
    UA_CHECK_STATUS(res, goto cleanup);

    UA_EventLoop *el = server->config.eventLoop;
    server->lastCounterResetTime = el->dateTime_now(el);
    server->serversOnNetworkRecordCounter = 1;
    server->serversOnNetworkSize = 0;
    server->serversOnNetwork = NULL;

    /* Initialize PubSub */
#ifdef UA_ENABLE_PUBSUB
    if(server->config.pubsubEnabled) {
        server->pubSubDriver = UA_PubSubManager_new(server);
        res = addBuiltInDriver(server, &server->pubSubDriver);
        UA_CHECK_STATUS(res, goto cleanup);
#ifdef UA_ENABLE_PUBSUB_INFORMATIONMODEL
        UA_Byte index;
        res = getDriverOwnerIndex(server, server->pubSubDriver, &index);
        UA_CHECK_STATUS(res, goto cleanup);
        UA_WITH_NODEOWNER(server, index, initPubSubNS0(server));
#endif
    }
#endif

    /* For all custom datatypes, check if they are represented in the
     * information model. If not, add them. */
#ifdef UA_ENABLE_TYPEDESCRIPTION
    for(const UA_DataTypeArray *custom = server->config.customDataTypes;
        custom != NULL; custom = custom->next) {
        for(size_t i = 0; i < custom->typesSize; i++) {
            const UA_DataType *type = &custom->types[i];
            if(type->typeKind != UA_DATATYPEKIND_STRUCTURE &&
               type->typeKind != UA_DATATYPEKIND_OPTSTRUCT &&
               type->typeKind != UA_DATATYPEKIND_UNION)
                continue;
            const UA_Node *node =
                UA_NODESTORE_GET_SELECTIVE(server, &type->typeId, 0,
                                           UA_REFERENCETYPESET_NONE,
                                           UA_BROWSEDIRECTION_INVALID);
            if(node) {
                UA_NODESTORE_RELEASE(server, node);
                continue;
            }

            UA_QualifiedName dataTypeBrowseName =
                {type->typeId.namespaceIndex, UA_STRING((char*)(uintptr_t)type->typeName)};
            UA_DataTypeAttributes dta = UA_DataTypeAttributes_default;
            dta.displayName.text = UA_STRING((char*)(uintptr_t)type->typeName);
            UA_WITH_NODEOWNER(server, UA_NODEOWNER_SERVER,
                res = addNode(server, UA_NODECLASS_DATATYPE, type->typeId, UA_NS0ID(STRUCTURE),
                              UA_NS0ID(HASSUBTYPE), dataTypeBrowseName, UA_NODEID_NULL,
                              &dta, &UA_TYPES[UA_TYPES_DATATYPEATTRIBUTES], NULL, NULL));
            if(res != UA_STATUSCODE_GOOD) {
                UA_LOG_WARNING(server->config.logging, UA_LOGCATEGORY_SERVER,
                               "Could not add DataTypeNode for %s (%N)",
                               type->typeName, type->typeId);
            }
        }
    }
#endif

    unlockServer(server);
    return server;

 cleanup:
    unlockServer(server);
    UA_Server_delete(server);
    return NULL;
}

UA_Server *
UA_Server_newWithConfig(UA_ServerConfig *config) {
    UA_CHECK_MEM(config, return NULL);

    UA_CHECK_LOG(config->eventLoop != NULL, return NULL, ERROR,
                 config->logging, UA_LOGCATEGORY_SERVER, "No EventLoop configured");

    UA_Server *server = (UA_Server *)UA_calloc(1, sizeof(UA_Server));
    UA_CHECK_MEM(server, UA_ServerConfig_clear(config); return NULL);

    server->sessionStack[0] = &server->adminSession;
    UA_Session_init(&server->nullSession);
    server->nodeOwners[UA_NODEOWNER_SERVER].owner = server;
    server->nodeOwners[UA_NODEOWNER_SERVER].registered = true;
    server->nodeOwners[UA_NODEOWNER_APPLICATION].registered = true;
    server->currentOwner = UA_NODEOWNER_APPLICATION;
    server->config = *config;
    server->maxRegisteredServers = 1000;

    /* If not defined, set logging to what the server has */
    if(!server->config.secureChannelPKI.logging)
        server->config.secureChannelPKI.logging = server->config.logging;
    if(!server->config.sessionPKI.logging)
        server->config.sessionPKI.logging = server->config.logging;

    /* Reset the old config */
    memset(config, 0, sizeof(UA_ServerConfig));
    return UA_Server_init(server);
}

/* Returns if the server should be shut down immediately */
static UA_Boolean
setServerShutdown(UA_Server *server) {
    if(server->endTime != 0)
        return false;
    if(server->config.shutdownDelay == 0)
        return true;

    UA_LOG_WARNING(server->config.logging, UA_LOGCATEGORY_SERVER,
                   "Shutting down the server with a delay of %i ms",
                   (int)server->config.shutdownDelay);

    UA_EventLoop *el = server->config.eventLoop;
    server->endTime = el->dateTime_now(el) +
        (UA_DateTime)(server->config.shutdownDelay * UA_DATETIME_MSEC);

    /* Call the application notification callbacks */
    UA_ApplicationNotificationType nt = UA_APPLICATIONNOTIFICATIONTYPE_LIFECYCLE_SHUTDOWN;
    notifyApplication(server, nt, UA_KEYVALUEMAP_NULL);

    return false;
}

/*******************/
/* Timed Callbacks */
/*******************/

UA_StatusCode
UA_Server_addTimedCallback(UA_Server *server, UA_ServerCallback callback,
                           void *data, UA_DateTime date, UA_UInt64 *callbackId) {
    lockServer(server);
    UA_EventLoop *el = server->config.eventLoop;
    UA_StatusCode retval = el->addTimer(el, (UA_Callback)callback, server, data,
                                        0.0, &date, UA_TIMERPOLICY_ONCE, callbackId);
    unlockServer(server);
    return retval;
}

UA_StatusCode
addRepeatedCallback(UA_Server *server, UA_ServerCallback callback,
                    void *data, UA_Double interval_ms, UA_UInt64 *callbackId) {
    UA_LOCK_ASSERT(&server->serviceMutex);
    UA_EventLoop *el = server->config.eventLoop;
    return el->addTimer(el, (UA_Callback)callback, server, data, interval_ms, NULL,
                        UA_TIMERPOLICY_CURRENTTIME, callbackId);
}

UA_StatusCode
UA_Server_addRepeatedCallback(UA_Server *server, UA_ServerCallback callback,
                              void *data, UA_Double interval_ms,
                              UA_UInt64 *callbackId) {
    lockServer(server);
    UA_StatusCode res = addRepeatedCallback(server, callback, data, interval_ms, callbackId);
    unlockServer(server);
    return res;
}

UA_StatusCode
changeRepeatedCallbackInterval(UA_Server *server, UA_UInt64 callbackId,
                               UA_Double interval_ms) {
    UA_LOCK_ASSERT(&server->serviceMutex);
    UA_EventLoop *el = server->config.eventLoop;
    return el->modifyTimer(el, callbackId, interval_ms, NULL, UA_TIMERPOLICY_CURRENTTIME);
}

UA_StatusCode
UA_Server_changeRepeatedCallbackInterval(UA_Server *server, UA_UInt64 callbackId,
                                         UA_Double interval_ms) {
    lockServer(server);
    UA_StatusCode retval = changeRepeatedCallbackInterval(server, callbackId, interval_ms);
    unlockServer(server);
    return retval;
}

void
removeCallback(UA_Server *server, UA_UInt64 callbackId) {
    UA_LOCK_ASSERT(&server->serviceMutex);
    UA_EventLoop *el = server->config.eventLoop;
    el->removeTimer(el, callbackId);
}

void
UA_Server_removeCallback(UA_Server *server, UA_UInt64 callbackId) {
    lockServer(server);
    removeCallback(server, callbackId);
    unlockServer(server);
}

/* When the trustlist changes, re-check the certificates of all
 * SecureChannels */
static void
secureChannel_delayedCloseTrustList(void *application, void *context) {
    UA_DelayedCallback *dc = (UA_DelayedCallback*)context;
    UA_Server *server = (UA_Server*)application;

    lockServer(server);
    UA_CertificateGroup *certGroup = &server->config.secureChannelPKI;
    UA_SecureChannel *channel, *next;
    TAILQ_FOREACH_SAFE(channel, &server->channels, serverEntry, next) {
        if(channel->state != UA_SECURECHANNELSTATE_OPEN ||
           !channel->securityPolicy || channel->remoteCertificate.length == 0)
            continue;
        UA_StatusCode res =
            validateCertificate(server, certGroup, channel->securityPolicy,
                                channel, channel->sessions,
                                "RenewTrustList", NULL, channel->remoteCertificate);
        if(res != UA_STATUSCODE_GOOD)
            shutdownSecureChannel(server, channel, UA_SHUTDOWNREASON_CLOSE);
    }
    unlockServer(server);
    UA_free(dc);
}

static UA_CertificateGroup*
getCertificateGroup(UA_Server *server, const UA_NodeId certificateGroupId) {
    UA_NodeId defaultApplicationGroup =
        UA_NODEID_NUMERIC(0, UA_NS0ID_SERVERCONFIGURATION_CERTIFICATEGROUPS_DEFAULTAPPLICATIONGROUP);
    UA_NodeId defaultUserTokenGroup =
        UA_NODEID_NUMERIC(0, UA_NS0ID_SERVERCONFIGURATION_CERTIFICATEGROUPS_DEFAULTUSERTOKENGROUP);
    if(UA_NodeId_equal(&certificateGroupId, &defaultApplicationGroup)) {
        return &server->config.secureChannelPKI;
    }
    if(UA_NodeId_equal(&certificateGroupId, &defaultUserTokenGroup)) {
        return &server->config.sessionPKI;
    }
    return NULL;
}

UA_StatusCode
UA_Server_addCertificates(UA_Server *server,
                          const UA_NodeId certificateGroupId,
                          UA_ByteString *certificates,
                          size_t certificatesSize,
                          UA_ByteString *crls,
                          size_t crlsSize,
                          const UA_Boolean isTrusted,
                          const UA_Boolean appendCertificates) {
    UA_CertificateGroup *certGroup = getCertificateGroup(server, certificateGroupId);
    if(!certGroup)
        return UA_STATUSCODE_BADINVALIDARGUMENT;
    /* E.g. UA_CertificateGroup_AcceptAll has no TrustList */
    if(appendCertificates ? !certGroup->addToTrustList : !certGroup->setTrustList)
        return UA_STATUSCODE_BADNOTSUPPORTED;

    UA_TrustListDataType trustList;
    UA_TrustListDataType_init(&trustList);

    if(isTrusted) {
        trustList.specifiedLists = UA_TRUSTLISTMASKS_TRUSTEDCERTIFICATES | UA_TRUSTLISTMASKS_TRUSTEDCRLS;
        trustList.trustedCertificates = certificates;
        trustList.trustedCertificatesSize = certificatesSize;
        trustList.trustedCrls = crls;
        trustList.trustedCrlsSize = crlsSize;
    } else {
        trustList.specifiedLists = UA_TRUSTLISTMASKS_ISSUERCERTIFICATES | UA_TRUSTLISTMASKS_ISSUERCRLS;
        trustList.issuerCertificates = certificates;
        trustList.issuerCertificatesSize = certificatesSize;
        trustList.issuerCrls = crls;
        trustList.issuerCrlsSize = crlsSize;
    }

    /* When adding certificate files to the TrustList,
     * it is not necessary to check the trust status of the existing SecureChannels. */
    if(appendCertificates)
        return certGroup->addToTrustList(certGroup, &trustList);

    UA_StatusCode retval = certGroup->setTrustList(certGroup, &trustList);
    if(retval != UA_STATUSCODE_GOOD)
        return retval;

    UA_DelayedCallback *dc = (UA_DelayedCallback*)UA_calloc(1, sizeof(UA_DelayedCallback));
    if(!dc)
        return UA_STATUSCODE_BADOUTOFMEMORY;

    dc->callback = secureChannel_delayedCloseTrustList;
    dc->application = server;
    dc->context = dc;

    UA_EventLoop *el = server->config.eventLoop;
    el->addDelayedCallback(el, dc);

    return UA_STATUSCODE_GOOD;
}

UA_StatusCode
UA_Server_removeCertificates(UA_Server *server,
                             const UA_NodeId certificateGroupId,
                             UA_ByteString *certificates,
                             size_t certificatesSize,
                             const UA_Boolean isTrusted) {
    UA_CertificateGroup *certGroup = getCertificateGroup(server, certificateGroupId);
    if(!certGroup)
        return UA_STATUSCODE_BADINVALIDARGUMENT;
    /* E.g. UA_CertificateGroup_AcceptAll has no TrustList */
    if(!certGroup->getCertificateCrls || !certGroup->removeFromTrustList)
        return UA_STATUSCODE_BADNOTSUPPORTED;

    UA_ByteString *crls = NULL;
    size_t crlsSize = 0;
    UA_StatusCode retval = UA_STATUSCODE_GOOD;
    for(size_t i = 0; i < certificatesSize; i++) {
        retval = certGroup->getCertificateCrls(certGroup, &certificates[i], isTrusted, &crls, &crlsSize);
        /* Tolerate "Bad_NoMatch" to support removing CA certificates that do
         * not have an associated CRL. */
        if((retval != UA_STATUSCODE_GOOD) && (retval != UA_STATUSCODE_BADNOMATCH)) {
            UA_Array_delete(crls, crlsSize, &UA_TYPES[UA_TYPES_BYTESTRING]);
            return retval;
        }
    }

    UA_TrustListDataType trustList;
    UA_TrustListDataType_init(&trustList);
    if(isTrusted) {
        trustList.specifiedLists = UA_TRUSTLISTMASKS_TRUSTEDCERTIFICATES | UA_TRUSTLISTMASKS_TRUSTEDCRLS;
        trustList.trustedCertificates = certificates;
        trustList.trustedCertificatesSize = certificatesSize;
        trustList.trustedCrls = crls;
        trustList.trustedCrlsSize = crlsSize;
    } else {
        trustList.specifiedLists = UA_TRUSTLISTMASKS_ISSUERCERTIFICATES | UA_TRUSTLISTMASKS_ISSUERCRLS;
        trustList.issuerCertificates = certificates;
        trustList.issuerCertificatesSize = certificatesSize;
        trustList.issuerCrls = crls;
        trustList.issuerCrlsSize = crlsSize;
    }

    retval = certGroup->removeFromTrustList(certGroup, &trustList);
    UA_Array_delete(crls, crlsSize, &UA_TYPES[UA_TYPES_BYTESTRING]);
    if(retval != UA_STATUSCODE_GOOD)
        return retval;

    UA_DelayedCallback *dc = (UA_DelayedCallback*)UA_calloc(1, sizeof(UA_DelayedCallback));
    if(!dc)
        return UA_STATUSCODE_BADOUTOFMEMORY;

    dc->callback = secureChannel_delayedCloseTrustList;
    dc->application = server;
    dc->context = dc;

    UA_EventLoop *el = server->config.eventLoop;
    el->addDelayedCallback(el, dc);

    return UA_STATUSCODE_GOOD;
}

/***************************/
/* Server lookup functions */
/***************************/

UA_SecurityPolicy *
getSecurityPolicyByUri(const UA_Server *server, const UA_String *securityPolicyUri) {
    for(size_t i = 0; i < server->config.securityPoliciesSize; i++) {
        UA_SecurityPolicy *sp = &server->config.securityPolicies[i];
        if(UA_String_equal(securityPolicyUri, &sp->policyUri))
            return sp;
    }
    return NULL;
}

UA_SecurityPolicy *
getSecurityPolicyByPostfix(const UA_Server *server, const UA_String uriPostfix) {
    for(size_t i = 0; i < server->config.securityPoliciesSize; i++) {
        UA_SecurityPolicy *sp = &server->config.securityPolicies[i];
        UA_String spPostfix = securityPolicyUriPostfix(sp->policyUri);
        if(UA_String_equal(&uriPostfix, &spPostfix))
            return sp;
    }
    return NULL;
}

/* The local ApplicationUri has to match the certificates of the
 * SecurityPolicies */
static void
verifyServerApplicationUri(const UA_Server *server) {
#if UA_LOGLEVEL <= 400
    const UA_ServerConfig *sc = &server->config;
    for(size_t i = 0; i < sc->securityPoliciesSize; i++) {
        UA_SecurityPolicy *sp = &sc->securityPolicies[i];
        if(sp->policyType == UA_SECURITYPOLICYTYPE_NONE &&
           sp->localCertificate.length == 0)
            continue;
        UA_StatusCode retval =
            UA_CertificateUtils_verifyApplicationUri(&sp->localCertificate,
                                &sc->applicationDescription.applicationUri);
        if(retval != UA_STATUSCODE_GOOD) {
            UA_LOG_WARNING(sc->logging, UA_LOGCATEGORY_SERVER,
                           "The ApplicationUri %S in the server's ApplicationDescription "
                           "does not match the URI specified in the certificate "
                           "for the SecurityPolicy %S",
                           server->config.applicationDescription.applicationUri,
                           sp->policyUri);
        }
    }
#endif
}

#if defined(UA_ENABLE_ENCRYPTION) && UA_LOGLEVEL <= 400
static UA_Boolean
offersX509Token(const UA_ServerConfig *sc) {
    for(size_t i = 0; i < sc->accessControl.userTokenPoliciesSize; i++) {
        if(sc->accessControl.userTokenPolicies[i].tokenType ==
           UA_USERTOKENTYPE_CERTIFICATE)
            return true;
    }
    for(size_t i = 0; i < sc->endpointsSize; i++) {
        const UA_EndpointDescription *ed = &sc->endpoints[i];
        for(size_t j = 0; j < ed->userIdentityTokensSize; j++) {
            if(ed->userIdentityTokens[j].tokenType ==
               UA_USERTOKENTYPE_CERTIFICATE)
                return true;
        }
    }
    return false;
}
#endif

/* A PKI without verifyCertificate accepts all certificates, as in the default
 * configuration. Warn at startup if it is used with a SecurityPolicy other
 * than #None. The Session PKI only verifies x509 user tokens. */
static void
warnAcceptAllPKI(const UA_Server *server) {
#if defined(UA_ENABLE_ENCRYPTION) && UA_LOGLEVEL <= 400
    const UA_ServerConfig *sc = &server->config;
    size_t i = 0;
    for(; i < sc->securityPoliciesSize; i++) {
        if(sc->securityPolicies[i].policyType != UA_SECURITYPOLICYTYPE_NONE)
            break;
    }
    if(i == sc->securityPoliciesSize)
        return;
    if(!sc->secureChannelPKI.verifyCertificate)
        UA_LOG_WARNING(sc->logging, UA_LOGCATEGORY_SERVER,
                       "The SecureChannel PKI accepts all certificates. "
                       "Configure a trust list for production use.");
    if(!sc->sessionPKI.verifyCertificate && offersX509Token(sc))
        UA_LOG_WARNING(sc->logging, UA_LOGCATEGORY_SERVER,
                       "The Session PKI accepts all certificates. "
                       "Configure a trust list for production use.");
#endif
}

UA_ServerStatistics
UA_Server_getStatistics(UA_Server *server) {
    UA_ServerStatistics stat;
    lockServer(server);
    stat.scs = server->secureChannelStatistics;
    UA_ServerDiagnosticsSummaryDataType *sds = &server->serverDiagnosticsSummary;
    stat.ss.currentSessionCount = server->activeSessionCount;
    stat.ss.cumulatedSessionCount = sds->cumulatedSessionCount;
    stat.ss.securityRejectedSessionCount = sds->securityRejectedSessionCount;
    stat.ss.rejectedSessionCount = sds->rejectedSessionCount;
    stat.ss.sessionTimeoutCount = sds->sessionTimeoutCount;
    stat.ss.sessionAbortCount = sds->sessionAbortCount;
    unlockServer(server);
    return stat;
}

/********************/
/* Main Server Loop */
/********************/

#define UA_MAXTIMEOUT 500 /* Max timeout in ms between main-loop iterations */

void
setServerLifecycleState(UA_Server *server, UA_LifecycleState state) {
    UA_LOCK_ASSERT(&server->serviceMutex);

    /* Not state change, nothing to do */
    if(server->state == state)
        return;

    /* Refuse to mark STOPPED while the EventLoop is still draining */
    if(state == UA_LIFECYCLESTATE_STOPPED) {
        UA_EventLoop *el = server->config.eventLoop;
        if(el && el->state != UA_EVENTLOOPSTATE_STOPPED &&
           el->state != UA_EVENTLOOPSTATE_FRESH)
            return;
    }

    server->state = state; /* Apply the state change */

    /* Call the application notification callback */
    UA_ApplicationNotificationType nt = UA_APPLICATIONNOTIFICATIONTYPE_LIFECYCLE_STARTED;
    switch(state) {
    case UA_LIFECYCLESTATE_STOPPED: nt = UA_APPLICATIONNOTIFICATIONTYPE_LIFECYCLE_STOPPED; break;
    case UA_LIFECYCLESTATE_STOPPING: nt = UA_APPLICATIONNOTIFICATIONTYPE_LIFECYCLE_STOPPING; break;
    default: break;
    }
    notifyApplication(server, nt, UA_KEYVALUEMAP_NULL);

    /* Call the (legacy) notification callback */
    if(server->config.notifyLifecycleState)
        UA_SESSION_CALLBACK(server, server->config.notifyLifecycleState(server, state));
}

UA_LifecycleState
UA_Server_getLifecycleState(UA_Server *server) {
    return server->state;
}

/* The server can be reached if a transport has opened a server socket or if
 * reverse connects are registered. Disabled transports start without a
 * server socket. */
static UA_Boolean
isReachable(UA_Server *server) {
    const UA_BinaryProtocolManager *tcp =
        (const UA_BinaryProtocolManager*)server->binaryDriver;
    const UA_BinaryProtocolManager *ws =
        (const UA_BinaryProtocolManager*)server->webSocketDriver;
    return tcp->serverConnectionsSize > 0 || ws->serverConnectionsSize > 0 ||
        UA_HttpProtocolManager_isListening(server->httpDriver) ||
        UA_ReverseBinaryProtocolManager_hasReverseConnects(
            server->reverseBinaryDriver);
}

/* Start: Spin up the workers and the network layer and sample the server's
 *        start time.
 * Iterate: Process repeated callbacks and events in the network layer. This
 *          part can be driven from an external main-loop in an event-driven
 *          single-threaded architecture.
 * Stop: Stop workers, finish all callbacks, stop the network layer, clean up */

UA_StatusCode
UA_Server_run_startup(UA_Server *server) {
    if(server == NULL) {
        return UA_STATUSCODE_BADINVALIDARGUMENT;
    }
    /* Startup failure can drain drivers; never wait on our own dispatch frame. */
    if(server->asyncManager.activeDispatch != 0)
        return UA_STATUSCODE_BADINVALIDSTATE;
    UA_ServerConfig *config = &server->config;

    if(config->webSocketEnabled) {
        const UA_String wss = UA_STRING_STATIC("opc.wss://");
        const UA_String ws  = UA_STRING_STATIC("opc.ws://");
        UA_Boolean haveWebSocketUrl = false;
        UA_Boolean haveSecureUrl = false;
        UA_Boolean haveInsecureUrl = false;
        for(size_t i = 0; i < config->serverUrlsSize; i++) {
            const UA_String *url = &config->serverUrls[i];
            if(url->length >= wss.length &&
               memcmp(url->data, wss.data, wss.length) == 0) {
                haveWebSocketUrl = true;
                haveSecureUrl = true;
            } else if(url->length >= ws.length &&
                      memcmp(url->data, ws.data, ws.length) == 0) {
                haveWebSocketUrl = true;
                haveInsecureUrl = true;
            }
        }
        if(!haveWebSocketUrl) {
            UA_LOG_ERROR(config->logging, UA_LOGCATEGORY_SERVER,
                         "WebSocket transport is enabled but no opc.ws:// or "
                         "opc.wss:// ServerUrl is configured");
            return UA_STATUSCODE_BADCONFIGURATIONERROR;
        }

        /* Check that a "websocket" protocol-provider (ConnectionManager) is registered in the EventLoop */
        const UA_String websocket = UA_STRING_STATIC("websocket");
        if(!findConnectionManager(config->eventLoop, &websocket)) {
            UA_LOG_ERROR(config->logging, UA_LOGCATEGORY_SERVER,
                         "WebSocket transport is enabled (webSocketEnabled=true), "
                         "but no 'websocket' protocol-provider (ConnectionManager) was found in the EventLoop");
            return UA_STATUSCODE_BADCONFIGURATIONERROR;
        }

        /* Encryption mode checks */
        if(haveInsecureUrl) {
            if(!config->webSocketAllowUnencrypted) {
                UA_LOG_ERROR(config->logging, UA_LOGCATEGORY_SERVER,
                             "opc.ws:// (unencrypted WebSocket) is configured, but webSocketAllowUnencrypted is false. "
                             "Unencrypted WebSocket transport is non-standard and must be explicitly allowed.");
                return UA_STATUSCODE_BADCONFIGURATIONERROR;
            }
            UA_LOG_WARNING(config->logging, UA_LOGCATEGORY_SERVER,
                           "opc.ws:// (unencrypted WebSocket) is enabled. "
                           "Unencrypted WebSocket transport is non-standard and should only be used for testing/debugging!");
        }

        if(config->webSocketEncryptionMode == UA_WEBSOCKET_ENCRYPTION_REQUIRED && haveInsecureUrl) {
            UA_LOG_ERROR(config->logging, UA_LOGCATEGORY_SERVER,
                         "opc.ws:// URL configured but webSocketEncryptionMode is set to REQUIRED");
            return UA_STATUSCODE_BADCONFIGURATIONERROR;
        }
        if(config->webSocketEncryptionMode == UA_WEBSOCKET_ENCRYPTION_DISABLED && haveSecureUrl) {
            UA_LOG_ERROR(config->logging, UA_LOGCATEGORY_SERVER,
                         "opc.wss:// URL configured but webSocketEncryptionMode is set to DISABLED");
            return UA_STATUSCODE_BADCONFIGURATIONERROR;
        }

    }

    UA_StatusCode httpValidation =
        UA_HttpProtocolManager_validateConfig(server->httpDriver);
    if(httpValidation != UA_STATUSCODE_GOOD)
        return httpValidation;

#ifdef FUZZING_BUILD_MODE_UNSAFE_FOR_PRODUCTION
    /* Prominently warn user that fuzzing build is enabled. This will tamper
     * with authentication tokens and other important variables E.g. if fuzzing
     * is enabled, and two clients are connected, subscriptions do not work
     * properly, since the tokens will be overridden to allow easier fuzzing. */
    UA_LOG_FATAL(server->config.logging, UA_LOGCATEGORY_SERVER,
                 "Server was built with unsafe fuzzing mode. "
                 "This should only be used for specific fuzzing builds.");
#endif

    if(server->state != UA_LIFECYCLESTATE_STOPPED) {
        UA_LOG_WARNING(config->logging, UA_LOGCATEGORY_SERVER,
                       "The server has already been started");
        return UA_STATUSCODE_BADINTERNALERROR;
    }

    /* Check if UserIdentityTokens are defined */
    bool hasUserIdentityTokens = false;
    for(size_t i = 0; i < config->endpointsSize; i++) {
        if(config->endpoints[i].userIdentityTokensSize > 0) {
            hasUserIdentityTokens = true;
            break;
        }
    }
    if(config->accessControl.userTokenPoliciesSize == 0 && hasUserIdentityTokens == false) {
        UA_LOG_ERROR(config->logging, UA_LOGCATEGORY_SERVER,
                     "The server has no userIdentificationPolicies defined.");
        return UA_STATUSCODE_BADINTERNALERROR;
    }

    /* The services call these AccessControl callbacks without a NULL check */
    const UA_AccessControl *ac = &config->accessControl;
    if(!ac->activateSession || !ac->getUserRightsMask ||
       !ac->getUserAccessLevel || !ac->getUserExecutable ||
       !ac->getUserExecutableOnObject || !ac->allowBrowseNode) {
        UA_LOG_ERROR(config->logging, UA_LOGCATEGORY_SERVER,
                     "The AccessControl plugin lacks a mandatory callback");
        return UA_STATUSCODE_BADCONFIGURATIONERROR;
    }

    /* Apply configuration changes made after creation or while stopped.
     * Fail before starting the EventLoop or any transport. */
    lockServer(server);
    UA_StatusCode retVal = writeNs0ServerProfileArray(server, true);
    unlockServer(server);
    UA_CHECK_STATUS(retVal, return retVal);

    /* Start the EventLoop if not already started */
    UA_EventLoop *el = config->eventLoop;
    UA_CHECK_MEM_ERROR(el, return UA_STATUSCODE_BADINTERNALERROR,
                       config->logging, UA_LOGCATEGORY_SERVER,
                       "An EventLoop must be configured");

    if(el->state != UA_EVENTLOOPSTATE_STARTED) {
        retVal = el->start(el);
        UA_CHECK_STATUS(retVal, return retVal); /* Errors are logged internally */
    }

    /* Take the server lock */
    lockServer(server);

#ifdef UA_ENABLE_SUBSCRIPTIONS_EVENTS
    /* A restarted server also suppresses changes until startup is complete. */
    if(server->modelChangeSuppressionDepth == 0)
        server->modelChangeSuppressionDepth++;
#endif

    /* Does the ApplicationUri match the local certificates? */
    verifyServerApplicationUri(server);

    warnAcceptAllPKI(server);

    /* Are there enough SecureChannels possible for the max number of sessions? */
    if(config->maxSecureChannels != 0 &&
       (config->maxSessions == 0 || config->maxSessions > config->maxSecureChannels)) {
        UA_LOG_WARNING(config->logging, UA_LOGCATEGORY_SERVER,
                       "Maximum SecureChannels count not enough for the "
                       "maximum Sessions count");
    }

    /* Add a regular callback for housekeeping tasks. With a 1s interval. */
    retVal = addRepeatedCallback(server, serverHouseKeeping,
                                 NULL, 1000.0, &server->houseKeepingCallbackId);
    if(retVal != UA_STATUSCODE_GOOD) {
        UA_LOG_ERROR(config->logging, UA_LOGCATEGORY_SERVER,
                     "Could not create the server housekeeping task");
        goto undo;
    }

    /* Ensure that the uri for ns1 is set up from the app description */
    UA_String_clear(&server->namespaces[1]);
    setupNs1Uri(server);

    /* At least one endpoint has to be configured */
    if(config->endpointsSize == 0) {
        UA_LOG_WARNING(config->logging, UA_LOGCATEGORY_SERVER,
                       "There has to be at least one endpoint.");
    }

    /* Update Endpoint description */
    for(size_t i = 0; i < config->endpointsSize; ++i) {
        UA_ApplicationDescription_clear(&config->endpoints[i].server);
        UA_ApplicationDescription_copy(&config->applicationDescription,
                                       &config->endpoints[i].server);
    }

    /* Write ServerArray with same ApplicationUri value as NamespaceArray */
    UA_Variant var;
    UA_Variant_init(&var);
    UA_Variant_setArray(&var, &config->applicationDescription.applicationUri,
                        1, &UA_TYPES[UA_TYPES_STRING]);
    UA_NodeId serverArray = UA_NODEID_NUMERIC(0, UA_NS0ID_SERVER_SERVERARRAY);
    writeValueAttribute(server, serverArray, &var);

    /* Right before startup so a changed application description reflects here */
    UA_StatusCode adRes = writeNs0ApplicationDescription(server);
    if(adRes != UA_STATUSCODE_GOOD)
        UA_LOG_WARNING(config->logging, UA_LOGCATEGORY_SERVER,
                       "Could not write the ApplicationDescription to the "
                       "ServerConfiguration object (%s)",
                       UA_StatusCode_name(adRes));

    /* Derive the ServerCapabilities from the config */
    setupServerCapabilities(server);
    UA_StatusCode capRes = writeNs0ServerCapabilities(server);
    if(capRes != UA_STATUSCODE_GOOD)
        UA_LOG_WARNING(config->logging, UA_LOGCATEGORY_SERVER,
                       "Could not write the ServerCapabilities to the "
                       "ServerConfiguration object (%s)",
                       UA_StatusCode_name(capRes));

    UA_StatusCode tlRes = writeNs0MaxTrustListSize(server);
    if(tlRes != UA_STATUSCODE_GOOD)
        UA_LOG_WARNING(config->logging, UA_LOGCATEGORY_SERVER,
                       "Could not write the MaxTrustListSize to the "
                       "ServerConfiguration object (%s)",
                       UA_StatusCode_name(tlRes));

    /* Sample the start time and set it to the Server object */
    server->startTime = el->dateTime_now(el);
    UA_Variant_init(&var);
    UA_Variant_setScalar(&var, &server->startTime, &UA_TYPES[UA_TYPES_DATETIME]);
    UA_NodeId startTime =
        UA_NODEID_NUMERIC(0, UA_NS0ID_SERVER_SERVERSTATUS_STARTTIME);
    writeValueAttribute(server, startTime, &var);

    /* Start all drivers. The async manager is required for Read/Write/Call.
     * A failed transport aborts the startup only if the
     * server cannot be reached otherwise. Other drivers can fail in normal
     * setups (e.g. mDNS without multicast) and are only logged. */
    UA_StatusCode transportRes = UA_STATUSCODE_GOOD;
    for(UA_Driver *drv = server->drivers; drv; drv = drv->next) {
        UA_StatusCode res;
        UA_SESSION_CALLBACK(server, res = drv->start(drv));
        if(res == UA_STATUSCODE_GOOD)
            continue;
        if(drv == &server->asyncManager.driver) {
            UA_LOG_ERROR(config->logging, UA_LOGCATEGORY_SERVER,
                         "Could not start the async driver (%s)",
                         UA_StatusCode_name(res));
            retVal = res;
            goto undo;
        }
        if(drv == server->binaryDriver || drv == server->webSocketDriver ||
           drv == server->httpDriver) {
            UA_LOG_ERROR(config->logging, UA_LOGCATEGORY_SERVER,
                         "Could not start the transport driver \"%S\" (%s)",
                         drv->name, UA_StatusCode_name(res));
            if(transportRes == UA_STATUSCODE_GOOD)
                transportRes = res;
        } else {
            UA_LOG_WARNING(config->logging, UA_LOGCATEGORY_SERVER,
                           "Could not start the driver \"%S\" (%s)",
                           drv->name, UA_StatusCode_name(res));
        }
    }
    if(transportRes != UA_STATUSCODE_GOOD && !isReachable(server)) {
        retVal = transportRes;
        goto undo;
    }

    /* Set the server to STARTED. From here on, use the shutdown APIs to stop
     * the server. */
    setServerLifecycleState(server, UA_LIFECYCLESTATE_STARTED);

#ifdef UA_ENABLE_SUBSCRIPTIONS_EVENTS
    /* Suppress ModelChangeEvents for the initial address-space construction
     * and startup callbacks. Enable them only once startup has completed. */
    UA_assert(server->modelChangeSuppressionDepth > 0);
    server->modelChangeSuppressionDepth--;
#endif

    unlockServer(server);
    return UA_STATUSCODE_GOOD;

 undo:
    stopServer(server);
    unlockServer(server);
    UA_StatusCode shutdownRes = UA_Server_run_shutdown(server);
    lockServer(server);
    if(shutdownRes != UA_STATUSCODE_GOOD)
        UA_LOG_ERROR(config->logging, UA_LOGCATEGORY_SERVER,
                     "Could not stop the server after the failed startup");
#ifdef UA_ENABLE_SUBSCRIPTIONS_EVENTS
    UA_assert(server->modelChangeSuppressionDepth > 0);
    server->modelChangeSuppressionDepth--;
#endif
    unlockServer(server);
    return retVal;
}

UA_UInt16
UA_Server_run_iterate(UA_Server *server, UA_Boolean waitInternal) {
    /* Make sure an EventLoop is configured */
    UA_EventLoop *el = server->config.eventLoop;
    if(!el)
        return 0;

    /* Process timed and network events in the EventLoop */
    UA_UInt32 timeout = (waitInternal) ? UA_MAXTIMEOUT : 0;
    el->run(el, timeout);

    /* Return the time until the next scheduled callback */
    UA_DateTime now = el->dateTime_nowMonotonic(el);
    UA_DateTime nextTimeout = (el->nextTimer(el) - now) / UA_DATETIME_MSEC;
    if(nextTimeout < 0)
        nextTimeout = 0;
    if(nextTimeout > UA_UINT16_MAX)
        nextTimeout = UA_UINT16_MAX;
    return (UA_UInt16)nextTimeout;
}

static UA_Boolean
testShutdownCondition(UA_Server *server) {
    /* Was there a wait time until the shutdown configured? */
    if(server->endTime == 0)
        return false;
    UA_EventLoop *el = server->config.eventLoop;
    return (el->dateTime_now(el) > server->endTime);
}

UA_LifecycleState
UA_Server_run_shutdown_async(UA_Server *server) {
    if(!server)
        return UA_LIFECYCLESTATE_STOPPED;

    lockServer(server);
    /* Synchronous facades can leave worker-owned storage even before startup
     * or after a completed shutdown. STOPPED alone does not imply drained. */
    if(server->state == UA_LIFECYCLESTATE_STARTED ||
       (server->state == UA_LIFECYCLESTATE_STOPPED && !testStoppedCondition(server)))
        stopServer(server);
    if(server->state == UA_LIFECYCLESTATE_STOPPING)
        finishShutdown(server);
    UA_LifecycleState state = server->state;
    unlockServer(server);
    return state;
}

UA_StatusCode
UA_Server_run_shutdown(UA_Server *server) {
    if(!server)
        return UA_STATUSCODE_BADINVALIDARGUMENT;

    /* Never wait for dispatch frames on our own call stack. */
    lockServer(server);
    if(server->asyncManager.activeDispatch != 0 || server->sessionPopLimit ||
       server->sessionStackDepth > 0 || server->ownerStackDepth > 0) {
        UA_LOG_WARNING(server->config.logging, UA_LOGCATEGORY_SERVER,
                       "Cannot wait for shutdown inside an active operation or scope");
        unlockServer(server);
        return UA_STATUSCODE_BADINVALIDSTATE;
    }
    unlockServer(server);

    UA_Server_run_shutdown_async(server);
    UA_EventLoop *el = server->config.eventLoop;
    while(UA_Server_getLifecycleState(server) != UA_LIFECYCLESTATE_STOPPED) {
        /* Pre-start or post-shutdown workers may finish from timed callbacks.
         * Start their EventLoop without starting the server's drivers. */
        if(el->state == UA_EVENTLOOPSTATE_FRESH || el->state == UA_EVENTLOOPSTATE_STOPPED) {
            UA_StatusCode res = el->start(el);
            if(res != UA_STATUSCODE_GOOD)
                return res;
        }
        UA_StatusCode res = el->run(el, 100);
        if(res != UA_STATUSCODE_GOOD)
            return res;

        lockServer(server);
        if(server->state == UA_LIFECYCLESTATE_STOPPING)
            finishShutdown(server);
        unlockServer(server);
    }
    return UA_STATUSCODE_GOOD;
}

UA_StatusCode
UA_Server_run(UA_Server *server, const volatile UA_Boolean *running) {
    UA_StatusCode retval = UA_Server_run_startup(server);
    UA_CHECK_STATUS(retval, return retval);

    while(!testShutdownCondition(server)) {
        UA_Server_run_iterate(server, true);
        if(!*running) {
            lockServer(server);
            UA_Boolean shutdown = setServerShutdown(server);
            unlockServer(server);
            if(shutdown)
                break;
        }
    }
    return UA_Server_run_shutdown(server);
}

void lockServer(UA_Server *server) {
    if(UA_LIKELY(server->config.eventLoop && server->config.eventLoop->lock))
        server->config.eventLoop->lock(server->config.eventLoop);
    UA_LOCK(&server->serviceMutex);
}

void unlockServer(UA_Server *server) {
    if(UA_LIKELY(server->config.eventLoop && server->config.eventLoop->unlock))
        server->config.eventLoop->unlock(server->config.eventLoop);
    UA_UNLOCK(&server->serviceMutex);
}
