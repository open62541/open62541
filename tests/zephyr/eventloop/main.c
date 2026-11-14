#include <zephyr/kernel.h>
#include <zephyr/ztest.h>
#include <open62541/plugin/eventloop.h>
#include <open62541/plugin/log_stdout.h>

/* Queue two wakeups from inside run(), before it enters select(). */
static void
cancelTwice(void *application, void *context) {
    UA_EventLoop *el = (UA_EventLoop *)application;
    el->cancel(el);
    el->cancel(el);
}

ZTEST(eventloop, test_wakeup_is_consumed) {
    UA_EventLoop *el = UA_EventLoop_new_Zephyr(UA_Log_Stdout);
    zassert_not_null(el);
    zassert_equal(el->start(el), UA_STATUSCODE_GOOD);

    UA_DelayedCallback dc = {0};
    dc.callback = cancelTwice;
    dc.application = el;
    el->addDelayedCallback(el, &dc);

    int64_t start = k_uptime_get();
    zassert_equal(el->run(el, 1000), UA_STATUSCODE_GOOD);
    zassert_true(k_uptime_get() - start < 500);

    /* No descriptors are active. A stale eventfd counter would return at once. */
    start = k_uptime_get();
    zassert_equal(el->run(el, 100), UA_STATUSCODE_GOOD);
    zassert_true(k_uptime_get() - start >= 90);

    el->stop(el);
    zassert_equal(el->free(el), UA_STATUSCODE_GOOD);
}

#if UA_MULTITHREADING >= 100
static K_THREAD_STACK_DEFINE(lockStack, 2048);
static struct k_thread lockThread;
static struct k_sem lockAcquired;

static void
acquireLock(void *lock, void *unused1, void *unused2) {
    UA_LOCK((UA_Lock*)lock);
    UA_LOCK_ASSERT((UA_Lock*)lock);
    k_sem_give(&lockAcquired);
    UA_UNLOCK((UA_Lock*)lock);
}

ZTEST(eventloop, test_recursive_lock_excludes_other_threads) {
    UA_Lock lock;
    UA_LOCK_INIT(&lock);
    k_sem_init(&lockAcquired, 0, 1);
    UA_LOCK(&lock);
    UA_LOCK(&lock);
    UA_LOCK_ASSERT(&lock);
    k_thread_create(&lockThread, lockStack, K_THREAD_STACK_SIZEOF(lockStack),
                    acquireLock, &lock, NULL, NULL, K_PRIO_PREEMPT(0), 0, K_NO_WAIT);
    zassert_equal(k_sem_take(&lockAcquired, K_MSEC(20)), -EAGAIN);
    UA_UNLOCK(&lock);
    zassert_equal(k_sem_take(&lockAcquired, K_MSEC(20)), -EAGAIN);
    UA_UNLOCK(&lock);
    zassert_equal(k_sem_take(&lockAcquired, K_SECONDS(1)), 0);
    zassert_equal(k_thread_join(&lockThread, K_SECONDS(1)), 0);
    UA_LOCK_DESTROY(&lock);
}
#endif

ZTEST_SUITE(eventloop, NULL, NULL, NULL, NULL, NULL);
