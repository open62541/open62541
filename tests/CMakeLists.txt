if(MSVC)
    set(CMAKE_C_FLAGS "${CMAKE_C_FLAGS} /W1") # Reduce warnings level
    add_compile_options(
        $<$<CONFIG:>:/MD>
        $<$<CONFIG:Debug>:/MDd>
        $<$<CONFIG:Release>:/MD>
    )
else()
    add_compile_options(-Wno-unused-variable -Wno-unused-function -Wno-shadow)
    if(CMAKE_C_COMPILER_ID MATCHES "Clang")
        add_compile_options(-Wno-gnu-zero-variadic-macro-arguments) # silence warning for the check library
    endif()
endif()

# Check dependency
find_package(Check REQUIRED)
set(LIBS ${CHECK_LIBRARIES} ${open62541_LIBRARIES})
if(NOT WIN32 AND NOT APPLE AND NOT (CMAKE_HOST_SYSTEM_NAME MATCHES "OpenBSD") AND NOT (CMAKE_HOST_SYSTEM_NAME MATCHES "FreeBSD"))
    find_library(SUBUNIT_LIB subunit)
    if(SUBUNIT_LIB)
        list(APPEND LIBS subunit)
    endif()
endif()
include_directories(${CHECK_INCLUDE_DIRS})
link_directories(${CHECK_LIBRARY_DIRS})

# Apply compatibility assertions to every test, including optional test suites.
set(UA_CHECK_COMPAT_HEADER "${CMAKE_CURRENT_SOURCE_DIR}/testing-plugins/check_compat.h")
if(MSVC)
    add_compile_options("/FI${UA_CHECK_COMPAT_HEADER}")
else()
    add_compile_options("SHELL:-include \"${UA_CHECK_COMPAT_HEADER}\"")
endif()

# Valgrind dependency
if(NOT MSVC AND UA_ENABLE_UNIT_TESTS_MEMCHECK)
    find_package(Valgrind REQUIRED)
endif()

get_property(open62541_BUILD_INCLUDE_DIRS TARGET open62541 PROPERTY INTERFACE_INCLUDE_DIRECTORIES)
include_directories(${open62541_BUILD_INCLUDE_DIRS})
# ua_server_internal.h
include_directories("${PROJECT_SOURCE_DIR}/deps")
include_directories("${PROJECT_SOURCE_DIR}/src")
include_directories("${PROJECT_SOURCE_DIR}/src/server")
include_directories("${PROJECT_SOURCE_DIR}/src/pubsub")
include_directories("${PROJECT_SOURCE_DIR}/src/client")
include_directories("${PROJECT_SOURCE_DIR}/src/util")
# testing_clock.h
include_directories("${CMAKE_CURRENT_SOURCE_DIR}/testing-plugins")
# #include <src_generated/<...>.h>
include_directories("${PROJECT_BINARY_DIR}")
include_directories("${PROJECT_SOURCE_DIR}/plugins")

if(UA_ARCHITECTURE_LWIP)
    # lwip includes
    include_directories(SYSTEM ${LWIP_INCLUDE_DIRS})
endif()

if(UA_ENABLE_ENCRYPTION_MBEDTLS)
    # mbedtls includes
    include_directories(SYSTEM ${MBEDTLS_INCLUDE_DIRS})
endif()

if(UA_ENABLE_ENCRYPTION_OPENSSL)
    # openssl includes
    include_directories(${OPENSSL_INCLUDE_DIR})
endif()

if(UA_ENABLE_ENCRYPTION_LIBRESSL)
    # openssl includes
    include_directories(${LIBRESSL_INCLUDE_DIR})
endif()

if(CMAKE_HOST_SYSTEM_NAME MATCHES "OpenBSD")
    include_directories(AFTER /usr/local/include)
    link_directories(AFTER /usr/local/lib)
    add_definitions(-Wno-gnu-zero-variadic-macro-arguments)
endif()

#############################
# Compiled binaries folders #
#############################

set(CMAKE_RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/bin/tests)
if (MSVC)
    set(TESTS_BINARY_DIR ${CMAKE_BINARY_DIR}/bin/tests/${CMAKE_BUILD_TYPE})
else()
    set(TESTS_BINARY_DIR ${CMAKE_BINARY_DIR}/bin/tests)
endif()

# Use additional plugins for testing
set(test_plugin_sources
    ${PROJECT_SOURCE_DIR}/tests/testing-plugins/test_helpers.c
    ${PROJECT_SOURCE_DIR}/tests/testing-plugins/testing_clock.c
    ${PROJECT_SOURCE_DIR}/tests/testing-plugins/testing_policy.c
    ${PROJECT_SOURCE_DIR}/tests/testing-plugins/testing_networklayers.c)

# Network replay tests currently require a Linux environment.
# Also only do it for 64bit builds, as there is a bug in the Debian multi-arch installation.
if(${CMAKE_SYSTEM_NAME} STREQUAL "Linux" AND NOT UA_FORCE_32BIT)
    find_path(PCAP_INCLUDE_DIR pcap.h)
    if(PCAP_INCLUDE_DIR)
        list(APPEND test_plugin_sources
                    ${PROJECT_SOURCE_DIR}/tests/testing-plugins/testing_networklayers_pcap.c)
        list(APPEND LIBS pcap)
    endif()
endif()

if(UA_ENABLE_PUBSUB)
    # Add ethernet_config.h to ensure the tests are rebuild when it changes
    list(APPEND test_plugin_sources ${PROJECT_SOURCE_DIR}/tests/pubsub/ethernet_config.h)
endif()

if(UA_NAMESPACE_ZERO STREQUAL "FULL")
    set(NODESET_COMPILER_OUTPUT_DIR "${CMAKE_BINARY_DIR}/src_generated/tests")

    # Generate namespace for interfaces test
    ua_generate_nodeset_and_datatypes(
        NAME "tests-interfaces"
        OUTPUT_DIR "${NODESET_COMPILER_OUTPUT_DIR}"
        FILE_NS "${CMAKE_CURRENT_SOURCE_DIR}/server/interface-testmodel.xml"
        INTERNAL
    )
endif()

add_library(open62541-testplugins OBJECT ${test_plugin_sources})
add_dependencies(open62541-testplugins open62541)
target_compile_definitions(open62541-testplugins PRIVATE -DUA_DYNAMIC_LINKING_EXPORT)

