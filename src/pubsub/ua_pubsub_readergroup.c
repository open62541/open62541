/* This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/.
 *
 * Copyright (c) 2017-2025 Fraunhofer IOSB (Author: Andreas Ebner)
 * Copyright (c) 2019 Fraunhofer IOSB (Author: Julius Pfrommer)
 * Copyright (c) 2019 Kalycito Infotech Private Limited
 * Copyright (c) 2021 Fraunhofer IOSB (Author: Jan Hermes)
 * Copyright (c) 2022 Linutronix GmbH (Author: Muddasir Shakil)
 * Copyright 2025 (c) o6 Automation GmbH (Author: Andreas Ebner)
 * Copyright 2025 (c) o6 Automation GmbH (Author: Julius Pfrommer)
 */

#include <open62541/server_pubsub.h>
#include "ua_pubsub_internal.h"

#ifdef UA_ENABLE_PUBSUB /* conditional compilation */

#ifdef UA_ENABLE_PUBSUB_SKS
#include "ua_pubsub_keystorage.h"
#endif

static UA_StatusCode
UA_ReaderGroup_connect(UA_PubSubManager *psm, UA_ReaderGroup *rg, UA_Boolean validate);

static void
UA_ReaderGroup_disconnect(UA_ReaderGroup *rg);

UA_ReaderGroup *
UA_ReaderGroup_find(UA_PubSubManager *psm, const UA_NodeId id) {
    if(!psm)
        return NULL;
    UA_PubSubConnection *psc;
    TAILQ_FOREACH(psc, &psm->connections, listEntry) {
        UA_ReaderGroup *rg;
        LIST_FOREACH(rg, &psc->readerGroups, listEntry) {
            if(UA_NodeId_equal(&id, &rg->head.identifier))
                return rg;
        }
    }
    return NULL;
}

/* ReaderGroup Config Handling */

UA_StatusCode
UA_ReaderGroupConfig_copy(const UA_ReaderGroupConfig *src,
                          UA_ReaderGroupConfig *dst) {
    memcpy(dst, src, sizeof(UA_ReaderGroupConfig));
    dst->name = UA_STRING_NULL;
    dst->groupProperties = UA_KEYVALUEMAP_NULL;
    dst->securityGroupId = UA_STRING_NULL;
    UA_ExtensionObject_init(&dst->transportSettings);
    UA_ExtensionObject_init(&dst->messageSettings);
    dst->securityKeyServices = NULL;

    UA_StatusCode res = UA_STATUSCODE_GOOD;
    res |= UA_String_copy(&src->name, &dst->name);
    res |= UA_NodeId_copy(&src->sessionId, &dst->sessionId);
    res |= UA_KeyValueMap_copy(&src->groupProperties, &dst->groupProperties);
    res |= UA_String_copy(&src->securityGroupId, &dst->securityGroupId);
    res |= UA_ExtensionObject_copy(&src->transportSettings, &dst->transportSettings);
    res |= UA_ExtensionObject_copy(&src->messageSettings, &dst->messageSettings);
    res |= UA_Array_copy(src->securityKeyServices,
                         src->securityKeyServicesSize,
                         (void**)&dst->securityKeyServices,
                         &UA_TYPES[UA_TYPES_ENDPOINTDESCRIPTION]);
    dst->securityKeyServicesSize =
        dst->securityKeyServices ? src->securityKeyServicesSize : 0;
    if(res != UA_STATUSCODE_GOOD)
        UA_ReaderGroupConfig_clear(dst);
    return res;
}

void
UA_ReaderGroupConfig_clear(UA_ReaderGroupConfig *readerGroupConfig) {
    UA_String_clear(&readerGroupConfig->name);
    UA_NodeId_clear(&readerGroupConfig->sessionId);
    UA_KeyValueMap_clear(&readerGroupConfig->groupProperties);
    UA_String_clear(&readerGroupConfig->securityGroupId);
    UA_ExtensionObject_clear(&readerGroupConfig->transportSettings);
    UA_ExtensionObject_clear(&readerGroupConfig->messageSettings);
    UA_Array_delete(readerGroupConfig->securityKeyServices,
                    readerGroupConfig->securityKeyServicesSize,
                    &UA_TYPES[UA_TYPES_ENDPOINTDESCRIPTION]);
    memset(readerGroupConfig, 0, sizeof(UA_ReaderGroupConfig));
}


#ifdef UA_ENABLE_PUBSUB_SKS
static UA_StatusCode
readerGroupAttachSKSKeystorage(UA_PubSubManager *psm, UA_ReaderGroup *rg) {
    /* KeyStorage already connected */
    if(rg->keyStorage)
        return UA_STATUSCODE_GOOD;
    return UA_PubSubKeyStorage_acquireForGroup(
        psm, &rg->config.securityGroupId, rg->config.securityPolicy,
        rg->config.securityMode, &rg->keyStorage);
}
#endif

UA_StatusCode
UA_ReaderGroup_create(UA_PubSubManager *psm, UA_NodeId connectionId,
                      const UA_ReaderGroupConfig *rgc,
                      UA_NodeId *readerGroupId) {
    /* Check for valid readergroup configuration */
    if(!psm || !rgc)
        return UA_STATUSCODE_BADINVALIDARGUMENT;

    /* Search the connection by the given connectionIdentifier */
    UA_PubSubConnection *c = UA_PubSubConnection_find(psm, connectionId);
    if(!c)
        return UA_STATUSCODE_BADNOTFOUND;
    if(c->deleteFlag || c->receiveQueue)
        return UA_STATUSCODE_BADINVALIDSTATE;

    UA_StatusCode retval =
        UA_PubSubSecurityPolicy_validate(rgc->securityPolicy, rgc->securityMode);
    if(retval != UA_STATUSCODE_GOOD)
        return retval;

    /* Allocate memory for new reader group and add settings */
    UA_ReaderGroup *newGroup = (UA_ReaderGroup *)UA_calloc(1, sizeof(UA_ReaderGroup));
    if(!newGroup)
        return UA_STATUSCODE_BADOUTOFMEMORY;

    newGroup->head.componentType = UA_PUBSUBCOMPONENT_READERGROUP;
    newGroup->linkedConnection = c;

    /* Deep copy of the config */
    retval = UA_ReaderGroupConfig_copy(rgc, &newGroup->config);
    if(retval != UA_STATUSCODE_GOOD) {
        UA_free(newGroup);
        return retval;
    }

    /* Add to the connection */
    LIST_INSERT_HEAD(&c->readerGroups, newGroup, listEntry);
    c->readerGroupsSize++;

    /* Cache the log string */
    char tmpLogIdStr[128];
    mp_snprintf(tmpLogIdStr, 128, "%SReaderGroup %N\t| ",
                c->head.logIdString, newGroup->head.identifier);
    newGroup->head.logIdString = UA_STRING_ALLOC(tmpLogIdStr);

    /* Validate the connection settings */
    retval = UA_ReaderGroup_connect(psm, newGroup, true);
    if(retval != UA_STATUSCODE_GOOD) {
        UA_LOG_ERROR_PUBSUB(psm->logging, newGroup,
                            "Could not validate the connection parameters");
        UA_PubSubComponent_freeWithoutLifecycleCallback(psm, &newGroup->head);
        return retval;
    }

    /* Attach SKS Keystorage */
#ifdef UA_ENABLE_PUBSUB_SKS
    if(rgc->securityMode == UA_MESSAGESECURITYMODE_SIGN ||
       rgc->securityMode == UA_MESSAGESECURITYMODE_SIGNANDENCRYPT) {
        retval = readerGroupAttachSKSKeystorage(psm, newGroup);
        if(retval != UA_STATUSCODE_GOOD) {
            UA_LOG_ERROR_PUBSUB(psm->logging, newGroup,
                                "Attaching the SKS KeyStorage failed");
            UA_PubSubComponent_freeWithoutLifecycleCallback(psm, &newGroup->head);
            return retval;
        }
    }
#endif

    /* Create information model representation */
#ifdef UA_ENABLE_PUBSUB_INFORMATIONMODEL
    UA_WITH_PUBSUB_OWNER(psm->drv.server, retval,
        addReaderGroupRepresentation(psm->drv.server, newGroup));
    if(retval != UA_STATUSCODE_GOOD) {
        UA_PubSubComponent_freeWithoutLifecycleCallback(psm, &newGroup->head);
        return retval;
    }
#else
    UA_PubSubManager_generateUniqueNodeId(psm, &newGroup->head.identifier);
#endif

    retval = UA_PubSubComponent_finishCreate(psm, &newGroup->head);
    if(retval != UA_STATUSCODE_GOOD)
        return retval;

    UA_LOG_INFO_PUBSUB(psm->logging, newGroup, "ReaderGroup created (State: %s)",
                   UA_PubSubState_name(newGroup->head.state));

    /* Trigger the connection state machine. It might open a socket only when
     * the first ReaderGroup is attached. */
    if(rgc->enabled)
        UA_PubSubConnection_setPubSubState(psm, c, c->head.state);

    /* Copying a numeric NodeId always succeeds */
    if(readerGroupId)
        UA_NodeId_copy(&newGroup->head.identifier, readerGroupId);

    /* Enable the ReaderGroup immediately if the enabled flag is set */
    if(rgc->enabled)
        UA_ReaderGroup_setPubSubState(psm, newGroup, UA_PUBSUBSTATE_OPERATIONAL);

    return UA_STATUSCODE_GOOD;
}

