/* This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/.
 *
 *    Copyright 2018 (c) Fraunhofer IOSB (Author: Julius Pfrommer)
 *    Copyright 2018 (c) Thomas Stalder, Blue Time Concept SA
 *    Copyright 2019 (c) HMS Industrial Networks AB (Author: Jonas Green)
 *    Copyright 2026 (c) o6 Automation GmbH (Author: Julius Pfrommer)
 */

#include "ua_session.h"
#include "ua_session_attributes.h"
#include "open62541/types.h"
#include "ua_server_internal.h"
#ifdef UA_ENABLE_RBAC
#include "ua_server_rbac.h"
#endif
#ifdef UA_ENABLE_SUBSCRIPTIONS
#include "ua_subscription.h"
#endif

void UA_Session_init(UA_Session *session) {
    memset(session, 0, sizeof(UA_Session));
    session->state = UA_SESSIONSTATE_CREATED;
    TAILQ_INIT(&session->continuationPoints);
#ifdef UA_ENABLE_SUBSCRIPTIONS
    SIMPLEQ_INIT(&session->responseQueue);
    TAILQ_INIT(&session->subscriptions);
#endif
}

void UA_Session_clear(UA_Session *session, UA_Server* server) {
    UA_LOCK_ASSERT(&server->serviceMutex);

    /* Remove all Subscriptions. This may send out remaining publish
     * responses. */
#ifdef UA_ENABLE_SUBSCRIPTIONS
    UA_Subscription *sub, *tempsub;
    TAILQ_FOREACH_SAFE(sub, &session->subscriptions, sessionListEntry, tempsub) {
        UA_Subscription_delete(server, sub, true);
    }
#endif

#ifdef UA_ENABLE_DIAGNOSTICS
    if(session == &server->adminSession || !UA_NodeId_isNull(&session->authenticationToken))
        deleteNode(server, session->sessionId, true);
#endif

    UA_Session_detachFromSecureChannel(server, session);
    UA_ApplicationDescription_clear(&session->clientDescription);
    UA_ByteString_clear(&session->clientCertificate);
    UA_NodeId_clear(&session->authenticationToken);
    UA_String_clear(&session->clientUserIdOfSession);
    UA_ByteString_clear(&session->userCertificate);
    UA_NodeId_clear(&session->sessionId);
    UA_String_clear(&session->sessionName);
    UA_ByteString_clear(&session->serverNonce);
    UA_ByteString_clear(&session->clientNonce);
    ContinuationPointQueue_clear(&session->continuationPoints);
    session->continuationPointsSize = 0;

    UA_KeyValueMap_clear(&session->attributes);

    UA_Array_delete(session->localeIds, session->localeIdsSize,
                    &UA_TYPES[UA_TYPES_STRING]);
    session->localeIds = NULL;
    session->localeIdsSize = 0;

#ifdef UA_ENABLE_RBAC
    UA_Array_delete(session->roles, session->rolesSize,
                    &UA_TYPES[UA_TYPES_NODEID]);
    session->roles = NULL;
    session->rolesSize = 0;
#endif

#ifdef UA_ENABLE_DIAGNOSTICS
    UA_SessionDiagnosticsDataType_clear(&session->diagnostics);
    UA_SessionSecurityDiagnosticsDataType_clear(&session->securityDiagnostics);
#endif

    if(session->sessionSp && session->sessionSpContext) {
        session->sessionSp->
            deleteChannelContext(session->sessionSp, session->sessionSpContext);
        session->sessionSp = NULL;
        session->sessionSpContext = NULL;
    }
}

void
UA_Session_attachToSecureChannel(UA_Server *server, UA_Session *session,
                                 UA_SecureChannel *channel) {
    /* Ensure the Session is not attached to another SecureChannel */
    UA_Session_detachFromSecureChannel(server, session);

    /* Add to singly-linked list */
    session->next = channel->sessions;
    channel->sessions = session;

    /* Add backpointer */
    session->channel = channel;
}

