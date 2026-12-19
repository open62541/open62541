/* This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/. */

#ifndef TESTING_ECC_RENEWAL_H_
#define TESTING_ECC_RENEWAL_H_

#include <open62541/server.h>
#include "client/ua_client_internal.h"
#include "check.h"

/* Drive both peers with the server thread paused. A single nonblocking
 * iteration can return before the expected response is available. */
static void
awaitRenewal(UA_Server *server, UA_Client *client, UA_UInt32 previousToken) {
    for(unsigned i = 0; i < 1000 &&
        client->channel.securityToken.tokenId == previousToken; i++) {
        UA_Server_run_iterate(server, false);
        ck_assert_uint_eq(UA_Client_run_iterate(client, 1), UA_STATUSCODE_GOOD);
    }
    ck_assert_uint_ne(client->channel.securityToken.tokenId, previousToken);
}

static void
awaitReadResponse(UA_Server *server, UA_Client *client, const UA_Boolean *done) {
    for(unsigned i = 0; i < 1000 && !*done; i++) {
        UA_Server_run_iterate(server, false);
        ck_assert_uint_eq(UA_Client_run_iterate(client, 1), UA_STATUSCODE_GOOD);
    }
    ck_assert(*done);
}

#endif
