/* This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/.
 *
 *    Copyright 2024 (c) Fraunhofer IOSB (Author: Noel Graf)
 *    Copyright 2026 (c) o6 Automation GmbH (Author: Julius Pfrommer)
 */

#ifndef UA_DRIVER_GDS_RECEIVER_INTERNAL_H_
#define UA_DRIVER_GDS_RECEIVER_INTERNAL_H_

#include "../driver_util.h"
#include <open62541/driver/gds_receiver.h>
#include <open62541/plugin/certificategroup.h>
#include "open62541_queue.h"

#ifdef UA_ENABLE_DRIVER_GDS_RECEIVER

_UA_BEGIN_DECLS

typedef struct UA_GDSReceiverContext UA_GDSReceiverContext;
typedef struct UA_GDSManagedApplication UA_GDSManagedApplication;

typedef enum {
    UA_GDSTRANSACTIONSTATE_FRESH,
    UA_GDSTRANSACTIONSTATE_PENDING,
} UA_GDSTransactionState;

/* A certificate that UpdateCertificate staged. The issuers and the
 * PrivateKeyFormat are kept for managed applications. */
typedef struct {
    UA_ByteString certificate;
    size_t issuerCertificatesSize;
    UA_ByteString *issuerCertificates;
    UA_String privateKeyFormat;
    UA_ByteString privateKey; /* Empty to keep the current private key */
    UA_NodeId certificateGroup;
    UA_NodeId certificateType;
} UA_GDSCertificateInfo;

/* The single transaction of the receiver (Part 12, 7.10.2). It belongs to the
 * Session and to the configuration Object of its first change: the
 * ServerConfiguration or the Object of a managed application. */
typedef struct {
    UA_NodeId sessionId;
    UA_NodeId configurationId;
    UA_GDSTransactionState state;
    size_t certGroupSize;
    UA_CertificateGroup *certGroups;
    size_t certificateInfosSize;
    UA_GDSCertificateInfo *certificateInfos;
    UA_DelayedCallback dc;
    UA_Boolean applyChangesQueued;
} UA_GDSTransaction;

typedef struct ChannelMetadata {
    LIST_ENTRY(ChannelMetadata) pointers;
    UA_UInt32 channelId;
    UA_NodeId certificateTypeId;
    UA_ByteString certificate;
} ChannelMetadata;

/* The last CSR for a certificate type, if it generated a new key. The
 * SecurityPolicies keep the private key of the CSR until a certificate for it
 * is applied. The CSR is independent of the transactions. */
typedef struct UA_GDSPendingCsr {
    LIST_ENTRY(UA_GDSPendingCsr) pointers;
    UA_NodeId certificateTypeId;
    UA_ByteString csr;
    size_t policyUrisSize;
    UA_String *policyUris; /* Policies that received the generated key */
} UA_GDSPendingCsr;

/* An open TrustList: the encoded snapshot of a read or the staged bytes of a
 * write. The file transfer driver owns the FileHandle of the client. */
typedef struct UA_GDSTrustListHandle {
    LIST_ENTRY(UA_GDSTrustListHandle) entry;
    UA_UInt32 id; /* Backend handle, never 0 */
    UA_Byte mode; /* Read, or Write + EraseExisting */
    UA_ByteString data;
    size_t position;
} UA_GDSTrustListHandle;

/* A TrustList Object of a CertificateGroup, served by a file transfer driver.
 */
typedef struct UA_GDSTrustList {
    /* The TrustList Object, its CertificateGroup Object and the configuration
     * Object of the CertificateGroup: the ServerConfiguration or the Object of
     * a managed application */
    UA_NodeId objectId;
    UA_NodeId certificateGroupId;
    UA_NodeId configurationId;

    /* The receiver that serves the TrustList. It derives the
     * UA_GDSCertificateGroupInfo of the CertificateGroup for each request. */
    UA_GDSReceiverContext *receiver;

    /* The Properties of the TrustList Object. LastUpdateTime is mandatory.
     * The receiver adds a missing optional Property with its NodeId. A
     * numeric NodeId with identifier 0 is replaced by the new NodeId. */
    struct {
        UA_NodeId lastUpdateTime;
        UA_NodeId lastModifiedTime;
        UA_NodeId maxByteStringLength;
        UA_NodeId activityTimeout;
    } propertyIds;
    UA_Boolean serverActivityTimeout; /* Return this Property to the server */
    UA_UtcTime lastUpdateTime;

    /* The TrustLists of the receiver own the TrustList. The file transfer
     * driver serves it. The TrustList is served exactly while it has a
     * driver. */
    LIST_ENTRY(UA_GDSTrustList) pointers;
    UA_Driver *driver;

    /* The FileType nodes that the driver manages. Before the start, the
     * receiver transfers those of the owner of the TrustList Object to the
     * driver: the server or, for a managed application, the receiver. It
     * returns them to fileOwner before freeing the driver. */
    const void *fileOwner;
    UA_Byte fileNodes;
    UA_UInt32 nextHandle;
    LIST_HEAD(, UA_GDSTrustListHandle) handles;
} UA_GDSTrustList;