void
UA_Session_detachFromSecureChannel(UA_Server *server, UA_Session *session) {
    UA_SecureChannel *channel = session->channel;

    /* Clean up the response queue. Their RequestId is bound to the
     * SecureChannel so they cannot be reused. Complete the request when the
     * old channel can still carry a response. */
#ifdef UA_ENABLE_SUBSCRIPTIONS
    UA_PublishResponseEntry *pre;
    while((pre = UA_Session_dequeuePublishReq(session))) {
        if(channel) {
            pre->response.responseHeader.serviceResult =
                UA_STATUSCODE_BADSECURECHANNELCLOSED;
            (void)sendResponse(server, channel, pre->responseToken,
                               (UA_Response *)&pre->response,
                               &UA_TYPES[UA_TYPES_PUBLISHRESPONSE]);
        }
        UA_PublishResponse_clear(&pre->response);
        UA_free(pre);
    }
#endif

    /* Remove from singly-linked list */
    if(!channel)
        return;

    if(channel->sessions == session) {
        channel->sessions = session->next;
    } else {
        UA_Session *elm =  channel->sessions;
        while(elm->next != session)
            elm = elm->next;
        elm->next = session->next;
    }

    /* Reset the backpointer */
    session->channel = NULL;

    /* Notify the application */
    notifySession(server, session,
                  UA_APPLICATIONNOTIFICATIONTYPE_SESSION_DEACTIVATED);

    /* A direct HTTP channel belongs to its logical client. */
    if(channel->transport == UA_SECURECHANNEL_TRANSPORT_HTTP &&
       !channel->sessions && UA_SecureChannel_isConnected(channel))
        shutdownSecureChannel(server, channel, UA_SHUTDOWNREASON_CLOSE);
}

UA_StatusCode
UA_Session_generateNonce(UA_Session *session) {
    UA_SecureChannel *channel = session->channel;
    if(!channel || !channel->securityPolicy)
        return UA_STATUSCODE_BADINTERNALERROR;

    /* The nonce needs to be between 32 and 128 byte.
     * The #Nonce SecurityPolicy might not do that. */
    UA_SecurityPolicy *sp = channel->securityPolicy;
    void *spC = channel->channelContext;
    if(session->sessionSp && session->sessionSpContext) {
        sp = session->sessionSp;
        spC = session->sessionSpContext;
    }

    /* The session ServerNonce is a 32-byte application nonce. This is
     * independent of the SecurityPolicy's SecureChannel nonce length (for ECC
     * policies that is the 64-byte ephemeral key, which is NOT the session
     * nonce). */
    size_t nonceLength = 32;

    /* Is the length of the previous nonce correct? */
    if(session->serverNonce.length != nonceLength) {
        UA_ByteString_clear(&session->serverNonce);
        UA_StatusCode res =
            UA_ByteString_allocBuffer(&session->serverNonce, nonceLength);
        if(res != UA_STATUSCODE_GOOD)
            return res;
    }

    /* Generate plain random data. */
    return sp->generateNonce(sp, spC, &session->serverNonce);
}

void
UA_Session_updateLifetime(UA_Session *session, UA_DateTime now,
                          UA_DateTime nowMonotonic) {
    /* Local sessions, including admin, have an unlimited lifetime. */
    if(session->validTill != UA_INT64_MAX)
        session->validTill = nowMonotonic +
            (UA_DateTime)(session->timeout * UA_DATETIME_MSEC);
#ifdef UA_ENABLE_DIAGNOSTICS
    session->diagnostics.clientLastContactTime = now;
#endif
}

#ifdef UA_ENABLE_SUBSCRIPTIONS

void
UA_Session_attachSubscription(UA_Session *session, UA_Subscription *sub) {
    /* Attach to the session */
    sub->session = session;

    /* Increase the count */
    session->subscriptionsSize++;

    /* Increase the number of outstanding retransmissions */
    session->totalRetransmissionQueueSize += sub->retransmissionQueueSize;

    /* Insert at the end of the subscriptions of the same priority / just before
     * the subscriptions with the next lower priority. */
    UA_Subscription *after = NULL;
    TAILQ_FOREACH(after, &session->subscriptions, sessionListEntry) {
        if(after->priority < sub->priority) {
            TAILQ_INSERT_BEFORE(after, sub, sessionListEntry);
            return;
        }
    }
    TAILQ_INSERT_TAIL(&session->subscriptions, sub, sessionListEntry);
}

