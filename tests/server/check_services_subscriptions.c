/* This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/. */

#include <open62541/server.h>
#include <open62541/server_config_default.h>

#include "server/ua_server_internal.h"
#include "server/ua_services.h"
#include "server/ua_subscription.h"

#include <check.h>
#include <math.h>
#include <stdlib.h>

#include "testing_clock.h"

static UA_Server *server = NULL;
static UA_Session *session = NULL;
static UA_UInt32 monitored = 0; /* Number of active MonitoredItems */
static UA_Double defaultRequestedPublishingInterval = 100;  /* in ms */

static void
monitoredRegisterCallback(UA_Server *s,
                          const UA_NodeId *sessionId, void *sessionContext,
                          const UA_NodeId *nodeId, void *nodeContext,
                          const UA_UInt32 attrId, const UA_Boolean removed) {
    if(!removed)
        monitored++;
    else
        monitored--;
}

static void
createSession(void) {
    UA_CreateSessionRequest request;
    UA_CreateSessionRequest_init(&request);
    request.requestedSessionTimeout = UA_UINT32_MAX;
    lockServer(server);
    UA_StatusCode retval = UA_Server_createSession(server, NULL, &request, &session);
    unlockServer(server);
    ck_assert_uint_eq(retval, 0);
}

static UA_Session *
createSecondSession(void) {
    UA_Session *session2 = NULL;
    UA_CreateSessionRequest request;
    UA_CreateSessionRequest_init(&request);
    request.requestedSessionTimeout = UA_UINT32_MAX;
    lockServer(server);
    UA_StatusCode retval = UA_Server_createSession(server, NULL, &request, &session2);
    unlockServer(server);
    ck_assert_uint_eq(retval, UA_STATUSCODE_GOOD);
    ck_assert(session2 != NULL);
    return session2;
}

/* Create a session with authenticated user (for testing subscription transfer) */
static UA_Session *
createAuthenticatedSession(const char *userId) {
    UA_Session *newSession = createSecondSession();
    
    /* Set clientUserIdOfSession to simulate authenticated user */
    lockServer(server);
    UA_String_clear(&newSession->clientUserIdOfSession);
    newSession->clientUserIdOfSession = UA_STRING_ALLOC(userId);
    unlockServer(server);
    
    return newSession;
}

static void setup(void) {
    server = UA_Server_new();
    ck_assert(server != NULL);
    UA_ServerConfig *config = UA_Server_getConfig(server);
    UA_ServerConfig_setDefault(config);
    config->monitoredItemRegisterCallback = monitoredRegisterCallback;
    UA_Server_run_startup(server);
    createSession();
}

static void teardown(void) {
    UA_Server_run_shutdown(server);
    UA_Server_delete(server);
    ck_assert_uint_eq(monitored, 0); /* All MonitoredItems have been de-registered */
}

#ifdef UA_ENABLE_SUBSCRIPTIONS

static UA_UInt32 subscriptionId;
static UA_UInt32 monitoredItemId;

static void
createSubscription(void) {
    UA_CreateSubscriptionRequest request;
    UA_CreateSubscriptionRequest_init(&request);
    request.publishingEnabled = true;

    UA_CreateSubscriptionResponse response;
    UA_CreateSubscriptionResponse_init(&response);

    lockServer(server);
    Service_CreateSubscription(server, session, &request, &response);
    unlockServer(server);
    ck_assert_uint_eq(response.responseHeader.serviceResult, UA_STATUSCODE_GOOD);
    subscriptionId = response.subscriptionId;

    UA_CreateSubscriptionResponse_clear(&response);
}

