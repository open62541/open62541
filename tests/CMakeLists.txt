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
    list(APPEND LIBS subunit)
endif()
include_directories(${CHECK_INCLUDE_DIRS})
link_directories(${CHECK_LIBRARY_DIRS})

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
include_directories("${PROJECT_BINARY_DIR}/../plugins")

if(UA_ARCHITECTURE_LWIP)
    # lwip includes
    include_directories(${LWIP_INCLUDE_DIRS})
endif()

if(UA_ENABLE_ENCRYPTION_MBEDTLS)
    # mbedtls includes
    include_directories(${MBEDTLS_INCLUDE_DIRS})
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
    list(APPEND test_plugin_sources
                ${PROJECT_SOURCE_DIR}/tests/testing-plugins/testing_networklayers_pcap.c)
    list(APPEND LIBS pcap)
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
# This also requires to disable the phtread cache with no-nptl-pthread-stackcache
#
# --track-fds=yes was removed: with valgrind 3.26 it triggers
# --error-exitcode=1 on every test that has check-library tmp files
# open at exit. The valgrind_check_error.py script still tolerates
# the track-fds block if it is present (in case a user adds it back
# locally), but the matrix build no longer needs it.
set(VALGRIND_FLAGS --quiet --trace-children=yes --leak-check=full --run-libc-freeres=yes --sim-hints=no-nptl-pthread-stackcache)
macro(add_test_valgrind TEST_NAME)
    if(UA_ENABLE_UNIT_TESTS_MEMCHECK)
        if(MSVC)
            add_test(${TEST_NAME} ${TEST_LAUNCHER} drmemory -batch -exit_code_if_errors 1 -results_to_stderr -summary -- ${ARGN})
        else()
            set(VALGRIND_LOG ${TESTS_BINARY_DIR}/${TEST_NAME}.log)
            set(VALGRIND_CMD valgrind --error-exitcode=1 --suppressions=${PROJECT_SOURCE_DIR}/tests/valgrind_suppressions.supp ${VALGRIND_FLAGS} --log-file=${VALGRIND_LOG} ${ARGN})
            add_test(${TEST_NAME} ${TEST_LAUNCHER} ${Python3_EXECUTABLE} ${PROJECT_SOURCE_DIR}/tests/valgrind_check_error.py ${VALGRIND_LOG} ${VALGRIND_CMD})
        endif()
    else()
        add_test(${TEST_NAME} ${TEST_LAUNCHER} ${ARGN})
    endif()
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
    set(multiValueArgs EXTRASOURCES EXTRALIBS)
    cmake_parse_arguments(arg "${options}" "${oneValueArgs}" "${multiValueArgs}" ${ARGN})

    add_executable(${TEST_NAME} ${test_path_relative} ${arg_EXTRASOURCES} $<TARGET_OBJECTS:open62541-object> $<TARGET_OBJECTS:open62541-plugins> $<TARGET_OBJECTS:open62541-testplugins>)
    add_dependencies(${TEST_NAME} open62541-testplugins)
    target_link_libraries(${TEST_NAME} ${LIBS} ${arg_EXTRALIBS})
    target_compile_definitions(${TEST_NAME} PRIVATE -DUA_UNITTEST)
    set_target_properties(${TEST_NAME} PROPERTIES FOLDER "tests")
    if(arg_MQTT_BROKER)
        set(TEST_LAUNCHER ${Python3_EXECUTABLE} ${PROJECT_SOURCE_DIR}/tests/mqtt_broker.py --)
    else()
        set(TEST_LAUNCHER)
    endif()
    add_test_valgrind(${TEST_NAME} ${TESTS_BINARY_DIR}/${TEST_NAME})
endfunction()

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
    ua_add_test(server/check_json_config.c)
    if(UA_ENABLE_ENCRYPTION)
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
ua_add_test(check_types_datetime.c)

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
ua_add_test(check_eventloop_udp.c)

