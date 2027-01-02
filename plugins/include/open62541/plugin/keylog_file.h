/* This work is licensed under a Creative Commons CCZero 1.0 Universal License.
 * See http://creativecommons.org/publicdomain/zero/1.0/ for more information.
 *
 *    Copyright 2026 (c) o6 Automation GmbH (Author: Bastian Engel)
 */

#ifndef UA_KEYLOG_FILE_H_
#define UA_KEYLOG_FILE_H_

#include <open62541/plugin/securitypolicy.h>

_UA_BEGIN_DECLS

#ifdef UA_ENABLE_KEYLOG

/* Construct a key logger that stores the keys in a Wireshark-supported format
 * in the file specified by ``path``.
 *
 * ``UA_KeyLog`` defines a generic API for extracting symmetric encryption keys.
 * Dissectors like Wireshark expect a key file of a specific format. This
 * function provides a useful constructor for key logging centered around
 * Wireshark. */
UA_EXPORT UA_StatusCode
UA_KeyLog_file(UA_KeyLog *keyLog, const char *path);

#endif /* UA_ENABLE_KEYLOG */

_UA_END_DECLS

#endif /* UA_KEYLOG_FILE_H_ */
