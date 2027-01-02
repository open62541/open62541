/* This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/. */

#ifndef UA_SESSION_ATTRIBUTES_H_
#define UA_SESSION_ATTRIBUTES_H_

#include <open62541/types.h>

typedef enum {
    SESSIONATTR_LOCALEIDS,
    SESSIONATTR_CLIENTDESCRIPTION,
    SESSIONATTR_SESSIONNAME,
    SESSIONATTR_CLIENTUSERID,
    SESSIONATTR_SECURECHANNELID,
#ifdef UA_ENABLE_RBAC
    SESSIONATTR_ROLES,
#endif
    SESSIONATTR_CHANNELSECURITYPOLICYURI,
    SESSIONATTR_CUSTOM
} SessionAttributeId;

/* Namespace-zero keys interpreted by the server or the default access control
 * plugin. All other qualified names address the session's key-value map. */
static const struct {
    UA_QualifiedName key;
    UA_Boolean readOnly;
} sessionAttributes[SESSIONATTR_CUSTOM] = {
    [SESSIONATTR_LOCALEIDS] = {{0, UA_STRING_STATIC("localeIds")}, true},
    [SESSIONATTR_CLIENTDESCRIPTION] = {{0, UA_STRING_STATIC("clientDescription")}, true},
    [SESSIONATTR_SESSIONNAME] = {{0, UA_STRING_STATIC("sessionName")}, true},
    [SESSIONATTR_CLIENTUSERID] = {{0, UA_STRING_STATIC("clientUserId")}, true},
    [SESSIONATTR_SECURECHANNELID] = {{0, UA_STRING_STATIC("secureChannelId")}, true},
#ifdef UA_ENABLE_RBAC
    [SESSIONATTR_ROLES] = {{0, UA_STRING_STATIC("roles")}, false},
#endif
    [SESSIONATTR_CHANNELSECURITYPOLICYURI] = {{0, UA_STRING_STATIC("channelSecurityPolicyUri")}, false}
};

#endif /* UA_SESSION_ATTRIBUTES_H_ */
