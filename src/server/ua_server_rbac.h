/* This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/.
 *
 *    Copyright 2025-2026 (c) o6 Automation GmbH (Author: Andreas Ebner)
 */

#ifndef UA_SERVER_RBAC_H_
#define UA_SERVER_RBAC_H_

#include <open62541/server.h>
#include <open62541/plugin/nodestore.h>

_UA_BEGIN_DECLS

#ifdef UA_ENABLE_RBAC

#include "ua_session.h"

/* Bounds the Role registry so repeated AddRole calls cannot allocate
 * unbounded memory (DoS mitigation) */
#define UA_RBAC_MAX_ROLES 1024

/* Set roles on a session. Validates all role IDs against the server registry.
 * Must be called with the server lock held. */
UA_StatusCode
UA_Session_setRoles(UA_Server *server, UA_Session *session,
                    const UA_NodeId *roleIds, size_t rolesSize);

/* Access guard for the RoleSet/RoleType Methods (Part 18): requires an
 * encrypted SecureChannel and the SecurityAdmin Role.
 * Must be called with the server lock held. */
UA_StatusCode
checkRBACMethodAccess(UA_Server *server, const UA_NodeId *sessionId);

/* Evaluate identity mapping rules for all roles against the given user token.
 * trustedApplication satisfies the TrustedApplication identity criteria
 * (validated application instance certificate). Returns the matching role IDs
 * in a newly allocated array. Must be called with the server lock held. */
UA_StatusCode
UA_Server_evaluateSessionRoles(UA_Server *server,
                               const UA_ExtensionObject *userIdentityToken,
                               UA_Boolean trustedApplication,
                               size_t *outRolesSize, UA_NodeId **outRoleIds);

/* Decrement the refCount of a role permission entry at the given index.
 * Used during node deletion to keep refcounts consistent. */
void
UA_Server_decrementRolePermissionsRefCount(UA_Server *server,
                                           UA_PermissionIndex index);

/* Low-level permission index functions (internal, used by tests) */
UA_StatusCode
UA_Server_setNodePermissionIndex(UA_Server *server, const UA_NodeId nodeId,
                                 UA_PermissionIndex permissionIndex,
                                 UA_Boolean recursive);

UA_StatusCode
UA_Server_getNodePermissionIndex(UA_Server *server, const UA_NodeId nodeId,
                                 UA_PermissionIndex *permissionIndex);

UA_StatusCode
UA_Server_addRolePermissionConfig(UA_Server *server,
                                  size_t entriesSize,
                                  const UA_RolePermission *entries,
                                  UA_PermissionIndex *outIndex);

const UA_RolePermissionSet *
UA_Server_getRolePermissionConfig(UA_Server *server,
                                  UA_PermissionIndex index);

UA_StatusCode
UA_Server_updateRolePermissionConfig(UA_Server *server,
                                     UA_PermissionIndex index,
                                     size_t entriesSize,
                                     const UA_RolePermission *entries);

/* NS0 representation of a role under Server/ServerCapabilities/RoleSet
 * (defined in ua_server_ns0_rbac.c). Keeps the published Role Objects in sync
 * with the registry. */
UA_StatusCode
addRoleRepresentation(UA_Server *server, UA_Role *role);

UA_StatusCode
removeRoleRepresentation(UA_Server *server, const UA_NodeId *roleId);

/* Restrict the RoleSet Object and its security-sensitive Methods to the
 * SecurityAdmin Role (defined in ua_server_ns0_rbac.c) */
UA_StatusCode
initRoleSetRolePermissions(UA_Server *server);

/* Effective permission queries (internal, used by attribute service and tests) */
UA_StatusCode
UA_Server_getEffectivePermissions(UA_Server *server,
                                  const UA_NodeId *sessionId,
                                  const UA_NodeId *nodeId,
                                  UA_PermissionType *effectivePermissions);

/* The permissions of the Session in the DefaultRolePermissions of a namespace */
UA_StatusCode
UA_Server_getEffectiveNamespacePermissions(UA_Server *server,
                                           const UA_NodeId *sessionId,
                                           UA_UInt16 namespaceIndex,
                                           UA_PermissionType *effectivePermissions);

/* Internal helper. Requires the server lock to be held.
 * Missing node -> UA_PERMISSIONTYPE_ALL (permissive sentinel). */
UA_StatusCode
getEffectivePermissions(UA_Server *server,
                        const UA_Session *session,
                        const UA_NodeId *nodeId,
                        UA_PermissionType *effectivePermissions);

UA_StatusCode
UA_Server_getUserRolePermissions(UA_Server *server,
                                 const UA_NodeId *sessionId,
                                 const UA_NodeId *nodeId,
                                 size_t *entriesSize,
                                 UA_RolePermissionType **entries);

/* RolePermission checks of the services. Caller holds the lock. The services
 * skip them for the local admin Session. */
UA_PermissionType
getNodePermissions(UA_Server *server, const UA_Session *session,
                   const UA_Node *node);

/* All of the permissions are granted */
UA_Boolean
rbacAllowsNode(UA_Server *server, const UA_Session *session, const UA_Node *node,
               UA_PermissionType permissions);

UA_Boolean
rbacAllows(UA_Server *server, const UA_Session *session, const UA_NodeId *nodeId,
           UA_PermissionType permissions);

/* In the DefaultRolePermissions of the namespace (AddNode) */
UA_Boolean
rbacAllowsNamespace(UA_Server *server, const UA_Session *session,
                    UA_UInt16 namespaceIndex, UA_PermissionType permissions);

/* The AccessLevel and WriteMask bits that the permissions grant */
UA_Byte
rbacAccessLevel(UA_PermissionType effective);

UA_UInt32
rbacWriteMask(UA_PermissionType effective);

#else /* UA_ENABLE_RBAC */

/* Without RBAC the services only ask the AccessControl plugin */
#define getNodePermissions(server, session, node) ((UA_PermissionType)0xFFFFFFFF)
#define rbacAllowsNode(server, session, node, permissions) true
#define rbacAllows(server, session, nodeId, permissions) true
#define rbacAllowsNamespace(server, session, namespaceIndex, permissions) true
#define rbacAccessLevel(effective) ((UA_Byte)0xFF)
#define rbacWriteMask(effective) ((UA_UInt32)0xFFFFFFFF)

#endif /* UA_ENABLE_RBAC */

_UA_END_DECLS

#endif /* UA_SERVER_RBAC_H_ */