/* A managed application with the receiver's own copy of the description.
 * app.nodeId is the NodeId assigned when the application was added. */
struct UA_GDSManagedApplication {
    LIST_ENTRY(UA_GDSManagedApplication) pointers;
    UA_ManagedApplication app;
    UA_Boolean nodeAdded; /* The receiver added the Object */

    /* A removal while a callback runs is deferred to dc */
    size_t callbacksRunning;
    UA_DelayedCallback dc;

    /* The NodeIds of the CertificateGroup Objects: the
     * DefaultApplicationGroup, then app.additionalCertificateGroups in their
     * order. NULL while the Object is not added. Their TrustLists are in the
     * TrustLists of the receiver. */
    UA_NodeId *certificateGroupIds;
};

/* The TrustLists of the DefaultApplicationGroup and the DefaultUserTokenGroup
 * of the ServerConfiguration */
#define UA_GDSRECEIVER_SERVERTRUSTLISTS 2

/* A CertificateGroup of the ServerConfiguration, described like a
 * CertificateGroup of a managed application */
typedef struct {
    UA_NodeId certificateGroupId;
    UA_ManagedCertificateGroup group;
} UA_GDSServerCertificateGroup;

/* What a request needs to know about a CertificateGroup of the
 * ServerConfiguration or of a managed application. It is derived for each
 * request and points into the descriptions of the receiver. */
typedef struct {
    /* The BrowseName, the Purpose and the CertificateTypes that
     * UpdateCertificate can update */
    UA_ManagedCertificateGroup group;

    /* Of the configuration Object of the CertificateGroup */
    UA_Boolean writable;          /* The TrustList and the certificates */
    UA_Boolean receiverHoldsKeys; /* A certificate without a PrivateKey must
                                   * match a key that the receiver holds */
    UA_UInt32 maxTrustListSize;   /* In bytes, 0 for no limit */
    size_t privateKeyFormatsSize;
    const UA_String *privateKeyFormats;

    /* The source of the TrustList. Exactly one of certGroup and application
     * is set. hasTrustList is false if the source cannot provide the
     * TrustList. Use UA_GDSCertificateGroupInfo_getTrustList. */
    UA_Boolean hasTrustList;
    UA_CertificateGroup *certGroup;
    UA_GDSManagedApplication *application;
} UA_GDSCertificateGroupInfo;

/* The Methods of the ServerConfiguration and of its TrustLists */
#define UA_GDSRECEIVER_METHODS 12
#define UA_GDSRECEIVER_TYPEMETHODS 13

/* PrivateKey formats that UpdateCertificate can accept: PEM and PKCS8 */
#define UA_GDSRECEIVER_PRIVATEKEYFORMATS 2