# Unit Test Definition Macro
# For now we need to disable the libc freeres. See https://github.com/open62541/open62541/pull/1003#issuecomment-315045143
# This also requires to disable the pthread cache with no-nptl-pthread-stackcache
set(VALGRIND_FLAGS --trace-children=yes --leak-check=full --run-libc-freeres=yes --track-fds=yes)
if(NOT MSVC AND UA_ENABLE_UNIT_TESTS_MEMCHECK)
    execute_process(COMMAND valgrind --version OUTPUT_VARIABLE VALGRIND_VERSION_STRING OUTPUT_STRIP_TRAILING_WHITESPACE)
    if(VALGRIND_VERSION_STRING MATCHES "valgrind-([0-9]+)\\.([0-9]+)")
        set(VALGRIND_MAJOR ${CMAKE_MATCH_1})
        set(VALGRIND_MINOR ${CMAKE_MATCH_2})
        if(VALGRIND_MAJOR LESS 3 OR (VALGRIND_MAJOR EQUAL 3 AND VALGRIND_MINOR LESS 22))
            list(APPEND VALGRIND_FLAGS --sim-hints=no-nptl-pthread-stackcache)
        endif()
        # Valgrind 3.26+ with --quiet produces empty log files when no errors are found,
        # breaking the FD-leak check in valgrind_check_error.py. Use --quiet only for
        # older versions where it still outputs the file descriptors summary.
        if(VALGRIND_MAJOR LESS 3 OR (VALGRIND_MAJOR EQUAL 3 AND VALGRIND_MINOR LESS 26))
            set(VALGRIND_FLAGS --quiet ${VALGRIND_FLAGS})
        endif()
    else()
        set(VALGRIND_FLAGS --quiet ${VALGRIND_FLAGS})
    endif()
endif()
macro(add_test_valgrind TEST_NAME)
    if(UA_ENABLE_UNIT_TESTS_MEMCHECK)
        if(MSVC)
            set(TEST_COMMAND drmemory -batch -exit_code_if_errors 1
                -results_to_stderr -summary -- ${ARGN})
        else()
            set(VALGRIND_LOG ${TESTS_BINARY_DIR}/${TEST_NAME}.log)
            set(VALGRIND_CMD valgrind --error-exitcode=1 --suppressions=${PROJECT_SOURCE_DIR}/tests/valgrind_suppressions.supp ${VALGRIND_FLAGS} --log-file=${VALGRIND_LOG} ${ARGN})
            set(TEST_COMMAND ${Python3_EXECUTABLE}
                ${PROJECT_SOURCE_DIR}/tests/valgrind_check_error.py
                ${VALGRIND_LOG} ${VALGRIND_CMD})
        endif()
    else()
        set(TEST_COMMAND ${ARGN})
    endif()
    if(UA_TEST_WRAPPER)
        add_test(${TEST_NAME} ${UA_TEST_WRAPPER} ${TEST_LAUNCHER} ${TEST_COMMAND})
    else()
        add_test(${TEST_NAME} ${TEST_LAUNCHER} ${TEST_COMMAND})
    endif()
    unset(TEST_COMMAND)
    if(UA_BUILD_FUZZING_CORPUS)
        target_sources(check_${TEST_NAME} PRIVATE ${PROJECT_SOURCE_DIR}/tests/fuzz/ua_debug_dump_pkgs_file.c)
        file(MAKE_DIRECTORY ${PROJECT_BINARY_DIR}/corpus/${TEST_NAME})
        target_compile_definitions(check_${TEST_NAME} PRIVATE UA_CORPUS_OUTPUT_DIR="${PROJECT_BINARY_DIR}/corpus/${TEST_NAME}")
    endif()
endmacro()

macro(add_test_no_valgrind TEST_NAME)
    if(NOT UA_ENABLE_UNIT_TESTS_MEMCHECK)
        add_test(${TEST_NAME} ${ARGN})
    endif()
    if(UA_BUILD_FUZZING_CORPUS)
        target_sources(check_${TEST_NAME} PRIVATE ${PROJECT_SOURCE_DIR}/tests/fuzz/ua_debug_dump_pkgs_file.c)
        file(MAKE_DIRECTORY ${PROJECT_BINARY_DIR}/corpus/${TEST_NAME})
        target_compile_definitions(check_${TEST_NAME} PRIVATE UA_CORPUS_OUTPUT_DIR="${PROJECT_BINARY_DIR}/corpus/${TEST_NAME}")
    endif()
endmacro()

# On multi-config generators (Visual Studio) CTest requires -C <config> so that
# generator expressions in test commands (and non-standard executables like
# Python) are resolved correctly.  On single-config generators (Makefiles,
# Ninja) no -C argument is needed.
if(CMAKE_CONFIGURATION_TYPES)
    add_custom_target(test-verbose COMMAND ${CMAKE_CTEST_COMMAND} -C $<CONFIG> --verbose)
else()
    add_custom_target(test-verbose COMMAND ${CMAKE_CTEST_COMMAND} --verbose)
endif()

# the unit test are built directly on the open62541 object files. so they can
# access symbols that are hidden/not exported to the shared library

function(ua_add_test test_path_relative)
    string(REPLACE "." ";" PARTS ${test_path_relative})
    list(POP_FRONT PARTS PATH_WITHOUT_EXTENSION)
    string(REPLACE "/" ";" QUALIFIED_PATHNAME ${PATH_WITHOUT_EXTENSION})
    list(POP_BACK QUALIFIED_PATHNAME TEST_NAME)

    set(options MQTT_BROKER)
    set(oneValueArgs)
    set(multiValueArgs EXTRASOURCES EXTRALIBS WRAPPER)
    cmake_parse_arguments(arg "${options}" "${oneValueArgs}" "${multiValueArgs}" ${ARGN})

    add_executable(${TEST_NAME} ${test_path_relative} ${arg_EXTRASOURCES} $<TARGET_OBJECTS:open62541-object> $<TARGET_OBJECTS:open62541-plugins> $<TARGET_OBJECTS:open62541-testplugins>)
    add_dependencies(${TEST_NAME} open62541-testplugins)
    target_link_libraries(${TEST_NAME} ${LIBS} ${arg_EXTRALIBS})
    if(MSVC)
        target_compile_options(${TEST_NAME} PRIVATE /FI${PROJECT_SOURCE_DIR}/tests/testing-plugins/check_subtest_logging.h)
    else()
        target_compile_options(${TEST_NAME} PRIVATE "SHELL:-include \"${PROJECT_SOURCE_DIR}/tests/testing-plugins/check_subtest_logging.h\"")
    endif()
    target_compile_definitions(${TEST_NAME} PRIVATE -DUA_UNITTEST)
    set_target_properties(${TEST_NAME} PROPERTIES FOLDER "tests")
    set(UA_TEST_WRAPPER ${arg_WRAPPER})
    if(arg_MQTT_BROKER)
        set(TEST_LAUNCHER ${Python3_EXECUTABLE}
            ${PROJECT_SOURCE_DIR}/tests/mqtt_broker.py --)
    else()
        set(TEST_LAUNCHER)
    endif()
    add_test_valgrind(${TEST_NAME} ${TESTS_BINARY_DIR}/${TEST_NAME})
    unset(UA_TEST_WRAPPER)
    unset(TEST_LAUNCHER)
endfunction()

# Check's per-case timeout is disabled in CK_NOFORK mode and on platforms
# without fork(). Bound asynchronous tests at the CTest process level.
set(UA_ASYNC_TEST_TIMEOUT 300)
if(UA_ENABLE_UNIT_TESTS_MEMCHECK)
    set(UA_ASYNC_TEST_TIMEOUT 1800)
