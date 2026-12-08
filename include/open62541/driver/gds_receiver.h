/* This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/.
 *
 *    Copyright 2026 (c) o6 Automation GmbH (Author: Julius Pfrommer)
 */

#ifndef UA_DRIVER_GDS_RECEIVER_H_
#define UA_DRIVER_GDS_RECEIVER_H_

#include <open62541/server.h>

/**
 * GDS Receiver Driver
 * -------------------
 *
 * The GDS Receiver driver implements the server side of OPC UA
 * PushManagement. It exposes the ServerConfiguration methods for updating the
 * application certificate and the CertificateGroup trust lists. Changes are
 * collected in a transaction and applied together with the ApplyChanges
 * method. The driver also tracks active sessions and SecureChannels so that
 * abandoned transactions can be discarded and affected channels can be
 * revalidated or closed after an update.
 *
 * Build open62541 with ``UA_ENABLE_DRIVER_GDS_RECEIVER`` enabled.
 * PushManagement additionally requires encryption, the Method service set
 * and the full Namespace Zero.
 *
 * File transfer drivers, registered while the receiver is started, serve
 * the TrustList Objects of the DefaultApplicationGroup and the
 * DefaultUserTokenGroup with the FileType Methods and Properties. Like every
 * file transfer driver, they also serve the FileType Methods of Namespace
 * Zero. A file transfer driver of the application on a TrustList Object makes
 * the start fail with Bad_NodeIdExists. A TrustList opened for reading returns
 * the encoded TrustListDataType at the time of the Open. A TrustList opened
 * for writing is applied with CloseAndUpdate and discarded with Close
 * (Part 12, 7.8.2). A MaxTrustListSize above 1 MiB raises the
 * MaxByteStringLength of the TrustLists, so that a TrustList fits into one
 * Write.
 *
 * The receiver transfers the TrustList Objects and their FileType Properties
 * from the server to the file transfer drivers before starting them. On stop
 * or failed startup it returns those nodes to the server before freeing the
 * drivers. Optional Properties created or captured from the application are
 * removed on stop.
 *
 * While running, the receiver owns SupportedPrivateKeyFormats, the
 * DefaultApplicationGroup CertificateTypes and both TrustList LastUpdateTime
 * Variables. On release it returns them to the server with empty arrays and
 * zero timestamps. A server-owned ActivityTimeout used by the receiver also
 * returns to zero. Values set before startup are discarded.
 *
 * The receiver also serves the TrustList of each CertificateGroup of a
 * managed application while its Object exists. A Client reads it from the
 * ``getTrustList`` callback of the application. With the ``applyChanges``
 * callback, a Client can also change it like a TrustList of the
 * ServerConfiguration; otherwise it is read-only. The MaxTrustListSize of the
 * application applies to these TrustLists. The receiver owns the Object of a
 * managed application with its children. It transfers and returns their
 * TrustLists like those of the ServerConfiguration.
 *
 * The receiver owns the Method nodes that it serves. The start replaces the
 * callbacks and node contexts that the application set on them, and the stop
 * removes them without restoring those of the application. These are
 * UpdateCertificate, CreateSigningRequest, GetRejectedList and ApplyChanges of
 * the ServerConfiguration, and OpenWithMasks, CloseAndUpdate, AddCertificate
 * and RemoveCertificate of the TrustLists of its DefaultApplicationGroup and
 * DefaultUserTokenGroup. From the first Object of a managed application until
 * the stop, it also owns the Methods that the Objects of the managed
 * applications and their TrustLists reference. Without
 * ``copyMethodsOnInstances`` (the default), these are the shared Method nodes
 * of the ServerConfigurationType, of its DefaultApplicationGroup and of the
 * CertificateGroupType. GetCertificates is optional, so the Objects of the
 * managed applications reference the Method of the ServerConfigurationType in
 * any case. The receiver rejects calls on other Objects of these types,
 * usually with Bad_NotImplemented. Objects that the application serves itself
 * need Method nodes of their own.
 *
 * The receiver has one transaction (Part 12, 7.10.2). It belongs to the
 * Object of its first change: the ServerConfiguration or the Object of a
 * managed application. Until it ends, a change to another Object returns
 * Bad_TransactionPending and ApplyChanges on another Object returns
 * Bad_NothingToDo. Removing a managed application discards its transaction.
 *
 * Set ``drv.params`` before the start; all keys use namespace 0.
 *
 * 0:activity-timeout [Double]
 *    Close a TrustList without a Method call for longer than this many
 *    milliseconds and discard its changes (default: 60000, Part 12, 7.8.2.1).
 *    Published as the ActivityTimeout Property of the TrustLists. 0 disables
 *    it and removes the Property the receiver added; otherwise at least
 *    0.0001. Another type fails the start with Bad_InvalidArgument.
 *
 * 0:private-key-formats [String array]
 *    The PrivateKey formats that the UpdateCertificate Method accepts, out of
 *    "PEM" and "PKCS8" (default: both). Published as the
 *    SupportedPrivateKeyFormats of the ServerConfiguration. An empty array
 *    disables pushing a PrivateKey (Part 12, 7.10.3), for example when the
 *    key is kept in a TPM or HSM. UpdateCertificate then returns
 *    Bad_NotSupported for a PrivateKey and accepts only a certificate for a
 *    key of the Server, such as the key of the last CreateSigningRequest.
 *    UA_GDSReceiver_updateCertificate() is not restricted. An unknown format
 *    or another type fails the start with Bad_InvalidArgument.
 *
 * Create the driver with UA_GDSReceiver_new() and attach its ``drv`` member to
 * the server with UA_Server_addDriver() before calling
 * UA_Server_run_startup(). A server can have at most one GDS Receiver driver.
 * The server takes ownership of the receiver after it has been added
 * successfully. */