#ifdef UA_ENABLE_PUBSUB_INFORMATIONMODEL
UA_StatusCode
checkReaderGroupRemoval(UA_PubSubManager *psm, UA_ReaderGroup *rg) {
    UA_StatusCode res = checkPubSubNodeRemoval(psm, rg->head.identifier);
    if(res != UA_STATUSCODE_GOOD)
        return res;
    UA_DataSetReader *dsr;
    LIST_FOREACH(dsr, &rg->readers, listEntry) {
        res = checkPubSubNodeRemoval(psm, dsr->head.identifier);
        if(res != UA_STATUSCODE_GOOD)
            return res;
    }
    return UA_STATUSCODE_GOOD;
}
#endif

static void
clearReplayHistoryEntry(UA_PubSubReplayHistoryEntry *entry) {
    if(entry->inUse && entry->publisherIdEnabled &&
       entry->publisherId.idType == UA_PUBLISHERIDTYPE_STRING)
        UA_String_clear(&entry->publisherId.id.string);
    memset(entry, 0, sizeof(*entry));
}

UA_StatusCode
UA_ReaderGroup_remove(UA_PubSubManager *psm, UA_ReaderGroup *rg) {
    UA_LOCK_ASSERT(&psm->drv.server->serviceMutex);

    UA_PubSubConnection *connection = rg->linkedConnection;
    UA_assert(connection);

    if(connection->receiveQueue)
        return UA_STATUSCODE_BADINVALIDSTATE;

    UA_StatusCode res;
    if(rg->deleteFlag)
        goto finalize;
#ifdef UA_ENABLE_PUBSUB_INFORMATIONMODEL
    if(!connection->deleteFlag) {
        res = checkReaderGroupRemoval(psm, rg);
        if(res != UA_STATUSCODE_GOOD)
            return res;
    }
#endif
    res = UA_PubSubComponent_notifyLifecycle(psm->drv.server, &rg->head, true);
    if(res != UA_STATUSCODE_GOOD)
        return res;

    /* Disable (and disconnect) and set the deleteFlag. This prevents a
     * reconnect and triggers the deletion when the last open socket is
     * closed. */
    rg->deleteFlag = true;
    UA_ReaderGroup_setPubSubState(psm, rg, UA_PUBSUBSTATE_DISABLED);

    UA_DataSetReader *dsr, *tmp_dsr;
    LIST_FOREACH_SAFE(dsr, &rg->readers, listEntry, tmp_dsr) {
        res = UA_DataSetReader_remove(psm, dsr);
        if(res != UA_STATUSCODE_GOOD) {
            rg->deleteFlag = false;
            return res;
        }
    }
#ifdef UA_ENABLE_PUBSUB_INFORMATIONMODEL
    res = deletePubSubNode(psm, rg->head.identifier);
    if(res != UA_STATUSCODE_GOOD) {
        rg->deleteFlag = false;
        return res;
    }
#endif

    if(rg->config.securityPolicy && rg->securityPolicyContext) {
        UA_PubSubSecurityPolicy *sp = rg->config.securityPolicy;
        sp->deleteGroupContext(sp, rg->securityPolicyContext);
        rg->securityPolicyContext = NULL;
    }

#ifdef UA_ENABLE_PUBSUB_SKS
    if(rg->keyStorage) {
        UA_PubSubKeyStorage_detachKeyStorage(psm, rg->keyStorage);
        rg->keyStorage = NULL;
    }
#endif

 finalize:
    if(rg->recvChannels.size == 0) {
        /* Unlink from the connection */
        LIST_REMOVE(rg, listEntry);
        connection->readerGroupsSize--;
        rg->linkedConnection = NULL;

        UA_LOG_INFO_PUBSUB(psm->logging, rg, "ReaderGroup deleted");

        for(size_t i = 0; i < UA_PUBSUB_REPLAY_HISTORY_SIZE; i++)
            clearReplayHistoryEntry(&rg->replayHistory[i]);
        UA_ReaderGroupConfig_clear(&rg->config);
        UA_PubSubComponentHead_clear(&rg->head);
        UA_free(rg);
    }

    /* Update the connection state */
    UA_PubSubConnection_setPubSubState(psm, connection, connection->head.state);

    return UA_STATUSCODE_GOOD;
}

