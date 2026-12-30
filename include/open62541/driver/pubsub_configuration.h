/* This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/.
 *
 *    Copyright 2026 (c) o6 Automation GmbH (Author: Andreas Ebner)
 */

#ifndef UA_DRIVER_PUBSUB_CONFIGURATION_H_
#define UA_DRIVER_PUBSUB_CONFIGURATION_H_

#include <open62541/server.h>

/**
 * PubSub Configuration Driver
 * ---------------------------
 *
 * The driver gives clients access to the PubSub configuration with the standard
 * PubSubConfiguration Object below PublishSubscribe (Part 14, 9.1.3.7). The
 * Object is a file with a ``PubSubConfiguration2DataType``.
 *
 * - Open supports the modes Read, Write + EraseExisting and Read + Write. A file
 *   opened for reading has the configuration at the time of the Open.
 * - CloseAndUpdate updates the elements selected by the references. Close
 *   discards the written content. If CloseAndUpdate returns an error for the
 *   entire call, the file stays open.
 *
 * The application can do the same without this driver. See
 * ``UA_Server_getPubSubConfiguration`` and
 * ``UA_Server_updatePubSubConfiguration`` for the details of the update.
 *
 * The driver needs ``UA_ENABLE_PUBSUB_FILE_CONFIG``,
 * ``UA_ENABLE_PUBSUB_INFORMATIONMODEL``, ``UA_ENABLE_DRIVER_FILE_TRANSFER`` and
 * the full Namespace Zero. The ReserveIds Method of the Object is available if
 * ``enableInformationModelMethods`` is set in the PubSub configuration of the
 * server.
 *
 * .. warning::
 *    Clients can change the entire PubSub configuration. Use the access control
 *    plugin to restrict the Methods of the Object to authorized users. In
 *    addition, the server checks the access to published variables and targets
 *    for the Session of the client.
 *
 * While running, a file transfer driver serves the Object. The parameters of
 * the file transfer driver (see :doc:`driver_file_transfer`) can also be set for
 * this driver. For example, with ``0:read-only`` clients cannot change the
 * configuration. An ``0:activity-timeout`` closes a file that a client left open.
 * Until then no other client can write. There is one additional parameter.
 *
 * 0:max-file-size [UInt32]
 *    Maximum size of a written file in bytes (default: 16777216).
 *
 * Add the driver to the server with ``UA_Server_addDriver``. Afterwards the
 * server owns it. */

#if defined(UA_ENABLE_PUBSUB_FILE_CONFIG) && \
    defined(UA_ENABLE_PUBSUB_INFORMATIONMODEL) && \
    defined(UA_ENABLE_DRIVER_FILE_TRANSFER)

_UA_BEGIN_DECLS

/* Returns NULL if the allocation fails */
UA_EXPORT UA_Driver *
UA_PubSubConfigurationDriver_new(void);

_UA_END_DECLS

#endif

#endif /* UA_DRIVER_PUBSUB_CONFIGURATION_H_ */