endif()

ua_add_test(check_types_builtin.c)
ua_add_test(check_ziptree.c)
ua_add_test(check_mp_printf.c)
ua_add_test(check_base64.c)
ua_add_test(check_dtoa.c)
ua_add_test(check_itoa.c)
ua_add_test(check_libc_time.c)
ua_add_test(check_parse_num.c)
ua_add_test(check_pcg_basic.c)
ua_add_test(check_utf8.c)
ua_add_test(check_musl_inet_pton.c)
ua_add_test(check_config_default.c)

if(UNIX AND NOT APPLE)
    ua_add_test(check_log_syslog.c)
endif()

if(UA_ENABLE_JSON_ENCODING)
    ua_add_test(check_cj5.c)
    ua_add_test(check_types_builtin_json.c)
    ua_add_test(check_types_json_encode.c)
    ua_add_test(check_types_json_decode.c)

    configure_file(${CMAKE_SOURCE_DIR}/tests/server/server_json_config.json5 ${CMAKE_BINARY_DIR}/tests/server_json_config.json5 COPYONLY)
    ua_add_test(server/check_server_json_config.c)

    configure_file(${CMAKE_SOURCE_DIR}/tests/client/client_json/client_json_config.json5 ${CMAKE_BINARY_DIR}/tests/client_json_config.json5 COPYONLY)
    configure_file(${CMAKE_SOURCE_DIR}/tests/client/client_json/client_json_config_username.json5 ${CMAKE_BINARY_DIR}/tests/client_json_config_username.json5 COPYONLY)
    configure_file(${CMAKE_SOURCE_DIR}/tests/client/client_json/client_json_config_certificate.json5 ${CMAKE_BINARY_DIR}/tests/client_json_config_certificate.json5 COPYONLY)
    ua_add_test(client/check_client_json_config.c)

    # Copy client and server certificates and keys for test
    configure_file(${CMAKE_SOURCE_DIR}/tests/client/client_json/client_cert.der ${CMAKE_BINARY_DIR}/tests/client_cert.der COPYONLY)
    configure_file(${CMAKE_SOURCE_DIR}/tests/client/client_json/client_key.der ${CMAKE_BINARY_DIR}/tests/client_key.der COPYONLY)
    configure_file(${CMAKE_SOURCE_DIR}/tests/client/client_json/server_cert.der ${CMAKE_BINARY_DIR}/tests/server_cert.der COPYONLY)
    configure_file(${CMAKE_SOURCE_DIR}/tests/client/client_json/server_key.der ${CMAKE_BINARY_DIR}/tests/server_key.der COPYONLY)

    # pkiFolder configures the certificate filestore, which is not built on QNX
    if(UA_ENABLE_ENCRYPTION AND NOT CMAKE_SYSTEM_NAME STREQUAL "QNX")
        ua_add_test(server/check_json_config_pki.c)
    endif()

    if(UA_ENABLE_PUBSUB)
        ua_add_test(pubsub/check_pubsub_encoding_json.c)
        ua_add_test(pubsub/check_pubsub_publish_json.c)
    endif()
endif()

if(UA_ENABLE_XML_ENCODING)
    ua_add_test(check_yxml.c)
    ua_add_test(check_types_builtin_xml.c)
    ua_add_test(check_xml_encoding_roundtrip.c)
endif()

ua_add_test(check_types_memory.c)
ua_add_test(check_types_range.c)
ua_add_test(check_types_parse.c)

if(UA_ENABLE_SUBSCRIPTIONS_EVENTS)
    ua_add_test(server/check_eventfilter_parser.c)
endif()

ua_add_test(check_types_custom.c)
ua_add_test(check_chunking.c)
ua_add_test(check_utils.c)
ua_add_test(check_kvm_utils.c)
ua_add_test(check_util_functions.c)
ua_add_test(check_types_nodeid_copy.c)
ua_add_test(check_types_builtin_variant.c)
ua_add_test(check_types_range_lookup.c)
ua_add_test(check_types_order.c)
ua_add_test(check_types_order_struct.c)
ua_add_test(check_utils_trustlist_path.c)
ua_add_test(check_types_copy_complex.c)
ua_add_test(check_types_print.c)
ua_add_test(check_types_definition.c)
ua_add_test(check_types_namespace_mapping.c)
ua_add_test(check_types_allocation_failures.c)
ua_add_test(check_encoding_roundtrip.c)
ua_add_test(check_types_builtin_binary.c)
ua_add_test(check_utils_url_kvm.c)
ua_add_test(check_securechannel.c)
ua_add_test(check_securechannel_unit.c)
if(UA_ENABLE_MALLOC_SINGLETON)
    ua_add_test(check_securitypolicy_none_alloc.c)
endif()
ua_add_test(check_timer.c)
ua_add_test(check_eventloop.c)
ua_add_test(check_eventloop_tcp.c)
set_tests_properties(check_eventloop_tcp PROPERTIES TIMEOUT ${UA_ASYNC_TEST_TIMEOUT})
if(NOT UA_ARCHITECTURE_LWIP)
    ua_add_test(check_eventloop_tcp_dns.c)
    set_tests_properties(check_eventloop_tcp_dns PROPERTIES TIMEOUT ${UA_ASYNC_TEST_TIMEOUT})
endif()
ua_add_test(check_eventloop_udp.c)
set_tests_properties(check_eventloop_udp PROPERTIES TIMEOUT ${UA_ASYNC_TEST_TIMEOUT})
if(UA_ARCHITECTURE_POSIX)
    ua_add_test(check_eventloop_udp_dns.c)
    set_tests_properties(check_eventloop_udp_dns PROPERTIES TIMEOUT ${UA_ASYNC_TEST_TIMEOUT})
    if(CMAKE_SYSTEM_NAME STREQUAL "Linux" AND CMAKE_C_COMPILER_ID MATCHES "GNU|Clang")
        # Inject socket failures only in this test executable.
        ua_add_test(check_eventloop_socket_failures.c)
        if(UA_ARCHITECTURE_LWIP)
            target_link_options(check_eventloop_socket_failures PRIVATE
                -Wl,--wrap=lwip_getsockname -Wl,--wrap=lwip_connect -Wl,--wrap=lwip_accept)
        else()
            target_link_options(check_eventloop_socket_failures PRIVATE -Wl,--wrap=getsockname)
        endif()
    endif()
    if(NOT UA_ARCHITECTURE_LWIP)
        ua_add_test(check_eventloop_tcp_candidates.c)
        ua_add_test(check_eventloop_listen_sockets.c)
    endif()
endif()

if(UA_ARCHITECTURE_LWIP AND UA_ARCHITECTURE_POSIX)
    ua_add_test(check_eventloop_lwip.c)
    ua_add_test(check_eventloop_lwip_dns.c)
    set_tests_properties(check_eventloop_lwip_dns PROPERTIES TIMEOUT ${UA_ASYNC_TEST_TIMEOUT})
    target_link_options(check_eventloop_lwip_dns PRIVATE
        -Wl,--wrap=getaddrinfo -Wl,--wrap=freeaddrinfo
        -Wl,--wrap=lwip_getaddrinfo -Wl,--wrap=lwip_freeaddrinfo)
    set_tests_properties(check_eventloop_lwip PROPERTIES TIMEOUT 120)
