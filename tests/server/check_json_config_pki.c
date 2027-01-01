/* This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/. */

#include <open62541/server.h>

#include "../common.h"
#ifdef UA_ENABLE_ENCRYPTION_OPENSSL
#include "../encryption/certificates.h"
#endif

#include <check.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
# include <windows.h>
#else
# include <dirent.h>
# include <limits.h>
# include <sys/stat.h>
# include <unistd.h>
#endif

#ifdef _WIN32
# define TEST_PATH_MAX MAX_PATH
#else
# define TEST_PATH_MAX PATH_MAX
#endif

/* Create a temporary directory. Caller must free the returned string. */
static char *
createTempDir(void) {
#if defined(_WIN32)
    char dirname[MAX_PATH + 1];
    for(int i = 0; i < 100; i++) {
        snprintf(dirname, sizeof(dirname), "ua_pki_%lu_%d",
                 GetTickCount(), i);
        if(CreateDirectoryA(dirname, NULL))
            return _strdup(dirname);
    }
    return NULL;
#else
    char tmpdir[] = "/tmp/ua_pki_test_XXXXXX";
    const char *pkiDir = mkdtemp(tmpdir);
    if(!pkiDir)
        return NULL;
    return strdup(pkiDir);
#endif
}

/* Recursively remove a directory */
static void
removeDir(const char *path) {
#if defined(_WIN32)
    char search[MAX_PATH + 3];
    snprintf(search, sizeof(search), "%s\\*", path);
    WIN32_FIND_DATAA ffd;
    HANDLE hFind = FindFirstFileA(search, &ffd);
    if(hFind == INVALID_HANDLE_VALUE)
        return;
    do {
        if(strcmp(ffd.cFileName, ".") == 0 || strcmp(ffd.cFileName, "..") == 0)
            continue;
        char full[MAX_PATH + 1];
        snprintf(full, sizeof(full), "%s\\%s", path, ffd.cFileName);
        if(ffd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)
            removeDir(full);
        else
            DeleteFileA(full);
    } while(FindNextFileA(hFind, &ffd) != 0);
    FindClose(hFind);
    RemoveDirectoryA(path);
#else
    DIR *dir = opendir(path);
    if(!dir)
        return;

    struct dirent *entry;
    while((entry = readdir(dir)) != NULL) {
        if(strcmp(entry->d_name, ".") == 0 || strcmp(entry->d_name, "..") == 0)
            continue;

        char full[TEST_PATH_MAX];
        int n = snprintf(full, sizeof(full), "%s/%s", path, entry->d_name);
        if(n < 0 || (size_t)n >= sizeof(full))
            continue;

        struct stat st;
        if(stat(full, &st) != 0)
            continue;

        if(S_ISDIR(st.st_mode)) {
            removeDir(full);
            continue;
        }

        unlink(full);
    }

    closedir(dir);
    rmdir(path);
#endif
}

/* Test: pkiFolder in JSON config actually configures the filestore
 * certificate group, rather than leaving the AcceptAll default in place.
 *
 * Regression test for #8057 */
START_TEST(server_from_json_with_pkifolder) {
    UA_StatusCode retval;

    /* Build a JSON config with pkiFolder pointing to a real temp dir */
    char *pkiDir = createTempDir();
    ck_assert_ptr_ne(pkiDir, NULL);

    char pkiFolder[TEST_PATH_MAX];
    int pkiFolderLen = snprintf(pkiFolder, sizeof(pkiFolder), "%s/pki", pkiDir);
    ck_assert_int_gt(pkiFolderLen, 0);
    ck_assert_int_lt((size_t)pkiFolderLen, sizeof(pkiFolder));

    char *json = NULL;
    const size_t bufsize = 2048;
    json = (char *)UA_malloc(bufsize);
    ck_assert_ptr_ne(json, NULL);
    int n = snprintf(json, bufsize,
        "{\n"
        "  \"serverUrls\": [\"opc.tcp://localhost:4840\"],\n"
        "  \"pkiFolder\": \"%s\"\n"
        "}\n",
        pkiFolder);
    ck_assert_int_gt(n, 0);
    ck_assert_int_lt((size_t)n, bufsize);

    UA_ByteString jsonBytes;
    jsonBytes.length = strlen(json);
    jsonBytes.data = (UA_Byte *)UA_malloc(jsonBytes.length);
    ck_assert_ptr_ne(jsonBytes.data, NULL);
    memcpy(jsonBytes.data, json, jsonBytes.length);
    UA_free(json);

    UA_ServerConfig probeConfig;
    retval = UA_ServerConfig_loadFromFile(&probeConfig, jsonBytes);
    ck_assert_uint_eq(retval, UA_STATUSCODE_GOOD);
    ck_assert_ptr_ne(probeConfig.secureChannelPKI.context, NULL);
    ck_assert_ptr_ne(probeConfig.sessionPKI.context, NULL);
    UA_ServerConfig_clear(&probeConfig);

    /* Create server from config */
    UA_Server *server = UA_Server_newFromFile(jsonBytes);
    UA_ByteString_clear(&jsonBytes);

    ck_assert_ptr_ne(server, NULL);

    UA_ServerConfig *config = UA_Server_getConfig(server);

    /* The bug: secureChannelPKI and sessionPKI should have a filestore context
     * (non-NULL) because pkiFolder was set. With AcceptAll, context remains NULL. */
    ck_assert_ptr_ne(config->secureChannelPKI.context, NULL);
    ck_assert_ptr_ne(config->sessionPKI.context, NULL);

    /* Simple verification: the PKI store should be a filestore, not AcceptAll */
    UA_TrustListDataType trustList;
    memset(&trustList, 0, sizeof(UA_TrustListDataType));
    retval = config->secureChannelPKI.getTrustList(&config->secureChannelPKI, &trustList);
    ck_assert_uint_eq(retval, UA_STATUSCODE_GOOD);
    /* The trust list from a fresh filestore should be empty (not an error) */

    UA_Server_delete(server);

    /* Clean up temp dir */
    if(pkiDir) {
        removeDir(pkiDir);
        UA_free(pkiDir);
    }
}
END_TEST

