/* This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/.
 *
 *    Copyright 2017-2020 (c) Fraunhofer IOSB (Author: Julius Pfrommer)
 *    Copyright 2017 (c) Stefan Profanter, fortiss GmbH
 *    Copyright 2018 (c) Ari Breitkreuz, fortiss GmbH
 *    Copyright 2018 (c) Thomas Stalder, Blue Time Concept SA
 *    Copyright 2018 (c) Fabian Arndt, Root-Core
 */

#include "ua_server_internal.h"
#include "ua_subscription.h"

#ifdef UA_ENABLE_SUBSCRIPTIONS /* conditional compilation */

void
markSemanticsChanged(UA_Server *server, const UA_NodeId *affected) {
    UA_LOCK_ASSERT(&server->serviceMutex);

    const UA_Node *node = UA_NODESTORE_GET(server, affected);
    if(!node)
        return;

    if(node->head.nodeClass != UA_NODECLASS_VARIABLE &&
       node->head.nodeClass != UA_NODECLASS_VARIABLETYPE) {
        UA_NODESTORE_RELEASE(server, node);
        return;
    }

    UA_MonitoredItem *mon = node->head.monitoredItems;
    for(; mon != NULL; mon = mon->nodeListNext) {
        if(mon->itemToMonitor.attributeId != UA_ATTRIBUTEID_VALUE)
            continue;
        mon->semanticsChangedPending = true;
        if(mon->samplingType == UA_MONITOREDITEMSAMPLINGTYPE_EVENT)
            UA_MonitoredItem_sample(server, mon);
    }

    UA_NODESTORE_RELEASE(server, node);
}

static UA_Boolean
detectVariantDeadband(const UA_Variant *value, const UA_Variant *oldValue,
                      const UA_Double deadbandValue) {
    /* Be careful to avoid a NULL access. We could have the value a scalar and
     * oldValue an empty array. Both define a type and arrayLength == 0. */
    if(value->arrayLength != oldValue->arrayLength)
        return true;
    if(value->type != oldValue->type)
        return true;
    if(UA_Variant_isScalar(value) != UA_Variant_isScalar(oldValue))
        return true;

    /* Part 4, 7.22.2: a reshape can leave all elements unchanged.
     * A single implicit dimension is already covered by arrayLength. */
    if(value->arrayDimensionsSize > 1 || oldValue->arrayDimensionsSize > 1) {
        if(value->arrayDimensionsSize != oldValue->arrayDimensionsSize)
            return true;
        for(size_t i = 0; i < value->arrayDimensionsSize; ++i) {
            if(value->arrayDimensions[i] != oldValue->arrayDimensions[i])
                return true;
        }
    }

    /* Treat scalars as an array of length 1 and iterate */
    size_t length = 1;
    if(!UA_Variant_isScalar(value))
        length = value->arrayLength;

    uintptr_t data = (uintptr_t)value->data;
    uintptr_t oldData = (uintptr_t)oldValue->data;
    UA_UInt32 memSize = value->type->memSize;
    for(size_t i = 0; i < length; ++i) {
        /* Report entry into and recovery from NaN, but suppress repeated NaNs
         * (Part 4, Table 130). UA_order considers two NaN as equal. The
         * difference is NaN if only one of the values is. Then the negated
         * comparison is true. Equal infinities, whose difference is also NaN,
         * are suppressed beforehand. */
        UA_Double difference;
        if(UA_order((const void*)data, (const void*)oldData,
                    value->type) != UA_ORDER_EQ &&
           UA_numericDifference((const void*)data, (const void*)oldData,
                                value->type, &difference) &&
           !(difference <= deadbandValue))
            return true;
        data += memSize;
        oldData += memSize;
    }
    return false;
}

