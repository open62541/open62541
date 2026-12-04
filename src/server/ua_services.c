/* This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/.
 *
 *    Copyright 2014-2024 (c) Fraunhofer IOSB (Author: Julius Pfrommer)
 *    Copyright 2014-2016 (c) Sten Grüner
 *    Copyright 2014-2015, 2017 (c) Florian Palm
 *    Copyright 2015-2016 (c) Chris Iatrou
 *    Copyright 2015-2016 (c) Oleksiy Vasylyev
 *    Copyright 2016 (c) Joakim L. Gilje
 *    Copyright 2016-2017 (c) Stefan Profanter, fortiss GmbH
 *    Copyright 2016 (c) TorbenD
 *    Copyright 2017 (c) frax2222
 *    Copyright 2017 (c) Mark Giraud, Fraunhofer IOSB
 *    Copyright 2019 (c) Kalycito Infotech Private Limited
 *    Copyright 2023 (c) Hilscher Gesellschaft für Systemautomation mbH (Author: Phuong Nguyen)
 *    Copyright 2026 (c) o6 Automation GmbH (Author: Julius Pfrommer)
 */

/* This file contains the service invocation logic that is called from all
 * communication backends */

#include "ua_server_internal.h"
#include "ua_services.h"

#ifdef FUZZING_BUILD_MODE_UNSAFE_FOR_PRODUCTION
/* store the authentication token and session ID so we can help fuzzing by
 * setting these values in the next request automatically */
UA_NodeId unsafe_fuzz_authenticationToken = {0, UA_NODEIDTYPE_NUMERIC, {0}};
#endif

/* The counterOffset is the offset of the UA_ServiceCounterDataType for the
 * service in the UA_ SessionDiagnosticsDataType. */
#ifdef UA_ENABLE_DIAGNOSTICS
# define UA_SERVICECOUNTER_OFFSET_NONE(requiresSession) 0, requiresSession
# define UA_SERVICECOUNTER_OFFSET(X, requiresSession) \
    offsetof(UA_SessionDiagnosticsDataType, X), requiresSession
#else
# define UA_SERVICECOUNTER_OFFSET_NONE(requiresSession) requiresSession
# define UA_SERVICECOUNTER_OFFSET(X, requiresSession) requiresSession
#endif

