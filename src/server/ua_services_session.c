/* This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/.
 *
 *    Copyright 2014-2020 (c) Fraunhofer IOSB (Author: Julius Pfrommer)
 *    Copyright 2014-2017 (c) Florian Palm
 *    Copyright 2014-2016 (c) Sten Grüner
 *    Copyright 2015 (c) Chris Iatrou
 *    Copyright 2015 (c) Oleksiy Vasylyev
 *    Copyright 2017 (c) Stefan Profanter, fortiss GmbH
 *    Copyright 2017-2018 (c) Mark Giraud, Fraunhofer IOSB
 *    Copyright 2019 (c) Kalycito Infotech Private Limited
 *    Copyright 2018-2020 (c) HMS Industrial Networks AB (Author: Jonas Green)
 *    Copyright 2025 (c) Siemens AG (Author: Tin Raic)
 *    Copyright 2026 (c) o6 Automation GmbH (Author: Julius Pfrommer)
 *    Copyright 2026 (c) o6 Automation GmbH (Author: Andreas Ebner)
 */

#include "ua_server_internal.h"
#include "ua_services.h"
#ifdef UA_ENABLE_RBAC
#include "ua_server_rbac.h"
#endif

static enum ZIP_CMP
cmpSessionKey(const UA_NodeId *a, const UA_NodeId *b) {
    return (enum ZIP_CMP)UA_NodeId_order(a, b);
}

ZIP_FUNCTIONS(UA_SessionIdTree, session_list_entry, idTreeEntry,
              UA_NodeId, session.sessionId, cmpSessionKey)
ZIP_FUNCTIONS(UA_SessionTokenTree, session_list_entry, tokenTreeEntry,
              UA_NodeId, session.authenticationToken, cmpSessionKey)

void
notifySession(UA_Server *server, UA_Session *session,
              UA_ApplicationNotificationType type) {
    /* Set up the payload */
    size_t payloadSize = 6 + session->attributes.mapSize;
    UA_STACKARRAY(UA_KeyValuePair, payloadData, payloadSize);
    UA_KeyValueMap payloadMap = {payloadSize, payloadData};
    payloadData[0].key = UA_QUALIFIEDNAME(0, "session-id");
    UA_Variant_setScalar(&payloadData[0].value, &session->sessionId,
                         &UA_TYPES[UA_TYPES_NODEID]);
    payloadData[1].key = UA_QUALIFIEDNAME(0, "securechannel-id");
    UA_UInt32 secureChannelId = 0;
    if(session->channel)
        secureChannelId = session->channel->securityToken.channelId;
    UA_Variant_setScalar(&payloadData[1].value, &secureChannelId,
                         &UA_TYPES[UA_TYPES_UINT32]);
    payloadData[2].key = UA_QUALIFIEDNAME(0, "session-name");
    UA_Variant_setScalar(&payloadData[2].value, &session->sessionName,
                         &UA_TYPES[UA_TYPES_STRING]);
    payloadData[3].key = UA_QUALIFIEDNAME(0, "client-description");
    UA_Variant_setScalar(&payloadData[3].value, &session->clientDescription,
                         &UA_TYPES[UA_TYPES_APPLICATIONDESCRIPTION]);
    payloadData[4].key = UA_QUALIFIEDNAME(0, "client-user-id");
    UA_Variant_setScalar(&payloadData[4].value, &session->clientUserIdOfSession,
                         &UA_TYPES[UA_TYPES_STRING]);
    payloadData[5].key = UA_QUALIFIEDNAME(0, "locale-ids");
    UA_Variant_setArray(&payloadData[5].value, session->localeIds,
                        session->localeIdsSize, &UA_TYPES[UA_TYPES_STRING]);

    if(session->attributes.mapSize)
        memcpy(&payloadData[6], session->attributes.map,
               sizeof(UA_KeyValuePair) * session->attributes.mapSize);

    /* Notify the application */
    notifyApplication(server, type, payloadMap);
}

static void
cleanupSessionEntry(UA_Server *server, session_list_entry *entry) {
    UA_LOCK_ASSERT(&server->serviceMutex);
    UA_Session *session = &entry->session;

    UA_Session_detachFromSecureChannel(server, session);
#ifdef UA_ENABLE_AUDITING
    auditCloseSessionEvent(server, session);
#endif
    notifySession(server, session, UA_APPLICATIONNOTIFICATIONTYPE_SESSION_CLOSED);

    /* Only network sessions participate in the AccessControl lifecycle. */
    UA_Boolean networkSession = !UA_NodeId_isNull(&session->authenticationToken);
    if(networkSession && server->config.accessControl.closeSession) {
        UA_SESSION_CALLBACK(server,
            server->config.accessControl.
                closeSession(server, &server->config.accessControl,
                             &session->sessionId, session->context));
    }

    /* Reserve both keys through teardown. Until detach, the bound channel can
     * still distinguish a closed session from an unknown token. */
    ZIP_REMOVE(UA_SessionIdTree, &server->sessionsById, entry);
    if(networkSession)
        ZIP_REMOVE(UA_SessionTokenTree, &server->sessionsByToken, entry);
    UA_Session_clear(session, server);
    UA_free(entry);
}

static void
finishSessionCleanup(UA_Server *server, session_list_entry *entry) {
    if(entry->notifyingCreation) {
        entry->cleanupAfterPop = true;
        return;
    }
    /* A delayed response may have yielded because all stack slots were in use. */
    UA_AsyncResponse *ar;
    TAILQ_FOREACH(ar, &server->asyncManager.responses, pointers) {
        if(ar->session == &entry->session) {
            entry->cleanupAfterPop = true;
            return;
        }
    }
    for(size_t i = 1; i <= server->sessionStackDepth; i++) {
        if(server->sessionStack[i] == &entry->session) {
            entry->cleanupAfterPop = true;
            return;
        }
    }
    cleanupSessionEntry(server, entry);
    UA_assert(server->sessionCleanupPending > 0);
    server->sessionCleanupPending--;
}

static UA_StatusCode
appendSession(UA_Server *server, UA_Session *session) {
    UA_LOCK_ASSERT(&server->serviceMutex);
    if(server->sessionStackDepth >= UA_SESSIONSTACK_MAX) {
        UA_LOG_WARNING(server->config.logging, UA_LOGCATEGORY_SESSION,
                       "Cannot push session: stack limit of %u reached", (unsigned)UA_SESSIONSTACK_MAX);
        return UA_STATUSCODE_BADTOOMANYOPERATIONS;
    }
    server->savedPopLimits[server->sessionStackDepth] = server->sessionPopLimit;
    server->sessionStack[++server->sessionStackDepth] = session ? session : &server->nullSession;
    return UA_STATUSCODE_GOOD;
}

UA_StatusCode
pushSession(UA_Server *server, UA_Session *session) {
    UA_StatusCode res = appendSession(server, session);
    if(res == UA_STATUSCODE_GOOD)
        server->sessionPopLimit = (UA_Byte)(server->sessionStackDepth + 1);
    return res;
}

void
popSession(UA_Server *server) {
    UA_LOCK_ASSERT(&server->serviceMutex);
    UA_assert(server->sessionStackDepth > 0);
    UA_Session *session = server->sessionStack[server->sessionStackDepth--];
    server->sessionPopLimit = server->savedPopLimits[server->sessionStackDepth];
    if(session->state == UA_SESSIONSTATE_CLOSED) {
        session_list_entry *entry = container_of(session, session_list_entry, session);
        if(entry->cleanupAfterPop)
            finishSessionCleanup(server, entry);
    }
}

UA_Session *
getServiceSession(UA_Server *server, UA_StatusCode *status) {
    UA_Session *session = currentSession(server);
    if(session->state == UA_SESSIONSTATE_ACTIVATED) {
        *status = UA_STATUSCODE_GOOD;
        return session;
    }
    *status = UA_STATUSCODE_BADSESSIONIDINVALID;
    if(session != &server->nullSession)
        *status = (session->state == UA_SESSIONSTATE_CLOSED) ?
            UA_STATUSCODE_BADSESSIONCLOSED : UA_STATUSCODE_BADSESSIONNOTACTIVATED;
    UA_LOG_WARNING(server->config.logging, UA_LOGCATEGORY_SESSION,
                   "Cannot execute local service in session %N: %s",
                   session->sessionId, UA_StatusCode_name(*status));
    return NULL;
}

UA_StatusCode
UA_Server_pushSession(UA_Server *server, const UA_NodeId *sessionId) {
    lockServer(server);
    UA_Session *session;
    if(!sessionId)
        session = &server->adminSession;
    else if(UA_NodeId_isNull(sessionId))
        session = &server->nullSession;
    else {
        session = getSessionById(server, sessionId);
        if(!session) {
            UA_LOG_WARNING(server->config.logging, UA_LOGCATEGORY_SESSION,
                           "Cannot push session %N: no live session with that id", *sessionId);
            unlockServer(server);
            return UA_STATUSCODE_BADSESSIONIDINVALID;
        }
    }
    UA_StatusCode res = appendSession(server, session);
    if(res != UA_STATUSCODE_GOOD)
        unlockServer(server);
    return res;
}

static void
popPublicSession(UA_Server *server) {
    popSession(server);
    unlockServer(server); /* Release the matching public push */
}

void
unwindSessionCallback(UA_Server *server) {
    do {
        popPublicSession(server);
    } while(server->sessionStackDepth >= server->sessionPopLimit);
}

UA_StatusCode
UA_Server_popSession(UA_Server *server) {
    lockServer(server);
    if(server->sessionStackDepth == 0 ||
       server->sessionStackDepth < server->sessionPopLimit) {
        UA_LOG_WARNING(server->config.logging, UA_LOGCATEGORY_SESSION,
                       "Cannot pop session: no public push in this scope");
        unlockServer(server);
        return UA_STATUSCODE_BADINVALIDSTATE;
    }
    popPublicSession(server);
    unlockServer(server);
    return UA_STATUSCODE_GOOD;
}

UA_StatusCode
UA_Server_getCurrentSessionId(UA_Server *server, UA_NodeId *outSessionId) {
    lockServer(server);
    UA_Session *session = currentSession(server);
    UA_StatusCode res = UA_NodeId_copy(&session->sessionId, outSessionId);
    unlockServer(server);
    return res;
}

/* Queued after the Session's async responses. Their SERVICE_END notifications
 * run before SESSION_CLOSED and before the Session context is released. */
static void
cleanupSessionEntryCallback(void *application /* UA_Server */,
                            void *context /* session_list_entry */) {
    UA_Server *server = (UA_Server*)application;
    session_list_entry *entry = (session_list_entry*)context;
    lockServer(server);
    finishSessionCleanup(server, entry);
    unlockServer(server);
}