#ifdef UA_ENABLE_DRIVER_GDS_RECEIVER

_UA_BEGIN_DECLS

typedef struct UA_GDSReceiver {
    UA_Driver drv; /* Must be the first member */
} UA_GDSReceiver;

/* A CertificateGroup of a managed application with the minimum information
 * necessary to make it a valid push management target (Part 12, 7.8.3). */
typedef struct UA_ManagedCertificateGroup {
    /* CertificateGroups of managed applications are identified by their browse
     * name. While these groups are represented in the address space, the NodeId
     * is chosen by the driver and therefore cannot be relied on in the callbacks.
     */
    UA_QualifiedName browseName;

    /* The allowed CertificateTypes. It is optional: a null NodeId omits it. */
    UA_NodeId purpose;

    /* The CertificateTypes that can be updated. */
    size_t certificateTypesSize;
    UA_NodeId *certificateTypes;
} UA_ManagedCertificateGroup;

/* A certificate that UpdateCertificate staged (Part 12, 7.10.5) */
typedef struct {
    UA_QualifiedName certificateGroup;
    UA_NodeId certificateTypeId;

    /* The first certificate of the Certificate argument. Further
     * certificates in the argument are dropped. */
    UA_ByteString certificate;

    /* The IssuerCertificates argument */
    size_t issuerCertificatesSize;
    UA_ByteString *issuerCertificates;

    /* Empty if the application keeps its private key, e.g. after a
     * CreateSigningRequest. Otherwise the new private key in one of the
     * SupportedPrivateKeyFormats. The receiver checks that a PEM or PKCS8
     * private key matches the certificate. It does not check other
     * formats. */
    UA_String privateKeyFormat;
    UA_ByteString privateKey;
} UA_ManagedApplicationCertificate;

/* The complete new TrustList of a CertificateGroup */
typedef struct {
    UA_QualifiedName certificateGroup;
    UA_TrustListDataType trustList;
} UA_ManagedApplicationTrustList;

/* The changes of a transaction that ApplyChanges applies (Part 12, 7.10.9) */
typedef struct {
    /* The TrustLists that the transaction changes. A CertificateGroup with an
     * unchanged TrustList is not included. */
    size_t trustListsSize;
    const UA_ManagedApplicationTrustList *trustLists;

    size_t certificatesSize;
    const UA_ManagedApplicationCertificate *certificates;
} UA_ManagedApplicationChanges;

/* Managed applications are registered through the GDS receiver driver. They
 * represent certificate push targets that are managed via the server acting as
 * a proxy. They are represented in the address space as object nodes of type
 * ``ApplicationConfigurationType``. In addition to basic properties, they
 * define notification callbacks for certificate management-related operations.
 */