static UA_ServiceDescription serviceDescriptions[] = {
    {UA_NS0ID_GETENDPOINTSREQUEST_ENCODING_DEFAULTBINARY,
     UA_SERVICECOUNTER_OFFSET_NONE(false), Service_GetEndpoints,
     &UA_TYPES[UA_TYPES_GETENDPOINTSREQUEST], &UA_TYPES[UA_TYPES_GETENDPOINTSRESPONSE]},
    {UA_NS0ID_FINDSERVERSREQUEST_ENCODING_DEFAULTBINARY,
     UA_SERVICECOUNTER_OFFSET_NONE(false), Service_FindServers,
     &UA_TYPES[UA_TYPES_FINDSERVERSREQUEST], &UA_TYPES[UA_TYPES_FINDSERVERSRESPONSE]},
    {UA_NS0ID_REGISTERSERVERREQUEST_ENCODING_DEFAULTBINARY,
     UA_SERVICECOUNTER_OFFSET_NONE(false), Service_RegisterServer,
     &UA_TYPES[UA_TYPES_REGISTERSERVERREQUEST], &UA_TYPES[UA_TYPES_REGISTERSERVERRESPONSE]},
    {UA_NS0ID_REGISTERSERVER2REQUEST_ENCODING_DEFAULTBINARY,
    UA_SERVICECOUNTER_OFFSET_NONE(false), Service_RegisterServer2,
    &UA_TYPES[UA_TYPES_REGISTERSERVER2REQUEST], &UA_TYPES[UA_TYPES_REGISTERSERVER2RESPONSE]},
    {UA_NS0ID_FINDSERVERSONNETWORKREQUEST_ENCODING_DEFAULTBINARY,
     UA_SERVICECOUNTER_OFFSET_NONE(false), Service_FindServersOnNetwork,
     &UA_TYPES[UA_TYPES_FINDSERVERSONNETWORKREQUEST], &UA_TYPES[UA_TYPES_FINDSERVERSONNETWORKRESPONSE]},
    {UA_NS0ID_CREATESESSIONREQUEST_ENCODING_DEFAULTBINARY,
     UA_SERVICECOUNTER_OFFSET_NONE(false), NULL,
     &UA_TYPES[UA_TYPES_CREATESESSIONREQUEST], &UA_TYPES[UA_TYPES_CREATESESSIONRESPONSE]},
    {UA_NS0ID_ACTIVATESESSIONREQUEST_ENCODING_DEFAULTBINARY,
     UA_SERVICECOUNTER_OFFSET_NONE(false), NULL,
     &UA_TYPES[UA_TYPES_ACTIVATESESSIONREQUEST],  &UA_TYPES[UA_TYPES_ACTIVATESESSIONRESPONSE]},
    {UA_NS0ID_CLOSESESSIONREQUEST_ENCODING_DEFAULTBINARY,
     UA_SERVICECOUNTER_OFFSET_NONE(true), NULL,
     &UA_TYPES[UA_TYPES_CLOSESESSIONREQUEST], &UA_TYPES[UA_TYPES_CLOSESESSIONRESPONSE]},
    {UA_NS0ID_CANCELREQUEST_ENCODING_DEFAULTBINARY,
     UA_SERVICECOUNTER_OFFSET_NONE(true), Service_Cancel,
     &UA_TYPES[UA_TYPES_CANCELREQUEST], &UA_TYPES[UA_TYPES_CANCELRESPONSE]},
    {UA_NS0ID_READREQUEST_ENCODING_DEFAULTBINARY,
     UA_SERVICECOUNTER_OFFSET(readCount, true), Service_Read,
     &UA_TYPES[UA_TYPES_READREQUEST], &UA_TYPES[UA_TYPES_READRESPONSE]},
    {UA_NS0ID_WRITEREQUEST_ENCODING_DEFAULTBINARY,
     UA_SERVICECOUNTER_OFFSET(writeCount, true), Service_Write,
     &UA_TYPES[UA_TYPES_WRITEREQUEST], &UA_TYPES[UA_TYPES_WRITERESPONSE]},
    {UA_NS0ID_BROWSEREQUEST_ENCODING_DEFAULTBINARY,
     UA_SERVICECOUNTER_OFFSET(browseCount, true), Service_Browse,
     &UA_TYPES[UA_TYPES_BROWSEREQUEST], &UA_TYPES[UA_TYPES_BROWSERESPONSE]},
    {UA_NS0ID_BROWSENEXTREQUEST_ENCODING_DEFAULTBINARY,
     UA_SERVICECOUNTER_OFFSET(browseNextCount, true), Service_BrowseNext,
     &UA_TYPES[UA_TYPES_BROWSENEXTREQUEST], &UA_TYPES[UA_TYPES_BROWSENEXTRESPONSE]},
    {UA_NS0ID_REGISTERNODESREQUEST_ENCODING_DEFAULTBINARY,
     UA_SERVICECOUNTER_OFFSET(registerNodesCount, true), Service_RegisterNodes,
     &UA_TYPES[UA_TYPES_REGISTERNODESREQUEST], &UA_TYPES[UA_TYPES_REGISTERNODESRESPONSE]},
    {UA_NS0ID_UNREGISTERNODESREQUEST_ENCODING_DEFAULTBINARY,
     UA_SERVICECOUNTER_OFFSET(unregisterNodesCount, true), Service_UnregisterNodes,
     &UA_TYPES[UA_TYPES_UNREGISTERNODESREQUEST], &UA_TYPES[UA_TYPES_UNREGISTERNODESRESPONSE]},
    {UA_NS0ID_TRANSLATEBROWSEPATHSTONODEIDSREQUEST_ENCODING_DEFAULTBINARY,
     UA_SERVICECOUNTER_OFFSET(translateBrowsePathsToNodeIdsCount, true), Service_TranslateBrowsePathsToNodeIds,
     &UA_TYPES[UA_TYPES_TRANSLATEBROWSEPATHSTONODEIDSREQUEST], &UA_TYPES[UA_TYPES_TRANSLATEBROWSEPATHSTONODEIDSRESPONSE]},
#ifdef UA_ENABLE_SUBSCRIPTIONS
    {UA_NS0ID_CREATESUBSCRIPTIONREQUEST_ENCODING_DEFAULTBINARY,
     UA_SERVICECOUNTER_OFFSET(createSubscriptionCount, true), Service_CreateSubscription,
     &UA_TYPES[UA_TYPES_CREATESUBSCRIPTIONREQUEST], &UA_TYPES[UA_TYPES_CREATESUBSCRIPTIONRESPONSE]},
    {UA_NS0ID_PUBLISHREQUEST_ENCODING_DEFAULTBINARY,
     UA_SERVICECOUNTER_OFFSET(publishCount, true), Service_Publish,
     &UA_TYPES[UA_TYPES_PUBLISHREQUEST], &UA_TYPES[UA_TYPES_PUBLISHRESPONSE]},
    {UA_NS0ID_REPUBLISHREQUEST_ENCODING_DEFAULTBINARY,
     UA_SERVICECOUNTER_OFFSET(republishCount, true), Service_Republish,
     &UA_TYPES[UA_TYPES_REPUBLISHREQUEST], &UA_TYPES[UA_TYPES_REPUBLISHRESPONSE]},
    {UA_NS0ID_MODIFYSUBSCRIPTIONREQUEST_ENCODING_DEFAULTBINARY,
     UA_SERVICECOUNTER_OFFSET(modifySubscriptionCount, true), Service_ModifySubscription,
     &UA_TYPES[UA_TYPES_MODIFYSUBSCRIPTIONREQUEST], &UA_TYPES[UA_TYPES_MODIFYSUBSCRIPTIONRESPONSE]},
    {UA_NS0ID_SETPUBLISHINGMODEREQUEST_ENCODING_DEFAULTBINARY,
     UA_SERVICECOUNTER_OFFSET(setPublishingModeCount, true), Service_SetPublishingMode,
     &UA_TYPES[UA_TYPES_SETPUBLISHINGMODEREQUEST], &UA_TYPES[UA_TYPES_SETPUBLISHINGMODERESPONSE]},
    {UA_NS0ID_DELETESUBSCRIPTIONSREQUEST_ENCODING_DEFAULTBINARY,
     UA_SERVICECOUNTER_OFFSET(deleteSubscriptionsCount, true), Service_DeleteSubscriptions,
     &UA_TYPES[UA_TYPES_DELETESUBSCRIPTIONSREQUEST], &UA_TYPES[UA_TYPES_DELETESUBSCRIPTIONSRESPONSE]},
    {UA_NS0ID_TRANSFERSUBSCRIPTIONSREQUEST_ENCODING_DEFAULTBINARY,
     UA_SERVICECOUNTER_OFFSET(transferSubscriptionsCount, true), Service_TransferSubscriptions,
     &UA_TYPES[UA_TYPES_TRANSFERSUBSCRIPTIONSREQUEST], &UA_TYPES[UA_TYPES_TRANSFERSUBSCRIPTIONSRESPONSE]},
    {UA_NS0ID_CREATEMONITOREDITEMSREQUEST_ENCODING_DEFAULTBINARY,
     UA_SERVICECOUNTER_OFFSET(createMonitoredItemsCount, true), Service_CreateMonitoredItems,
     &UA_TYPES[UA_TYPES_CREATEMONITOREDITEMSREQUEST], &UA_TYPES[UA_TYPES_CREATEMONITOREDITEMSRESPONSE]},
    {UA_NS0ID_DELETEMONITOREDITEMSREQUEST_ENCODING_DEFAULTBINARY,
     UA_SERVICECOUNTER_OFFSET(deleteMonitoredItemsCount, true), Service_DeleteMonitoredItems,
     &UA_TYPES[UA_TYPES_DELETEMONITOREDITEMSREQUEST], &UA_TYPES[UA_TYPES_DELETEMONITOREDITEMSRESPONSE]},
    {UA_NS0ID_MODIFYMONITOREDITEMSREQUEST_ENCODING_DEFAULTBINARY,
     UA_SERVICECOUNTER_OFFSET(modifyMonitoredItemsCount, true), Service_ModifyMonitoredItems,
     &UA_TYPES[UA_TYPES_MODIFYMONITOREDITEMSREQUEST], &UA_TYPES[UA_TYPES_MODIFYMONITOREDITEMSRESPONSE]},
    {UA_NS0ID_SETMONITORINGMODEREQUEST_ENCODING_DEFAULTBINARY,
     UA_SERVICECOUNTER_OFFSET(setMonitoringModeCount, true), Service_SetMonitoringMode,
     &UA_TYPES[UA_TYPES_SETMONITORINGMODEREQUEST], &UA_TYPES[UA_TYPES_SETMONITORINGMODERESPONSE]},
    {UA_NS0ID_SETTRIGGERINGREQUEST_ENCODING_DEFAULTBINARY,
     UA_SERVICECOUNTER_OFFSET(setTriggeringCount, true), Service_SetTriggering,
     &UA_TYPES[UA_TYPES_SETTRIGGERINGREQUEST], &UA_TYPES[UA_TYPES_SETTRIGGERINGRESPONSE]},
#endif
#ifdef UA_ENABLE_HISTORIZING
    {UA_NS0ID_HISTORYREADREQUEST_ENCODING_DEFAULTBINARY,
     UA_SERVICECOUNTER_OFFSET(historyReadCount, true), Service_HistoryRead,
     &UA_TYPES[UA_TYPES_HISTORYREADREQUEST], &UA_TYPES[UA_TYPES_HISTORYREADRESPONSE]},
    {UA_NS0ID_HISTORYUPDATEREQUEST_ENCODING_DEFAULTBINARY,
     UA_SERVICECOUNTER_OFFSET(historyUpdateCount, true), Service_HistoryUpdate,
     &UA_TYPES[UA_TYPES_HISTORYUPDATEREQUEST], &UA_TYPES[UA_TYPES_HISTORYUPDATERESPONSE]},
#endif
    {UA_NS0ID_CALLREQUEST_ENCODING_DEFAULTBINARY,
     UA_SERVICECOUNTER_OFFSET(callCount, true), Service_Call,
     &UA_TYPES[UA_TYPES_CALLREQUEST], &UA_TYPES[UA_TYPES_CALLRESPONSE]},
#ifdef UA_ENABLE_NODEMANAGEMENT
    {UA_NS0ID_ADDNODESREQUEST_ENCODING_DEFAULTBINARY,
     UA_SERVICECOUNTER_OFFSET(addNodesCount, true), Service_AddNodes,
     &UA_TYPES[UA_TYPES_ADDNODESREQUEST], &UA_TYPES[UA_TYPES_ADDNODESRESPONSE]},
    {UA_NS0ID_ADDREFERENCESREQUEST_ENCODING_DEFAULTBINARY,
     UA_SERVICECOUNTER_OFFSET(addReferencesCount, true), Service_AddReferences,
     &UA_TYPES[UA_TYPES_ADDREFERENCESREQUEST], &UA_TYPES[UA_TYPES_ADDREFERENCESRESPONSE]},
    {UA_NS0ID_DELETENODESREQUEST_ENCODING_DEFAULTBINARY,
     UA_SERVICECOUNTER_OFFSET(deleteNodesCount, true), Service_DeleteNodes,
     &UA_TYPES[UA_TYPES_DELETENODESREQUEST], &UA_TYPES[UA_TYPES_DELETENODESRESPONSE]},
    {UA_NS0ID_DELETEREFERENCESREQUEST_ENCODING_DEFAULTBINARY,
     UA_SERVICECOUNTER_OFFSET(deleteReferencesCount, true), Service_DeleteReferences,
     &UA_TYPES[UA_TYPES_DELETEREFERENCESREQUEST], &UA_TYPES[UA_TYPES_DELETEREFERENCESRESPONSE]},
#endif
    {0, UA_SERVICECOUNTER_OFFSET_NONE(false), NULL, NULL, NULL}
};