void
UA_Session_remove(UA_Server *server, UA_Session *session,
                  UA_ShutdownReason shutdownReason) {
    UA_LOCK_ASSERT(&server->serviceMutex);

    /* Closing a Session can invoke user callbacks that re-enter the server.
     * Mark it closed before teardown and make repeated removal idempotent. */
    if(session->state == UA_SESSIONSTATE_CLOSED)
        return;
    UA_Boolean wasActivated =
        (session->state == UA_SESSIONSTATE_ACTIVATED);
    session->state = UA_SESSIONSTATE_CLOSED;

    /* Queue async responses before Session cleanup. Already-ready responses
     * keep their queue position. Late results only return operation storage. */
    UA_AsyncManager_cancelSession(server, session);

    /* Deactivate the session */
    if(wasActivated)
        server->activeSessionCount--;

    /* Detach the session from the session manager and make the capacity
     * available */
    session_list_entry *sentry = container_of(session, session_list_entry, session);
    LIST_REMOVE(sentry, pointers);
    server->sessionCount--;

    /* Detach recoverable Subscriptions immediately when the Session times out.
     * Otherwise remove them now. The Session is already closed and absent from
     * lookup, so callbacks during Subscription teardown cannot remove it again.
     * Keeping this synchronous also makes the Subscription state consistent
     * as soon as UA_Session_remove returns. */
#ifdef UA_ENABLE_SUBSCRIPTIONS
    UA_Subscription *sub, *tempsub;
    TAILQ_FOREACH_SAFE(sub, &session->subscriptions, sessionListEntry, tempsub) {
        if(shutdownReason == UA_SHUTDOWNREASON_TIMEOUT) {
            UA_LOG_INFO_SUBSCRIPTION(server->config.logging, sub,
                                     "Detaching the Subscription from the timed-out Session");
            UA_Session_detachSubscription(server, session, sub, true);
        } else {
            UA_Subscription_delete(server, sub, true);
        }
    }
#endif

    switch(shutdownReason) {
    case UA_SHUTDOWNREASON_CLOSE:
    case UA_SHUTDOWNREASON_PURGE:
        break;
    case UA_SHUTDOWNREASON_TIMEOUT:
        server->serverDiagnosticsSummary.sessionTimeoutCount++;
        break;
    case UA_SHUTDOWNREASON_REJECT:
        server->serverDiagnosticsSummary.rejectedSessionCount++;
        break;
    case UA_SHUTDOWNREASON_SECURITYREJECT:
        server->serverDiagnosticsSummary.securityRejectedSessionCount++;
        break;
    case UA_SHUTDOWNREASON_ABORT:
        server->serverDiagnosticsSummary.sessionAbortCount++;
        break;
    default:
        UA_assert(false);
        break;
    }

    /* Final deletion disables the drained async manager before callbacks run.
     * Reclaim inline even though the reentrancy guard sets the server STOPPING;
     * an external EventLoop can outlive the server. */
    server->sessionCleanupPending++;
    if(server->state == UA_LIFECYCLESTATE_STOPPED || !server->asyncManager.driver.server) {
        finishSessionCleanup(server, sentry);
        return;
    }

    /* Destructively tear down and free the Session after the currently
     * scheduled jobs have completed. Shutdown waits for this callback before
     * stopping the EventLoop. */
    sentry->cleanupCallback.callback = cleanupSessionEntryCallback;
    sentry->cleanupCallback.application = server;
    sentry->cleanupCallback.context = sentry;
    UA_EventLoop *el = server->config.eventLoop;
    el->addDelayedCallback(el, &sentry->cleanupCallback);
}

void
cleanupSessions(UA_Server *server, UA_DateTime nowMonotonic) {
    UA_LOCK_ASSERT(&server->serviceMutex);
    session_list_entry *sentry, *temp;
    LIST_FOREACH_SAFE(sentry, &server->sessions, pointers, temp) {
        /* Session has timed out? */
        if(sentry->session.validTill >= nowMonotonic)
            continue;
        UA_LOG_INFO_SESSION(server->config.logging, &sentry->session,
                            "Session has timed out");
        UA_Session_remove(server, &sentry->session, UA_SHUTDOWNREASON_TIMEOUT);
    }
}

/************/
/* Services */
/************/

UA_Session *
findSessionById(UA_Server *server, const UA_NodeId *sessionId) {
    UA_LOCK_ASSERT(&server->serviceMutex);
    if(!sessionId)
        return NULL;
    if(UA_NodeId_equal(sessionId, &server->adminSession.sessionId))
        return &server->adminSession;
    session_list_entry *entry = ZIP_FIND(UA_SessionIdTree, &server->sessionsById, sessionId);
    return (entry && entry->session.state != UA_SESSIONSTATE_CLOSED) ? &entry->session : NULL;
}

UA_Session *
findSessionByToken(UA_Server *server, const UA_NodeId *token) {
    UA_LOCK_ASSERT(&server->serviceMutex);
    session_list_entry *entry = ZIP_FIND(UA_SessionTokenTree, &server->sessionsByToken, token);
    return (entry && entry->session.state != UA_SESSIONSTATE_CLOSED) ? &entry->session : NULL;
}

UA_StatusCode
replaceSessionAuthenticationToken(UA_Server *server, UA_Session *session,
                                  const UA_NodeId *token) {
    UA_LOCK_ASSERT(&server->serviceMutex);
    UA_assert(!UA_NodeId_isNull(&session->authenticationToken));
    if(ZIP_FIND(UA_SessionTokenTree, &server->sessionsByToken, token))
        return UA_STATUSCODE_BADINTERNALERROR;

    UA_NodeId copy;
    UA_StatusCode res = UA_NodeId_copy(token, &copy);
    if(res != UA_STATUSCODE_GOOD)
        return res;

    session_list_entry *entry = container_of(session, session_list_entry, session);
    ZIP_REMOVE(UA_SessionTokenTree, &server->sessionsByToken, entry);
    UA_NodeId_clear(&session->authenticationToken);
    session->authenticationToken = copy;
    ZIP_INSERT(UA_SessionTokenTree, &server->sessionsByToken, entry);
    return UA_STATUSCODE_GOOD;
}

static UA_Session *
checkSessionTimeout(UA_Server *server, UA_Session *session) {
    if(!session)
        return NULL;
    UA_EventLoop *el = server->config.eventLoop;
    if(el->dateTime_nowMonotonic(el) <= session->validTill)
        return session;
    UA_LOG_WARNING_SESSION(server->config.logging, session,
                           "Client tries to use a session that has timed out");
    return NULL;
}

UA_Session *
currentSessionIfLive(UA_Server *server) {
    UA_Session *session = currentSession(server);
    if(session == &server->nullSession || session->state == UA_SESSIONSTATE_CLOSED)
        return NULL;
    return checkSessionTimeout(server, session);
}

UA_Session *
getSessionByToken(UA_Server *server, const UA_NodeId *token) {
    return checkSessionTimeout(server, findSessionByToken(server, token));
}

UA_Session *
getSessionById(UA_Server *server, const UA_NodeId *sessionId) {
    return checkSessionTimeout(server, findSessionById(server, sessionId));
}

/* A closed or expired session still bound to this channel can be reported as
 * such. On a different channel only a live session counts as a mismatch. */
UA_StatusCode
getBoundSession(UA_Server *server, const UA_SecureChannel *channel,
                const UA_NodeId *token, UA_Session **session) {
    UA_LOCK_ASSERT(&server->serviceMutex);
    *session = &server->nullSession;
    session_list_entry *entry = ZIP_FIND(UA_SessionTokenTree, &server->sessionsByToken, token);
    if(!entry)
        return UA_STATUSCODE_BADSESSIONIDINVALID;
    UA_Session *found = &entry->session;
    if(found->channel == channel) {
        UA_EventLoop *el = server->config.eventLoop;
        if(found->state == UA_SESSIONSTATE_CLOSED ||
           found->validTill < el->dateTime_nowMonotonic(el))
            return UA_STATUSCODE_BADSESSIONCLOSED;
        *session = found;
        return UA_STATUSCODE_GOOD;
    }

    if(found->state == UA_SESSIONSTATE_CLOSED || !checkSessionTimeout(server, found))
        return UA_STATUSCODE_BADSESSIONIDINVALID;
#ifdef UA_ENABLE_DIAGNOSTICS
    found->diagnostics.unauthorizedRequestCount++;
#endif
    return UA_STATUSCODE_BADSECURECHANNELIDINVALID;
}

static UA_StatusCode
signCreateSessionResponse(UA_Server *server, UA_SecureChannel *channel,
                          const UA_CreateSessionRequest *request,
                          UA_CreateSessionResponse *response) {
    if(!UA_SecureChannel_hasApplicationSecurity(channel))
        return UA_STATUSCODE_GOOD;

    const UA_SecurityPolicy *sp = channel->securityPolicy;
    void *cc = channel->channelContext;
    UA_SignatureData *signatureData = &response->serverSignature;

    /* Prepare the signature */
    const UA_SecurityPolicySignatureAlgorithm *signAlg = &sp->asymSignatureAlgorithm;
    size_t signatureSize = signAlg->getLocalSignatureSize(sp, cc);
    UA_StatusCode retval = UA_STATUSCODE_GOOD;
    /* OPC UA Part 4 v1.05.07: for SecurityPolicies with
     * secureChannelEnhancements = true, the algorithm field in
     * SignatureData shall be NULL or empty and receivers shall
     * ignore the value. */
    if(!sp->secureChannelEnhancements)
        retval = UA_String_copy(&signAlg->uri, &signatureData->algorithm);
    if(retval == UA_STATUSCODE_GOOD)
        retval = UA_ByteString_allocBuffer(&signatureData->signature,
                                           signatureSize);
    if(retval != UA_STATUSCODE_GOOD)
        return retval;

    /* Build the data to sign. */
    UA_ByteString dataToSign = UA_BYTESTRING_NULL;
    if(sp->secureChannelEnhancements) {
        /* Channel-bound v1.05.07 signature (see the cert-role table at
         * UA_SecureChannel_buildCreateSessionSignatureData). */
        retval = UA_SecureChannel_buildCreateSessionSignatureData(
            channel, &request->clientNonce, &response->serverNonce,
            &sp->localCertificate, &channel->remoteCertificate, &dataToSign);
    } else {
        retval = UA_ByteString_allocBuffer(&dataToSign,
            request->clientCertificate.length + request->clientNonce.length);
        if(retval == UA_STATUSCODE_GOOD) {
            memcpy(dataToSign.data, request->clientCertificate.data,
                   request->clientCertificate.length);
            memcpy(dataToSign.data + request->clientCertificate.length,
                   request->clientNonce.data, request->clientNonce.length);
        }
    }
    if(retval != UA_STATUSCODE_GOOD)
        return retval; /* signatureData->signature is cleaned up with the response */

    retval = signAlg->sign(sp, cc, &dataToSign, &signatureData->signature);

    /* Clean up */
    UA_ByteString_clear(&dataToSign);
    return retval;
}