UA_StatusCode
UA_ReaderGroup_setPubSubState(UA_PubSubManager *psm, UA_ReaderGroup *rg,
                              UA_PubSubState targetState) {
    if(rg->deleteFlag && targetState != UA_PUBSUBSTATE_DISABLED) {
        UA_LOG_WARNING_PUBSUB(psm->logging, rg, "Can only disable a component pending deletion");
        return UA_STATUSCODE_BADINTERNALERROR;
    }

    /* Run beforeStateChangeCallback in the ReaderGroup's session.
     * The application can change the target state and, if the component
     * is disabled, its configuration. Take the state snapshot afterwards. */
    UA_Server *server = psm->drv.server;
    UA_StatusCode ret =
        UA_PubSubComponent_beforeStateChange(server, &rg->head, &targetState);
    UA_PubSubState oldState = rg->head.state;
    UA_PubSubConnection *connection = rg->linkedConnection;

    /* Stack exhaustion still requires local cleanup. */
    if(ret != UA_STATUSCODE_GOOD) {
        UA_Boolean changed = UA_PubSubComponent_failStateChange(&rg->head);
        if(rg->head.state == UA_PUBSUBSTATE_ERROR)
            UA_ReaderGroup_disconnect(rg);
        if(changed)
            goto propagate;
        return ret;
    }

    /* A custom state machine manages the ReaderGroup's own resources.
     * The common finalization below still takes care of its children. */
    if(rg->config.customStateMachine) {
        UA_SESSION_CALLBACK(server,
            ret = rg->config.customStateMachine(server, rg->head.identifier, rg->config.context,
                                                &rg->head.state, targetState));
        goto finalize_state_machine;
    }

    /* Internal state machine */
    switch(targetState) {
        /* Disabled or Error */
    case UA_PUBSUBSTATE_DISABLED:
    case UA_PUBSUBSTATE_ERROR:
        rg->head.state = targetState;
        UA_ReaderGroup_disconnect(rg);
        break;

        /* Enabled */
    case UA_PUBSUBSTATE_PAUSED:
    case UA_PUBSUBSTATE_PREOPERATIONAL:
    case UA_PUBSUBSTATE_OPERATIONAL:
        if(!UA_PubSubConnection_isReady(psm, connection)) {
            if(psm->drv.state != UA_LIFECYCLESTATE_STARTED && oldState != UA_PUBSUBSTATE_PAUSED)
                UA_LOG_WARNING_PUBSUB(psm->logging, rg,
                                      "Cannot enable the ReaderGroup while the "
                                      "server is not running -> Paused State");
            rg->head.state = UA_PUBSUBSTATE_PAUSED;
            UA_ReaderGroup_disconnect(rg);
            break;
        }

        /* Connect RG-specific connections. For example for MQTT. */
        ret = UA_ReaderGroup_connect(psm, rg, false);

        /* A secured group waits for its first key. Installing the key runs
         * the state machine again. */
        rg->head.state = (rg->config.securityMode > UA_MESSAGESECURITYMODE_NONE &&
                          !rg->securityPolicyContext) ?
            UA_PUBSUBSTATE_PREOPERATIONAL : UA_PUBSUBSTATE_OPERATIONAL;
        break;

        /* Unknown case */
    default:
        ret = UA_STATUSCODE_BADINTERNALERROR;
        break;
    }

    /* Failure */
    if(ret != UA_STATUSCODE_GOOD) {
        rg->head.state = UA_PUBSUBSTATE_ERROR;
        UA_ReaderGroup_disconnect(rg);
    }

 finalize_state_machine:
    /* Only the outermost call reports a change to the application. Restore
     * the caller's session even on a recursive call or an unchanged state. */
    if(!UA_PubSubComponent_endStateChange(psm, &rg->head, oldState, ret))
        return ret;

 propagate: {
        /* Each reader runs in its own session. Use its current state as
         * the target so a group transition never enables a disabled reader. */
        UA_DataSetReader *dsr, *next;
        LIST_FOREACH_SAFE(dsr, &rg->readers, listEntry, next)
            UA_DataSetReader_setPubSubState(psm, dsr, dsr->head.state, UA_STATUSCODE_GOOD);
    }

    /* During shutdown the last channel may just have closed. Recheck
     * whether the PubSubManager can move from STOPPING to STOPPED. */
    UA_PubSubManager_checkStopped(psm);
    return ret;
}

UA_StatusCode
UA_ReaderGroup_setEncryptionKeys(UA_PubSubManager *psm, UA_ReaderGroup *rg,
                                 UA_UInt32 securityTokenId,
                                 const UA_ByteString signingKey,
                                 const UA_ByteString encryptingKey,
                                 const UA_ByteString keyNonce) {
    if(rg->config.encodingMimeType == UA_PUBSUB_ENCODING_JSON) {
        UA_LOG_WARNING_PUBSUB(psm->logging, rg,
                              "JSON encoding is enabled. The message security is "
                              "only defined for the UADP message mapping.");
        return UA_STATUSCODE_BADINTERNALERROR;
    }

    UA_PubSubSecurityPolicy *sp = rg->config.securityPolicy;
    if(!sp) {
        UA_LOG_WARNING_PUBSUB(psm->logging, rg,
                              "No SecurityPolicy configured for the ReaderGroup");
        return UA_STATUSCODE_BADINTERNALERROR;
    }

    if(securityTokenId != rg->securityTokenId) {
        rg->securityTokenId = securityTokenId;
        rg->nonceSequenceNumber = 1;
    }

    /* Update the context */
    if(rg->securityPolicyContext)
        return sp->setSecurityKeys(sp, rg->securityPolicyContext, &signingKey,
                                   &encryptingKey, &keyNonce);

    /* Create a new context. A group waiting for its first key can start. */
    UA_StatusCode res = sp->newGroupContext(sp, &signingKey, &encryptingKey, &keyNonce,
                                            &rg->securityPolicyContext);
    if(res == UA_STATUSCODE_GOOD && rg->head.state == UA_PUBSUBSTATE_PREOPERATIONAL)
        res = UA_ReaderGroup_setPubSubState(psm, rg, rg->head.state);
    return res;
}

UA_Boolean
UA_ReaderGroup_process(UA_PubSubManager *psm, UA_ReaderGroup *rg,
                       UA_NetworkMessage *nm) {
    if(rg->head.state != UA_PUBSUBSTATE_OPERATIONAL)
        return false;

    /* Headerless UADP uses the same order as the decode metadata. Even
     * disabled readers occupy a slot. Dispatch prevents removal here. */
    size_t position = 0;
    UA_Boolean processed = false;
    UA_DataSetReader *reader;
    LIST_FOREACH(reader, &rg->readers, listEntry) {
        if(UA_DataSetReader_process(psm, reader, nm, position++))
            processed = true;
    }
    return processed;
}

UA_StatusCode
UA_ReaderGroup_receive(UA_PubSubManager *psm, UA_ReaderGroup *rg,
                       UA_ByteString buffer) {
    UA_NetworkMessage nm;
    memset(&nm, 0, sizeof(nm));
    UA_StatusCode res = UA_STATUSCODE_BADNOTSUPPORTED;
    if(rg->config.encodingMimeType == UA_PUBSUB_ENCODING_UADP)
        res = UA_ReaderGroup_decodeNetworkMessage(psm, rg, buffer, &nm);
#ifdef UA_ENABLE_JSON_ENCODING
    else if(rg->config.encodingMimeType == UA_PUBSUB_ENCODING_JSON)
        res = UA_ReaderGroup_decodeNetworkMessageJSON(psm, rg, buffer, &nm);
#endif
    if(res == UA_STATUSCODE_GOOD && !UA_ReaderGroup_process(psm, rg, &nm))
        res = UA_STATUSCODE_GOODNODATA;
    UA_NetworkMessage_clear(&nm);
    return res;
}

static UA_UInt16
readerOffset(const UA_DataSetReader *reader) {
    const UA_ExtensionObject *settings = &reader->config.messageSettings;
    if(!UA_ExtensionObject_hasDecodedType(settings,
           &UA_TYPES[UA_TYPES_UADPDATASETREADERMESSAGEDATATYPE]))
        return 0;
    return ((const UA_UadpDataSetReaderMessageDataType*)
            settings->content.decoded.data)->dataSetOffset;
}

/* Both decoders borrow field metadata in reader creation order. Keep
 * disabled readers in place for headerless UADP slots. Return GoodNoData if
 * no reader wants the message. This is not a decoding failure. */