/* Access Restrictions
 * ~~~~~~~~~~~~~~~~~~~
 * Part 12 (7.2, 7.10.10) allows the PushManagement Methods only for a Session
 * with the SecurityAdmin Role on an encrypted SecureChannel. With
 * UA_ENABLE_RBAC, the receiver sets the same RolePermissions for the Object of
 * every managed application as for the ServerConfiguration Object:
 *
 * - Everyone browses the Object, its Methods and its CertificateGroups
 *   Folder.
 * - Only the SecurityAdmin browses and reads the CertificateGroups and their
 *   TrustLists.
 * - Only the SecurityAdmin calls the Methods of the Object and of its
 *   TrustLists.
 *
 * The Methods are the ones that the Objects reference. Without
 * ``copyMethodsOnInstances``, these are the shared Method nodes of the
 * ServerConfigurationType, of its DefaultApplicationGroup and of the
 * CertificateGroupType (see above). Their RolePermissions apply to every
 * Object that references them. If the receiver cannot set the
 * RolePermissions, it logs a warning and adds the application anyway.
 *
 * !!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!
 * !!  WARNING: WITHOUT UA_ENABLE_RBAC, THE METHODS ARE NOT ACCESS-RESTRICTED !!
 * !!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!
 *
 * Without UA_ENABLE_RBAC, or with an AccessControl plugin that ignores the
 * RolePermissions, EVERY Session can call the Methods of the managed
 * applications, e.g. CreateSigningRequest with the private key of a managed
 * application, or UpdateCertificate, CloseAndUpdate and ApplyChanges to
 * replace its certificates and TrustLists. Then restrict these Methods in the
 * AccessControl plugin (getUserExecutableOnObject). The receiver does not
 * check the SecurityMode of the SecureChannel, neither for the
 * ServerConfiguration nor for the managed applications.
 *
 * TODO: Check the SecurityMode. */
