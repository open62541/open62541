/* This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/. */

#ifndef TEST_HELPERS_H_
#define TEST_HELPERS_H_

#include <open62541/client.h>
#include <open62541/server.h>
#include "testing_clock.h"

_UA_BEGIN_DECLS

UA_Server *
UA_Server_newForUnitTest(void);

UA_Server *
UA_Server_newForUnitTestWithSecurityPolicies(UA_UInt16 portNumber,
                                             const UA_ByteString *certificate,
                                             const UA_ByteString *privateKey,
                                             const UA_ByteString *trustList,
                                             size_t trustListSize,
                                             const UA_ByteString *issuerList,
                                             size_t issuerListSize,
                                             const UA_ByteString *revocationList,
                                             size_t revocationListSize);

#if defined(__linux__) || defined(UA_ARCHITECTURE_WIN32)
UA_Server *
UA_Server_newForUnitTestWithSecurityPolicies_Filestore(UA_UInt16 portNumber,
                                                       const UA_ByteString *certificate,
                                                       const UA_ByteString *privateKey,
                                                       const UA_String storePath);
#endif /* defined(__linux__) || defined(UA_ARCHITECTURE_WIN32) */

UA_Client * UA_Client_newForUnitTest(void);

/* The client uses the EventLoop (and the fake clock) of the server. So a
 * blocking client call also drives the server and no server thread is needed.
 * All processing happens in the calling thread, in a reproducible order.
 *
 * Time only advances with UA_fakeSleep. Use UA_Server_run_iterate or
 * UA_Client_run_iterate (both drive the same EventLoop) to process timers and
 * network events outside of blocking client calls. Note that this drives all
 * clients of the server. Set config->noReconnect for clients that shall not
 * reconnect in the background after their connection was closed.
 *
 * The client has to be deleted before the server is shut down. Blocking client
 * calls must not be made from within a callback of the EventLoop. */
UA_Client * UA_Client_newForUnitTestWithServer(UA_Server *server);

UA_StatusCode
UA_ClientConfig_newForUnitTestWithEncryption(UA_ClientConfig *config,
                                              const UA_ByteString certificate,
                                              const UA_ByteString privateKey);

#ifdef UA_ENABLE_MALLOC_SINGLETON
/* Track the net number of allocations on this thread until the matching stop. */
void startCountingAllocations(void);
long stopCountingAllocations(void);

/* Track the allocations on this thread until the matching stop. Returns how
 * many of them were released while they still contained an added secret. */
void startTrackingSecrets(void);
void addTrackedSecret(const UA_Byte *secret, size_t length);
size_t stopTrackingSecrets(void);
#endif

_UA_END_DECLS

#endif /* TEST_HELPERS_H_ */
