.. _building:

Building open62541
==================

Building the Library
--------------------

open62541 uses CMake to build the library and binaries. CMake generates a
Makefile or a Visual Studio project. This is then used to perform the actual
build.

Building with CMake on Debian/Ubuntu
^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^

.. code-block:: bash

   sudo apt-get install git build-essential gcc pkg-config cmake python3

   # enable additional features
   sudo apt-get install cmake-curses-gui     # for the ccmake graphical interface
   sudo apt-get install libmbedtls-dev       # for encryption support
   sudo apt-get install check libsubunit-dev # for unit tests
   sudo apt-get install libpcap-dev          # for network-replay unit tests
   sudo apt-get install python3-sphinx  # for documentation generation
   sudo apt-get install python3-sphinx-rtd-theme # documentation style
   sudo apt-get install libavahi-client-dev libavahi-common-dev # for LDS-ME (multicast discovery)

   git clone https://github.com/open62541/open62541.git
   cd open62541
   mkdir build
   cd build
   cmake ..
   make

   # optional: fetch additional dependencies for advanced features
   git submodule update --init --recursive

   # select additional features
   ccmake ..
   cmake .. -DUA_ENABLE_DRIVER_MDNS_AVAHI=ON -DUA_ENABLE_DRIVER_MDNS_MDNSD=OFF # use Avahi for multicast discovery
   make

   # build documentation
   make doc # html documentation
   make doc_pdf # pdf documentation (requires LaTeX)

Note: parallel compilation can be enable by using 

.. code-block:: bash

    make -j$(nproc)

You can install open62541 using the well known `make install` command. This
allows you to use pre-built libraries and headers for your own project. In order
to use open62541 as a shared library (.dll or .so) make sure to activate the
``BUILD_SHARED_LIBS`` CMake option.

To override the default installation directory use ``cmake
-DCMAKE_INSTALL_PREFIX=/some/path``. Based on the SDK Features you selected, as
described in :ref:`build_options`, these features will also be included in the
installation. Thus we recommend to enable as many non-experimental features as
possible for the installed binary.

In your own CMake project you can then include the open62541 library. A simple
CMake project definition looks as follows:

.. code-block:: cmake

    cmake_minimum_required(VERSION 3.5)
    project("open62541SampleApplication")
    add_executable(main main.c)

    # Linux/Unix configuration using pkg-config
    find_package(PkgConfig)
    pkg_check_modules(open62541 REQUIRED open62541)
    target_link_libraries(main open62541)

    # Alternative CMake-based library definition.
    # This might not be included in some package distributions.
    #
    #   find_package(open62541 REQUIRED)
    #   target_link_libraries(main open62541::open62541)

Building with Visual Studio on Windows
^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^

Here we explain the build process for Visual Studio 2022 Community.

- Download and install
    - Python 3.x: https://python.org/downloads
    - Visual Studio 2022: https://visualstudio.microsoft.com
        - When installing Visual Studio select the workload "Desktop development with C++"

- Open Visual Studio and from the Get started window select "Clone a repository"
    - Repository location: https://github.com/open62541/open62541.git
    - Select a local path where to download the project and press Clone
- Switch to Folder View from the Solution Explorer
- Project / CMake Settings for open62541
        - Customize CMake variables as wanted and save
- Build / Build All
- Build / Install open62541

Note: the solution generated with cmake can also be compiled in parallel with the command

.. code-block:: bash

    msbuild open62541.sln /v:n -t:rebuild -m

Building with CMake/MinGW on Windows
^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^

To build with MinGW, just replace the compiler selection in the call to CMake.

- Download and install
    - MinGW http://sourceforge.net/projects/mingw
    - Python 3.x: https://python.org/downloads
    - CMake: http://www.cmake.org/cmake/resources/software.html

- Download the open62541 sources (using git or as a zipfile from github)
- Open a command shell (cmd) and run