UA_ServiceDescription *
getServiceDescription(UA_UInt32 requestTypeId) {
    for(size_t i = 0; serviceDescriptions[i].requestTypeId > 0; i++) {
        if(serviceDescriptions[i].requestTypeId == requestTypeId)
            return &serviceDescriptions[i];
    }
    return NULL;
}

UA_StatusCode
decodeBinaryServiceRequestType(const UA_ByteString *message,
                               UA_ServiceDescription **description,
                               size_t *requestOffset,
                               UA_UInt32 *requestTypeId) {
    *description = NULL;
    size_t offset = 0;
    UA_NodeId typeId;
    UA_NodeId_init(&typeId);
    UA_StatusCode res = UA_NodeId_decodeBinary(message, &offset, &typeId);
    if(res != UA_STATUSCODE_GOOD)
        return res;
    if(requestOffset)
        *requestOffset = offset;
    if(typeId.namespaceIndex != 0 ||
       typeId.identifierType != UA_NODEIDTYPE_NUMERIC) {
        UA_NodeId_clear(&typeId);
        return UA_STATUSCODE_BADSERVICEUNSUPPORTED;
    }

    UA_UInt32 numericTypeId = typeId.identifier.numeric;
    UA_NodeId_clear(&typeId);
    if(requestTypeId)
        *requestTypeId = numericTypeId;
    *description = getServiceDescription(numericTypeId);
    if(!*description)
        return UA_STATUSCODE_BADSERVICEUNSUPPORTED;

    return UA_STATUSCODE_GOOD;
}