struct UA_GDSReceiverContext {
    UA_Driver drv;
    UA_Boolean initialized;
    UA_GDSTransaction transaction;
    /* Set while the receiver is started */
    UA_GDSServerCertificateGroup
        serverCertificateGroups[UA_GDSRECEIVER_SERVERTRUSTLISTS];
    /* The TrustLists of the ServerConfiguration and of the managed
     * applications */
    LIST_HEAD(, UA_GDSTrustList) trustLists;
    /* The LastUpdateTime of the TrustLists of the ServerConfiguration while
     * the receiver is stopped. */
    UA_UtcTime serverLastUpdateTimes[UA_GDSRECEIVER_SERVERTRUSTLISTS];
    UA_Double activityTimeout; /* Of the TrustLists, set at the start */
    size_t ownedVariables; /* Includes partial startup */
    size_t installedMethods;
    UA_SavedMethod savedMethods[UA_GDSRECEIVER_METHODS];
    LIST_HEAD(, ChannelMetadata) secureChannels;
    LIST_HEAD(, UA_GDSPendingCsr) pendingCsrs;
    LIST_HEAD(, UA_GDSManagedApplication) managedApplications;
    /* The Methods of the types that have a callback for the managed
     * applications */
    size_t installedTypeMethods[UA_GDSRECEIVER_TYPEMETHODS];
    UA_SavedMethod savedTypeMethods[UA_GDSRECEIVER_TYPEMETHODS];
    size_t pendingDelayedCallbacks;
    /* The PrivateKey formats that UpdateCertificate accepts. Bit i stands for
     * the i-th known format. Set from the private-key-formats parameter. */
    UA_Byte privateKeyFormats;
    size_t configuredPrivateKeyFormatsSize;
    UA_String configuredPrivateKeyFormats[UA_GDSRECEIVER_PRIVATEKEYFORMATS];
};

UA_StatusCode
UA_GDSTransaction_init(UA_GDSTransaction *transaction,
                       const UA_NodeId sessionId,
                       const UA_NodeId *configurationId);

/* Returns the staged CertificateGroup from the transaction. If absent,
 * it is created with a copy of the current TrustList. */
UA_CertificateGroup *
UA_GDSTransaction_getCertificateGroup(UA_GDSTransaction *transaction,
                                      UA_Server *server,
                                      const UA_NodeId *certificateGroupId,
                                      const UA_GDSCertificateGroupInfo *info);

void
UA_GDSTransaction_clear(UA_GDSTransaction *transaction);

/* Allocate a TrustList of the CertificateGroup of the configuration Object
 * and add it to the TrustLists of the receiver. The caller sets the NodeIds
 * of the TrustList Object and its Properties and starts it. */
UA_GDSTrustList *
UA_GDSReceiver_newTrustList(UA_GDSReceiverContext *ctx,
                            const UA_NodeId *configurationId,
                            const UA_NodeId *certificateGroupId);

/* Stop and free the TrustLists of the configuration Object. All TrustLists
 * for NULL. The stop returns the file nodes and removes the ActivityTimeout
 * Property. A TrustList of the ServerConfiguration whose driver or nodes
 * cannot be released stays, so that the delete can be retried. */
UA_StatusCode
UA_GDSReceiver_deleteTrustLists(UA_GDSReceiverContext *ctx,
                                const UA_NodeId *configurationId);

/* The served TrustList of the CertificateGroup of the configuration Object.
 * NULL if the Object has no such CertificateGroup. */
UA_GDSTrustList *
UA_GDSReceiver_findTrustList(UA_GDSReceiverContext *ctx,
                             const UA_NodeId *configurationId,
                             const UA_NodeId *certificateGroupId);

/* The served TrustList of a TrustList Object or CertificateGroup */
UA_GDSTrustList *
UA_GDSReceiver_getTrustList(UA_GDSReceiverContext *ctx, const UA_NodeId *id);

UA_GDSTrustListHandle *
UA_GDSTrustList_findHandle(UA_GDSTrustList *tl, UA_UInt32 id);

/* Derive the info of a CertificateGroup of the configuration Object: the
 * ServerConfiguration or the Object of a managed application. Returns
 * Bad_InternalError if the Object has no such CertificateGroup. */
UA_StatusCode
UA_GDSReceiver_getCertificateGroupInfo(UA_GDSReceiverContext *ctx,
                                       const UA_NodeId *configurationId,
                                       const UA_NodeId *certificateGroupId,
                                       UA_GDSCertificateGroupInfo *info);

/* UA_GDSReceiver_getCertificateGroupInfo for the CertificateGroup of the
 * TrustList */
static UA_INLINE UA_StatusCode
UA_GDSTrustList_getCertificateGroupInfo(const UA_GDSTrustList *tl,
                                        UA_GDSCertificateGroupInfo *info) {
    return UA_GDSReceiver_getCertificateGroupInfo(tl->receiver,
                                                  &tl->configurationId,
                                                  &tl->certificateGroupId,
                                                  info);
}

