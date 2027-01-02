/* This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/.
 *
 *    Copyright 2014-2022 (c) Fraunhofer IOSB (Author: Julius Pfrommer)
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

#include <open62541/types.h>
#include <open62541/transport_generated.h>

#include "ua_server_internal.h"
#include "mp_printf.h"
#include "ua_services.h"

#ifdef UA_DEBUG_DUMP_PKGS_FILE
void UA_debug_dumpCompleteChunk(UA_Server *const server, UA_ByteString *messageBuffer);
#endif

static void
setBinaryProtocolManagerState(UA_BinaryProtocolManager *bpm,
                              UA_LifecycleState state) {
    if(state == bpm->drv.state)
        return;
    bpm->drv.state = state;
}

void
deleteServerSecureChannel(UA_Server *server, UA_SecureChannel *channel) {
    UA_LOCK_ASSERT(&server->serviceMutex);
    UA_assert(channel->transport == UA_SECURECHANNEL_TRANSPORT_UACP);

    /* Clean up the SecureChannel. This is the only place where
     * UA_SecureChannel_clear must be called within the server code-base.
     *
     * Activated sessions are detached so they can be re-activated on a new
     * channel. Non-activated sessions are deleted (Part 4, §5.6.3). */
    while(channel->sessions) {
        UA_Session *session = channel->sessions;
        if(session->state == UA_SESSIONSTATE_CLOSED)
            UA_Session_detachFromSecureChannel(server, session);
        else if(session->state != UA_SESSIONSTATE_ACTIVATED)
            UA_Session_remove(server, session, UA_SHUTDOWNREASON_PURGE);
        else
            UA_Session_detachFromSecureChannel(server, session);
    }

    /* Detach the channel from the server list */
    unregisterSecureChannel(server, channel);

    UA_ServerConfig *sc = &server->config;

    /* Update the statistics */
    UA_SecureChannelStatistics *scs = &server->secureChannelStatistics;
    scs->currentChannelCount--;
    switch(channel->shutdownReason) {
    case UA_SHUTDOWNREASON_CLOSE:
        UA_LOG_INFO_CHANNEL(sc->logging, channel, "SecureChannel closed");
        break;
    case UA_SHUTDOWNREASON_TIMEOUT:
        UA_LOG_INFO_CHANNEL(sc->logging, channel, "SecureChannel closed due to timeout");
        scs->channelTimeoutCount++;
        break;
    case UA_SHUTDOWNREASON_PURGE:
        UA_LOG_INFO_CHANNEL(sc->logging, channel, "SecureChannel was purged");
        scs->channelPurgeCount++;
        break;
    case UA_SHUTDOWNREASON_REJECT:
    case UA_SHUTDOWNREASON_SECURITYREJECT:
        UA_LOG_INFO_CHANNEL(sc->logging, channel, "SecureChannel was rejected");
        scs->rejectedChannelCount++;
        break;
    case UA_SHUTDOWNREASON_ABORT:
        UA_LOG_INFO_CHANNEL(sc->logging, channel, "SecureChannel was aborted");
        scs->channelAbortCount++;
        break;
    default:
        UA_assert(false);
        break;
    }

    /* Notify the application */
    notifySecureChannel(server, channel,
                        UA_APPLICATIONNOTIFICATIONTYPE_SECURECHANNEL_CLOSED);

    /* Clean up the SecureChannel. This is the only place where
     * UA_SecureChannel_clear must be called within the server code-base. */
    UA_SecureChannel_clear(channel);
    UA_free(channel);
}

static UA_StatusCode
sendServiceMessage(UA_Server *server, UA_SecureChannel *channel,
                   UA_UInt64 responseToken,
                   void *payload, const UA_DataType *payloadType) {
    if(channel->transport == UA_SECURECHANNEL_TRANSPORT_HTTP)
        return sendHttpServiceResponse(server, channel, responseToken, payload,
                                       payloadType);
    if(responseToken > UINT32_MAX)
        return UA_STATUSCODE_BADINTERNALERROR;
    return UA_SecureChannel_sendMSG(channel, (UA_UInt32)responseToken, payload,
                                    payloadType);
}

UA_StatusCode
sendServiceFault(UA_Server *server, UA_SecureChannel *channel,
                 UA_UInt64 responseToken, UA_UInt32 requestHandle,
                 UA_StatusCode statusCode) {
    UA_EventLoop *el = server->config.eventLoop;

    UA_ServiceFault response;
    UA_ServiceFault_init(&response);
    UA_ResponseHeader *responseHeader = &response.responseHeader;
    responseHeader->requestHandle = requestHandle;
    responseHeader->timestamp = el->dateTime_now(el);
    responseHeader->serviceResult = statusCode;

    UA_LOG_DEBUG(channel->securityPolicy->logger, UA_LOGCATEGORY_SERVER,
                 "Sending response for token %" PRIu64
                 " with ServiceResult %s", responseToken,
                 UA_StatusCode_name(statusCode));

    /* Send error message. Message type is MSG and not ERR, since we are on a
     * SecureChannel! */
    return sendServiceMessage(server, channel, responseToken, &response,
                              &UA_TYPES[UA_TYPES_SERVICEFAULT]);
}

/* This is not an ERR message, the connection is not closed afterwards */
static UA_StatusCode
decodeHeaderSendServiceFault(UA_Server *server, UA_SecureChannel *channel,
                             const UA_ByteString *msg, size_t offset,
                             const UA_DataType *responseType, UA_UInt32 requestId,
                             UA_StatusCode error) {
    UA_RequestHeader requestHeader;
    UA_StatusCode retval =
        UA_decodeBinaryInternal(msg, &offset, &requestHeader,
                                &UA_TYPES[UA_TYPES_REQUESTHEADER], NULL);
    if(retval != UA_STATUSCODE_GOOD)
        return retval;
    retval = sendServiceFault(server, channel, requestId,
                              requestHeader.requestHandle, error);
    UA_RequestHeader_clear(&requestHeader);
    return retval;
}

/*************************/
/* Process Message Types */
/*************************/