UA_StatusCode
decodeBinaryRequestHeader(UA_Server *server, const UA_ByteString *message,
                          size_t requestOffset,
                          UA_RequestHeader *requestHeader) {
    UA_RequestHeader_init(requestHeader);
    UA_DecodeBinaryOptions options;
    memset(&options, 0, sizeof(options));
    options.customTypes = serverCustomTypes(server);
    UA_StatusCode res = UA_decodeBinaryInternal(
        message, &requestOffset, requestHeader,
        &UA_TYPES[UA_TYPES_REQUESTHEADER], &options);
    if(res != UA_STATUSCODE_GOOD)
        UA_RequestHeader_clear(requestHeader);
    return res;
}

UA_StatusCode
processSessionRequestHeader(UA_Server *server, UA_SecureChannel *channel,
                            const UA_ServiceDescription *description,
                            UA_RequestHeader *requestHeader,
                            UA_Session **session) {
    UA_LOCK_ASSERT(&server->serviceMutex);
    *session = NULL;

    /* Set the authenticationToken from the create session request to help
     * fuzzing cover more lines. */
#ifdef FUZZING_BUILD_MODE_UNSAFE_FOR_PRODUCTION
    if(!UA_NodeId_isNull(&unsafe_fuzz_authenticationToken)) {
        UA_NodeId_clear(&requestHeader->authenticationToken);
        UA_NodeId_copy(&unsafe_fuzz_authenticationToken,
                       &requestHeader->authenticationToken);
    }
#endif

    UA_StatusCode res = getBoundSession(
        server, channel, &requestHeader->authenticationToken, session);
    if(!*session) {
        if(!description->sessionRequired)
            return UA_STATUSCODE_GOOD;
        if(description->requestType == &UA_TYPES[UA_TYPES_CLOSESESSIONREQUEST])
            return res == UA_STATUSCODE_BADSESSIONCLOSED ? res :
                UA_STATUSCODE_BADSESSIONIDINVALID;
        return res;
    }

    /* CloseSession is intentionally valid before initial activation. */
    if(description->sessionRequired &&
       description->requestType != &UA_TYPES[UA_TYPES_CLOSESESSIONREQUEST] &&
       (*session)->state != UA_SESSIONSTATE_ACTIVATED) {
        UA_Session_remove(server, *session, UA_SHUTDOWNREASON_ABORT);
        *session = NULL;
        return UA_STATUSCODE_BADSESSIONNOTACTIVATED;
    }

    return UA_STATUSCODE_GOOD;
}

