/* This work is licensed under a Creative Commons CCZero 1.0 Universal License.
 * See http://creativecommons.org/publicdomain/zero/1.0/ for more information.
 *
 *    Copyright 2026 (c) o6 Automation GmbH (Author: Bastian Engel)
 */

#include <open62541/plugin/keylog_file.h>
#include <open62541/util.h>

#ifdef UA_ENABLE_KEYLOG

#include "../deps/mp_printf.h"

#include <stdio.h>
#ifdef UA_ARCHITECTURE_POSIX
# include <fcntl.h>
# include <sys/stat.h>
# include <unistd.h>
#endif

/* Larger than the keys and IVs of all SecurityPolicies */
#define UA_KEYLOG_MAXBYTES 64

/* Three lines with a prefix of up to 36 characters and the hex-encoded value */
#define UA_KEYLOG_BUFSIZE 512

static FILE *
openKeyLogFile(const char *path) {
#ifdef UA_ARCHITECTURE_POSIX
    /* The keys must not be readable for other users */
    int fd = open(path, O_WRONLY | O_CREAT | O_APPEND, S_IRUSR | S_IWUSR);
    if(fd < 0)
        return NULL;
    FILE *fp = fdopen(fd, "a");
    if(!fp)
        close(fd);
    return fp;
#else
    return fopen(path, "ab");
#endif
}

static size_t
printKeyLogHex(char *buf, size_t pos, const char *name,
               const UA_KeyLogEntry *entry, const UA_ByteString *value) {
    static const char hexDigits[] = "0123456789abcdef";
    pos += (size_t)mp_snprintf(&buf[pos], UA_KEYLOG_BUFSIZE - pos, "%s_%s_%u_%u: ",
                               entry->fromClient ? "client" : "server", name,
                               (unsigned)entry->channelId, (unsigned)entry->tokenId);
    for(size_t i = 0; i < value->length; i++) {
        buf[pos++] = hexDigits[value->data[i] >> 4];
        buf[pos++] = hexDigits[value->data[i] & 0x0f];
    }
    buf[pos++] = '\n';
    return pos;
}

static void
UA_KeyLog_file_log(void *context, const UA_KeyLogEntry *entry) {
    if(entry->iv.length > UA_KEYLOG_MAXBYTES ||
       entry->encryptingKey.length > UA_KEYLOG_MAXBYTES)
        return;

    /* Write the entry at once. So several servers and clients can append to the
     * same file. */
    char buf[UA_KEYLOG_BUFSIZE];
    size_t pos = printKeyLogHex(buf, 0, "iv", entry, &entry->iv);
    pos = printKeyLogHex(buf, pos, "key", entry, &entry->encryptingKey);
    pos += (size_t)mp_snprintf(&buf[pos], UA_KEYLOG_BUFSIZE - pos,
                               "%s_siglen_%u_%u: %u\n",
                               entry->fromClient ? "client" : "server",
                               (unsigned)entry->channelId, (unsigned)entry->tokenId,
                               (unsigned)entry->signatureSize);
    fwrite(buf, 1, pos, (FILE*)context);

    UA_ByteString used = {pos, (UA_Byte*)buf};
    UA_ByteString_memZero(&used);
}

static void
UA_KeyLog_file_clear(void *context) {
    fclose((FILE*)context);
}

UA_StatusCode
UA_KeyLog_file(UA_KeyLog *keyLog, const char *path) {
    if(!keyLog || !path)
        return UA_STATUSCODE_BADINVALIDARGUMENT;

    FILE *fp = openKeyLogFile(path);
    if(!fp)
        return UA_STATUSCODE_BADINTERNALERROR;

    /* Unbuffered. The keys are in the file before the first message that uses
     * them is processed and no copy remains in the stdio buffer. */
    setvbuf(fp, NULL, _IONBF, 0);

    /* Replace the previous KeyLog */
    if(keyLog->clear)
        keyLog->clear(keyLog->context);
    keyLog->context = fp;
    keyLog->log = UA_KeyLog_file_log;
    keyLog->clear = UA_KeyLog_file_clear;
    return UA_STATUSCODE_GOOD;
}

#endif /* UA_ENABLE_KEYLOG */