static UA_StatusCode
readerMetaData(UA_PubSubManager *psm, UA_ReaderGroup *rg, UA_NetworkMessage *nm,
               UA_Boolean json, UA_NetworkMessage_EncodingOptions *eo,
               UA_DataSetMessage_EncodingMetaData *stack) {
    eo->metaData = stack;
    /* UADP already has the writer ids. JSON carries them in the individual
     * message objects, so first filter by the envelope alone. Headerless
     * UADP always retains every slot, even those ignored on delivery. */
    UA_Boolean interested = false;
    UA_DataSetReader *reader;
    LIST_FOREACH(reader, &rg->readers, listEntry) {
        UA_Boolean wanted = UA_PubSubState_canReceive(reader->head.state) &&
            (json ? UA_DataSetReader_matchesNetworkMessage(psm, reader, nm) :
             UA_DataSetReader_checkIdentifier(psm, reader, nm) == UA_STATUSCODE_GOOD);
        if(wanted)
            interested = true;
        else if(nm->payloadHeaderEnabled)
            continue;
        /* Size the common path by matching readers. If they outgrow the
         * stack, the group's reader count bounds the rest of this pass. */
        if(eo->metaDataSize == UA_PUBSUB_METADATA_STACK_CAPACITY) {
            size_t count = rg->readersCount;
            if(count > SIZE_MAX / sizeof(*stack))
                return UA_STATUSCODE_BADOUTOFMEMORY;
            eo->metaData = (UA_DataSetMessage_EncodingMetaData*)UA_malloc(count * sizeof(*stack));
            if(!eo->metaData)
                return UA_STATUSCODE_BADOUTOFMEMORY;
            memcpy(eo->metaData, stack, eo->metaDataSize * sizeof(*stack));
        }
        UA_DataSetMessage_EncodingMetaData *m = &eo->metaData[eo->metaDataSize++];
        m->dataSetWriterId = reader->config.dataSetWriterId;
        m->fields = reader->config.dataSetMetaData.fields;
        m->fieldsSize = reader->config.dataSetMetaData.fieldsSize;
        m->configuredSize = 0; /* Not part of the reader configuration */
        m->dataSetOffset = wanted ? readerOffset(reader) : 0;
    }
    return interested ? UA_STATUSCODE_GOOD : UA_STATUSCODE_GOODNODATA;
}

/* The other messages of the packet are still delivered. */
static void
warnDropped(UA_PubSubManager *psm, UA_ReaderGroup *rg, UA_StatusCode dropped) {
    UA_EventLoop *el = psm->drv.server->config.eventLoop;
    UA_DateTime now = el->dateTime_nowMonotonic(el);
    if(dropped == UA_STATUSCODE_GOOD || now < rg->silenceWarningUntil)
        return;
    rg->silenceWarningUntil = now + 10 * UA_DATETIME_SEC;
    UA_LOG_WARNING_PUBSUB(psm->logging, rg, "DataSetMessage discarded: "
                          "Decoding failed with StatusCode %s",
                          UA_StatusCode_name(dropped));
}

UA_StatusCode
UA_ReaderGroup_decodeNetworkMessage(UA_PubSubManager *psm,
                                    UA_ReaderGroup *rg,
                                    UA_ByteString buffer,
                                    UA_NetworkMessage *nm) {
    if(rg->config.maxNetworkMessageSize > 0 &&
       buffer.length > rg->config.maxNetworkMessageSize)
        return UA_STATUSCODE_BADDECODINGERROR;

    /* Set up the decoding context */
    PubSubDecodeCtx ctx;
    memset(&ctx, 0, sizeof(PubSubDecodeCtx));
    ctx.ctx.pos = buffer.data;
    ctx.ctx.end = buffer.data + buffer.length;
    ctx.ctx.opts.customTypes = psm->drv.server->config.customDataTypes;

    /* Decode the headers. This sets the number of DataSetMessages and retrieves
     * the DataSetWriterIds. Those get matched to the readers below. */
    UA_StatusCode rv = UA_NetworkMessage_decodeHeaders(&ctx, nm);
    if(rv != UA_STATUSCODE_GOOD) {
        UA_LOG_WARNING_PUBSUB(psm->logging, rg,
                              "PubSub receive. decoding headers failed");
        UA_NetworkMessage_clear(nm);
        return rv;
    }

    ctx.skipUnmatched = nm->payloadHeaderEnabled;
    UA_DataSetMessage_EncodingMetaData stackMetaData[UA_PUBSUB_METADATA_STACK_CAPACITY];
    rv = readerMetaData(psm, rg, nm, false, &ctx.eo, stackMetaData);
    if(rv != UA_STATUSCODE_GOOD)
        goto cleanup;

    /* Handle missing payload header and "inject" metadata */
    if(!nm->payloadHeaderEnabled) {
        rv = UA_NetworkMessage_makeSyntheticPayloadHeader(&ctx.eo, nm);
        if(rv != UA_STATUSCODE_GOOD)
            goto cleanup;
    }

    /* Decrypt */
    rv = verifyAndDecryptNetworkMessage(psm->logging, buffer, &ctx.ctx, nm, rg);
    if(rv != UA_STATUSCODE_GOOD)
        goto cleanup;

    /* Decode the payload */
    rv = UA_NetworkMessage_decodePayload(&ctx, nm);
    if(rv != UA_STATUSCODE_GOOD)
        goto cleanup;

    warnDropped(psm, rg, ctx.dropped);

    rv = UA_NetworkMessage_decodeFooters(&ctx, nm);

 cleanup:
    freeEncodingMetaData(ctx.eo.metaData, stackMetaData);
    if(rv != UA_STATUSCODE_GOOD)
        UA_NetworkMessage_clear(nm);
    return rv;
}

#ifdef UA_ENABLE_JSON_ENCODING
UA_StatusCode
UA_ReaderGroup_decodeNetworkMessageJSON(UA_PubSubManager *psm,
                                        UA_ReaderGroup *rg,
                                        UA_ByteString buffer,
                                        UA_NetworkMessage *nm) {
    if(rg->config.maxNetworkMessageSize > 0 &&
       buffer.length > rg->config.maxNetworkMessageSize)
        return UA_STATUSCODE_BADDECODINGERROR;

    PubSubDecodeJsonCtx ctx = {0};
    ctx.skipUnmatched = true;
    /* Do not guess the recipient because another reader is disabled. */
    ctx.requireWriterId = rg->readersCount != 1;
    ctx.ctx.customTypes = psm->drv.server->config.customDataTypes;
    UA_DataSetMessage_EncodingMetaData stackMetaData[UA_PUBSUB_METADATA_STACK_CAPACITY];
    UA_StatusCode res = UA_NetworkMessage_decodeJsonHeaders(&ctx, &buffer, nm);
    if(res == UA_STATUSCODE_GOOD)
        res = readerMetaData(psm, rg, nm, true, &ctx.eo, stackMetaData);
    if(res == UA_STATUSCODE_GOOD)
        res = UA_NetworkMessage_decodeJsonPayload(&ctx, nm);
    warnDropped(psm, rg, ctx.dropped);
    freeEncodingMetaData(ctx.eo.metaData, stackMetaData);
    PubSubDecodeJsonCtx_clear(&ctx);
    if(res != UA_STATUSCODE_GOOD)
        UA_NetworkMessage_clear(nm);
    return res;
}
#endif

/******************************/
/* Decrypt the NetworkMessage */
/******************************/

static UA_Boolean
publisherIdEqual(const UA_PubSubReplayHistoryEntry *entry,
                 const UA_NetworkMessage *nm) {
    if(entry->publisherIdEnabled != nm->publisherIdEnabled)
        return false;
    return !nm->publisherIdEnabled ||
        UA_PublisherId_equal(&entry->publisherId, &nm->publisherId);
}

/* Keep a bounded sequence history per token and PublisherId in each
 * ReaderGroup. */