.. code-block:: bat

   cd <path-to>\open62541
   mkdir build
   cd build
   <path-to>\cmake.exe .. -G "MinGW Makefiles"
   :: You can use use cmake-gui for a graphical user-interface to select features
   make

Building on OS X
^^^^^^^^^^^^^^^^

- Download and install

  - Xcode: https://itunes.apple.com/us/app/xcode/id497799835?ls=1&mt=12
  - Homebrew: http://brew.sh/
  - Pip (a package manager for Python, may be preinstalled): ``sudo easy_install pip``

- Run the following in a shell

.. code-block:: bash

   brew install cmake
   pip install sphinx # for documentation generation
   pip install sphinx_rtd_theme # documentation style
   brew install check # for unit tests

Follow Ubuntu instructions without the ``apt-get`` commands as these are taken care of by the above packages.

Building on OpenBSD
^^^^^^^^^^^^^^^^^^^

The procedure below works on OpenBSD 5.8 with gcc version 4.8.4, cmake version
3.2.3 and Python version 2.7.10.

- Install a recent gcc, python and cmake:

.. code-block:: bash

   pkg_add gcc python cmake

- Tell the system to actually use the recent gcc (it gets installed as egcc on OpenBSD):

.. code-block:: bash

   export CC=egcc CXX=eg++

- Now proceed as described for Ubuntu/Debian:

.. code-block:: bash

   cd open62541
   mkdir build
   cd build
   cmake ..
   make

Building Debian Packages inside Docker Container with CMake on Ubuntu or Debian
^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^

The python tool with the debian packaging definitions and the debian build
files can be found in the external repository:
https://salsa.debian.org/jpfr/open62541/-/tree/main/tools?ref_type=heads

This is how to build the Debian packages.

.. code-block:: bash

   # Assume a fresh checkout of open62541 in the ~/open62541 directory
   cd ~/open62541

   # Create the debian packaging definitions
   python3 ./tools/prepare_packaging.py

   # Build the package (generated packages and source will be in the ~ folder)
   debuild

Build Options
-------------

The open62541 project uses CMake to manage the build options, for code
generation and to generate build projects for the different systems and IDEs.
The tools *ccmake* or *cmake-gui* can be used to graphically set the build
options.

Most options can be changed manually in :file:`ua_config.h` (:file:`open62541.h`
for the single-file release) after the code generation. But usually there is no
need to adjust them.

Custom platform header
^^^^^^^^^^^^^^^^^^^^^^

To supply platform definitions before open62541 includes its system and
architecture headers, define the compiler macro ``UA_ARCH_HEADER`` to a quoted
header name. For example, with GCC or Clang, add
``-DUA_ARCH_HEADER='"my_platform.h"'`` to the compiler flags for both the
library and applications that include its headers. Put the header on the
compiler's include path. The same flag works with the amalgamated build.

.. _build_options:

Main Build Options
^^^^^^^^^^^^^^^^^^

**CMAKE_BUILD_TYPE**
  - ``RelWithDebInfo`` -O2 optimization with debug symbols
  - ``Release`` -O2 optimization without debug symbols
  - ``Debug`` -O0 optimization with debug symbols
  - ``MinSizeRel`` -Os optimization without debug symbols

**BUILD_SHARED_LIBS**
   Build a shared library (.dll/.so) or (an archive of) object files for linking
   into a static binary. Shared libraries are recommended for a system-wide
   install. Note that this option modifies the :file:`ua_config.h` file that is
   also included in :file:`open62541.h` for the single-file distribution.

**UA_LOGLEVEL**
   The SDK logs events of the level defined in ``UA_LOGLEVEL`` and above only.
   The logging event levels are as follows:

   - 600: Fatal
   - 500: Error
   - 400: Warning
   - 300: Info
   - 200: Debug
   - 100: Trace

   This compilation flag defines which log levels get compiled into the code. In
   addition, the implementations of :ref:`logging` allow to set a filter for the
   logging level at runtime. So the logging level can be changed in the
   configuration without recompiling.