static UA_StatusCode
createCheckSessionAuthSecurityPolicyContext(UA_Server *server, UA_Session *session,
                                            UA_SecurityPolicy *sp, const char *logPrefix,
                                            const UA_ByteString remoteCertificate) {
    /* The session is already "taken" by a different SecurityPolicy */
    if(session->sessionSp && session->sessionSp != sp) {
        UA_LOG_ERROR_SESSION(server->config.logging, session,
                             "%s: Cannot instantiate SecurityPolicyContext %S for the "
                             "Session. A different SecurityPolicy %S is "
                             "already in place", logPrefix, sp->policyUri,
                             session->sessionSp->policyUri);
        return UA_STATUSCODE_BADSECURITYPOLICYREJECTED;
    }
    session->sessionSp = sp;

    /* Existing SecurityPolicy context, check for the identical remote
     * certificate */
    UA_StatusCode res = UA_STATUSCODE_GOOD;
    if(session->sessionSpContext) {
        res = sp->compareCertificate(sp, session->sessionSpContext, &remoteCertificate);
        if(res != UA_STATUSCODE_GOOD) {
            UA_LOG_ERROR_SESSION(server->config.logging, session,
                                 "%s: The client tries to use a different certificate "
                                 "for authentication", logPrefix);
        }
        return res;
    }

    /* Instantiate a new context if we can. Otherwise operate without a channel
     * context. That is possible for asymmetric decryption with RSA which
     * requires only the local certificate. But ECC won't work. */
    if(remoteCertificate.length > 0) {
        res = sp->newChannelContext(sp, &remoteCertificate,
                                    &session->sessionSpContext);
        if(res != UA_STATUSCODE_GOOD) {
            UA_LOG_ERROR_SESSION(server->config.logging, session,
                                 "%s: Could not use the supplied certificate "
                                 "to instantiate the SecurityPolicy %S for the "
                                 "validation of the UserIdentityToken",
                                 logPrefix, sp->policyUri);
        }
    }
    return res;
}

/* The client requests a server ephemeral ECDH key by adding an "ECDHPolicyUri"
 * entry to the request's AdditionalHeader (an AdditionalParametersType). The
 * server must return its ECDHKey only when this was requested. */
static UA_Boolean
clientRequestedEphemeralKey(const UA_ExtensionObject *additionalHeader) {
    if(additionalHeader->encoding != UA_EXTENSIONOBJECT_DECODED &&
       additionalHeader->encoding != UA_EXTENSIONOBJECT_DECODED_NODELETE)
        return false;
    if(additionalHeader->content.decoded.type !=
       &UA_TYPES[UA_TYPES_ADDITIONALPARAMETERSTYPE])
        return false;
    const UA_AdditionalParametersType *ap = (const UA_AdditionalParametersType*)
        additionalHeader->content.decoded.data;
    UA_String ecdhPolicyUri = UA_STRING("ECDHPolicyUri");
    for(size_t i = 0; i < ap->parametersSize; i++) {
        if(ap->parameters[i].key.namespaceIndex == 0 &&
           UA_String_equal(&ap->parameters[i].key.name, &ecdhPolicyUri))
            return true;
    }
    return false;
}

static UA_StatusCode
addEphemeralKeyAdditionalHeader(UA_Server *server, UA_Session *session,
                                UA_ExtensionObject *ah) {
    UA_assert(session->sessionSp && session->sessionSpContext);
    UA_SecurityPolicy *sp = session->sessionSp;
    void *spContext = session->sessionSpContext;
    if(!sp->generateEphemeralKey)
        return UA_STATUSCODE_BADSECURITYPOLICYREJECTED;

    /* Allocate additional parameters */
    UA_AdditionalParametersType *ap = UA_AdditionalParametersType_new();
    if(!ap)
        return UA_STATUSCODE_BADOUTOFMEMORY;

    /* Set the additional parameters in the additional header. They also get
     * cleaned up from there in the error case. */
    UA_ExtensionObject_setValue(ah, ap, &UA_TYPES[UA_TYPES_ADDITIONALPARAMETERSTYPE]);

    /* UA_KeyValueMap has the identical layout. And better helper methods. */
    UA_KeyValueMap *map = (UA_KeyValueMap*)ap;

    /* Add the PolicyUri to the map */
    UA_StatusCode res =
        UA_KeyValueMap_setScalar(map, UA_QUALIFIEDNAME(0, "ECDHPolicyUri"),
                                 &sp->policyUri, &UA_TYPES[UA_TYPES_STRING]);
    if(res != UA_STATUSCODE_GOOD)
        return res;

    /* Initialize the EphemeralKey on the stack */
    UA_EphemeralKeyType ephKey;
    UA_EphemeralKeyType_init(&ephKey);

    /* Allocate the ephemeral public key buffer. */
    res = UA_ByteString_allocBuffer(&ephKey.publicKey, sp->nonceLength);
    if(res != UA_STATUSCODE_GOOD)
        return res;

    /* Allocate the signature buffer */
    size_t signatureSize =
        sp->asymSignatureAlgorithm.getLocalSignatureSize(sp, spContext);
    res = UA_ByteString_allocBuffer(&ephKey.signature, signatureSize);
    if(res != UA_STATUSCODE_GOOD) {
        UA_EphemeralKeyType_clear(&ephKey);
        return res;
    }

    /* Generate the ephemeral key and signature */
    res = sp->generateEphemeralKey(sp, spContext, &ephKey.publicKey);
    if(res == UA_STATUSCODE_GOOD)
        res = sp->asymSignatureAlgorithm.sign(sp, spContext, &ephKey.publicKey,
                                              &ephKey.signature);

    /* Add the EphemeralKey to the map (deep copy) */
    if(res == UA_STATUSCODE_GOOD)
        res = UA_KeyValueMap_setScalar(map, UA_QUALIFIEDNAME(0, "ECDHKey"),
                                       &ephKey, &UA_TYPES[UA_TYPES_EPHEMERALKEYTYPE]);
    UA_EphemeralKeyType_clear(&ephKey);
    return res;
}

/* Remove the oldest Session that has not completed ActivateSession yet. Such
 * a Session is not yet an authenticated client and, like an un-activated
 * Session pinning a SecureChannel, must not be allowed to exhaust the Session
 * table and block CreateSession for everyone else. The list is ordered
 * newest-first, so keep scanning to the end to find the oldest match. */
static UA_Boolean
purgeOldestUnactivatedSession(UA_Server *server) {
    session_list_entry *sentry, *oldest = NULL;
    LIST_FOREACH(sentry, &server->sessions, pointers) {
        if(sentry->session.state == UA_SESSIONSTATE_CREATE_REQUESTED ||
           sentry->session.state == UA_SESSIONSTATE_CREATED)
            oldest = sentry;
    }
    if(!oldest)
        return false;
    UA_LOG_INFO_SESSION(server->config.logging, &oldest->session,
                        "Session was purged since maxSessions was reached "
                        "and the Session was not yet activated");
    UA_Session_remove(server, &oldest->session, UA_SHUTDOWNREASON_PURGE);
    return true;
}

static UA_StatusCode
ensureSessionCapacity(UA_Server *server, UA_SecureChannel *channel) {
    if(server->config.maxSessions != 0 &&
       server->sessionCount >= server->config.maxSessions &&
       !purgeOldestUnactivatedSession(server)) {
        if(channel) {
            UA_LOG_WARNING_CHANNEL(
                server->config.logging, channel,
                "CreateSession: Rejecting Session creation because the configured "
                "Session resource limit has been reached (%u active, limit %u)",
                (unsigned)server->sessionCount,
                (unsigned)server->config.maxSessions);
        } else {
            UA_LOG_WARNING(
                server->config.logging, UA_LOGCATEGORY_SESSION,
                "CreateSession: Rejecting Session creation because the configured "
                "Session resource limit has been reached (%u active, limit %u)",
                (unsigned)server->sessionCount,
                (unsigned)server->config.maxSessions);
        }
        return UA_STATUSCODE_BADTOOMANYSESSIONS;
    }
    return UA_STATUSCODE_GOOD;
}

/* A network request supplies its timeout and gets an authentication token.
 * A local session is activated here and can only be looked up by session id. */
static UA_StatusCode
createSession(UA_Server *server, UA_SecureChannel *channel,
              const UA_CreateSessionRequest *request, void *context,
              const UA_KeyValueMap *attributes, UA_Session **session) {
    UA_LOCK_ASSERT(&server->serviceMutex);

    if(server->state == UA_LIFECYCLESTATE_STOPPING ||
       (request && server->state == UA_LIFECYCLESTATE_STOPPED))
        return UA_STATUSCODE_BADSHUTDOWN;

    /* Reject excess network requests before allocating a session. */
    if(request) {
        UA_StatusCode res = ensureSessionCapacity(server, channel);
        if(res != UA_STATUSCODE_GOOD)
            return res;
    }

    session_list_entry *newentry = (session_list_entry*)
        UA_calloc(1, sizeof(session_list_entry));
    if(!newentry)
        return UA_STATUSCODE_BADOUTOFMEMORY;

    /* Initialize the Session */
    UA_Session *created = &newentry->session;
    UA_Session_init(created);
    created->context = context;

    /* Only reclaim a pending client's slot once the local session is ready.
     * Invalid attributes must leave existing sessions untouched. */
    if(!request) {
        UA_StatusCode res = UA_STATUSCODE_GOOD;
        if(attributes)
            res = UA_Session_initAttributes(server, created, attributes);
        if(res == UA_STATUSCODE_GOOD)
            res = ensureSessionCapacity(server, NULL);
        if(res != UA_STATUSCODE_GOOD) {
            UA_Session_clear(created, server);
            UA_free(newentry);
            return res;
        }
    }

    do {
        created->sessionId = UA_NODEID_GUID(1, UA_Guid_random());
    } while(ZIP_FIND(UA_SessionIdTree, &server->sessionsById, &created->sessionId));
    if(request) {
        do {
            created->authenticationToken = UA_NODEID_GUID(1, UA_Guid_secureRandom());
        } while(ZIP_FIND(UA_SessionTokenTree, &server->sessionsByToken,
                         &created->authenticationToken));
        ZIP_INSERT(UA_SessionTokenTree, &server->sessionsByToken, newentry);
        created->timeout = server->config.maxSessionTimeout;
        if(request->requestedSessionTimeout <= created->timeout &&
           request->requestedSessionTimeout > 0)
            created->timeout = request->requestedSessionTimeout;
        if(channel)
            UA_Session_attachToSecureChannel(server, created, channel);
        UA_EventLoop *el = server->config.eventLoop;
        UA_Session_updateLifetime(created, el->dateTime_now(el), el->dateTime_nowMonotonic(el));
    } else {
        created->validTill = UA_INT64_MAX;
        created->state = UA_SESSIONSTATE_ACTIVATED;
        server->activeSessionCount++;
        server->serverDiagnosticsSummary.cumulatedSessionCount++;
    }

    /* Add to the server */
    LIST_INSERT_HEAD(&server->sessions, newentry, pointers);
    ZIP_INSERT(UA_SessionIdTree, &server->sessionsById, newentry);
    server->sessionCount++;

    /* A callback may close this session, even before the EventLoop is running. */
    newentry->notifyingCreation = true;
    notifySession(server, created, UA_APPLICATIONNOTIFICATIONTYPE_SESSION_CREATED);
    if(!request && created->state == UA_SESSIONSTATE_ACTIVATED)
        notifySession(server, created, UA_APPLICATIONNOTIFICATIONTYPE_SESSION_ACTIVATED);
    newentry->notifyingCreation = false;
    if(created->state == UA_SESSIONSTATE_CLOSED) {
        if(newentry->cleanupAfterPop)
            finishSessionCleanup(server, newentry);
        return UA_STATUSCODE_BADSESSIONCLOSED;
    }

    *session = created;
    return UA_STATUSCODE_GOOD;
}