static UA_StatusCode
checkReplay(UA_ReaderGroup *readerGroup,
                           const UA_NetworkMessage *nm) {
    if(!nm->securityEnabled)
        return UA_STATUSCODE_GOOD;
    if(nm->securityHeader.messageNonceSize < 8)
        return UA_STATUSCODE_BADSECURITYCHECKSFAILED;

    /* The final four nonce bytes contain the little-endian sequence number. */
    const UA_Byte *nonce = &nm->securityHeader.messageNonce[4];
    UA_UInt32 sequenceNumber =
        (UA_UInt32)nonce[0] | ((UA_UInt32)nonce[1] << 8) |
        ((UA_UInt32)nonce[2] << 16) | ((UA_UInt32)nonce[3] << 24);

    UA_PubSubReplayHistoryEntry *entry = NULL;
    UA_PubSubReplayHistoryEntry *replacement = NULL;
    /* Find this publisher, or an empty/least-recently-used slot for it. */
    for(size_t i = 0; i < UA_PUBSUB_REPLAY_HISTORY_SIZE; i++) {
        UA_PubSubReplayHistoryEntry *candidate = &readerGroup->replayHistory[i];
        if(!candidate->inUse) {
            if(!replacement || replacement->inUse)
                replacement = candidate;
            continue;
        }
        if(candidate->securityTokenId == nm->securityHeader.securityTokenId &&
           publisherIdEqual(candidate, nm)) {
            entry = candidate;
            break;
        }
        if(!replacement || (replacement->inUse &&
                            candidate->useCounter < replacement->useCounter))
            replacement = candidate;
    }

    if(entry) {
        /* Serial arithmetic permits rollover while rejecting duplicates and
         * sequence numbers in the older half of the counter range. */
        UA_UInt32 distance = sequenceNumber - entry->sequenceNumber;
        if(distance == 0 || distance >= ((UA_UInt32)1 << 31))
            return UA_STATUSCODE_BADSECURITYCHECKSFAILED;
    } else {
        entry = replacement;
        clearReplayHistoryEntry(entry);
        entry->publisherIdEnabled = nm->publisherIdEnabled;
        entry->publisherId.idType = nm->publisherId.idType;
        if(nm->publisherIdEnabled) {
            if(nm->publisherId.idType == UA_PUBLISHERIDTYPE_STRING) {
                UA_StatusCode res = UA_String_copy(&nm->publisherId.id.string,
                                                   &entry->publisherId.id.string);
                if(res != UA_STATUSCODE_GOOD)
                    return res;
            } else {
                entry->publisherId = nm->publisherId;
            }
        }
        entry->securityTokenId = nm->securityHeader.securityTokenId;
        entry->inUse = true;
    }

    entry->sequenceNumber = sequenceNumber;
    entry->useCounter = ++readerGroup->replayUseCounter;
    return UA_STATUSCODE_GOOD;
}

UA_StatusCode
UA_ReaderGroup_checkReplay(UA_ReaderGroup *readerGroup,
                           const UA_NetworkMessage *nm) {
    if(nm->securityEnabled &&
       nm->securityHeader.securityTokenId != readerGroup->securityTokenId)
        return UA_STATUSCODE_BADSECURITYCHECKSFAILED;
    return checkReplay(readerGroup, nm);
}

static UA_StatusCode
needsDecryption(const UA_Logger *logger,
                const UA_NetworkMessage *networkMessage,
                const UA_MessageSecurityMode securityMode,
                UA_Boolean *doDecrypt) {
    UA_StatusCode retval = UA_STATUSCODE_GOOD;
    UA_Boolean requiresEncryption = securityMode > UA_MESSAGESECURITYMODE_SIGN;
    UA_Boolean isEncrypted = networkMessage->securityHeader.networkMessageEncrypted;

    if(isEncrypted && requiresEncryption) {
        *doDecrypt = true;
    } else if(!isEncrypted && !requiresEncryption) {
        *doDecrypt = false;
    } else {
        if(isEncrypted) {
            UA_LOG_ERROR(logger, UA_LOGCATEGORY_SECURITYPOLICY,
                         "PubSub receive. "
                         "Message is encrypted but ReaderGroup does not expect encryption");
            retval = UA_STATUSCODE_BADSECURITYMODEINSUFFICIENT;
        } else {
            UA_LOG_ERROR(logger, UA_LOGCATEGORY_SECURITYPOLICY,
                         "PubSub receive. "
                         "Message is not encrypted but ReaderGroup requires encryption");
            retval = UA_STATUSCODE_BADSECURITYMODEREJECTED;
        }
    }
    return retval;
}

static UA_StatusCode
needsValidation(const UA_Logger *logger,
                const UA_NetworkMessage *networkMessage,
                const UA_MessageSecurityMode securityMode,
                UA_Boolean *doValidate) {
    UA_StatusCode retval = UA_STATUSCODE_GOOD;
    UA_Boolean isSigned = networkMessage->securityHeader.networkMessageSigned;
    UA_Boolean requiresSignature = securityMode > UA_MESSAGESECURITYMODE_NONE;

    if(isSigned &&
       requiresSignature) {
        *doValidate = true;
    } else if(!isSigned && !requiresSignature) {
        *doValidate = false;
    } else {
        if(isSigned) {
            UA_LOG_ERROR(logger, UA_LOGCATEGORY_SECURITYPOLICY,
                         "PubSub receive. "
                         "Message is signed but ReaderGroup does not expect signatures");
            retval = UA_STATUSCODE_BADSECURITYMODEINSUFFICIENT;
        } else {
            UA_LOG_ERROR(logger, UA_LOGCATEGORY_SECURITYPOLICY,
                         "PubSub receive. "
                         "Message is not signed but ReaderGroup requires signature");
            retval = UA_STATUSCODE_BADSECURITYMODEREJECTED;
        }
    }
    return retval;
}

