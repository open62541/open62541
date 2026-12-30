Drivers
=======

Drivers integrate external functionality with a server instance. Unlike the
core SDK, driver implementations can be architecture- and operating
system-specific. They may use platform facilities internally, but their
interaction with the server must go through the public server API.

Drivers are created separately and added to a server after the server has been
initialized. See :ref:`drivers` for the generic ``UA_Driver`` interface and
lifecycle hooks, and :ref:`server-node-ownership` for the lifetime of nodes
created or captured by a driver.

Driver hooks start with application ownership. Push the registered driver
before creating nodes, capturing application nodes or setting their locks.
A successful push holds the server lock. Pop on the same thread, including
on errors. Here a driver takes responsibility for an existing application
node and protects it against deletion.

.. code-block:: c

   static UA_StatusCode
   captureNode(UA_Driver *driver, UA_NodeId id) {
       UA_Server *server = driver->server;
       UA_StatusCode res = UA_Server_pushNodeOwner(server, driver);
       if(res != UA_STATUSCODE_GOOD)
           return res;
       res = UA_Server_transferNodeOwnership(server, id, NULL);
       UA_NodeLockMask locks;
       if(res == UA_STATUSCODE_GOOD)
           res = UA_Server_getNodeLocks(server, id, &locks);
       if(res == UA_STATUSCODE_GOOD)
           res = UA_Server_setNodeLocks(server, id, locks | UA_NODELOCK_DELETE);
       UA_Server_popNodeOwner(server);
       return res;
   }

When a client invokes a driver Method, local service calls made by the driver
inherit the client's :ref:`current session <server-current-session>`. For
example, a client may have permission to delete a file through a Method while
its session lacks permission to delete the corresponding address-space node.
Before changing the backend, use ``UA_Server_checkDeleteNode`` to check
:ref:`server-node-deletion` for the current session. This check is a snapshot.
``UA_Server_deleteNode`` checks again, so handle a failure before discarding
the driver's record.

The server restores the caller's session when it returns from a driver hook.
Functions and hooks called directly by the driver share that scope. A hook
that pushes a session temporarily should pop it before returning to the driver.

.. toctree::

   driver_mdns
   driver_alarms_conditions
   driver_gds_receiver
   driver_file_transfer
   driver_pubsub_configuration