UA_StatusCode
UA_Session_create(UA_Server *server, UA_SecureChannel *channel,
                  const UA_CreateSessionRequest *request, UA_Session **session) {
    UA_assert(request);
    return createSession(server, channel, request, NULL, NULL, session);
}

UA_StatusCode
UA_Server_createSession(UA_Server *server, void *sessionContext,
                        const UA_KeyValueMap *attributes, UA_NodeId *outSessionId) {
    if(!server || !outSessionId || (attributes && attributes->mapSize && !attributes->map))
        return UA_STATUSCODE_BADINVALIDARGUMENT;
    lockServer(server);
    UA_Session *session;
    UA_StatusCode res = createSession(server, NULL, NULL, sessionContext, attributes, &session);
    if(res == UA_STATUSCODE_GOOD)
        *outSessionId = session->sessionId; /* Guid NodeId */
    unlockServer(server);
    return res;
}

/* UACP exchanges the ApplicationInstanceCertificate in the asymmetric OPN
 * header. Direct HTTP has no OPN exchange; its application certificate first
 * arrives in CreateSession and is independent of the TLS peer certificate. */
static UA_Boolean
applicationCertificateBoundToSecureChannel(const UA_SecureChannel *channel) {
    return channel->transport == UA_SECURECHANNEL_TRANSPORT_UACP;
}

/* The client certificate that authenticates the SecureChannel. Empty for
 * SecurityPolicy#None, where a certificate sent by the client is not used. */
static UA_ByteString
getChannelCertificate(const UA_SecureChannel *channel) {
    if(!UA_SecureChannel_hasApplicationSecurity(channel))
        return UA_BYTESTRING_NULL;
    return getLeafCertificate(channel->remoteCertificate);
}

/* Part 4, 5.7.3.1: When a Session is moved to a different SecureChannel, the
 * Certificate, SecurityPolicy and SecurityMode have to be the same as for the
 * original SecureChannel. */
static UA_StatusCode
checkNewSecureChannel(const UA_Session *session, const UA_SecureChannel *channel) {
    if(channel->securityPolicy != session->channelSp ||
       channel->securityMode != session->channelSecurityMode)
        return UA_STATUSCODE_BADSECURITYPOLICYREJECTED;
    UA_ByteString certificate = getChannelCertificate(channel);
    if(!UA_ByteString_equal(&certificate, &session->channelCertificate))
        return UA_STATUSCODE_BADSECURITYCHECKSFAILED;
    return UA_STATUSCODE_GOOD;
}

static void
Service_CreateSession_inner(UA_Server *server, UA_SecureChannel *channel,
                            const UA_CreateSessionRequest *request,
                            UA_CreateSessionResponse *response,
                            UA_Session **outSession) {
    UA_LOCK_ASSERT(&server->serviceMutex);
    UA_LOG_DEBUG_CHANNEL(server->config.logging, channel, "CreateSession");

    void *cc = channel->channelContext;
    UA_SecurityPolicy *sp = channel->securityPolicy;
    UA_ResponseHeader *rh = &response->responseHeader;
    UA_assert(sp != NULL);

    /* Part 4: In many cases, the Certificates used to establish the
     * SecureChannel will be the ApplicationInstanceCertificates. However, some
     * Communication Stacks might not support Certificates that are specific to
     * a single application. Instead, they expect all communication to be
     * secured with a Certificate specific to a user or the entire machine. For
     * this reason, OPC UA Applications will need to exchange their
     * ApplicationInstanceCertificates when creating a Session.
     *
     * However Part 6 requires that the asymmetric algorithm security header
     * contains the "X.509 v3 Certificate assigned to the sending application
     * Instance." So we assume that the SecureChannel was created with the same
     * ApplicationInstanceCertificate. This may change in the future for
     * additional transport types. */
    if(applicationCertificateBoundToSecureChannel(channel) &&
       (channel->securityMode == UA_MESSAGESECURITYMODE_SIGN ||
        channel->securityMode == UA_MESSAGESECURITYMODE_SIGNANDENCRYPT)) {

        /* Compare the clientCertificate with the remoteCertificate of the
         * channel.
         *
         * Both the clientCertificate of this request and the remoteCertificate
         * of the channel may contain a partial or a complete certificate chain.
         * The compareCertificate function will compare the first certificate of
         * each chain. The end certificate shall be located first in the chain
         * according to the OPC UA specification Part 6 (1.04), chapter 6.2.3.*/
        UA_StatusCode res = sp->compareCertificate(sp, cc, &request->clientCertificate);
        if(res != UA_STATUSCODE_GOOD) {
            UA_LOG_ERROR_CHANNEL(server->config.logging, channel,
                                 "CreateSession: The client uses a different "
                                 "certificate for SecureChannel and Session");
            server->serverDiagnosticsSummary.securityRejectedSessionCount++;
            server->serverDiagnosticsSummary.rejectedSessionCount++;
            rh->serviceResult = UA_STATUSCODE_BADCERTIFICATEINVALID;
            return;
        }
    }

    /* Check the client certificate and ApplicationDescription. It was already
     * checked for the SecureChannel. But here we use the Session
     * CertificateGroup and we now also have the ApplicationDescription to check
     * the ApplicationUri.
     *
     * Per OPC UA Part 4, Section 5.6.2.2: "If the securityPolicyUri is None,
     * the Server shall ignore the ApplicationInstanceCertificate." */
    if(channel->securityPolicy->policyType == UA_SECURITYPOLICYTYPE_NONE) {
        if(request->clientCertificate.length > 0) {
            UA_LOG_WARNING_CHANNEL(server->config.logging, channel,
                                   "CreateSession: Ignoring client certificate "
                                   "on SecurityPolicy None (Part 4, 5.6.2.2)");
        }
    } else if(request->clientCertificate.length > 0) {
        rh->serviceResult =
            validateCertificate(server, &server->config.secureChannelPKI,
                                channel->securityPolicy,
                                channel, NULL, "CreateSession",
                                &request->clientDescription,
                                request->clientCertificate);
        if(rh->serviceResult != UA_STATUSCODE_GOOD) {
            server->serverDiagnosticsSummary.securityRejectedSessionCount++;
            server->serverDiagnosticsSummary.rejectedSessionCount++;
            return;
        }
    }

    /* According to the spec, the (session) ClientNonce needs a length between
     * 32 and 128 bytes inclusive. This is the application nonce length and is
     * independent of the SecurityPolicy's SecureChannel nonce length (for ECC
     * policies that is the 64-byte ephemeral key, which is NOT the session
     * nonce). */
    if(channel->securityPolicy->policyType != UA_SECURITYPOLICYTYPE_NONE &&
       (request->clientNonce.length < 32 || request->clientNonce.length > 128)) {
        UA_LOG_ERROR_CHANNEL(server->config.logging, channel,
                             "CreateSession: The nonce provided by the client "
                             "has the wrong length");
        server->serverDiagnosticsSummary.securityRejectedSessionCount++;
        server->serverDiagnosticsSummary.rejectedSessionCount++;
        rh->serviceResult = UA_STATUSCODE_BADNONCEINVALID;
        return;
    }

    /* Create the Session */
    UA_Session *newSession = NULL;
    rh->serviceResult = UA_Session_create(server, channel, request, &newSession);
    if(rh->serviceResult != UA_STATUSCODE_GOOD) {
        server->serverDiagnosticsSummary.rejectedSessionCount++;
        return;
    }

    /* If the session name is empty, use the generated SessionId */
    rh->serviceResult |= UA_String_copy(&request->sessionName,
                                        &newSession->sessionName);
    if(newSession->sessionName.length == 0)
        rh->serviceResult |= UA_NodeId_print(&newSession->sessionId,
                                             &newSession->sessionName);

    /* Configure the Session */
    newSession->maxResponseMessageSize = request->maxResponseMessageSize;
    newSession->maxRequestMessageSize = channel->config.localMaxMessageSize;
    rh->serviceResult |= UA_ApplicationDescription_copy(&request->clientDescription,
                                                        &newSession->clientDescription);

    /* The SecureChannel certificate must correspond to the client's
     * ApplicationCertificate. But for unencrypted SecureChannels we store the
     * certificate directly in the Session. We need it later when an encrypted
     * UserIdentityToken is sent over an unencrypted SecureChannel. */
    if(channel->remoteCertificate.length == 0)
        rh->serviceResult |= UA_ByteString_copy(&request->clientCertificate,
                                                &newSession->clientCertificate);

    /* Retain the security of the SecureChannel for ActivateSession on a
     * different SecureChannel */
    newSession->channelSp = sp;
    newSession->channelSecurityMode = channel->securityMode;
    UA_ByteString channelCertificate = getChannelCertificate(channel);
    rh->serviceResult |= UA_ByteString_copy(&channelCertificate,
                                            &newSession->channelCertificate);

    /* Retain the clientNonce for the v1.05.07 channel-bound
     * ActivateSession ClientSignature verification
     * (secureChannelEnhancements). */
    rh->serviceResult |= UA_ByteString_copy(&request->clientNonce,
                                            &newSession->clientNonce);

#ifdef UA_ENABLE_DIAGNOSTICS
    rh->serviceResult |= UA_String_copy(&request->serverUri,
                                        &newSession->diagnostics.serverUri);
    rh->serviceResult |= UA_String_copy(&request->endpointUrl,
                                        &newSession->diagnostics.endpointUrl);
#endif

    if(rh->serviceResult != UA_STATUSCODE_GOOD) {
        UA_LOG_ERROR_CHANNEL(server->config.logging, channel,
                             "CreateSession: Could not create new session (%s)",
                             UA_StatusCode_name(rh->serviceResult));
        UA_Session_remove(server, newSession, UA_SHUTDOWNREASON_REJECT);
        return;
    }

    /* Get the SecurityPolicy for UserToken encryption and instantiate it. The
     * same selection is done for the local endpoints in
     * updateEndpointUserIdentityToken. Don't mix RSA/ECC between channel and
     * authentication. */
    UA_SecurityPolicy *sessionSp = NULL;
    if(request->clientCertificate.length > 0) {
        if(channel->securityMode == UA_MESSAGESECURITYMODE_NONE)
            sessionSp = getDefaultEncryptedSecurityPolicy(server, sp->policyType);
        else
            sessionSp = sp;
    }
    if(sessionSp) {
        rh->serviceResult =
            createCheckSessionAuthSecurityPolicyContext(server, newSession,
                                                        sessionSp, "CreateSession",
                                                        request->clientCertificate);

        /* The client certificate is ignored for SecurityPolicy None. So an
         * unusable certificate must not reject the Session. Continue as if no
         * certificate was sent. The RSA-based policies that are selected on top
         * of SecurityPolicy None don't need it to decrypt the
         * UserIdentityToken. */
        if(rh->serviceResult != UA_STATUSCODE_GOOD &&
           rh->serviceResult != UA_STATUSCODE_BADOUTOFMEMORY &&
           channel->securityPolicy->policyType == UA_SECURITYPOLICYTYPE_NONE) {
            UA_LOG_WARNING_SESSION(server->config.logging, newSession,
                                   "CreateSession: Ignoring the unusable client "
                                   "certificate on SecurityPolicy None");
            UA_ByteString_clear(&newSession->clientCertificate);
            rh->serviceResult = UA_STATUSCODE_GOOD;
        }

        if(rh->serviceResult != UA_STATUSCODE_GOOD) {
            UA_Session_remove(server, newSession, UA_SHUTDOWNREASON_REJECT);
            return;
        }
    }

    /* Generate the nonce. This uses the session-SecurityPolicy if defined.
     * Otherwise the SecurityPolicy of the SecureChannel. */
    rh->serviceResult = UA_Session_generateNonce(newSession);
    if(rh->serviceResult != UA_STATUSCODE_GOOD) {
        UA_LOG_ERROR_CHANNEL(server->config.logging, channel,
                             "CreateSession: Could not create the server nonce (%s)",
                             UA_StatusCode_name(rh->serviceResult));
        UA_Session_remove(server, newSession, UA_SHUTDOWNREASON_REJECT);
        return;
    }

    /* If an ECC policy, create an ephemeral key to be returned in the response.
     * The private part of the ephemeral key is persisted in the
     * Session-SecurityPolicy context. Until it gets overridden during
     * ActivateSession. */
    if(sessionSp && UA_SecurityPolicy_isEcc(sessionSp) &&
       clientRequestedEphemeralKey(&request->requestHeader.additionalHeader)) {
        rh->serviceResult = addEphemeralKeyAdditionalHeader(server, newSession,
                                                            &rh->additionalHeader);
        if(rh->serviceResult != UA_STATUSCODE_GOOD) {
            UA_LOG_ERROR_CHANNEL(server->config.logging, channel,
                                 "CreateSession: Could not prepare the ephemeral key (%s)",
                                 UA_StatusCode_name(rh->serviceResult));
            UA_Session_remove(server, newSession, UA_SHUTDOWNREASON_REJECT);
            return;
        }
    }

    /* Prepare the response */
    response->sessionId = newSession->sessionId;
    response->revisedSessionTimeout = (UA_Double)newSession->timeout;
    response->authenticationToken = newSession->authenticationToken;
    rh->serviceResult |= UA_ByteString_copy(&newSession->serverNonce,
                                            &response->serverNonce);
    /* The CreateSessionResponse carries the Server's application instance
     * certificate so the Client can encrypt the UserIdentityToken with it. This
     * is needed even on a #None SecureChannel when the user token is encrypted
     * "on top" (sessionSp is then the user-token encryption policy, whose
     * localCertificate is the Server certificate; the #None channel policy has
     * no certificate). So copy it whenever a session-auth SecurityPolicy was
     * instantiated, regardless of the channel SecurityMode. */
    if(sessionSp)
        rh->serviceResult |= UA_ByteString_copy(&sessionSp->localCertificate,
                                                &response->serverCertificate);

    /* Copy the server's endpointdescriptions into the response */
    rh->serviceResult |= setCurrentEndpointsArray(server, request->endpointUrl,
                                                  NULL, 0,
                                                  &response->serverEndpoints,
                                                  &response->serverEndpointsSize);

    /* Part 4, 5.7.2.2: "If the securityPolicyUri is None and none of the
     * UserTokenPolicies requires encryption, the Server shall not send an
     * ApplicationInstanceCertificate". Conversely, the certificate must be sent
     * if one of the UserTokenPolicies requires encryption. Also when the Client
     * provided no certificate (and no sessionSp was instantiated above). Use
     * the same certificate the GetEndpoints response announces for that. */
    if(response->serverCertificate.length == 0 &&
       sp->policyType == UA_SECURITYPOLICYTYPE_NONE) {
        for(size_t i = 0; i < response->serverEndpointsSize; i++) {
            const UA_EndpointDescription *ed = &response->serverEndpoints[i];
            if(!UA_String_equal(&ed->securityPolicyUri, &sp->policyUri))
                continue;
            const UA_ByteString *encCert =
                getUserTokenEncryptionCertificate(server, ed);
            if(!encCert)
                continue;
            rh->serviceResult |=
                UA_ByteString_copy(encCert, &response->serverCertificate);
            break;
        }
    }

    if(rh->serviceResult != UA_STATUSCODE_GOOD) {
        UA_LOG_ERROR_CHANNEL(server->config.logging, channel,
                             "CreateSession: Could not prepare the response (%s)",
                             UA_StatusCode_name(rh->serviceResult));
        UA_Session_remove(server, newSession, UA_SHUTDOWNREASON_REJECT);
        return;
    }

    /* Sign the signature */
    rh->serviceResult |=
        signCreateSessionResponse(server, channel, request, response);
    if(rh->serviceResult != UA_STATUSCODE_GOOD) {
        UA_Session_remove(server, newSession, UA_SHUTDOWNREASON_REJECT);
        UA_LOG_ERROR_CHANNEL(server->config.logging, channel,
                             "CreateSession: Could not sign the response (%s)",
                             UA_StatusCode_name(rh->serviceResult));
        return;
    }

#ifdef UA_ENABLE_DIAGNOSTICS
    UA_EventLoop *el = server->config.eventLoop;
    newSession->diagnostics.clientConnectionTime = el->dateTime_now(el);
    newSession->diagnostics.clientLastContactTime =
        newSession->diagnostics.clientConnectionTime;

    /* Create the object in the information model */
    if(pushSession(server, &server->adminSession) == UA_STATUSCODE_GOOD) {
        UA_WITH_NODEOWNER(server, UA_NODEOWNER_SERVER, createSessionObject(server, newSession));
        popSession(server);
    }
#endif

    UA_LOG_INFO_SESSION(server->config.logging, newSession, "Session created");

    /* Return the created Session */
    *outSession = newSession;
}

