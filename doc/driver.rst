Drivers
=======

Drivers integrate external functionality with a server instance. Unlike the
core SDK, driver implementations can be architecture- and operating
system-specific. They may use platform facilities internally, but their
interaction with the server must go through the public server API.

Drivers are created separately and added to a server after the server has been
initialized. See the :ref:`drivers` for the
generic ``UA_Driver`` interface and lifecycle hooks.

When a client invokes a driver Method, local service calls made by the driver
inherit the client's :ref:`current session <server-session-handling>`. For
example, a client may have permission to delete a file through a Method while
its session lacks permission to delete the corresponding address-space node.
Check the result of the node operation before discarding the driver's record.

The server restores the caller's session when it returns from a driver hook.
Functions and hooks called directly by the driver share that scope. A hook
that pushes a session temporarily should pop it before returning to the driver.

.. toctree::

   driver_mdns
   driver_alarms_conditions
   driver_gds_receiver
   driver_file_transfer