void
UA_Session_detachSubscription(UA_Server *server, UA_Session *session,
                              UA_Subscription *sub, UA_Boolean releasePublishResponses) {
    /* Remember the identity of the Session. TransferSubscriptions of the
     * detached Subscription is only allowed for the same identity. */
    UA_String_clear(&sub->ownerUserId);
    UA_String_clear(&sub->ownerApplicationUri);
    sub->ownerTokenType = session->userTokenType;
    sub->ownerSecure = session->channel &&
        session->channel->securityMode != UA_MESSAGESECURITYMODE_NONE;
    sub->ownerKnown =
        UA_String_copy(&session->clientUserIdOfSession,
                       &sub->ownerUserId) == UA_STATUSCODE_GOOD &&
        UA_String_copy(&session->clientDescription.applicationUri,
                       &sub->ownerApplicationUri) == UA_STATUSCODE_GOOD;

    /* Detach from the session */
    sub->session = NULL;
    TAILQ_REMOVE(&session->subscriptions, sub, sessionListEntry);

    /* Reduce the count */
    UA_assert(session->subscriptionsSize > 0);
    session->subscriptionsSize--;

    /* Reduce the number of outstanding retransmissions */
    session->totalRetransmissionQueueSize -= sub->retransmissionQueueSize;

    /* Session cleanup drains its Publish queue when detaching the channel. */
    if(!releasePublishResponses || session->state == UA_SESSIONSTATE_CLOSED ||
       !TAILQ_EMPTY(&session->subscriptions))
        return;
    UA_PublishResponseEntry *pre;
    while((pre = UA_Session_dequeuePublishReq(session))) {
        UA_PublishResponse *response = &pre->response;
        response->responseHeader.serviceResult = UA_STATUSCODE_BADNOSUBSCRIPTION;
        sendResponse(server, session->channel, pre->responseToken,
                     (UA_Response*)response, &UA_TYPES[UA_TYPES_PUBLISHRESPONSE]);
        UA_PublishResponse_clear(response);
        UA_free(pre);
    }
}

UA_Subscription *
UA_Session_getSubscriptionById(UA_Session *session, UA_UInt32 subscriptionId) {
    UA_Subscription *sub;
    TAILQ_FOREACH(sub, &session->subscriptions, sessionListEntry) {
        /* Prevent lookup of subscriptions that are to be deleted with a statuschange */
        if(sub->statusChange != UA_STATUSCODE_GOOD ||
           sub->state == UA_SUBSCRIPTIONSTATE_REMOVING)
            continue;
        if(sub->subscriptionId == subscriptionId)
            break;
    }
    return sub;
}

UA_Subscription *
getSubscriptionById(UA_Server *server, UA_UInt32 subscriptionId) {
    UA_Subscription *sub;
    LIST_FOREACH(sub, &server->subscriptions, serverListEntry) {
        /* Prevent lookup of subscriptions that are to be deleted with a statuschange */
        if(sub->statusChange != UA_STATUSCODE_GOOD ||
           sub->state == UA_SUBSCRIPTIONSTATE_REMOVING)
            continue;
        if(sub->subscriptionId == subscriptionId)
            break;
    }
    return sub;
}

UA_PublishResponseEntry*
UA_Session_dequeuePublishReq(UA_Session *session) {
    UA_PublishResponseEntry *entry = SIMPLEQ_FIRST(&session->responseQueue);
    if(entry) {
        SIMPLEQ_REMOVE_HEAD(&session->responseQueue, listEntry);
        session->responseQueueSize--;
    }
    return entry;
}

void
UA_Session_queuePublishReq(UA_Session *session, UA_PublishResponseEntry* entry,
                           UA_Boolean head) {
    if(!head)
        SIMPLEQ_INSERT_TAIL(&session->responseQueue, entry, listEntry);
    else
        SIMPLEQ_INSERT_HEAD(&session->responseQueue, entry, listEntry);
    session->responseQueueSize++;
}

#endif

/* Session Handling */

UA_StatusCode
UA_Server_getSessionContext(UA_Server *server, const UA_NodeId *sessionId, void **context) {
    if(!server || !context)
        return UA_STATUSCODE_BADINVALIDARGUMENT;
    lockServer(server);
    UA_Session *session = getSessionByIdOrAdmin(server, sessionId);
    UA_StatusCode res = UA_STATUSCODE_BADSESSIONIDINVALID;
    if(session) {
        *context = session->context;
        res = UA_STATUSCODE_GOOD;
    }
    unlockServer(server);
    return res;
}