if(${CMAKE_SYSTEM_NAME} STREQUAL "Linux" AND NOT UA_ARCHITECTURE_LWIP)
    ua_add_test(check_eventloop_interrupt.c)
endif()

if(${CMAKE_SYSTEM_NAME} STREQUAL "Linux" AND NOT UA_ARCHITECTURE_LWIP AND NOT UA_ENABLE_UNIT_TESTS_MEMCHECK)
    # Requires raw socket capability, currently not possible with valgrind
    ua_add_test(check_eventloop_eth.c)
endif()

if(UA_ENABLE_MQTT)
    ua_add_test(check_eventloop_mqtt.c MQTT_BROKER)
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
    if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
        # Exercise initialization in the same clock tick on every run.
        target_link_options(check_mt_random PRIVATE "LINKER:--wrap=UA_DateTime_now")
        target_compile_definitions(check_mt_random PRIVATE UA_TEST_WRAP_DATETIME_NOW)
    endif()
    ua_add_test(server/check_server_asyncop.c)
endif()

if(UA_ENABLE_METHODCALLS)
    ua_add_test(server/check_services_call.c)
    ua_add_test(server/check_services_method_coverage.c)
endif()

if(UA_ENABLE_SUBSCRIPTIONS)
    ua_add_test(server/check_services_subscriptions.c)
ua_add_test(server/check_subscription_publishqueue.c)
    ua_add_test(server/check_monitoreditem_filter.c)
    if(UA_ENABLE_SUBSCRIPTIONS_EVENTS)
        ua_add_test(server/check_subscription_events.c)
        ua_add_test(server/check_subscription_events_local.c)
        ua_add_test(server/check_subscription_event_filter.c)
        ua_add_test(server/check_subscription_event_filter_cast.c)
    endif()
endif()

ua_add_test(server/check_nodestore.c)

if(UA_ENABLE_HISTORIZING)
    ua_add_test(server/check_server_historical_data.c)
    ua_add_test(server/check_server_historical_data_circular.c)
endif()

ua_add_test(server/check_session.c)
ua_add_test(server/check_session_errorpaths.c)
ua_add_test(server/check_session_authtoken_rng.c)
ua_add_test(server/check_server.c)
ua_add_test(server/check_server_utils_coverage.c)
ua_add_test(server/check_services_securechannel.c)
ua_add_test(server/check_server_auditing.c)
ua_add_test(server/check_server_jobs.c)
ua_add_test(server/check_server_userspace.c)
ua_add_test(server/check_node_inheritance.c)
ua_add_test(server/check_server_utils.c)
ua_add_test(server/check_nodes.c)
ua_add_test(server/check_server_diagnostics.c)
ua_add_test(server/check_server_readwrite.c)
ua_add_test(server/check_server_attr_wrappers.c)
ua_add_test(server/check_services_nodemanagement_callbacks.c)
ua_add_test(server/check_server_ns0_diagnostics.c)
ua_add_test(server/check_server_node_services.c)
ua_add_test(server/check_server_client_readwrite.c)
ua_add_test(server/check_services_attributes_all.c)

if(UA_ENABLE_SUBSCRIPTIONS)
    ua_add_test(server/check_services_subscriptions_modify.c)
    ua_add_test(server/check_local_monitored_item.c)
ua_add_test(server/check_datachange_deadband_typekinds.c)
endif()

if(UA_ENABLE_DISCOVERY AND UA_ENABLE_DISCOVERY_MULTICAST AND NOT WIN32)
    ua_add_test(server/check_findservers_on_network.c)
    if(UA_ENABLE_MALLOC_SINGLETON AND UA_ENABLE_DISCOVERY_MULTICAST_MDNSD)
        ua_add_test(server/check_discovery_mdns_alloc.c)
        target_include_directories(check_discovery_mdns_alloc PRIVATE
                                   "${PROJECT_BINARY_DIR}/src_generated/mdnsd")
    endif()
    target_include_directories(check_findservers_on_network PRIVATE
                               "${PROJECT_BINARY_DIR}/src_generated/mdnsd")
