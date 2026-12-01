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
 * Object of its first change: the ServerConfiguration or a managed
 * application. */
typedef struct {
    UA_Server *server;
    UA_NodeId sessionId;
    UA_GDSManagedApplication *application; /* NULL for the ServerConfiguration */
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
 * The receiver lists the TrustList while it has a driver. */
typedef struct UA_GDSTrustList {
    /* The TrustList Object and its CertificateGroup Object */
    UA_NodeId objectId;
    UA_NodeId certificateGroupId;

    /* The source of the TrustList. Exactly one of certGroup and application
     * is set: a CertificateGroup of the Server, or a managed application with
     * this TrustList in its trustLists. */
    UA_GDSReceiverContext *receiver;
    UA_CertificateGroup *certGroup;
    UA_GDSManagedApplication *application;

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

    /* The file transfer driver that serves the TrustList. The TrustList is
     * in the served TrustLists of the receiver exactly while it has a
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

    /* The TrustLists of the CertificateGroups: the DefaultApplicationGroup,
     * then app.additionalCertificateGroups in their order. The
     * certificateGroupId of a TrustList is the NodeId of its CertificateGroup
     * Object. NULL while the Object is not added. */
    UA_GDSTrustList *trustLists;
};

/* The index of the CertificateGroup of a TrustList of a managed application */
static UA_INLINE size_t
UA_GDSTrustList_groupIndex(const UA_GDSTrustList *tl) {
    return (size_t)(tl - tl->application->trustLists);
}

/* The TrustLists of the DefaultApplicationGroup and the DefaultUserTokenGroup
 * of the ServerConfiguration */
#define UA_GDSRECEIVER_SERVERTRUSTLISTS 2
#define UA_GDSRECEIVER_METHODS 12

/* PrivateKey formats that UpdateCertificate can accept: PEM and PKCS8 */
#define UA_GDSRECEIVER_PRIVATEKEYFORMATS 2

struct UA_GDSReceiverContext {
    UA_Driver drv;
    UA_Boolean initialized;
    UA_GDSTransaction transaction;
    UA_GDSTrustList serverTrustLists[UA_GDSRECEIVER_SERVERTRUSTLISTS];
    LIST_HEAD(, UA_GDSTrustList) trustLists; /* The served TrustLists */
    UA_Double activityTimeout; /* Of the TrustLists, set at the start */
    size_t ownedVariables; /* Includes partial startup */
    size_t installedMethods;
    UA_SavedMethod savedMethods[UA_GDSRECEIVER_METHODS];
    LIST_HEAD(, ChannelMetadata) secureChannels;
    LIST_HEAD(, UA_GDSPendingCsr) pendingCsrs;
    LIST_HEAD(, UA_GDSManagedApplication) managedApplications;
    /* The Methods of the types that have a callback for the managed
     * applications */
    size_t typeMethodIdsSize;
    UA_NodeId *typeMethodIds;
    size_t pendingDelayedCallbacks;
    /* The PrivateKey formats that UpdateCertificate accepts. Bit i stands for
     * the i-th known format. Set from the private-key-formats parameter. */
    UA_Byte privateKeyFormats;
};

UA_StatusCode
UA_GDSTransaction_init(UA_GDSTransaction *transaction, UA_Server *server,
                       const UA_NodeId sessionId,
                       UA_GDSManagedApplication *application);

UA_CertificateGroup *
UA_GDSTransaction_getCertificateGroup(UA_GDSTransaction *transaction,
                                      const UA_CertificateGroup *certGroup);

void
UA_GDSTransaction_clear(UA_GDSTransaction *transaction);

/* Stage a copy of the certificate in the pending transaction. It replaces
 * the staged certificate of the same CertificateGroup and CertificateType. */
UA_StatusCode
UA_GDSTransaction_addCertificateInfo(UA_GDSTransaction *transaction,
                                     const UA_GDSCertificateInfo *info);

void
UA_GDSReceiver_initTrustLists(UA_GDSReceiverContext *ctx);

/* The served TrustList of a TrustList Object or CertificateGroup */
UA_GDSTrustList *
UA_GDSReceiver_getTrustList(UA_GDSReceiverContext *ctx, const UA_NodeId *id);

UA_GDSTrustListHandle *
UA_GDSTrustList_findHandle(UA_GDSTrustList *tl, UA_UInt32 id);

/* Can the CertificateGroup of the TrustList provide its TrustList. Returns
 * Bad_NotSupported otherwise. */
UA_StatusCode
UA_GDSTrustList_checkSource(const UA_GDSTrustList *tl);

/* Copy the lists of trustList->specifiedLists from the CertificateGroup of
 * the TrustList and set specifiedLists to the copied lists. Returns
 * Bad_NotSupported if the CertificateGroup cannot provide its TrustList. */
UA_StatusCode
UA_GDSTrustList_getTrustList(UA_GDSTrustList *tl,
                             UA_TrustListDataType *trustList);

/* Can the TrustList be changed. A managed application needs the
 * applyChanges callback. */
UA_Boolean
UA_GDSTrustList_writable(const UA_GDSTrustList *tl);

/* The maximum size of the TrustList in bytes, 0 for no limit */
UA_UInt32
UA_GDSTrustList_maxSize(const UA_GDSTrustList *tl);

/* The Purpose of the CertificateGroup of the TrustList is the
 * ApplicationCertificateType. Only then the validation rules of Part 4 apply
 * to the TrustList (Part 12, 7.8.2.5). */
UA_Boolean
UA_GDSTrustList_hasApplicationPurpose(const UA_GDSTrustList *tl);

/* UA_GDSTrustList_getTrustList for the CertificateGroup at groupIndex of a
 * managed application with a getTrustList callback */
UA_StatusCode
UA_GDSManagedApplication_getTrustList(UA_Server *server,
                                      UA_GDSManagedApplication *ma,
                                      size_t groupIndex,
                                      UA_TrustListDataType *trustList);

/* UA_GDSTrustList_hasApplicationPurpose for the CertificateGroup at
 * groupIndex of a managed application */
UA_Boolean
UA_GDSManagedApplication_hasApplicationPurpose(
    UA_Server *server, const UA_GDSManagedApplication *ma, size_t groupIndex);

/* Is any TrustList open for writing */
UA_Boolean
UA_GDSReceiver_trustListOpenForWrite(UA_GDSReceiverContext *ctx);

/* Is the TrustList part of the pending transaction: open for writing, or
 * staged by CloseAndUpdate. Then no Session can open it for reading (Part 12,
 * 7.8.2.2 and 7.8.2.3). */
UA_Boolean
UA_GDSTrustList_inTransaction(const UA_GDSTrustList *tl);

/* Add the optional Properties of the TrustList Object. Then register and
 * start a file transfer driver for it. A failed start leaves the TrustList
 * stopped. */
UA_StatusCode
UA_GDSTrustList_start(UA_GDSTrustList *tl, UA_Double activityTimeout);

/* Return the file nodes, then remove and free the file transfer driver of the
 * TrustList. Removes the ActivityTimeout Property. A TrustList of the
 * ServerConfiguration keeps a driver whose nodes cannot be returned, so that
 * the stop can be retried. */
UA_StatusCode
UA_GDSTrustList_stop(UA_GDSTrustList *tl);

/* Set the ActivityTimeout of the TrustLists and start the TrustLists of the
 * ServerConfiguration */
UA_StatusCode
UA_GDSReceiver_startTrustLists(UA_GDSReceiverContext *ctx);

/* Stop the TrustLists of the ServerConfiguration */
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
 * Folder. If one fails, the Objects added so far are removed again. */
UA_StatusCode
UA_GDSReceiver_addManagedApplicationNodes(UA_GDSReceiverContext *ctx);

/* Remove the Objects that the receiver added and the callbacks from the
 * Methods of the ServerConfigurationType */
void
UA_GDSReceiver_removeManagedApplicationNodes(UA_GDSReceiverContext *ctx);

/* Free all managed applications */
void
UA_GDSReceiver_clearManagedApplications(UA_GDSReceiverContext *ctx);

#ifdef UA_ENABLE_RBAC
/* Restrict the PushManagement methods of a configuration Object to the
 * SecurityAdmin role (OPC UA Part 12 v1.05 §7.2, §7.10.4):
 * - publicVisibleNodes: Browse for everyone (the Object, its Methods and the
 *   CertificateGroups Folder)
 * - protectedSubtrees: Browse and Read for SecurityAdmin only, with all
 *   children (the CertificateGroups)
 * - callObjectIds: Call for SecurityAdmin (the Object and its TrustLists)
 * - methodIds: Call for SecurityAdmin (the Methods of the Object and of its
 *   TrustLists) */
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

UA_Boolean
UA_GDSReceiver_transactionPending(UA_GDSReceiverContext *ctx);

/* ApplyChanges on the ServerConfiguration (application NULL) or on the
 * Object of a managed application. Returns Bad_NothingToDo if the
 * transaction belongs to another Object. */
UA_StatusCode
UA_GDSReceiver_applyChangesForSession(UA_GDSReceiverContext *ctx,
                                     UA_GDSManagedApplication *application,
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
UA_StatusCode
UA_GDSReceiver_stageCertificateUpdate(UA_GDSReceiverContext *ctx, const UA_NodeId *sessionId,
                                const UA_NodeId *certificateGroupId,
                                const UA_NodeId *certificateTypeId,
                                const UA_ByteString *certificate,
                                const UA_String *privateKeyFormat,
                                const UA_ByteString *privateKey);
/* UpdateCertificate of a managed application for the CertificateGroup of the
 * TrustList. The caller checked that the CertificateType belongs to the
 * CertificateGroup. */
UA_StatusCode
UA_GDSReceiver_stageManagedCertificate(UA_GDSReceiverContext *ctx,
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
