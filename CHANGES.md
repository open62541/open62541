This changelog reports changes visible through the public API. Internal
refactorings and bug fixes are not reported here.

# Development

### Browse options for iterating over child nodes in the client

`UA_Client_forEachChildNodeCallEx` takes `UA_BrowseOptions` to select the
direction, the reference type and the node classes. The behavior of
`UA_Client_forEachChildNodeCall` is unchanged.

### GDS Receiver: PushManagement requires a secured SecureChannel

The PushManagement Methods return BadSecurityModeInsufficient for a Client on
an unsigned SecureChannel. UpdateCertificate and CreateSigningRequest require
encryption. Calls of the local application are not restricted.

The new read-only Session attribute `0:secureChannelId` identifies the
SecureChannel of a Session.

### QualifiedNames with a NamespaceUri

`UA_QualifiedName_printEx` and the JSON encoding now use the standard form
`nsu=<uri>;<name>` with a percent-encoded uri if a namespace mapping is defined.
The `nsu=` was missing before. Parsing accepts both forms. But older releases do
not understand the new output.

### QualifiedNames in namespace zero

Printing and parsing a QualifiedName in namespace zero now returns an error if
the name begins with digits followed by a colon, for example `800:Name`. Part 6
does not allow such names, as they look like they have a NamespaceIndex prefix.

### PubSub: skip single target writes

`UA_PubSubConfiguration` has the new optional callback `allowTargetWrite`. It is
called before a DataSetReader writes a received or fallback value. Returning
`false` skips this target. The other targets are still written and the reader
keeps its state.

### Node locks for references

`UA_NODELOCK_ADDREFERENCES` lets only the owner add references from or to a
node. `UA_NODELOCK_DELETEREFERENCES` lets only the owner of either end delete a
reference.

`UA_NodeLockMask` has 16 bits. Applications and drivers can use the upper 8 bits
(`UA_NODELOCK_OWNERBITS`) freely for their own nodes.

### Client service notifications add status-code

The client service notifications (`SERVICE_BEGIN`/`SERVICE_END`) now
include a `status-code` entry in the payload with the ServiceResult of
the response.

### AccessControl: check for received Events

`UA_AccessControl` has the new callback `allowReceiveEvents` to deny Events for
a Session based on their SourceNode and EventType. `NULL` allows all Events.
Rebuild custom AccessControl plugins, as the struct layout has changed.

With RBAC, the `ReceiveEvents` permission is now also checked on the
ConditionType of alarm events.

### Enabling PubSub components

`UA_Server_enableAllPubSubComponents` now returns the first failure,
including failures propagated to child components, while continuing to
enable the remaining components. Combining status codes with
bitwise OR could previously report an unrelated error. The `Enable` method of
the PublishSubscribe object also returns the first failed connection.

ReaderGroups now come before WriterGroups when all components are enabled and
in the result of `UA_Server_getPubSubComponentChildren`.

When PubSub is disabled as a whole or the server shuts down, the state change
callback receives BadShutdown as the reason for all components. Previously
only DataSetReaders reported it.

Native add calls return Good and an identifier, if requested, when
registration succeeds. The server applies the enabled flags from parents
to children. If activation fails, the component stays registered. Check
its state or use the state change callback. To get the activation status
directly, add the component disabled and enable it explicitly.

Information-model add methods and configuration files follow the same
activation rules, including the individual enabled flags of nested
readers and writers. Enabled children wait for disabled parents and
resume when the parent is enabled.

Loading a file removes the old configuration before registering the new
one. If registration fails, the server discards the incomplete replacement
without restoring the old configuration.

Loading a file now requests Operational for enabled readers, as the add
functions do. Previously it requested PreOperational. Only custom state
machines and the callback before a state change see the difference.

An operational connection opens any required shared channel when a
group is added, even if the group starts disabled. You can then enable
the group without re-enabling the connection. If opening the channel
fails, the connection enters Error and the group stays registered.
Re-enable the connection to retry.

Method-created components preserve timing, layout and size settings.
An absent or zero reader PublisherId accepts every publisher.
Adding a writer for a PublishedDataSet that does not exist returns BadNotFound.
Files can contain heartbeat writers without a DataSet name. Previously loading
them failed.

### Saved PubSub configurations

Saving and reloading a configuration now preserves the order of components, the
PublisherId filters and the message encodings. Files with secured groups still
cannot be loaded, as the SecurityPolicy is not saved.

PubSub that was disabled with `UA_Server_disableAllPubSubComponents` stays
disabled when the server restarts.

Enabled components from a file loaded before the server startup now wait in
PAUSED. Previously their connections went to ERROR.

### Reentrant PubSub callbacks

Callbacks can use the entire PubSub API. This includes the value sources of
sampled and written variables. They can change the state of all components and
add, remove and reconfigure them, including the current one and its parents.
Only a custom state machine cannot remove its own component or the parents.

A registration callback can configure the new component and add children.
Set the enabled flag to request activation. Enabling, disabling or removing
a component that is still being registered returns BadInvalidState.

Computing the offsets of a WriterGroup returns BadInvalidState if a callback
changes the configuration of the publishers or removes a component.

### PublishedDataSet fields

The NodeId of a DataSetField is now always generated. Use the identifier
returned by `UA_Server_addDataSetField`.

The fields of a template have to match the type and ArrayDimensions of their
variables. A PublishedDataSet has at most 65535 fields.

The ConfigurationVersion now follows the standard. Adding fields only advances
the minor version, removing or reordering them advances both.

The indices passed to the RemoveVariables method refer to the fields before the
call. Previously every removal shifted the later indices.

### Removing PubSub components

Removal asks for the approval of all affected components before disabling them.
After a veto or a failed disable, all of them remain registered and the removal
has to be requested again. Components that were already disabled stay disabled.

Removed components can no longer be found once the call returns, even if their
transport channels are still closing. Shutdown waits for these channels.

The "Delete PubSub config" method now reports failures to the caller and no
longer disables PubSub globally.

Removing a DataSetWriter or DataSetReader while its group is enabled now returns
BadInvalidState instead of BadInternalError.

### Changing the security of a group

Updating a WriterGroup or ReaderGroup with another SecurityPolicy or
SecurityGroup discards the current keys. The group waits for new keys.

### PubSubConnection creation

`UA_Server_addPubSubConnection` now returns an error and removes the connection
again if its nodes in the information model cannot be created completely.
Previously it returned Good and left an incomplete connection.

### Standalone SubscribedDataSets

Standalone SubscribedDataSets now require a non-empty, unique name so
readers can link to them unambiguously. Duplicate names return
`UA_STATUSCODE_BADBROWSENAMEDUPLICATED`. Creation and update both require
`UA_PUBSUB_SDS_TARGET` with one target variable per metadata field.
Native DataSetReaders also reject unsupported mirror mappings, but can
still be created before their targets are assigned.

### PubSub group configuration

