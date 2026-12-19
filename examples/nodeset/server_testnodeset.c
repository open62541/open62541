/* This work is licensed under a Creative Commons CCZero 1.0 Universal License.
 * See http://creativecommons.org/publicdomain/zero/1.0/ for more information.
 */

#include <open62541/plugin/log_stdout.h>
#include <open62541/server.h>
#include <open62541/server_config_default.h>

#include "open62541/namespace_testnodeset_generated.h"

#include <signal.h>
#include <stdlib.h>
#include <stdio.h>

static volatile UA_Boolean running = true;

static void stopHandler(int sign) {
    (void)sign;
    running = false;
}

int main(int argc, char **argv)
{
    signal(SIGINT, stopHandler);
    signal(SIGTERM, stopHandler);

    UA_Server *server = UA_Server_new();
    if(!server)
        return EXIT_FAILURE;

    UA_StatusCode retval;
    /* create nodes from nodeset */
    if(namespace_testnodeset_generated(server, true) != UA_STATUSCODE_GOOD) {
        UA_LOG_ERROR(UA_Log_Stdout, UA_LOGCATEGORY_SERVER,
                     "Could not add the example nodeset. "
                     "Check previous output for any error.");
        retval = UA_STATUSCODE_BADUNEXPECTEDERROR;
    } else {
        UA_Variant out;
        UA_Variant_init(&out);
        /* The generated loader copies the types into the server and remaps
         * their namespace indexes. Look up the registered Point descriptor. */
        UA_UInt16 nsIdx = 0;
        retval = UA_Server_getNamespaceByName(server,
                                              UA_STRING("http://yourorganisation.org/test/"),
                                              &nsIdx);
        UA_NodeId typeId = UA_TYPES_TESTNODESET[UA_TYPES_TESTNODESET_POINT].typeId;
        typeId.namespaceIndex = nsIdx;
        const UA_DataType *pointType = UA_Server_findDataType(server, &typeId);
        if(retval == UA_STATUSCODE_GOOD)
            retval = UA_Server_readValue(server, UA_NODEID_NUMERIC(nsIdx, 10002), &out);
        if(retval == UA_STATUSCODE_GOOD && pointType &&
           UA_Variant_hasScalarType(&out, pointType)) {
            UA_Point *p = (UA_Point *)out.data;
            printf("point 2d x: %f y: %f \n", p->x, p->y);
            retval = UA_Server_run(server, &running);
        } else {
            UA_LOG_ERROR(UA_Log_Stdout, UA_LOGCATEGORY_SERVER,
                         "Could not read the point value");
            if(retval == UA_STATUSCODE_GOOD)
                retval = UA_STATUSCODE_BADTYPEMISMATCH;
        }
        UA_Variant_clear(&out);
    }

    UA_Server_delete(server);
    return retval == UA_STATUSCODE_GOOD ? EXIT_SUCCESS : EXIT_FAILURE;
}