endif()

if(UA_ARCHITECTURE_WIN32)
    ua_add_test(check_eventloop_iocp.c)
    set_tests_properties(check_eventloop_iocp PROPERTIES TIMEOUT ${UA_ASYNC_TEST_TIMEOUT})
endif()

if(UA_ENABLE_EVENTLOOP_GLIB)
    ua_add_test(check_eventloop_tcp_glib.c)
endif()

if((${CMAKE_SYSTEM_NAME} STREQUAL "Linux" OR
     ${CMAKE_SYSTEM_NAME} STREQUAL "Darwin" OR
     UA_ARCHITECTURE_WIN32) AND
   NOT UA_ARCHITECTURE_LWIP)
    ua_add_test(check_eventloop_interrupt.c)
    set_tests_properties(check_eventloop_interrupt PROPERTIES TIMEOUT ${UA_ASYNC_TEST_TIMEOUT})
    if(UA_ENABLE_EVENTLOOP_GLIB)
        ua_add_test(check_eventloop_interrupt_glib.c)
        set_tests_properties(check_eventloop_interrupt_glib PROPERTIES TIMEOUT ${UA_ASYNC_TEST_TIMEOUT})
    endif()
endif()

if(${CMAKE_SYSTEM_NAME} STREQUAL "Linux" AND NOT UA_ARCHITECTURE_LWIP AND NOT UA_ENABLE_UNIT_TESTS_MEMCHECK)
    # Requires raw socket capability, currently not possible with valgrind
    ua_add_test(check_eventloop_eth.c)
endif()

if(UA_ENABLE_MQTT)
    ua_add_test(check_eventloop_mqtt.c MQTT_BROKER)
    set_tests_properties(check_eventloop_mqtt PROPERTIES TIMEOUT ${UA_ASYNC_TEST_TIMEOUT})
endif()

if(UA_ENABLE_LWS_MQTT)
    ua_add_test(check_eventloop_mqtt_lws.c WRAPPER ${Python3_EXECUTABLE}
                ${PROJECT_SOURCE_DIR}/tools/lws/mqttBroker.py --run-test)
endif()

configure_file(${CMAKE_SOURCE_DIR}/tests/client/client_json/server_cert.der
               ${CMAKE_BINARY_DIR}/tests/server_cert.der COPYONLY)
configure_file(${CMAKE_SOURCE_DIR}/tests/client/client_json/server_key.der
               ${CMAKE_BINARY_DIR}/tests/server_key.der COPYONLY)
configure_file(${CMAKE_SOURCE_DIR}/tests/client/client_json/client_cert.der
               ${CMAKE_BINARY_DIR}/tests/client_cert.der COPYONLY)
configure_file(${CMAKE_SOURCE_DIR}/tests/client/client_json/client_key.der
               ${CMAKE_BINARY_DIR}/tests/client_key.der COPYONLY)

if(UA_ENABLE_LWS)
    if(UA_LWS_USES_OPENSSL AND UA_ENABLE_ENCRYPTION)
        ua_add_test(check_eventloop_tls.c)
        set_tests_properties(check_eventloop_tls PROPERTIES TIMEOUT ${UA_ASYNC_TEST_TIMEOUT})
    endif()
    ua_add_test(check_eventloop_http.c WRAPPER ${Python3_EXECUTABLE}
                ${PROJECT_SOURCE_DIR}/tools/lws/httpServer.py --run-test)
    set_tests_properties(check_eventloop_http PROPERTIES TIMEOUT ${UA_ASYNC_TEST_TIMEOUT})
    target_include_directories(check_eventloop_http PRIVATE
                               ${PROJECT_SOURCE_DIR}/arch/posix)
    ua_add_test(check_http_compression.c)
    target_include_directories(check_http_compression PRIVATE
                               ${PROJECT_SOURCE_DIR}/arch/posix)
    ua_add_test(check_eventloop_websocket_lws.c)
    set_tests_properties(check_eventloop_websocket_lws PROPERTIES TIMEOUT ${UA_ASYNC_TEST_TIMEOUT})
    target_include_directories(check_eventloop_websocket_lws PRIVATE
                               ${LIBWEBSOCKETS_INCLUDE_DIR})
    ua_add_test(server/check_server_http.c WRAPPER ${Python3_EXECUTABLE}
                ${PROJECT_SOURCE_DIR}/tools/lws/opcHttpClient.py --run-test)
    set_tests_properties(check_server_http PROPERTIES TIMEOUT ${UA_ASYNC_TEST_TIMEOUT})
    ua_add_test(client/check_client_http.c)
    set_tests_properties(check_client_http PROPERTIES TIMEOUT ${UA_ASYNC_TEST_TIMEOUT})
endif()

# Test Server

if(UA_ENABLE_JSON_ENCODING)
    ua_add_test(server/check_server_config_json.c)
endif()

ua_add_test(server/check_accesscontrol.c)
ua_add_test(server/check_services_view.c)
ua_add_test(server/check_services_attributes.c)
ua_add_test(server/check_services_nodemanagement.c)
ua_add_test(server/check_discovery_coverage.c)
ua_add_test(server/check_server_callbacks.c)
ua_add_test(server/check_server_http_protocol.c)
set_tests_properties(check_server_http_protocol PROPERTIES TIMEOUT ${UA_ASYNC_TEST_TIMEOUT})
ua_add_test(server/check_server_websocket_protocol.c)

if(${CMAKE_SYSTEM_NAME} MATCHES "Linux")
    ua_add_test(server/check_server_password.c EXTRALIBS -lcrypt)
else()
    ua_add_test(server/check_server_password.c)
endif()

if (UA_MULTITHREADING GREATER_EQUAL 100)
    ua_add_test(multithreading/check_mt_shutdown.c)
    ua_add_test(multithreading/check_mt_addVariableNode.c)
    ua_add_test(multithreading/check_mt_addVariableTypeNode.c)
    ua_add_test(multithreading/check_mt_addObjectNode.c)
    # Valgrind CI runs every sixth test on the same shard (ctest -I).
    # Keep these two slow tests at positions 5 and 6 of the 10 multithreading
    # tests so neither shares a shard with another multithreading test.
    # Pairing readWriteDeleteCallback with addVariableNode took 77 minutes
    # of the 90-minute job limit in PR #8849.
    ua_add_test(multithreading/check_mt_readWriteDelete.c)
    ua_add_test(multithreading/check_mt_readWriteDeleteCallback.c)
    ua_add_test(multithreading/check_mt_readValueAttribute.c)
    ua_add_test(multithreading/check_mt_writeValueAttribute.c)
    ua_add_test(multithreading/check_mt_addDeleteObject.c)
    ua_add_test(multithreading/check_mt_random.c)
    if(CMAKE_SYSTEM_NAME STREQUAL "Linux" AND CMAKE_C_COMPILER_ID MATCHES "GNU|Clang")
        # Exercise initialization in the same clock tick on every run.
        target_link_options(check_mt_random PRIVATE "LINKER:--wrap=UA_DateTime_now")
        target_compile_definitions(check_mt_random PRIVATE UA_TEST_WRAP_DATETIME_NOW)
    endif()
    ua_add_test(server/check_server_asyncop.c)
    set_tests_properties(check_server_asyncop PROPERTIES TIMEOUT ${UA_ASYNC_TEST_TIMEOUT})