UA_StatusCode
UA_Server_setSessionContext(UA_Server *server, const UA_NodeId *sessionId, void *context) {
    if(!server)
        return UA_STATUSCODE_BADINVALIDARGUMENT;
    lockServer(server);
    UA_Session *session = getSessionByIdOrAdmin(server, sessionId);
    UA_StatusCode res = UA_STATUSCODE_BADSESSIONIDINVALID;
    if(session) {
        session->context = context;
        res = UA_STATUSCODE_GOOD;
    }
    unlockServer(server);
    return res;
}

UA_StatusCode
UA_Server_closeSession(UA_Server *server, const UA_NodeId *sessionId) {
    lockServer(server);
    UA_Session *session = getSessionByIdOrAdmin(server, sessionId);
    if(!session) {
        unlockServer(server);
        return UA_STATUSCODE_BADSESSIONIDINVALID;
    }
    if(session == &server->adminSession) {
        UA_LOG_WARNING(server->config.logging, UA_LOGCATEGORY_SESSION,
                       "Cannot close the server admin session");
        unlockServer(server);
        return UA_STATUSCODE_BADINVALIDSTATE;
    }
    UA_Session_remove(server, session, UA_SHUTDOWNREASON_CLOSE);
    unlockServer(server);
    return UA_STATUSCODE_GOOD;
}

/* Session Attributes */

static SessionAttributeId
sessionAttributeId(const UA_QualifiedName *key) {
    for(unsigned i = 0; i < SESSIONATTR_CUSTOM; i++) {
        if(UA_QualifiedName_equal(key, &sessionAttributes[i].key))
            return (SessionAttributeId)i;
    }
    return SESSIONATTR_CUSTOM;
}

/* Apply the same rules to initial attributes and later updates. Check
 * reserved names before reporting an unknown session, as in the public API. */
static UA_StatusCode
applySessionAttribute(UA_Server *server, UA_Session *session, UA_QualifiedName key,
                      const UA_Variant *value, UA_Boolean remove) {
    UA_LOCK_ASSERT(&server->serviceMutex);
    SessionAttributeId id = sessionAttributeId(&key);
    if(id != SESSIONATTR_CUSTOM && sessionAttributes[id].readOnly)
        return UA_STATUSCODE_BADNOTWRITABLE;
    if(!session)
        return UA_STATUSCODE_BADSESSIONIDINVALID;
#ifdef UA_ENABLE_RBAC
    if(id == SESSIONATTR_ROLES) {
        if(!value || UA_Variant_isEmpty(value))
            return UA_Session_setRoles(server, session, NULL, 0);
        if(!UA_Variant_hasArrayType(value, &UA_TYPES[UA_TYPES_NODEID]))
            return UA_STATUSCODE_BADINVALIDARGUMENT;
        return UA_Session_setRoles(server, session, (const UA_NodeId*)value->data,
                                   value->arrayLength);
    }
#endif
    if(remove)
        return UA_KeyValueMap_remove(&session->attributes, key);
    return UA_KeyValueMap_set(&session->attributes, key, value);
}

UA_StatusCode
UA_Session_initAttributes(UA_Server *server, UA_Session *session,
                          const UA_KeyValueMap *attributes) {
    UA_LOCK_ASSERT(&server->serviceMutex);
    for(size_t i = 0; i < attributes->mapSize; i++) {
        const UA_KeyValuePair *kv = &attributes->map[i];
        UA_StatusCode res = applySessionAttribute(server, session, kv->key, &kv->value, false);
        if(res != UA_STATUSCODE_GOOD)
            return res;
    }
    return UA_STATUSCODE_GOOD;
}

static UA_StatusCode
writeSessionAttribute(UA_Server *server, const UA_NodeId *sessionId,
                      UA_QualifiedName key, const UA_Variant *value,
                      UA_Boolean remove) {
    if(sessionId && UA_NodeId_isNull(sessionId))
        return UA_STATUSCODE_BADSESSIONIDINVALID;
    lockServer(server);
    UA_Session *session = getSessionByIdOrAdmin(server, sessionId);
    UA_StatusCode res = applySessionAttribute(server, session, key, value, remove);
    unlockServer(server);
    return res;
}

UA_StatusCode
UA_Server_setSessionAttribute(UA_Server *server, const UA_NodeId *sessionId,
                              const UA_QualifiedName key, const UA_Variant *value) {
    return writeSessionAttribute(server, sessionId, key, value, false);
}

