/* This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/. */

#include "driver_util.h"

static UA_StatusCode
restoreMethod(UA_Server *server, UA_NodeId id, UA_MethodCallback callback,
              void *context, const UA_SavedMethod *saved) {
    UA_MethodCallback current;
    UA_StatusCode res = UA_Server_getMethodNodeCallback(server, id, &current);
    if(res != UA_STATUSCODE_GOOD)
        return res;
    void *currentContext = NULL;
    if(context) {
        res = UA_Server_getNodeContext(server, id, &currentContext);
        if(res != UA_STATUSCODE_GOOD)
            return res;
    }

    /* Preserve fields replaced by the application, including their locks. */
    UA_NodeLockMask fields = (current == callback) ? UA_NODELOCK_CALLBACKS : 0;
    if(context && currentContext == context)
        fields |= UA_NODELOCK_CONTEXT;
    if(!fields)
        return UA_STATUSCODE_GOOD;
    UA_NodeLockMask locks;
    res = UA_Server_getNodeLocks(server, id, &locks);
    if(res == UA_STATUSCODE_GOOD)
        res = UA_Server_setNodeLocks(server, id, locks & ~fields);
    if(res == UA_STATUSCODE_GOOD && (fields & UA_NODELOCK_CALLBACKS))
        res = UA_Server_setMethodNodeCallback(server, id, saved->callback);
    if(res == UA_STATUSCODE_GOOD && (fields & UA_NODELOCK_CONTEXT))
        res = UA_Server_setNodeContext(server, id, saved->context);
    return res;
}

static UA_StatusCode
releaseMethods(UA_Server *server, const UA_DriverMethod *methods, void *context,
               const UA_SavedMethod *saved, size_t *installed) {
    while(*installed) {
        size_t i = *installed - 1;
        UA_NodeId id = UA_NODEID_NUMERIC(0, methods[i].id);
        const void *owner;
        UA_StatusCode res = UA_Server_getNodeOwner(server, id, &owner);
        if(res == UA_STATUSCODE_GOOD) {
            if(owner == server)
                res = restoreMethod(server, id, methods[i].callback, context, &saved[i]);
            else /* A transferred Method can still refer to the driver. */
                UA_DRIVER_WITH_OWNER(server, owner, res,
                    restoreMethod(server, id, methods[i].callback, context, &saved[i]));
        }
        if(res != UA_STATUSCODE_GOOD && res != UA_STATUSCODE_BADNODEIDUNKNOWN)
            return res;
        (*installed)--;
    }
    return UA_STATUSCODE_GOOD;
}

UA_StatusCode
driverSetMethods(UA_Server *server, const UA_DriverMethod *methods, size_t count,
                 void *context, UA_SavedMethod *saved, size_t *installed) {
    if(*installed == count)
        return UA_STATUSCODE_GOOD;
    UA_StatusCode res = UA_Server_pushNodeOwner(server, server);
    if(res != UA_STATUSCODE_GOOD)
        return res;

    /* Finish any interrupted cleanup before saving a new set of callbacks. */
    res = releaseMethods(server, methods, context, saved, installed);
    UA_NodeLockMask fields = UA_NODELOCK_CALLBACKS;
    if(context)
        fields |= UA_NODELOCK_CONTEXT;
    for(size_t i = 0; i < count && res == UA_STATUSCODE_GOOD; i++) {
        UA_NodeId id = UA_NODEID_NUMERIC(0, methods[i].id);
        UA_NodeLockMask locks;
        res = UA_Server_getNodeLocks(server, id, &locks);
        if(res == UA_STATUSCODE_GOOD && (locks & fields))
            res = UA_STATUSCODE_BADNOTWRITABLE;
        if(res == UA_STATUSCODE_GOOD)
            res = UA_Server_getMethodNodeCallback(server, id, &saved[i].callback);
        if(res == UA_STATUSCODE_GOOD && context)
            res = UA_Server_getNodeContext(server, id, &saved[i].context);
        if(res != UA_STATUSCODE_GOOD)
            break;

        /* Include a partially installed Method in rollback. */
        (*installed)++;
        if(context)
            res = UA_Server_setNodeContext(server, id, context);
        if(res == UA_STATUSCODE_GOOD)
            res = UA_Server_setMethodNodeCallback(server, id, methods[i].callback);
        if(res == UA_STATUSCODE_GOOD)
            res = UA_Server_setNodeLocks(server, id, locks | fields);
    }
    if(res != UA_STATUSCODE_GOOD && count)
        releaseMethods(server, methods, context, saved, installed);
    UA_Server_popNodeOwner(server);
    return res;
}

UA_StatusCode
driverDeleteNode(UA_Driver *driver, UA_NodeId id) {
    UA_EventLoop *el = UA_Server_getConfig(driver->server)->eventLoop;
    el->lock(el);
    const void *owner;
    UA_StatusCode res = UA_Server_getNodeOwner(driver->server, id, &owner);
    if(res == UA_STATUSCODE_BADNODEIDUNKNOWN)
        res = UA_STATUSCODE_GOOD;
    else if(res == UA_STATUSCODE_GOOD && owner == driver)
        res = UA_Server_deleteNode(driver->server, id, true);
    el->unlock(el);
    return res;
}
