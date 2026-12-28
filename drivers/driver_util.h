/* This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/. */

#ifndef UA_DRIVER_UTIL_H_
#define UA_DRIVER_UTIL_H_

#include <open62541/server.h>

_UA_BEGIN_DECLS

/* Use the public API so this also works in directly invoked driver hooks.
 * The expression must return a status code. */
#define UA_DRIVER_WITH_OWNER(server, owner, result, call) do {        \
    (result) = UA_Server_pushNodeOwner(server, owner);               \
    if((result) == UA_STATUSCODE_GOOD) {                            \
        (result) = (call);                                          \
        UA_Server_popNodeOwner(server);                             \
    }                                                               \
} while(0)

/* Shared Namespace Zero Methods. A non-NULL context is installed and
 * protected together with the callback. */
typedef struct {
    UA_UInt32 id;
    UA_MethodCallback callback;
} UA_DriverMethod;

typedef struct {
    UA_MethodCallback callback;
    void *context;
} UA_SavedMethod;

/* Set count to zero to restore the previous Methods. On failure, *installed
 * tracks the remaining Methods so the driver can retry before freeing. */
UA_StatusCode
driverSetMethods(UA_Server *server, const UA_DriverMethod *methods, size_t count,
                 void *context, UA_SavedMethod *saved, size_t *installed);

/* Delete the node if the driver still owns it. A missing node or a change
 * of owner counts as successful cleanup. */
UA_StatusCode
driverDeleteNode(UA_Driver *driver, UA_NodeId id);

_UA_END_DECLS

#endif /* UA_DRIVER_UTIL_H_ */