**UA_MULTITHREADING**
   Level of multi-threading support. The supported levels are currently as follows:

  - 0-99: Multithreading support disabled.
  - >=100: API functions marked with the UA_THREADSAFE-macro are protected internally with mutexes.
    Multiple threads are allowed to call these functions of the SDK at the same time without causing race conditions.
    This level is required to complete async Read, Write or Call operations from worker threads.
    Async work on the server's event loop does not require multithreading support.

Select build artefacts
^^^^^^^^^^^^^^^^^^^^^^

By default only the main library shared object libopen62541.so (open62541.dll)
or static linking archive open62541.a (open62541.lib) is built. Additional
artifacts can be specified by the following options:

**UA_BUILD_EXAMPLES**
   Compile example servers and clients from :file:`examples/*.c`.

**UA_BUILD_UNIT_TESTS**
   Compile unit tests. The tests can be executed with ``make test``.
   An individual test can be executed with ``make test ARGS="-R <test_name> -V"``.
   The list of available tests can be displayed with ``make test ARGS="-N"``.

Detailed SDK Features
^^^^^^^^^^^^^^^^^^^^^

**UA_ENABLE_SUBSCRIPTIONS**
   Enable subscriptions

**UA_ENABLE_SUBSCRIPTIONS_EVENTS**
    Enable the use of events for subscriptions. This is a new feature and currently marked as EXPERIMENTAL.

The Method service set is always compiled.

**UA_ENABLE_DRIVER_FILE_TRANSFER**
   Enable the file transfer driver (default ON on all architectures). The local
   filesystem backend is available on POSIX and Win32; other architectures can
   supply a custom backend.
   The reduced Namespace Zero includes file transfer types when this driver is
   enabled; the full Namespace Zero always includes them. With ``MINIMAL`` or
   ``NONE``, load the required types before constructing a file transfer driver.

**UA_ENABLE_NODEMANAGEMENT**
   Enable dynamic addition and removal of nodes at runtime

**UA_ENABLE_AMALGAMATION**
   Compile a single-file release into the files :file:`open62541.c` and :file:`open62541.h`.
   Invoke the CMake target to generate the amalgamation as ``make open62541-amalgamation``.

**UA_ENABLE_COVERAGE**
   Measure the coverage of unit tests

Discovery services are always compiled. Enable registration management with
``UA_ServerConfig.registeredServersEnabled`` and network discovery management
with ``UA_ServerConfig.serversOnNetworkEnabled``. mDNS announcement and browsing
require an attached mDNS driver.

**UA_ENABLE_DISCOVERY_SEMAPHORE**
   Enable Discovery Semaphore support

**UA_ENABLE_ENCRYPTION**
   Enable encryption support and specify the used encryption backend. The possible
   options are:

   - ``OFF`` No encryption support. (default)
   - ``MBEDTLS`` Encryption support using mbed TLS
   - ``OPENSSL`` Encryption support using OpenSSL
   - ``LIBRESSL`` EXPERIMENTAL: Encryption support using LibreSSL

   ECC security policies (NIST P-256/P-384, Brainpool) are available with OpenSSL
   or mbedTLS ≥ 3.0.  Curve25519 and Curve448 require OpenSSL.  See
   :ref:`security-ecc` for details.

**UA_ENABLE_ENCRYPTION_TPM2**
   Enable TPM hardware for encryption. The possible options are:
      - ``OFF`` No TPM encryption support. (default)
      - ``ON`` TPM encryption support

**UA_NAMESPACE_ZERO**
   Namespace zero contains the standard-defined nodes. The full namespace zero
   may not be required for all applications. The selectable options are as follows:

   - ``NONE``: Do not generate namespace zero from the XML definitions.
   - ``MINIMAL``: A barebones namespace zero that is compatible with most
     clients. But this namespace 0 is so small that it does not pass the CTT
     (Conformance Testing Tools of the OPC Foundation).
   - ``REDUCED``: Small namespace zero that passes the CTT.
   - ``FULL``: Full namespace zero generated from the official XML definitions.