/* HEL -> Open up the connection */
static UA_StatusCode
processHEL(UA_Server *server, UA_SecureChannel *channel, const UA_ByteString *msg) {
    UA_LOCK_ASSERT(&server->serviceMutex);

    UA_ConnectionManager *cm = channel->connectionManager;
    if(!cm || (channel->state != UA_SECURECHANNELSTATE_CONNECTED &&
               channel->state != UA_SECURECHANNELSTATE_RHE_SENT))
        return UA_STATUSCODE_BADINTERNALERROR;

    size_t offset = 0; /* Go to the beginning of the TcpHelloMessage */
    UA_TcpHelloMessage helloMessage;
    UA_StatusCode retval =
        UA_decodeBinaryInternal(msg, &offset, &helloMessage,
                                &UA_TRANSPORT[UA_TRANSPORT_TCPHELLOMESSAGE], NULL);
    if(retval != UA_STATUSCODE_GOOD)
        return retval;

    /* HEL has no fields after the EndpointUrl. */
    if(offset != msg->length) {
        UA_String_clear(&helloMessage.endpointUrl);
        return UA_STATUSCODE_BADDECODINGERROR;
    }
    /* Part 6, 7.1.2.3: the EndpointUrl shall be less than 4096 bytes. The
     * resource it identifies is currently not checked. */
    if(helloMessage.endpointUrl.length >= 4096) {
        UA_String_clear(&helloMessage.endpointUrl);
        return UA_STATUSCODE_BADTCPENDPOINTURLINVALID;
    }
    retval = UA_String_copy(&helloMessage.endpointUrl, &channel->endpointUrl);
    UA_String_clear(&helloMessage.endpointUrl);
    if(retval != UA_STATUSCODE_GOOD)
        return retval;

    /* Parameterize the connection. The TcpHelloMessage casts to a
     * TcpAcknowledgeMessage. */
    retval = UA_SecureChannel_processHELACK(channel,
                                            (UA_TcpAcknowledgeMessage*)&helloMessage);
    if(retval != UA_STATUSCODE_GOOD) {
        UA_LOG_INFO_CHANNEL(server->config.logging, channel,
                            "Error during the HEL/ACK handshake");
        return retval;
    }

    /* Get the send buffer from the network layer */
    UA_ByteString ack_msg;
    UA_ByteString_init(&ack_msg);
    retval = cm->allocNetworkBuffer(cm, channel->connectionId,
                                    &ack_msg, channel->config.sendBufferSize);
    if(retval != UA_STATUSCODE_GOOD)
        return retval;

    /* Build acknowledge response */
    UA_TcpAcknowledgeMessage ackMessage;
    ackMessage.protocolVersion = 0;
    ackMessage.receiveBufferSize = channel->config.recvBufferSize;
    ackMessage.sendBufferSize = channel->config.sendBufferSize;
    ackMessage.maxMessageSize = channel->config.localMaxMessageSize;
    ackMessage.maxChunkCount = channel->config.localMaxChunkCount;

    UA_TcpMessageHeader ackHeader;
    ackHeader.messageTypeAndChunkType = UA_MESSAGETYPE_ACK + UA_CHUNKTYPE_FINAL;
    ackHeader.messageSize = 8 + 20; /* ackHeader + ackMessage */

    /* Encode and send the response */
    UA_Byte *bufPos = ack_msg.data;
    const UA_Byte *bufEnd = &ack_msg.data[ack_msg.length];
    retval |= UA_encodeBinaryInternal(&ackHeader,
                                      &UA_TRANSPORT[UA_TRANSPORT_TCPMESSAGEHEADER],
                                      &bufPos, &bufEnd, NULL, NULL, NULL);
    retval |= UA_encodeBinaryInternal(&ackMessage,
                                      &UA_TRANSPORT[UA_TRANSPORT_TCPACKNOWLEDGEMESSAGE],
                                      &bufPos, &bufEnd, NULL, NULL, NULL);
    if(retval != UA_STATUSCODE_GOOD) {
        cm->freeNetworkBuffer(cm, channel->connectionId, &ack_msg);
        return retval;
    }

    ack_msg.length = ackHeader.messageSize;
    retval = cm->sendWithConnection(cm, channel->connectionId, &UA_KEYVALUEMAP_NULL, &ack_msg);
    if(retval == UA_STATUSCODE_GOOD)
        channel->state = UA_SECURECHANNELSTATE_ACK_SENT;
    return retval;
}

/* OPN -> Open up/renew the securechannel */
static UA_StatusCode
processOPN(UA_Server *server, UA_SecureChannel *channel,
           const UA_UInt32 requestId, const UA_ByteString *msg) {
    UA_LOCK_ASSERT(&server->serviceMutex);

    if(channel->state != UA_SECURECHANNELSTATE_ACK_SENT &&
       channel->state != UA_SECURECHANNELSTATE_OPEN)
        return UA_STATUSCODE_BADINTERNALERROR;
    /* Decode the request */
    UA_NodeId requestType;
    UA_OpenSecureChannelRequest openSecureChannelRequest;
    size_t offset = 0;
    UA_StatusCode retval = UA_NodeId_decodeBinary(msg, &offset, &requestType);
    if(retval != UA_STATUSCODE_GOOD) {
        UA_NodeId_clear(&requestType);
        UA_LOG_WARNING_CHANNEL(server->config.logging, channel,
                               "Could not decode the NodeId. "
                               "Closing the SecureChannel.");
        UA_SecureChannel_shutdown(channel, UA_SHUTDOWNREASON_REJECT);
        return retval;
    }
    retval = UA_decodeBinaryInternal(msg, &offset, &openSecureChannelRequest,
                                     &UA_TYPES[UA_TYPES_OPENSECURECHANNELREQUEST], NULL);

    /* Error occurred */
    const UA_NodeId *opnRequestId =
        &UA_TYPES[UA_TYPES_OPENSECURECHANNELREQUEST].binaryEncodingId;
    if(retval != UA_STATUSCODE_GOOD || !UA_NodeId_equal(&requestType, opnRequestId)) {
        UA_NodeId_clear(&requestType);
        UA_OpenSecureChannelRequest_clear(&openSecureChannelRequest);
        UA_LOG_WARNING_CHANNEL(server->config.logging, channel,
                               "Could not decode the OPN message. "
                               "Closing the SecureChannel.");
        UA_SecureChannel_shutdown(channel, UA_SHUTDOWNREASON_REJECT);
        return retval;
    }
    UA_NodeId_clear(&requestType);

    /* Call the service */
    UA_OpenSecureChannelResponse openScResponse;
    UA_OpenSecureChannelResponse_init(&openScResponse);
    Service_OpenSecureChannel(server, channel, &openSecureChannelRequest, &openScResponse);
    UA_OpenSecureChannelRequest_clear(&openSecureChannelRequest);
    if(openScResponse.responseHeader.serviceResult != UA_STATUSCODE_GOOD) {
        UA_LOG_WARNING_CHANNEL(server->config.logging, channel,
                               "Could not open a SecureChannel. "
                               "Closing the connection.");
        UA_SecureChannel_shutdown(channel, UA_SHUTDOWNREASON_REJECT);
        return openScResponse.responseHeader.serviceResult;
    }

    /* Send the response */
    retval = UA_SecureChannel_sendOPN(channel, requestId, &openScResponse,
                                      &UA_TYPES[UA_TYPES_OPENSECURECHANNELRESPONSE]);
    UA_OpenSecureChannelResponse_clear(&openScResponse);
    if(retval != UA_STATUSCODE_GOOD) {
        UA_LOG_WARNING_CHANNEL(server->config.logging, channel,
                               "Could not send the OPN answer with error code %s",
                               UA_StatusCode_name(retval));
        UA_SecureChannel_shutdown(channel, UA_SHUTDOWNREASON_REJECT);
    }

    return retval;
}