Explicit DataSetReader and DataSetWriter message settings must match the
group encoding on creation and update. Settings of any other type are
refused. Previously they were ignored. Empty settings inherit the group
encoding. To switch encodings, disable the group and clear any conflicting
settings first. Builds without JSON support reject JSON groups.

### Local session attributes

`UA_Server_createSession` now takes an initial attribute map before the
output session id. Pass `NULL` for the previous behavior. The server copies
and validates the attributes before the creation and activation notifications.

### PubSub execution sessions

Rebuild applications and zero-initialize PubSub configurations. All seven
component configurations now have a `sessionId`. It applies to data access
and state changes, including manual triggers and explicit enable and disable.
Management checks and lifecycle callbacks retain the caller's permissions.

A null or unavailable id inherits. If no assignment applies, PubSub uses
the session current at the start of the operation. Reapply session ids
after loading a serialized configuration.

`UA_Server_enableDataSetReader` and `UA_Server_disableDataSetReader` return
the transition result, including errors from callbacks and target writes.

### PubSub publication

Quiet intervals count toward the next key frame. Previously a DataSetWriter with
delta frames sent no further key frame while its values did not change.
Computing a WriterGroup offset table samples a key frame without advancing the
publication schedule.
Keep-alives announce the next data sequence number without consuming it.

The offset table of a WriterGroup describes the packet that is sent, including
promoted fields and without disabled DataSetWriters. The computation returns
BadConfigurationError if the DataSetMessages require several packets. For
several DataSetWriters, increase `maxEncapsulatedDataSetMessageCount` from its
default of one. It returns BadEncodingLimitsExceeded if the packet is larger
than `maxNetworkMessageSize`.

A WriterGroup samples all writers before sending. Messages without a
`networkMessageNumber` or `dataSetOffset` are ordered by the writer id.
Promoted fields still have their own packet. The message of a writer is
only sent if the writer is still Operational then.

`UA_Server_triggerWriterGroupPublish` returns BadInvalidState if it is called
from a callback while the same WriterGroup is publishing.

A packet rejected before transport handoff leaves the publication timestamp
and sequence numbers unchanged. A transport error after handoff leaves
them advanced. In either case the next publication starts with a key frame.

A PublishingInterval that cannot be scheduled is rejected with BadOutOfRange.
Previously a running WriterGroup stopped publishing without an error.

The MessageSettings of a WriterGroup in the information model now follow the
configured encoding and show the defaults if no settings were provided.

### PubSub receive behavior

Each DataSetReader becomes Operational with its own first compatible key
frame. Other messages no longer start a waiting reader.
The JSON codec accepts and emits keep-alives without a Payload field.

The offset table of a DataSetReader follows an empty `dataSetMessageContentMask`.
Previously the timestamp and the configuration version were assumed.

Without a UADP payload header, each DataSetReader receives the message at its
own position in the batch, in the order in which the readers were created.
Disabled readers keep their position. Use a payload header or a `dataSetOffset`
if the number of messages in a batch can change or if the writers pad their
messages.

DataSetReaders support the `dataSetOffset` in their UADP message settings.
Without a payload header, such a reader finds its message at this offset,
independent of all other readers. Previously it went to the Error state. Set the
offset for all readers of a NetworkMessage or for none. Otherwise the readers
without an offset receive nothing.

In JSON and in UADP batches with a payload header, messages without a matching
DataSetReader are skipped. They no longer need a reader that knows their fields.

Variant and RawData fields in UADP messages use the timestamp of their
DataSetMessage as the SourceTimestamp of the target variable. Previously this
was the time of the write.

RawData and JSON messages are decoded with the metadata of a reader that matches
the PublisherId, WriterGroupId and DataSetWriterId. If no reader has the exact
DataSetWriterId, the metadata of a reader with the DataSetWriterId 0 is used, if
there is only one.

A DataSetReader without a configured PublisherId accepts messages from every
publisher. The WriterGroupId 0 accepts messages from every WriterGroup.

A DataSetMessage that cannot be decoded no longer discards the other messages
of a JSON message or of a UADP batch with a payload header. A warning reports
the status code.

DataSetWriters support the `networkMessageNumber` and `dataSetOffset` in their
UADP message settings. Previously such writers were rejected. DataSetMessages
follow these settings if the `dataSetOrdering` is undefined. If a writer is
disabled, has nothing to send or its message reaches into the next offset, the
DataSetMessage at its `dataSetOffset` is marked as invalid.

If a DataSetWriter has a `configuredSize`, its DataSetMessages always have
exactly this size. A larger message is replaced by zeros, which mark it as
invalid. Previously it was sent as invalid with its full content and moved the
following messages.

Receiving a packet on an established channel no longer triggers
`beforeStateChangeCallback` or the channel owner's custom state machine.

A ReaderGroup becomes Operational as soon as it is ready to receive, without
waiting for a message. Use the state of its DataSetReaders to see whether data
arrives. A group with message security waits in PreOperational for its first
security key.

After a receive timeout, a DataSetReader returns to PreOperational instead of
Error and resumes with the next compatible key frame. The state change
callback still reports BadTimeout. A reader also waits for a new key frame
after a pause.

Delta frames after a gap are not applied, but count towards the receive
timeout. Older messages and duplicates do not.

A DataSetReader forgets the sequence numbers of a sender after one receive
timeout without a new message. A publisher that restarts with lower
sequence numbers is then accepted again, also while other publishers keep the
reader Operational. Enabling a reader after an error discards all sequence
numbers.

Replacing the target variables of a DataSetReader discards its sequence numbers
and last values, like a full configuration update. The reader then waits for a
new key frame. A rejected update leaves the reader as it was.

If the AccessControl enables, relinks or removes a DataSetReader or its
standalone SubscribedDataSet during `UA_Server_updateDataSetReaderConfig`, the
update returns BadInvalidState. A reader that is unlinked from its standalone
SubscribedDataSet gets its own `DataSetMetaData` and `SubscribedDataSet` nodes
again.

A DataSetReader with a custom state machine receives data only once that
state machine sets Operational. It also has to monitor receive timeouts. Use
`UA_Server_updateDataSetReaderTargetValues` to write the fallback values.

### PubSub legacy function names removed

The former names of the following PubSub functions have been removed. The
parameters are the same.

| Removed | Use instead |
|---|---|
| `UA_Server_setWriterGroupOperational` | `UA_Server_enableWriterGroup` |
| `UA_Server_setWriterGroupDisabled` | `UA_Server_disableWriterGroup` |
| `UA_Server_WriterGroup_getState` | `UA_Server_getWriterGroupState` |
| `UA_WriterGroup_lastPublishTimestamp` | `UA_Server_getWriterGroupLastPublishTimestamp` |
| `UA_Server_WriterGroup_publish` | `UA_Server_triggerWriterGroupPublish` |
| `UA_Server_DataSetWriter_getState` | `UA_Server_getDataSetWriterState` |
| `UA_Server_DataSetReader_getConfig` | `UA_Server_getDataSetReaderConfig` |
| `UA_Server_DataSetReader_getState` | `UA_Server_getDataSetReaderState` |
| `UA_Server_DataSetReader_createTargetVariables` | `UA_Server_setDataSetReaderTargetVariables` |
| `UA_Server_ReaderGroup_getConfig` | `UA_Server_getReaderGroupConfig` |
| `UA_Server_ReaderGroup_getState` | `UA_Server_getReaderGroupState` |
| `UA_Server_setReaderGroupOperational` | `UA_Server_enableReaderGroup` |
| `UA_Server_setReaderGroupDisabled` | `UA_Server_disableReaderGroup` |