UA_Boolean
Service_CreateSession(UA_Server *server,
                      const void *request_, void *response_) {
    UA_SecureChannel *channel = server->currentRequest.channel;
    const UA_CreateSessionRequest *request = (const UA_CreateSessionRequest*)request_;
    UA_CreateSessionResponse *response = (UA_CreateSessionResponse*)response_;
    /* Call the inner implementation */
    UA_Session *session = NULL;
    Service_CreateSession_inner(server, channel, request, response, &session);

    /* Create the Audit Event */
#ifdef UA_ENABLE_AUDITING
    auditCreateSessionEvent(server, channel, session, request, response);
#endif
    return true;
}

static UA_StatusCode
checkCertificateSignature(const UA_Server *server, const UA_SecurityPolicy *tokenSp,
                          void *channelContext, const UA_ByteString *serverNonce,
                          const UA_SignatureData *signature,
                          const bool isUserTokenSignature, bool allowEmptyLocalCert) {
    UA_assert(tokenSp != NULL);

    /* Check for zero signature length */
    if(signature->signature.length == 0) {
        if(isUserTokenSignature)
            return UA_STATUSCODE_BADUSERSIGNATUREINVALID;
        return UA_STATUSCODE_BADAPPLICATIONSIGNATUREINVALID;
    }

    /* The client signs the leaf certificate followed by the server nonce. */
    UA_ByteString localCertificate = getLeafCertificate(tokenSp->localCertificate);
    UA_ByteString dataToVerify;
    size_t dataToVerifySize = localCertificate.length + serverNonce->length;
    UA_StatusCode res = UA_ByteString_allocBuffer(&dataToVerify, dataToVerifySize);
    if(res != UA_STATUSCODE_GOOD)
        return res;

    if(localCertificate.length > 0)
        memcpy(dataToVerify.data, localCertificate.data, localCertificate.length);
    memcpy(dataToVerify.data + localCertificate.length, serverNonce->data, serverNonce->length);

 check_certificate:
    res = tokenSp->asymSignatureAlgorithm.
        verify(tokenSp, channelContext, &dataToVerify, &signature->signature);
    if(res != UA_STATUSCODE_GOOD) {
        if(isUserTokenSignature)
            res = UA_STATUSCODE_BADUSERSIGNATUREINVALID;
        else
            res = UA_STATUSCODE_BADAPPLICATIONSIGNATUREINVALID;
    }

    if(dataToVerify.data != serverNonce->data)
        UA_ByteString_clear(&dataToVerify);

    /* Workaround: If the SecureChannel is #None, the client might have used the
     * ApplicationInstanceCertificate of the server (maybe it was in the
     * EndpointDescription) or not. If the MessageSecurityMode is #None, then
     * retry with an empty server certificate. */
    if(res != UA_STATUSCODE_GOOD && localCertificate.length > 0 && allowEmptyLocalCert) {
        localCertificate = UA_BYTESTRING_NULL;
        dataToVerify = *serverNonce;
        goto check_certificate;
    }

    return res;
}

/* Always sets tokenSp (default: SecurityPolicy of the channel) */
static const UA_UserTokenPolicy *
selectTokenPolicy(UA_Server *server, UA_SecureChannel *channel,
                  UA_Session *session, const UA_ExtensionObject *identityToken,
                  const UA_EndpointDescription *ed,
                  UA_SecurityPolicy **tokenSp) {
    /* If no UserTokenPolicies are configured in the endpoint, then use
     * those configured in the AccessControl plugin. */
    size_t identPoliciesSize = ed->userIdentityTokensSize;
    const UA_UserTokenPolicy *identPolicies = ed->userIdentityTokens;
    if(identPoliciesSize == 0) {
        identPoliciesSize = server->config.accessControl.userTokenPoliciesSize;
        identPolicies = server->config.accessControl.userTokenPolicies;
    }

    /* Match the UserTokenType */
    const UA_DataType *tokenDataType = identityToken->content.decoded.type;
    for(size_t j = 0; j < identPoliciesSize; j++) {
        const UA_UserTokenPolicy *pol = &identPolicies[j];

        /* Part 4, Section 5.6.3.2, Table 17: A NULL or empty
         * UserIdentityToken should be treated as Anonymous */
        if(identityToken->encoding == UA_EXTENSIONOBJECT_ENCODED_NOBODY &&
           pol->tokenType == UA_USERTOKENTYPE_ANONYMOUS) {
            *tokenSp = channel->securityPolicy;
            return pol;
        }

        /* Expect decoded content if not anonymous */
        if(!tokenDataType)
            continue;

        /* Match the DataType of the provided token with the policy */
        switch(pol->tokenType) {
        case UA_USERTOKENTYPE_ANONYMOUS:
            if(tokenDataType != &UA_TYPES[UA_TYPES_ANONYMOUSIDENTITYTOKEN])
                continue;
            break;
        case UA_USERTOKENTYPE_USERNAME:
            if(tokenDataType != &UA_TYPES[UA_TYPES_USERNAMEIDENTITYTOKEN])
                continue;
            break;
        case UA_USERTOKENTYPE_CERTIFICATE:
            if(tokenDataType != &UA_TYPES[UA_TYPES_X509IDENTITYTOKEN])
                continue;
            break;
        case UA_USERTOKENTYPE_ISSUEDTOKEN:
            if(tokenDataType != &UA_TYPES[UA_TYPES_ISSUEDIDENTITYTOKEN])
                continue;
            break;
        default:
            continue;
        }

        /* All valid token data types start with a string policyId. Casting
         * to anonymous hence works for all of them. */
        UA_AnonymousIdentityToken *token = (UA_AnonymousIdentityToken*)
            identityToken->content.decoded.data;

        UA_SecurityPolicy *candidateSp;
        if(ed->userIdentityTokensSize > 0) {
            /* Manually configured IDs are opaque and advertised verbatim,
             * even when they contain a '#'. */
            if(!UA_String_equal(&token->policyId, &pol->policyId))
                continue;
            /* The anonymous token has no credentials and is neither signed nor
             * encrypted (Part 4 v1.05, 7.40.3). So don't require the
             * SecurityPolicy that can be defined for it. */
            candidateSp = (pol->securityPolicyUri.length > 0 &&
                           pol->tokenType != UA_USERTOKENTYPE_ANONYMOUS) ?
                getSecurityPolicyByUri(server, &pol->securityPolicyUri) :
                channel->securityPolicy;
        } else {
            /* GetEndpoints appends the mode and policy to generated IDs. */
            if(pol->policyId.length > token->policyId.length)
                continue;
            UA_String policyPrefix = token->policyId;
            policyPrefix.length = pol->policyId.length;
            if(!UA_String_equal(&policyPrefix, &pol->policyId))
                continue;
            UA_String postfix = securityPolicyUriPostfix(token->policyId);
            candidateSp = getSecurityPolicyByPostfix(server, postfix);
        }
        if(!candidateSp) {
            UA_LOG_WARNING_SESSION(server->config.logging, session,
                                   "ActivateSession: The UserTokenPolicy of "
                                   "the endpoint defines an unknown "
                                   "SecurityPolicy %S",
                                   pol->securityPolicyUri);
            continue;
        }

        /* A non-anonymous authentication token is transmitted over an
         * unencrypted SecureChannel */
        if(pol->tokenType != UA_USERTOKENTYPE_ANONYMOUS &&
           channel->securityMode != UA_MESSAGESECURITYMODE_SIGNANDENCRYPT &&
           channel->securityPolicy->policyType == UA_SECURITYPOLICYTYPE_NONE &&
           candidateSp->policyType == UA_SECURITYPOLICYTYPE_NONE) {
            /* Check if the allowNonePolicyPassword option is set.
             * But this exception only works for Username/Password. */
            if(!server->config.allowNonePolicyPassword ||
               pol->tokenType != UA_USERTOKENTYPE_USERNAME)
                continue;
        }

        /* Found a match policy */
        *tokenSp = candidateSp;
        return pol;
    }

    return NULL;
}