static UA_Boolean
detectValueChange(UA_Server *server, UA_MonitoredItem *mon, const UA_DataValue *dv) {
    UA_LOCK_ASSERT(&server->serviceMutex);

    /* Status changes are always reported */
    if(dv->hasStatus != mon->lastValue.hasStatus ||
       dv->status != mon->lastValue.status) {
        return true;
    }

    /* Default trigger is Status + Value */
    UA_DataChangeTrigger trigger = UA_DATACHANGETRIGGER_STATUSVALUE;

    /* Use the configured trigger */
    const UA_DataChangeFilter *dcf = NULL;
    const UA_ExtensionObject *filter = &mon->parameters.filter;
    if(filter->content.decoded.type == &UA_TYPES[UA_TYPES_DATACHANGEFILTER]) {
        dcf = (UA_DataChangeFilter*)filter->content.decoded.data;
        trigger = dcf->trigger;
    }

    /* The status was already tested above */
    if(trigger == UA_DATACHANGETRIGGER_STATUS)
        return false;

    /* Unknown triggers are rejected on create/modify. Be defensive for
     * internally constructed items and use the default reporting behaviour. */
    if(trigger != UA_DATACHANGETRIGGER_STATUSVALUE &&
       trigger != UA_DATACHANGETRIGGER_STATUSVALUETIMESTAMP)
        trigger = UA_DATACHANGETRIGGER_STATUSVALUE;

    /* Can we compare values? */
    if(dv->hasValue != mon->lastValue.hasValue)
       return true;

    /* Test absolute deadband */
    if(dcf && dcf->deadbandType == UA_DEADBANDTYPE_ABSOLUTE &&
       dv->value.type != NULL && UA_DataType_isNumeric(dv->value.type))
        return detectVariantDeadband(&dv->value, &mon->lastValue.value,
                                     dcf->deadbandValue);

    /* Compare the source timestamp if the trigger requires that */
    if(trigger == UA_DATACHANGETRIGGER_STATUSVALUETIMESTAMP) {
        if(dv->hasSourceTimestamp != mon->lastValue.hasSourceTimestamp)
            return true;
        if(dv->hasSourceTimestamp &&
           dv->sourceTimestamp != mon->lastValue.sourceTimestamp)
            return true;
    }

    /* Has the value changed? */
    return !UA_equal(&dv->value, &mon->lastValue.value,
                     &UA_TYPES[UA_TYPES_VARIANT]);
}

UA_StatusCode
UA_MonitoredItem_createDataChangeNotification(UA_Server *server, UA_MonitoredItem *mon,
                                              const UA_DataValue *dv) {
    if(UA_MonitoredItem_isDeleting(mon))
        return UA_STATUSCODE_BADMONITOREDITEMIDINVALID;

    /* Copy the value */
    UA_DataValue valueCopy;
    UA_StatusCode retval = UA_DataValue_copy(dv, &valueCopy);
    if(retval != UA_STATUSCODE_GOOD)
        return retval;

    /* SemanticsChanged is a one-shot notification bit. Keep it out of
     * lastValue so it neither affects filtering nor causes a second status
     * change when the bit disappears. */
    if(mon->semanticsChangedPending) {
        valueCopy.hasStatus = true;
        valueCopy.status |= UA_STATUSCODE_SEMANTICSCHANGED;
    }

    /* Allocate a new notification */
    UA_Notification *n = UA_Notification_new();
    if(!n) {
        UA_DataValue_clear(&valueCopy);
        return UA_STATUSCODE_BADOUTOFMEMORY;
    }

    /* Prepare and enqueue the notification */
    n->mon = mon;
    n->data.dataChange.value = valueCopy;
    n->data.dataChange.clientHandle = mon->parameters.clientHandle;
    UA_Notification_enqueueAndTrigger(server, n);
    mon->semanticsChangedPending = false;
    return UA_STATUSCODE_GOOD;
}