/* The responseHeader must have the requestHandle already set */
UA_StatusCode
sendResponse(UA_Server *server, UA_SecureChannel *channel,
             UA_UInt64 responseToken, UA_Response *response,
             const UA_DataType *responseType) {
    if(!channel)
        return UA_STATUSCODE_BADINTERNALERROR;

    /* If the overall service call failed, answer with a ServiceFault */
    if(response->responseHeader.serviceResult != UA_STATUSCODE_GOOD)
        return sendServiceFault(server, channel, responseToken,
                                response->responseHeader.requestHandle,
                                response->responseHeader.serviceResult);

    /* Prepare the ResponseHeader */
    UA_EventLoop *el = server->config.eventLoop;
    response->responseHeader.timestamp = el->dateTime_now(el);
    UA_StatusCode res =
        sendServiceMessage(server, channel, responseToken, response,
                           responseType);
    return res;
}

static UA_StatusCode
processMSG(UA_Server *server, UA_SecureChannel *channel,
           UA_UInt32 requestId, const UA_ByteString *msg) {
    UA_LOCK_ASSERT(&server->serviceMutex);

    if(channel->state != UA_SECURECHANNELSTATE_OPEN)
        return UA_STATUSCODE_BADINTERNALERROR;

    /* Decode the service type and body shared by all Binary transports. */
    UA_Request request;
    UA_ServiceDescription *sd = NULL;
    size_t requestOffset = 0;
    UA_UInt32 requestTypeId = 0;
    UA_DecodeBinaryOptions options = {0};
    options.customTypes = serverCustomTypes(server);
    UA_StatusCode retval = decodeBinaryServiceRequest(
        msg, &sd, &request, &requestOffset, &requestTypeId, &options);
    if(retval != UA_STATUSCODE_GOOD) {
        if(!sd && requestTypeId ==
           UA_NS0ID_CREATESUBSCRIPTIONREQUEST_ENCODING_DEFAULTBINARY) {
            UA_LOG_INFO_CHANNEL(server->config.logging, channel,
                                "Client requested a subscription, "
                                "but those are not enabled in the build");
        } else if(!sd) {
            UA_LOG_INFO_CHANNEL(server->config.logging, channel,
                                "Unknown request with type identifier %" PRIi32,
                                requestTypeId);
        } else {
            UA_LOG_DEBUG_CHANNEL(server->config.logging, channel,
                                 "Could not decode the request with StatusCode %s",
                                 UA_StatusCode_name(retval));
        }
        const UA_DataType *responseType = sd ? sd->responseType :
            &UA_TYPES[UA_TYPES_SERVICEFAULT];
        return decodeHeaderSendServiceFault(server, channel, msg,
                                            requestOffset, responseType,
                                            requestId, retval);
    }

    UA_Response response;

    lockServer(server);

    UA_Boolean done = processDecodedServiceRequest(
        server, channel, requestId, sd, &request, &response);

    /* Send response if not async */
    if(UA_LIKELY(done))
        retval = sendResponse(server, channel, requestId, &response, sd->responseType);

    unlockServer(server);

    /* Clean up */
    UA_clear(&request, sd->requestType);
    UA_clear(&response, sd->responseType);
    return retval;
}

/* Takes decoded messages starting at the nodeid of the content type. */
UA_StatusCode
processSecureChannelMessage(UA_Server *server, UA_SecureChannel *channel,
                            UA_MessageType messagetype, UA_UInt32 requestId,
                            UA_ByteString *message) {
    UA_LOCK_ASSERT(&server->serviceMutex);

    /* MSG resolves the request token in the shared service dispatcher.
     * Channel-level messages carry no session identity. */
    UA_StatusCode retval = UA_STATUSCODE_GOOD;
    if(messagetype != UA_MESSAGETYPE_MSG) {
        retval = pushSession(server, NULL);
        if(retval != UA_STATUSCODE_GOOD)
            return retval;
    }
    switch(messagetype) {
    case UA_MESSAGETYPE_HEL:
        UA_LOG_TRACE_CHANNEL(server->config.logging, channel, "Process a HEL message");
        retval = processHEL(server, channel, message);
        break;
    case UA_MESSAGETYPE_OPN:
        UA_LOG_TRACE_CHANNEL(server->config.logging, channel, "Process an OPN message");
        retval = processOPN(server, channel, requestId, message);
        break;
    case UA_MESSAGETYPE_MSG:
        UA_LOG_TRACE_CHANNEL(server->config.logging, channel, "Process a MSG");
        retval = processMSG(server, channel, requestId, message);
        break;
    case UA_MESSAGETYPE_CLO:
        UA_LOG_TRACE_CHANNEL(server->config.logging, channel, "Process a CLO");
        Service_CloseSecureChannel(server, channel); /* Regular close */
        break;
    default:
        UA_LOG_TRACE_CHANNEL(server->config.logging, channel, "Invalid message type");
        retval = UA_STATUSCODE_BADTCPMESSAGETYPEINVALID;
        break;
    }
    if(messagetype != UA_MESSAGETYPE_MSG)
        popSession(server);
    if(retval != UA_STATUSCODE_GOOD) {
        if(!UA_SecureChannel_isConnected(channel)) {
            UA_LOG_INFO_CHANNEL(server->config.logging, channel,
                                "Processing the message failed. Channel already closed "
                                "with StatusCode %s. ", UA_StatusCode_name(retval));
            return retval;
        }

        UA_LOG_INFO_CHANNEL(server->config.logging, channel,
                            "Processing the message failed with StatusCode %s. "
                            "Closing the channel.", UA_StatusCode_name(retval));
        UA_TcpErrorMessage errMsg;
        UA_TcpErrorMessage_init(&errMsg);
        errMsg.error = retval;
        UA_SecureChannel_sendERR(channel, &errMsg);
        UA_ShutdownReason reason;
        switch(retval) {
        case UA_STATUSCODE_BADSECURITYMODEREJECTED:
        case UA_STATUSCODE_BADSECURITYCHECKSFAILED:
        case UA_STATUSCODE_BADSECURECHANNELIDINVALID:
        case UA_STATUSCODE_BADSECURECHANNELTOKENUNKNOWN:
        case UA_STATUSCODE_BADSECURITYPOLICYREJECTED:
        case UA_STATUSCODE_BADCERTIFICATEUSENOTALLOWED:
            reason = UA_SHUTDOWNREASON_SECURITYREJECT;
            break;
        default:
            reason = UA_SHUTDOWNREASON_CLOSE;
            break;
        }
        UA_SecureChannel_shutdown(channel, reason);
    }

    return retval;
}