UA_StatusCode
verifyAndDecryptNetworkMessage(const UA_Logger *logger, UA_ByteString buffer,
                               Ctx *ctx, UA_NetworkMessage *nm, UA_ReaderGroup *rg) {
    UA_MessageSecurityMode securityMode = rg->config.securityMode;
    UA_Boolean doValidate = false;
    UA_Boolean doDecrypt = false;

    UA_StatusCode rv = needsValidation(logger, nm, securityMode, &doValidate);
    UA_CHECK_STATUS_WARN(rv, return rv, logger, UA_LOGCATEGORY_SECURITYPOLICY,
                         "PubSub receive. Validation security mode error");

    rv = needsDecryption(logger, nm, securityMode, &doDecrypt);
    UA_CHECK_STATUS_WARN(rv, return rv, logger, UA_LOGCATEGORY_SECURITYPOLICY,
                         "PubSub receive. Decryption security mode error");

    if(!doValidate && !doDecrypt)
        return UA_STATUSCODE_GOOD;

    UA_PubSubSecurityPolicy *sp = rg->config.securityPolicy;
    UA_CHECK_MEM_ERROR(sp, return UA_STATUSCODE_BADINVALIDARGUMENT,
                       logger, UA_LOGCATEGORY_PUBSUB,
                       "PubSub receive. securityPolicy must be set when security mode"
                       "is enabled to sign and/or encrypt");

    void *cc = rg->securityPolicyContext;
    UA_CHECK_MEM_ERROR(cc, return UA_STATUSCODE_BADINVALIDARGUMENT,
                       logger, UA_LOGCATEGORY_PUBSUB,
                       "PubSub receive. securityPolicyContext must be initialized "
                       "when security mode is enabled to sign and/or encrypt");

    /* Resolve a different SecurityTokenId to the key it identifies. Use a
     * temporary context until the message signature has been verified, so an
     * unauthenticated packet cannot change the active ReaderGroup key. */
    void *rolloverContext = NULL;
    if(nm->securityEnabled && nm->securityHeader.securityTokenId != rg->securityTokenId) {
#ifdef UA_ENABLE_PUBSUB_SKS
        if(rg->keyStorage) {
            UA_PubSubKeyListItem *keyItem =
                UA_PubSubKeyStorage_getKeyByKeyId(rg->keyStorage,
                                                  nm->securityHeader.securityTokenId);
            if(keyItem) {
                UA_ByteString signingKey, encryptingKey, keyNonce;
                /* Split the key material from the found key item */
                UA_ByteString key = keyItem->key;
                size_t signLen = sp->getSignatureKeyLength(sp, NULL);
                size_t encLen = sp->getEncryptionKeyLength(sp, NULL);
                if(signLen <= key.length && encLen <= key.length - signLen) {
                    signingKey.data = key.data;
                    signingKey.length = signLen;
                    encryptingKey.data = key.data + signLen;
                    encryptingKey.length = encLen;
                    keyNonce.data = key.data + signLen + encLen;
                    keyNonce.length = key.length - signLen - encLen;
                    rv = sp->newGroupContext(sp, &signingKey, &encryptingKey,
                                             &keyNonce, &rolloverContext);
                }
            }
        }
#endif
        if(!rolloverContext || rv != UA_STATUSCODE_GOOD) {
            if(rolloverContext)
                sp->deleteGroupContext(sp, rolloverContext);
            UA_LOG_WARNING(logger, UA_LOGCATEGORY_SECURITYPOLICY,
                           "PubSub receive. No usable key for SecurityTokenId %u",
                           (unsigned)nm->securityHeader.securityTokenId);
            return UA_STATUSCODE_BADSECURITYCHECKSFAILED;
        }
        cc = rolloverContext;
    }

    /* Validate the signature */
    if(doValidate) {
        size_t sigSize = sp->getSignatureSize(sp, cc);
        /* The signature is appended to the message. The headers were decoded
         * from the same buffer, so the bytes left after them (not the full
         * buffer) have to hold it. Otherwise the end of the message would move
         * before the read position below. */
        if((size_t)(ctx->end - ctx->pos) < sigSize) {
            UA_LOG_WARNING(logger, UA_LOGCATEGORY_SECURITYPOLICY,
                           "PubSub receive. Message too short for signature");
            rv = UA_STATUSCODE_BADSECURITYCHECKSFAILED;
            goto cleanup;
        }
        UA_ByteString toBeVerified = {buffer.length - sigSize, buffer.data};
        UA_ByteString signature = {sigSize, buffer.data + buffer.length - sigSize};

        rv = sp->verify(sp, cc, &toBeVerified, &signature);
        UA_CHECK_STATUS_WARN(rv, goto cleanup, logger, UA_LOGCATEGORY_SECURITYPOLICY,
                             "PubSub receive. Signature invalid");

        /* Remove the signature from the ctx->end. We do not want to decode that. */
        ctx->end -= sigSize;
    }

    /* Decrypt the content */
    if(doDecrypt) {
        const UA_ByteString nonce = {
            (size_t)nm->securityHeader.messageNonceSize,
            (UA_Byte*)(uintptr_t)nm->securityHeader.messageNonce
        };
        rv = sp->setMessageNonce(sp, cc, &nonce);
        UA_CHECK_STATUS_WARN(rv, goto cleanup, logger, UA_LOGCATEGORY_SECURITYPOLICY,
                             "PubSub receive. Faulty Nonce set");

        UA_ByteString toBeDecrypted = {(uintptr_t)(ctx->end - ctx->pos), ctx->pos};
        rv = sp->decrypt(sp, cc, &toBeDecrypted);
        UA_CHECK_STATUS_WARN(rv, goto cleanup, logger, UA_LOGCATEGORY_SECURITYPOLICY,
                             "PubSub receive. Faulty Decryption");
    }

    /* An authenticated replay must not roll the active key back either. */
    rv = checkReplay(rg, nm);
    UA_CHECK_STATUS(rv, goto cleanup);

    /* Commit the rollover only after authentication and decryption succeeded. */
    if(rolloverContext) {
        void *oldContext = rg->securityPolicyContext;
        rg->securityPolicyContext = rolloverContext;
        rolloverContext = NULL;
        rg->securityTokenId = nm->securityHeader.securityTokenId;
        sp->deleteGroupContext(sp, oldContext);
    }

cleanup:
    if(rolloverContext)
        sp->deleteGroupContext(sp, rolloverContext);
    return rv;
}

/***********************/
/* Connection Handling */
/***********************/

static UA_StatusCode
UA_ReaderGroup_connectMQTT(UA_PubSubManager *psm, UA_ReaderGroup *rg,
                           UA_Boolean validate);

typedef struct  {
    UA_String profileURI;
    UA_String protocol;
    UA_Boolean json;
    UA_StatusCode (*connectReaderGroup)(UA_PubSubManager *psm, UA_ReaderGroup *rg,
                                        UA_Boolean validate);
} ReaderGroupProfileMapping;

static ReaderGroupProfileMapping readerGroupProfiles[UA_PUBSUB_PROFILES_SIZE] = {
    {UA_STRING_STATIC("http://opcfoundation.org/UA-Profile/Transport/pubsub-udp-uadp"),
     UA_STRING_STATIC("udp"), false, NULL},
    {UA_STRING_STATIC("http://opcfoundation.org/UA-Profile/Transport/pubsub-mqtt-uadp"),
     UA_STRING_STATIC("mqtt"), false, UA_ReaderGroup_connectMQTT},
    {UA_STRING_STATIC("http://opcfoundation.org/UA-Profile/Transport/pubsub-mqtt-json"),
     UA_STRING_STATIC("mqtt"), true, UA_ReaderGroup_connectMQTT},
    {UA_STRING_STATIC("http://opcfoundation.org/UA-Profile/Transport/pubsub-eth-uadp"),
     UA_STRING_STATIC("eth"), false, NULL}
};

static void
ReaderGroupChannelCallback(UA_ConnectionManager *cm, uintptr_t connectionId,
                          void *application, void **connectionContext,
                          UA_ConnectionState state, const UA_KeyValueMap *params,
                          UA_ByteString msg) {
    if(!connectionContext)
        return;

    /* Get the context pointers */
    UA_ReaderGroup *rg = (UA_ReaderGroup*)*connectionContext;
    UA_PubSubManager *psm = (UA_PubSubManager*)application;
    UA_Server *server = psm->drv.server;

    lockServer(server);

    /* This is the last callback for the channel. Detach it before checking
     * whether a pending deletion can complete. */
    if(state == UA_CONNECTIONSTATE_CLOSING) {
        if(UA_PubSubRecvChannels_detach(&rg->recvChannels, connectionId))
            UA_LOG_INFO_PUBSUB(psm->logging, rg, "Detach receive-connection %S %u",
                               cm->protocol, (unsigned)connectionId);

        /* Complete pending removal, or recover an unexpected close. Do not
         * reopen a channel closed synchronously by the state machine. */
        if(rg->deleteFlag && rg->recvChannels.size == 0)
            UA_ReaderGroup_remove(psm, rg);
        else if(!rg->head.stateChangeDepth &&
                UA_PubSubState_isEnabled(rg->head.state))
            UA_ReaderGroup_setPubSubState(psm, rg, rg->head.state);

        UA_PubSubManager_checkStopped(psm);

        unlockServer(server);
        return;
    }

    /* Store the connectionId (if a new connection) */
    UA_Boolean added = false;
    UA_StatusCode res = UA_PubSubRecvChannels_attach(&rg->recvChannels, connectionId, &added);
    if(res != UA_STATUSCODE_GOOD) {
        UA_LOG_WARNING_PUBSUB(psm->logging, rg,
                              "No more space for an additional EventLoop connection");
        UA_PubSubConnection *c = rg->linkedConnection;
        if(c && c->cm)
            c->cm->closeConnection(c->cm, connectionId);
        unlockServer(server);
        return;
    }

    if(added)
        UA_LOG_INFO_PUBSUB(psm->logging, rg, "Attach receive-connection %S %u",
                           cm->protocol, (unsigned)connectionId);

    /* A synchronous open is part of the current transition. A packet on an
     * established receive channel needs delivery only. Keep explicit transport
     * notifications, even when the channel id has not changed. */
    if(!rg->head.stateChangeDepth && (added || !msg.length ||
       state != UA_CONNECTIONSTATE_ESTABLISHED))
        UA_ReaderGroup_setPubSubState(psm, rg, rg->head.state);

    /* No message received */
    if(msg.length == 0) {
        unlockServer(server);
        return;
    }

    if(!UA_PubSubState_canReceive(rg->head.state)) {
        UA_LOG_WARNING_PUBSUB(psm->logging, rg,
            "Received a message for a disabled ReaderGroup");
        unlockServer(server);
        return;
    }

    UA_PubSubConnection_process(psm, rg->linkedConnection, rg, msg);
    unlockServer(server);
}