### DataSetWriter configuration updates

`UA_Server_updateDataSetWriterConfig` applies the same checks as adding a
DataSetWriter. It rejects a DataSetWriterId that is already used in the
WriterGroup and unsupported message positions. The previous configuration
then stays in place.

### Application certificate types

The GDS Receiver advertises the certificate types used by endpoints in the
DefaultApplicationGroup, including ECC types. Both
`UA_GDSReceiver_updateCertificate` and `UA_GDSReceiver_createSigningRequest`
accept every advertised type and return `Bad_InvalidArgument` for other
types. A certificate with a key that does not match the requested type is
rejected with `Bad_CertificateInvalid`.

`UA_CertificateUtils_checkCertificateType` checks whether a certificate's
public key matches an ApplicationCertificateType. It checks the key algorithm
and, for ECC keys, the curve.

For ECC keys, `UA_CreateCertificate` sets only the key usage `digitalSignature`
and `keyCertSign`, and the CSRs of the SecurityPolicies request only
`digitalSignature`. `nonRepudiation` and `keyAgreement` are no longer set.

### Extended access flags in the nodestore

`UA_VariableNode` now stores bits 8 through 31 of `AccessLevelEx` in
`accessLevelExFlags`. The low byte remains in `accessLevel`. Rebuild custom
nodestores with the updated header, initialize the new field to zero and
preserve it when copying nodes.

### Method signatures

Finish a Method after adding its argument properties and optional input
descriptions. The Method owns the signature from then on. The
`InputArguments` and `OutputArguments` properties expose it through locked
read callbacks. Editing references can change which Methods an Object
exposes. It leaves the argument definitions used by Call unchanged.

Rebuild custom nodestores with the updated `UA_MethodNode` layout. Initialize
the new fields to zero. Use `UA_Node_copy` and `UA_Node_clear` to manage the
argument arrays and the array of borrowed data type pointers.

With `inputArguments == NULL`, Call reads the argument properties as needed
on each invocation, including those supplied via `getAdditionalReferences`.
Internal values, external values and read callbacks can supply the
`UA_Argument` definitions synchronously. Custom nodestores can leave
`head.constructed` unset. Preserve `UA_EMPTY_ARRAY_SENTINEL` when copying a
finished Method with zero inputs. With `copyMethodsOnInstances`, each copy
freezes the signature read from the declaration during instantiation.

### Node ownership and locking

Node constructors use the current owner, which defaults to the application
(`NULL`). Use `UA_Server_pushNodeOwner` and `UA_Server_popNodeOwner` to create
nodes for a registered driver or the server. `UA_Server_getCurrentNodeOwner`
returns the active owner. The current session still determines access rights.

`UA_Server_getNodeOwner` returns a node's owner. `UA_Server_transferNodeOwnership`
checks the expected previous owner and transfers one node to the current
owner, preserving its locks. Only the current owner can use
`UA_Server_setNodeLocks` to replace the mask read by `UA_Server_getNodeLocks`.
Locks protect the context, callbacks and deletion, including through the C API.
Custom nodestores must preserve `UA_NodeHead.ownerIndex` and
`UA_NodeHead.lockMask` when copying nodes.

Recursive deletion stops at ownership boundaries and preserves children
with another surviving parent of the same owner. The server checks delete
access and locks for every node selected for removal before running any
destructors. Access control plugins can now receive `allowDeleteNode` for
descendants and during `UA_Server_checkDeleteNode`.

Register drivers before they create or capture nodes. A driver must delete
or transfer its nodes before being freed. In particular, FileTransfer can
take ownership of existing application nodes at first start and delete them
when the driver is freed. Use `UA_Server_getNodeOwner` to identify the driver
of a captured Object. Its context remains available to the application.

### Browse returns stored references to remote targets

Browse and BrowseNext return references to targets on other servers that were
added with `UA_Server_addReference` or the AddReferences service. Only the
ExpandedNodeId, reference type and direction are set. The NodeClass of a remote
target is unknown, so it is returned regardless of the `nodeClassMask`. Check
`UA_ExpandedNodeId_isLocal` before using the target as a local NodeId.
Adding such a reference again returns `Bad_DuplicateReferenceNotAllowed`.
`UA_Server_browseSimplifiedBrowsePath` keeps returning only targets on this
server, as its callers use the target as a local NodeId.

### Optional Nodestore callbacks for editing and browsing references

`UA_Nodestore` has a new optional callback. `editReference` adds or removes
one reference of a node, so AddReferences and DeleteReferences no longer need
the editable node with its references. If `editReference` is `NULL`, the
server uses `getEditNode` as before. Custom nodestores can omit the callback
from a designated initializer or leave it unset after zero-initialization.
When filling uninitialized storage field by field, set it to `NULL` if unused.

The optional `getAdditionalReferences` callback replaces `browseReferences`.
Browse, BrowseNext, TranslateBrowsePathsToNodeIds and internal reference
lookups (including recursive browsing and method resolution) call it after
processing stored references. A lookup can stop on the first match. Nested
lookups can enumerate references with independent continuation tokens.
Custom nodestores return one array-backed `UA_NodeReferenceKind` per
call and use a `UA_Guid` to resume within or between kinds. The server
resolves local targets, filters by node class and builds the requested
reference descriptions. For remote targets it can return the ExpandedNodeId,
reference type and direction.

### Policy-provided certificate hash for session signatures

`UA_SecurityPolicy.hashCertificateForSignature` replaces the global
`UA_SecurityPolicy_hashCertificate` helper. Enhanced policies must implement
this function pointer to hash a leaf DER certificate and allocate the result.
`certThumbprintLength` describes the output size; it no longer selects the
algorithm. `makeCertThumbprint` continues to handle the OPN-header thumbprint.

### Explicit key-derivation direction

`UA_SecurityPolicy.generateKey` takes `UA_KeyDerivationDirection` with
`UA_KEYDERIVATION_LOCAL` for sending keys and `UA_KEYDERIVATION_REMOTE` for
receiving keys. Its nonce arguments are always `localNonce, remoteNonce`.
Custom policies must select the protocol's nonce order and derivation label
from the direction, instead of inferring direction from the nonce values.

### Explicit sequence-number handling

`UA_SecurityPolicy.legacySequenceNumbers` replaces the removed
`UA_SecurityPolicy_useLegacySequenceNumbers` helper. Custom policies must set
this member: true for None and RSA, false for ECC. The core reads the member
without inferring the behavior from the policy URI or type.