static void
createMonitoredItem(void) {
    UA_CreateMonitoredItemsRequest request;
    UA_CreateMonitoredItemsRequest_init(&request);
    request.subscriptionId = subscriptionId;
    request.timestampsToReturn = UA_TIMESTAMPSTORETURN_SERVER;
    UA_MonitoredItemCreateRequest item;
    UA_MonitoredItemCreateRequest_init(&item);
    UA_ReadValueId rvi;
    UA_ReadValueId_init(&rvi);
    rvi.nodeId = UA_NODEID_NUMERIC(0, UA_NS0ID_SERVER);
    rvi.attributeId = UA_ATTRIBUTEID_BROWSENAME;
    rvi.indexRange = UA_STRING_NULL;
    item.itemToMonitor = rvi;
    item.monitoringMode = UA_MONITORINGMODE_REPORTING;
    UA_MonitoringParameters params;
    UA_MonitoringParameters_init(&params);
    item.requestedParameters = params;
    request.itemsToCreateSize = 1;
    request.itemsToCreate = &item;

    UA_CreateMonitoredItemsResponse response;
    UA_CreateMonitoredItemsResponse_init(&response);

    lockServer(server);
    Service_CreateMonitoredItems(server, session, &request, &response);
    unlockServer(server);
    ck_assert_uint_eq(response.responseHeader.serviceResult, UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(response.resultsSize, 1);
    ck_assert_uint_eq(response.results[0].statusCode, UA_STATUSCODE_GOOD);

    monitoredItemId = response.results[0].monitoredItemId;
    ck_assert_uint_gt(monitoredItemId, 0);

    UA_MonitoredItemCreateRequest_clear(&item);
    UA_CreateMonitoredItemsResponse_clear(&response);
}

START_TEST(Server_createSubscription) {
    /* Create a subscription */
    UA_CreateSubscriptionRequest request;
    UA_CreateSubscriptionRequest_init(&request);
    request.publishingEnabled = true;

    UA_CreateSubscriptionResponse response;
    UA_CreateSubscriptionResponse_init(&response);
    lockServer(server);
    Service_CreateSubscription(server, session, &request, &response);
    unlockServer(server);
    ck_assert_uint_eq(response.responseHeader.serviceResult, UA_STATUSCODE_GOOD);
    subscriptionId = response.subscriptionId;

    UA_CreateSubscriptionResponse_clear(&response);
}
END_TEST

START_TEST(Server_modifySubscription) {
    /* Create a subscription */
    createSubscription();

    /* Modify the subscription */
    UA_ModifySubscriptionRequest request;
    UA_ModifySubscriptionRequest_init(&request);
    request.subscriptionId = subscriptionId;
    // just some arbitrary numbers to test. They have no specific reason
    request.requestedPublishingInterval = defaultRequestedPublishingInterval;
    request.requestedLifetimeCount = 1000;
    request.requestedMaxKeepAliveCount = 1000;
    request.maxNotificationsPerPublish = 1;
    request.priority = 10;

    UA_ModifySubscriptionResponse response;
    UA_ModifySubscriptionResponse_init(&response);

    lockServer(server);
    Service_ModifySubscription(server, session, &request, &response);
    unlockServer(server);
    ck_assert_uint_eq(response.responseHeader.serviceResult, UA_STATUSCODE_GOOD);

    UA_ModifySubscriptionResponse_clear(&response);
}
END_TEST

START_TEST(Server_setPublishingMode) {
    createSubscription();

    UA_SetPublishingModeRequest request;
    UA_SetPublishingModeRequest_init(&request);
    request.publishingEnabled = UA_TRUE;
    request.subscriptionIdsSize = 1;
    request.subscriptionIds = &subscriptionId;

    UA_SetPublishingModeResponse response;
    UA_SetPublishingModeResponse_init(&response);

    lockServer(server);
    Service_SetPublishingMode(server, session, &request, &response);
    unlockServer(server);

    ck_assert_uint_eq(response.responseHeader.serviceResult, UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(response.resultsSize, 1);
    ck_assert_uint_eq(response.results[0], UA_STATUSCODE_GOOD);

    UA_SetPublishingModeResponse_clear(&response);
}
END_TEST

START_TEST(Server_republish) {
    createSubscription();

    UA_RepublishRequest request;
    UA_RepublishRequest_init(&request);
    request.subscriptionId = subscriptionId;
    request.retransmitSequenceNumber = 0;

    UA_RepublishResponse response;
    UA_RepublishResponse_init(&response);

    lockServer(server);
    Service_Republish(server, session, &request, &response);
    unlockServer(server);
    ck_assert_uint_eq(response.responseHeader.serviceResult, UA_STATUSCODE_BADMESSAGENOTAVAILABLE);

    UA_RepublishResponse_clear(&response);
}
END_TEST


START_TEST(Server_republish_invalid) {
    UA_RepublishRequest request;
    UA_RepublishRequest_init(&request);
    request.subscriptionId = subscriptionId;
    request.retransmitSequenceNumber = 0;

    UA_RepublishResponse response;
    UA_RepublishResponse_init(&response);

    lockServer(server);
    Service_Republish(server, session, &request, &response);
    unlockServer(server);
    ck_assert_uint_eq(response.responseHeader.serviceResult, UA_STATUSCODE_BADSUBSCRIPTIONIDINVALID);

    UA_RepublishResponse_clear(&response);
}
END_TEST

START_TEST(Server_deleteSubscription) {
    createSubscription();

    /* Remove the subscription */
    UA_DeleteSubscriptionsRequest del_request;
    UA_DeleteSubscriptionsRequest_init(&del_request);
    del_request.subscriptionIdsSize = 1;
    del_request.subscriptionIds = &subscriptionId;

    UA_DeleteSubscriptionsResponse del_response;
    UA_DeleteSubscriptionsResponse_init(&del_response);

    lockServer(server);
    Service_DeleteSubscriptions(server, session, &del_request, &del_response);
    unlockServer(server);
    ck_assert_uint_eq(del_response.resultsSize, 1);
    ck_assert_uint_eq(del_response.results[0], UA_STATUSCODE_GOOD);

    UA_DeleteSubscriptionsResponse_clear(&del_response);
}
END_TEST

START_TEST(Server_publishCallback) {
    /* Create a subscription */
    UA_CreateSubscriptionRequest request;
    UA_CreateSubscriptionResponse response;

    UA_CreateSubscriptionRequest_init(&request);
    request.publishingEnabled = true;
    UA_CreateSubscriptionResponse_init(&response);
    lockServer(server);
    Service_CreateSubscription(server, session, &request, &response);
    unlockServer(server);
    ck_assert_uint_eq(response.responseHeader.serviceResult, UA_STATUSCODE_GOOD);
    UA_UInt32 subscriptionId1 = response.subscriptionId;
    UA_CreateSubscriptionResponse_clear(&response);

    /* Create a second subscription */
    UA_CreateSubscriptionRequest_init(&request);
    request.publishingEnabled = true;
    UA_CreateSubscriptionResponse_init(&response);
    lockServer(server);
    Service_CreateSubscription(server, session, &request, &response);
    unlockServer(server);
    ck_assert_uint_eq(response.responseHeader.serviceResult, UA_STATUSCODE_GOOD);
    UA_UInt32 subscriptionId2 = response.subscriptionId;
    UA_Double publishingInterval = response.revisedPublishingInterval;
    ck_assert(publishingInterval > 0.0f);
    UA_CreateSubscriptionResponse_clear(&response);

    /* Keepalive is set to max initially */
    UA_Subscription *sub;
    TAILQ_FOREACH(sub, &session->subscriptions, sessionListEntry)
        ck_assert_uint_eq(sub->currentKeepAliveCount, sub->maxKeepAliveCount);

    /* Sleep until the publishing interval times out */
    UA_fakeSleep((UA_UInt32)publishingInterval + 1);
    UA_Server_run_iterate(server, false);
    UA_realSleep(100);

    TAILQ_FOREACH(sub, &session->subscriptions, sessionListEntry) {
        if ((sub->subscriptionId == subscriptionId1) || (sub->subscriptionId == subscriptionId2))
            ck_assert_uint_eq(sub->currentKeepAliveCount, sub->maxKeepAliveCount+1);
    }

    /* Remove the subscriptions */
    UA_DeleteSubscriptionsRequest del_request;
    UA_DeleteSubscriptionsRequest_init(&del_request);
    UA_UInt32 removeIds[2] = {subscriptionId1, subscriptionId2};
    del_request.subscriptionIdsSize = 2;
    del_request.subscriptionIds = removeIds;

    UA_DeleteSubscriptionsResponse del_response;
    UA_DeleteSubscriptionsResponse_init(&del_response);

    lockServer(server);
    Service_DeleteSubscriptions(server, session, &del_request, &del_response);
    unlockServer(server);
    ck_assert_uint_eq(del_response.responseHeader.serviceResult, UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(del_response.resultsSize, 2);
    ck_assert_uint_eq(del_response.results[0], UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(del_response.results[1], UA_STATUSCODE_GOOD);

    UA_DeleteSubscriptionsResponse_clear(&del_response);
}
END_TEST

START_TEST(Server_createMonitoredItems) {
    createSubscription();
    createMonitoredItem();
}
END_TEST

START_TEST(Server_modifyMonitoredItems) {
    createSubscription();
    createMonitoredItem();

    UA_ModifyMonitoredItemsRequest request;
    UA_ModifyMonitoredItemsRequest_init(&request);
    request.subscriptionId = subscriptionId;
    request.timestampsToReturn = UA_TIMESTAMPSTORETURN_SERVER;
    UA_MonitoredItemModifyRequest item;
    UA_MonitoredItemModifyRequest_init(&item);
    UA_ReadValueId rvi;
    UA_ReadValueId_init(&rvi);
    rvi.nodeId = UA_NODEID_NUMERIC(0, UA_NS0ID_SERVER);
    rvi.attributeId = UA_ATTRIBUTEID_DESCRIPTION;
    rvi.indexRange = UA_STRING_NULL;
    item.monitoredItemId = monitoredItemId;
    UA_MonitoringParameters params;
    UA_MonitoringParameters_init(&params);
    item.requestedParameters = params;
    request.itemsToModifySize = 1;
    request.itemsToModify = &item;

    UA_ModifyMonitoredItemsResponse response;
    UA_ModifyMonitoredItemsResponse_init(&response);

    lockServer(server);
    Service_ModifyMonitoredItems(server, session, &request, &response);
    unlockServer(server);
    ck_assert_uint_eq(response.responseHeader.serviceResult, UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(response.resultsSize, 1);
    ck_assert_uint_eq(response.results[0].statusCode, UA_STATUSCODE_GOOD);

    UA_MonitoredItemModifyRequest_clear(&item);
    UA_ModifyMonitoredItemsResponse_clear(&response);
}
END_TEST

START_TEST(Server_overflow) {
    /* Create a subscription */
    UA_CreateSubscriptionRequest createSubscriptionRequest;
    UA_CreateSubscriptionResponse createSubscriptionResponse;

    UA_CreateSubscriptionRequest_init(&createSubscriptionRequest);
    createSubscriptionRequest.publishingEnabled = true;
    UA_CreateSubscriptionResponse_init(&createSubscriptionResponse);
    lockServer(server);
    Service_CreateSubscription(server, session, &createSubscriptionRequest, &createSubscriptionResponse);
    unlockServer(server);
    ck_assert_uint_eq(createSubscriptionResponse.responseHeader.serviceResult, UA_STATUSCODE_GOOD);
    UA_UInt32 localSubscriptionId = createSubscriptionResponse.subscriptionId;
    UA_Double publishingInterval = createSubscriptionResponse.revisedPublishingInterval;
    ck_assert(publishingInterval > 0.0f);
    UA_CreateSubscriptionResponse_clear(&createSubscriptionResponse);

    /* Create a monitoredItem */
    UA_CreateMonitoredItemsRequest createMonitoredItemsRequest;
    UA_CreateMonitoredItemsRequest_init(&createMonitoredItemsRequest);
    createMonitoredItemsRequest.subscriptionId = localSubscriptionId;
    createMonitoredItemsRequest.timestampsToReturn = UA_TIMESTAMPSTORETURN_SERVER;
    UA_MonitoredItemCreateRequest item;
    UA_MonitoredItemCreateRequest_init(&item);
    UA_ReadValueId rvi;
    UA_ReadValueId_init(&rvi);
    rvi.nodeId = UA_NODEID_NUMERIC(0, UA_NS0ID_SERVER_SERVERSTATUS_CURRENTTIME);
    rvi.attributeId = UA_ATTRIBUTEID_VALUE;
    rvi.indexRange = UA_STRING_NULL;
    item.itemToMonitor = rvi;
    item.monitoringMode = UA_MONITORINGMODE_REPORTING;
    UA_MonitoringParameters params;
    UA_MonitoringParameters_init(&params);
    item.requestedParameters = params;
    item.requestedParameters.queueSize = 3;
    item.requestedParameters.discardOldest = true;
    createMonitoredItemsRequest.itemsToCreateSize = 1;
    createMonitoredItemsRequest.itemsToCreate = &item;

    UA_CreateMonitoredItemsResponse createMonitoredItemsResponse;
    UA_CreateMonitoredItemsResponse_init(&createMonitoredItemsResponse);

    lockServer(server);
    Service_CreateMonitoredItems(server, session, &createMonitoredItemsRequest, &createMonitoredItemsResponse);
    unlockServer(server);
    ck_assert_uint_eq(createMonitoredItemsResponse.responseHeader.serviceResult, UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(createMonitoredItemsResponse.resultsSize, 1);
    ck_assert_uint_eq(createMonitoredItemsResponse.results[0].statusCode, UA_STATUSCODE_GOOD);

    UA_UInt32 localMonitoredItemId = createMonitoredItemsResponse.results[0].monitoredItemId;
    ck_assert_uint_gt(localMonitoredItemId, 0);

    UA_MonitoredItemCreateRequest_clear(&item);
    UA_CreateMonitoredItemsResponse_clear(&createMonitoredItemsResponse);

    UA_MonitoredItem *mon = NULL;
    UA_Subscription *sub;
    TAILQ_FOREACH(sub, &session->subscriptions, sessionListEntry) {
        if(sub->subscriptionId == localSubscriptionId)
            mon = UA_Subscription_getMonitoredItem(sub, localMonitoredItemId);
    }
    ck_assert_ptr_ne(mon, NULL);
    UA_assert(mon);
    ck_assert_uint_eq(mon->queueSize, 1);
    ck_assert_uint_eq(mon->parameters.queueSize, 3);
    UA_Notification *notification;
    notification = TAILQ_LAST(&mon->queue, NotificationQueue);
    ck_assert_uint_eq(notification->data.dataChange.value.hasStatus, false);

    UA_fakeSleep(1); /* modify the server's currenttime */

    UA_MonitoredItem_sampleCallback(server, mon);
    ck_assert_uint_eq(mon->queueSize, 2);
    ck_assert_uint_eq(mon->parameters.queueSize, 3);
    notification = TAILQ_LAST(&mon->queue, NotificationQueue);
    ck_assert_uint_eq(notification->data.dataChange.value.hasStatus, false);

    UA_fakeSleep(1); /* modify the server's currenttime */

    UA_MonitoredItem_sampleCallback(server, mon);
    ck_assert_uint_eq(mon->queueSize, 3);
    ck_assert_uint_eq(mon->parameters.queueSize, 3);
    notification = TAILQ_LAST(&mon->queue, NotificationQueue);
    ck_assert_uint_eq(notification->data.dataChange.value.hasStatus, false);

    UA_fakeSleep(1); /* modify the server's currenttime */

    UA_MonitoredItem_sampleCallback(server, mon);
    ck_assert_uint_eq(mon->queueSize, 3);
    ck_assert_uint_eq(mon->parameters.queueSize, 3);
    notification = TAILQ_FIRST(&mon->queue);
    ck_assert_uint_eq(notification->data.dataChange.value.hasStatus, true);
    ck_assert_uint_eq(notification->data.dataChange.value.status,
                      UA_STATUSCODE_INFOTYPE_DATAVALUE | UA_STATUSCODE_INFOBITS_OVERFLOW);

    /* Remove status for next test */
    notification->data.dataChange.value.hasStatus = false;
    notification->data.dataChange.value.status = 0;

    /* Modify the MonitoredItem */
    UA_ModifyMonitoredItemsRequest modifyMonitoredItemsRequest;
    UA_ModifyMonitoredItemsRequest_init(&modifyMonitoredItemsRequest);
    modifyMonitoredItemsRequest.subscriptionId = localSubscriptionId;
    modifyMonitoredItemsRequest.timestampsToReturn = UA_TIMESTAMPSTORETURN_SERVER;
    UA_MonitoredItemModifyRequest itemToModify;
    UA_MonitoredItemModifyRequest_init(&itemToModify);
    itemToModify.monitoredItemId = localMonitoredItemId;
    UA_MonitoringParameters_init(&params);
    itemToModify.requestedParameters = params;
    itemToModify.requestedParameters.queueSize = 2;
    itemToModify.requestedParameters.discardOldest = true;
    modifyMonitoredItemsRequest.itemsToModifySize = 1;
    modifyMonitoredItemsRequest.itemsToModify = &itemToModify;

    UA_ModifyMonitoredItemsResponse modifyMonitoredItemsResponse;
    UA_ModifyMonitoredItemsResponse_init(&modifyMonitoredItemsResponse);

    lockServer(server);
    Service_ModifyMonitoredItems(server, session, &modifyMonitoredItemsRequest,
                                 &modifyMonitoredItemsResponse);
    unlockServer(server);
    ck_assert_uint_eq(modifyMonitoredItemsResponse.responseHeader.serviceResult, UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(modifyMonitoredItemsResponse.resultsSize, 1);
    ck_assert_uint_eq(modifyMonitoredItemsResponse.results[0].statusCode, UA_STATUSCODE_GOOD);

    UA_MonitoredItemModifyRequest_clear(&itemToModify);
    UA_ModifyMonitoredItemsResponse_clear(&modifyMonitoredItemsResponse);

    ck_assert_uint_eq(mon->queueSize, 2);
    ck_assert_uint_eq(mon->parameters.queueSize, 2);
    notification = TAILQ_FIRST(&mon->queue);
    ck_assert_uint_eq(notification->data.dataChange.value.hasStatus, true);
    ck_assert_uint_eq(notification->data.dataChange.value.status,
                      UA_STATUSCODE_INFOTYPE_DATAVALUE | UA_STATUSCODE_INFOBITS_OVERFLOW);

    /* Modify the MonitoredItem */
    UA_ModifyMonitoredItemsRequest_init(&modifyMonitoredItemsRequest);
    modifyMonitoredItemsRequest.subscriptionId = localSubscriptionId;
    modifyMonitoredItemsRequest.timestampsToReturn = UA_TIMESTAMPSTORETURN_SERVER;
    UA_MonitoredItemModifyRequest_init(&itemToModify);
    itemToModify.monitoredItemId = localMonitoredItemId;
    UA_MonitoringParameters_init(&params);
    itemToModify.requestedParameters = params;
    itemToModify.requestedParameters.queueSize = 1;
    modifyMonitoredItemsRequest.itemsToModifySize = 1;
    modifyMonitoredItemsRequest.itemsToModify = &itemToModify;

    UA_ModifyMonitoredItemsResponse_init(&modifyMonitoredItemsResponse);

    lockServer(server);
    Service_ModifyMonitoredItems(server, session, &modifyMonitoredItemsRequest,
                                 &modifyMonitoredItemsResponse);
    unlockServer(server);
    ck_assert_uint_eq(modifyMonitoredItemsResponse.responseHeader.serviceResult, UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(modifyMonitoredItemsResponse.resultsSize, 1);
    ck_assert_uint_eq(modifyMonitoredItemsResponse.results[0].statusCode, UA_STATUSCODE_GOOD);

    UA_MonitoredItemModifyRequest_clear(&itemToModify);
    UA_ModifyMonitoredItemsResponse_clear(&modifyMonitoredItemsResponse);

    ck_assert_uint_eq(mon->queueSize, 1);
    ck_assert_uint_eq(mon->parameters.queueSize, 1);
    notification = TAILQ_LAST(&mon->queue, NotificationQueue);
    ck_assert_uint_eq(notification->data.dataChange.value.hasStatus, false);

    /* Modify the MonitoredItem */
    UA_ModifyMonitoredItemsRequest_init(&modifyMonitoredItemsRequest);
    modifyMonitoredItemsRequest.subscriptionId = localSubscriptionId;
    modifyMonitoredItemsRequest.timestampsToReturn = UA_TIMESTAMPSTORETURN_SERVER;
    UA_MonitoredItemModifyRequest_init(&itemToModify);
    itemToModify.monitoredItemId = localMonitoredItemId;
    UA_MonitoringParameters_init(&params);
    itemToModify.requestedParameters = params;
    itemToModify.requestedParameters.discardOldest = false;
    itemToModify.requestedParameters.queueSize = 1;
    modifyMonitoredItemsRequest.itemsToModifySize = 1;
    modifyMonitoredItemsRequest.itemsToModify = &itemToModify;

    UA_ModifyMonitoredItemsResponse_init(&modifyMonitoredItemsResponse);

    lockServer(server);
    Service_ModifyMonitoredItems(server, session, &modifyMonitoredItemsRequest,
                                 &modifyMonitoredItemsResponse);
    unlockServer(server);
    ck_assert_uint_eq(modifyMonitoredItemsResponse.responseHeader.serviceResult, UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(modifyMonitoredItemsResponse.resultsSize, 1);
    ck_assert_uint_eq(modifyMonitoredItemsResponse.results[0].statusCode, UA_STATUSCODE_GOOD);

    UA_MonitoredItemModifyRequest_clear(&itemToModify);
    UA_ModifyMonitoredItemsResponse_clear(&modifyMonitoredItemsResponse);

    UA_MonitoredItem_sampleCallback(server, mon);
    ck_assert_uint_eq(mon->queueSize, 1);
    ck_assert_uint_eq(mon->parameters.queueSize, 1);
    notification = TAILQ_FIRST(&mon->queue);
    ck_assert_uint_eq(notification->data.dataChange.value.hasStatus, false); /* the infobit is only set if the queue is larger than one */

    /* Remove the subscriptions */
    UA_DeleteSubscriptionsRequest deleteSubscriptionsRequest;
    UA_DeleteSubscriptionsRequest_init(&deleteSubscriptionsRequest);
    UA_UInt32 removeId = localSubscriptionId;
    deleteSubscriptionsRequest.subscriptionIdsSize = 1;
    deleteSubscriptionsRequest.subscriptionIds = &removeId;

    UA_DeleteSubscriptionsResponse deleteSubscriptionsResponse;
    UA_DeleteSubscriptionsResponse_init(&deleteSubscriptionsResponse);

    lockServer(server);
    Service_DeleteSubscriptions(server, session, &deleteSubscriptionsRequest,
                                &deleteSubscriptionsResponse);
    unlockServer(server);
    ck_assert_uint_eq(deleteSubscriptionsResponse.responseHeader.serviceResult, UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(deleteSubscriptionsResponse.resultsSize, 1);
    ck_assert_uint_eq(deleteSubscriptionsResponse.results[0], UA_STATUSCODE_GOOD);

    UA_DeleteSubscriptionsResponse_clear(&deleteSubscriptionsResponse);

}
END_TEST

START_TEST(Server_setMonitoringMode) {
    createSubscription();
    createMonitoredItem();

    UA_SetMonitoringModeRequest request;
    UA_SetMonitoringModeRequest_init(&request);
    request.subscriptionId = subscriptionId;
    request.monitoringMode = UA_MONITORINGMODE_DISABLED;
    request.monitoredItemIdsSize = 1;
    request.monitoredItemIds = &monitoredItemId;

    UA_SetMonitoringModeResponse response;
    UA_SetMonitoringModeResponse_init(&response);

    lockServer(server);
    Service_SetMonitoringMode(server, session, &request, &response);
    unlockServer(server);
    ck_assert_uint_eq(response.responseHeader.serviceResult, UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(response.resultsSize, 1);
    ck_assert_uint_eq(response.results[0], UA_STATUSCODE_GOOD);

    UA_SetMonitoringModeResponse_clear(&response);
}
END_TEST

START_TEST(Server_deleteMonitoredItems) {
    createSubscription();
    createMonitoredItem();

    UA_DeleteMonitoredItemsRequest request;
    UA_DeleteMonitoredItemsRequest_init(&request);
    request.subscriptionId = subscriptionId;
    request.monitoredItemIdsSize = 1;
    request.monitoredItemIds = &monitoredItemId;

    UA_DeleteMonitoredItemsResponse response;
    UA_DeleteMonitoredItemsResponse_init(&response);

    lockServer(server);
    Service_DeleteMonitoredItems(server, session, &request, &response);
    unlockServer(server);
    ck_assert_uint_eq(response.responseHeader.serviceResult, UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(response.resultsSize, 1);
    ck_assert_uint_eq(response.results[0], UA_STATUSCODE_GOOD);

    UA_DeleteMonitoredItemsResponse_clear(&response);
}
END_TEST

START_TEST(Server_lifeTimeCount) {
    /* Create a subscription */
    UA_CreateSubscriptionRequest request;
    UA_CreateSubscriptionResponse response;

    UA_CreateSubscriptionRequest_init(&request);
    request.publishingEnabled = true;
    request.requestedLifetimeCount = 3;
    request.requestedMaxKeepAliveCount = 1;
    UA_CreateSubscriptionResponse_init(&response);
    lockServer(server);
    Service_CreateSubscription(server, session, &request, &response);
    unlockServer(server);
    ck_assert_uint_eq(response.responseHeader.serviceResult, UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(response.revisedMaxKeepAliveCount, 1);
    ck_assert_uint_eq(response.revisedLifetimeCount, 3);
    UA_CreateSubscriptionResponse_clear(&response);

    /* Create a second subscription */
    UA_CreateSubscriptionRequest_init(&request);
    request.publishingEnabled = true;
    request.requestedLifetimeCount = 4;
    request.requestedMaxKeepAliveCount = 2;
    UA_CreateSubscriptionResponse_init(&response);
    lockServer(server);
    Service_CreateSubscription(server, session, &request, &response);
    unlockServer(server);
    ck_assert_uint_eq(response.responseHeader.serviceResult, UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(response.revisedMaxKeepAliveCount, 2);
    /* revisedLifetimeCount is revised to 3*MaxKeepAliveCount == 3 */
    ck_assert_uint_eq(response.revisedLifetimeCount, 6);
    UA_Double publishingInterval = response.revisedPublishingInterval;
    ck_assert(publishingInterval > 0.0f);
    subscriptionId = response.subscriptionId;
    UA_CreateSubscriptionResponse_clear(&response);

    /* Add a MonitoredItem to the second subscription */
    UA_CreateMonitoredItemsRequest mrequest;
    UA_CreateMonitoredItemsRequest_init(&mrequest);
    mrequest.subscriptionId = subscriptionId;
    mrequest.timestampsToReturn = UA_TIMESTAMPSTORETURN_SERVER;
    UA_MonitoredItemCreateRequest item;
    UA_MonitoredItemCreateRequest_init(&item);
    UA_ReadValueId rvi;
    UA_ReadValueId_init(&rvi);
    rvi.nodeId = UA_NODEID_NUMERIC(0, UA_NS0ID_SERVER);
    rvi.attributeId = UA_ATTRIBUTEID_BROWSENAME;
    rvi.indexRange = UA_STRING_NULL;
    item.itemToMonitor = rvi;
    item.requestedParameters.samplingInterval = publishingInterval / 5.0;
    item.monitoringMode = UA_MONITORINGMODE_REPORTING;
    UA_MonitoringParameters params;
    UA_MonitoringParameters_init(&params);
    item.requestedParameters = params;
    mrequest.itemsToCreateSize = 1;
    mrequest.itemsToCreate = &item;

    UA_CreateMonitoredItemsResponse mresponse;
    UA_CreateMonitoredItemsResponse_init(&mresponse);
    lockServer(server);
    Service_CreateMonitoredItems(server, session, &mrequest, &mresponse);
    unlockServer(server);
    ck_assert_uint_eq(mresponse.responseHeader.serviceResult, UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(mresponse.resultsSize, 1);
    ck_assert_uint_eq(mresponse.results[0].statusCode, UA_STATUSCODE_GOOD);
    monitoredItemId = mresponse.results[0].monitoredItemId;
    ck_assert_uint_gt(monitoredItemId, 0);
    UA_MonitoredItemCreateRequest_clear(&item);
    UA_CreateMonitoredItemsResponse_clear(&mresponse);

    UA_Server_run_iterate(server, false);
    UA_UInt32 count = 0;
    UA_Subscription *sub;
    TAILQ_FOREACH(sub, &session->subscriptions, sessionListEntry) {
        ck_assert_uint_eq(sub->currentLifetimeCount, 0);
        count++;
    }
    ck_assert_uint_eq(count, 2);

    UA_fakeSleep((UA_UInt32)publishingInterval + 1);
    UA_Server_run_iterate(server, false);

    count = 0;
    TAILQ_FOREACH(sub, &session->subscriptions, sessionListEntry) {
        ck_assert_uint_eq(sub->currentLifetimeCount, 1);
        count++;
    }
    ck_assert_uint_eq(count, 2);

    /* Sleep until the publishing interval times out */
    UA_fakeSleep((UA_UInt32)publishingInterval + 1);
    UA_Server_run_iterate(server, false);

    count = 0;
    TAILQ_FOREACH(sub, &session->subscriptions, sessionListEntry) {
        ck_assert_uint_eq(sub->currentLifetimeCount, 2);
        count++;
    }
    ck_assert_uint_eq(count, 2);

    /* Sleep until the publishing interval times out */
    UA_fakeSleep((UA_UInt32)publishingInterval + 1);
    UA_Server_run_iterate(server, false);

    count = 0;
    TAILQ_FOREACH(sub, &session->subscriptions, sessionListEntry) {
        ck_assert_uint_eq(sub->currentLifetimeCount, 3);
        count++;
    }
    ck_assert_uint_eq(count, 2);

    /* Sleep until the publishing interval times out */
    UA_fakeSleep((UA_UInt32)publishingInterval + 1);
    UA_Server_run_iterate(server, false);

    count = 0;
    TAILQ_FOREACH(sub, &session->subscriptions, sessionListEntry) {
        if(sub->statusChange == UA_STATUSCODE_GOOD) {
            ck_assert_uint_eq(sub->currentLifetimeCount, 4);
            count++;
        }
    }
    ck_assert_uint_eq(count, 1);

    /* Sleep until the publishing interval times out */
    UA_fakeSleep((UA_UInt32)publishingInterval + 1);
    UA_Server_run_iterate(server, false);

    count = 0;
    TAILQ_FOREACH(sub, &session->subscriptions, sessionListEntry) {
        if(sub->statusChange == UA_STATUSCODE_GOOD) {
            ck_assert_uint_eq(sub->currentLifetimeCount, 5);
            count++;
        }
    }
    ck_assert_uint_eq(count, 1);

    /* Sleep until the publishing interval times out */
    UA_fakeSleep((UA_UInt32)publishingInterval + 1);
    UA_Server_run_iterate(server, false);

    count = 0;
    TAILQ_FOREACH(sub, &session->subscriptions, sessionListEntry) {
        if(sub->statusChange == UA_STATUSCODE_GOOD) {
            ck_assert_uint_eq(sub->currentLifetimeCount, 6);
            count++;
        }
    }
    ck_assert_uint_eq(count, 1);

    /* Sleep until the publishing interval times out. The next iteration removes
     * the subscription. */
    UA_fakeSleep((UA_UInt32)publishingInterval + 1);
    UA_Server_run_iterate(server, false);

    count = 0;
    TAILQ_FOREACH(sub, &session->subscriptions, sessionListEntry) {
        if(sub->statusChange == UA_STATUSCODE_GOOD)
            count++;
    }
    ck_assert_uint_eq(count, 0);
}
END_TEST

START_TEST(Server_invalidPublishingInterval) {
    UA_Double savedPublishingIntervalLimitsMin = server->config.publishingIntervalLimits.min;
    server->config.publishingIntervalLimits.min = 1;
    /* Create a subscription */
    UA_CreateSubscriptionRequest request;
    UA_CreateSubscriptionResponse response;

    UA_CreateSubscriptionRequest_init(&request);
    request.publishingEnabled = true;
    request.requestedPublishingInterval = -5.0; // Must be positive
    UA_CreateSubscriptionResponse_init(&response);
    lockServer(server);
    Service_CreateSubscription(server, session, &request, &response);
    unlockServer(server);
    ck_assert_uint_eq(response.responseHeader.serviceResult, UA_STATUSCODE_GOOD);
    ck_assert(response.revisedPublishingInterval ==
              server->config.publishingIntervalLimits.min);
    UA_CreateSubscriptionResponse_clear(&response);

    server->config.publishingIntervalLimits.min = savedPublishingIntervalLimitsMin;
}
END_TEST

START_TEST(Server_negativeSamplingInterval) {
    createSubscription();

    UA_Double savedSamplingIntervalLimitsMin = server->config.samplingIntervalLimits.min;
    server->config.samplingIntervalLimits.min = 1;

    UA_CreateMonitoredItemsRequest request;
    UA_CreateMonitoredItemsRequest_init(&request);
    request.subscriptionId = subscriptionId;
    request.timestampsToReturn = UA_TIMESTAMPSTORETURN_SERVER;
    UA_MonitoredItemCreateRequest item;
    UA_MonitoredItemCreateRequest_init(&item);
    UA_ReadValueId rvi;
    UA_ReadValueId_init(&rvi);
    rvi.nodeId = UA_NODEID_NUMERIC(0, UA_NS0ID_SERVER);
    rvi.attributeId = UA_ATTRIBUTEID_BROWSENAME;
    rvi.indexRange = UA_STRING_NULL;
    item.itemToMonitor = rvi;
    item.monitoringMode = UA_MONITORINGMODE_REPORTING;
    UA_MonitoringParameters params;
    UA_MonitoringParameters_init(&params);
    params.samplingInterval = -5.0;
    item.requestedParameters = params;
    request.itemsToCreateSize = 1;
    request.itemsToCreate = &item;

    UA_CreateMonitoredItemsResponse response;
    UA_CreateMonitoredItemsResponse_init(&response);
    lockServer(server);
    Service_CreateMonitoredItems(server, session, &request, &response);
    unlockServer(server);
    ck_assert_uint_eq(response.responseHeader.serviceResult, UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(response.resultsSize, 1);
    ck_assert_uint_eq(response.results[0].statusCode, UA_STATUSCODE_GOOD);
    ck_assert(response.results[0].revisedSamplingInterval > 0.0);

    UA_MonitoredItemCreateRequest_clear(&item);
    UA_CreateMonitoredItemsResponse_clear(&response);

    server->config.samplingIntervalLimits.min = savedSamplingIntervalLimitsMin;
}
END_TEST

START_TEST(Server_nanModifiedSamplingInterval) {
    createSubscription();

    UA_CreateMonitoredItemsRequest createRequest;
    UA_CreateMonitoredItemsRequest_init(&createRequest);
    createRequest.subscriptionId = subscriptionId;
    createRequest.timestampsToReturn = UA_TIMESTAMPSTORETURN_SERVER;

    UA_MonitoredItemCreateRequest createItem;
    UA_MonitoredItemCreateRequest_init(&createItem);
    createItem.itemToMonitor.nodeId = UA_NODEID_NUMERIC(0, UA_NS0ID_SERVER);
    createItem.itemToMonitor.attributeId = UA_ATTRIBUTEID_BROWSENAME;
    createItem.monitoringMode = UA_MONITORINGMODE_REPORTING;
    createItem.requestedParameters.samplingInterval = 100.0;
    createRequest.itemsToCreateSize = 1;
    createRequest.itemsToCreate = &createItem;

    UA_CreateMonitoredItemsResponse createResponse;
    UA_CreateMonitoredItemsResponse_init(&createResponse);
    lockServer(server);
    Service_CreateMonitoredItems(server, session, &createRequest, &createResponse);
    unlockServer(server);
    ck_assert_uint_eq(createResponse.resultsSize, 1);
    ck_assert_uint_eq(createResponse.results[0].statusCode, UA_STATUSCODE_GOOD);
    UA_UInt32 monitoredItemId = createResponse.results[0].monitoredItemId;
    UA_CreateMonitoredItemsResponse_clear(&createResponse);

    UA_MonitoredItemModifyRequest modifyItem;
    UA_MonitoredItemModifyRequest_init(&modifyItem);
    modifyItem.monitoredItemId = monitoredItemId;
    modifyItem.requestedParameters.samplingInterval = NAN;
    modifyItem.requestedParameters.queueSize = 1;

    UA_ModifyMonitoredItemsRequest modifyRequest;
    UA_ModifyMonitoredItemsRequest_init(&modifyRequest);
    modifyRequest.subscriptionId = subscriptionId;
    modifyRequest.timestampsToReturn = UA_TIMESTAMPSTORETURN_SERVER;
    modifyRequest.itemsToModifySize = 1;
    modifyRequest.itemsToModify = &modifyItem;

    UA_ModifyMonitoredItemsResponse modifyResponse;
    UA_ModifyMonitoredItemsResponse_init(&modifyResponse);
    lockServer(server);
    Service_ModifyMonitoredItems(server, session, &modifyRequest, &modifyResponse);
    unlockServer(server);
    ck_assert_uint_eq(modifyResponse.resultsSize, 1);
    ck_assert_uint_eq(modifyResponse.results[0].statusCode, UA_STATUSCODE_GOOD);
    ck_assert(isfinite(modifyResponse.results[0].revisedSamplingInterval));
    ck_assert(modifyResponse.results[0].revisedSamplingInterval ==
              server->config.samplingIntervalLimits.min);
    UA_ModifyMonitoredItemsResponse_clear(&modifyResponse);
}
END_TEST

START_TEST(Server_transferSubscriptionDiagnostics) {
    /* Test that subscription diagnostics counter is correctly maintained
     * when subscriptions are transferred between sessions */

    /* Set authenticated user for first session to allow transfer */
    lockServer(server);
    UA_String_clear(&session->clientUserIdOfSession);
    session->clientUserIdOfSession = UA_STRING_ALLOC("testuser");
    unlockServer(server);

    /* Read initial subscription count */
    UA_UInt32 initialCount = server->serverDiagnosticsSummary.currentSubscriptionCount;

    /* Create a subscription in the first session */
    createSubscription();
    createMonitoredItem();
    
    /* Verify count increased by 1 */
    UA_UInt32 countAfterCreate = server->serverDiagnosticsSummary.currentSubscriptionCount;
    ck_assert_uint_eq(countAfterCreate, initialCount + 1);

    /* Create a second session with same authenticated user */
    UA_Session *session2 = createAuthenticatedSession("testuser");

    /* Verify count is still the same (creating session doesn't change subscription count) */
    UA_UInt32 countAfterSession2 = server->serverDiagnosticsSummary.currentSubscriptionCount;
    ck_assert_uint_eq(countAfterSession2, initialCount + 1);

    /* Transfer the subscription from session1 to session2 */
    UA_TransferSubscriptionsRequest transferRequest;
    UA_TransferSubscriptionsRequest_init(&transferRequest);
    transferRequest.subscriptionIdsSize = 1;
    transferRequest.subscriptionIds = &subscriptionId;
    transferRequest.sendInitialValues = false;

    UA_TransferSubscriptionsResponse transferResponse;
    UA_TransferSubscriptionsResponse_init(&transferResponse);

    lockServer(server);
    Service_TransferSubscriptions(server, session2, &transferRequest, &transferResponse);
    unlockServer(server);
    
    ck_assert_uint_eq(transferResponse.responseHeader.serviceResult, UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(transferResponse.resultsSize, 1);
    ck_assert_uint_eq(transferResponse.results[0].statusCode, UA_STATUSCODE_GOOD);

    UA_TransferSubscriptionsResponse_clear(&transferResponse);

    /* Verify count is still the same after transfer */
    UA_UInt32 countAfterTransfer = server->serverDiagnosticsSummary.currentSubscriptionCount;
    ck_assert_uint_eq(countAfterTransfer, initialCount + 1);

    /* Close the first session (subscription now belongs to session2) */
    lockServer(server);
    UA_Server_closeSession(server, &session->sessionId);
    unlockServer(server);
    session = NULL;

    /* Verify count is still the same (subscription was transferred) */
    UA_UInt32 countAfterSession1Close = server->serverDiagnosticsSummary.currentSubscriptionCount;
    ck_assert_uint_eq(countAfterSession1Close, initialCount + 1);

    /* Delete the subscription from session2 */
    UA_DeleteSubscriptionsRequest delRequest;
    UA_DeleteSubscriptionsRequest_init(&delRequest);
    delRequest.subscriptionIdsSize = 1;
    delRequest.subscriptionIds = &subscriptionId;

    UA_DeleteSubscriptionsResponse delResponse;
    UA_DeleteSubscriptionsResponse_init(&delResponse);

    lockServer(server);
    Service_DeleteSubscriptions(server, session2, &delRequest, &delResponse);
    unlockServer(server);
    
    ck_assert_uint_eq(delResponse.resultsSize, 1);
    ck_assert_uint_eq(delResponse.results[0], UA_STATUSCODE_GOOD);

    UA_DeleteSubscriptionsResponse_clear(&delResponse);

    /* Verify count decreased back to initial */
    UA_UInt32 countAfterDelete = server->serverDiagnosticsSummary.currentSubscriptionCount;
    ck_assert_uint_eq(countAfterDelete, initialCount);

    /* Close session2 */
    lockServer(server);
    UA_Server_closeSession(server, &session2->sessionId);
    unlockServer(server);

    /* Recreate session for other tests */
    createSession();
}
END_TEST

#ifdef UA_ENABLE_DIAGNOSTICS
static UA_StatusCode
setBrowseName(UA_Server *server, UA_Session *adminSession,
              UA_Node *node, void *data) {
    UA_QualifiedName_clear(&node->head.browseName);
    return UA_QualifiedName_copy((UA_QualifiedName*)data,
                                 &node->head.browseName);
}

START_TEST(Server_diagnosticsRejectLongBrowseNames) {
    lockServer(server);
    UA_String_clear(&session->sessionName);
    session->sessionName = UA_STRING_ALLOC("diagnostics");
    createSessionObject(server, session);

    UA_BrowsePath bp;
    UA_BrowsePath_init(&bp);
    bp.startingNode = session->sessionId;
    UA_RelativePathElement rpe;
    UA_RelativePathElement_init(&rpe);
    rpe.targetName = UA_QUALIFIEDNAME(0, "SessionDiagnostics");
    bp.relativePath.elements = &rpe;
    bp.relativePath.elementsSize = 1;
    UA_BrowsePathResult bpr = translateBrowsePathToNodeIds(server, &bp);
    unlockServer(server);
    ck_assert_uint_eq(bpr.statusCode, UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(bpr.targetsSize, 1);

    UA_NodeId sessionDiagnosticNode;
    UA_NodeId_init(&sessionDiagnosticNode);
    UA_StatusCode res = UA_NodeId_copy(&bpr.targets[0].targetId.nodeId,
                                       &sessionDiagnosticNode);
    UA_BrowsePathResult_clear(&bpr);
    ck_assert_uint_eq(res, UA_STATUSCODE_GOOD);

    createSubscription();

    lockServer(server);
    UA_Subscription *sub = getSubscriptionById(server, subscriptionId);
    ck_assert_ptr_ne(sub, NULL);
    UA_NodeId diagnosticNode;
    UA_NodeId_init(&diagnosticNode);
    res = UA_NodeId_copy(&sub->ns0Id, &diagnosticNode);
    unlockServer(server);
    ck_assert_uint_eq(res, UA_STATUSCODE_GOOD);

    char longNameData[128];
    memset(longNameData, 'A', sizeof(longNameData));
    UA_QualifiedName longName;
    UA_QualifiedName_init(&longName);
    longName.name.length = sizeof(longNameData);
    longName.name.data = (UA_Byte*)(uintptr_t)longNameData;
    lockServer(server);
    res = UA_Server_editNode(server, &server->adminSession, &diagnosticNode,
                             setBrowseName, &longName);
    res |= UA_Server_editNode(server, &server->adminSession,
                              &sessionDiagnosticNode, setBrowseName, &longName);
    unlockServer(server);
    ck_assert_uint_eq(res, UA_STATUSCODE_GOOD);

    UA_Variant value;
    UA_Variant_init(&value);
    res = UA_Server_readValue(server, diagnosticNode, &value);
    ck_assert_uint_eq(res, UA_STATUSCODE_BADNOTIMPLEMENTED);
    UA_Variant_clear(&value);

    UA_ReadValueId rvi;
    UA_ReadValueId_init(&rvi);
    rvi.nodeId = sessionDiagnosticNode;
    rvi.attributeId = UA_ATTRIBUTEID_VALUE;
    lockServer(server);
    UA_DataValue dv = readWithSession(server, session, &rvi,
                                      UA_TIMESTAMPSTORETURN_NEITHER);
    unlockServer(server);
    ck_assert(dv.hasStatus);
    ck_assert_uint_eq(dv.status, UA_STATUSCODE_BADNOTIMPLEMENTED);
    UA_DataValue_clear(&dv);

    UA_NodeId_clear(&diagnosticNode);
    UA_NodeId_clear(&sessionDiagnosticNode);
}
END_TEST
#endif

/* Test anonymous user subscription transfer restriction */
START_TEST(Server_transferSubscription_anonymous) {
    /* Create subscription in first session (anonymous) */
    createSubscription();
    createMonitoredItem();
    
    /* Create second anonymous session */
    UA_Session *session2 = NULL;
    UA_CreateSessionRequest request;
    UA_CreateSessionRequest_init(&request);
    request.requestedSessionTimeout = UA_UINT32_MAX;
    lockServer(server);
    UA_StatusCode retval = UA_Server_createSession(server, NULL, &request, &session2);
    unlockServer(server);
    ck_assert_uint_eq(retval, UA_STATUSCODE_GOOD);
    
    /* Attempt to transfer subscription from session to session2 */
    UA_TransferSubscriptionsRequest transferRequest;
    UA_TransferSubscriptionsRequest_init(&transferRequest);
    transferRequest.subscriptionIdsSize = 1;
    transferRequest.subscriptionIds = &subscriptionId;
    transferRequest.sendInitialValues = false;
    
    UA_TransferSubscriptionsResponse transferResponse;
    UA_TransferSubscriptionsResponse_init(&transferResponse);
    
    lockServer(server);
    Service_TransferSubscriptions(server, session2, &transferRequest, &transferResponse);
    unlockServer(server);
    
    /* Verify transfer was rejected with Bad_UserAccessDenied */
    ck_assert_uint_eq(transferResponse.responseHeader.serviceResult, UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(transferResponse.resultsSize, 1);
    ck_assert_uint_eq(transferResponse.results[0].statusCode, UA_STATUSCODE_BADUSERACCESSDENIED);
    
    UA_TransferSubscriptionsResponse_clear(&transferResponse);
    
    /* Cleanup: close second session */
    lockServer(server);
    UA_Server_closeSession(server, &session2->sessionId);
    unlockServer(server);
}
END_TEST

/* Override hook: allow transfer of a detached subscription only when the new
 * session authenticates as the expected user. */
static const char *recoverOverrideExpectedUser = NULL;
static UA_Boolean
allowTransferSubscription_recoverOverride(UA_Server *server, UA_AccessControl *ac,
                                         const UA_NodeId *oldSessionId,
                                         void *oldSessionContext,
                                         const UA_NodeId *newSessionId,
                                         void *newSessionContext) {
    /* Detached subscription: oldSessionId is null/zero after session timeout. */
    if(oldSessionId && oldSessionId->identifierType != UA_NODEIDTYPE_NUMERIC)
        return false;

    UA_Variant newUserId;
    UA_Variant_init(&newUserId);
    UA_Server_getSessionAttribute(server, newSessionId,
                                  UA_QUALIFIEDNAME(0, "clientUserId"),
                                  &newUserId);
    UA_Boolean result = false;
    if(newUserId.type == &UA_TYPES[UA_TYPES_STRING] &&
       recoverOverrideExpectedUser != NULL) {
        UA_String *uid = (UA_String*)newUserId.data;
        UA_String expected = UA_STRING((char*)(uintptr_t)recoverOverrideExpectedUser);
        if(UA_String_equal(uid, &expected))
            result = true;
    }
    UA_Variant_clear(&newUserId);
    return result;
}

START_TEST(Server_subscriptionSurvivesSessionTimeoutButIsNotTransferable) {
    /* Authenticated user to allow transfer */
    lockServer(server);
    UA_String_clear(&session->clientUserIdOfSession);
    session->clientUserIdOfSession = UA_STRING_ALLOC("testuser");
    unlockServer(server);

    createSubscription();
    createMonitoredItem();

    /* Subscription exists */
    lockServer(server);
    UA_Subscription *sub = getSubscriptionById(server, subscriptionId);
    unlockServer(server);
    ck_assert_ptr_ne(sub, NULL);

    /* Force session timeout */
    lockServer(server);
    session->validTill = UA_DateTime_nowMonotonic() - UA_DATETIME_SEC;
    UA_Server_cleanupSessions(server, UA_DateTime_nowMonotonic());
    unlockServer(server);
    session = NULL;

    /* Subscription survives in server-wide list, detached */
    lockServer(server);
    sub = getSubscriptionById(server, subscriptionId);
    unlockServer(server);
    ck_assert_ptr_ne(sub, NULL);
    ck_assert_ptr_eq(sub->session, NULL);

    /* Default policy denies transfer of a detached subscription even when the
     * new session authenticates as the same user. */
    UA_Session *session2 = createAuthenticatedSession("testuser");

    UA_TransferSubscriptionsRequest transferRequest;
    UA_TransferSubscriptionsRequest_init(&transferRequest);
    transferRequest.subscriptionIdsSize = 1;
    transferRequest.subscriptionIds = &subscriptionId;
    transferRequest.sendInitialValues = false;

    UA_TransferSubscriptionsResponse transferResponse;
    UA_TransferSubscriptionsResponse_init(&transferResponse);

    lockServer(server);
    Service_TransferSubscriptions(server, session2, &transferRequest, &transferResponse);
    unlockServer(server);

    ck_assert_uint_eq(transferResponse.responseHeader.serviceResult, UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(transferResponse.resultsSize, 1);
    ck_assert_uint_eq(transferResponse.results[0].statusCode,
                      UA_STATUSCODE_BADUSERACCESSDENIED);
    UA_TransferSubscriptionsResponse_clear(&transferResponse);

    /* Subscription still detached; teardown() reaps it. */
    lockServer(server);
    sub = getSubscriptionById(server, subscriptionId);
    unlockServer(server);
    ck_assert_ptr_ne(sub, NULL);
    ck_assert_ptr_eq(sub->session, NULL);

    lockServer(server);
    UA_Server_closeSession(server, &session2->sessionId);
    unlockServer(server);

    createSession();
}END_TEST

/* Companion to the previous test: a custom allowTransferSubscription hook
 * re-enables transfer of a detached subscription for the same user. Documents
 * that the default policy can be overridden for this scenario. */
START_TEST(Server_subscriptionRecoverableWithOverride) {
    /* Install override; restore the previous hook at the end. */
    UA_AccessControl *ac = &server->config.accessControl;
    UA_Boolean (*prevHook)(UA_Server *, UA_AccessControl *,
                           const UA_NodeId *, void *,
                           const UA_NodeId *, void *) = ac->allowTransferSubscription;
    ac->allowTransferSubscription = allowTransferSubscription_recoverOverride;
    recoverOverrideExpectedUser = "testuser";

    lockServer(server);
    UA_String_clear(&session->clientUserIdOfSession);
    session->clientUserIdOfSession = UA_STRING_ALLOC("testuser");
    unlockServer(server);

    createSubscription();
    createMonitoredItem();

    lockServer(server);
    UA_Subscription *sub = getSubscriptionById(server, subscriptionId);
    unlockServer(server);
    ck_assert_ptr_ne(sub, NULL);

    /* Force session timeout */
    lockServer(server);
    session->validTill = UA_DateTime_nowMonotonic() - UA_DATETIME_SEC;
    UA_Server_cleanupSessions(server, UA_DateTime_nowMonotonic());
    unlockServer(server);
    session = NULL;

    /* Subscription detached */
    lockServer(server);
    sub = getSubscriptionById(server, subscriptionId);
    unlockServer(server);
    ck_assert_ptr_ne(sub, NULL);
    ck_assert_ptr_eq(sub->session, NULL);

    /* Override allows the same-user session to reclaim the detached subscription. */
    UA_Session *session2 = createAuthenticatedSession("testuser");

    UA_TransferSubscriptionsRequest transferRequest;
    UA_TransferSubscriptionsRequest_init(&transferRequest);
    transferRequest.subscriptionIdsSize = 1;
    transferRequest.subscriptionIds = &subscriptionId;
    transferRequest.sendInitialValues = false;

    UA_TransferSubscriptionsResponse transferResponse;
    UA_TransferSubscriptionsResponse_init(&transferResponse);

    lockServer(server);
    Service_TransferSubscriptions(server, session2, &transferRequest, &transferResponse);
    unlockServer(server);

    ck_assert_uint_eq(transferResponse.responseHeader.serviceResult, UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(transferResponse.resultsSize, 1);
    ck_assert_uint_eq(transferResponse.results[0].statusCode, UA_STATUSCODE_GOOD);
    UA_TransferSubscriptionsResponse_clear(&transferResponse);

    /* Re-attached to the new session */
    lockServer(server);
    sub = getSubscriptionById(server, subscriptionId);
    unlockServer(server);
    ck_assert_ptr_ne(sub, NULL);
    ck_assert_ptr_eq(sub->session, session2);

    /* Restore hook before cleanup so other tests see the default policy. */
    ac->allowTransferSubscription = prevHook;
    recoverOverrideExpectedUser = NULL;

    /* Cleanup */
    UA_DeleteSubscriptionsRequest delRequest;
    UA_DeleteSubscriptionsRequest_init(&delRequest);
    delRequest.subscriptionIdsSize = 1;
    delRequest.subscriptionIds = &subscriptionId;

    UA_DeleteSubscriptionsResponse delResponse;
    UA_DeleteSubscriptionsResponse_init(&delResponse);

    lockServer(server);
    Service_DeleteSubscriptions(server, session2, &delRequest, &delResponse);
    unlockServer(server);
    ck_assert_uint_eq(delResponse.resultsSize, 1);
    ck_assert_uint_eq(delResponse.results[0], UA_STATUSCODE_GOOD);
    UA_DeleteSubscriptionsResponse_clear(&delResponse);

    lockServer(server);
    UA_Server_closeSession(server, &session2->sessionId);
    unlockServer(server);

    createSession();
}END_TEST

/* DataSource nodes with SamplingInterval=0 must use PUBLISH (periodic) sampling,
 * not EVENT (backpointer) sampling, because they are never written via the Write
 * service; tested with Server/ServerStatus/CurrentTime (i=2258). */
#if defined(UA_ENABLE_SUBSCRIPTIONS_EVENTS) && defined(UA_ENABLE_MALLOC_SINGLETON)
/* Count the live allocations */
static long liveAllocations;

static void *
countMalloc(size_t size) {
    void *p = malloc(size);
    if(p)
        liveAllocations++;
    return p;
}

static void *
countCalloc(size_t nelem, size_t elsize) {
    void *p = calloc(nelem, elsize);
    if(p)
        liveAllocations++;
    return p;
}

static void *
countRealloc(void *ptr, size_t size) {
    void *p = realloc(ptr, size);
    if(p && !ptr)
        liveAllocations++;
    return p;
}

static void
countFree(void *ptr) {
    if(ptr)
        liveAllocations--;
    free(ptr);
}

/* An event for the MonitoredItem of a detached Subscription (no session) is
 * not evaluated. The Notification must not be leaked. */
START_TEST(Server_eventMonitoredItemOfDetachedSubscriptionDoesNotLeak) {
    createSubscription();

    /* Create a MonitoredItem for events on the Server object */
    UA_SimpleAttributeOperand selectClause;
    UA_SimpleAttributeOperand_init(&selectClause);
    selectClause.typeDefinitionId = UA_NODEID_NUMERIC(0, UA_NS0ID_BASEEVENTTYPE);
    UA_QualifiedName browsePath = UA_QUALIFIEDNAME(0, "Message");
    selectClause.browsePath = &browsePath;
    selectClause.browsePathSize = 1;
    selectClause.attributeId = UA_ATTRIBUTEID_VALUE;

    UA_EventFilter filter;
    UA_EventFilter_init(&filter);
    filter.selectClauses = &selectClause;
    filter.selectClausesSize = 1;

    UA_MonitoredItemCreateRequest item;
    UA_MonitoredItemCreateRequest_init(&item);
    item.itemToMonitor.nodeId = UA_NODEID_NUMERIC(0, UA_NS0ID_SERVER);
    item.itemToMonitor.attributeId = UA_ATTRIBUTEID_EVENTNOTIFIER;
    item.monitoringMode = UA_MONITORINGMODE_REPORTING;
    item.requestedParameters.filter.encoding = UA_EXTENSIONOBJECT_DECODED_NODELETE;
    item.requestedParameters.filter.content.decoded.type =
        &UA_TYPES[UA_TYPES_EVENTFILTER];
    item.requestedParameters.filter.content.decoded.data = &filter;

    UA_CreateMonitoredItemsRequest request;
    UA_CreateMonitoredItemsRequest_init(&request);
    request.subscriptionId = subscriptionId;
    request.timestampsToReturn = UA_TIMESTAMPSTORETURN_SERVER;
    request.itemsToCreateSize = 1;
    request.itemsToCreate = &item;

    UA_CreateMonitoredItemsResponse response;
    UA_CreateMonitoredItemsResponse_init(&response);
    lockServer(server);
    Service_CreateMonitoredItems(server, session, &request, &response);
    unlockServer(server);
    ck_assert_uint_eq(response.responseHeader.serviceResult, UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(response.resultsSize, 1);
    ck_assert_uint_eq(response.results[0].statusCode, UA_STATUSCODE_GOOD);
    UA_CreateMonitoredItemsResponse_clear(&response);

    /* Detach the Subscription by timing out the Session */
    lockServer(server);
    session->validTill = UA_DateTime_nowMonotonic() - UA_DATETIME_SEC;
    UA_Server_cleanupSessions(server, UA_DateTime_nowMonotonic());
    UA_Subscription *sub = getSubscriptionById(server, subscriptionId);
    unlockServer(server);
    session = NULL;
    ck_assert_ptr_ne(sub, NULL);
    ck_assert_ptr_eq(sub->session, NULL);
    UA_MonitoredItem *mon = LIST_FIRST(&sub->monitoredItems);
    ck_assert_ptr_ne(mon, NULL);

    /* Deliver an event to the MonitoredItem and count the allocations */
    UA_NodeId eventId = UA_NODEID_NUMERIC(1, 12345);
    liveAllocations = 0;
    UA_mallocSingleton = countMalloc;
    UA_callocSingleton = countCalloc;
    UA_reallocSingleton = countRealloc;
    UA_freeSingleton = countFree;
    lockServer(server);
    UA_StatusCode res = UA_MonitoredItem_addEvent(server, mon, &eventId);
    unlockServer(server);
    UA_mallocSingleton = malloc;
    UA_callocSingleton = calloc;
    UA_reallocSingleton = realloc;
    UA_freeSingleton = free;

    ck_assert_uint_eq(res, UA_STATUSCODE_GOOD);
    ck_assert_int_eq(liveAllocations, 0);
}
END_TEST
#endif

static UA_StatusCode
createSubscriptionFor(UA_Session *s, UA_Double publishingInterval,
                      UA_UInt32 lifetimeCount, UA_UInt32 *id) {
    UA_CreateSubscriptionRequest request;
    UA_CreateSubscriptionRequest_init(&request);
    request.publishingEnabled = true;
    request.requestedPublishingInterval = publishingInterval;
    request.requestedLifetimeCount = lifetimeCount;
    request.requestedMaxKeepAliveCount = 10;

    UA_CreateSubscriptionResponse response;
    UA_CreateSubscriptionResponse_init(&response);
    lockServer(server);
    Service_CreateSubscription(server, s, &request, &response);
    unlockServer(server);
    UA_StatusCode res = response.responseHeader.serviceResult;
    if(id)
        *id = response.subscriptionId;
    UA_CreateSubscriptionResponse_clear(&response);
    return res;
}

static UA_StatusCode
createMonitoredItemFor(UA_Session *s, UA_UInt32 subId) {
    UA_MonitoredItemCreateRequest item;
    UA_MonitoredItemCreateRequest_init(&item);
    item.itemToMonitor.nodeId = UA_NODEID_NUMERIC(0, UA_NS0ID_SERVER);
    item.itemToMonitor.attributeId = UA_ATTRIBUTEID_BROWSENAME;
    item.monitoringMode = UA_MONITORINGMODE_REPORTING;

    UA_CreateMonitoredItemsRequest request;
    UA_CreateMonitoredItemsRequest_init(&request);
    request.subscriptionId = subId;
    request.timestampsToReturn = UA_TIMESTAMPSTORETURN_SERVER;
    request.itemsToCreateSize = 1;
    request.itemsToCreate = &item;

    UA_CreateMonitoredItemsResponse response;
    UA_CreateMonitoredItemsResponse_init(&response);
    lockServer(server);
    Service_CreateMonitoredItems(server, s, &request, &response);
    unlockServer(server);
    ck_assert_uint_eq(response.responseHeader.serviceResult, UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(response.resultsSize, 1);
    UA_StatusCode res = response.results[0].statusCode;
    UA_CreateMonitoredItemsResponse_clear(&response);
    return res;
}

/* Sessions created with UA_Server_createSession have not been used yet and would
 * be removed by the next session cleanup. */
static void
keepSessionValid(UA_Session *s) {
    lockServer(server);
    s->validTill = UA_INT64_MAX;
    unlockServer(server);
}

/* Let the Session time out. Its Subscriptions are detached. */
static void
timeoutSession(UA_Session *s) {
    lockServer(server);
    s->validTill = UA_DateTime_nowMonotonic() - UA_DATETIME_SEC;
    UA_Server_cleanupSessions(server, UA_DateTime_nowMonotonic());
    unlockServer(server);
}

static UA_Boolean
subscriptionExists(UA_UInt32 id) {
    lockServer(server);
    UA_Subscription *sub = getSubscriptionById(server, id);
    unlockServer(server);
    return (sub != NULL);
}

/* A detached Subscription is not kept for the lifetime negotiated by the Client
 * (here 15000 times one hour). It is removed after the maximum Session timeout. */
START_TEST(Server_detachedSubscription_lifetimeBounded) {
    UA_UInt32 id = 0;
    UA_StatusCode res = createSubscriptionFor(session, 3600.0 * 1000.0, 15000, &id);
    ck_assert_uint_eq(res, UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(createMonitoredItemFor(session, id), UA_STATUSCODE_GOOD);

    timeoutSession(session);
    session = NULL;
    ck_assert(subscriptionExists(id));

    /* The maximum Session timeout is one hour. Allow some publishing cycles. */
    for(size_t i = 0; i < 4 && subscriptionExists(id); i++) {
        UA_fakeSleep(3600 * 1000 + 1);
        UA_Server_run_iterate(server, false);
    }
    ck_assert(!subscriptionExists(id));

    createSession();
} END_TEST

/* A detached Subscription does not block the server-wide Subscription limit.
 * Attached Subscriptions are not affected. */
START_TEST(Server_detachedSubscription_freedAtSubscriptionLimit) {
    UA_ServerConfig *cfg = UA_Server_getConfig(server);
    cfg->maxSubscriptions = 1;

    UA_Session *sessionA = session;
    UA_UInt32 idA = 0;
    ck_assert_uint_eq(createSubscriptionFor(sessionA, 100.0, 15000, &idA),
                      UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(createMonitoredItemFor(sessionA, idA), UA_STATUSCODE_GOOD);

    createSession();
    UA_Session *sessionB = session;
    ck_assert_ptr_ne(sessionA, sessionB);
    keepSessionValid(sessionB);

    /* The Subscription of Session A is attached. The limit is enforced. */
    UA_UInt32 idB = 0;
    ck_assert_uint_eq(createSubscriptionFor(sessionB, 100.0, 15000, &idB),
                      UA_STATUSCODE_BADTOOMANYSUBSCRIPTIONS);
    ck_assert(subscriptionExists(idA));

    /* The Subscription of Session A is detached. Its capacity is reused. */
    timeoutSession(sessionA);
    ck_assert(subscriptionExists(idA));
    ck_assert_uint_eq(createSubscriptionFor(sessionB, 100.0, 15000, &idB),
                      UA_STATUSCODE_GOOD);
    ck_assert(!subscriptionExists(idA));
    ck_assert(subscriptionExists(idB));
} END_TEST

/* A detached Subscription does not block the server-wide MonitoredItem limit */
START_TEST(Server_detachedSubscription_freedAtMonitoredItemLimit) {
    UA_ServerConfig *cfg = UA_Server_getConfig(server);
    cfg->maxMonitoredItems = 1;

    UA_Session *sessionA = session;
    UA_UInt32 idA = 0;
    ck_assert_uint_eq(createSubscriptionFor(sessionA, 100.0, 15000, &idA),
                      UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(createMonitoredItemFor(sessionA, idA), UA_STATUSCODE_GOOD);

    createSession();
    UA_Session *sessionB = session;
    keepSessionValid(sessionB);
    UA_UInt32 idB = 0;
    ck_assert_uint_eq(createSubscriptionFor(sessionB, 100.0, 15000, &idB),
                      UA_STATUSCODE_GOOD);

    /* The MonitoredItem of Session A is attached. The limit is enforced. */
    ck_assert_uint_eq(createMonitoredItemFor(sessionB, idB),
                      UA_STATUSCODE_BADTOOMANYMONITOREDITEMS);
    ck_assert(subscriptionExists(idA));

    /* The Subscription of Session A is detached. Its capacity is reused. */
    timeoutSession(sessionA);
    ck_assert(subscriptionExists(idA));
    ck_assert_uint_eq(createMonitoredItemFor(sessionB, idB), UA_STATUSCODE_GOOD);
    ck_assert(!subscriptionExists(idA));
    ck_assert(subscriptionExists(idB));
} END_TEST

START_TEST(Server_dataSourceSamplingIntervalZero) {
    /* Create a subscription */
    UA_CreateSubscriptionRequest subRequest;
    UA_CreateSubscriptionRequest_init(&subRequest);
    subRequest.publishingEnabled = UA_TRUE;
    subRequest.requestedPublishingInterval = defaultRequestedPublishingInterval;

    UA_CreateSubscriptionResponse subResponse;
    UA_CreateSubscriptionResponse_init(&subResponse);

    lockServer(server);
    Service_CreateSubscription(server, session, &subRequest, &subResponse);
    unlockServer(server);
    ck_assert_uint_eq(subResponse.responseHeader.serviceResult, UA_STATUSCODE_GOOD);
    UA_UInt32 localSubId = subResponse.subscriptionId;
    UA_Double publishingInterval = subResponse.revisedPublishingInterval;
    UA_CreateSubscriptionResponse_clear(&subResponse);

    /* Create a MonitoredItem on Server/ServerStatus/CurrentTime (i=2258)
     * with SamplingInterval=0 */
    UA_CreateMonitoredItemsRequest mrequest;
    UA_CreateMonitoredItemsRequest_init(&mrequest);
    mrequest.subscriptionId = localSubId;
    mrequest.timestampsToReturn = UA_TIMESTAMPSTORETURN_BOTH;

    UA_MonitoredItemCreateRequest item;
    UA_MonitoredItemCreateRequest_init(&item);
    UA_ReadValueId rvi;
    UA_ReadValueId_init(&rvi);
    rvi.nodeId = UA_NODEID_NUMERIC(0, UA_NS0ID_SERVER_SERVERSTATUS_CURRENTTIME);
    rvi.attributeId = UA_ATTRIBUTEID_VALUE;
    item.itemToMonitor = rvi;
    item.monitoringMode = UA_MONITORINGMODE_REPORTING;
    UA_MonitoringParameters params;
    UA_MonitoringParameters_init(&params);
    params.samplingInterval = 0.0; /* key: SamplingInterval=0 on a DataSource node */
    params.queueSize = 10;
    params.discardOldest = UA_TRUE;
    item.requestedParameters = params;
    mrequest.itemsToCreateSize = 1;
    mrequest.itemsToCreate = &item;

    UA_CreateMonitoredItemsResponse mresponse;
    UA_CreateMonitoredItemsResponse_init(&mresponse);

    lockServer(server);
    Service_CreateMonitoredItems(server, session, &mrequest, &mresponse);
    unlockServer(server);
    ck_assert_uint_eq(mresponse.responseHeader.serviceResult, UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(mresponse.resultsSize, 1);
    ck_assert_uint_eq(mresponse.results[0].statusCode, UA_STATUSCODE_GOOD);
    UA_UInt32 localMonId = mresponse.results[0].monitoredItemId;
    ck_assert_uint_gt(localMonId, 0);
    /* The server may revise the sampling interval (e.g. to the publishing
     * interval). Accept any non-negative value; the important structural
     * assertion is that the item uses PUBLISH sampling, not EVENT sampling. */
    ck_assert(mresponse.results[0].revisedSamplingInterval >= 0.0);

    UA_MonitoredItemCreateRequest_clear(&item);
    UA_CreateMonitoredItemsResponse_clear(&mresponse);

    /* Locate the MonitoredItem and verify it is registered with PUBLISH sampling,
     * not EVENT (backpointer) sampling. This is the structural assertion for the
     * fix: a DataSource node with SamplingInterval=0 must land in
     * sub->samplingMonitoredItems, not in the node's monitoredItems backpointer
     * list. */
    UA_Subscription *sub = NULL;
    TAILQ_FOREACH(sub, &session->subscriptions, sessionListEntry) {
        if(sub->subscriptionId == localSubId)
            break;
    }
    ck_assert_ptr_ne(sub, NULL);

    UA_MonitoredItem *mon = NULL;
    UA_MonitoredItem *tmpMon;
    LIST_FOREACH(tmpMon, &sub->samplingMonitoredItems, sampling.subscriptionSampling) {
        if(tmpMon->monitoredItemId == localMonId) {
            mon = tmpMon;
            break;
        }
    }
    ck_assert_ptr_ne(mon, NULL);
    ck_assert_uint_eq(mon->samplingType, UA_MONITOREDITEMSAMPLINGTYPE_PUBLISH);

    /* First publish cycle: capture the initial CurrentTime value */
    UA_fakeSleep((UA_UInt32)publishingInterval + 1);
    UA_Server_run_iterate(server, false);
    ck_assert_uint_ge(mon->queueSize, 1);

    UA_Notification *notification = TAILQ_LAST(&mon->queue, NotificationQueue);
    ck_assert_ptr_ne(notification, NULL);
    ck_assert(notification->data.dataChange.value.hasValue);
    ck_assert(notification->data.dataChange.value.value.type == &UA_TYPES[UA_TYPES_DATETIME]);
    UA_DateTime t1 = *(UA_DateTime*)notification->data.dataChange.value.value.data;
    UA_UInt32 queueBefore = mon->queueSize;

    /* Advance the test clock and trigger a second publish cycle.
     * readCurrentTime() returns UA_DateTime_now(), which is controlled by
     * UA_fakeSleep, so the value in the second cycle will differ from t1 and
     * a new DataChangeNotification must be enqueued. */
    UA_fakeSleep((UA_UInt32)publishingInterval + 1);
    UA_Server_run_iterate(server, false);

    ck_assert_uint_gt(mon->queueSize, queueBefore);
    notification = TAILQ_LAST(&mon->queue, NotificationQueue);
    ck_assert_ptr_ne(notification, NULL);
    ck_assert(notification->data.dataChange.value.hasValue);
    UA_DateTime t2 = *(UA_DateTime*)notification->data.dataChange.value.value.data;
    ck_assert(t2 > t1);

    /* Cleanup */
    UA_DeleteSubscriptionsRequest delRequest;
    UA_DeleteSubscriptionsRequest_init(&delRequest);
    delRequest.subscriptionIdsSize = 1;
    delRequest.subscriptionIds = &localSubId;

    UA_DeleteSubscriptionsResponse delResponse;
    UA_DeleteSubscriptionsResponse_init(&delResponse);

    lockServer(server);
    Service_DeleteSubscriptions(server, session, &delRequest, &delResponse);
    unlockServer(server);
    ck_assert_uint_eq(delResponse.responseHeader.serviceResult, UA_STATUSCODE_GOOD);
    UA_DeleteSubscriptionsResponse_clear(&delResponse);
}
END_TEST

#endif /* UA_ENABLE_SUBSCRIPTIONS */

static Suite* testSuite_Client(void) {
    Suite *s = suite_create("Server Subscription");
    TCase *tc_server = tcase_create("Server Subscription Basic");
    tcase_add_checked_fixture(tc_server, setup, teardown);
#ifdef UA_ENABLE_SUBSCRIPTIONS
    tcase_add_test(tc_server, Server_createSubscription);
    tcase_add_test(tc_server, Server_modifySubscription);
    tcase_add_test(tc_server, Server_setPublishingMode);
    tcase_add_test(tc_server, Server_negativeSamplingInterval);
    tcase_add_test(tc_server, Server_nanModifiedSamplingInterval);
    tcase_add_test(tc_server, Server_createMonitoredItems);
    tcase_add_test(tc_server, Server_modifyMonitoredItems);
    tcase_add_test(tc_server, Server_overflow);
    tcase_add_test(tc_server, Server_setMonitoringMode);
    tcase_add_test(tc_server, Server_deleteMonitoredItems);
    tcase_add_test(tc_server, Server_republish);
    tcase_add_test(tc_server, Server_republish_invalid);
    tcase_add_test(tc_server, Server_deleteSubscription);
    tcase_add_test(tc_server, Server_publishCallback);
    tcase_add_test(tc_server, Server_lifeTimeCount);
    tcase_add_test(tc_server, Server_invalidPublishingInterval);
    tcase_add_test(tc_server, Server_transferSubscriptionDiagnostics);
#ifdef UA_ENABLE_DIAGNOSTICS
    tcase_add_test(tc_server,
                   Server_diagnosticsRejectLongBrowseNames);
#endif
    tcase_add_test(tc_server, Server_transferSubscription_anonymous);
    tcase_add_test(tc_server, Server_subscriptionSurvivesSessionTimeoutButIsNotTransferable);
    tcase_add_test(tc_server, Server_subscriptionRecoverableWithOverride);
    tcase_add_test(tc_server, Server_detachedSubscription_lifetimeBounded);
    tcase_add_test(tc_server, Server_detachedSubscription_freedAtSubscriptionLimit);
    tcase_add_test(tc_server, Server_detachedSubscription_freedAtMonitoredItemLimit);
    tcase_add_test(tc_server, Server_dataSourceSamplingIntervalZero);
#if defined(UA_ENABLE_SUBSCRIPTIONS_EVENTS) && defined(UA_ENABLE_MALLOC_SINGLETON)
    tcase_add_test(tc_server, Server_eventMonitoredItemOfDetachedSubscriptionDoesNotLeak);
#endif
#endif /* UA_ENABLE_SUBSCRIPTIONS */
    suite_add_tcase(s, tc_server);

    return s;
}

int main(void) {
    Suite *s = testSuite_Client();
    SRunner *sr = srunner_create(s);
    srunner_set_fork_status(sr, CK_NOFORK);
    srunner_run_all(sr,CK_NORMAL);
    int number_failed = srunner_ntests_failed(sr);
    srunner_free(sr);
    return (number_failed == 0) ? EXIT_SUCCESS : EXIT_FAILURE;
}
