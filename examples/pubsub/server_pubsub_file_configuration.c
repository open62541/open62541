/* This work is licensed under a Creative Commons CCZero 1.0 Universal License.
 * See http://creativecommons.org/publicdomain/zero/1.0/ for more information. */

/* Load a PubSub configuration from a binary file and optionally save the live
 * configuration to a new file when the server stops:
 *
 *   server_pubsub_file_configuration [input.bin [new-output.bin]]
 *
 * The enabled flags in the file decide what is started. The file contains a flag
 * for every component and one for PubSub as a whole. If the latter is not set,
 * no component starts. A client can enable PubSub and the components later.
 * Without an input file, the server can be configured through the information
 * model. If available, the PubSubConfiguration object gives clients access to the
 * whole configuration. This example does not restrict it to authorized users. */

#include <open62541/driver/pubsub_configuration.h>
#include <open62541/server.h>
#include <open62541/server_pubsub.h>

#include <stdlib.h>
#include <string.h>

#include "common.h"

static UA_StatusCode
addVariable(UA_Server *server, UA_NodeId parent, char *name,
            const UA_DataType *type, void *value) {
    UA_VariableAttributes attr = UA_VariableAttributes_default;
    attr.displayName = UA_LOCALIZEDTEXT("en-US", name);
    attr.description = attr.displayName;
    attr.dataType = type->typeId;
    attr.accessLevel = UA_ACCESSLEVELMASK_READ | UA_ACCESSLEVELMASK_WRITE;
    UA_Variant_setScalar(&attr.value, value, type);
    return UA_Server_addVariableNode(server, UA_NODEID_STRING(1, name), parent,
                                     UA_NS0ID(ORGANIZES), UA_QUALIFIEDNAME(1, name),
                                     UA_NS0ID(BASEDATAVARIABLETYPE), attr, NULL, NULL);
}

static UA_StatusCode
addVariables(UA_Server *server) {
    UA_NodeId parent = UA_NODEID_STRING(1, "PubSubObject");
    UA_ObjectAttributes attr = UA_ObjectAttributes_default;
    attr.displayName = UA_LOCALIZEDTEXT("en-US", "PubSubVariables");
    UA_StatusCode res = UA_Server_addObjectNode(server, parent, UA_NS0ID(OBJECTSFOLDER),
        UA_NS0ID(ORGANIZES), UA_QUALIFIEDNAME(1, "PubSubVariables"),
        UA_NS0ID(BASEOBJECTTYPE), attr, NULL, NULL);

    UA_Boolean toggle = true;
    UA_Int32 integer = 0, fast = 24;
    UA_DateTime date = UA_DateTime_now() + UA_DateTime_localTimeUtcOffset();
    if(res == UA_STATUSCODE_GOOD)
        res = addVariable(server, parent, "BoolToggle", &UA_TYPES[UA_TYPES_BOOLEAN], &toggle);
    if(res == UA_STATUSCODE_GOOD)
        res = addVariable(server, parent, "Int32", &UA_TYPES[UA_TYPES_INT32], &integer);
    if(res == UA_STATUSCODE_GOOD)
        res = addVariable(server, parent, "Int32Fast", &UA_TYPES[UA_TYPES_INT32], &fast);
    if(res == UA_STATUSCODE_GOOD)
        res = addVariable(server, parent, "DateTime", &UA_TYPES[UA_TYPES_DATETIME], &date);
    return res;
}

typedef struct {
    UA_Boolean anyEnabled; /* Does the input file start any component? */
    FILE *output;
    UA_ByteString snapshot;
    UA_StatusCode snapshotStatus;
} Context;

static void
onStateChange(UA_Server *server, const UA_NodeId id,
              UA_PubSubState state, UA_StatusCode status) {
    if(state != UA_PUBSUBSTATE_DISABLED)
        ((Context*)UA_Server_getConfig(server)->context)->anyEnabled = true;
}

/* Capture live changes before shutdown stops the PubSub driver. Write the
 * snapshot only after the server has shut down successfully. */