typedef struct UA_ManagedApplication {
    /* The Object in the ManagedApplications Folder. A null NodeId creates a
     * NodeId in namespace 1. The BrowseName is also used as the
     * DisplayName. */
    UA_NodeId nodeId;
    UA_QualifiedName browseName;

    /* Properties of the ApplicationConfigurationType. The ApplicationUri can
     * be empty for a NonUaApplication. */
    UA_String applicationUri;
    UA_String productUri;
    UA_ApplicationType applicationType;

    /* False if the application does not run */
    UA_Boolean enabled;

    /* True adds the IsNonUaApplication Property */
    UA_Boolean isNonUaApplication;

    /* Properties inherited from the ServerConfigurationType (Part 12,
     * 7.10.3) */

    /* Zero omits the ApplicationNames Property */
    size_t applicationNamesSize;
    UA_LocalizedText *applicationNames;

    /* Capability identifiers of Annex D */
    size_t serverCapabilitiesSize;
    UA_String *serverCapabilities;

    /* Empty if the PrivateKey cannot be updated */
    size_t supportedPrivateKeyFormatsSize;
    UA_String *supportedPrivateKeyFormats;

    /* In bytes, zero for no limit */
    UA_UInt32 maxTrustListSize;

    UA_Boolean multicastDnsEnabled;

    /* CertificateTypes of the mandatory DefaultApplicationGroup.
     * Must include at least one subtype of ApplicationCertificateType. */
    size_t defaultApplicationGroupCertificateTypesSize;
    UA_NodeId *defaultApplicationGroupCertificateTypes;

    /* Optional CertificateGroups of the application. */
    size_t additionalCertificateGroupsSize;
    UA_ManagedCertificateGroup *additionalCertificateGroups;

    /* The managed application keeps its certificates, private keys and
     * TrustList. The receiver reads them through the callbacks below. Changes
     * are staged by the driver and delivered via the ``applyChanges`` callback.
     * The receiver takes ownership of the data that a callback returns. Use
     * the allocator of open62541 for it, e.g. UA_Array_copy. */

    /* Application-specific data. */
    void *context;

    /* Copy the TrustList of a CertificateGroup. The receiver uses the copy
     * when a Client reads the TrustList and as the base of the staged changes.
     * It also verifies the certificates of UpdateCertificate with it. If NULL,
     * the TrustList Methods return Bad_NotSupported, and so does
     * UpdateCertificate for a CertificateGroup with the Purpose
     * ApplicationCertificateType.
     *
     * @param server The server of the GDS Receiver driver.
     * @param applicationId The NodeId of the managed application.
     * @param applicationContext The ``context`` of the managed application.
     * @param certificateGroup The BrowseName of the CertificateGroup.
     * @param trustList On input, ``specifiedLists`` selects the lists to
     *        copy. Returns the copied lists. Set ``specifiedLists`` to the
     *        copied lists. */
    UA_StatusCode (*getTrustList)(UA_Server *server,
                                  const UA_NodeId *applicationId,
                                  void *applicationContext,
                                  const UA_QualifiedName *certificateGroup,
                                  UA_TrustListDataType *trustList);

    /* Get the certificates that the application rejected (GetRejectedList).
     * The list is not divided by CertificateGroups (Part 12, 7.10.12). If
     * NULL, GetRejectedList returns an empty list.
     *
     * @param server The server of the GDS Receiver driver.
     * @param applicationId The NodeId of the managed application.
     * @param applicationContext The ``context`` of the managed application.
     * @param rejectedListSize Returns the number of rejected certificates.
     * @param rejectedList Returns the rejected certificates. */
    UA_StatusCode (*getRejectedList)(UA_Server *server,
                                     const UA_NodeId *applicationId,
                                     void *applicationContext,
                                     size_t *rejectedListSize,
                                     UA_ByteString **rejectedList);

    /* Get the certificates of a CertificateGroup (GetCertificates). The
     * receiver drops the certificates of CertificateTypes that are not in the
     * CertificateGroup. For a CertificateGroup without CertificateTypes, it
     * returns empty lists and does not call the callback. If NULL,
     * GetCertificates returns Bad_NotSupported.
     *
     * @param server The server of the GDS Receiver driver.
     * @param applicationId The NodeId of the managed application.
     * @param applicationContext The ``context`` of the managed application.
     * @param certificateGroup The BrowseName of the CertificateGroup.
     * @param certificatesSize Returns the number of certificates.
     * @param certificateTypeIds Returns the CertificateType of each
     *        certificate.
     * @param certificates Returns the certificates. */
    UA_StatusCode (*getCertificates)(UA_Server *server,
                                     const UA_NodeId *applicationId,
                                     void *applicationContext,
                                     const UA_QualifiedName *certificateGroup,
                                     size_t *certificatesSize,
                                     UA_NodeId **certificateTypeIds,
                                     UA_ByteString **certificates);

    /* Create a certificate signing request (CSR) with the private key of the
     * application (CreateSigningRequest). The receiver checks the arguments
     * first: The CertificateGroup is a CertificateGroup of the Object or null
     * for the DefaultApplicationGroup, the CertificateType is one of the
     * CertificateTypes of the CertificateGroup, and a new private key comes
     * with a Nonce of at least 32 bytes. Otherwise, the Method returns
     * Bad_InvalidArgument. The error of the callback is returned to the
     * Client. If NULL, CreateSigningRequest returns Bad_NotSupported.
     *
     * @param server The server of the GDS Receiver driver.
     * @param applicationId The NodeId of the managed application.
     * @param applicationContext The ``context`` of the managed application.
     * @param certificateGroup The BrowseName of the CertificateGroup.
     * @param certificateTypeId The CertificateType of the CSR.
     * @param subjectName The subject name of the CSR. If NULL, use the subject
     *        name of the current certificate.
     * @param regeneratePrivateKey If true, create a new private key for the
     *        CSR. If false, use the current private key.
     * @param nonce Optional additional entropy. If present, it has at least 32
     *        bytes.
     * @param csr Returns the PKCS #10 DER-encoded CSR. */
    UA_StatusCode (*createSigningRequest)(UA_Server *server,
                                          const UA_NodeId *applicationId,
                                          void *applicationContext,
                                          const UA_QualifiedName *certificateGroup,
                                          const UA_NodeId *certificateTypeId,
                                          const UA_String *subjectName,
                                          UA_Boolean regeneratePrivateKey,
                                          const UA_ByteString *nonce,
                                          UA_ByteString *csr);

    /* Apply the changes of a transaction (ApplyChanges). Apply all changes or
     * no changes. If the callback fails, the receiver returns its error to the
     * Client. The transaction ends in both cases. AddCertificate and
     * RemoveCertificate call it right away with the changed TrustList. If
     * NULL, the TrustLists are read-only. Then AddCertificate and
     * RemoveCertificate return Bad_NotWritable (Part 12, 7.8.2.6 and
     * 7.8.2.7), and UpdateCertificate returns Bad_NotSupported.
     *
     * @param server The server of the GDS Receiver driver.
     * @param applicationId The NodeId of the managed application.
     * @param applicationContext The ``context`` of the managed application.
     * @param changes The changes of the transaction. */
    UA_StatusCode (*applyChanges)(UA_Server *server,
                                  const UA_NodeId *applicationId,
                                  void *applicationContext,
                                  const UA_ManagedApplicationChanges *changes);
} UA_ManagedApplication;