/* Remove the first channel that has no activated session attached. A
 * Session created but never activated does not represent an authenticated
 * client and must not keep its SecureChannel from being reclaimed. */
static UA_Boolean
purgeFirstUascChannelWithoutSession(UA_Server *server) {
    UA_SecureChannel *channel;
    TAILQ_FOREACH(channel, &server->channels, serverEntry) {
        if(channel->transport != UA_SECURECHANNEL_TRANSPORT_UACP)
            continue;
        UA_Boolean hasActivatedSession = false;
        for(UA_Session *s = channel->sessions; s; s = s->next) {
            if(s->state == UA_SESSIONSTATE_ACTIVATED) {
                hasActivatedSession = true;
                break;
            }
        }
        if(hasActivatedSession)
            continue;
        UA_LOG_INFO_CHANNEL(server->config.logging, channel,
                            "Channel was purged since maxSecureChannels was "
                            "reached and channel had no activated session attached");
        UA_SecureChannel_shutdown(channel, UA_SHUTDOWNREASON_PURGE);
        return true;
    }
    return false;
}

UA_StatusCode
createServerSecureChannel(UA_Server *server,
                          const UA_ConnectionConfig *connectionConfig,
                          UA_ConnectionManager *cm,
                          uintptr_t connectionId, const UA_KeyValueMap *params,
                          UA_SecureChannel **outChannel) {
    UA_LOCK_ASSERT(&server->serviceMutex);
    UA_ServerConfig *config = &server->config;

    UA_SecureChannelStatistics *scs = &server->secureChannelStatistics;
    if(config->maxSecureChannels != 0 &&
       scs->currentChannelCount >= config->maxSecureChannels &&
       !purgeFirstUascChannelWithoutSession(server))
        return UA_STATUSCODE_BADOUTOFMEMORY;

    /* Allocate memory for the SecureChannel */
    UA_SecureChannel *channel = (UA_SecureChannel*)
        UA_calloc(1, sizeof(UA_SecureChannel));
    if(!channel)
        return UA_STATUSCODE_BADOUTOFMEMORY;

    /* Set up the initial connection config */
    UA_ConnectionConfig connConfig = *connectionConfig;

    /* Further constrain the bufsize if the ConnectionManager has static rx/tx
     * buffers configured. Also applies when tcpBufSize is unset (0), so that
     * chunks always fit into the static buffers. Never constrain below 8192
     * bytes: the transport buffer must be at least that size to fit a single
     * MessageChunk (OPC UA Part 6 v1.05.07 §6.7.1 and §6.7.2.4). */
    const UA_UInt32 *bufSize = (const UA_UInt32 *)
        UA_KeyValueMap_getScalar(&cm->eventSource.params,
                                 UA_QUALIFIEDNAME(0, "recv-bufsize"),
                                 &UA_TYPES[UA_TYPES_UINT32]);
    if(bufSize && *bufSize >= 8192 &&
       (connConfig.recvBufferSize == 0 || *bufSize < connConfig.recvBufferSize))
        connConfig.recvBufferSize = *bufSize;
    bufSize = (const UA_UInt32 *)
        UA_KeyValueMap_getScalar(&cm->eventSource.params,
                                 UA_QUALIFIEDNAME(0, "send-bufsize"),
                                 &UA_TYPES[UA_TYPES_UINT32]);
    if(bufSize && *bufSize >= 8192 &&
       (connConfig.sendBufferSize == 0 || *bufSize < connConfig.sendBufferSize))
        connConfig.sendBufferSize = *bufSize;

    /* Set upper bounds if not configured */
    if(connConfig.recvBufferSize == 0)
        connConfig.recvBufferSize = 1 << 16; /* 64kB */
    if(connConfig.sendBufferSize == 0)
        connConfig.sendBufferSize = 1 << 16; /* 64kB */
    if(connConfig.localMaxMessageSize == 0)
        connConfig.localMaxMessageSize = 1 << 29; /* 512 MB */
    if(connConfig.remoteMaxMessageSize == 0)
        connConfig.remoteMaxMessageSize = 1 << 29; /* 512 MB */
    if(connConfig.localMaxChunkCount == 0)
        connConfig.localMaxChunkCount = 1 << 14; /* 16384 */
    if(connConfig.remoteMaxChunkCount == 0)
        connConfig.remoteMaxChunkCount = 1 << 14; /* 16384 */

    /* Set up the new SecureChannel */
    UA_SecureChannel_init(channel);
    channel->config = connConfig;
    channel->processOPNHeader = processOPN_AsymHeader;
    channel->processOPNHeaderApplication = server;
#ifdef UA_ENABLE_KEYLOG
    channel->keyLog = &config->keyLog;
    channel->isClient = false;
#endif
    channel->connectionManager = cm;
    channel->connectionId = connectionId;

    /* The remote address is given in the very first callback from the
     * ConnectionManager. */
    if(params) {
        const UA_String *address = (const UA_String *)
            UA_KeyValueMap_getScalar(params, UA_QUALIFIEDNAME(0, "remote-address"),
                                     &UA_TYPES[UA_TYPES_STRING]);
        if(address)
            UA_String_copy(address, &channel->remoteAddress);
    }

    /* Set an initial timeout before the negotiation handshake. So the channel
     * is caught if the client is unresponsive.
     *
     * TODO: Make this a configuration option */
    UA_EventLoop *el = server->config.eventLoop;
    channel->securityToken.createdAt = el->dateTime_nowMonotonic(el);
    channel->securityToken.revisedLifetime = 10000; /* 10s should be enough */

    /* Assign a transport-independent ChannelId and add to the server list. */
    UA_StatusCode res = registerSecureChannel(server, channel);
    if(res != UA_STATUSCODE_GOOD) {
        UA_SecureChannel_clear(channel);
        UA_free(channel);
        return res;
    }

    /* Update the statistics */
    scs->currentChannelCount++;
    scs->cumulatedChannelCount++;

    *outChannel = channel;
    return UA_STATUSCODE_GOOD;
}