endif()

if(UA_ENABLE_PUBSUB)
    ua_add_test(pubsub/check_pubsub_encoding.c)
    ua_add_test(pubsub/check_pubsub_encoding_custom.c)
    ua_add_test(pubsub/check_pubsub_pds.c)
    ua_add_test(pubsub/check_pubsub_state_machine.c)
    ua_add_test(pubsub/check_pubsub_state_machine_extra.c)
    ua_add_test(pubsub/check_pubsub_connection_udp.c)
    ua_add_test(pubsub/check_pubsub_publish.c)
    ua_add_test(pubsub/check_pubsub_get_state.c)
    ua_add_test(pubsub/check_pubsub_udp_unicast.c)
    ua_add_test(pubsub/check_pubsub_publisherid.c)

    #Link libraries for executing subscriber unit test
    ua_add_test(pubsub/check_pubsub_subscribe.c)
    ua_add_test(pubsub/check_pubsub_publishspeed.c)

    ua_add_test(pubsub/check_pubsub_offset.c)
    ua_add_test(pubsub/check_pubsub_stack.c)
    if(UA_ARCHITECTURE_POSIX)
        ua_add_test(pubsub/check_pubsub_custom_state_machine.c)
    endif()

    if(UA_ENABLE_ENCRYPTION_MBEDTLS)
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
        ua_add_test(pubsub/check_pubsub_mqtt.c MQTT_BROKER)
    endif()
    if(UA_ENABLE_PUBSUB_FILE_CONFIG)
        ua_add_test(pubsub/check_pubsub_configuration.c)
    endif()
endif()

ua_add_test(server/check_server_readspeed.c)
ua_add_test(server/check_server_speed_addnodes.c)

if(UA_ENABLE_SUBSCRIPTIONS)
    ua_add_test(server/check_server_monitoringspeed.c)
endif()

if(UA_ENABLE_SUBSCRIPTIONS_ALARMS_CONDITIONS)
    ua_add_test(server/check_server_alarmsconditions.c)
endif()

if(UA_ENABLE_ASYNCOPERATIONS)
    ua_add_test(server/check_server_asyncop.c)
endif()

ua_add_test(server/check_server_reverseconnect.c)

# Test Client

ua_add_test(client/check_client.c)
ua_add_test(client/check_client_config_coverage.c)
ua_add_test(client/check_client_lifecycle_coverage.c)
ua_add_test(client/check_client_discovery.c)
ua_add_test(client/check_activateSession.c)
ua_add_test(client/check_activateSessionAsync.c)
ua_add_test(client/check_client_securechannel.c)
ua_add_test(client/check_client_async.c)
ua_add_test(client/check_client_async_read.c)
ua_add_test(client/check_client_async_connect.c)
ua_add_test(client/check_client_highlevel.c)
ua_add_test(check_client_highlevel_read.c)
ua_add_test(check_client_highlevel_write.c)
ua_add_test(client/check_client_highlevel_readwrite.c)

if(UA_ENABLE_SUBSCRIPTIONS)
    ua_add_test(client/check_client_subscriptions.c)
    ua_add_test(client/check_client_subscriptions_datachange.c)
    ua_add_test(client/check_subscriptionWithactivateSession.c)
    ua_add_test(client/check_client_reconnect.c)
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

    if(UA_ENABLE_DISCOVERY)
        ua_add_test(server/check_discovery.c)
    endif()

    if(UA_ENABLE_GDS_PUSHMANAGEMENT)
        ua_add_test(encryption/check_gds_informationmodel.c)
    endif()
endif()

