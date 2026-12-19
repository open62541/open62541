.. _security-rbac:

Role-Based Access Control
=========================

:doc:`authentication` establishes *who* uses a Session.  Role-Based Access
Control (RBAC, OPC UA Part 18 and Part 3 §4.9) decides *what* the Session may
do.  At ``ActivateSession`` the server grants the Session a set of *Roles*.
Nodes carry *RolePermissions*, a list of Role/PermissionType pairs.  The
effective permissions of a Session on a Node are the union of the permissions
of all its Roles.

RBAC is experimental and off by default.  Enable it with
``-DUA_ENABLE_RBAC=ON``.  For its RoleSet information model it currently
needs ``UA_NAMESPACE_ZERO=FULL``.  The API is documented in
:ref:`server-rbac`.

Permissions
-----------

A Node's own RolePermissions apply first: ``UA_Server_setNodeRolePermissions``
replaces the list, ``UA_Server_addRolePermissions`` /
``UA_Server_removeRolePermissions`` change one Role's entry (all optionally
recursive), ``UA_Server_removeNodeRolePermissions`` drops the list, as does
removing its last entry.  ``rolePermissionPresets`` preloads lists that Nodes
share.  Without a list the namespace default of
``UA_Server_setNamespaceDefaultRolePermissions`` applies, without that
``allPermissionsForAnonymous``.  A list must name every Role that needs
access.  Clients cannot write the RolePermissions attribute.  The local admin
Session of the C API bypasses all checks.

The services and the default AccessControl plugin check the PermissionType
bits (``UA_PERMISSIONTYPE_*``) as follows.  The derived UserAccessLevel,
UserWriteMask and UserExecutable never exceed the Node's own attributes.

.. list-table::
   :header-rows: 1
   :widths: 34 66

   * - Permission
     - Gates
   * - ``BROWSE``
     - Browse (also of the reference targets), TranslateBrowsePathsToNodeIds;
       reading attributes other than Value and RolePermissions.
   * - ``READROLEPERMISSIONS``, ``WRITEATTRIBUTE``,
       ``WRITEROLEPERMISSIONS``, ``WRITEHISTORIZING``
     - Reading RolePermissions; UserWriteMask: other attributes,
       RolePermissions, Historizing.
   * - ``READ``, ``WRITE``, ``READHISTORY``, ``INSERTHISTORY``,
       ``MODIFYHISTORY``, ``DELETEHISTORY``
     - UserAccessLevel CurrentRead, CurrentWrite, HistoryRead; HistoryUpdate
       insert, replace/update, delete.
   * - ``RECEIVEEVENTS``
     - Event delivery; needed on the EventType and on the SourceNode.
   * - ``CALL``
     - Call, needed on the Object and on the Method; UserExecutable of the
       Method.
   * - ``ADDREFERENCE``, ``REMOVEREFERENCE``, ``DELETENODE``
     - AddReferences / DeleteReferences on the source Node, DeleteNodes on
       every deleted Node and child.  References to deleted Nodes are
       removed without ``REMOVEREFERENCE``.
   * - ``ADDNODE``
     - AddNodes checks ``ADDNODE`` in the DefaultRolePermissions of the new
       Node's namespace (Part 3, 8.55) and ``ADDREFERENCE`` on the requested
       parent.

The server creates the inverse parent reference, ``HasTypeDefinition`` and
the references for instance children as part of AddNodes.  These require no
additional ``ADDREFERENCE`` permission on the new Nodes.  A subsequent
AddReferences request still requires ``ADDREFERENCE`` on its source Node.

MonitoredItems are sampled with the rights of the subscribing Session, also
when a write of another Session triggers the sample.

Default rights
--------------

The default configurations (``UA_ServerConfig_setDefault()`` and friends) set
``allPermissionsForAnonymous = true`` for backwards compatibility: a Node with
neither own RolePermissions nor a namespace default grants *all* permissions
to every Session, whatever its Roles.  Explicit lists are enforced either
way.  No namespace has a default after startup.  To secure a server:

- set ``allPermissionsForAnonymous = false`` before startup (every check
  reads it),
- give every namespace, including Namespace Zero, a default,
- map users to Roles, including a SecurityAdmin for remote administration.

Auditing
--------

With ``UA_ENABLE_AUDITING`` and ``UA_ServerConfig::auditingEnabled``, the
AuditActivateSessionEvent omits the password and the issued token data.

With ``auditMethodUpdateEnabled``, synchronous Method calls generate an
AuditUpdateMethodEvent.  The event and the audit notification retain the
MethodId, status and argument positions.  By default each input and output
is an empty Variant.  This also applies to application Methods, copies made
with ``copyMethodsOnInstances`` and ChangePassword.  The Method and its
caller still receive the original values.

An allowlist matches the resolved Namespace Zero MethodId and both argument
counts.  If either count differs, all values stay hidden.  The exceptions
cover the following standard Methods and their ObjectType declarations.

- AddUser and ModifyUser publish only UserName.
- UpdateCertificate publishes the first five inputs and ApplyChangesRequired.
- UpdateCredential publishes CredentialId, CertificateThumbprint and SecurityPolicyUri.
- GetSecurityKeys and SetSecurityKeys publish the group, policy, token,
  count and timing arguments where present.  Key material stays hidden.
- GetMonitoredItems publishes SubscriptionId, ServerHandles and ClientHandles.