/* Callback of a server socket or an active connection.
 *
 * The connectionContext points to one of two possible structures. A
 * double-pointer is used here, so we get re-assign the context to a different
 * memory location within the callback.
 *
 * - The server socket (listening) has an initial NULL context and then gets
 *   assigned to the appropriate UA_ServerConnection slot.
 * - The connection socket (active) initially points to the UA_ServerConnection
 *   slot and then gets assigned to the new SecureChannel instance. */
static void
serverNetworkCallbackLocked(UA_ConnectionManager *cm, uintptr_t connectionId,
                            void *application, void **connectionContext,
                            UA_ConnectionState state,
                            const UA_KeyValueMap *params,
                            UA_ByteString msg) {
    UA_BinaryProtocolManager *bpm = (UA_BinaryProtocolManager*)application;
    UA_LOCK_ASSERT(&bpm->drv.server->serviceMutex);

    /* A server socket that is not yet registered in the server. Register it and
     * set the connection context to the pointer in the
     * bpm->serverConnections list. New connections on that server socket
     * inherit the context (and on the first callback we set the context of
     * client-connections to a SecureChannel). */
    if(*connectionContext == NULL) {
        /* The socket is closing without being previously registered -> ignore */
        if(state == UA_CONNECTIONSTATE_CLOSED ||
           state == UA_CONNECTIONSTATE_CLOSING)
            return;

        /* Cannot register */
        if(bpm->serverConnectionsSize >= UA_MAXSERVERCONNECTIONS) {
            UA_LOG_WARNING(bpm->logging, UA_LOGCATEGORY_SERVER,
                           "Cannot register server socket - too many already open");
            cm->closeConnection(cm, connectionId);
            return;
        }

        /* Find and use a free connection slot */
        bpm->serverConnectionsSize++;
        UA_ServerConnection *sc = bpm->serverConnections;
        while(sc->connectionId != 0)
            sc++;
        sc->state = state;
        sc->connectionId = connectionId;
        sc->connectionManager = cm;
        sc->serverUrl = bpm->openingUrl;
        *connectionContext = (void*)sc; /* Set the context pointer in the connection */

        /* An opening listener may not have its bound endpoint metadata yet. */
        if(state == UA_CONNECTIONSTATE_ESTABLISHED && bpm->addDiscoveryUrl)
            bpm->addDiscoveryUrl(bpm, sc, params);
        return;
    }

    /* Either sc or channel applies. See the comment before this function. */
    UA_ServerConnection *sc = (UA_ServerConnection*)*connectionContext;
    UA_SecureChannel *channel = (UA_SecureChannel*)*connectionContext;
    UA_Boolean serverSocket = (sc >= bpm->serverConnections &&
                               sc < &bpm->serverConnections[UA_MAXSERVERCONNECTIONS]);

    /* The connection is closing. This is the last callback for it. */
    if(state == UA_CONNECTIONSTATE_CLOSING) {
        if(serverSocket) {
            /* Server socket is closed */
            sc->state = UA_CONNECTIONSTATE_CLOSED;
            sc->connectionId = 0;
            bpm->serverConnectionsSize--;
        } else {
            /* A connection attached to a SecureChannel is closing. This is the
             * only place where deleteSecureChannel must be used. */
            TAILQ_REMOVE(&bpm->channels, channel, componentEntry);
            deleteServerSecureChannel(bpm->drv.server, channel);
        }

        /* Set BinaryProtocolManager to STOPPED if it is STOPPING and the last
         * socket just closed */
        if(bpm->drv.state == UA_LIFECYCLESTATE_STOPPING &&
           bpm->serverConnectionsSize == 0 && TAILQ_EMPTY(&bpm->channels)) {
           setBinaryProtocolManagerState(bpm, UA_LIFECYCLESTATE_STOPPED);
        }
        return;
    }

    /* Accepted connections inherit the listener context, but have a different
     * connection identity. Updates to the listener must keep that context. */
    if(serverSocket && sc->connectionManager == cm &&
       sc->connectionId == connectionId) {
        sc->state = state;
        if(state == UA_CONNECTIONSTATE_ESTABLISHED && bpm->addDiscoveryUrl)
            bpm->addDiscoveryUrl(bpm, sc, params);
        return;
    }

    UA_StatusCode retval = UA_STATUSCODE_GOOD;
    if(serverSocket) {
        /* A new connection is opening. This is the only place where
         * createSecureChannel is used. */
        retval = createServerSecureChannel(bpm->drv.server,
                                           &bpm->connectionConfig,
                                           cm, connectionId,
                                           params, &channel);

        if(retval != UA_STATUSCODE_GOOD) {
            UA_LOG_WARNING(bpm->logging, UA_LOGCATEGORY_SERVER,
                           "%S %lu\t| Could not accept the connection with status %s",
                           bpm->protocolName, (unsigned long)sc->connectionId,
                           UA_StatusCode_name(retval));
            *connectionContext = NULL;
            cm->closeConnection(cm, connectionId);
            return;
        }

        /* Keep a reference to the channel in the ConnectionManager */
        TAILQ_INSERT_TAIL(&bpm->channels, channel, componentEntry);

        /* Set the new channel as the new context for the connection */
        *connectionContext = (void*)channel;

        /* Set the channel state to CONNECTED until the HEL message is received */
        channel->state = UA_SECURECHANNELSTATE_CONNECTED;

        UA_LOG_INFO_CHANNEL(bpm->logging, channel, "SecureChannel created");
    }

    /* Received a message on a normal connection */
#ifdef UA_DEBUG_DUMP_PKGS
    UA_dump_hex_pkg(msg.data, msg.length);
#endif
#ifdef UA_DEBUG_DUMP_PKGS_FILE
    UA_debug_dumpCompleteChunk(bpm->drv.server, &msg);
#endif

    UA_EventLoop *el = bpm->drv.server->config.eventLoop;
    UA_DateTime nowMonotonic = el->dateTime_nowMonotonic(el);

    /* Process all complete messages */
    retval = UA_SecureChannel_loadBuffer(channel, msg);
    while(UA_LIKELY(retval == UA_STATUSCODE_GOOD)) {
        UA_MessageType messageType;
        UA_UInt32 requestId = 0;
        UA_ByteString payload = UA_BYTESTRING_NULL;
        UA_Boolean copied = false;
        retval = UA_SecureChannel_getCompleteMessage(channel, &messageType, &requestId,
                                                     &payload, &copied, nowMonotonic);
        if(retval != UA_STATUSCODE_GOOD || payload.length == 0)
            break;
        retval = processSecureChannelMessage(bpm->drv.server, channel,
                                             messageType, requestId, &payload);
        if(copied)
            UA_ByteString_clear(&payload);
    }
    retval |= UA_SecureChannel_persistBuffer(channel);

    if(retval != UA_STATUSCODE_GOOD) {
        UA_LOG_WARNING_CHANNEL(bpm->logging, channel,
                               "Processing the message failed with error %s",
                               UA_StatusCode_name(retval));

        /* Send an ERR message and close the connection */
        UA_TcpErrorMessage error;
        error.error = retval;
        error.reason = UA_STRING_NULL;
        UA_SecureChannel_sendERR(channel, &error);
        UA_SecureChannel_shutdown(channel, UA_SHUTDOWNREASON_ABORT);
    }
}