if(UA_ENABLE_ENCRYPTION_MBEDTLS)
    ua_add_test(encryption/check_encryption_basic128rsa15.c)
    ua_add_test(encryption/check_encryption_basic256.c)
    ua_add_test(encryption/check_encryption_basic256sha256.c)
    ua_add_test(encryption/check_encryption_basic256sha256_with_config.c)
    ua_add_test(encryption/check_encryption_aes128sha256rsaoaep.c)
    ua_add_test(encryption/check_encryption_aes256sha256rsapss.c)
    ua_add_test(encryption/check_username_connect_none.c)
    ua_add_test(encryption/check_encryption_key_password.c)
    ua_add_test(encryption/check_cert_generation.c)
    ua_add_test(encryption/check_csr_generation.c)
    ua_add_test(encryption/check_update_certificate.c)
    ua_add_test(encryption/check_update_trustlist.c)
    ua_add_test(encryption/check_certificategroup.c)
    ua_add_test(encryption/check_securitypolicy_crypto.c)
endif()

if(UA_ENABLE_MALLOC_SINGLETON AND
   (UA_ENABLE_ENCRYPTION_MBEDTLS OR UA_ENABLE_ENCRYPTION_OPENSSL))
    ua_add_test(encryption/check_gds_transaction_alloc.c)
endif()

if(UA_ENABLE_ENCRYPTION_OPENSSL OR UA_ENABLE_ENCRYPTION_LIBRESSL)
    ua_add_test(encryption/check_encryption_basic128rsa15.c)
    ua_add_test(encryption/check_encryption_basic256.c)
    ua_add_test(encryption/check_encryption_basic256sha256.c)
    ua_add_test(encryption/check_encryption_basic256sha256_with_config.c)
    ua_add_test(encryption/check_encryption_aes128sha256rsaoaep.c)
    ua_add_test(encryption/check_encryption_aes256sha256rsapss.c)
    ua_add_test(encryption/check_encryption_key_password.c)
    ua_add_test(encryption/check_cert_generation.c)
    ua_add_test(encryption/check_csr_generation.c)
    ua_add_test(encryption/check_update_certificate.c)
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
    ua_add_test(encryption/check_encryption_eccnistp256_aesgcm.c)
    ua_add_test(encryption/check_encryption_eccnistp256_chachapoly.c)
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
if(UA_ENABLE_NODESETLOADER)
    add_subdirectory(nodeset-loader)
endif()

# Tests for interfaces
if(UA_NAMESPACE_ZERO STREQUAL "FULL")
    ua_add_test(server/check_interfaces.c EXTRASOURCES ${NODESET_COMPILER_OUTPUT_DIR}/namespace_tests_interfaces_generated.c)
    target_include_directories(check_interfaces PRIVATE ${NODESET_COMPILER_OUTPUT_DIR})
endif()

# Only do the network replay test for 64bit builds, as there is a bug in the Debian multi-arch installation
if(${CMAKE_SYSTEM_NAME} STREQUAL "Linux" AND NOT UA_FORCE_32BIT)
    ua_add_test(network_replay/check_network_replay.c)
endif()

# Cross-SDK interoperability test binaries (standalone, no check framework)
if(UA_BUILD_INTEROP_TESTS)
    if(NOT TARGET interop_server)
        add_executable(interop_server interop/interop_server.c
            $<TARGET_OBJECTS:open62541-object>
            $<TARGET_OBJECTS:open62541-plugins>)
        target_link_libraries(interop_server ${LIBS})
        set_target_properties(interop_server PROPERTIES
            FOLDER "tests"
            RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin/tests")
    endif()
    if(NOT TARGET check_interop_client)
        add_executable(check_interop_client interop/check_interop_client.c
            $<TARGET_OBJECTS:open62541-object>
            $<TARGET_OBJECTS:open62541-plugins>)
        target_link_libraries(check_interop_client ${LIBS})
        set_target_properties(check_interop_client PROPERTIES
            FOLDER "tests"
            RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin/tests")
    endif()
endif()