static void
selectEndpointAndTokenPolicy(UA_Server *server, UA_SecureChannel *channel,
                             UA_Session *session,
                             const UA_ExtensionObject *identityToken,
                             const UA_EndpointDescription **ed,
                             const UA_UserTokenPolicy **utp,
                             UA_SecurityPolicy **tokenSp) {
    UA_ServerConfig *sc = &server->config;
    for(size_t i = 0; i < sc->endpointsSize; ++i) {
        const UA_EndpointDescription *desc = &sc->endpoints[i];

        /* HTTPS transport confidentiality is represented as SignAndEncrypt
         * for the logical HTTP channel, independently of the mode configured
         * for the UACP endpoint template. */
        UA_MessageSecurityMode effectiveMode = desc->securityMode;
        if(channel->transport == UA_SECURECHANNEL_TRANSPORT_HTTP)
            effectiveMode = channel->securityMode;
        if(effectiveMode != channel->securityMode)
            continue;

        /* Match the SecurityPolicy of the endpoint with the current channel */
        if(!UA_String_equal(&desc->securityPolicyUri,
                            &channel->securityPolicy->policyUri))
            continue;

        /* Select the UserTokenPolicy from the Endpoint */
        *utp = selectTokenPolicy(server, channel, session,
                                 identityToken, desc, tokenSp);
        if(*utp) {
            /* Match found */
            *ed = desc;
            return;
        }
    }
}

static UA_StatusCode
hideX509IdentityTokenValidationStatus(UA_StatusCode status) {
    if(status == UA_STATUSCODE_GOOD)
        return UA_STATUSCODE_GOOD;
    return UA_STATUSCODE_BADIDENTITYTOKENREJECTED;
}

static UA_StatusCode
checkActivateSessionX509(UA_Server *server, UA_SecureChannel *channel, UA_Session *session,
                         const UA_SecurityPolicy *tokenSp, UA_X509IdentityToken* token,
                         const UA_SignatureData *tokenSignature) {
    /* The SecurityPolicy must not be None for the signature */
    if(tokenSp->policyType == UA_SECURITYPOLICYTYPE_NONE)
        return UA_STATUSCODE_BADIDENTITYTOKENINVALID;

    /* We need a channel context with the user certificate in order to reuse
     * the signature checking code. */
    void *tempChannelContext;
    UA_StatusCode res = tokenSp->newChannelContext(tokenSp, &token->certificateData,
                                                   &tempChannelContext);
    if(res != UA_STATUSCODE_GOOD) {
        UA_LOG_ERROR_SESSION(server->config.logging, session,
                             "ActivateSession: Failed to create a context "
                             "for the SecurityPolicy %S", tokenSp->policyUri);
        return res;
    }

    /* Check the user token signature. The channel-bound v1.05.07 layout (see
     * the cert-role table at UA_SecureChannel_buildUserTokenSignatureData) is
     * used only when BOTH the SecureChannel AND the user-token SecurityPolicy
     * are enhanced; a legacy RSA / old-ECC user token uses the legacy layout
     * even over an enhanced (AesGcm) SecureChannel. */
    if(channel->securityPolicy->secureChannelEnhancements &&
       tokenSp->secureChannelEnhancements) {
        if(tokenSignature->signature.length == 0) {
            res = UA_STATUSCODE_BADUSERSIGNATUREINVALID;
            goto out;
        }
        UA_ByteString dataToVerify = UA_BYTESTRING_NULL;
        res = UA_SecureChannel_buildUserTokenSignatureData(
            channel, &session->serverNonce, &session->clientNonce,
            &channel->securityPolicy->localCertificate,
            &channel->securityPolicy->localCertificate,
            &channel->remoteCertificate, &channel->remoteCertificate, &dataToVerify);
        if(res == UA_STATUSCODE_GOOD) {
            res = tokenSp->asymSignatureAlgorithm.verify(
                tokenSp, tempChannelContext, &dataToVerify, &tokenSignature->signature);
            if(res != UA_STATUSCODE_GOOD)
                res = UA_STATUSCODE_BADUSERSIGNATUREINVALID;
        }
        UA_ByteString_clear(&dataToVerify);
    } else {
        res = checkCertificateSignature(server, tokenSp, tempChannelContext, &session->serverNonce,
                                        tokenSignature, true,
                                        (channel->securityMode == UA_MESSAGESECURITYMODE_NONE));
    }
    if(res != UA_STATUSCODE_GOOD) {
        UA_LOG_ERROR_SESSION(server->config.logging, session,
                             "ActivateSession: User token signature check "
                             "failed with StatusCode %s", UA_StatusCode_name(res));
        goto out;
    }

    /* Validate the certificate against the SessionPKI */
    res = validateCertificate(server, &server->config.sessionPKI, tokenSp,
                              session->channel, session, "ActivateSession",
                              NULL, token->certificateData);
    res = hideX509IdentityTokenValidationStatus(res);

 out:
    /* Delete the temporary channel context */
    tokenSp->deleteChannelContext(tokenSp, tempChannelContext);
    return res;
}

static UA_StatusCode
decryptUserToken(UA_Server *server, UA_Session *session, UA_SecureChannel *channel,
                 UA_SecurityPolicy *tokenSp, UA_ByteString *token,
                 const UA_String encryptionAlgorithm) {
    /* Not encrypted */
    if(tokenSp->policyType == UA_SECURITYPOLICYTYPE_NONE) {
        if(channel->securityMode == UA_MESSAGESECURITYMODE_NONE)
            UA_LOG_WARNING_SESSION(server->config.logging, session,
                                   "ActivateSession: Processing an unencrypted "
                                   "UserToken. This is dangerous for the server "
                                   "to allow.");
        return UA_STATUSCODE_GOOD;
    }

    /* Test if the correct encryption algorithm is used. Note that some clients
     * don't set the EncryptionAlgorithmUri. Skip the check for those.*/
    if(encryptionAlgorithm.length > 0 &&
       !UA_String_equal(&tokenSp->asymEncryptionAlgorithm.uri,
                        &encryptionAlgorithm)) {
        UA_LOG_ERROR_SESSION(server->config.logging, session,
                             "ActivateSession: Encryption algorithm used "
                             "for the UserIdentityToken does not match "
                             "the endpoint");
        return UA_STATUSCODE_BADIDENTITYTOKENINVALID;
    }

    /* Try to create an instance of the authentication SecurityPolicy to decrypt
     * the UserIdentityToken. For RSA-based async encryption we don't need that. */
    UA_ByteString applicationCert = (channel->remoteCertificate.length > 0) ?
        channel->remoteCertificate : session->clientCertificate;
    UA_StatusCode res =
        createCheckSessionAuthSecurityPolicyContext(server, session, tokenSp,
                                                    "ActivateSession", applicationCert);
    if(res != UA_STATUSCODE_GOOD)
        return res;

    /* Decrypt the token. Differentiate between secret encryptions (ECC,
     * legacy).
     * TODO: Implement "modern" RSA secret encryption */
    if(UA_SecurityPolicy_isEcc(tokenSp)) {
        res = decryptUserTokenEcc(server->config.logging, channel,
                                session->sessionSp, session->sessionSpContext,
                                session->serverNonce, token);
    } else {
        res = decryptSecretLegacy(session->sessionSp, session->sessionSpContext,
                                  session->serverNonce, token);
    }
    if(res != UA_STATUSCODE_GOOD) {
        UA_LOG_ERROR_SESSION(server->config.logging, session,
                             "ActivateSession: Could not decrypt/"
                             "cryptographically validate the UserIdentityToken "
                             "with the StatusCode %s", UA_StatusCode_name(res));
    }
    return res;
}

static UA_StatusCode
getClientUserId(const UA_ExtensionObject *userIdentityToken,
                UA_UserTokenType tokenType, UA_String *clientUserId) {
    UA_String_init(clientUserId);
    if(tokenType == UA_USERTOKENTYPE_ANONYMOUS)
        return UA_STATUSCODE_GOOD;
    if(userIdentityToken->encoding < UA_EXTENSIONOBJECT_DECODED)
        return UA_STATUSCODE_BADIDENTITYTOKENINVALID;

    if(tokenType == UA_USERTOKENTYPE_USERNAME) {
        const UA_UserNameIdentityToken *userToken =
            (const UA_UserNameIdentityToken*)userIdentityToken->content.decoded.data;
        return UA_String_copy(&userToken->userName, clientUserId);
    }

    if(tokenType == UA_USERTOKENTYPE_CERTIFICATE) {
        const UA_X509IdentityToken *userCertToken =
            (const UA_X509IdentityToken*)userIdentityToken->content.decoded.data;
        UA_ByteString certificateData = userCertToken->certificateData;
        return UA_CertificateUtils_getSubjectName(&certificateData,
                                                  clientUserId);
    }

    /* Issued tokens have no generic stable identifier. Their token type still
     * distinguishes them from all other authentication mechanisms. */
    return UA_STATUSCODE_GOOD;
}