### Separate random nonces and ephemeral keys

`UA_SecurityPolicy.generateNonce` always fills its output with random data.
ECC policies must implement the new `generateEphemeralKey` callback, which
stores a fresh private key in the channel context and writes the public key
to a caller-allocated `nonceLength` buffer. The old `"eph"` output-buffer
marker is removed. Policies without key agreement leave the callback NULL.

### All twelve ECC AEAD SecurityPolicies of OPC UA Part 7

The OpenSSL backend now implements the ten ECC AEAD SecurityPolicies that were
missing besides `ECC_nistP256_AesGcm` and `ECC_nistP256_ChaChaPoly`:
`ECC_nistP384`, `ECC_brainpoolP256r1`, `ECC_brainpoolP384r1`, `ECC_curve25519`
and `ECC_curve448`, each with `_AesGcm` and `_ChaChaPoly`. They have
constructors `UA_SecurityPolicy_Ecc<Curve><Aead>` and server config helpers
`UA_ServerConfig_addSecurityPolicyEcc<Curve><Aead>`, and for all twelve the
client helpers `UA_ClientConfig_addSecurityPolicyEcc<Curve><Aead>`. They are
not part of the default policy set, since a certificate is valid for one curve
only. `UA_ClientConfig_setAuthenticationCert` also creates an instance with the
user certificate for every ECC AEAD policy the client has configured.
The certificate must be on the curve of the policy (Ed25519/Ed448 for the
curve25519/curve448 policies); otherwise the constructor returns
`BadCertificateInvalid`. The deprecated `ECC_curve25519` and `ECC_curve448`
policies are now marked as such.

### Own callback for the EccEncryptedSecret key derivation

`UA_SecurityPolicy` has a new member `generateEncryptedSecretKey`. It derives
the key material of an EccEncryptedSecret (UserIdentityToken) with the
"opcua-secret" label. Before, the core wrote the marker bytes `0x03 0x03 0x04`
into the output buffer of `generateKey` to select that label. Custom ECC
SecurityPolicies must implement the new callback; others leave it NULL.

### Explicit IKM accumulator in SecurityPolicy key derivation

`UA_SecurityPolicy.generateKey` takes an additional `UA_ByteString *ikmInOut`
parameter immediately before `out`. NULL disables IKM chaining; otherwise it
points to a writable, caller-owned buffer of `secretLength` bytes containing
the previous accumulator. A successful call updates it with the new chained
IKM. `secret` and `seed` now always contain the original nonces, without an
IKM prefix. Custom SecurityPolicies must update their callback signature;
policies without SecureChannelEnhancements can ignore the new parameter.
The separate `UA_PubSubSecurityPolicy.generateKey` interface is unchanged.

### SecurityPolicies declare their key-agreement properties

`UA_SecurityPolicy` has three new members: `secretLength` (the key-agreement
shared secret, also the width of the v1.05.07 IKM accumulator),
`certThumbprintLength` (the digest of the channel-bound SignatureData) and
`secureChannelEnhancements`. Before, the core derived these from the policy URI
and `nonceLength`, which does not hold for X25519/X448. Custom SecurityPolicies
must set them; zero/false means "not applicable".
`UA_SecurityPolicy_isEnhancedSecurity` is removed. Read
`policy->secureChannelEnhancements` directly instead.

### The ServerConfiguration Object needs the GDS receiver driver

The ServerConfiguration Object (`ns=0;i=12637`) is only present if the server
supports PushManagement (Part 12, 7.10.1). Builds without
`UA_ENABLE_DRIVER_GDS_RECEIVER` no longer contain it. Before, they contained it
with Variables without a value and Methods that returned `Bad_InternalError`.
With `UA_ENABLE_DRIVER_GDS_RECEIVER`, all Variables of the ServerConfiguration
have a value also while the driver is not started, and the driver restores
these values when it stops.

### UpdateCertificate checks the PrivateKey by itself

The UpdateCertificate Method and `UA_GDSReceiver_updateCertificate` return
`BadCertificateInvalid` instead of `BadNotSupported` if a valid PrivateKey does
not match the certificate. `BadNotSupported` is now reserved for a PrivateKey
that is invalid by itself: it does not decode, it is encrypted, or its
components do not form a key pair. Before, a PrivateKey with changed private
components (for example `d` or `p` of an RSA key) was accepted because its
public key still matched the certificate.

The new `UA_CertificateUtils_checkPrivateKey` in
`open62541/plugin/certificategroup.h` performs this check.
`UA_CertificateUtils_checkKeyPair` still compares only the public keys.

### UpdateCertificate checks the encoding of the PrivateKey

The UpdateCertificate Method returns `BadNotSupported` if the PrivateKey is not
encoded in the PrivateKeyFormat of the call. `PEM` is a PKCS #8 key that begins
with `-----BEGIN PRIVATE KEY-----` and `PKCS8` is a DER-encoded PKCS #8 key.
Before, every encoding that the crypto library detects was accepted with either
format, also PKCS #1 (`BEGIN RSA PRIVATE KEY`) and SEC 1 (`BEGIN EC PRIVATE KEY`)
keys. `openssl pkcs8 -topk8 -nocrypt` converts them.
`UA_GDSReceiver_updateCertificate` still accepts all encodings.

### A CertificateGroup without verifyCertificate accepts all certificates

`UA_CertificateGroup_AcceptAll` now leaves `verifyCertificate` NULL, and the
server and the client accept every certificate of a CertificateGroup without
`verifyCertificate`, with a warning per verification. Before, the server
rejected the certificates of a CertificateGroup that was not configured. The
default AccessControl always offers x509 user tokens. The server warns at
startup if a SecurityPolicy other than #None is configured and the SecureChannel
PKI, or the Session PKI while x509 user tokens are offered, accepts all
certificates.

### Retransmission queue capacity

`UA_ServerConfig.maxRetransmissionQueueSize` now controls the retransmission
capacity without an additional hard-coded limit of 256 messages per subscription.
The configured limit is shared by all subscriptions in a session; overflow removes
the oldest retained message. The default value of `0` permits growth subject to
available memory. Applications that need bounded retention should configure a
nonzero limit, or disable retransmission with `enableRetransmissionQueue`.

### Deprecated ECC SecurityPolicies have SecurityLevel 0

The OPC UA 1.05 Profile database marks the SecurityPolicies `ECC_nistP256`,
`ECC_nistP384`, `ECC_brainpoolP256r1`, `ECC_brainpoolP384r1`, `ECC_curve25519`
and `ECC_curve448` as deprecated. Their `securityLevel` is now 0, like
`Basic128Rsa15` and `Basic256`. `UA_ServerConfig_addAllSecureEndpoints` creates
no Endpoints for them, and clients that select an Endpoint by SecurityLevel rank
them last.