void
serverNetworkCallback(UA_ConnectionManager *cm, uintptr_t connectionId,
                      void *application, void **connectionContext,
                      UA_ConnectionState state,
                      const UA_KeyValueMap *params,
                      UA_ByteString msg) {
    UA_BinaryProtocolManager *bpm = (UA_BinaryProtocolManager*)application;
    lockServer(bpm->drv.server);
    serverNetworkCallbackLocked(cm, connectionId, application, connectionContext,
                                state, params, msg);
    unlockServer(bpm->drv.server);
}

/* Remove timed out SecureChannels */
static void
secureChannelHouseKeeping(UA_Server *server, void *context) {
    UA_BinaryProtocolManager *bpm = (UA_BinaryProtocolManager*)context;
    lockServer(server);

    UA_EventLoop *el = server->config.eventLoop;
    UA_DateTime nowMonotonic = el->dateTime_nowMonotonic(el);

    UA_SecureChannel *channel, *channelTmp;
    TAILQ_FOREACH_SAFE(channel, &bpm->channels, componentEntry, channelTmp) {
        UA_Boolean timeout = UA_SecureChannel_checkTimeout(channel, nowMonotonic);
        if(timeout) {
            UA_LOG_INFO_CHANNEL(bpm->logging, channel, "SecureChannel has timed out");
            UA_SecureChannel_shutdown(channel, UA_SHUTDOWNREASON_TIMEOUT);
        }
    }
    unlockServer(server);
}

/***************************/
/* Binary Protocol Manager */
/***************************/

static UA_StatusCode
UA_BinaryProtocolManager_start(UA_Driver *drv) {
    UA_BinaryProtocolManager *bpm = (UA_BinaryProtocolManager*)drv;

    /* Set the logging shortcut */
    UA_Server *server = drv->server;
    bpm->logging = server->config.logging;

    UA_StatusCode retVal =
        addRepeatedCallback(server, secureChannelHouseKeeping,
                            bpm, 1000.0, &bpm->houseKeepingCallbackId);
    if(retVal != UA_STATUSCODE_GOOD)
        return retVal;

    retVal = bpm->startTransport(bpm);
    if(retVal != UA_STATUSCODE_GOOD) {
        /* The server can keep running without this transport */
        removeCallback(server, bpm->houseKeepingCallbackId);
        bpm->houseKeepingCallbackId = 0;
        return retVal;
    }

    /* Set the state to started */
    setBinaryProtocolManagerState(bpm, UA_LIFECYCLESTATE_STARTED);

    return UA_STATUSCODE_GOOD;
}

static void
clearDiscoveryUrls(UA_BinaryProtocolManager *bpm) {
    UA_Array_delete(bpm->discoveryUrls, bpm->discoveryUrlsSize,
                    &UA_TYPES[UA_TYPES_STRING]);
    bpm->discoveryUrls = NULL;
    bpm->discoveryUrlsSize = 0;
}

static void
UA_BinaryProtocolManager_stop(UA_Driver *drv) {
    UA_BinaryProtocolManager *bpm = (UA_BinaryProtocolManager*)drv;

    /* Stop the Housekeeping Task */
    removeCallback(bpm->drv.server, bpm->houseKeepingCallbackId);
    bpm->houseKeepingCallbackId = 0;

    /* Stop all SecureChannels */
    UA_SecureChannel *channel, *channelTmp;
    TAILQ_FOREACH_SAFE(channel, &bpm->channels, componentEntry, channelTmp) {
        UA_SecureChannel_shutdown(channel, UA_SHUTDOWNREASON_CLOSE);
    }

    /* Stop all server sockets */
    for(size_t i = 0; i < UA_MAXSERVERCONNECTIONS; i++) {
        UA_ServerConnection *sc = &bpm->serverConnections[i];
        UA_ConnectionManager *cm = sc->connectionManager;
        if(sc->connectionId > 0)
            cm->closeConnection(cm, sc->connectionId);
    }

    /* Remove the discovery urls. Dynamic ports change with the next start. */
    for(size_t i = 0; i < bpm->discoveryUrlsSize; i++)
        removeServerDiscoveryUrl(bpm->drv.server, &bpm->discoveryUrls[i]);
    clearDiscoveryUrls(bpm);

    /* If open sockets remain, set to STOPPING */
    if(bpm->serverConnectionsSize == 0 && TAILQ_EMPTY(&bpm->channels)) {
        setBinaryProtocolManagerState(bpm, UA_LIFECYCLESTATE_STOPPED);
    } else {
        setBinaryProtocolManagerState(bpm, UA_LIFECYCLESTATE_STOPPING);
    }
}