UA_StatusCode
decodeBinaryServiceRequestBody(UA_Server *server,
                               const UA_ByteString *message,
                               size_t requestOffset,
                               const UA_ServiceDescription *description,
                               UA_Request *request) {
    size_t offset = requestOffset;

    memset(request, 0, sizeof(*request));
    UA_DecodeBinaryOptions options;
    memset(&options, 0, sizeof(options));
    options.customTypes = serverCustomTypes(server);
    UA_StatusCode res = UA_decodeBinaryInternal(
        message, &offset, request, description->requestType, &options);
    if(res == UA_STATUSCODE_GOOD && offset != message->length)
        res = UA_STATUSCODE_BADDECODINGERROR;
    if(res != UA_STATUSCODE_GOOD)
        UA_clear(request, description->requestType);
    return res;
}

/* Allocates the results array and iterates over it to execute the operations
 * within a request */
UA_StatusCode
allocProcessServiceOperations(UA_Server *server, UA_Session *session,
                              UA_ServiceOperation operationCallback,
                              const void *context, const size_t *requestOperations,
                              const UA_DataType *requestOperationsType,
                              size_t *responseOperations,
                              const UA_DataType *responseOperationsType) {
    size_t ops = *requestOperations;
    if(ops == 0)
        return UA_STATUSCODE_BADNOTHINGTODO;

    /* No padding after size_t */
    void **respPos = (void**)((uintptr_t)responseOperations + sizeof(size_t));
    *respPos = UA_Array_new(ops, responseOperationsType);
    if(!(*respPos))
        return UA_STATUSCODE_BADOUTOFMEMORY;

    *responseOperations = ops;
    uintptr_t respOp = (uintptr_t)*respPos;
    /* No padding after size_t */
    uintptr_t reqOp = *(uintptr_t*)((uintptr_t)requestOperations + sizeof(size_t));
    for(size_t i = 0; i < ops; i++) {
        operationCallback(server, session, context, (void*)reqOp, (void*)respOp);
        if(session && session->state == UA_SESSIONSTATE_CLOSED)
            return UA_STATUSCODE_BADSESSIONCLOSED;
        reqOp += requestOperationsType->memSize;
        respOp += responseOperationsType->memSize;
    }
    return UA_STATUSCODE_GOOD;
}