**UA_ENABLE_DATATYPES_ALL**
   Generate C definitions, handling functions and ``UA_TYPES`` entries for all
   supported datatypes in the namespace zero schema. Enabled by default.
   Disabling this option selects the core datatypes and the additional types
   required by the enabled features, using the ``tools/schema/datatypes_*.txt``
   lists. This reduces the binary size and the available generated datatype API;
   it does not disable services or select the namespace zero information model.
   With ``UA_NAMESPACE_ZERO=FULL``, all datatypes are generated regardless of this
   option because the full namespace zero does not use the reduced type lists.

**UA_ENABLE_DIAGNOSTICS**
   Enable diagnostics information exposed by the server. Enabled by default.

**UA_ENABLE_JSON_ENCODING**
   Enable JSON encoding. Enabled by default. The JSON encoding changed with the
   1.05 version of the OPC UA specification.

Some options are marked as advanced. The advanced options need to be toggled to
be visible in the cmake GUIs.

**UA_ENABLE_TYPEDESCRIPTION**
   Add the type and member names to the UA_DataType structure. Enabled by default.

**UA_ENABLE_STATUSCODE_DESCRIPTIONS**
   Compile the human-readable name of the StatusCodes into the binary. Enabled by default.

**UA_ENABLE_LWS**
   Enable the ``libwebsockets`` transport provider. It supplies the generic
   HTTP client/server ConnectionManager, OPC UA services over HTTPS
   (``opc.https://``), and OPC UA Binary over WebSockets (``opc.ws://`` and
   ``opc.wss://``). Applications construct and register HTTP and WebSocket
   ConnectionManagers after configuring security and before connecting or
   starting the server. The server transports also require ``httpEnabled`` or
   ``webSocketEnabled``. HTTPS and WSS listeners require a TLS certificate and
   private key in the manager's constructor configuration.

   Binary and, when ``UA_ENABLE_JSON_ENCODING``
   is enabled, JSON service bodies can coexist on the same endpoint URL and
   are exposed as separate Binary and ``/json`` endpoint paths. Each logical
   channel remains pinned to one encoding. Internally, Session routing contexts
   isolate AuthenticationTokens and nonces between clients without creating a
   new wire-level SecureChannel for every HTTP request.
   HTTP content compression is optional in the OPC UA specification.

   Session-less HTTPS ``Authorization`` and ``Accept-Language`` processing are
   not implemented by this transport. Applications that require those optional
   profile features must provide them above the generic HTTP ConnectionManager.

**UA_ENABLE_HTTP_COMPRESSION**
   Enable bounded ``gzip`` and ``deflate`` request/response content coding for
   HTTP clients and servers. This option requires ``UA_ENABLE_LWS`` and zlib. Compressed
   input is limited independently on the wire and after decompression. Unknown
   request codings are rejected with HTTP status 415 and unacceptable response
   coding negotiation with status 406.

**UA_ENABLE_LWS_MQTT**
   Enable the MQTT part of the ``libwebsockets`` provider for PubSub MQTT
   transport protocols (``opc.mqtt://`` and ``opc.mqtts://``). Requires
   ``UA_ENABLE_LWS`` and libwebsockets compiled with MQTT support
   (``LWS_ROLE_MQTT=ON``).

PubSub Build Options
^^^^^^^^^^^^^^^^^^^^

**UA_ENABLE_PUBSUB**
   Enable the experimental OPC UA PubSub support. The option will include the
   PubSub UDP multicast plugin. Enabled by default.

**UA_ENABLE_PUBSUB_FILE_CONFIG**
   Enable loading OPC UA PubSub configuration from File/ByteString. Enabling
   PubSub informationmodel methods also will add a method to the
   Publish/Subscribe object which allows configuring PubSub at runtime. Disabled by default.

**UA_ENABLE_PUBSUB_INFORMATIONMODEL**
   Enable the information model representation of the PubSub configuration. For
   more details take a look at the following section `PubSub Information Model
   Representation`. Enabled by default.

Debug Build Options
^^^^^^^^^^^^^^^^^^^

This group contains build options mainly useful for development of the library itself.

**UA_DEBUG**
   Enable assertions and additional definitions not intended for production builds

**UA_DEBUG_DUMP_PKGS**
   Dump every package received by the server as hexdump format

**UA_ENABLE_KEYLOG**
   Allow the symmetric keys of SecureChannels to be exported in order to decrypt
   captured traffic. Disabled by default.

   With the default configuration, servers and clients append their keys to the
   file named in the environment variable ``UA_KEYLOG_FILE``. Alternatively, set
   the ``keyLog`` in the server or client configuration, either to
   ``UA_KeyLog_file`` or to a custom callback. Capturing and analyzing encrypted
   traffic can then be done as follows::

      UA_KEYLOG_FILE=keys.txt ./my_server
      tshark -o opcua.debug_file:keys.txt -r capture.pcapng

Minimizing the binary size
^^^^^^^^^^^^^^^^^^^^^^^^^^

The size of the generated binary can be reduced considerably by adjusting the
build configuration. With open62541, it is possible to configure minimal servers
that require less than 100kB of RAM and ROM.

The following options influence the ROM requirements:

First, in CMake, the build type can be set to ``CMAKE_BUILD_TYPE=MinSizeRel``.
This sets the compiler flags to minimize the binary size. The build type also
strips out debug information. Second, the binary size can be reduced by removing
features via the build-flags described above.

Second, setting ``UA_NAMESPACE_ZERO`` to ``MINIMAL`` reduces the size of the
builtin information model. Setting this option can reduce the binary size by
half in some cases.

Third, some features might not be needed and can be disabled to reduce the
binary footprint. Examples for this are Subscriptions or encrypted
communication.

Last, logging messages take up a lot of space in the binary and might not be
needed in embedded scenarios. Setting ``UA_LOGLEVEL`` to a value above 600
(``FATAL``) disables all logging. In addition, the feature-flags
``UA_ENABLE_TYPEDESCRIPTION`` and ``UA_ENABLE_STATUSCODE_DESCRIPTIONS`` add static
information to the binary that is only used for human-readable logging and
debugging.

The RAM requirements of a server are mostly due to the following settings:

- The size of the information model
- The number of connected clients
- The configured maximum message size that is preallocated

Prebuilt packages
-----------------

.. _debian:

Debian/Ubuntu
^^^^^^^^^^^^^
Official distribution packages are available for
`Debian <https://packages.debian.org/search?keywords=open62541>`__ and
`Ubuntu <https://packages.ubuntu.com/search?keywords=open62541>`__.

Install the development package with:

.. code-block:: bash

    sudo apt-get update
    sudo apt-get install libopen62541-1-dev

Arch
^^^^
Arch packages are available in the AUR:

 * Stable Builds: https://aur.archlinux.org/packages/open62541/
 * Unstable Builds (current master): https://aur.archlinux.org/packages/open62541-git/
 * In order to add custom build options (:ref:`build_options`), you can set the environment variable ``OPEN62541_CMAKE_FLAGS``

OpenBSD
^^^^^^^
Starting with OpenBSD 6.7 the ports directory misc/open62541 can
build the released version of open62541.
Install the binary package from the OpenBSD mirrors:

.. code-block:: bash
   
   pkg_add open62541

Building the Examples
---------------------

Make sure that you have installed the shared library as explained in the
previous steps. Then the build system should automatically find the includes and
the shared library.

.. code-block:: bash

   cp /path-to/examples/tutorial_server_firststeps.c . # copy the example server
   gcc -std=c99 -o server tutorial_server_firststeps.c -lopen62541