static UA_StatusCode
UA_BinaryProtocolManager_free(UA_Driver *drv) {
    if(drv->state != UA_LIFECYCLESTATE_STOPPED) {
        UA_LOG_ERROR(drv->server->config.logging, UA_LOGCATEGORY_SERVER,
                     "Cannot delete the BinaryProtocolManager because "
                     "it is not stopped");
        return UA_STATUSCODE_BADINTERNALERROR;
    }
    clearDiscoveryUrls((UA_BinaryProtocolManager*)drv);
    UA_free(drv);
    return UA_STATUSCODE_GOOD;
}

void
UA_BinaryProtocolManager_init(
    UA_BinaryProtocolManager *bpm, const UA_String name,
    const UA_String protocolName,
    UA_BinaryProtocolManagerStartTransport startTransport,
    UA_BinaryProtocolManagerAddDiscoveryUrl addDiscoveryUrl) {
    TAILQ_INIT(&bpm->channels);

    bpm->drv.name = name;
    bpm->drv.start = UA_BinaryProtocolManager_start;
    bpm->drv.stop = UA_BinaryProtocolManager_stop;
    bpm->drv.free = UA_BinaryProtocolManager_free;
    bpm->protocolName = protocolName;
    bpm->startTransport = startTransport;
    bpm->addDiscoveryUrl = addDiscoveryUrl;

    /* Gets set during start */
    /* bpm->drv.server = server; */
}

void
UA_BinaryConnectionConfig_set(UA_ConnectionConfig *connectionConfig,
                              UA_UInt32 bufSize, UA_UInt32 maxMsgSize,
                              UA_UInt32 maxChunks) {
    connectionConfig->protocolVersion = 0;
    connectionConfig->recvBufferSize = bufSize;
    connectionConfig->sendBufferSize = bufSize;
    connectionConfig->localMaxMessageSize = maxMsgSize;
    connectionConfig->remoteMaxMessageSize = maxMsgSize;
    connectionConfig->localMaxChunkCount = maxChunks;
    connectionConfig->remoteMaxChunkCount = maxChunks;
}

/*****************/
/* TCP Transport */
/*****************/

static UA_Boolean
isTcpUrl(const UA_String *url) {
    const UA_String prefix = UA_STRING_STATIC("opc.tcp://");
    return url->length >= prefix.length &&
        memcmp(url->data, prefix.data, prefix.length) == 0;
}

/* Listening on all interfaces? */
static UA_Boolean
isWildcardHostname(const UA_String *hostname) {
    const UA_String ipv4 = UA_STRING_STATIC("0.0.0.0");
    const UA_String ipv6 = UA_STRING_STATIC("::");
    return hostname->length == 0 || UA_String_equal(hostname, &ipv4) ||
        UA_String_equal(hostname, &ipv6);
}

/* Is there a server socket that accepts connections for the hostname and port? */
static UA_Boolean
hasServerSocket(const UA_BinaryProtocolManager *bpm, const UA_String *hostname,
                UA_UInt16 port) {
    for(size_t i = 0; i < UA_MAXSERVERCONNECTIONS; i++) {
        const UA_ServerConnection *sc = &bpm->serverConnections[i];
        UA_String scHostname = UA_STRING_NULL;
        UA_UInt16 scPort = 4840; /* default */
        if(sc->connectionId != 0 &&
           UA_parseEndpointUrl(&sc->serverUrl, &scHostname, &scPort,
                               NULL) == UA_STATUSCODE_GOOD &&
           scPort == port &&
           (isWildcardHostname(&scHostname) || UA_String_equal(&scHostname, hostname)))
            return true;
    }
    return false;
}

static void
addTcpUrl(UA_BinaryProtocolManager *bpm, const UA_String *hostname,
          UA_UInt16 port, const UA_String *path) {
    /* Only IPv6 addresses contain a colon. They need brackets in the url. */
    UA_Boolean ipv6 = hostname->length > 0 &&
        memchr(hostname->data, ':', hostname->length) != NULL;
    UA_String url = UA_STRING_NULL;
    UA_StatusCode res =
        UA_String_format(&url, "opc.tcp://%s%S%s:%u%s%S", ipv6 ? "[" : "",
                         *hostname, ipv6 ? "]" : "", (unsigned)port,
                         path->length > 0 ? "/" : "", *path);
    if(res == UA_STATUSCODE_GOOD && addServerDiscoveryUrl(bpm->drv.server, &url))
        res = UA_Array_append((void**)&bpm->discoveryUrls, &bpm->discoveryUrlsSize,
                              &url, &UA_TYPES[UA_TYPES_STRING]);
    if(res != UA_STATUSCODE_GOOD)
        UA_LOG_WARNING(bpm->logging, UA_LOGCATEGORY_SERVER,
                       "Could not register DiscoveryUrl (%s)",
                       UA_StatusCode_name(res));
    UA_String_clear(&url);
}

static void
addTcpDiscoveryUrl(UA_BinaryProtocolManager *bpm,
                   const UA_ServerConnection *sc,
                   const UA_KeyValueMap *params) {
    const UA_UInt16 *port = (const UA_UInt16*)
        UA_KeyValueMap_getScalar(params, UA_QUALIFIEDNAME(0, "listen-port"),
                                 &UA_TYPES[UA_TYPES_UINT16]);
    const UA_String *address = (const UA_String*)
        UA_KeyValueMap_getScalar(params, UA_QUALIFIEDNAME(0, "listen-address"),
                                 &UA_TYPES[UA_TYPES_STRING]);
    if(!port || !address)
        return;

    /* The hostname and port in the server url can be undefined. Use only the
     * path from there. */
    UA_String urlHostname = UA_STRING_NULL;
    UA_String urlPath = UA_STRING_NULL;
    UA_UInt16 urlPort = 0;
    UA_parseEndpointUrl(&sc->serverUrl, &urlHostname, &urlPort, &urlPath);
    addTcpUrl(bpm, address, *port, &urlPath);
}