endif()

ua_add_test(server/check_server_async_tutorial.c)
set_tests_properties(check_server_async_tutorial PROPERTIES TIMEOUT ${UA_ASYNC_TEST_TIMEOUT})
ua_add_test(server/check_services_call.c)
ua_add_test(server/check_services_method_coverage.c)

if(UA_ENABLE_SUBSCRIPTIONS)
    ua_add_test(server/check_services_subscriptions.c)
ua_add_test(server/check_subscription_publishqueue.c)
    ua_add_test(server/check_monitoreditem_filter.c)
    if(UA_ENABLE_SUBSCRIPTIONS_EVENTS)
        ua_add_test(server/check_subscription_events.c)
        ua_add_test(server/check_subscription_events_local.c)
        ua_add_test(server/check_modelchange_network.c)
        ua_add_test(server/check_subscription_event_filter.c)
        ua_add_test(server/check_subscription_event_filter_cast.c)
    endif()
endif()

ua_add_test(server/check_nodestore.c)

if(UA_ENABLE_HISTORIZING)
    ua_add_test(server/check_services_history.c)
    ua_add_test(server/check_server_historical_data.c)
    ua_add_test(server/check_server_historical_data_circular.c)
endif()

ua_add_test(server/check_session.c)
# Bound teardown regressions even when Check runs tests without forking.
set_tests_properties(check_session PROPERTIES TIMEOUT 300)
ua_add_test(server/check_session_errorpaths.c)
ua_add_test(server/check_session_authtoken_rng.c)
ua_add_test(server/check_server.c)
set_tests_properties(check_server PROPERTIES TIMEOUT ${UA_ASYNC_TEST_TIMEOUT})
if(UA_ARCHITECTURE_POSIX AND NOT UA_ARCHITECTURE_LWIP)
    ua_add_test(server/check_server_discovery_urls.c)
endif()
ua_add_test(server/check_server_profiles.c)
ua_add_test(server/check_server_utils_coverage.c)
ua_add_test(server/check_services_securechannel.c)
ua_add_test(server/check_server_auditing.c)
set_tests_properties(check_server_auditing PROPERTIES TIMEOUT ${UA_ASYNC_TEST_TIMEOUT})
ua_add_test(server/check_server_jobs.c)
ua_add_test(server/check_server_userspace.c)
ua_add_test(server/check_node_inheritance.c)
ua_add_test(server/check_server_utils.c)
ua_add_test(server/check_nodes.c)
ua_add_test(server/check_server_diagnostics.c)
ua_add_test(server/check_server_readwrite.c)
ua_add_test(server/check_server_enum_datatypedefinition.c)
ua_add_test(server/check_server_attr_wrappers.c)
ua_add_test(server/check_services_nodemanagement_callbacks.c)
ua_add_test(server/check_server_ns0_diagnostics.c)
ua_add_test(server/check_server_node_services.c)
ua_add_test(server/check_server_client_readwrite.c)
ua_add_test(server/check_services_attributes_all.c)

if(UA_ENABLE_RBAC)
    ua_add_test(server/check_server_rbac.c)
    ua_add_test(server/check_server_rbac_permissions.c)
    ua_add_test(server/check_server_rbac_client.c)
    ua_add_test(server/check_server_rbac_interlocked.c)
    ua_add_test(server/check_server_rbac_services.c)
endif()

if(UA_ENABLE_SUBSCRIPTIONS)
    ua_add_test(server/check_services_subscriptions_modify.c)
    ua_add_test(server/check_local_monitored_item.c)
    ua_add_test(server/check_datachange_deadband_typekinds.c)
endif()

if(NOT WIN32)
    ua_add_test(server/check_findservers_on_network.c)
    if(UA_ENABLE_MALLOC_SINGLETON AND UA_ENABLE_DRIVER_MDNS_MDNSD)
        ua_add_test(server/check_discovery_mdns_alloc.c)
    endif()
endif()