#define UA_SESSION_REJECT                                               \
    do {                                                                \
        UA_String_clear(&clientUserId);                                  \
        UA_ByteString_clear(&userCertificate);                           \
        server->serverDiagnosticsSummary.rejectedSessionCount++;        \
        return;                                                         \
    } while(0)

#define UA_SECURITY_REJECT                                              \
    do {                                                                \
        UA_String_clear(&clientUserId);                                  \
        UA_ByteString_clear(&userCertificate);                           \
        server->serverDiagnosticsSummary.securityRejectedSessionCount++; \
        server->serverDiagnosticsSummary.rejectedSessionCount++;        \
        return;                                                         \
    } while(0)

static void
Service_ActivateSession_inner(UA_Server *server, UA_SecureChannel *channel,
                              UA_Session *session,
                              const UA_ActivateSessionRequest *req,
                              UA_ActivateSessionResponse *resp) {
    UA_LOCK_ASSERT(&server->serviceMutex);
    UA_ResponseHeader *rh = &resp->responseHeader;
    UA_String clientUserId = UA_STRING_NULL;
    UA_ByteString userCertificate = UA_BYTESTRING_NULL;

    if(!session) {
        UA_LOG_ERROR_CHANNEL(server->config.logging, channel,
                             "ActivateSession: Session not found");
        rh->serviceResult = UA_STATUSCODE_BADSESSIONIDINVALID;
        UA_SESSION_REJECT;
    }

    /* Part 4, §5.6.3: When the ActivateSession Service is called for the
     * first time then the Server shall reject the request if the
     * SecureChannel is not same as the one associated with the
     * CreateSession request. Subsequent calls to ActivateSession may be
     * associated with different SecureChannels. */
    if(session->state == UA_SESSIONSTATE_CREATED &&
       session->channel != channel) {
        UA_LOG_ERROR_CHANNEL(server->config.logging, channel,
                             "ActivateSession: The Session has to be initially "
                             "activated on the SecureChannel that created it");
        rh->serviceResult = UA_STATUSCODE_BADSESSIONIDINVALID;
        UA_SESSION_REJECT;
    }

    /* Is the Session moved to a SecureChannel with different security? */
    if(session->channel != channel) {
        rh->serviceResult = checkNewSecureChannel(session, channel);
        if(rh->serviceResult != UA_STATUSCODE_GOOD) {
            UA_LOG_ERROR_CHANNEL(server->config.logging, channel,
                                 "ActivateSession: The Session was created on a "
                                 "SecureChannel with a different Certificate, "
                                 "SecurityPolicy or SecurityMode");
            UA_SECURITY_REJECT;
        }
    }

    /* Has the session timed out? */
    UA_EventLoop *el = server->config.eventLoop;
    UA_DateTime nowMonotonic = el->dateTime_nowMonotonic(el);
    if(session->validTill < nowMonotonic) {
        UA_LOG_ERROR_SESSION(server->config.logging, session,
                             "ActivateSession: The Session has timed out");
        rh->serviceResult = UA_STATUSCODE_BADSESSIONIDINVALID;
        UA_SESSION_REJECT;
    }

    /* Check the client signature */
    if(UA_SecureChannel_hasApplicationSecurity(channel)) {
        const UA_SecurityPolicy *csp = channel->securityPolicy;
        if(csp->secureChannelEnhancements) {
            /* Channel-bound v1.05.07 ClientSignature (see the cert-role table at
             * UA_SecureChannel_buildActivateSessionSignatureData). clientNonce is
             * the ClientNonce stored at CreateSession. */
            if(req->clientSignature.signature.length == 0) {
                rh->serviceResult = UA_STATUSCODE_BADAPPLICATIONSIGNATUREINVALID;
            } else {
                UA_ByteString dataToVerify = UA_BYTESTRING_NULL;
                rh->serviceResult = UA_SecureChannel_buildActivateSessionSignatureData(
                    channel, &session->serverNonce, &session->clientNonce,
                    &csp->localCertificate, &csp->localCertificate,
                    &channel->remoteCertificate, &dataToVerify);
                if(rh->serviceResult == UA_STATUSCODE_GOOD) {
                    rh->serviceResult = csp->asymSignatureAlgorithm.verify(
                        csp, channel->channelContext, &dataToVerify,
                        &req->clientSignature.signature);
                    if(rh->serviceResult != UA_STATUSCODE_GOOD)
                        rh->serviceResult = UA_STATUSCODE_BADAPPLICATIONSIGNATUREINVALID;
                }
                UA_ByteString_clear(&dataToVerify);
            }
        } else {
            rh->serviceResult =
                checkCertificateSignature(server, channel->securityPolicy,
                                          channel->channelContext, &session->serverNonce,
                                          &req->clientSignature, false, false);
        }
        if(rh->serviceResult != UA_STATUSCODE_GOOD) {
            UA_LOG_ERROR_SESSION(server->config.logging, session,
                                 "ActivateSession: Client signature check failed "
                                 "with StatusCode %s",
                                 UA_StatusCode_name(rh->serviceResult));
            UA_SECURITY_REJECT;
        }
    }

    /* Find the matching Endpoint with UserTokenPolicy.
     * Also sets the SecurityPolicy used to encrypt the token. */
    const UA_EndpointDescription *ed = NULL;
    const UA_UserTokenPolicy *utp = NULL;
    UA_SecurityPolicy *tokenSp = NULL;
    selectEndpointAndTokenPolicy(server, channel, session,
                                 &req->userIdentityToken,
                                 &ed, &utp, &tokenSp);
    if(!ed || !tokenSp) {
        UA_LOG_ERROR_SESSION(server->config.logging, session,
                             "ActivateSession: Requested Endpoint/UserTokenPolicy "
                             "not available");
        rh->serviceResult = UA_STATUSCODE_BADIDENTITYTOKENINVALID;
        UA_SESSION_REJECT;
    }

    /* Decrypt (or validate the signature) of the UserToken. The DataType of the
     * UserToken was already checked in selectEndpointAndTokenPolicy. This
     * replaces the content of the token in-situ. */
    switch(utp->tokenType) {
    case UA_USERTOKENTYPE_ANONYMOUS:
        break;
    case UA_USERTOKENTYPE_USERNAME: {
        UA_UserNameIdentityToken *token = (UA_UserNameIdentityToken *)
           req->userIdentityToken.content.decoded.data;
        rh->serviceResult =
            decryptUserToken(server, session, channel, tokenSp,
                             &token->password, token->encryptionAlgorithm);
        break; }
    case UA_USERTOKENTYPE_CERTIFICATE: {
        /* Check the signature and verify the certificate in the sessionPKI */
        UA_X509IdentityToken* x509token = (UA_X509IdentityToken*)
            req->userIdentityToken.content.decoded.data;
        rh->serviceResult =
            checkActivateSessionX509(server, channel, session, tokenSp, x509token,
                                     &req->userTokenSignature);
        break; }
    case UA_USERTOKENTYPE_ISSUEDTOKEN: {
        UA_IssuedIdentityToken *token = (UA_IssuedIdentityToken*)
            req->userIdentityToken.content.decoded.data;
        rh->serviceResult =
            decryptUserToken(server, session, channel, tokenSp,
                             &token->tokenData, token->encryptionAlgorithm);
        break; }
    default:
        rh->serviceResult = UA_STATUSCODE_BADIDENTITYTOKENINVALID;
        break;
    }

    /* Could not decrypt the UserIdentityToken */
    if(rh->serviceResult != UA_STATUSCODE_GOOD)
        UA_SECURITY_REJECT;

    /* An active Session cannot switch identities. Perform the comparison
     * before access control is called so a rejected reactivation cannot mutate
     * the existing Session context. */
    rh->serviceResult = getClientUserId(&req->userIdentityToken,
                                        utp->tokenType, &clientUserId);
    if(rh->serviceResult != UA_STATUSCODE_GOOD)
        UA_SECURITY_REJECT;

    /* Subject names need not uniquely identify certificates. Keep the full
     * certificate for comparison while preserving the diagnostic user name. */
    if(utp->tokenType == UA_USERTOKENTYPE_CERTIFICATE) {
        const UA_X509IdentityToken *token = (const UA_X509IdentityToken*)
            req->userIdentityToken.content.decoded.data;
        rh->serviceResult =
            UA_ByteString_copy(&token->certificateData, &userCertificate);
        if(rh->serviceResult != UA_STATUSCODE_GOOD)
            UA_SECURITY_REJECT;
    }

    if(session->state == UA_SESSIONSTATE_ACTIVATED &&
       (utp->tokenType != session->userTokenType ||
        !UA_String_equal(&clientUserId, &session->clientUserIdOfSession) ||
        !UA_ByteString_equal(&userCertificate, &session->userCertificate))) {
        rh->serviceResult =
            UA_STATUSCODE_BADIDENTITYCHANGENOTSUPPORTED;
        UA_SECURITY_REJECT;
    }

    /* Callback into the access control plugin.
     * This will attach a custom context pointer to the session. */
    UA_SESSION_CALLBACK(server,
        rh->serviceResult = server->config.accessControl.
            activateSession(server, &server->config.accessControl, ed,
                            &channel->remoteCertificate, &session->sessionId,
                            &req->userIdentityToken, &session->context));
    if(session->state == UA_SESSIONSTATE_CLOSED) {
        rh->serviceResult = UA_STATUSCODE_BADSESSIONCLOSED;
        UA_String_clear(&clientUserId);
        UA_ByteString_clear(&userCertificate);
        return;
    }
    if(rh->serviceResult != UA_STATUSCODE_GOOD) {
        UA_LOG_ERROR_SESSION(server->config.logging, session,
                             "ActivateSession: The AccessControl plugin "
                             "denied the activation with the StatusCode %s",
                             UA_StatusCode_name(rh->serviceResult));
        UA_SECURITY_REJECT;
    }

#ifdef UA_ENABLE_RBAC
    /* Evaluate identity mapping rules and assign matching roles to the session.
     * The client application counts as trusted when its application instance
     * certificate was validated during OpenSecureChannel, i.e. on a signed or
     * encrypted SecureChannel (Part 18 §4.4.3 TrustedApplication). */
    UA_Boolean trustedApp = (channel->securityPolicy != NULL &&
        channel->securityPolicy->policyType != UA_SECURITYPOLICYTYPE_NONE &&
        channel->remoteCertificate.length > 0);
    size_t rolesSize = 0;
    UA_NodeId *roleIds = NULL;
    rh->serviceResult = UA_Server_evaluateSessionRoles(server,
                                                       &req->userIdentityToken,
                                                       trustedApp,
                                                       &rolesSize, &roleIds);
    if(rh->serviceResult == UA_STATUSCODE_GOOD && rolesSize > 0) {
        UA_Session_setRoles(server, session, roleIds, rolesSize);
        for(size_t i = 0; i < rolesSize; i++) {
            for(size_t k = 0; k < server->rolesSize; k++) {
                if(UA_NodeId_equal(&roleIds[i], &server->roles[k].roleId)) {
                    UA_LOG_INFO_SESSION(server->config.logging, session,
                                        "ActivateSession: Assigned role '%.*s'",
                                        (int)server->roles[k].roleName.name.length,
                                        server->roles[k].roleName.name.data);
                    break;
                }
            }
        }
        UA_Array_delete(roleIds, rolesSize, &UA_TYPES[UA_TYPES_NODEID]);
    }
#endif

    /* Attach the session to the currently used channel if the session isn't
     * attached to a channel or if the session is activated on a different
     * channel than it is attached to. */
    if(!session->channel || session->channel != channel) {
        /* Attach the new SecureChannel, the old channel will be detached if present */
        UA_Session_attachToSecureChannel(server, session, channel);
        UA_LOG_INFO_SESSION(server->config.logging, session,
                            "ActivateSession: Session attached to new channel");
    }

    /* Generate a new session nonce for the next time ActivateSession is called */
    rh->serviceResult = UA_Session_generateNonce(session);
    if(rh->serviceResult == UA_STATUSCODE_GOOD)
        rh->serviceResult = UA_ByteString_copy(&session->serverNonce,
                                               &resp->serverNonce);
    if(rh->serviceResult != UA_STATUSCODE_GOOD) {
        UA_Session_detachFromSecureChannel(server, session);
        UA_LOG_ERROR_SESSION(server->config.logging, session,
                             "ActivateSession: Could not generate the server nonce");
        UA_SESSION_REJECT;
    }

    /* Set the Locale */
    if(req->localeIdsSize > 0) {
        /* Part 4, §5.6.3.2: This parameter only needs to be specified during
         * the first call to ActivateSession during a single application
         * Session. If it is not specified the Server shall keep using the
         * current localeIds for the Session. */
        UA_String *tmpLocaleIds;
        rh->serviceResult =
            UA_Array_copy(req->localeIds, req->localeIdsSize,
                          (void**)&tmpLocaleIds, &UA_TYPES[UA_TYPES_STRING]);
        if(rh->serviceResult != UA_STATUSCODE_GOOD) {
            UA_Session_detachFromSecureChannel(server, session);
            UA_LOG_ERROR_SESSION(server->config.logging, session,
                                 "ActivateSession: Could not store the "
                                 "Session LocaleIds");
            UA_SESSION_REJECT;
        }
        UA_Array_delete(session->localeIds, session->localeIdsSize,
                        &UA_TYPES[UA_TYPES_STRING]);
        session->localeIds = tmpLocaleIds;
        session->localeIdsSize = req->localeIdsSize;
    }

    /* Update the Session lifetime */
    UA_DateTime now = el->dateTime_now(el);
    nowMonotonic = el->dateTime_nowMonotonic(el);
    UA_Session_updateLifetime(session, now, nowMonotonic);

    /* If ECC policy, create the new ephemeral key to be returned in the
     * ActivateSession response */
    const UA_SecurityPolicy *sessionSp = session->sessionSp;
    if(sessionSp && session->sessionSpContext &&
       UA_SecurityPolicy_isEcc(sessionSp) &&
       clientRequestedEphemeralKey(&req->requestHeader.additionalHeader)) {
        rh->serviceResult = addEphemeralKeyAdditionalHeader(server, session,
                                                            &rh->additionalHeader);
        if(rh->serviceResult != UA_STATUSCODE_GOOD) {
            UA_LOG_ERROR_SESSION(server->config.logging, session,
                                 "ActivateSession: Could not prepare the "
                                 "ephemeral key (%s)",
                                 UA_StatusCode_name(rh->serviceResult));
            UA_SECURITY_REJECT;
        }
    }

    /* Activate the session */
    UA_Boolean firstActivation = session->state != UA_SESSIONSTATE_ACTIVATED;
    if(firstActivation) {
        session->state = UA_SESSIONSTATE_ACTIVATED;
        server->activeSessionCount++;
        server->serverDiagnosticsSummary.cumulatedSessionCount++;
    }

    /* Transfer the validated identity without another allocation. */
    UA_String_clear(&session->clientUserIdOfSession);
    session->clientUserIdOfSession = clientUserId;
    UA_String_init(&clientUserId);
    session->userTokenType = utp->tokenType;
    UA_ByteString_clear(&session->userCertificate);
    session->userCertificate = userCertificate;
    UA_ByteString_init(&userCertificate);

#ifdef UA_ENABLE_DIAGNOSTICS
    /* Identity changes are rejected for active Sessions. Record the initial
     * authenticated identity once instead of growing the history on every
     * reactivation. */
    UA_SessionSecurityDiagnosticsDataType *ssd = &session->securityDiagnostics;
    if(firstActivation) {
        UA_StatusCode res =
            UA_Array_appendCopy((void**)&ssd->clientUserIdHistory,
                                &ssd->clientUserIdHistorySize,
                                &session->clientUserIdOfSession,
                                &UA_TYPES[UA_TYPES_STRING]);
        (void)res;
    }

    /* Store the auth mechanism */
    UA_String_clear(&ssd->authenticationMechanism);
    switch(utp->tokenType) {
    case UA_USERTOKENTYPE_ANONYMOUS:
        ssd->authenticationMechanism = UA_STRING_ALLOC("Anonymous"); break;
    case UA_USERTOKENTYPE_USERNAME:
        ssd->authenticationMechanism = UA_STRING_ALLOC("UserName"); break;
    case UA_USERTOKENTYPE_CERTIFICATE:
        ssd->authenticationMechanism = UA_STRING_ALLOC("Certificate"); break;
    case UA_USERTOKENTYPE_ISSUEDTOKEN:
        ssd->authenticationMechanism = UA_STRING_ALLOC("IssuedToken"); break;
    default: break;
    }
#endif

    /* Notify the application */
    notifySession(server, session, UA_APPLICATIONNOTIFICATIONTYPE_SESSION_ACTIVATED);
    if(session->state == UA_SESSIONSTATE_CLOSED) {
        rh->serviceResult = UA_STATUSCODE_BADSESSIONCLOSED;
        UA_String_clear(&clientUserId);
        UA_ByteString_clear(&userCertificate);
        return;
    }

    /* Log the user for which the Session was activated */
    UA_LOG_INFO_SESSION(server->config.logging, session,
                        "ActivateSession: Session activated with ClientUserId \"%S\"",
                        session->clientUserIdOfSession);
}