`ECC_curve25519` and `ECC_curve448` are no longer part of the default policy
set (`UA_ServerConfig_addAllSecurityPolicies`,
`UA_ServerConfig_setDefaultWithSecurityPolicies` and their `Secure` variants,
`UA_ClientConfig_setDefaultEncryption`). To keep using them, add them with
`UA_ServerConfig_addSecurityPolicyEccCurve25519` or
`UA_ServerConfig_addSecurityPolicyEccCurve448` and create their Endpoints with
`UA_ServerConfig_addEndpoint` or `UA_ServerConfig_addAllEndpoints`.

`doc/security/policies.rst` lists all OPC UA 1.05 SecurityPolicies with their
status, SecurityLevel and the backends that implement them.

### Default ValueRank is scalar

The default `ValueRank` for `UA_VariableAttributes` and
`UA_VariableTypeAttributes` is now `UA_VALUERANK_SCALAR` (`-1`). Both the nodeset
compiler and the runtime XML loader also apply the UANodeSet schema's scalar
default when a Variable or VariableType omits `ValueRank`. They no longer
inherit the rank from the type definition or supertype in that case.

Array-valued nodes must declare a compatible rank explicitly. This also applies
to VariableTypes intended to allow arrays. Older NodeSets that relied on rank
inheritance can now contain incompatible nodes: the generated loader returns an
error, while the runtime XML loader logs and omits rejected nodes.

### Configure the advertised server profiles explicitly

`UA_ServerConfig.serverProfileArray` and `serverProfileArraySize` now determine
`Server.ServerCapabilities.ServerProfileArray` (`ns=0;i=2269`). The default is
an empty String array. The SDK no longer automatically advertises
`StandardUA2017`, `NodeManagement`, or `Methods` based on build options. Startup
logs a warning when it writes an empty list, since clients and compliance tests
expect the list to name the supported profiles.