if(UA_ENABLE_PUBSUB)
    ua_add_test(pubsub/check_pubsub_encoding.c)
    ua_add_test(pubsub/check_pubsub_encoding_custom.c)
    ua_add_test(pubsub/check_pubsub_pds.c)
    ua_add_test(pubsub/check_pubsub_state_machine.c)
    set_tests_properties(check_pubsub_state_machine PROPERTIES TIMEOUT ${UA_ASYNC_TEST_TIMEOUT})
    ua_add_test(pubsub/check_pubsub_state_machine_extra.c)
    ua_add_test(pubsub/check_pubsub_connection_udp.c)
    set_tests_properties(check_pubsub_connection_udp PROPERTIES TIMEOUT ${UA_ASYNC_TEST_TIMEOUT})
    ua_add_test(pubsub/check_pubsub_publish.c)
    ua_add_test(pubsub/check_pubsub_reader_runtime.c)
    ua_add_test(pubsub/check_pubsub_writer_runtime.c)
    ua_add_test(pubsub/check_pubsub_roundtrip.c)
    ua_add_test(pubsub/check_pubsub_sessions.c)
    ua_add_test(pubsub/check_pubsub_reader_configuration.c)
    ua_add_test(pubsub/check_pubsub_creation.c)
    ua_add_test(pubsub/check_pubsub_callbacks.c)
    ua_add_test(pubsub/check_pubsub_get_state.c)
    ua_add_test(pubsub/check_pubsub_udp_unicast.c)
    ua_add_test(pubsub/check_pubsub_publisherid.c)

    #Link libraries for executing subscriber unit test
    ua_add_test(pubsub/check_pubsub_subscribe.c)
    ua_add_test(pubsub/check_pubsub_publishspeed.c)

    ua_add_test(pubsub/check_pubsub_offset.c)
    ua_add_test(pubsub/check_pubsub_stack.c)
    if(UA_ARCHITECTURE_POSIX AND NOT APPLE)
        ua_add_test(pubsub/check_pubsub_custom_state_machine.c)
    endif()

    if(UA_ENABLE_ENCRYPTION)
        ua_add_test(pubsub/check_pubsub_encryption.c)
        ua_add_test(pubsub/check_pubsub_encryption_aes256.c)
        ua_add_test(pubsub/check_pubsub_decryption.c)
        ua_add_test(pubsub/check_pubsub_subscribe_encrypted.c)
        ua_add_test(encryption/check_pubsub_securitypolicy_crypto.c)
        if(UA_ENABLE_PUBSUB_SKS)
            ua_add_test(pubsub/check_pubsub_sks_keystorage.c)
            ua_add_test(pubsub/check_pubsub_sks_push.c)
            ua_add_test(pubsub/check_pubsub_sks_pull.c)
            ua_add_test(pubsub/check_pubsub_sks_securitygroups.c)
            ua_add_test(pubsub/check_pubsub_sks_client.c)
        endif()
    endif()

    ua_add_test(pubsub/check_pubsub_subscribe_msgrcvtimeout.c)

    if(${CMAKE_SYSTEM_NAME} STREQUAL "Linux")
        ua_add_test(pubsub/check_pubsub_connection_ethernet.c)
        ua_add_test(pubsub/check_pubsub_publish_ethernet.c)
        set_tests_properties(check_pubsub_publish_ethernet PROPERTIES
                             SKIP_RETURN_CODE 77 TIMEOUT ${UA_ASYNC_TEST_TIMEOUT})
        #ua_add_test(pubsub/check_pubsub_connection_ethernet_etf.c)
        #ua_add_test(pubsub/check_pubsub_publish_ethernet_etf.c)
        #ua_add_test(pubsub/check_pubsub_connection_xdp.c)
    endif()

    if(UA_ENABLE_PUBSUB_INFORMATIONMODEL)
        ua_add_test(pubsub/check_pubsub_informationmodel.c)
        ua_add_test(pubsub/check_pubsub_informationmodel_methods.c)
    endif()
    if(UA_ENABLE_MQTT)
        ua_add_test(pubsub/check_pubsub_connection_mqtt.c MQTT_BROKER)
        set_tests_properties(check_pubsub_connection_mqtt PROPERTIES TIMEOUT ${UA_ASYNC_TEST_TIMEOUT})
        ua_add_test(pubsub/check_pubsub_mqtt.c MQTT_BROKER)
    endif()
    if(UA_ENABLE_PUBSUB_FILE_CONFIG)
        ua_add_test(pubsub/check_pubsub_configuration.c)
        ua_add_test(pubsub/check_pubsub_activation.c)
        ua_add_test(pubsub/check_pubsub_configuration_lifecycle.c)
        ua_add_test(pubsub/check_pubsub_configuration_update.c)
        if(UA_ENABLE_DRIVER_FILE_TRANSFER AND UA_ENABLE_PUBSUB_INFORMATIONMODEL AND
           UA_NAMESPACE_ZERO STREQUAL "FULL")
            ua_add_test(pubsub/check_pubsub_configuration_driver.c)
        endif()
        target_compile_definitions(check_pubsub_configuration PRIVATE
            UA_TEST_PUBSUB_CONFIG_DIR="${CMAKE_CURRENT_SOURCE_DIR}/pubsub/")
        if(TARGET server_pubsub_file_configuration AND UNIX AND NOT CMAKE_CROSSCOMPILING)
            add_test(NAME check_pubsub_file_example
                     COMMAND ${Python3_EXECUTABLE}
                             ${CMAKE_CURRENT_SOURCE_DIR}/pubsub/check_pubsub_file_example.py
                             $<TARGET_FILE:server_pubsub_file_configuration>)
            set_tests_properties(check_pubsub_file_example PROPERTIES RUN_SERIAL TRUE TIMEOUT 60)
        endif()
    endif()
endif()

ua_add_test(server/check_server_readspeed.c)
ua_add_test(server/check_server_speed_addnodes.c)

if(UA_ENABLE_SUBSCRIPTIONS)
    ua_add_test(server/check_server_monitoringspeed.c)
endif()

if(UA_ENABLE_SUBSCRIPTIONS_EVENTS AND UA_NAMESPACE_ZERO STREQUAL "FULL")
    ua_add_test(server/check_server_alarmsconditions.c)
endif()

if(UA_ENABLE_DRIVER_FILE_TRANSFER AND UA_GENERATED_NAMESPACE_ZERO)
    ua_add_test(server/check_server_filetransfer.c)
    ua_add_test(client/check_client_filetransfer.c)
    set_tests_properties(check_client_filetransfer PROPERTIES TIMEOUT ${UA_ASYNC_TEST_TIMEOUT})
endif()

# Single-threaded counterpart of check_server_asyncop.c, built in every configuration
ua_add_test(server/check_server_asyncop_singlethreaded.c)

ua_add_test(server/check_server_reverseconnect.c)
set_tests_properties(check_server_reverseconnect PROPERTIES TIMEOUT ${UA_ASYNC_TEST_TIMEOUT})

# Test Client

ua_add_test(client/check_client.c)
set_tests_properties(check_client PROPERTIES TIMEOUT ${UA_ASYNC_TEST_TIMEOUT})
ua_add_test(client/check_client_http_protocol.c)
ua_add_test(client/check_client_config_coverage.c)
ua_add_test(client/check_client_lifecycle_coverage.c)
ua_add_test(client/check_client_discovery.c)
ua_add_test(client/check_activateSession.c)
ua_add_test(client/check_activateSessionAsync.c)
ua_add_test(client/check_client_securechannel.c)
set_tests_properties(check_client_securechannel PROPERTIES TIMEOUT ${UA_ASYNC_TEST_TIMEOUT})
ua_add_test(client/check_client_async.c)
set_tests_properties(check_client_async PROPERTIES TIMEOUT ${UA_ASYNC_TEST_TIMEOUT})
ua_add_test(client/check_client_async_read.c)
set_tests_properties(check_client_async_read PROPERTIES TIMEOUT ${UA_ASYNC_TEST_TIMEOUT})
ua_add_test(client/check_client_async_connect.c)
set_tests_properties(check_client_async_connect PROPERTIES TIMEOUT ${UA_ASYNC_TEST_TIMEOUT})
ua_add_test(client/check_client_highlevel.c)
ua_add_test(check_client_highlevel_read.c)
ua_add_test(check_client_highlevel_write.c)
ua_add_test(client/check_client_highlevel_readwrite.c)

if(UA_ENABLE_SUBSCRIPTIONS)
    ua_add_test(client/check_client_subscriptions.c)
    set_tests_properties(check_client_subscriptions PROPERTIES TIMEOUT ${UA_ASYNC_TEST_TIMEOUT})
    ua_add_test(client/check_client_subscriptions_datachange.c)
    ua_add_test(client/check_subscriptionWithactivateSession.c)
    ua_add_test(client/check_client_reconnect.c)
    set_tests_properties(check_client_reconnect PROPERTIES TIMEOUT ${UA_ASYNC_TEST_TIMEOUT})
endif()

if(UA_ENABLE_HISTORIZING)
    ua_add_test(client/check_client_historical_data.c)
endif()

# Test Encryption and Authentication

# Always-on coverage of the accept-all certificate group fallback (built into
# every variant including the no-encryption build).
ua_add_test(encryption/check_certificategroup_none.c)