UA_StatusCode
UA_Server_deleteSessionAttribute(UA_Server *server, const UA_NodeId *sessionId,
                                 const UA_QualifiedName key) {
    return writeSessionAttribute(server, sessionId, key, NULL, true);
}

static UA_StatusCode
getSessionAttribute(UA_Server *server, const UA_NodeId *sessionId,
                    const UA_QualifiedName key, UA_Variant *outValue,
                    UA_Boolean copy) {
    if(!outValue)
        return UA_STATUSCODE_BADINTERNALERROR;

    UA_Session *session = getSessionByIdOrAdmin(server, sessionId);
    if(!session)
        return UA_STATUSCODE_BADSESSIONIDINVALID;

    UA_Variant localAttr;
    static const UA_UInt32 noChannelId = 0;
    const UA_Variant *attr = &localAttr;
    switch(sessionAttributeId(&key)) {
    case SESSIONATTR_LOCALEIDS:
        UA_Variant_setArray(&localAttr, session->localeIds,
                            session->localeIdsSize, &UA_TYPES[UA_TYPES_STRING]);
        break;
    case SESSIONATTR_CLIENTDESCRIPTION:
        UA_Variant_setScalar(&localAttr, &session->clientDescription,
                             &UA_TYPES[UA_TYPES_APPLICATIONDESCRIPTION]);
        break;
    case SESSIONATTR_SESSIONNAME:
        UA_Variant_setScalar(&localAttr, &session->sessionName, &UA_TYPES[UA_TYPES_STRING]);
        break;
    case SESSIONATTR_CLIENTUSERID:
        UA_Variant_setScalar(&localAttr, &session->clientUserIdOfSession,
                             &UA_TYPES[UA_TYPES_STRING]);
        break;
    case SESSIONATTR_SECURECHANNELID:
        UA_Variant_setScalar(&localAttr, (void*)(uintptr_t)
                             (session->channel ? &session->channel->securityToken.channelId :
                              &noChannelId), &UA_TYPES[UA_TYPES_UINT32]);
        break;
#ifdef UA_ENABLE_RBAC
    case SESSIONATTR_ROLES:
        UA_Variant_setArray(&localAttr, session->roles,
                            session->rolesSize, &UA_TYPES[UA_TYPES_NODEID]);
        break;
#endif
    case SESSIONATTR_CHANNELSECURITYPOLICYURI:
    case SESSIONATTR_CUSTOM:
        attr = UA_KeyValueMap_get(&session->attributes, key);
        if(!attr)
            return UA_STATUSCODE_BADNOTFOUND;
        break;
    }

    if(copy)
        return UA_Variant_copy(attr, outValue);

    *outValue = *attr;
    outValue->storageType = UA_VARIANT_DATA_NODELETE;
    return UA_STATUSCODE_GOOD;
}

UA_StatusCode
UA_Server_getSessionAttribute(UA_Server *server, const UA_NodeId *sessionId,
                              const UA_QualifiedName key, UA_Variant *outValue) {
    lockServer(server);
    UA_StatusCode res = getSessionAttribute(server, sessionId, key, outValue, false);
    unlockServer(server);
    return res;
}

UA_StatusCode
UA_Server_getSessionAttributeCopy(UA_Server *server, const UA_NodeId *sessionId,
                                  const UA_QualifiedName key, UA_Variant *outValue) {
    lockServer(server);
    UA_StatusCode res = getSessionAttribute(server, sessionId, key, outValue, true);
    unlockServer(server);
    return res;
}

UA_StatusCode
UA_Server_getSessionAttribute_scalar(UA_Server *server,
                                     const UA_NodeId *sessionId,
                                     const UA_QualifiedName key,
                                     const UA_DataType *type,
                                     void *outValue) {
    lockServer(server);

    UA_Variant attr;
    UA_StatusCode res = getSessionAttribute(server, sessionId, key, &attr, false);
    if(res != UA_STATUSCODE_GOOD) {
        unlockServer(server);
        return res;
    }

    if(!UA_Variant_hasScalarType(&attr, type)) {
        unlockServer(server);
        return UA_STATUSCODE_BADNOTFOUND;
    }

    memcpy(outValue, attr.data, type->memSize);

    unlockServer(server);
    return UA_STATUSCODE_GOOD;
}