static UA_UInt32
getUacpRequestId(const UA_SecureChannel *channel, UA_UInt64 responseToken) {
    if(channel->transport != UA_SECURECHANNEL_TRANSPORT_UACP)
        return 0;
    UA_assert(responseToken <= UINT32_MAX);
    return (UA_UInt32)responseToken;
}

void
notifyService(UA_Server *server, UA_ApplicationNotificationType type,
               UA_UInt32 channelId, UA_NodeId sessionId,
               UA_UInt32 requestId, UA_NodeId serviceTypeId) {
    /* Stack-local payload remains intact across reentrant notifications. */
    UA_KeyValuePair payload[4] = {
        {{0, UA_STRING_STATIC("securechannel-id")}, {0}},
        {{0, UA_STRING_STATIC("session-id")}, {0}},
        {{0, UA_STRING_STATIC("request-id")}, {0}},
        {{0, UA_STRING_STATIC("service-type")}, {0}}
    };
    UA_Variant_setScalar(&payload[0].value, &channelId, &UA_TYPES[UA_TYPES_UINT32]);
    UA_Variant_setScalar(&payload[1].value, &sessionId, &UA_TYPES[UA_TYPES_NODEID]);
    UA_Variant_setScalar(&payload[2].value, &requestId, &UA_TYPES[UA_TYPES_UINT32]);
    UA_Variant_setScalar(&payload[3].value, &serviceTypeId, &UA_TYPES[UA_TYPES_NODEID]);
    UA_KeyValueMap map = {4, payload};
    notifyApplication(server, type, map);
}