/* UA_GDSReceiver_getCertificateGroupInfo for the ServerConfiguration */
UA_StatusCode
UA_GDSReceiver_getServerCertificateGroupInfo(UA_GDSReceiverContext *ctx,
                                             const UA_NodeId *certificateGroupId,
                                             UA_GDSCertificateGroupInfo *info);

/* UA_GDSReceiver_getCertificateGroupInfo for a managed application */
UA_StatusCode
UA_GDSManagedApplication_getCertificateGroupInfo(UA_GDSReceiverContext *ctx,
                                                 const UA_NodeId *configurationId,
                                                 const UA_NodeId *certificateGroupId,
                                                 UA_GDSCertificateGroupInfo *info);

/* Copy the lists of trustList->specifiedLists from the source of the
 * TrustList and set specifiedLists to the copied lists. Returns
 * Bad_NotSupported if the source cannot provide the TrustList. */
UA_StatusCode
UA_GDSCertificateGroupInfo_getTrustList(const UA_GDSCertificateGroupInfo *info,
                                        UA_Server *server,
                                        UA_TrustListDataType *trustList);

/* The Purpose of the CertificateGroup is the ApplicationCertificateType. Only
 * then the validation rules of Part 4 apply to the TrustList (Part 12,
 * 7.8.2.5). Deriving the Purpose can look up the CertificateTypes in the
 * information model. */
UA_Boolean
UA_GDSCertificateGroupInfo_hasApplicationPurpose(
    const UA_GDSCertificateGroupInfo *info, UA_Server *server);

/* Is the CertificateType one of the CertificateTypes of the CertificateGroup */
UA_Boolean
UA_GDSReceiver_hasCertificateType(const UA_ManagedCertificateGroup *group,
                                  const UA_NodeId *certificateTypeId);

/* UA_GDSCertificateGroupInfo_getTrustList for a managed application with a
 * getTrustList callback */
UA_StatusCode
UA_GDSManagedApplication_getTrustList(UA_Server *server,
                                      UA_GDSManagedApplication *ma,
                                      const UA_ManagedCertificateGroup *group,
                                      UA_TrustListDataType *trustList);

/* Is any TrustList open for writing */
UA_Boolean
UA_GDSReceiver_trustListOpenForWrite(UA_GDSReceiverContext *ctx);

/* Add the optional Properties of the TrustList Object. Then register and
 * start a file transfer driver for it. A failed start leaves the TrustList
 * stopped. */
UA_StatusCode
UA_GDSTrustList_start(UA_GDSTrustList *tl, UA_Double activityTimeout);

/* Set the ActivityTimeout of the TrustLists from the parameter of the
 * receiver. Returns Bad_InvalidArgument for a parameter of another type. */
UA_StatusCode
UA_GDSReceiver_setActivityTimeout(UA_GDSReceiverContext *ctx);

/* Set the ActivityTimeout of the TrustLists. Then add and start the
 * TrustLists of the ServerConfiguration. */
UA_StatusCode
UA_GDSReceiver_startTrustLists(UA_GDSReceiverContext *ctx);

/* Stop and free the TrustLists of the ServerConfiguration */
UA_StatusCode
UA_GDSReceiver_stopTrustLists(UA_GDSReceiverContext *ctx);

UA_StatusCode
initNS0PushManagement(UA_GDSReceiverContext *ctx);

/* Removes the Method callbacks and restores the variables that
 * initNS0PushManagement wrote */
UA_StatusCode
clearNS0PushManagement(UA_GDSReceiverContext *ctx);

/* Writes the PrivateKey formats that UpdateCertificate accepts to `formats`
 * (UA_GDSRECEIVER_PRIVATEKEYFORMATS entries) and returns their number. The
 * strings are static and must not be cleared. */
size_t
UA_GDSReceiver_getPrivateKeyFormats(const UA_GDSReceiverContext *ctx,
                                    UA_String *formats);
/* Add the Objects of the managed applications to the ManagedApplications
 * Folder. An application whose Object cannot be added is left out until the
 * next start, so that the ServerConfiguration and the other applications are
 * served. */
void
UA_GDSReceiver_addManagedApplicationNodes(UA_GDSReceiverContext *ctx);

/* Remove the Objects that the receiver added and the callbacks from the
 * Methods of the ServerConfigurationType */