static UA_StatusCode
UA_ReaderGroup_connectMQTT(UA_PubSubManager *psm, UA_ReaderGroup *rg,
                           UA_Boolean validate) {
    UA_LOCK_ASSERT(&psm->drv.server->serviceMutex);

    UA_PubSubConnection *c = rg->linkedConnection;
    if(!c || c->config.address.data == NULL ||
       c->config.address.type != &UA_TYPES[UA_TYPES_NETWORKADDRESSURLDATATYPE]) {
        UA_LOG_ERROR_PUBSUB(psm->logging, rg,
                            "Invalid or missing address for MQTT ReaderGroup");
        return UA_STATUSCODE_BADINTERNALERROR;
    }
    UA_NetworkAddressUrlDataType *addressUrl = (UA_NetworkAddressUrlDataType*)
        c->config.address.data;

    /* Get the TransportSettings */
    UA_ExtensionObject *ts = &rg->config.transportSettings;
    if((ts->encoding != UA_EXTENSIONOBJECT_DECODED &&
        ts->encoding != UA_EXTENSIONOBJECT_DECODED_NODELETE) ||
       ts->content.decoded.type !=
       &UA_TYPES[UA_TYPES_BROKERDATASETREADERTRANSPORTDATATYPE]) {
        UA_LOG_ERROR_PUBSUB(psm->logging, rg,
                            "Wrong TransportSettings type for MQTT");
        return UA_STATUSCODE_BADINTERNALERROR;
    }
    UA_BrokerDataSetReaderTransportDataType *transportSettings =
        (UA_BrokerDataSetReaderTransportDataType*)ts->content.decoded.data;

    /* Extract hostname and port */
    UA_String address;
    UA_UInt16 port = 1883; /* Default */
    UA_StatusCode res = UA_parseEndpointUrl(&addressUrl->url, &address, &port, NULL);
    if(res != UA_STATUSCODE_GOOD) {
        UA_LOG_ERROR_PUBSUB(psm->logging, c, "Could not parse the MQTT network URL");
        return res;
    }

    /* A fresh ConnectionManager cannot perform the validation open before
     * server startup. Defer it until the PubSubManager becomes operational. */
    if(psm->drv.state != UA_LIFECYCLESTATE_STARTED)
        return UA_STATUSCODE_GOOD;

    /* Set up the connection parameters.
     * TODO: Complete the MQTT parameters. */
    UA_Boolean listen = true;
    UA_KeyValuePair kvp[5];
    UA_KeyValueMap kvm = {5, kvp};
    kvp[0].key = UA_QUALIFIEDNAME(0, "address");
    UA_Variant_setScalar(&kvp[0].value, &address, &UA_TYPES[UA_TYPES_STRING]);
    kvp[1].key = UA_QUALIFIEDNAME(0, "subscribe");
    UA_Variant_setScalar(&kvp[1].value, &listen, &UA_TYPES[UA_TYPES_BOOLEAN]);
    kvp[2].key = UA_QUALIFIEDNAME(0, "port");
    UA_Variant_setScalar(&kvp[2].value, &port, &UA_TYPES[UA_TYPES_UINT16]);
    kvp[3].key = UA_QUALIFIEDNAME(0, "topic");
    UA_Variant_setScalar(&kvp[3].value, &transportSettings->queueName,
                         &UA_TYPES[UA_TYPES_STRING]);
    kvp[4].key = UA_QUALIFIEDNAME(0, "validate");
    UA_Variant_setScalar(&kvp[4].value, &validate, &UA_TYPES[UA_TYPES_BOOLEAN]);

    /* Connect */
    res = c->cm->openConnection(c->cm, &kvm, psm, rg, ReaderGroupChannelCallback);
    if(res != UA_STATUSCODE_GOOD) {
        UA_LOG_ERROR_PUBSUB(psm->logging, rg, "Could not open the MQTT connection");
    }
    return res;
}

static void
UA_ReaderGroup_disconnect(UA_ReaderGroup *rg) {
    UA_PubSubConnection *c = rg->linkedConnection;
    if(!c)
        return;
    for(size_t i = 0; i < UA_PUBSUB_MAXCHANNELS; i++) {
        if(rg->recvChannels.ids[i] != 0)
            c->cm->closeConnection(c->cm, rg->recvChannels.ids[i]);
    }
}

static UA_StatusCode
UA_ReaderGroup_connect(UA_PubSubManager *psm, UA_ReaderGroup *rg, UA_Boolean validate) {
    UA_Server *server = psm->drv.server;
    UA_LOCK_ASSERT(&server->serviceMutex);

    /* Shared transports are managed by the connection. */
    if(rg->config.transportSettings.encoding == UA_EXTENSIONOBJECT_ENCODED_NOBODY ||
       (!validate && rg->recvChannels.size))
        return UA_STATUSCODE_GOOD;

    UA_EventLoop *el = psm->drv.server->config.eventLoop;
    if(!el) {
        UA_LOG_ERROR_PUBSUB(server->config.logging, rg, "No EventLoop configured");
        return UA_STATUSCODE_BADINTERNALERROR;
    }

    UA_PubSubConnection *c = rg->linkedConnection;
    if(!c)
        return UA_STATUSCODE_BADINTERNALERROR;

    /* Look up the connection manager for the connection */
    ReaderGroupProfileMapping *profile = NULL;
    for(size_t i = 0; i < UA_PUBSUB_PROFILES_SIZE; i++) {
        if(!UA_String_equal(&c->config.transportProfileUri,
                            &readerGroupProfiles[i].profileURI))
            continue;
        profile = &readerGroupProfiles[i];
        break;
    }

    UA_ConnectionManager *cm = (profile) ? getCM(el, profile->protocol) : NULL;
    if(!cm || (c->cm && cm != c->cm)) {
        UA_LOG_ERROR_PUBSUB(psm->logging, c,
                            "The requested profile \"%S\"is not supported",
                            c->config.transportProfileUri);
        return UA_STATUSCODE_BADINTERNALERROR;
    }

    c->cm = cm;
    c->json = profile->json;

    /* If no ReaderGroup-specific connections, the ReaderGroup is set to
     * operational when we return. */
    return (profile->connectReaderGroup) ?
        profile->connectReaderGroup(psm, rg, validate) : UA_STATUSCODE_GOOD;
}

/**************/
/* Server API */
/**************/

UA_StatusCode
UA_Server_addReaderGroup(UA_Server *server, const UA_NodeId connectionIdentifier,
                         const UA_ReaderGroupConfig *readerGroupConfig,
                         UA_NodeId *readerGroupIdentifier) {
    if(!server || !readerGroupConfig)
        return UA_STATUSCODE_BADINVALIDARGUMENT;
    lockServer(server);
    UA_PubSubManager *psm = getPSM(server);
    UA_StatusCode res =
        UA_ReaderGroup_create(psm, connectionIdentifier,
                              readerGroupConfig, readerGroupIdentifier);
    unlockServer(server);
    return res;
}

UA_StatusCode
UA_Server_removeReaderGroup(UA_Server *server, const UA_NodeId groupIdentifier) {
    if(!server)
        return UA_STATUSCODE_BADINVALIDARGUMENT;
    lockServer(server);
    UA_StatusCode res = UA_STATUSCODE_GOOD;
    UA_PubSubManager *psm = getPSM(server);
    UA_ReaderGroup *rg = UA_ReaderGroup_find(psm, groupIdentifier);
    if(rg)
        res = UA_ReaderGroup_remove(psm, rg);
    else
        res = UA_STATUSCODE_BADNOTFOUND;
    unlockServer(server);
    return res;
}