UA_Boolean
Service_ActivateSession(UA_Server *server,
                        const void *request_, void *response_) {
    UA_SecureChannel *channel = server->currentRequest.channel;
    const UA_ActivateSessionRequest *request = (const UA_ActivateSessionRequest*)request_;
    UA_ActivateSessionResponse *response = (UA_ActivateSessionResponse*)response_;
    /* A client can reactivate an existing Session on a new SecureChannel.
     * In that case the target is distinct from the sessionless caller. */
    UA_Session *session = currentSession(server);
    if(session == &server->nullSession)
        session = getSessionByToken(server, &request->requestHeader.authenticationToken);
    Service_ActivateSession_inner(server, channel, session, request, response);

    /* Create the Audit Event */
#ifdef UA_ENABLE_AUDITING
    auditActivateSessionEvent(server, channel, session, request, response);
#endif
    return true;
}

UA_Boolean
Service_CloseSession(UA_Server *server,
                     const void *request_, void *response_) {
    UA_SecureChannel *channel = server->currentRequest.channel;
    UA_CloseSessionResponse *response = (UA_CloseSessionResponse*)response_;
    UA_ResponseHeader *rh = &response->responseHeader;

    /* CloseSession also accepts an unactivated Session. Recheck the channel
     * and lifetime after the service-begin notification. */
    UA_Session *session = currentSession(server);
    if(session == &server->nullSession || session->channel != channel) {
        rh->serviceResult = UA_STATUSCODE_BADSESSIONIDINVALID;
        UA_LOG_WARNING_CHANNEL(server->config.logging, channel,
                               "CloseSession: No Session bound to the SecureChannel");
        return true;
    }
    UA_EventLoop *el = server->config.eventLoop;
    if(session->state == UA_SESSIONSTATE_CLOSED ||
       session->validTill < el->dateTime_nowMonotonic(el)) {
        rh->serviceResult = UA_STATUSCODE_BADSESSIONCLOSED;
        UA_LOG_WARNING_SESSION(server->config.logging, session,
                               "CloseSession: Session closed or timed out");
        return true;
    }

    UA_LOG_INFO_SESSION(server->config.logging, session, "Closing the Session");

#ifdef UA_ENABLE_SUBSCRIPTIONS
    /* If Subscriptions are not deleted, detach them from the Session */
    const UA_CloseSessionRequest *request = (const UA_CloseSessionRequest*)request_;
    if(!request->deleteSubscriptions) {
        UA_Subscription *sub, *sub_tmp;
        TAILQ_FOREACH_SAFE(sub, &session->subscriptions, sessionListEntry, sub_tmp) {
            UA_LOG_INFO_SUBSCRIPTION(server->config.logging, sub,
                                     "Detaching the Subscription from the Session");
            UA_Session_detachSubscription(server, session, sub, true);
        }
    }
#endif

    UA_Session_remove(server, session, UA_SHUTDOWNREASON_CLOSE);
    return true;
}

UA_Boolean
Service_Cancel(UA_Server *server,
               const void *request_, void *response_) {
    const UA_CancelRequest *request = (const UA_CancelRequest*)request_;
    UA_CancelResponse *response = (UA_CancelResponse*)response_;
    UA_Session *session = getServiceSession(server, &response->responseHeader.serviceResult);
    if(!session)
        return true;

    response->cancelCount = UA_AsyncManager_cancel(server, request->requestHandle);

    /* Publish requests for Subscriptions are stored separately */
#ifdef UA_ENABLE_SUBSCRIPTIONS
    UA_PublishResponseEntry *pre, *pre_tmp;
    UA_PublishResponseEntry *prev = NULL;
    SIMPLEQ_FOREACH_SAFE(pre, &session->responseQueue, listEntry, pre_tmp) {
        /* Skip entry and set as the previous entry that is kept in the list */
        if(pre->response.responseHeader.requestHandle != request->requestHandle) {
            prev = pre;
            continue;
        }

        /* Dequeue */
        if(prev)
            SIMPLEQ_REMOVE_AFTER(&session->responseQueue, prev, listEntry);
        else
            SIMPLEQ_REMOVE_HEAD(&session->responseQueue, listEntry);
        session->responseQueueSize--;

        /* Cancel the queued Publish response. Keep the CancelResponse good
         * so the client receives the number of cancelled requests. */
        pre->response.responseHeader.serviceResult =
            UA_STATUSCODE_BADREQUESTCANCELLEDBYCLIENT;
        sendResponse(server, session->channel, pre->responseToken,
                     (UA_Response *)&pre->response,
                     &UA_TYPES[UA_TYPES_PUBLISHRESPONSE]);
        UA_PublishResponse_clear(&pre->response);
        UA_free(pre);

        /* Increase the CancelCount */
        response->cancelCount++;
    }
#endif

    /* Create the Audit Event */
#ifdef UA_ENABLE_AUDITING
    auditCancelEvent(server, session->channel, session, response->cancelCount > 0,
                     UA_STATUSCODE_GOOD, request->requestHandle);
#endif

    return true;
}