UA_StatusCode
UA_GDSReceiver_removeManagedApplicationNodes(UA_GDSReceiverContext *ctx);

/* Free all managed applications */
UA_StatusCode
UA_GDSReceiver_clearManagedApplications(UA_GDSReceiverContext *ctx);

#ifdef UA_ENABLE_RBAC
/* Restrict the PushManagement methods of a configuration Object to the
 * SecurityAdmin role (OPC UA Part 12 v1.05 §7.2, §7.10.4):
 * - publicVisibleNodes: Browse for everyone (the Object, its Methods and the
 *   CertificateGroups Folder)
 * - protectedSubtrees: Browse and Read for SecurityAdmin only, with all
 *   children (the CertificateGroups). The nodes of the types and their
 *   children are left out. All instances of the types share them.
 * - callObjectIds: Call for SecurityAdmin (the Object and its TrustLists)
 * - methodIds: Call for SecurityAdmin (the Methods of the Object and of its
 *   TrustLists). Everyone still browses the Methods of the types. */
UA_StatusCode
UA_GDSReceiver_setRolePermissions(UA_Server *server,
                                  size_t publicVisibleNodesSize,
                                  const UA_NodeId *publicVisibleNodes,
                                  size_t protectedSubtreesSize,
                                  const UA_NodeId *protectedSubtrees,
                                  size_t callObjectIdsSize,
                                  const UA_NodeId *callObjectIds,
                                  size_t methodIdsSize,
                                  const UA_NodeId *methodIds);

/* UA_GDSReceiver_setRolePermissions for the ServerConfiguration */
UA_StatusCode
initGDSRolePermissions(UA_Server *server);
#endif

UA_CertificateGroup *
getCertGroup(UA_Server *server, const UA_NodeId *objectId);

/* Check the number of the input and output arguments of a Method call */
UA_StatusCode
checkGDSMethodArguments(size_t inputSize, size_t expectedInputSize,
                        size_t outputSize, size_t expectedOutputSize);

/* CertificateGroups without a TrustList, e.g. UA_CertificateGroup_AcceptAll,
 * leave the TrustList callbacks NULL. They do not support the TrustList
 * Methods. */
UA_Boolean
UA_GDSReceiver_hasTrustList(const UA_CertificateGroup *certGroup);

/* Can certificates of the type be updated in the DefaultApplicationGroup */
UA_Boolean
UA_GDSReceiver_certificateTypeSupported(UA_ServerConfig *sc,
                                        const UA_NodeId *certificateTypeId);

/* The PrivateKey formats that the receiver can decode. They are the
 * SupportedPrivateKeyFormats of the ServerConfiguration. */
#define UA_GDSRECEIVER_PRIVATEKEYFORMATS 2
extern const UA_String
UA_GDSReceiver_privateKeyFormats[UA_GDSRECEIVER_PRIVATEKEYFORMATS];

/* Called with the server as current owner. */
UA_StatusCode
returnServerVariable(UA_GDSReceiverContext *ctx, UA_NodeId id, UA_Variant value);

UA_StatusCode
writeLastUpdateVariable(UA_GDSReceiverContext *ctx, UA_GDSTrustList *tl);

/* Add an optional Property that the instantiation of the type leaves out to
 * the Object. id is the requested NodeId. A numeric NodeId with identifier 0
 * is replaced by the new NodeId. An existing node with the NodeId is used.
 * The Property gets the AccessRestrictions of the Object. created can be
 * NULL. */
UA_StatusCode
UA_GDSReceiver_addProperty(UA_Server *server, const UA_NodeId *objectId,
                           UA_NodeId *id, char *name, const UA_Variant *value,
                           UA_Boolean *created);

/* ApplyChanges on a configuration Object: the ServerConfiguration or the
 * Object of a managed application. Returns Bad_NothingToDo if the
 * transaction belongs to another Object. */
UA_StatusCode
UA_GDSReceiver_applyChangesForSession(UA_GDSReceiverContext *ctx,
                                     const UA_NodeId *configurationId,
                                     const UA_NodeId *sessionId);

/* Apply the transaction of a managed application with its applyChanges
 * callback. The transaction ends in any case. */
UA_StatusCode
UA_GDSManagedApplication_applyChanges(UA_GDSReceiverContext *ctx);