if(UA_ENABLE_ENCRYPTION)
    ua_add_test(encryption/check_encryptedsecret.c)
    ua_add_test(client/check_client_encryption.c)
    ua_add_test(encryption/check_crl_validation.c)
    ua_add_test(encryption/check_cert_validation_client_response.c)
    ua_add_test(encryption/check_ca_chain.c)
    ua_add_test(encryption/check_crypto_coverage.c)
    ua_add_test(server/check_server_getendpoints.c)

    if(UA_ENABLE_ENCRYPTION_OPENSSL OR UA_ENABLE_ENCRYPTION_MBEDTLS)
        ua_add_test(client/check_client_authentication.c)
    else()
        MESSAGE(WARNING "Certificate authentication with LibreSSL as crypto backend is not supported.")
    endif()

    ua_add_test(server/check_discovery.c)
    set_tests_properties(check_discovery PROPERTIES TIMEOUT ${UA_ASYNC_TEST_TIMEOUT})

    if(UA_ENABLE_DRIVER_GDS_RECEIVER)
        ua_add_test(encryption/check_gds_informationmodel.c)
        if(UA_ENABLE_MALLOC_SINGLETON)
            ua_add_test(encryption/check_gds_transaction_alloc.c)
            target_include_directories(check_gds_transaction_alloc PRIVATE
                                       ${PROJECT_SOURCE_DIR}/drivers/gds_receiver)
        endif()
        ua_add_test(encryption/check_gds_common.c)
        target_include_directories(check_gds_common PRIVATE
                                   ${PROJECT_SOURCE_DIR}/drivers/gds_common)
    endif()
endif()

if(UA_ENABLE_DRIVER_MDNS_MDNSD OR UA_ENABLE_DRIVER_MDNS_AVAHI)
    ua_add_test(server/check_discovery_mdnsd.c)
    set_tests_properties(check_discovery_mdnsd PROPERTIES TIMEOUT ${UA_ASYNC_TEST_TIMEOUT})
    if(NOT MSVC)
        target_compile_options(check_discovery_mdnsd PRIVATE
            -Wno-variadic-macros)
    endif()
endif()

if(UA_ENABLE_ENCRYPTION_MBEDTLS)
    ua_add_test(encryption/check_encryption_basic128rsa15.c)
    ua_add_test(encryption/check_encryption_basic256.c)
    ua_add_test(encryption/check_encryption_basic256sha256.c)
    ua_add_test(encryption/check_server_config_default.c)
    ua_add_test(encryption/check_encryption_basic256sha256_with_config.c)
    ua_add_test(encryption/check_encryption_aes128sha256rsaoaep.c)
    ua_add_test(encryption/check_encryption_aes256sha256rsapss.c)
    ua_add_test(encryption/check_username_connect_none.c)
    ua_add_test(encryption/check_encryption_key_password.c)
    ua_add_test(encryption/check_cert_generation.c)
    ua_add_test(encryption/check_cert_generation_time.c)
    if(UA_ENABLE_DRIVER_GDS_RECEIVER)
        ua_add_test(encryption/check_csr_generation.c)
        ua_add_test(encryption/check_gds_csr_key.c)
        ua_add_test(encryption/check_update_certificate.c)
        ua_add_test(encryption/check_gds_receiver_lifecycle.c)
        ua_add_test(encryption/check_gds_trustlist.c)
        if(MBEDTLS_VERSION_MAJOR GREATER_EQUAL 3)
            ua_add_test(encryption/check_gds_receiver_ecc.c)
        endif()
    endif()
    ua_add_test(encryption/check_update_trustlist.c)
    ua_add_test(encryption/check_certificategroup.c)
    ua_add_test(encryption/check_securitypolicy_crypto.c)
endif()

if(UA_ENABLE_ENCRYPTION_OPENSSL OR UA_ENABLE_ENCRYPTION_LIBRESSL)
    ua_add_test(encryption/check_encryption_basic128rsa15.c)
    ua_add_test(encryption/check_encryption_basic256.c)
    ua_add_test(encryption/check_encryption_basic256sha256.c)
    ua_add_test(encryption/check_server_config_default.c)
    ua_add_test(encryption/check_encryption_basic256sha256_with_config.c)
    ua_add_test(encryption/check_encryption_aes128sha256rsaoaep.c)
    ua_add_test(encryption/check_encryption_aes256sha256rsapss.c)
    ua_add_test(encryption/check_encryption_key_password.c)
    ua_add_test(encryption/check_cert_generation.c)
    if(UA_ENABLE_DRIVER_GDS_RECEIVER)
        ua_add_test(encryption/check_csr_generation.c)
        ua_add_test(encryption/check_gds_csr_key.c)
        ua_add_test(encryption/check_update_certificate.c)
        ua_add_test(encryption/check_gds_receiver_lifecycle.c)
        ua_add_test(encryption/check_gds_trustlist.c)
        ua_add_test(encryption/check_gds_receiver_ecc.c)
    endif()
    ua_add_test(encryption/check_update_trustlist.c)
    ua_add_test(encryption/check_username_connect_none.c)
    ua_add_test(encryption/check_certificategroup.c)
    ua_add_test(encryption/check_securitypolicy_crypto.c)
endif()

if(UA_ENABLE_ENCRYPTION_OPENSSL OR UA_ENABLE_ENCRYPTION_LIBRESSL OR
   (UA_ENABLE_ENCRYPTION_MBEDTLS AND MBEDTLS_VERSION_MAJOR GREATER_EQUAL 3))
    ua_add_test(encryption/check_hmac_verify_constanttime.c)
    if(UA_ENABLE_ENCRYPTION_MBEDTLS)
        target_include_directories(check_hmac_verify_constanttime PRIVATE
                                   ${PROJECT_SOURCE_DIR}/plugins/crypto/mbedtls)
    else()
        target_include_directories(check_hmac_verify_constanttime PRIVATE
                                   ${PROJECT_SOURCE_DIR}/plugins/crypto/openssl)
    endif()
endif()

if(UA_ENABLE_ENCRYPTION_OPENSSL OR
   (UA_ENABLE_ENCRYPTION_MBEDTLS AND MBEDTLS_VERSION_MAJOR GREATER_EQUAL 3))
    ua_add_test(encryption/check_encryption_eccnistp256.c)
endif()

# The AEAD ECC policies (AesGcm / ChaChaPoly) are implemented only in the
# OpenSSL backend, so their tests are OpenSSL-only.
if(UA_ENABLE_ENCRYPTION_OPENSSL)
    ua_add_test(encryption/check_openssl_aead.c)
    target_include_directories(check_openssl_aead PRIVATE
                               ${PROJECT_SOURCE_DIR}/plugins/crypto/openssl)
    ua_add_test(encryption/check_encryption_eccnistp256_aesgcm.c)
    set_tests_properties(check_encryption_eccnistp256_aesgcm PROPERTIES TIMEOUT ${UA_ASYNC_TEST_TIMEOUT})
    ua_add_test(encryption/check_encryption_eccnistp256_chachapoly.c)
    set_tests_properties(check_encryption_eccnistp256_chachapoly PROPERTIES TIMEOUT ${UA_ASYNC_TEST_TIMEOUT})
    ua_add_test(encryption/check_encryption_ecc_aead.c)
    set_tests_properties(check_encryption_ecc_aead PROPERTIES TIMEOUT ${UA_ASYNC_TEST_TIMEOUT})