static UA_StatusCode
createServerConnection(UA_BinaryProtocolManager *bpm,
                       const UA_String *serverUrl) {
    if(!isTcpUrl(serverUrl))
        return UA_STATUSCODE_BADNOTSUPPORTED;

    UA_Server *server = bpm->drv.server;
    UA_ServerConfig *config = &server->config;

    UA_LOCK_ASSERT(&server->serviceMutex);

    /* Extract the protocol, hostname and port from the url */
    UA_String hostname = UA_STRING_NULL;
    UA_String path = UA_STRING_NULL;
    UA_UInt16 port = 4840; /* default */
    UA_StatusCode res = UA_parseEndpointUrl(serverUrl, &hostname, &port, &path);
    if(res != UA_STATUSCODE_GOOD)
        return res;

    UA_String tcpString = UA_STRING("tcp");
    for(UA_EventSource *es = config->eventLoop->eventSources;
        es != NULL; es = es->next) {
        /* Is this a usable connection manager? */
        if(es->eventSourceType != UA_EVENTSOURCETYPE_CONNECTIONMANAGER)
            continue;
        UA_ConnectionManager *cm = (UA_ConnectionManager*)es;
        if(!UA_String_equal(&tcpString, &cm->protocol))
            continue;

        /* Set up the parameters */
        UA_KeyValuePair params[4];
        size_t paramsSize = 3;

        params[0].key = UA_QUALIFIEDNAME(0, "port");
        UA_Variant_setScalar(&params[0].value, &port, &UA_TYPES[UA_TYPES_UINT16]);

        UA_Boolean listen = true;
        params[1].key = UA_QUALIFIEDNAME(0, "listen");
        UA_Variant_setScalar(&params[1].value, &listen, &UA_TYPES[UA_TYPES_BOOLEAN]);

        UA_Boolean reuseaddr = config->tcpReuseAddr;
        params[2].key = UA_QUALIFIEDNAME(0, "reuse");
        UA_Variant_setScalar(&params[2].value, &reuseaddr,
                             &UA_TYPES[UA_TYPES_BOOLEAN]);

        /* The hostname is non-empty */
        if(hostname.length > 0) {
            params[3].key = UA_QUALIFIEDNAME(0, "address");
            UA_Variant_setArray(&params[3].value, &hostname, 1,
                                &UA_TYPES[UA_TYPES_STRING]);
            paramsSize = 4;
        }

        UA_KeyValueMap paramsMap;
        paramsMap.map = params;
        paramsMap.mapSize = paramsSize;

        /* Open the server connection. The callback for every new server socket
         * is called from within openConnection and takes over the url. */
        bpm->openingUrl = *serverUrl;
        res = cm->openConnection(cm, &paramsMap, bpm, NULL,
                                 serverNetworkCallback);
        bpm->openingUrl = UA_STRING_NULL;
        if(res == UA_STATUSCODE_GOOD)
            return res;
    }

    return UA_STATUSCODE_BADINTERNALERROR;
}

static UA_StatusCode
startTcpTransport(UA_BinaryProtocolManager *bpm) {
    UA_Server *server = bpm->drv.server;
    UA_ServerConfig *config = &server->config;

    if(!config->tcpEnabled)
        return UA_STATUSCODE_GOOD;

    UA_BinaryConnectionConfig_set(&bpm->connectionConfig, config->tcpBufSize,
                                  config->tcpMaxMsgSize,
                                  config->tcpMaxChunks);

    /* Open server sockets */
    UA_StatusCode retVal = UA_STATUSCODE_GOOD;
    UA_Boolean haveTcpUrl = false;
    UA_Boolean haveServerSocket = false;
    if(config->serverUrlsSize == 0) {
        /* Empty hostname -> listen on all devices */
        UA_LOG_WARNING(config->logging, UA_LOGCATEGORY_SERVER,
                       "No Server URL configured. Using \"opc.tcp://:4840\" "
                       "to configure the listen socket.");
        UA_String defaultUrl = UA_STRING("opc.tcp://:4840");
        retVal = createServerConnection(bpm, &defaultUrl);
        if(retVal == UA_STATUSCODE_GOOD)
            haveServerSocket = true;
    } else {
        for(size_t i = 0; i < config->serverUrlsSize; i++) {
            if(!isTcpUrl(&config->serverUrls[i]))
                continue;
            haveTcpUrl = true;
            retVal = createServerConnection(bpm, &config->serverUrls[i]);
            if(retVal == UA_STATUSCODE_GOOD)
                haveServerSocket = true;
        }
    }

    /* The TCP transport is optional when another transport is configured. */
    if(config->serverUrlsSize > 0 && !haveTcpUrl)
        return UA_STATUSCODE_GOOD;

    if(!haveServerSocket) {
        UA_LOG_ERROR(config->logging, UA_LOGCATEGORY_SERVER,
                     "The server has no server socket");
        return UA_STATUSCODE_BADINTERNALERROR;
    }

    /* Update the application description to include the server urls for
     * discovery. Don't add the urls with an empty host (listening on all
     * interfaces) or with a dynamic port (port 0). For them, the listen sockets
     * add the url with the hostname and port that are used. */
    for(size_t i = 0; i < config->serverUrlsSize; i++) {
        if(!isTcpUrl(&config->serverUrls[i]))
            continue;
        UA_String hostname = UA_STRING_NULL;
        UA_String path = UA_STRING_NULL;
        UA_UInt16 port = 4840; /* default */
        retVal = UA_parseEndpointUrl(&config->serverUrls[i],
                                     &hostname, &port, &path);
        if(retVal != UA_STATUSCODE_GOOD || hostname.length == 0 || port == 0)
            continue;

        /* Don't add the url if no server socket accepts its connections. That
         * can be the socket of another url. For example with different paths for
         * the same port. Or for an external hostname when listening on all
         * interfaces. */
        if(isWildcardHostname(&hostname) ||
           !hasServerSocket(bpm, &hostname, port))
            continue;

        addTcpUrl(bpm, &hostname, port, &path);
    }

    return UA_STATUSCODE_GOOD;
}

UA_Driver *
UA_BinaryProtocolManager_new(void) {
    UA_BinaryProtocolManager *bpm = (UA_BinaryProtocolManager*)
        UA_calloc(1, sizeof(UA_BinaryProtocolManager));
    if(!bpm)
        return NULL;

    UA_BinaryProtocolManager_init(bpm, UA_STRING("binary"), UA_STRING("TCP"),
                                  startTcpTransport, addTcpDiscoveryUrl);
    return &bpm->drv;
}