/* CreateSigningRequest of a Session. Returns Bad_TransactionPending if a
 * transaction is active for another Session. */
UA_StatusCode
UA_GDSReceiver_createSigningRequestForSession(UA_GDSReceiver *receiver,
                                              const UA_NodeId *sessionId,
                                              const UA_NodeId certificateGroupId,
                                              const UA_NodeId certificateTypeId,
                                              const UA_String *subjectName,
                                              const UA_Boolean *regenerateKey,
                                              const UA_ByteString *nonce,
                                              UA_ByteString *csr);

/* The Method callbacks of the TrustListType for every TrustList that the
 * receiver serves. They find the TrustList by the Object. For another Object,
 * they return Bad_NotImplemented. */
#define UA_GDSRECEIVER_METHODCALLBACK(NAME)                             \
    UA_StatusCode NAME(UA_Server *server, const UA_NodeId *sessionId,   \
                       void *sessionHandle, const UA_NodeId *methodId,  \
                       void *methodContext, const UA_NodeId *objectId,  \
                       void *objectContext, size_t inputSize,           \
                       const UA_Variant *input, size_t outputSize,      \
                       UA_Variant *output)

/* The PushManagement Methods require an encrypted SecureChannel (Part 12,
 * 7.4). Returns Bad_SecurityModeInsufficient for a Session on another
 * SecureChannel, for a Session without a SecureChannel and for an unknown
 * Session. The admin Session of local calls, also given as NULL, has no
 * SecureChannel and is trusted, as in checkRBACMethodAccess. */
UA_StatusCode
UA_GDSReceiver_checkSecurityMode(UA_Server *server, const UA_NodeId *sessionId);

UA_GDSRECEIVER_METHODCALLBACK(UA_GDSReceiver_openWithMasksAction);
UA_GDSRECEIVER_METHODCALLBACK(UA_GDSReceiver_closeAndUpdateAction);
UA_GDSRECEIVER_METHODCALLBACK(UA_GDSReceiver_addCertificateAction);
UA_GDSRECEIVER_METHODCALLBACK(UA_GDSReceiver_removeCertificateAction);

UA_StatusCode
UA_GDSReceiver_closeAndUpdateTrustList(UA_GDSReceiverContext *ctx,
                                      UA_GDSTrustList *tl,
                                      const UA_NodeId *sessionId,
                                      UA_UInt32 fileHandle, UA_Variant *output);
UA_StatusCode
UA_GDSReceiver_openTrustListWithMask(UA_GDSReceiverContext *ctx, UA_GDSTrustList *tl,
                                    const UA_NodeId *sessionId, void *sessionContext,
                                    UA_UInt32 mask, UA_Variant *output);
UA_StatusCode
UA_GDSReceiver_getRejectedList(UA_GDSReceiverContext *ctx, size_t outputSize,
                              UA_Variant *output);
/* UpdateCertificate for the CertificateGroup of the TrustList (Part 12,
 * 7.10.5): of the ServerConfiguration or of a managed application. The
 * certificate is staged in the transaction until ApplyChanges. */
UA_StatusCode
UA_GDSReceiver_stageCertificateUpdate(UA_GDSReceiverContext *ctx,
                                      UA_GDSTrustList *tl,
                                      const UA_NodeId *sessionId,
                                      const UA_NodeId *certificateTypeId,
                                      const UA_ByteString *certificate,
                                      size_t issuerCertificatesSize,
                                      const UA_ByteString *issuerCertificates,
                                      const UA_String *privateKeyFormat,
                                      const UA_ByteString *privateKey);

UA_StatusCode
UA_GDSReceiver_addCertificate(UA_GDSReceiverContext *ctx, UA_GDSTrustList *tl,
                             const UA_NodeId *sessionId,
                             UA_ByteString *certificate,
                             const UA_Boolean *isTrustedCertificate);
UA_StatusCode
UA_GDSReceiver_removeCertificate(UA_GDSReceiverContext *ctx,
                                UA_GDSTrustList *tl,
                                const UA_NodeId *sessionId,
                                const UA_String *thumbprint,
                                const UA_Boolean *isTrustedCertificate);

_UA_END_DECLS

#endif /* UA_ENABLE_DRIVER_GDS_RECEIVER */

#endif /* UA_DRIVER_GDS_RECEIVER_INTERNAL_H_ */
