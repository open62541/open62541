/* This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/. */

#include <open62541/plugin/certificategroup_default.h>
#include <open62541/plugin/log_stdout.h>

#include "crypto/ua_filestore_common.h"

#include <check.h>
#include <fcntl.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static void
removeEmptyStore(const char *root) {
    static const char *paths[] = {
        "/ApplCerts/trusted/certs", "/ApplCerts/trusted/crl",
        "/ApplCerts/trusted", "/ApplCerts/issuer/certs",
        "/ApplCerts/issuer/crl", "/ApplCerts/issuer",
        "/ApplCerts/rejected/certs", "/ApplCerts/rejected",
        "/ApplCerts/own/certs", "/ApplCerts/own/private",
        "/ApplCerts/own", "/ApplCerts"};
    char path[UA_PATH_MAX];
    for(size_t i = 0; i < sizeof(paths) / sizeof(paths[0]); i++) {
        int written = snprintf(path, sizeof(path), "%s%s", root, paths[i]);
        ck_assert_int_lt(written, (int)sizeof(path));
        ck_assert_int_eq(rmdir(path), 0);
    }
    ck_assert_int_eq(rmdir(root), 0);
}

START_TEST(privateKeyFilesAndDirectoryUseRestrictedModes) {
    char root[] = "/tmp/open62541-filestore-permissions-XXXXXX";
    ck_assert_ptr_nonnull(mkdtemp(root));

    mode_t previousUmask = umask(0);
    UA_CertificateGroup group;
    memset(&group, 0, sizeof(group));
    UA_NodeId groupId = UA_NODEID_NUMERIC(
        0, UA_NS0ID_SERVERCONFIGURATION_CERTIFICATEGROUPS_DEFAULTAPPLICATIONGROUP);
    UA_String storePath = {(size_t)strlen(root), (UA_Byte *)(uintptr_t)root};
    UA_StatusCode result = UA_CertificateGroup_Filestore(
        &group, &groupId, storePath, UA_Log_Stdout, NULL);
    umask(previousUmask);
    ck_assert_uint_eq(result, UA_STATUSCODE_GOOD);

    char privateDirectory[UA_PATH_MAX];
    int written = snprintf(privateDirectory, sizeof(privateDirectory),
                           "%s/ApplCerts/own/private", root);
    ck_assert_int_lt(written, (int)sizeof(privateDirectory));
    struct stat status;
    ck_assert_int_eq(lstat(privateDirectory, &status), 0);
    ck_assert_uint_eq(status.st_mode & 0777, 0700);

    char keyPath[UA_PATH_MAX];
    written = snprintf(keyPath, sizeof(keyPath), "%s/test.key",
                       privateDirectory);
    ck_assert_int_lt(written, (int)sizeof(keyPath));
    UA_Byte keyData[] = {0xde, 0xad, 0xbe, 0xef};
    UA_ByteString key = {sizeof(keyData), keyData};
    previousUmask = umask(0);
    result = writeByteStringToFilePrivate(keyPath, &key);
    umask(previousUmask);
    ck_assert_uint_eq(result, UA_STATUSCODE_GOOD);
    ck_assert_int_eq(lstat(keyPath, &status), 0);
    ck_assert_uint_eq(status.st_mode & 0777, 0600);

    /* Existing permissive files are tightened before replacement. */
    ck_assert_int_eq(chmod(keyPath, 0666), 0);
    ck_assert_uint_eq(writeByteStringToFilePrivate(keyPath, &key),
                      UA_STATUSCODE_GOOD);
    ck_assert_int_eq(lstat(keyPath, &status), 0);
    ck_assert_uint_eq(status.st_mode & 0777, 0600);

#ifdef O_NOFOLLOW
    /* A key path cannot redirect the write through a symbolic link. */
    char targetPath[UA_PATH_MAX];
    char linkPath[UA_PATH_MAX];
    written = snprintf(targetPath, sizeof(targetPath), "%s/target", root);
    ck_assert_int_lt(written, (int)sizeof(targetPath));
    written = snprintf(linkPath, sizeof(linkPath), "%s/link.key",
                       privateDirectory);
    ck_assert_int_lt(written, (int)sizeof(linkPath));
    UA_Byte targetData[] = {0x42};
    UA_ByteString target = {sizeof(targetData), targetData};
    ck_assert_uint_eq(writeByteStringToFile(targetPath, &target),
                      UA_STATUSCODE_GOOD);
    ck_assert_int_eq(symlink(targetPath, linkPath), 0);
    ck_assert(writeByteStringToFilePrivate(linkPath, &key) !=
              UA_STATUSCODE_GOOD);
    UA_ByteString contents = UA_BYTESTRING_NULL;
    ck_assert_uint_eq(readFileToByteString(targetPath, &contents),
                      UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(contents.length, sizeof(targetData));
    ck_assert_uint_eq(contents.data[0], targetData[0]);
    UA_ByteString_clear(&contents);
    ck_assert_int_eq(unlink(linkPath), 0);
    ck_assert_int_eq(unlink(targetPath), 0);
#endif

    ck_assert_int_eq(unlink(keyPath), 0);
    group.clear(&group);
    removeEmptyStore(root);
} END_TEST

int
main(void) {
    Suite *suite = suite_create("Filestore permissions");
    TCase *testCase = tcase_create("private keys");
    tcase_add_test(testCase, privateKeyFilesAndDirectoryUseRestrictedModes);
    suite_add_tcase(suite, testCase);
    SRunner *runner = srunner_create(suite);
    srunner_set_fork_status(runner, CK_NOFORK);
    srunner_run_all(runner, CK_NORMAL);
    int failed = srunner_ntests_failed(runner);
    srunner_free(runner);
    return failed == 0 ? EXIT_SUCCESS : EXIT_FAILURE;
}