static UA_Boolean
processServiceInternal(UA_Server *server, UA_SecureChannel *channel, UA_Session *session,
                       UA_UInt64 responseToken, UA_ServiceDescription *sd,
                       const UA_Request *request, UA_Response *response) {
    UA_ResponseHeader *rh = &response->responseHeader;

    /* A callback before service execution can close the resolved Session. */
    if(session && session->state == UA_SESSIONSTATE_CLOSED) {
        rh->serviceResult = UA_STATUSCODE_BADSESSIONCLOSED;
        return true;
    }

    /* Check timestamp in the request header */
    if(request->requestHeader.timestamp == 0 &&
       server->config.verifyRequestTimestamp <= UA_RULEHANDLING_WARN) {
        UA_LOG_WARNING_CHANNEL(server->config.logging, channel,
                               "The server sends no timestamp in the request header. "
                               "See the 'verifyRequestTimestamp' setting.");
        if(server->config.verifyRequestTimestamp <= UA_RULEHANDLING_ABORT) {
            rh->serviceResult = UA_STATUSCODE_BADINVALIDTIMESTAMP;
            return true;
        }
    }

    /* If it is an unencrypted (#None) channel, only allow the discovery services */
    if(server->config.securityPolicyNoneDiscoveryOnly &&
       channel->securityPolicy->policyType == UA_SECURITYPOLICYTYPE_NONE &&
       sd->requestType != &UA_TYPES[UA_TYPES_GETENDPOINTSREQUEST] &&
       sd->requestType != &UA_TYPES[UA_TYPES_FINDSERVERSREQUEST]
       && sd->requestType != &UA_TYPES[UA_TYPES_FINDSERVERSONNETWORKREQUEST]
       ) {
        rh->serviceResult = UA_STATUSCODE_BADSECURITYPOLICYREJECTED;
        return true;
    }

    /* Session lifecycle services */
    if(sd->requestType == &UA_TYPES[UA_TYPES_CREATESESSIONREQUEST] ||
       sd->requestType == &UA_TYPES[UA_TYPES_ACTIVATESESSIONREQUEST] ||
       sd->requestType == &UA_TYPES[UA_TYPES_CLOSESESSIONREQUEST]) {
        if(sd->requestType == &UA_TYPES[UA_TYPES_CREATESESSIONREQUEST])
            Service_CreateSession(server, channel, request, response);
        else if(sd->requestType == &UA_TYPES[UA_TYPES_ACTIVATESESSIONREQUEST])
            Service_ActivateSession(server, channel, request, response);
        else
            Service_CloseSession(server, session, request, response);
        /* Store the authentication token created during CreateSession to help
         * fuzzing cover more lines */
#ifdef FUZZING_BUILD_MODE_UNSAFE_FOR_PRODUCTION
        if(sd->requestType == &UA_TYPES[UA_TYPES_CREATESESSIONREQUEST]) {
            UA_CreateSessionResponse *res = &response->createSessionResponse;
            UA_NodeId_clear(&unsafe_fuzz_authenticationToken);
            UA_NodeId_copy(&res->authenticationToken, &unsafe_fuzz_authenticationToken);
        }
#endif
        return true;
    }

    /* Set an anonymous, inactive session for services that need no session */
    UA_Session anonymousSession;
    if(!session) {
        UA_assert(!sd->sessionRequired);
        UA_Session_init(&anonymousSession);
        anonymousSession.sessionId = UA_NODEID_GUID(0, UA_GUID_NULL);
        anonymousSession.channel = channel;
        session = &anonymousSession;
    }

    UA_assert(!sd->sessionRequired ||
              session->state == UA_SESSIONSTATE_ACTIVATED);

    /* Update the session lifetime */
    UA_EventLoop *el = server->config.eventLoop;
    UA_DateTime nowMonotonic = el->dateTime_nowMonotonic(el);
    UA_DateTime now = el->dateTime_now(el);
    UA_Session_updateLifetime(session, now, nowMonotonic);

    /* Store the response token -- will be used to create async responses */
    server->asyncManager.currentResponseToken = responseToken;
    server->asyncManager.currentUacpRequestId =
        getUacpRequestId(channel, responseToken);

    /* Execute the service. A user callback inside the service can close the
     * Session. For synchronous services, do not return a successful response
     * for a Session that became closed during the operation. */
    UA_Boolean done = sd->serviceCallback(server, session, request, response);
    if(done && session->state == UA_SESSIONSTATE_CLOSED)
        rh->serviceResult = UA_STATUSCODE_BADSESSIONCLOSED;
    return done;
}