UA_StatusCode
UA_Server_getReaderGroupConfig(UA_Server *server, const UA_NodeId rgId,
                               UA_ReaderGroupConfig *config) {
    if(!server || !config)
        return UA_STATUSCODE_BADINVALIDARGUMENT;
    lockServer(server);
    UA_ReaderGroup *rg = UA_ReaderGroup_find(getPSM(server), rgId);
    UA_StatusCode ret = (rg) ?
        UA_ReaderGroupConfig_copy(&rg->config, config) : UA_STATUSCODE_BADNOTFOUND;
    unlockServer(server);
    return ret;
}

UA_StatusCode
UA_Server_getReaderGroupState(UA_Server *server, const UA_NodeId rgId,
                              UA_PubSubState *state) {
    if(!server || !state)
        return UA_STATUSCODE_BADINVALIDARGUMENT;
    lockServer(server);
    UA_StatusCode ret = UA_STATUSCODE_BADNOTFOUND;
    UA_ReaderGroup *rg = UA_ReaderGroup_find(getPSM(server), rgId);
    if(rg) {
        *state = rg->head.state;
        ret = UA_STATUSCODE_GOOD;
    }
    unlockServer(server);
    return ret;
}

#ifdef UA_ENABLE_PUBSUB_SKS
UA_StatusCode
UA_Server_setReaderGroupActivateKey(UA_Server *server,
                                    const UA_NodeId readerGroupId) {
    if(!server)
        return UA_STATUSCODE_BADINVALIDARGUMENT;
    lockServer(server);
    UA_PubSubManager *psm = getPSM(server);
    UA_ReaderGroup *rg = UA_ReaderGroup_find(psm, readerGroupId);
    if(!rg || !rg->keyStorage || !rg->keyStorage->currentItem) {
        unlockServer(server);
        return UA_STATUSCODE_BADNOTFOUND;
    }
    UA_StatusCode ret =
        UA_PubSubKeyStorage_activateKeyToChannelContext(psm, rg->head.identifier,
                                                        rg->config.securityGroupId);
    unlockServer(server);
    return ret;
}
#endif

UA_StatusCode
UA_Server_enableReaderGroup(UA_Server *server, const UA_NodeId readerGroupId){
    if(!server)
        return UA_STATUSCODE_BADINVALIDARGUMENT;
    lockServer(server);
    UA_PubSubManager *psm = getPSM(server);
    UA_ReaderGroup *rg = UA_ReaderGroup_find(psm, readerGroupId);
    UA_StatusCode ret = (rg) ?
        UA_ReaderGroup_setPubSubState(psm, rg, UA_PUBSUBSTATE_OPERATIONAL) :
        UA_STATUSCODE_BADNOTFOUND;
    unlockServer(server);
    return ret;
}

UA_StatusCode
UA_Server_disableReaderGroup(UA_Server *server, const UA_NodeId readerGroupId){
    if(!server)
        return UA_STATUSCODE_BADINVALIDARGUMENT;
    lockServer(server);
    UA_PubSubManager *psm = getPSM(server);
    UA_ReaderGroup *rg = UA_ReaderGroup_find(psm, readerGroupId);
    UA_StatusCode ret = (rg) ?
        UA_ReaderGroup_setPubSubState(psm, rg, UA_PUBSUBSTATE_DISABLED) :
        UA_STATUSCODE_BADNOTFOUND;
    unlockServer(server);
    return ret;
}

UA_StatusCode
UA_Server_setReaderGroupEncryptionKeys(UA_Server *server,
                                       const UA_NodeId readerGroup,
                                       UA_UInt32 securityTokenId,
                                       const UA_ByteString signingKey,
                                       const UA_ByteString encryptingKey,
                                       const UA_ByteString keyNonce) {
    if(!server)
        return UA_STATUSCODE_BADINVALIDARGUMENT;
    lockServer(server);
    UA_PubSubManager *psm = getPSM(server);
    UA_ReaderGroup *rg = UA_ReaderGroup_find(getPSM(server), readerGroup);
    UA_StatusCode res = (rg) ?
        UA_ReaderGroup_setEncryptionKeys(psm, rg, securityTokenId, signingKey,
                                         encryptingKey, keyNonce) : UA_STATUSCODE_BADNOTFOUND;
    unlockServer(server);
    return res;
}

UA_StatusCode
UA_Server_updateReaderGroupConfig(UA_Server *server, const UA_NodeId rgId,
                                  const UA_ReaderGroupConfig *config) {
    if(!server || !config)
        return UA_STATUSCODE_BADINVALIDARGUMENT;

    lockServer(server);

    UA_PubSubManager *psm = getPSM(server);
    UA_ReaderGroup *rg = UA_ReaderGroup_find(getPSM(server), rgId);
    if(!rg) {
        unlockServer(server);
        return UA_STATUSCODE_BADNOTFOUND;
    }

    if(UA_PubSubState_isEnabled(rg->head.state)) {
        UA_LOG_ERROR_PUBSUB(psm->logging, rg,
                            "The ReaderGroup must be disabled to update the config");
        unlockServer(server);
        return UA_STATUSCODE_BADINTERNALERROR;
    }

    /* Store the old config */
    UA_ReaderGroupConfig oldConfig = rg->config;
    memset(&rg->config, 0, sizeof(rg->config));
#ifdef UA_ENABLE_PUBSUB_SKS
    UA_PubSubKeyStorage *oldKeyStorage = rg->keyStorage;
    UA_PubSubKeyStorage *replacementKeyStorage = oldKeyStorage;
    UA_Boolean replacementAcquired = false;
#endif

    /* Deep copy of the config */
    UA_StatusCode retval = UA_ReaderGroupConfig_copy(config, &rg->config);
    if(retval != UA_STATUSCODE_GOOD)
        goto errout;

    /* Validate the connection settings */
    retval = UA_ReaderGroup_connect(psm, rg, true);
    if(retval != UA_STATUSCODE_GOOD) {
        UA_LOG_ERROR_PUBSUB(psm->logging, rg,
                            "Could not validate the connection parameters");
        goto errout;
    }

#ifdef UA_ENABLE_PUBSUB_SKS
    if(!UA_String_equal(&rg->config.securityGroupId, &oldConfig.securityGroupId) ||
       rg->config.securityMode != oldConfig.securityMode ||
       rg->config.securityPolicy != oldConfig.securityPolicy) {
        retval = UA_PubSubKeyStorage_acquireForGroup(
            psm, &rg->config.securityGroupId, rg->config.securityPolicy,
            rg->config.securityMode, &replacementKeyStorage);
        if(retval != UA_STATUSCODE_GOOD) {
            UA_LOG_ERROR_PUBSUB(psm->logging, rg,
                                "Attaching the SKS KeyStorage failed");
            goto errout;
        }
        replacementAcquired = (replacementKeyStorage != NULL);
        rg->keyStorage = replacementKeyStorage;
        if(oldKeyStorage)
            UA_PubSubKeyStorage_detachKeyStorage(psm, oldKeyStorage);
    }
#endif

    /* Clean up and return */
    UA_ReaderGroupConfig_clear(&oldConfig);
    unlockServer(server);
    return UA_STATUSCODE_GOOD;

 errout:
#ifdef UA_ENABLE_PUBSUB_SKS
    if(replacementAcquired)
        UA_PubSubKeyStorage_detachKeyStorage(psm, replacementKeyStorage);
    rg->keyStorage = oldKeyStorage;
#endif
    UA_ReaderGroupConfig_clear(&rg->config);
    rg->config = oldConfig;
    unlockServer(server);
    return retval;
}

#endif /* UA_ENABLE_PUBSUB */