/* Add a managed application. The receiver copies ``app``.
 *
 * @param receiver The GDS Receiver driver.
 * @param app The managed application. If ``app->nodeId`` is null, the
 *        receiver creates a random NodeId in namespace 1.
 * @param outNodeId Returns the NodeId of the managed application. Can be
 *        NULL.
 * @return Bad_InvalidArgument if ``app`` violates Part 12, 7.10.14, 7.8.3.1,
 *         7.8.3.3 or Annex D. Bad_BrowseNameInvalid if the BrowseName of
 *         the application or of a CertificateGroup is empty.
 *         Bad_NodeIdExists if another managed application has the NodeId. */
UA_EXPORT UA_THREADSAFE UA_StatusCode
UA_GDSReceiver_addManagedApplication(UA_GDSReceiver *receiver,
                                     const UA_ManagedApplication *app,
                                     UA_NodeId *outNodeId);

/* Remove a managed application and its Object.
 *
 * @param receiver The GDS Receiver driver.
 * @param nodeId The NodeId of the managed application.
 * @return Bad_NodeIdUnknown if no managed application has the NodeId. */
UA_EXPORT UA_THREADSAFE UA_StatusCode
UA_GDSReceiver_removeManagedApplication(UA_GDSReceiver *receiver,
                                        const UA_NodeId nodeId);

/* Create a GDS Receiver driver. The returned driver is heap-allocated and
 * must either be passed to UA_Server_addDriver() or released with its ``free``
 * callback. Returns NULL if allocation fails. */
UA_EXPORT UA_GDSReceiver *
UA_GDSReceiver_new(void);

/* Update the application certificate used by the server endpoints. The GDS
 * Receiver driver must be attached and started. If certificateGroupId is
 * null, the DefaultApplicationGroup is used. Returns BadInvalidArgument for a
 * null receiver or empty certificate and BadInvalidState if the receiver is
 * not attached and started. Returns BadNotSupported if the privateKey does not
 * decode, is encrypted or its components do not form a key pair, and
 * BadCertificateInvalid if a valid privateKey does not match the certificate. */
UA_EXPORT UA_THREADSAFE UA_StatusCode
UA_GDSReceiver_updateCertificate(UA_GDSReceiver *receiver,
                                const UA_NodeId certificateGroupId,
                                const UA_NodeId certificateTypeId,
                                const UA_ByteString certificate,
                                const UA_ByteString *privateKey);

/* Create a PKCS #10 DER-encoded certificate signing request. The GDS Receiver
 * driver must be attached and started. If certificateGroupId is null,
 * the DefaultApplicationGroup is used. Returns BadInvalidArgument for a null
 * receiver or output pointer, BadInvalidState if the receiver is not
 * attached and started and BadTransactionPending while a push management
 * transaction is active. */
UA_EXPORT UA_THREADSAFE UA_StatusCode
UA_GDSReceiver_createSigningRequest(UA_GDSReceiver *receiver,
                                   const UA_NodeId certificateGroupId,
                                   const UA_NodeId certificateTypeId,
                                   const UA_String *subjectName,
                                   const UA_Boolean *regenerateKey,
                                   const UA_ByteString *nonce,
                                   UA_ByteString *csr);

_UA_END_DECLS

#endif /* UA_ENABLE_DRIVER_GDS_RECEIVER */

#endif /* UA_DRIVER_GDS_RECEIVER_H_ */