static UA_Boolean
processRequest(UA_Server *server, UA_SecureChannel *channel,
               UA_Session *session, UA_UInt64 responseToken,
               UA_ServiceDescription *sd, const UA_Request *request,
               UA_Response *response) {
    UA_LOCK_ASSERT(&server->serviceMutex);
    UA_assert(!sd->sessionRequired || session);
    UA_NodeId sessionId = (session) ? session->sessionId : UA_NODEID_NULL;
    UA_UInt32 uacpRequestId = getUacpRequestId(channel, responseToken);

    UA_UInt32 channelId = channel->securityToken.channelId;
    notifyService(server, UA_APPLICATIONNOTIFICATIONTYPE_SERVICE_BEGIN,
                  channelId, sessionId, uacpRequestId, sd->requestType->typeId);

    /* Prepare audit events handling */
    beginModelChange(server);
    server->currentRequest = &request->requestHeader;

    /* Process the service */
    UA_Boolean done = processServiceInternal(server, channel, session,
                                             responseToken, sd, request,
                                             response);

    /* Unwind audit events handling */
    endModelChange(server);
    server->currentRequest = NULL;

#ifdef UA_ENABLE_SUBSCRIPTIONS_EVENTS
    UA_assert(server->modelChangeDepth == 0);
#endif

    /* Notify with UA_APPLICATIONNOTIFICATIONTYPE_SERVICE_END if the service was
     * completed synchronously. For async completion of a service, this gets
     * called eventually in ua_server_async.c. */
    UA_ApplicationNotificationType nt = done ? UA_APPLICATIONNOTIFICATIONTYPE_SERVICE_END :
        UA_APPLICATIONNOTIFICATIONTYPE_SERVICE_ASYNC;
    notifyService(server, nt, channelId, sessionId, uacpRequestId, sd->requestType->typeId);

    /* Update the service statistics */
#ifdef UA_ENABLE_DIAGNOSTICS
    if(session && session->state != UA_SESSIONSTATE_CLOSED) {
        session->diagnostics.totalRequestCount.totalCount++;
        if(response->responseHeader.serviceResult != UA_STATUSCODE_GOOD)
            session->diagnostics.totalRequestCount.errorCount++;
        if(sd->counterOffset != 0) {
            UA_ServiceCounterDataType *serviceCounter = (UA_ServiceCounterDataType*)
                (((uintptr_t)&session->diagnostics) + sd->counterOffset);
            serviceCounter->totalCount++;
            if(response->responseHeader.serviceResult != UA_STATUSCODE_GOOD)
                serviceCounter->errorCount++;
        }
    }
#endif

    return done;
}

UA_Boolean
processDecodedServiceRequest(UA_Server *server, UA_SecureChannel *channel,
                             UA_Session *session, UA_UInt64 responseToken,
                             UA_ServiceDescription *sd,
                             const UA_Request *request, UA_Response *response) {
    UA_LOCK_ASSERT(&server->serviceMutex);
    UA_init(response, sd->responseType);
    response->responseHeader.requestHandle =
        request->requestHeader.requestHandle;
    return processRequest(server, channel, session, responseToken, sd, request,
                          response);
}

void
abandonServiceRequest(UA_Server *server, UA_SecureChannel *channel,
                      UA_UInt64 responseToken) {
    UA_LOCK_ASSERT(&server->serviceMutex);
#ifdef UA_ENABLE_SUBSCRIPTIONS
    for(UA_Session *session = channel->sessions; session;
        session = session->next) {
        UA_PublishResponseEntry *pre, *next, *previous = NULL;
        SIMPLEQ_FOREACH_SAFE(pre, &session->responseQueue, listEntry, next) {
            if(pre->responseToken != responseToken) {
                previous = pre;
                continue;
            }
            if(previous)
                SIMPLEQ_REMOVE_AFTER(&session->responseQueue, previous,
                                     listEntry);
            else
                SIMPLEQ_REMOVE_HEAD(&session->responseQueue, listEntry);
            session->responseQueueSize--;
            UA_PublishResponse_clear(&pre->response);
            UA_free(pre);
            UA_LOG_DEBUG_SESSION(server->config.logging, session,
                                 "Removed abandoned Publish response token %"
                                 PRIu64, responseToken);
            break;
        }
    }
#endif
    UA_AsyncManager_abandon(server, channel, responseToken);
}