static void
onLifecycle(UA_Server *server, UA_ApplicationNotificationType type,
            const UA_KeyValueMap payload) {
    if(type == UA_APPLICATIONNOTIFICATIONTYPE_LIFECYCLE_STARTED) {
        puts("Server started. Press Ctrl-C to stop.");
        fflush(stdout);
    } else if(type == UA_APPLICATIONNOTIFICATIONTYPE_LIFECYCLE_STOPPING) {
        Context *ctx = (Context*)UA_Server_getConfig(server)->context;
        if(ctx->output)
            ctx->snapshotStatus =
                UA_Server_writePubSubConfigurationToByteString(server, &ctx->snapshot);
    }
}

/* Close the output file. Remove it if there is no complete configuration. */
static UA_StatusCode
saveSnapshot(Context *ctx, const char *path, UA_StatusCode res) {
    if(res == UA_STATUSCODE_GOOD)
        res = ctx->snapshotStatus;
    if(res == UA_STATUSCODE_GOOD &&
       fwrite(ctx->snapshot.data, 1, ctx->snapshot.length, ctx->output) != ctx->snapshot.length)
        res = UA_STATUSCODE_BADINTERNALERROR;
    if(fclose(ctx->output) != 0 && res == UA_STATUSCODE_GOOD)
        res = UA_STATUSCODE_BADINTERNALERROR;
    if(res != UA_STATUSCODE_GOOD) {
        fprintf(stderr, "Cannot save %s (%s)\n", path, UA_StatusCode_name(res));
        remove(path);
    }
    return res;
}

int main(int argc, char **argv) {
    if(argc > 3) {
        fprintf(stderr, "Usage: %s [input.bin [new-output.bin]]\n", argv[0]);
        return EXIT_FAILURE;
    }

    UA_Server *server = UA_Server_new();
    if(!server)
        return EXIT_FAILURE;
    Context ctx = {false, NULL, UA_BYTESTRING_NULL, UA_STATUSCODE_BADINVALIDSTATE};
    UA_ServerConfig *config = UA_Server_getConfig(server);
    config->lifecycleNotificationCallback = onLifecycle;
    config->pubSubConfig.stateChangeCallback = onStateChange;
    config->context = &ctx;

    UA_StatusCode res = addVariables(server);
#if defined(UA_ENABLE_PUBSUB_INFORMATIONMODEL) && defined(UA_ENABLE_DRIVER_FILE_TRANSFER) && \
    defined(UA_GENERATED_NAMESPACE_ZERO_FULL)
    if(res == UA_STATUSCODE_GOOD)
        res = UA_Server_addDriver(server, UA_PubSubConfigurationDriver_new());
#endif
    if(res == UA_STATUSCODE_GOOD && argc >= 2) {
        UA_ByteString input = loadFile(argv[1]);
        res = input.length ? UA_Server_loadPubSubConfigFromByteString(server, input) :
            UA_STATUSCODE_BADNODATA;
        UA_ByteString_clear(&input);
        if(res != UA_STATUSCODE_GOOD)
            fprintf(stderr, "Cannot load %s (%s)\n", argv[1], UA_StatusCode_name(res));
        else if(!ctx.anyEnabled)
            printf("Nothing is started. PubSub or all components are disabled in %s\n",
                   argv[1]);
    }

    /* Create the output file before the server starts, so that a wrong path does
     * not lose the changes made at runtime. Never overwrite an existing file. */
    if(res == UA_STATUSCODE_GOOD && argc == 3) {
        ctx.output = fopen(argv[2], "wbx");
        if(!ctx.output) {
            fprintf(stderr, "Cannot create %s (%s)\n", argv[2], strerror(errno));
            res = UA_STATUSCODE_BADINTERNALERROR;
        }
    }

    if(res == UA_STATUSCODE_GOOD)
        res = UA_Server_runUntilInterrupt(server);
    UA_StatusCode cleanup = UA_Server_delete(server);
    if(res == UA_STATUSCODE_GOOD)
        res = cleanup;
    if(ctx.output)
        res = saveSnapshot(&ctx, argv[2], res);
    UA_ByteString_clear(&ctx.snapshot);
    return res == UA_STATUSCODE_GOOD ? EXIT_SUCCESS : EXIT_FAILURE;
}