#ifdef UA_ENABLE_ENCRYPTION_OPENSSL
static void
writeFile(const char *path, const UA_Byte *data, size_t length) {
    FILE *f = fopen(path, "wb");
    ck_assert_ptr_ne(f, NULL);
    ck_assert_uint_eq(fwrite(data, 1, length, f), length);
    fclose(f);
}

START_TEST(server_from_json_with_ecc_nistp256_policy) {
    char *dir = createTempDir();
    ck_assert_ptr_ne(dir, NULL);

    char certFile[TEST_PATH_MAX];
    char keyFile[TEST_PATH_MAX];
    snprintf(certFile, sizeof(certFile), "%s/cert.der", dir);
    snprintf(keyFile, sizeof(keyFile), "%s/key.der", dir);
    writeFile(certFile, CERT_P256_DER_DATA, CERT_P256_DER_LENGTH);
    writeFile(keyFile, KEY_P256_DER_DATA, KEY_P256_DER_LENGTH);

    char json[2 * TEST_PATH_MAX + 256];
    int n = snprintf(json, sizeof(json),
        "{securityPolicies:[{"
        "policy:'http://opcfoundation.org/UA/SecurityPolicy#ECC_nistP256',"
        "certificate:'%s',privateKey:'%s'}]}",
        certFile, keyFile);
    ck_assert_int_gt(n, 0);
    ck_assert_int_lt((size_t)n, sizeof(json));

    UA_ServerConfig config;
    UA_StatusCode retval = UA_ServerConfig_loadFromFile(&config, UA_BYTESTRING(json));
    ck_assert_uint_eq(retval, UA_STATUSCODE_GOOD);

    UA_String uri = UA_STRING("http://opcfoundation.org/UA/SecurityPolicy#ECC_nistP256");
    UA_Boolean found = false;
    for(size_t i = 0; i < config.securityPoliciesSize; i++)
        found |= UA_String_equal(&config.securityPolicies[i].policyUri, &uri);
    ck_assert(found);

    UA_ServerConfig_clear(&config);
    removeDir(dir);
    UA_free(dir);
}
END_TEST
#endif

/* A pkiFolder that leaves no room for the "/ApplCerts" suffix used to make
 * the filestore read past a stack buffer while measuring the path. */
START_TEST(server_from_json_rejects_overlong_pkifolder) {
    const size_t pathLen = TEST_PATH_MAX - 1;
    char *json = (char*)UA_malloc(pathLen + 32);
    ck_assert_ptr_ne(json, NULL);
    memcpy(json, "{\"pkiFolder\":\"", 14);
    memset(json + 14, 'A', pathLen);
    memcpy(json + 14 + pathLen, "\"}", 2);

    UA_ByteString jsonBytes;
    jsonBytes.length = 14 + pathLen + 2;
    jsonBytes.data = (UA_Byte*)json;

    UA_ServerConfig config;
    UA_StatusCode retval = UA_ServerConfig_loadFromFile(&config, jsonBytes);
    ck_assert_uint_ne(retval, UA_STATUSCODE_GOOD);
    UA_free(json);
}
END_TEST

static Suite *testSuite_pki_from_json(void) {
    Suite *s = suite_create("Load server from json config with pkiFolder");
    TCase *tc_new = tcase_create("pki_regression");
    tcase_add_test(tc_new, server_from_json_with_pkifolder);
    tcase_add_test(tc_new, server_from_json_rejects_overlong_pkifolder);
#ifdef UA_ENABLE_ENCRYPTION_OPENSSL
    tcase_add_test(tc_new, server_from_json_with_ecc_nistp256_policy);
#endif
    suite_add_tcase(s, tc_new);
    return s;
}

int main(void) {
    int      number_failed = 0;
    Suite   *s;
    SRunner *sr;

    /* Only run if encryption is compiled in */
#if defined(UA_ENABLE_ENCRYPTION)
    s  = testSuite_pki_from_json();
    sr = srunner_create(s);
    srunner_set_fork_status(sr, CK_NOFORK);
    srunner_run_all(sr, CK_NORMAL);
    number_failed += srunner_ntests_failed(sr);
    srunner_free(sr);
#else
    (void)number_failed;
#endif

    return (number_failed == 0) ? EXIT_SUCCESS : EXIT_FAILURE;
}
