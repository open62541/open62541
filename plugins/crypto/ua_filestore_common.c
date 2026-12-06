/* This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/.
 *
 *    Copyright 2024 (c) Fraunhofer IOSB (Author: Noel Graf)
 */

#include "ua_filestore_common.h"

#ifdef UA_ENABLE_ENCRYPTION

#if defined(UA_ARCHITECTURE_POSIX) || defined(UA_ARCHITECTURE_WIN32) || defined(__APPLE__)

#ifdef UA_ARCHITECTURE_WIN32
/* TODO: Replace with a proper dirname implementation. This is a just minimal
 * implementation working with correct input data. */
char *
_UA_dirname_minimal(char *path) {
    if(path == NULL || *path == '\0')
        return ".";
    char *lastSlash = strrchr(path, '/');
    if(lastSlash == NULL)
        return ".";
    *lastSlash = 0;
    return path;
}
#endif /* UA_ARCHITECTURE_WIN32 */

UA_StatusCode
readFileToByteString(const char *const path, UA_ByteString *data) {
    if(path == NULL || data == NULL)
        return UA_STATUSCODE_BADINTERNALERROR;

    /* Open the file */
    UA_FILE *fp = UA_fopen(path, "rb");
    if(!fp)
        return UA_STATUSCODE_BADNOTFOUND;

    /* Get the file length, allocate the data and read */
    UA_fseek(fp, 0, UA_SEEK_END);
    long fileSize = UA_ftell(fp);
    if(fileSize < 0) {
        UA_fclose(fp);
        return UA_STATUSCODE_BADINTERNALERROR;
    }
    UA_StatusCode retval = UA_ByteString_allocBuffer(data, (size_t)fileSize);
    if(retval == UA_STATUSCODE_GOOD) {
        UA_fseek(fp, 0, UA_SEEK_SET);
        size_t read = UA_fread(data->data, sizeof(UA_Byte), data->length * sizeof(UA_Byte), fp);
        if(read != data->length) {
            UA_ByteString_clear(data);
        }
    } else {
        data->length = 0;
    }
    UA_fclose(fp);

    return UA_STATUSCODE_GOOD;
}

UA_StatusCode
writeByteStringToFile(const char *const path, const UA_ByteString *data) {
    UA_StatusCode retval = UA_STATUSCODE_GOOD;

    /* Open the file */
    UA_FILE *fp = UA_fopen(path, "wb");
    if(!fp)
        return UA_STATUSCODE_BADINTERNALERROR;

    /* Write byte string to file */
    size_t len = UA_fwrite(data->data, sizeof(UA_Byte), data->length * sizeof(UA_Byte), fp);
    if(len != data->length)
        retval = UA_STATUSCODE_BADINTERNALERROR;

    UA_fclose(fp);
    return retval;
}

UA_StatusCode
writeByteStringToFilePrivate(const char *const path, const UA_ByteString *data) {
    if(!path || !data)
        return UA_STATUSCODE_BADINTERNALERROR;

#ifdef UA_ARCHITECTURE_WIN32
    /* Restrict the mode before writing any key bytes. Windows ACLs can further
     * restrict access according to the containing directory. */
    UA_FILE *fp = UA_fopen(path, "wb");
    if(!fp)
        return UA_STATUSCODE_BADINTERNALERROR;
    if(UA_chmod(path, _S_IREAD | _S_IWRITE) != 0) {
        UA_fclose(fp);
        return UA_STATUSCODE_BADINTERNALERROR;
    }
#else
    int flags = O_WRONLY | O_CREAT | O_TRUNC;
# ifdef O_NOFOLLOW
    flags |= O_NOFOLLOW;
# endif
    int fd = open(path, flags, S_IRUSR | S_IWUSR);
    if(fd < 0)
        return UA_STATUSCODE_BADINTERNALERROR;
    if(fchmod(fd, S_IRUSR | S_IWUSR) != 0) {
        close(fd);
        return UA_STATUSCODE_BADINTERNALERROR;
    }
    UA_FILE *fp = fdopen(fd, "wb");
    if(!fp) {
        close(fd);
        return UA_STATUSCODE_BADINTERNALERROR;
    }
#endif

    UA_StatusCode retval = UA_STATUSCODE_GOOD;
    size_t len = UA_fwrite(data->data, sizeof(UA_Byte), data->length, fp);
    if(len != data->length)
        retval = UA_STATUSCODE_BADINTERNALERROR;
    if(UA_fclose(fp) != 0)
        retval = UA_STATUSCODE_BADINTERNALERROR;
    return retval;
}

#endif /* defined(UA_ARCHITECTURE_POSIX) || defined(UA_ARCHITECTURE_WIN32) || defined(__APPLE__) */

#endif /* UA_ENABLE_ENCRYPTION */