endif()

if(UA_ENABLE_ENCRYPTION_OPENSSL OR
   (UA_ENABLE_ENCRYPTION_MBEDTLS AND MBEDTLS_VERSION_MAJOR GREATER_EQUAL 3))
    ua_add_test(encryption/check_encryption_ecc.c)
endif()

if(UA_ENABLE_ENCRYPTION_OPENSSL OR
   (UA_ENABLE_ENCRYPTION_MBEDTLS AND MBEDTLS_VERSION_MAJOR GREATER_EQUAL 3))
    ua_add_test(encryption/check_ecc_config.c)
endif()

# Tests for Nodeset Compiler
add_subdirectory(nodeset-compiler)

# Tests for Nodeset Loader
add_subdirectory(nodeset-loader)

# Tests for interfaces
if(UA_NAMESPACE_ZERO STREQUAL "FULL")
    ua_add_test(server/check_interfaces.c EXTRASOURCES ${NODESET_COMPILER_OUTPUT_DIR}/namespace_tests_interfaces_generated.c)
    target_include_directories(check_interfaces PRIVATE ${NODESET_COMPILER_OUTPUT_DIR})
    ua_add_test(server/check_server_ns0_serverconfiguration.c)
    target_compile_definitions(check_server_ns0_serverconfiguration PRIVATE
        UA_SERVERCAPABILITIES_CSV="${UA_SCHEMA_DIR}/ServerCapabilities.csv")
endif()

# The replay implementation is available only for 64-bit Linux builds with
# libpcap (see test_plugin_sources above).
if(${CMAKE_SYSTEM_NAME} STREQUAL "Linux" AND NOT UA_FORCE_32BIT AND
   PCAP_INCLUDE_DIR)
    ua_add_test(network_replay/check_network_replay.c)
    target_compile_definitions(check_network_replay PRIVATE
        UA_TEST_PCAP_DIR="${CMAKE_CURRENT_SOURCE_DIR}/network_replay/")
endif()

# Cross-SDK interoperability test binaries (standalone, no check framework)
if(UA_BUILD_INTEROP_TESTS)
    if(UA_ENABLE_JSON_ENCODING AND NOT TARGET check_interop_json)
        add_executable(check_interop_json
            interop/json/check_interop_json.c
            $<TARGET_OBJECTS:open62541-object>
            $<TARGET_OBJECTS:open62541-plugins>)
        target_link_libraries(check_interop_json ${LIBS})
        set_target_properties(check_interop_json PROPERTIES
            FOLDER "tests"
            RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin/tests")
    endif()
    if(NOT TARGET interop_server)
        add_executable(interop_server
            interop/interop_server.c
            interop/common/interop_server_common.c
            $<TARGET_OBJECTS:open62541-object>
            $<TARGET_OBJECTS:open62541-plugins>)
        target_link_libraries(interop_server ${LIBS})
        set_target_properties(interop_server PROPERTIES
            FOLDER "tests"
            RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin/tests")
    endif()
    if(NOT TARGET check_interop_client)
        add_executable(check_interop_client
            interop/check_interop_client.c
            interop/common/interop_client_common.c
            $<TARGET_OBJECTS:open62541-object>
            $<TARGET_OBJECTS:open62541-plugins>)
        target_link_libraries(check_interop_client ${LIBS})
        set_target_properties(check_interop_client PROPERTIES
            FOLDER "tests"
            RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin/tests")
    endif()
    if(UA_ENABLE_LWS AND NOT TARGET interop_server_wss)
        add_executable(interop_server_wss
            interop/websocket/interop_server_wss.c
            interop/common/interop_server_common.c
            $<TARGET_OBJECTS:open62541-object>
            $<TARGET_OBJECTS:open62541-plugins>)
        target_link_libraries(interop_server_wss ${LIBS})
        set_target_properties(interop_server_wss PROPERTIES
            FOLDER "tests"
            RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin/tests")
    endif()
    if(UA_ENABLE_LWS AND NOT TARGET interop_server_https)
        add_executable(interop_server_https
            interop/http/interop_server_https.c
            interop/common/interop_server_common.c
            $<TARGET_OBJECTS:open62541-object>
            $<TARGET_OBJECTS:open62541-plugins>)
        target_link_libraries(interop_server_https ${LIBS})
        set_target_properties(interop_server_https PROPERTIES
            FOLDER "tests"
            RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin/tests")
    endif()
    if(UA_ENABLE_LWS AND NOT TARGET check_interop_client_https)
        add_executable(check_interop_client_https
            interop/http/check_interop_client_https.c
            $<TARGET_OBJECTS:open62541-object>
            $<TARGET_OBJECTS:open62541-plugins>)
        target_link_libraries(check_interop_client_https ${LIBS})
        set_target_properties(check_interop_client_https PROPERTIES
            FOLDER "tests"
            RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin/tests")
    endif()
    if(UA_ENABLE_LWS AND NOT TARGET check_interop_client_wss)
        add_executable(check_interop_client_wss
            interop/websocket/check_interop_client_wss.c
            interop/common/interop_client_common.c
            $<TARGET_OBJECTS:open62541-object>
            $<TARGET_OBJECTS:open62541-plugins>)
        target_link_libraries(check_interop_client_wss ${LIBS})
        set_target_properties(check_interop_client_wss PROPERTIES
            FOLDER "tests"
            RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin/tests")
    endif()
endif()

set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS
    "${CMAKE_CURRENT_SOURCE_DIR}/companion/catalog.txt")
# A single inventory drives the runtime loader and compiled companion tests.
file(STRINGS "${CMAKE_CURRENT_SOURCE_DIR}/companion/catalog.txt" companion_files REGEX "^(nodeset|profile) ")
set(companion_header "")
foreach(entry IN LISTS companion_files)
    string(REGEX REPLACE "^[^ ]+ " "" path "${entry}")
    string(APPEND companion_header "    OPEN62541_NODESET_DIR \"${path}\",\n")
endforeach()
file(MAKE_DIRECTORY "${PROJECT_BINARY_DIR}/src_generated/tests")
file(WRITE "${PROJECT_BINARY_DIR}/src_generated/tests/companion_models.h" "${companion_header}")
option(UA_BUILD_COMPANION_TESTS "Build individual and combined compiled companion-spec tests" OFF)
if(UA_BUILD_COMPANION_TESTS)
    if(NOT UA_NAMESPACE_ZERO STREQUAL "FULL" OR NOT UA_ENABLE_XML_ENCODING)
        message(FATAL_ERROR "Companion tests require FULL namespace zero and XML encoding")
    endif()
    add_subdirectory(companion)
endif()