void
UA_MonitoredItem_processSampledValue(UA_Server *server, UA_MonitoredItem *mon,
                                     UA_DataValue *value) {
    UA_assert(mon->itemToMonitor.attributeId != UA_ATTRIBUTEID_EVENTNOTIFIER);
    UA_LOCK_ASSERT(&server->serviceMutex);

    /* Application-backed reads can reenter and delete the MonitoredItem. */
    if(UA_MonitoredItem_isDeleting(mon)) {
        UA_DataValue_clear(value);
        return;
    }

    /* Has the value changed (with the filters applied)? */
    UA_Boolean changed = mon->semanticsChangedPending ||
        detectValueChange(server, mon, value);
    if(!changed) {
        UA_LOG_DEBUG_SUBSCRIPTION(server->config.logging, mon->subscription,
                                  "MonitoredItem %" PRIi32 " | "
                                  "The value has not changed", mon->monitoredItemId);
        UA_DataValue_clear(value);
        return;
    }

    /* Prepare a notification and enqueue it */
    UA_StatusCode res =
        UA_MonitoredItem_createDataChangeNotification(server, mon, value);
    if(res != UA_STATUSCODE_GOOD) {
        UA_LOG_WARNING_SUBSCRIPTION(server->config.logging, mon->subscription,
                                    "MonitoredItem %" PRIi32 " | "
                                    "Processing the sample returned the statuscode %s",
                                    mon->monitoredItemId, UA_StatusCode_name(res));
        UA_DataValue_clear(value);
        return;
    }

    /* Move/store the value for filter comparison and TransferSubscription */
    UA_DataValue_clear(&mon->lastValue);
    mon->lastValue = *value;
}

/* We know the result is a deep-copy. So we can abuse the const result-pointer
 * and take ownership of the value. */
static void
processMonitoredItemAsyncRead(UA_Server *server,
                              void *asyncOpContext /* UA_MonitoredItem */,
                              const UA_DataValue *result) {
    UA_LOCK_ASSERT(&server->serviceMutex);

    UA_MonitoredItem *mon = (UA_MonitoredItem*)asyncOpContext;

    /* Ignore controlled-shutdown results */
    UA_DataValue *mut_result = (UA_DataValue*)(uintptr_t)result;
    if(mut_result->status == UA_STATUSCODE_BADREQUESTCANCELLEDBYREQUEST ||
       mut_result->status == UA_STATUSCODE_BADSHUTDOWN)
        goto release; /* Controlled shut-down */

    /* Process the sample and transfer ownership of its value */
    UA_MonitoredItem_processSampledValue(server, mon, mut_result);
    UA_DataValue_init(mut_result);
release:
    UA_MonitoredItem_release(server, mon);
}

void
UA_MonitoredItem_sampleWithNode(UA_Server *server, UA_MonitoredItem *mon, const UA_Node *node) {
    UA_LOCK_ASSERT(&server->serviceMutex);
    UA_assert(mon->itemToMonitor.attributeId != UA_ATTRIBUTEID_EVENTNOTIFIER);

    /* Sampling starts and stops with the server. */
    if(server->state != UA_LIFECYCLESTATE_STARTED || UA_MonitoredItem_isDeleting(mon))
        return;

    UA_Subscription *sub = mon->subscription;
    UA_LOG_DEBUG_SUBSCRIPTION(server->config.logging, sub, "MonitoredItem %" PRIi32
                              " | Sample callback called", mon->monitoredItemId);

    /* A detached subscription has a NULL session. Local items use admin. */
    UA_StatusCode res = pushSession(server, sub->session);
    if(res != UA_STATUSCODE_GOOD)
        return;

    UA_DataValue dv;
    UA_DataValue_init(&dv);
    if(node) {
        /* The writer already retained the item and borrowed the node. */
        readNoAsyncWithNode(server, node, mon->timestampsToReturn, &mon->itemToMonitor, &dv);
        UA_MonitoredItem_processSampledValue(server, mon, &dv);
    } else {
        /* The result callback releases this reference, including for a
         * synchronous completion. Rejected reads have no result callback. */
        mon->outstandingAsyncReads++;
        res = UA_STATUSCODE_BADTOOMANYOPERATIONS;
        if(mon->outstandingAsyncReads <= UA_MONITOREDITEM_ASYNC_MAX)
            res = read_async(server, &mon->itemToMonitor, mon->timestampsToReturn,
                             processMonitoredItemAsyncRead, mon, 0);
        if(res != UA_STATUSCODE_GOOD) {
            dv.hasStatus = true;
            dv.status = res;
            UA_MonitoredItem_processSampledValue(server, mon, &dv);
            UA_MonitoredItem_release(server, mon);
        }
    }
    popSession(server);
}

#endif /* UA_ENABLE_SUBSCRIPTIONS */