Applications must declare only profiles supported by their current configuration,
including all mandatory ConformanceUnits. See
[OPC UA Part 5, 6.3.2](https://reference.opcfoundation.org/specs/OPC-10000-5/6.3.2)
and [Part 7, 4.5](https://reference.opcfoundation.org/specs/OPC-10000-7/4.5).
Only Server Profiles and Facets belong in the list; Transport and Security
Profile URIs are part of the EndpointDescriptions
([Part 7, 4.4](https://reference.opcfoundation.org/specs/OPC-10000-7/4.4)).
An empty declaration is not a claim of certification compliance. The SDK accepts
vendor-defined URIs and preserves their order. It rejects empty entries but does
not validate conformance.

The config owns the array and strings. For example, after setting up the default
config, allocate a declaration as follows (the URIs below are illustrative):

```c
UA_String profiles[] = {UA_STRING("urn:example:profile:server"),
                        UA_STRING("urn:example:profile:facet")};
UA_StatusCode res = UA_Array_copy(profiles, 2,
    (void**)&config.serverProfileArray, &UA_TYPES[UA_TYPES_STRING]);
if(res != UA_STATUSCODE_GOOD) {
    UA_ServerConfig_clear(&config);
    return res;
}
config.serverProfileArraySize = 2;
```

`UA_Server_newWithConfig()` takes ownership. When replacing an existing list,
free it with `UA_Array_delete()` and reset both fields before assigning the new
array. Modify the configuration only while stopped. A nonempty list is copied
into the AddressSpace on creation and before each startup, including restarts.
Direct node writes made before startup are overwritten, and the node has to
accept the write.

An empty list does not replace the value of a node with a read-only value
source. With `MINIMAL` or `NONE` namespace zero, an empty list also keeps the
node supplied by the application or an external nodestore (or its absence),
unless it retracts a declaration applied earlier. A nonempty declaration
requires the application to supply the node; the SDK does not create it.

JSON configuration accepts `serverProfileArray: ["urn:example:profile:server"]`.
Omitting the field leaves the default empty; `[]` clears a preceding declaration.
Non-array values and non-string elements are rejected.

Adding these fields changes the public configuration structure's binary layout.
Rebuild dependent applications and bindings, and migrate profile declarations
from direct node writes to the configuration fields.

### Own memory functions on Zephyr

With `CONFIG_OPEN62541_MALLOC_EXTERN`, `UA_malloc`, `UA_calloc`, `UA_realloc`
and `UA_free` are declared as external functions that the application
defines, instead of being mapped to `k_malloc` and friends.

### Generate custom DataTypes from NodeSet2 definitions

The NodeSet compiler now reads ``Definition`` elements from ``UADataType``
nodes. It generates matching C declarations and const ``UA_TYPES_<NAME>``
arrays. The generated loader can register these arrays unchanged or copy and
remap their descriptors into server-owned storage. No-copy loading trusts the
baked-in namespace indexes; the application must ensure they match the server.
The ``DataTypeDefinition`` attribute is materialized from that layout when it
is read. A separate BSD type dictionary is therefore no longer required when
the NodeSet2 file contains complete datatype definitions.

### Client reconnects with backoff and gives up

A lost connection is re-dialed with a delay that starts at the new
`UA_ClientConfig.reconnectInterval` (default 250 ms) and doubles up to
`reconnectIntervalMax` (default 10 s). If the re-dial after the maximum delay
fails, the client gives up with `BadConnectionRejected` or `BadConnectionClosed`.
Before, a connection that closed before the SecureChannel opened was re-dialed
without delay, and a refused re-dial ended the connection at once. The comment
above these fields in `UA_ClientConfig` describes the full connect behavior.

### Asynchronous client requests need an activated Session

Asynchronous requests bound to a Session return `BadSessionNotActivated` while
the Session is not activated, e.g. during its re-activation after a reconnect.
Before, they were sent without an AuthenticationToken, and the rejection by the
server discarded the Session.

### Method support is always available

`UA_ENABLE_METHODCALLS` is removed. The Method service set and method APIs are
always compiled.

### File transfer driver build option

`UA_ENABLE_DRIVER_FILE_TRANSFER` controls the file transfer driver and defaults
to ON on all architectures. The local filesystem backend supports POSIX and
Win32; other architectures can supply a custom backend.

### Percentage deadband support is always available

`UA_ENABLE_DA` is removed. Percentage deadband support is always compiled with
subscriptions, and DataAccess datatypes and the Part 8 subset are always included
in the reduced namespace zero.

### Discovery is controlled by server configuration

`UA_ENABLE_DISCOVERY` and `UA_ENABLE_DISCOVERY_MULTICAST` are removed. Use
`UA_ServerConfig.registeredServersEnabled` and `serversOnNetworkEnabled` to
enable registration management and network discovery services. mDNS announcement
and browsing require an attached driver, built with
`UA_ENABLE_DRIVER_MDNS_MDNSD` or `UA_ENABLE_DRIVER_MDNS_AVAHI`.

### Optional UTC-only local time on POSIX

The POSIX CMake option `UA_ARCH_LOCAL_TIME_IS_UTC` (default OFF) makes
`UA_DateTime_localTimeUtcOffset()` return zero without linking C library timezone
conversion functions. The stdout logger consequently uses UTC timestamps.

### CertificateGroup parameters are validated

The OpenSSL `UA_CertificateGroup_Memorystore` (and the Filestore, which builds on
it) read the keys `0:maxTrustListSize` and `0:maxRejectedListSize`, while the
documentation and the mbedTLS backend use `0:max-trust-listsize` and
`0:max-rejected-listsize`. Both backends now use the documented keys. With
OpenSSL, the old keys remain accepted and log a deprecation warning. The new
key takes precedence if both are given.

Keys in namespace zero are reserved for the plugin. `UA_CertificateGroup_Memorystore`
and `UA_CertificateGroup_Filestore` now fail with `BadInvalidArgument` for an
unknown namespace zero key and fail if a known key does not hold a `UInt32`
scalar. Before, such parameters were silently ignored. Keys in other namespaces are still ignored.

The validation is done with the new public `UA_KeyValueMap_validate` in
`open62541/util.h`, which plugins can use to check their parameters against an
array of `UA_KeyValueRestriction` (previously internal to the EventLoop
implementations). With `rejectUnknown` set, it fails for unknown keys in
namespace zero.

### Session and subscription diagnostics are named in the server namespace

The per-session objects below `SessionsDiagnosticsSummary` and the
per-subscription variables below the `SubscriptionDiagnosticsArray` variables
have the BrowseName `1:<SessionName>` and `1:<SubscriptionId>` instead of
namespace 0. Their children keep the namespace 0 BrowseNames of their types.
Browse paths to these nodes have to use namespace 1.

### Blocking and asynchronous server shutdown

`UA_Server_run_shutdown` now waits for shutdown to complete even with an external
EventLoop, which is left running for its other users. Use the new
`UA_Server_run_shutdown_async` to initiate and advance nonblocking shutdown:
drive the EventLoop and repeat the call while the server is STOPPING. Both
functions are idempotent; `UA_Server_run_iterate` alone no longer completes shutdown.

### The server startup fails without a server socket

`UA_Server_run_startup` (and so `UA_Server_run` and
`UA_Server_runUntilInterrupt`) returns an error when a transport (TCP, WebSocket
or HTTP) cannot open its server socket, e.g. because the address cannot be bound
or another application holds the port, and the server cannot be reached
otherwise: no other transport listens and no reverse connect is registered. The
startup is then undone as in `UA_Server_run_shutdown`. Before, the server
reported success and ran without listening. A failed transport is only logged if
the server can still be reached, as are failures of other drivers.

### Server configuration no longer starts the EventLoop

`UA_ServerConfig_setDefault` and `UA_ServerConfig_setMinimal` no longer start
the EventLoop. `UA_Server_run_startup` starts it when needed. This lets an
application configure servers and their PubSub connections before starting
the EventLoop. If multiple clients or servers share one EventLoop, set
`externalEventLoop = true` in every participating configuration. The
application must keep the shared EventLoop alive until all users have finished,
then stop and delete it.

### lwIP network interface lifetime

The default POSIX lwIP stack and TAP interface remain alive until process exit,
independently of EventLoop lifetimes. They are initialized on the first loop
start. Later loops reuse the interface and reject explicitly conflicting IP
settings with `BadConfigurationError`.

Custom `netifInit` callbacks are called once per successfully initialized loop,
with retries after failure. Stop/start retains the interface. `netifShutdown`
is called on deletion only after successful initialization.

### Removing a PublishedDataSet removes the connected DataSetWriters

`UA_Server_removePublishedDataSet` removes the connected DataSetWriters together
with the PublishedDataSet. If a connected writer has frozen the configuration,
it returns `Bad_ConfigurationError`. Otherwise, while the WriterGroup of a
connected writer is enabled, it returns `Bad_InvalidState` and changes nothing.
Before, the PublishedDataSet was freed even when removing a connected writer failed.

### AccessControl: more Nodes are checked

These changes apply to every AccessControl plugin, also without RBAC:

- Before creating a Node, AddNodes calls `allowAddReference` with the parent
  as source and the requested NodeId as target. The server no longer calls
  this hook for the inverse parent reference, HasTypeDefinition or references
  created while instantiating children.
- DeleteNodes removes the references to the deleted Nodes without calling
  `allowDeleteReference` for the referencing Nodes. Before, a refusal left
  references to Nodes that no longer exist.
- Browse omits the references whose target `allowBrowseNode` refuses, as
  TranslateBrowsePathsToNodeIds already did.
- CreateMonitoredItems for the EventNotifier returns the read error (e.g.
  `Bad_UserAccessDenied`) instead of `Bad_InternalError`.

### RBAC: AddNode is a namespace permission

The default AccessControl plugin checks `UA_PERMISSIONTYPE_ADDNODE` in the
DefaultRolePermissions of the new Node's namespace (Part 3, 8.55), no longer
on the parent Node. The parent needs `UA_PERMISSIONTYPE_ADDREFERENCE`.

### Method audit events hide argument values by default

AuditUpdateMethodEvents and audit notifications now use empty Variants for
input and output values, preserving their positions. Only explicitly allowed
arguments of standard Namespace Zero Methods are visible. Application Methods,
copies made with `copyMethodsOnInstances` and calls with unexpected argument
counts have all values hidden.

### PubSub message security with OpenSSL and LibreSSL

The PubSub SecurityPolicies `PubSub-Aes128-CTR` and `PubSub-Aes256-CTR`
(`UA_PubSubSecurityPolicy_Aes128Ctr`, `UA_PubSubSecurityPolicy_Aes256Ctr`) are
now available with every `UA_ENABLE_ENCRYPTION` backend. They were limited to
mbedTLS before. The PubSub security tests and the encrypted PubSub examples
build with OpenSSL and LibreSSL as well.

### Certificate identity helpers

New `UA_CertificateUtils_getApplicationUri` (the only URI in the
subjectAltName) and `UA_CertificateUtils_getNameAttributes` (the attributes of
the subject or the issuer of a Certificate, as OID and UTF-8 value). Without
encryption support, both return `Bad_NotSupported`.

### UA_CreateCertificate takes the subject as UTF-8

With OpenSSL, `UA_CreateCertificate` took the subject as Latin-1 and encoded
non-ASCII characters twice. It now takes UTF-8, like the mbedTLS plugin and the
OpenSSL CSR code, and fails for a subject that is not valid UTF-8.

### Async cancellation still requires completion

Cancellation of an asynchronous Read, Write or Call now preserves operation
storage until completion. Applications must follow these ownership rules:

- Read/Call output remains valid after cancellation until its setter takes
  ownership. Synchronize concurrent access from the cancellation callback.
- Whether canceled or not, complete each operation with exactly one matching
  `UA_Server_setAsync*Result` call, then stop accessing its storage: the server
  may free or reuse it. Canceled results are discarded.
- Continue completing operations during shutdown. Shutdown cancels pending
  service and local operations with `UA_STATUSCODE_BADSHUTDOWN` and waits for
  outstanding setter calls. Keep driving an external event loop if used.

The local `UA_Server_cancelAsync` API has been removed. Local requests complete
normally, time out, or are canceled during shutdown.

Deleting a monitored item no longer cancels asynchronous reads already started
to sample its value. Applications must still complete those reads with
`UA_Server_setAsyncReadResult`; the server discards the results.

After response handling or local result delivery, the server calls the optional
`asyncOperationCancelCallback` for each canceled operation still awaiting its
setter call.

Session closure rejects new requests immediately. While the server is running,
final notifications and session-context cleanup are deferred to the event loop.
Outstanding async responses emit `SERVICE_END` before `SESSION_CLOSED` and before
the access-control `closeSession` callback releases the session context.

Local async requests are rejected with `BadShutdown` unless the server is
started. `UA_Server_run_shutdown` waits until `STOPPED`, including when called
while already `STOPPING`. Calling this blocking shutdown during operation
dispatch or async callbacks returns `BadInvalidState`; defer it until the callback
returns or use `UA_Server_run_shutdown_async`.
Shutdown also drains workers left by synchronous calls before startup or after
a completed shutdown. Blocking shutdown starts their EventLoop if necessary;
with nonblocking shutdown the caller must start and drive it.
Datachange monitored items sample only while the server is `STARTED`. Items
created before startup wait for their next sampling trigger; startup does not
take an initial sample. Zero-interval items sampled on writes wait for a write.
If startup fails while the server is `STOPPING`, keep driving an external event
loop until `STOPPED` before retrying startup.

Synchronous local Read/Write/Call APIs cancel deferred operations and report
`BadWaitingForResponse`; their operation storage also survives until the setter call.
This does not extend the lifetime of callback inputs: copy any contents needed
later. In particular, a Write value pointer is only an identifier after its
callback returns.

### PubSub security-policy nonce lengths

Custom `UA_PubSubSecurityPolicy` implementations must initialize the new
`messageNonceLength` member with the nonce size carried in each secured
NetworkMessage. The `nonceLength` member is renamed to `keyMaterialLength`
and describes the complete SKS key-material item.
SignAndEncrypt groups reject policies that do not provide a valid message nonce
length. This changes the public policy structure ABI; custom policies must be
rebuilt and updated.

### Automatic ModelChange and SemanticChange notifications

Servers built with `UA_ENABLE_SUBSCRIPTIONS_EVENTS` now emit the standard
`GeneralModelChangeEventType` and `SemanticChangeEventType` automatically for
changes made through OPC UA Services and the corresponding local `UA_Server_*`
APIs. Model changes update the affected Node's scalar String `NodeVersion`
Property. Semantic changes also set the `SemanticsChanged` StatusCode bit on
the next DataChange notification for Value MonitoredItems on the affected
Variable.

### Borrowed datatype arrays

`UA_DataTypeArray` has a new trailing `borrowed` flag. With `cleanup = true`,
configuration cleanup frees the list entry but leaves the datatypes and their
referenced data untouched when `borrowed = true`. This supports per-client or
per-server heap entries referring to shared static datatype arrays. With
`cleanup = false`, neither the entry nor its contents are freed, regardless of
`borrowed`.

Zero-initialized entries and existing aggregate initializers retain their old
cleanup behavior. Code that initializes entries field by field must initialize
`borrowed` too. Rebuild consumers after this public structure change.

### UA_DataTypeArray.types is const

The `types` field in `UA_DataTypeArray` changed from `UA_DataType *` to
`const UA_DataType *`. The built-in `UA_TYPES` array is now declared
`const` as well. DataType definitions are immutable at runtime; declaring
them `const` makes this explicit in the API, protects against accidental
modification and allows the toolchain to place the definitions in
read-only memory. DataType arrays generated for additional nodesets
remain mutable by default (see below).

The `members` field in `UA_DataType` changed from `UA_DataTypeMember *`
to `const UA_DataTypeMember *`. Generated member arrays are declared
`const` for all type arrays. Member definitions carry no
namespace-dependent data, so this also applies to type arrays generated
for additional nodesets. Code that builds DataType definitions at
runtime must populate the members array through its own mutable pointer
before assigning it to the `members` field.

### Const DataType arrays for additional nodesets (companion specifications)

Type arrays generated for additional nodesets (e.g. companion
specifications like DI) can now also be declared `const` and placed in
read-only memory. Pass the new `NAMESPACE_MAP` argument to the CMake
generation macros (`--namespaceMap` to generate_datatypes.py) to pin the
namespace indices at generation time, e.g.
`NAMESPACE_MAP "2:http://opcfoundation.org/UA/DI/"`. The generated init
code then verifies each contributing namespace URI against its pinned
index and fails with `UA_STATUSCODE_BADINTERNALERROR` otherwise, before
registering any type arrays or adding nodes. This checks all supplied
const arrays, including dependency arrays and arrays spanning multiple
namespaces, independently of the generated nodeset's filename. Dependency
nodesets must still be initialized before their dependent nodes. Without pinning,
the generated array remains mutable and its namespace indices continue
to be adjusted in-place when the nodeset is loaded (unchanged behavior;
the `xmlEncodingId` is now adjusted as well, and null encoding NodeIds
are left untouched instead of receiving the namespace index).

Pinning is all-or-nothing: every namespace that contributes a type to the
array must be pinned, otherwise the load-time rewrite would overwrite the
pinned indices again. Namespaces that are only imported (they contribute
no type to this array) do not need to be pinned. An incomplete
`NAMESPACE_MAP`, a namespace URI that matches no namespace of the type
array, one index pinned to two namespaces, one namespace pinned to conflicting
indices, or an index outside the UInt16 range is reported as an error at
generation time.

For a pinned namespace the pinned index takes precedence over an
explicit `ns=` prefix in the NodeId strings of the type definition files.
Unpinned namespaces keep the previous behavior (the `ns=` prefix if
present, otherwise 0).

### PubSub DataSetOrdering Support (OPC UA Part 14)

Support for DataSetOrdering mechanism as defined in OPC UA Part 14, section
6.3.1.1.3 has been implemented for UADP encoding. The ordering of DataSetMessages
within NetworkMessages can be controlled via the `dataSetOrdering` field in the
`UA_UadpWriterGroupMessageDataType` configuration.

### The AccessControl plugin needs its mandatory callbacks

`UA_Server_run_startup` returns `Bad_ConfigurationError` if one of the
AccessControl callbacks `activateSession`, `getUserRightsMask`,
`getUserAccessLevel`, `getUserExecutable`, `getUserExecutableOnObject` or
`allowBrowseNode` is NULL. Before, the server started and crashed on the first
request that used it.

### PubSub AddConnection rolls back incomplete configurations

The `PublishSubscribe.AddConnection` information model method now removes the
new connection and its children if any part of the supplied configuration
cannot be created. Invalid PublisherIds are rejected before creating a
connection.

### Event API uses string-encoded of BrowsePaths

The select-clause of EventFilters defines the fields to be returned in
event-notifications. The clause is made up of SimpleAttributeOperand structures.
The API now supports a key-value maps with string-encoded SimpleAttributeOperands
(in addition to an instance of the EventType in the informationmodel) as the
source of the event's fields. The key-value map significantly reduces the
computational overhead associated with Events.

The above has lead to breaking API changes in

- Server-side monitoring of local events
- Server-side creation of events (with a key-value map for the event properties)
- Client-side monitoring of remove events

### PubSub Components are enabled automatically if the enabled-flag is set

The component configuration structure now includes the enabled flag. If the flag
is true, the state-machine gets triggered automatically after the creation of
the component. This is the same for the C-API, the information model methods and
for loading the configuration from a binary file. If child-components are added
at the same time, the children get enabled before the parents.

### Client async methods are typed

For more of the client async service calls, specialized callback types were
added. With this the callbacks receive the accurate response type instead of
void-pointers. The order of callback arguments did not change, thereby the
change is ABI stable and old code continues to work (but might get a
type-warning during compilation).

### New Realtime-PubSub model

The new Realtime-PubSub model builds upon two new public APIS: (i) The
possibility to integrate custom state machines to control the state of
PubSub-components and (ii) the generation of offset-tables for the content of
PubSub NetworkMessages. The approach is described in
/examples/pubsub_realtime/README.md with code examples in the same folder.

### JSON encoding changed with the v1.05 specification

The JSON encoding was reworked for the v1.05 version of the OPC UA
specification. The change breaks backwards compatibility. The legacy JSON
encoding is still available through the UA_ENABLE_JSON_ENCODING_LEGACY build
option. This legacy feature will get removed at some point in the future.

### PubSub NetworkMessage structure has an explicit DataSetMessageSize

In prior versions of the standard, when the PayloadHeader was missing, the
PubSub NetworkMessage needed to have exactly one DataSetMessage. In the current
standard there can be several DataSetMessages also without a PayloadHeader. To
allow for this the UA_NetworkMessage structure now contains an explicit
DataSetMessageSize field outside of the PayloadHeader.

Note that code could before rely on the default of one DataSetMessage. This code
needs to be revised to set the new DataSetMessageSize field to one.

### PubSub Components are disabled initially

PubSubComponents (PubSubConnections, ReaderGroups, ...) are no longer enabled
automatically after creating them. This makes the behavior uniform for all
PubSubComponents. And the configuration can be finalized prior to enabling. A
method UA_Server_enableAllPubSubComponents simplifies enabling the entire
system of configured components.

### PubSub Configuration freezing

The configuration is now "frozen" automatically when the state machine switches
to an enabled state (PAUSED / OPERATIONAL / PREOPERATIONAL). The freezing
mechanism is no longer exposed in the public API.

### Timer Simplification

For timed callbacks that are not repeated, use the same API
but with the UA_TIMERPOLICY_ONCE TimerPolicy.

### EventLoop Canceling

The `cancel` method of the EventLoop makes the (blocking) EventLoop `run` return
immediately.

### Unify PubSub PublisherId

Use the same definition for the PublisherId everywhere. `UA_PublisherId` is a
tagged union. Before the Subscriber API used a variant -- which is still used in
some standard-defined data types. `UA_PublisherId_fromVariant` and
`UA_PublisherId_toVariant` are provided for the conversion.

### Empty trust list no longer falls back to accept-all

`UA_ClientConfig_setDefaultEncryption()`, `UA_ServerConfig_setDefaultWithSecurityPolicies()`
and `UA_ServerConfig_setDefaultWithSecureSecurityPolicies()` now always build a
trust-list-backed certificate verifier, even when called with an empty trust
list. Previously, an empty trust list left whatever certificate verifier the
base configuration had already installed in place, which accepts any
certificate. An empty trust list now results in a verifier that trusts
nothing, so encrypted connections set up this way will fail certificate
verification until a non-empty trust list is passed, or a verifying
certificate group is assigned to `certificateVerification`/`secureChannelPKI`/
`sessionPKI` afterwards.

# Release 1.4

### Decoding variant with array of structure

When decoding an array of structures the extension objects that each structure
is wrapped into is now unwrapped if the array contains only a single type.
Previously the decoding API returned an array of extension objects. If the array
of extension objects has more than one type the decoding result will be an array
of extension objects.

### KeyValueMap in PubSub configuration

The UA_KeyValueMap structure is used everywhere instead of raw arrays of
UA_KeyValuePair.

### Thread-safe client

A large portion of the client API is now marked UA_THREADSAFE. For those
methods, if multithreading is enabled, an internal mutex protects the client.

### Saving unknown client certificates

'UA_CertificateVerification_CertFolders()' has been extended with an additional
parameter - path to the folder where the rejected certificate should be stored.
This change applies if `UA_ENABLE_CERT_REJECTED_DIR` is set.

### JSON decoding based on JSON5

The JSON decoding can parse the official encoding from the OPC UA specification.
It now further allows the following extensions:

- The strict JSON format is relaxed to also allow the JSON5 extensions
  (https://json5.org/). This allows for more human-readable encoding and adds
  convenience features such as trailing commas in arrays and comments within
  JSON documents.
- NodeIds and ExpandedNodeIds can be given in the string encoding (see
  `UA_NodeId_parse`). The standard encoding is to express NodeIds as JSON
  objects.

These extensions are not intended to be used for the OPC UA protocol on the
network. They were rather added to allow more convenient configuration file
formats that also include data in the OPC UA type system.

### LocaleId support in the server

The server now supports that descriptions and display names for different
locales are written to a nod e. The server selects a suitable localization
depending on the locale ids that are set for the current session.

Locales are added simply by writing a LocalizedText value with a different
locale. A locale can be removed by writing a LocalizedText value of the
corresponding locale and with an empty text.

### PubSub PublisherId types

The union for the PubSub publisher id 'UA_PublisherId' and the enumeration for
the PubSub publisher type 'UA_PublisherIdType' have been changed to support all
specified publisher id types.

### PubSub state change functions

The following functions in ua_pubsub.h have been extended with an additional
parameter for the cause of the state change. Moreover the parameter order has
been changed.

- UA_DataSetWriter_setPubSubState
- UA_WriterGroup_setPubSubState
- UA_DataSetReader_setPubSubState
- UA_ReaderGroup_setPubSubState

### Server port and hostname configuration

Instead of configuring the port number in the server's "NetworkLayer", the
server configuration now takes a list of ServerURLs like
`opc.tcp://my-server:4840` or `opc.wss://localhost:443`. The URLs are used both
for discovery and to set up the server sockets based on the defined hostnames
(and ports).

The default is to listen on all interfaces with port 4840 for incoming TCP
connections.

### Empty arrays always match the array dimensions

We consider empty arrays (also null-arrays) to have implied array dimensions
[0,0,...]. So they always match the array dimensions defined in the variable.
With this, the initialization of variables without a defined value has been
simplified. We now create a null array if one is required.
