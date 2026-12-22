# restrict outdated cmake versions
cmake_minimum_required(VERSION 3.16)

# set version numbers
set(APP_VERSION_MAJOR 1)
set(APP_VERSION_MINOR 5)
set(APP_VERSION_BUILD 0)

# set project name
set(PROJECT_NAME netcom)

# options for message limits
set(MAXIMUM_MESSAGE_SIZE 65536)
set(MAXIMUM_FRAME_COUNT 8)
set(MAXIMUM_ARRAY_SIZE 4096)
set(MAXIMUM_MAP_SIZE 64)
set(MAXIMUM_STRING_SIZE 4096)
set(MAXIMUM_BINARY_SIZE 61440)
set(MAXIMUM_EXTENSION_SIZE 16)
set(MAXIMUM_NESTING_DEPTH 8)
set(MAXIMUM_PENDING_REQUESTS 64)

# options for the draft API of libzmq
set(LET_USE_DRAFT_API OFF)

#####################
# DO NOT EDIT BELOW #
#####################

# check if this is the main project
set(NETCOM_IS_MAIN_PROJECT OFF)
if (CMAKE_CURRENT_SOURCE_DIR STREQUAL CMAKE_SOURCE_DIR)
    set(NETCOM_IS_MAIN_PROJECT ON)
endif()

# build options
option(NETCOM_BUILD_BINARIES "Build the binaries in the project" ${NETCOM_IS_MAIN_PROJECT})
option(NETCOM_BUILD_TESTS    "Build the tests in the project"    ${NETCOM_IS_MAIN_PROJECT})

# set project name, C is the language of libsodium and SQLite
project(${PROJECT_NAME} LANGUAGES C CXX)

# get build number
if (DEFINED ENV{GITHUB_RUN_NUMBER})
    set(APP_VERSION_BUILD "$ENV{GITHUB_RUN_NUMBER}")
endif()

# get git hash
if (DEFINED ENV{GITHUB_SHA} AND NETCOM_IS_MAIN_PROJECT)
    set(APP_GIT_HASH "$ENV{GITHUB_SHA}")
else()
    execute_process(
        COMMAND git rev-parse HEAD
        WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}
        OUTPUT_VARIABLE GIT_HASH_OUTPUT
        OUTPUT_STRIP_TRAILING_WHITESPACE
        ERROR_QUIET
    )
    set(APP_GIT_HASH ${GIT_HASH_OUTPUT})
endif()
if (NOT APP_GIT_HASH)
    set(APP_GIT_HASH "unknown")
endif()

# set version numbers
set(APP_VERSION_STRING "${APP_VERSION_MAJOR}.${APP_VERSION_MINOR}.${APP_VERSION_BUILD}")

# use C++ 2017
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

# let the options of the dependencies honor the set() lines
set(CMAKE_POLICY_DEFAULT_CMP0077 NEW)

# let CMake 4 accept the old minimum version of libzmq, older CMake ignores this
set(CMAKE_POLICY_VERSION_MINIMUM 3.5)

# build the libraries of this directory and libsodium as static, libzmq follows BUILD_SHARED and BUILD_STATIC below
set(BUILD_SHARED_LIBS OFF)

# get the small message limits of the small limit test build
if (DEFINED ENV{NETCOM_TEST_SMALL_LIMITS} AND "$ENV{NETCOM_TEST_SMALL_LIMITS}")
    set(MAXIMUM_MESSAGE_SIZE 1024)
    set(MAXIMUM_FRAME_COUNT 4)
    set(MAXIMUM_ARRAY_SIZE 16)
    set(MAXIMUM_MAP_SIZE 8)
    set(MAXIMUM_STRING_SIZE 128)
    set(MAXIMUM_BINARY_SIZE 768)
    set(MAXIMUM_EXTENSION_SIZE 16)
    set(MAXIMUM_NESTING_DEPTH 4)
    set(MAXIMUM_PENDING_REQUESTS 4)
endif()

# get the draft API switch of the draft API test build
if (DEFINED ENV{NETCOM_TEST_DRAFT_API})
    set(LET_USE_DRAFT_API "$ENV{NETCOM_TEST_DRAFT_API}")
endif()

# function to get the switch of a transport test build from its environment variable, OFF when it is not set
function(get_test_build_switch NAME OUTPUT)
    set(${OUTPUT} OFF PARENT_SCOPE)
    if (DEFINED ENV{${NAME}} AND "$ENV{${NAME}}")
        set(${OUTPUT} ON PARENT_SCOPE)
    endif()
endfunction()

# get the switches of the transport test builds
get_test_build_switch(NETCOM_TEST_WEBSOCKET NETCOM_HAVE_WS)
get_test_build_switch(NETCOM_TEST_TLS NETCOM_HAVE_WSS)
get_test_build_switch(NETCOM_TEST_PGM NETCOM_HAVE_PGM)
get_test_build_switch(NETCOM_TEST_NORM NETCOM_HAVE_NORM)
get_test_build_switch(NETCOM_TEST_VMCI NETCOM_HAVE_VMCI)

# let the TLS test build include the WebSocket transport
if (NETCOM_HAVE_WSS)
    set(NETCOM_HAVE_WS ON)
endif()

# let the TLS and NORM test builds use the draft API, their socket options are draft names
if (NETCOM_HAVE_WSS OR NETCOM_HAVE_NORM)
    set(LET_USE_DRAFT_API ON)
endif()

# find the install directories and the thread library
include(GNUInstallDirs)
find_package(Threads REQUIRED)

# set the install directory of the package configuration
set(PACKAGE_DIRECTORY ${CMAKE_INSTALL_LIBDIR}/cmake/${PROJECT_NAME})

# disable the tests of libsodium
set(SODIUM_DISABLE_TESTS ON)
set(SODIUM_MINIMAL OFF)
set(SODIUM_ENABLE_BLOCKING_RANDOM OFF)

# include libsodium through its CMake wrapper
add_subdirectory(${CMAKE_CURRENT_SOURCE_DIR}/dep/libsodium-cmake)

# optimize libsodium in Debug too, its Argon2 hash at -O0 under the sanitizers outlasts the reply timeout of a login
target_compile_options(sodium PRIVATE $<$<CONFIG:Debug>:-O2>)

# let libzmq export its link to libsodium with an installable include directory
set(SODIUM_INCLUDE_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}/dep/libsodium-cmake/libsodium/src/libsodium/include)
set_target_properties(sodium PROPERTIES INTERFACE_INCLUDE_DIRECTORIES
    "$<BUILD_INTERFACE:${SODIUM_INCLUDE_DIRECTORY}>;$<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>"
)
install(TARGETS sodium EXPORT ${PROJECT_NAME}-sodium-targets ARCHIVE DESTINATION ${CMAKE_INSTALL_LIBDIR})
install(DIRECTORY ${SODIUM_INCLUDE_DIRECTORY}/ DESTINATION ${CMAKE_INSTALL_INCLUDEDIR} FILES_MATCHING PATTERN "*.h")
install(EXPORT ${PROJECT_NAME}-sodium-targets DESTINATION ${PACKAGE_DIRECTORY})
export(EXPORT ${PROJECT_NAME}-sodium-targets FILE ${PROJECT_BINARY_DIR}/${PROJECT_NAME}-sodium-targets.cmake)

# let libzmq find the libsodium target instead of searching with pkg-config
file(WRITE ${PROJECT_BINARY_DIR}/modules/Findsodium.cmake
    "set(SODIUM_FOUND TRUE)\n"
    "set(SODIUM_INCLUDE_DIRS ${SODIUM_INCLUDE_DIRECTORY})\n"
    "set(SODIUM_LIBRARIES sodium)\n"
)
list(INSERT CMAKE_MODULE_PATH 0 ${PROJECT_BINARY_DIR}/modules)

# build libzmq as a static library with CURVE and without its tests, tools and documents
set(BUILD_SHARED OFF)
set(BUILD_STATIC ON)
set(BUILD_TESTS OFF)
set(ENABLE_DRAFTS ${LET_USE_DRAFT_API})
set(ENABLE_CURVE ON)
set(WITH_LIBSODIUM ON)
set(WITH_LIBSODIUM_STATIC ON)
set(ENABLE_LIBSODIUM_RANDOMBYTES_CLOSE OFF)
set(ENABLE_WS OFF)
set(WITH_TLS OFF)
set(WITH_LIBBSD OFF)
set(WITH_DOC OFF)
set(WITH_DOCS OFF)
set(WITH_PERF_TOOL OFF)
set(ENABLE_CPACK OFF)
set(ENABLE_PRECOMPILED OFF)

# build libzmq with the WebSocket transport of the WebSocket test build and its builtin SHA1
if (NETCOM_HAVE_WS)
    set(ENABLE_WS ON)
    set(WITH_NSS OFF)
endif()

# build libzmq with the secure WebSocket transport of the TLS test build, libzmq leaves it out when GnuTLS is missing
if (NETCOM_HAVE_WSS)
    set(WITH_TLS ON)
endif()

# write the throw-away certificates of the wss tests and of example 48 into the build directory of the TLS test build
if (NETCOM_HAVE_WSS)
    set(NETCOM_TEST_CERT_DIRECTORY ${PROJECT_BINARY_DIR}/test-certs)
    execute_process(
        COMMAND bash ${CMAKE_CURRENT_SOURCE_DIR}/tools/make_test_certs.sh --out-dir ${NETCOM_TEST_CERT_DIRECTORY}
        RESULT_VARIABLE NETCOM_TEST_CERT_RESULT
    )
    if (NOT NETCOM_TEST_CERT_RESULT EQUAL 0)
        message(FATAL_ERROR "tools/make_test_certs.sh failed, the TLS test build needs openssl")
    endif()
endif()

# build libzmq with the OpenPGM that tools/build_openpgm.sh installed into the build directory of the PGM test build
if (NETCOM_HAVE_PGM)
    set(OPENPGM_PREFIX ${PROJECT_BINARY_DIR}/openpgm)
    if (NOT EXISTS ${OPENPGM_PREFIX}/lib/pkgconfig/openpgm-5.3.pc)
        message(FATAL_ERROR "OpenPGM is missing, run tools/build_openpgm.sh --build-dir ${PROJECT_BINARY_DIR}")
    endif()
    set(WITH_OPENPGM ON)
    set(OPENPGM_PKGCONFIG_NAME openpgm-5.3)
    set(ENV{PKG_CONFIG_PATH} ${OPENPGM_PREFIX}/lib/pkgconfig)
endif()

# build NORM and its protolib of the NORM test build and let libzmq find the NORM target without a search
if (NETCOM_HAVE_NORM)
    set(NORM_CUSTOM_PROTOLIB_VERSION ./protolib CACHE STRING "Use the protolib submodule of NORM" FORCE)
    set(CMAKE_POLICY_DEFAULT_CMP0090 NEW)
    add_subdirectory(${CMAKE_CURRENT_SOURCE_DIR}/dep/norm)
    add_library(norm::norm ALIAS norm)
    file(WRITE ${PROJECT_BINARY_DIR}/modules/Findnorm.cmake
        "set(norm_FOUND TRUE)\n"
    )
    set(WITH_NORM ON)
endif()

# build libzmq with the VMCI header that tools/fetch_vmci_headers.sh wrote into the build directory of the VMCI build
if (NETCOM_HAVE_VMCI)
    set(VMCI_INCLUDE_DIRS ${PROJECT_BINARY_DIR}/vmci)
    if (NOT EXISTS ${VMCI_INCLUDE_DIRS}/vmci_sockets.h)
        message(FATAL_ERROR "The VMCI header is missing, run tools/fetch_vmci_headers.sh --build-dir ${PROJECT_BINARY_DIR}")
    endif()
    set(WITH_VMCI ON)
    set(LIBZMQ_PEDANTIC OFF)
endif()

# let the feature checks of libzmq, which run as strict C11, see the Linux socket options of the system headers
if (CMAKE_SYSTEM_NAME STREQUAL "Linux")
    set(NETCOM_REQUIRED_DEFINITIONS ${CMAKE_REQUIRED_DEFINITIONS})
    list(APPEND CMAKE_REQUIRED_DEFINITIONS -D_GNU_SOURCE)
endif()

# include libzmq
add_subdirectory(${CMAKE_CURRENT_SOURCE_DIR}/dep/libzmq)

# restore the definitions of the feature checks that follow
if (CMAKE_SYSTEM_NAME STREQUAL "Linux")
    set(CMAKE_REQUIRED_DEFINITIONS ${NETCOM_REQUIRED_DEFINITIONS})
endif()

# check the CURVE security of libzmq
get_directory_property(LIBZMQ_HAVE_CURVE DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}/dep/libzmq DEFINITION ZMQ_HAVE_CURVE)
if (NOT LIBZMQ_HAVE_CURVE)
    message(FATAL_ERROR "libzmq was configured without CURVE, check that libsodium is found")
endif()

# get the version of libzmq
get_directory_property(LIBZMQ_VERSION_MAJOR DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}/dep/libzmq DEFINITION ZMQ_VERSION_MAJOR)
get_directory_property(LIBZMQ_VERSION_MINOR DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}/dep/libzmq DEFINITION ZMQ_VERSION_MINOR)
get_directory_property(LIBZMQ_VERSION_PATCH DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}/dep/libzmq DEFINITION ZMQ_VERSION_PATCH)

# check the secure WebSocket transport of libzmq, it exists only when the TLS test build found GnuTLS
get_directory_property(LIBZMQ_HAVE_WSS DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}/dep/libzmq DEFINITION ZMQ_HAVE_WSS)
if (LIBZMQ_HAVE_WSS)
    set(LIBZMQ_HAVE_WSS ON)
else()
    set(LIBZMQ_HAVE_WSS OFF)
endif()

# let the consumers of libzmq find the OpenPGM library, pkg-config names it without its directory
if (NETCOM_HAVE_PGM)
    target_link_directories(libzmq-static INTERFACE $<BUILD_INTERFACE:${OPENPGM_PREFIX}/lib>)
endif()

# give the object library of libzmq the NORM headers through the NORM target, WITH_NORM links only the libraries
if (NETCOM_HAVE_NORM AND TARGET objects)
    target_link_libraries(objects PRIVATE
        norm
    )
endif()

# disable the tests of cppzmq
set(CPPZMQ_BUILD_TESTS OFF)

# include cppzmq
add_subdirectory(${CMAKE_CURRENT_SOURCE_DIR}/dep/cppzmq)

# use msgpack-c without Boost, its documents, tests and examples
set(MSGPACK_CXX17 ON)
set(MSGPACK_USE_BOOST OFF)
set(MSGPACK_BUILD_DOCS OFF)
set(MSGPACK_BUILD_TESTS OFF)
set(MSGPACK_BUILD_EXAMPLES OFF)

# include msgpack-c
add_subdirectory(${CMAKE_CURRENT_SOURCE_DIR}/dep/msgpack-c)

# create the build include directory that msgpack-c lists, so the missing include directory warning passes
file(MAKE_DIRECTORY ${PROJECT_BINARY_DIR}/dep/msgpack-c/include)

# create SQLite library of the ledger from the amalgamation
if (NETCOM_BUILD_BINARIES OR NETCOM_BUILD_TESTS)
    add_library(${PROJECT_NAME}_sqlite_lib
        ${CMAKE_CURRENT_SOURCE_DIR}/dep/sqlite-amalgamation/sqlite3.c
    )
    target_compile_definitions(${PROJECT_NAME}_sqlite_lib PRIVATE
        SQLITE_THREADSAFE=1
        SQLITE_DQS=0
        SQLITE_DEFAULT_FOREIGN_KEYS=1
        SQLITE_OMIT_LOAD_EXTENSION=1
        $<$<PLATFORM_ID:Windows>:_WIN32_WINNT=0x0A00>
    )
    target_include_directories(${PROJECT_NAME}_sqlite_lib SYSTEM INTERFACE
        ${CMAKE_CURRENT_SOURCE_DIR}/dep/sqlite-amalgamation
    )
    target_link_libraries(${PROJECT_NAME}_sqlite_lib PRIVATE
        Threads::Threads
    )
endif()

# build zlib from its submodule, a project that fetches netcom without dep/zlib goes without it
if (NETCOM_IS_MAIN_PROJECT OR EXISTS ${CMAKE_CURRENT_SOURCE_DIR}/dep/zlib/zlib.h)
    # check the headers and the functions that zlib reads from its build, as the build file of its repository does
    include(CheckIncludeFile)
    include(CheckSymbolExists)
    check_include_file(unistd.h ZLIB_HAVE_UNISTD_H)
    check_include_file(stdarg.h ZLIB_HAVE_STDARG_H)
    check_symbol_exists(fseeko stdio.h ZLIB_HAVE_FSEEKO)

    # create zlib library of the compression from its sources, the headers of zlib read the same definitions
    add_library(${PROJECT_NAME}_zlib_lib
        ${CMAKE_CURRENT_SOURCE_DIR}/dep/zlib/adler32.c
        ${CMAKE_CURRENT_SOURCE_DIR}/dep/zlib/compress.c
        ${CMAKE_CURRENT_SOURCE_DIR}/dep/zlib/crc32.c
        ${CMAKE_CURRENT_SOURCE_DIR}/dep/zlib/deflate.c
        ${CMAKE_CURRENT_SOURCE_DIR}/dep/zlib/gzclose.c
        ${CMAKE_CURRENT_SOURCE_DIR}/dep/zlib/gzlib.c
        ${CMAKE_CURRENT_SOURCE_DIR}/dep/zlib/gzread.c
        ${CMAKE_CURRENT_SOURCE_DIR}/dep/zlib/gzwrite.c
        ${CMAKE_CURRENT_SOURCE_DIR}/dep/zlib/infback.c
        ${CMAKE_CURRENT_SOURCE_DIR}/dep/zlib/inffast.c
        ${CMAKE_CURRENT_SOURCE_DIR}/dep/zlib/inflate.c
        ${CMAKE_CURRENT_SOURCE_DIR}/dep/zlib/inftrees.c
        ${CMAKE_CURRENT_SOURCE_DIR}/dep/zlib/trees.c
        ${CMAKE_CURRENT_SOURCE_DIR}/dep/zlib/uncompr.c
        ${CMAKE_CURRENT_SOURCE_DIR}/dep/zlib/zutil.c
    )
    target_compile_definitions(${PROJECT_NAME}_zlib_lib PRIVATE
        $<$<NOT:$<BOOL:${ZLIB_HAVE_FSEEKO}>>:NO_FSEEKO>
    )
    target_compile_definitions(${PROJECT_NAME}_zlib_lib PUBLIC
        $<$<BOOL:${ZLIB_HAVE_UNISTD_H}>:HAVE_UNISTD_H=1>
        $<$<BOOL:${ZLIB_HAVE_STDARG_H}>:HAVE_STDARG_H=1>
    )
    target_include_directories(${PROJECT_NAME}_zlib_lib SYSTEM INTERFACE
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/dep/zlib>
    )
endif()

# create the C library of msgpack-c for the programs and the tests written in C, with its two generated headers
if (NETCOM_BUILD_BINARIES OR NETCOM_BUILD_TESTS)
    include(TestBigEndian)
    test_big_endian(MSGPACK_C_BIG_ENDIAN)
    set(MSGPACK_ENDIAN_BIG_BYTE 0)
    set(MSGPACK_ENDIAN_LITTLE_BYTE 1)
    if (MSGPACK_C_BIG_ENDIAN)
        set(MSGPACK_ENDIAN_BIG_BYTE 1)
        set(MSGPACK_ENDIAN_LITTLE_BYTE 0)
    endif()
    set(MSGPACK_C_INCLUDE_DIRECTORY ${PROJECT_BINARY_DIR}/dep/msgpack-c-c/include)
    configure_file(${CMAKE_CURRENT_SOURCE_DIR}/dep/msgpack-c-c/cmake/sysdep.h.in
        ${MSGPACK_C_INCLUDE_DIRECTORY}/msgpack/sysdep.h @ONLY
    )
    configure_file(${CMAKE_CURRENT_SOURCE_DIR}/dep/msgpack-c-c/cmake/pack_template.h.in
        ${MSGPACK_C_INCLUDE_DIRECTORY}/msgpack/pack_template.h @ONLY
    )
    add_library(${PROJECT_NAME}_msgpack_c_lib
        ${CMAKE_CURRENT_SOURCE_DIR}/dep/msgpack-c-c/src/objectc.c
        ${CMAKE_CURRENT_SOURCE_DIR}/dep/msgpack-c-c/src/unpack.c
        ${CMAKE_CURRENT_SOURCE_DIR}/dep/msgpack-c-c/src/version.c
        ${CMAKE_CURRENT_SOURCE_DIR}/dep/msgpack-c-c/src/vrefbuffer.c
        ${CMAKE_CURRENT_SOURCE_DIR}/dep/msgpack-c-c/src/zone.c
    )
    set_target_properties(${PROJECT_NAME}_msgpack_c_lib PROPERTIES
        C_STANDARD 99
        C_STANDARD_REQUIRED ON
    )
    target_include_directories(${PROJECT_NAME}_msgpack_c_lib SYSTEM PUBLIC
        ${MSGPACK_C_INCLUDE_DIRECTORY}
        ${MSGPACK_C_INCLUDE_DIRECTORY}/msgpack
        ${CMAKE_CURRENT_SOURCE_DIR}/dep/msgpack-c-c/include
    )
endif()

# disable file prefix check
set(CATCH_ENABLE_REPRODUCIBLE_BUILD OFF)

# keep Catch2 without its development build, documents and extras, as it already is as a subproject
set(CATCH_DEVELOPMENT_BUILD OFF)
set(CATCH_INSTALL_DOCS OFF)
set(CATCH_INSTALL_EXTRAS OFF)

# include external library dependencies
if (NETCOM_BUILD_TESTS)
    add_subdirectory(${CMAKE_CURRENT_SOURCE_DIR}/dep/Catch2)
endif()

# function to create a wrapper target of a dependency with system includes
function(add_wrapper_target NAME LIBRARY)
    # create the interface target
    add_library(${PROJECT_NAME}_${NAME} INTERFACE)

    # add the build include directories and the installed include directory
    foreach (DIRECTORY ${ARGN})
        target_include_directories(${PROJECT_NAME}_${NAME} SYSTEM INTERFACE
            $<BUILD_INTERFACE:${DIRECTORY}>
        )
    endforeach()
    target_include_directories(${PROJECT_NAME}_${NAME} SYSTEM INTERFACE
        $<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>
    )

    # link the dependency library
    target_link_libraries(${PROJECT_NAME}_${NAME} INTERFACE
        ${LIBRARY}
    )
endfunction()

# ZeroMQ, MessagePack and libsodium headers as system includes
add_wrapper_target(zeromq cppzmq-static
    ${CMAKE_CURRENT_SOURCE_DIR}/dep/libzmq/include
    ${CMAKE_CURRENT_SOURCE_DIR}/dep/cppzmq
)
add_wrapper_target(messagepack msgpack-cxx ${CMAKE_CURRENT_SOURCE_DIR}/dep/msgpack-c/include)
add_wrapper_target(sodium sodium ${SODIUM_INCLUDE_DIRECTORY})

# privately reusable settings
add_library(${PROJECT_NAME}_settings INTERFACE)
target_compile_definitions(${PROJECT_NAME}_settings INTERFACE
    MAXIMUM_MESSAGE_SIZE=${MAXIMUM_MESSAGE_SIZE}
    MAXIMUM_FRAME_COUNT=${MAXIMUM_FRAME_COUNT}
    MAXIMUM_ARRAY_SIZE=${MAXIMUM_ARRAY_SIZE}
    MAXIMUM_MAP_SIZE=${MAXIMUM_MAP_SIZE}
    MAXIMUM_STRING_SIZE=${MAXIMUM_STRING_SIZE}
    MAXIMUM_BINARY_SIZE=${MAXIMUM_BINARY_SIZE}
    MAXIMUM_EXTENSION_SIZE=${MAXIMUM_EXTENSION_SIZE}
    MAXIMUM_NESTING_DEPTH=${MAXIMUM_NESTING_DEPTH}
    MAXIMUM_PENDING_REQUESTS=${MAXIMUM_PENDING_REQUESTS}
)

# include directory of the libraries for the consumers
target_include_directories(${PROJECT_NAME}_settings INTERFACE
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}>
    $<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}/${PROJECT_NAME}>
)

# require C++ 2017 of the consumers of the libraries
target_compile_features(${PROJECT_NAME}_settings INTERFACE cxx_std_17)

# link the Windows executables without the DLLs of the MinGW runtime
target_link_options(${PROJECT_NAME}_settings INTERFACE $<$<PLATFORM_ID:Windows>:-static>)

# link the dependencies and the thread library through the settings
target_link_libraries(${PROJECT_NAME}_settings INTERFACE
    ${PROJECT_NAME}_zeromq
    ${PROJECT_NAME}_messagepack
    ${PROJECT_NAME}_sodium
    Threads::Threads
)

# version numbers and git hash of the programs only
add_library(${PROJECT_NAME}_version INTERFACE)
target_compile_definitions(${PROJECT_NAME}_version INTERFACE
    APP_VERSION_MAJOR=${APP_VERSION_MAJOR}
    APP_VERSION_MINOR=${APP_VERSION_MINOR}
    APP_VERSION_BUILD=${APP_VERSION_BUILD}
    APP_GIT_HASH="${APP_GIT_HASH}"
    APP_VERSION_STRING="${APP_VERSION_STRING}"
)

# create core library
add_library(${PROJECT_NAME}_core_lib
    core/include/Settings.h core/src/Settings.cpp
    core/include/Definitions.h core/src/Definitions.cpp

    core/include/Clock.h core/src/Clock.cpp
    core/include/HostClock.h core/src/HostClock.cpp
    core/include/Utils.h core/src/Utils.cpp
    core/include/Endpoint.h core/src/Endpoint.cpp

    core/include/RetryPolicy.h core/src/RetryPolicy.cpp
    core/include/RetryReport.h core/src/RetryReport.cpp
    core/include/RateLimiter.h core/src/RateLimiter.cpp
    core/include/CRC32.h core/src/CRC32.cpp
)
target_link_libraries(${PROJECT_NAME}_core_lib PRIVATE
    ${PROJECT_NAME}_settings
)

# create message library
add_library(${PROJECT_NAME}_message_lib
    message/include/MessageInspector.h message/src/MessageInspector.cpp
    message/include/MessageWriter.h message/src/MessageWriter.cpp
    message/include/MessageReader.h message/src/MessageReader.cpp

    message/include/Envelope.h message/src/Envelope.cpp
    message/include/ControlMessages.h message/src/ControlMessages.cpp

    message/include/MessageJournal.h message/src/MessageJournal.cpp
    message/include/MessageStreamReader.h message/src/MessageStreamReader.cpp

    message/include/RpcMessage.h message/src/RpcMessage.cpp
)
target_link_libraries(${PROJECT_NAME}_message_lib PRIVATE
    ${PROJECT_NAME}_settings
    ${PROJECT_NAME}_core_lib
)

# create compression library on zlib, a target of its own so that the message library and its consumers need no zlib
if (TARGET ${PROJECT_NAME}_zlib_lib)
    add_library(${PROJECT_NAME}_compression_lib
        message/include/Compression.h message/src/Compression.cpp
    )
    target_compile_definitions(${PROJECT_NAME}_compression_lib PRIVATE
        ZLIB_CONST
    )
    target_link_libraries(${PROJECT_NAME}_compression_lib PRIVATE
        ${PROJECT_NAME}_settings
        ${PROJECT_NAME}_core_lib
        ${PROJECT_NAME}_zlib_lib
    )
endif()

# create transport library
add_library(${PROJECT_NAME}_transport_lib
    transport/include/Capability.h transport/src/Capability.cpp
    transport/include/Context.h transport/src/Context.cpp
    transport/include/SocketOptions.h
    transport/include/Socket.h transport/src/Socket.cpp

    transport/include/Poller.h transport/src/Poller.cpp
    transport/include/ReactorHandler.h transport/src/ReactorHandler.cpp
    transport/include/Reactor.h transport/src/Reactor.cpp
    transport/include/ThreadPipe.h transport/src/ThreadPipe.cpp
    transport/include/GenericWorker.h transport/src/GenericWorker.cpp

    transport/include/MonitorHandler.h transport/src/MonitorHandler.cpp
    transport/include/Monitor.h transport/src/Monitor.cpp
    transport/include/Proxy.h transport/src/Proxy.cpp
)
target_link_libraries(${PROJECT_NAME}_transport_lib PRIVATE
    ${PROJECT_NAME}_settings
    ${PROJECT_NAME}_core_lib
    ${PROJECT_NAME}_message_lib
)

# the draft options of a socket and the pipe statistics monitor exist in the draft API build only, a stable build
# refuses the options
if (LET_USE_DRAFT_API)
    target_sources(${PROJECT_NAME}_transport_lib PRIVATE
        transport/src/SocketOptionsDraft.cpp
        transport/include/PipeStatsMonitor.h transport/src/PipeStatsMonitor.cpp
    )
else()
    target_sources(${PROJECT_NAME}_transport_lib PRIVATE transport/src/SocketOptionsStable.cpp)
endif()

# create security library
add_library(${PROJECT_NAME}_security_lib
    security/include/CurveKeyPair.h
    security/include/CurveKeys.h security/src/CurveKeys.cpp
    security/include/KeyStore.h security/src/KeyStore.cpp

    security/include/Crypto.h security/src/Crypto.cpp
    security/include/AccessPolicy.h security/src/AccessPolicy.cpp
    security/include/ZapHandler.h security/src/ZapHandler.cpp

    security/include/TokenAuthority.h security/src/TokenAuthority.cpp
)
target_link_libraries(${PROJECT_NAME}_security_lib PRIVATE
    ${PROJECT_NAME}_settings
    ${PROJECT_NAME}_core_lib
    ${PROJECT_NAME}_transport_lib
)

# create patterns library
add_library(${PROJECT_NAME}_patterns_lib
    patterns/include/RequestHandler.h patterns/src/RequestHandler.cpp
    patterns/include/RequestClient.h patterns/src/RequestClient.cpp

    patterns/include/ServerHandler.h patterns/src/ServerHandler.cpp
    patterns/include/RouterServer.h patterns/src/RouterServer.cpp
    patterns/include/WorkerSelector.h patterns/src/WorkerSelector.cpp
    patterns/include/WorkerPool.h patterns/src/WorkerPool.cpp

    patterns/include/SequenceTracker.h patterns/src/SequenceTracker.cpp
    patterns/include/Publisher.h patterns/src/Publisher.cpp
    patterns/include/SubscriberHandler.h patterns/src/SubscriberHandler.cpp
    patterns/include/Subscriber.h patterns/src/Subscriber.cpp

    patterns/include/HeartbeatTracker.h patterns/src/HeartbeatTracker.cpp
    patterns/include/ControlHandler.h patterns/src/ControlHandler.cpp
    patterns/include/ControlServer.h patterns/src/ControlServer.cpp
    patterns/include/ControlClient.h patterns/src/ControlClient.cpp

    patterns/include/ShardMap.h patterns/src/ShardMap.cpp
    patterns/include/LastValueCache.h patterns/src/LastValueCache.cpp
)
target_link_libraries(${PROJECT_NAME}_patterns_lib PRIVATE
    ${PROJECT_NAME}_settings
    ${PROJECT_NAME}_core_lib
    ${PROJECT_NAME}_message_lib
    ${PROJECT_NAME}_transport_lib
    ${PROJECT_NAME}_security_lib
)

# the last value cache of the draft API exists in the draft API build only
if (LET_USE_DRAFT_API)
    target_sources(${PROJECT_NAME}_patterns_lib PRIVATE
        patterns/include/ManualLastValueCache.h patterns/src/ManualLastValueCache.cpp
    )
endif()

# create interface library of the module libraries
add_library(${PROJECT_NAME}_modules INTERFACE)
target_link_libraries(${PROJECT_NAME}_modules INTERFACE
    ${PROJECT_NAME}_core_lib
    ${PROJECT_NAME}_message_lib
    ${PROJECT_NAME}_transport_lib
    ${PROJECT_NAME}_security_lib
    ${PROJECT_NAME}_patterns_lib
)

# create the common library and the libraries of the case studies
if (NETCOM_BUILD_BINARIES OR NETCOM_BUILD_TESTS)
    # create common library of the programs, the examples and the tests
    add_library(${PROJECT_NAME}_common_lib
        apps/common/include/CommonSettings.h apps/common/src/CommonSettings.cpp
        apps/common/include/CommandLine.h apps/common/src/CommandLine.cpp
        apps/common/include/TextTable.h apps/common/src/TextTable.cpp
        apps/common/include/TerminalSequence.h apps/common/src/TerminalSequence.cpp
        apps/common/include/Terminal.h
        apps/common/include/ListeningSocket.h
        apps/common/include/AcceptedConnection.h
        apps/common/include/ProgramRunner.h apps/common/src/ProgramRunner.cpp
        apps/common/include/CliApplication.h apps/common/src/CliApplication.cpp
    )

    # add the sources that differ by platform, the terminal and the sockets use the system calls of their platform
    if (WIN32)
        target_sources(${PROJECT_NAME}_common_lib PRIVATE
            apps/common/src/windows/Terminal.cpp
            apps/common/src/windows/ListeningSocket.cpp
            apps/common/src/windows/AcceptedConnection.cpp
        )
        target_link_libraries(${PROJECT_NAME}_common_lib PRIVATE
            ws2_32
        )
    else()
        target_sources(${PROJECT_NAME}_common_lib PRIVATE
            apps/common/src/posix/Terminal.cpp
            apps/common/src/posix/ListeningSocket.cpp
            apps/common/src/posix/AcceptedConnection.cpp
        )
    endif()

    # the pending signal waits with zmq_ppoll, which only the draft API declares
    if (LET_USE_DRAFT_API AND WIN32)
        target_sources(${PROJECT_NAME}_common_lib PRIVATE
            apps/common/include/PendingSignal.h apps/common/src/windows/PendingSignal.cpp
        )
    elseif (LET_USE_DRAFT_API)
        target_sources(${PROJECT_NAME}_common_lib PRIVATE
            apps/common/include/PendingSignal.h apps/common/src/posix/PendingSignal.cpp
        )
    endif()
    target_link_libraries(${PROJECT_NAME}_common_lib PRIVATE
        ${PROJECT_NAME}_settings
        ${PROJECT_NAME}_modules
    )

    # create ledger library of the banking ledger case study, the only library with SQLite
    add_library(${PROJECT_NAME}_ledger_lib
        apps/ledger/include/LedgerSettings.h apps/ledger/src/LedgerSettings.cpp
        apps/ledger/include/LedgerDefinitions.h apps/ledger/src/LedgerDefinitions.cpp
        apps/ledger/include/Money.h apps/ledger/src/Money.cpp
        apps/ledger/include/AccountBook.h apps/ledger/src/AccountBook.cpp
        apps/ledger/include/LedgerMessages.h apps/ledger/src/LedgerMessages.cpp
        apps/ledger/include/LedgerDatabase.h apps/ledger/src/LedgerDatabase.cpp
        apps/ledger/include/IdempotencyTable.h apps/ledger/src/IdempotencyTable.cpp
        apps/ledger/include/AuditChain.h apps/ledger/src/AuditChain.cpp
        apps/ledger/include/LedgerAccess.h apps/ledger/src/LedgerAccess.cpp
        apps/ledger/include/SessionTable.h apps/ledger/src/SessionTable.cpp
        apps/ledger/include/ResponseCollector.h apps/ledger/src/ResponseCollector.cpp
        apps/ledger/include/LedgerWorker.h apps/ledger/src/LedgerWorker.cpp
        apps/ledger/include/AuditPublisher.h apps/ledger/src/AuditPublisher.cpp
        apps/ledger/include/LedgerServer.h apps/ledger/src/LedgerServer.cpp
        apps/ledger/include/LedgerClient.h apps/ledger/src/LedgerClient.cpp
        apps/ledger/include/AuditFollower.h apps/ledger/src/AuditFollower.cpp
        apps/ledger/include/FluentForward.h apps/ledger/src/FluentForward.cpp
        apps/ledger/include/AuditForwarder.h apps/ledger/src/AuditForwarder.cpp
        apps/ledger/include/ClearingSaga.h apps/ledger/src/ClearingSaga.cpp
        apps/ledger/include/ClearingService.h apps/ledger/src/ClearingService.cpp
        apps/ledger/include/LedgerAdmin.h apps/ledger/src/LedgerAdmin.cpp
    )
    target_link_libraries(${PROJECT_NAME}_ledger_lib PRIVATE
        ${PROJECT_NAME}_settings
        ${PROJECT_NAME}_common_lib
        ${PROJECT_NAME}_modules
        ${PROJECT_NAME}_sqlite_lib
        ${PROJECT_NAME}_compression_lib
    )

    # create jobq library of the job broker case study
    add_library(${PROJECT_NAME}_jobq_lib
        apps/jobq/include/JobqSettings.h apps/jobq/src/JobqSettings.cpp
        apps/jobq/include/JobqDefinitions.h apps/jobq/src/JobqDefinitions.cpp
        apps/jobq/include/JobqMessages.h apps/jobq/src/JobqMessages.cpp
        apps/jobq/include/JobTable.h apps/jobq/src/JobTable.cpp
        apps/jobq/include/ServiceQueue.h apps/jobq/src/ServiceQueue.cpp
        apps/jobq/include/BrokerJournal.h apps/jobq/src/BrokerJournal.cpp
        apps/jobq/include/BrokerSecurity.h apps/jobq/src/BrokerSecurity.cpp
        apps/jobq/include/BrokerStatistics.h apps/jobq/src/BrokerStatistics.cpp
        apps/jobq/include/BrokerPair.h apps/jobq/src/BrokerPair.cpp
        apps/jobq/include/Broker.h apps/jobq/src/Broker.cpp
        apps/jobq/include/Worker.h apps/jobq/src/Worker.cpp
        apps/jobq/include/JobClientHandler.h apps/jobq/src/JobClientHandler.cpp
        apps/jobq/include/JobClient.h apps/jobq/src/JobClient.cpp
        apps/jobq/include/JobqApplication.h apps/jobq/src/JobqApplication.cpp
        apps/jobq/include/QueueProbeHandler.h apps/jobq/src/QueueProbeHandler.cpp
    )
    target_link_libraries(${PROJECT_NAME}_jobq_lib PRIVATE
        ${PROJECT_NAME}_settings
        ${PROJECT_NAME}_common_lib
        ${PROJECT_NAME}_modules
    )

    # the queue probe of the broker needs the draft API, a stable build has none
    if (LET_USE_DRAFT_API)
        target_sources(${PROJECT_NAME}_jobq_lib PRIVATE
            apps/jobq/include/WorkerQueueProbe.h apps/jobq/src/WorkerQueueProbe.cpp
        )
    else()
        target_sources(${PROJECT_NAME}_jobq_lib PRIVATE apps/jobq/src/QueueProbeStable.cpp)
    endif()

    # create fleet library of the telemetry case study, its programs and its tests
    add_library(${PROJECT_NAME}_fleet_lib
        apps/fleet/include/FleetSettings.h apps/fleet/src/FleetSettings.cpp
        apps/fleet/include/FleetDefinitions.h apps/fleet/src/FleetDefinitions.cpp
        apps/fleet/include/FleetMessages.h apps/fleet/src/FleetMessages.cpp
        apps/fleet/include/TopicAccessTable.h apps/fleet/src/TopicAccessTable.cpp
        apps/fleet/include/FirmwareDownloader.h apps/fleet/src/FirmwareDownloader.cpp
        apps/fleet/include/DeviceFleet.h apps/fleet/src/DeviceFleet.cpp
        apps/fleet/include/IngestProxy.h apps/fleet/src/IngestProxy.cpp
        apps/fleet/include/DurableIngest.h apps/fleet/src/DurableIngest.cpp
        apps/fleet/include/DeviceRegistry.h apps/fleet/src/DeviceRegistry.cpp
        apps/fleet/include/RegistryMirror.h apps/fleet/src/RegistryMirror.cpp
        apps/fleet/include/RecordingIndex.h apps/fleet/src/RecordingIndex.cpp
        apps/fleet/include/RecordWriter.h apps/fleet/src/RecordWriter.cpp
        apps/fleet/include/Recorder.h apps/fleet/src/Recorder.cpp
        apps/fleet/include/ReplayHandler.h apps/fleet/src/ReplayHandler.cpp
        apps/fleet/include/Replayer.h apps/fleet/src/Replayer.cpp
        apps/fleet/include/AlertRules.h apps/fleet/src/AlertRules.cpp
        apps/fleet/include/Alerter.h apps/fleet/src/Alerter.cpp
        apps/fleet/include/Dashboard.h apps/fleet/src/Dashboard.cpp
        apps/fleet/include/DashboardApplication.h apps/fleet/src/DashboardApplication.cpp
        apps/fleet/include/LegacyFrameDecoder.h apps/fleet/src/LegacyFrameDecoder.cpp
        apps/fleet/include/LegacyGateway.h apps/fleet/src/LegacyGateway.cpp
        apps/fleet/include/FleetSecurity.h apps/fleet/src/FleetSecurity.cpp
        apps/fleet/include/RolloutPlan.h apps/fleet/src/RolloutPlan.cpp
        apps/fleet/include/RolloutServer.h apps/fleet/src/RolloutServer.cpp
    )
    target_link_libraries(${PROJECT_NAME}_fleet_lib PRIVATE
        ${PROJECT_NAME}_settings
        ${PROJECT_NAME}_modules
        ${PROJECT_NAME}_common_lib
    )

    # the relay of the browser dashboard exists in the WebSocket and TLS test builds only
    if (NETCOM_HAVE_WS)
        target_sources(${PROJECT_NAME}_fleet_lib PRIVATE
            apps/fleet/include/WebRelay.h apps/fleet/src/WebRelay.cpp
        )
    endif()

    # the relay and the panels of the plant floor exist in the PGM test build only, it has epgm
    if (NETCOM_HAVE_PGM)
        target_sources(${PROJECT_NAME}_fleet_lib PRIVATE
            apps/fleet/include/FloorRelay.h apps/fleet/src/FloorRelay.cpp
            apps/fleet/include/FloorPanel.h apps/fleet/src/FloorPanel.cpp
        )
    endif()

    # create arena library of the multiplayer game server case study, its programs and its tests
    add_library(${PROJECT_NAME}_arena_lib
        apps/arena/include/ArenaSettings.h apps/arena/src/ArenaSettings.cpp
        apps/arena/include/ArenaDefinitions.h apps/arena/src/ArenaDefinitions.cpp
        apps/arena/include/ArenaMessages.h apps/arena/src/ArenaMessages.cpp
        apps/arena/include/World.h apps/arena/src/World.cpp
        apps/arena/include/TickClock.h apps/arena/src/TickClock.cpp
        apps/arena/include/InputQueue.h apps/arena/src/InputQueue.cpp
        apps/arena/include/SnapshotBuilder.h apps/arena/src/SnapshotBuilder.cpp
        apps/arena/include/InterestFilter.h apps/arena/src/InterestFilter.cpp
        apps/arena/include/ReplayRecorder.h apps/arena/src/ReplayRecorder.cpp
        apps/arena/include/ReplayPlayer.h apps/arena/src/ReplayPlayer.cpp
        apps/arena/include/Room.h apps/arena/src/Room.cpp
        apps/arena/include/RoomSimulation.h apps/arena/src/RoomSimulation.cpp
        apps/arena/include/RoomServer.h apps/arena/src/RoomServer.cpp
        apps/arena/include/SpectatorProxy.h apps/arena/src/SpectatorProxy.cpp
        apps/arena/include/Lobby.h apps/arena/src/Lobby.cpp
        apps/arena/include/ArenaView.h apps/arena/src/ArenaView.cpp
        apps/arena/include/PlayerClient.h apps/arena/src/PlayerClient.cpp
        apps/arena/include/BotClient.h apps/arena/src/BotClient.cpp
    )
    target_link_libraries(${PROJECT_NAME}_arena_lib PRIVATE
        ${PROJECT_NAME}_settings
        ${PROJECT_NAME}_common_lib
        ${PROJECT_NAME}_modules
    )

    # the LAN feed and its viewer exist in the draft API build only, RADIO and DISH are draft sockets
    if (LET_USE_DRAFT_API)
        target_sources(${PROJECT_NAME}_arena_lib PRIVATE
            apps/arena/include/LanFeed.h apps/arena/src/LanFeed.cpp
            apps/arena/include/LanViewer.h apps/arena/src/LanViewer.cpp
        )
    endif()
endif()

# function to create an example executable from examples/NAME.cpp and extra libraries
function(add_example NAME)
    # create the executable of the example
    add_executable(${PROJECT_NAME}_example_${NAME}
        examples/${NAME}.cpp
    )

    # link the extra libraries and the libraries of every example
    target_link_libraries(${PROJECT_NAME}_example_${NAME} PRIVATE
        ${PROJECT_NAME}_settings
        ${ARGN}
        ${PROJECT_NAME}_common_lib
        ${PROJECT_NAME}_modules
    )
endfunction()

# create example executables
if (NETCOM_BUILD_BINARIES)
    # create the ZeroMQ example executables
    add_example(01_hello_c_api)
    add_example(02_hello_cppzmq)
    add_example(03_context_lifecycle)
    add_example(04_messages_buffers)
    add_example(05_transports)
    add_example(06_multipart_envelopes)
    add_example(07_req_rep)
    add_example(08_dealer_router)
    add_example(09_pub_sub)
    add_example(10_xpub_sync_start)
    add_example(11_pipeline)
    add_example(12_pair_threads)
    add_example(13_threaded_server)
    add_example(14_stream_http)
    add_example(15_backpressure)
    add_example(16_heartbeats)
    add_example(17_poll_and_timers)
    add_example(18_reactor)
    add_example(19_monitor)

    # create the msgpack-c example executables
    add_example(20_msgpack_scalars)
    add_example(21_msgpack_containers)
    add_example(22_msgpack_pack)
    add_example(23_msgpack_unpack)
    add_example(24_msgpack_stream_visitor)
    add_example(25_msgpack_define)
    add_example(26_msgpack_std_adaptors)
    add_example(27_msgpack_custom_adaptor)
    add_example(28_msgpack_dynamic)

    # create the example executables of the netcom libraries
    add_example(29_message_journal)
    add_example(30_request_client)
    add_example(31_router_server)
    add_example(32_pub_sub_proxy)
    add_example(33_heartbeat_control)
    add_example(34_curve)
    add_example(35_zap)
    add_example(36_benchmarks)
    add_example(40_job_pipeline)
    add_example(41_zero_copy_decode)
endif()

# create draft API example executable, only in the draft API build
if (NETCOM_BUILD_BINARIES AND LET_USE_DRAFT_API)
    # create RADIO and DISH example executable with the arena library
    add_example(42_draft_radio_dish ${PROJECT_NAME}_arena_lib)

    # create multicast RADIO and DISH example executable with the arena library
    add_example(43_multicast_radio_dish ${PROJECT_NAME}_arena_lib)

    # create DGRAM gateway example executable with the patterns library
    add_example(44_dgram_gateway ${PROJECT_NAME}_patterns_lib)

    # create presence example executable with the transport library
    add_example(53_draft_presence ${PROJECT_NAME}_transport_lib)

    # create draft poller example executable with the transport library
    add_example(54_draft_poller ${PROJECT_NAME}_transport_lib)
endif()

# create the PGM feed example executable in the PGM test build only
if (NETCOM_BUILD_BINARIES AND NETCOM_HAVE_PGM)
    add_example(45_pgm_feed ${PROJECT_NAME}_transport_lib)
endif()

# create the NORM feed example executable in the NORM test build only
if (NETCOM_BUILD_BINARIES AND NETCOM_HAVE_NORM)
    add_example(46_norm_feed ${PROJECT_NAME}_transport_lib)
endif()

# create the multi-homed and the inherited sockets example executables in every build, their priority and SOCKS login
# steps follow the draft API of the build
if (NETCOM_BUILD_BINARIES)
    add_example(50_multi_homed ${PROJECT_NAME}_transport_lib)
    target_compile_definitions(${PROJECT_NAME}_example_50_multi_homed PRIVATE
        NETCOM_EXAMPLE_LINUX_OPTIONS=$<PLATFORM_ID:Linux>
    )
    add_example(51_inherited_sockets ${PROJECT_NAME}_transport_lib)
    target_compile_definitions(${PROJECT_NAME}_example_51_inherited_sockets PRIVATE
        NETCOM_EXAMPLE_LINUX_OPTIONS=$<PLATFORM_ID:Linux>
    )
endif()

# create the I/O tuning example executable in every build, its batch, busy poll and name prefix steps need the draft
# API
if (NETCOM_BUILD_BINARIES)
    add_example(52_io_tuning ${PROJECT_NAME}_transport_lib)
endif()

# create the legacy API example executable in every build, every call that it makes is in the stable zmq.h
if (NETCOM_BUILD_BINARIES)
    add_example(55_legacy_api)
endif()

# create the msgpack-c in depth example executables in every build
if (NETCOM_BUILD_BINARIES)
    add_example(56_msgpack_versions)
    add_example(57_msgpack_adaptor_catalogue)
    add_example(58_msgpack_strict)
endif()

# create the tuning example executable in every build, on Linux it counts the calls of malloc and realloc through the
# --wrap option of the GNU linker
if (NETCOM_BUILD_BINARIES)
    add_example(59_msgpack_tuning)
    target_compile_definitions(${PROJECT_NAME}_example_59_msgpack_tuning PRIVATE
        NETCOM_EXAMPLE_COUNTS_MALLOC=$<PLATFORM_ID:Linux>
    )
    if (CMAKE_SYSTEM_NAME STREQUAL "Linux")
        target_link_options(${PROJECT_NAME}_example_59_msgpack_tuning PRIVATE
            -Wl,--wrap=malloc
            -Wl,--wrap=realloc
        )
    endif()
endif()

# create the compression example executable in every build
if (NETCOM_BUILD_BINARIES)
    add_example(61_msgpack_zbuffer ${PROJECT_NAME}_compression_lib ${PROJECT_NAME}_zlib_lib)
endif()

# create the msgpack-rpc example executable in every build
if (NETCOM_BUILD_BINARIES)
    add_example(62_msgpack_rpc)
endif()

# create the streaming parser example executable in every build, on Linux it follows the bytes of malloc, realloc and
# free through the --wrap option of the GNU linker
if (NETCOM_BUILD_BINARIES)
    add_example(60_msgpack_stream_parser)
    target_compile_definitions(${PROJECT_NAME}_example_60_msgpack_stream_parser PRIVATE
        NETCOM_EXAMPLE_COUNTS_MALLOC=$<PLATFORM_ID:Linux>
    )
    if (CMAKE_SYSTEM_NAME STREQUAL "Linux")
        target_link_options(${PROJECT_NAME}_example_60_msgpack_stream_parser PRIVATE
            -Wl,--wrap=malloc
            -Wl,--wrap=realloc
            -Wl,--wrap=free
        )
    endif()
endif()

# create the WebSocket example executable in the WebSocket and TLS test builds only
if (NETCOM_BUILD_BINARIES AND NETCOM_HAVE_WS)
    add_example(47_websocket ${PROJECT_NAME}_transport_lib)
endif()

# create the secure WebSocket example executable in the TLS test build only, it reads the certificates of the build
if (NETCOM_BUILD_BINARIES AND NETCOM_HAVE_WSS)
    add_example(48_secure_websocket ${PROJECT_NAME}_transport_lib)
    target_compile_definitions(${PROJECT_NAME}_example_48_secure_websocket PRIVATE
        NETCOM_EXAMPLE_CERT_DIRECTORY="${NETCOM_TEST_CERT_DIRECTORY}"
    )
endif()

# create the VM transports example executable in the VMCI test build only
if (NETCOM_BUILD_BINARIES AND NETCOM_HAVE_VMCI)
    add_example(49_vm_transports ${PROJECT_NAME}_transport_lib)
endif()

# function to create a program executable from apps/FOLDER/programs/netcom_NAME.cpp and extra libraries
function(add_program NAME FOLDER)
    # create the executable of the program
    add_executable(${PROJECT_NAME}_${NAME}
        apps/${FOLDER}/programs/${PROJECT_NAME}_${NAME}.cpp
    )

    # link the version, the extra libraries and the libraries of every program
    target_link_libraries(${PROJECT_NAME}_${NAME} PRIVATE
        ${PROJECT_NAME}_settings
        ${PROJECT_NAME}_version
        ${ARGN}
        ${PROJECT_NAME}_common_lib
        ${PROJECT_NAME}_modules
    )
endfunction()

# create program executables
if (NETCOM_BUILD_BINARIES)
    # create command line tool executable
    add_program(cli common)

    # create server executable of a ledger shard
    add_program(ledger_server ledger ${PROJECT_NAME}_ledger_lib ${PROJECT_NAME}_sqlite_lib)

    # create client executable of the ledger
    add_program(ledger_client ledger ${PROJECT_NAME}_ledger_lib ${PROJECT_NAME}_sqlite_lib)

    # create audit follower executable of the ledger
    add_program(ledger_audit ledger ${PROJECT_NAME}_ledger_lib ${PROJECT_NAME}_sqlite_lib)

    # create audit forwarder executable of the ledger
    add_program(ledger_forwarder ledger ${PROJECT_NAME}_ledger_lib ${PROJECT_NAME}_sqlite_lib)

    # create admin executable of the ledger
    add_program(ledger_admin ledger ${PROJECT_NAME}_ledger_lib ${PROJECT_NAME}_sqlite_lib)

    # create clearing service executable of the ledger
    add_program(ledger_clearing ledger ${PROJECT_NAME}_ledger_lib ${PROJECT_NAME}_sqlite_lib)

    # create load driver executable of the ledger
    add_program(ledger_load ledger ${PROJECT_NAME}_ledger_lib ${PROJECT_NAME}_sqlite_lib)

    # create job broker executable
    add_program(jobq_broker jobq ${PROJECT_NAME}_jobq_lib)

    # create job worker executable
    add_program(jobq_worker jobq ${PROJECT_NAME}_jobq_lib)

    # create job client executable
    add_program(jobq_client jobq ${PROJECT_NAME}_jobq_lib)

    # create job monitor executable
    add_program(jobq_monitor jobq ${PROJECT_NAME}_jobq_lib)

    # create fleet devices simulator executable of the telemetry case study
    add_program(fleet_devices fleet ${PROJECT_NAME}_fleet_lib)

    # create fleet ingest proxy executable of the telemetry case study
    add_program(fleet_proxy fleet ${PROJECT_NAME}_fleet_lib)

    # create fleet cache, registry and mirror executable of the telemetry case study
    add_program(fleet_cache fleet ${PROJECT_NAME}_fleet_lib)

    # create fleet recorder and replayer executable of the telemetry case study
    add_program(fleet_recorder fleet ${PROJECT_NAME}_fleet_lib)

    # create fleet dashboard executable of the telemetry case study
    add_program(fleet_dashboard fleet ${PROJECT_NAME}_fleet_lib)

    # create fleet alerter executable of the telemetry case study
    add_program(fleet_alerter fleet ${PROJECT_NAME}_fleet_lib)

    # create fleet administration tool executable of the telemetry case study
    add_program(fleet_admin fleet ${PROJECT_NAME}_fleet_lib)

    # create fleet load driver executable of the telemetry case study
    add_program(fleet_load fleet ${PROJECT_NAME}_fleet_lib)

    # create fleet device executable written in C99 on the C API of libzmq and the C library of msgpack-c
    add_executable(${PROJECT_NAME}_fleet_cdevice
        apps/fleet/programs/${PROJECT_NAME}_fleet_cdevice.c
        apps/fleet/c/FleetRecord.h apps/fleet/c/FleetRecord.c
    )
    set_target_properties(${PROJECT_NAME}_fleet_cdevice PROPERTIES
        C_STANDARD 99
        C_STANDARD_REQUIRED ON
        LINKER_LANGUAGE CXX
    )
    target_compile_options(${PROJECT_NAME}_fleet_cdevice PRIVATE -Wall -Wextra -Werror)
    target_link_libraries(${PROJECT_NAME}_fleet_cdevice PRIVATE
        ${PROJECT_NAME}_settings
        ${PROJECT_NAME}_version
        ${PROJECT_NAME}_msgpack_c_lib
    )

    # create arena room node program executable
    add_program(arena_room arena ${PROJECT_NAME}_arena_lib)

    # create arena lobby program executable
    add_program(arena_lobby arena ${PROJECT_NAME}_arena_lib)

    # create arena terminal player program executable
    add_program(arena_player arena ${PROJECT_NAME}_arena_lib)

    # create arena bots program executable
    add_program(arena_bots arena ${PROJECT_NAME}_arena_lib)

    # create arena replay program executable
    add_program(arena_replay arena ${PROJECT_NAME}_arena_lib)
endif()

# create the programs of the draft API, only in the draft API build
if (NETCOM_BUILD_BINARIES AND LET_USE_DRAFT_API)
    # create fleet last value cache program executable of the draft API
    add_program(fleet_lvc fleet ${PROJECT_NAME}_fleet_lib)

    # create arena LAN feed program executable of the draft API
    add_program(arena_lanfeed arena ${PROJECT_NAME}_arena_lib)

    # create arena LAN viewer program executable of the draft API
    add_program(arena_lanview arena ${PROJECT_NAME}_arena_lib)
endif()

# create the program of the browser dashboard and copy its page beside it, only in the WebSocket and TLS test builds
if (NETCOM_BUILD_BINARIES AND NETCOM_HAVE_WS)
    # create fleet web relay program executable of the browser dashboard
    add_program(fleet_web fleet ${PROJECT_NAME}_fleet_lib)

    # copy the static files of the dashboard into the build directory, a changed file is copied again
    foreach (WEB_FILE dashboard.html dashboard.js)
        configure_file(apps/fleet/web/${WEB_FILE} ${PROJECT_BINARY_DIR}/fleet-web/${WEB_FILE} COPYONLY)
    endforeach()
endif()

# create the program of the plant floor, only in the PGM test build
if (NETCOM_BUILD_BINARIES AND NETCOM_HAVE_PGM)
    # create fleet floor relay and panel program executable
    add_program(fleet_floor fleet ${PROJECT_NAME}_fleet_lib)
endif()

# function to create a fuzz executable from fuzz/fuzz_SOURCE.cpp and extra sources
function(add_fuzzer NAME SOURCE)
    # create the executable of the fuzzer
    add_executable(${PROJECT_NAME}_fuzz_${NAME}
        fuzz/fuzz_${SOURCE}.cpp
        ${ARGN}
    )

    # link the fuzzer runtime and the libraries of every fuzzer
    target_link_options(${PROJECT_NAME}_fuzz_${NAME} PRIVATE -fsanitize=fuzzer)
    target_link_libraries(${PROJECT_NAME}_fuzz_${NAME} PRIVATE
        ${PROJECT_NAME}_settings
        ${PROJECT_NAME}_core_lib
        ${PROJECT_NAME}_message_lib
    )
endfunction()

# create fuzz executables (only in the main project with the fuzzer flags passed from outside)
if (NETCOM_IS_MAIN_PROJECT AND CMAKE_CXX_FLAGS MATCHES "fuzzer-no-link")
    # create the fuzz executables of the message library
    add_fuzzer(message_reader MessageReader)
    add_fuzzer(envelope Envelope)
    add_fuzzer(message_inspector MessageInspector)
    add_fuzzer(message_stream_reader MessageStreamReader)

    # create the fuzz executable of msgpack-c's own harness, which its source includes unchanged
    add_fuzzer(msgpack_upstream MsgpackUpstream)

    # create ledger messages fuzz executable from the protocol sources of the ledger, without SQLite
    add_fuzzer(ledger_messages LedgerMessages
        apps/ledger/src/LedgerSettings.cpp
        apps/ledger/src/LedgerDefinitions.cpp
        apps/ledger/src/Money.cpp
        apps/ledger/src/AccountBook.cpp
        apps/ledger/src/LedgerMessages.cpp
    )
endif()

# create test executable for auto tests
if (NETCOM_BUILD_TESTS)
    add_executable(${PROJECT_NAME}_test
        tests/test_main.cpp
        tests/TestSupport.h tests/TestSupport.cpp
        tests/MockClock.h
        tests/MockPlayer.h
        tests/test_Capability.cpp
        tests/test_Settings.cpp
        tests/test_Definitions.cpp
        tests/test_Clock.cpp
        tests/test_HostClock.cpp
        tests/test_Utils.cpp
        tests/test_Endpoint.cpp
        tests/test_RetryPolicy.cpp
        tests/test_RetryReport.cpp
        tests/test_RateLimiter.cpp
        tests/test_CRC32.cpp

        tests/test_ApiUtilities.cpp
        tests/test_ApiContext.cpp
        tests/test_ApiMessage.cpp
        tests/test_ApiTransport.cpp
        tests/test_ApiOptions.cpp
        tests/test_ApiTcpExtras.cpp
        tests/test_ApiContextTuning.cpp
        tests/test_ApiMultipart.cpp
        tests/test_ApiRequestReply.cpp
        tests/test_ApiDealerRouter.cpp
        tests/test_ApiPubSub.cpp
        tests/test_ApiPipeline.cpp
        tests/test_ApiStream.cpp
        tests/test_ApiHeartbeat.cpp
        tests/test_ApiPoll.cpp
        tests/test_ApiDeprecated.cpp
        tests/test_ApiMonitor.cpp
        tests/test_ApiSocketPairs.cpp
        tests/test_ApiMessagePackFormat.cpp
        tests/test_ApiMessagePackPack.cpp
        tests/test_ApiMessagePackUnpack.cpp
        tests/test_ApiMessagePackStream.cpp
        tests/test_ApiMessagePackVersions.cpp
        tests/test_ApiMessagePackCatalogue.cpp
        tests/test_ApiMessagePackStrict.cpp
        tests/test_ApiMessagePackTuning.cpp
        tests/test_ApiMessagePackParser.cpp
        tests/test_ApiMessagePackCompression.cpp
        tests/test_ApiProxy.cpp
        tests/test_ApiCurve.cpp
        tests/test_ApiZap.cpp

        tests/test_Context.cpp
        tests/test_Socket.cpp
        tests/test_ThreadPipe.cpp
        tests/test_Delivery.cpp
        tests/test_FlowControl.cpp
        tests/test_Poller.cpp
        tests/test_Reactor.cpp
        tests/test_GenericWorker.cpp
        tests/test_Monitor.cpp
        tests/test_SleepFree.cpp
        tests/test_MessageWriter.cpp
        tests/test_MessageReader.cpp
        tests/test_Envelope.cpp
        tests/test_ControlMessages.cpp
        tests/test_MessageCompatibility.cpp
        tests/test_MessageInspector.cpp
        tests/test_MessageJournal.cpp
        tests/test_MessageStreamReader.cpp
        tests/test_Compression.cpp
        tests/test_RpcMessage.cpp
        tests/test_ProductionSamples.cpp
        tests/test_RequestClient.cpp
        tests/test_RouterServer.cpp
        tests/test_WorkerSelector.cpp
        tests/test_WorkerPool.cpp
        tests/test_SequenceTracker.cpp
        tests/test_PublishSubscribe.cpp
        tests/test_Proxy.cpp
        tests/test_HeartbeatTracker.cpp
        tests/test_ControlServer.cpp
        tests/test_CurveKeys.cpp
        tests/test_KeyStore.cpp
        tests/test_Crypto.cpp
        tests/test_AccessPolicy.cpp
        tests/test_ZapHandler.cpp
        tests/test_Pitfalls.cpp
        tests/test_TokenAuthority.cpp
        tests/test_ShardMap.cpp
        tests/test_LastValueCache.cpp

        tests/test_CommandLine.cpp
        tests/test_TextTable.cpp
        tests/test_Terminal.cpp
        tests/test_ProgramRunner.cpp
        tests/test_CliApplication.cpp

        tests/test_LedgerDefinitions.cpp
        tests/test_Money.cpp
        tests/test_AccountBook.cpp
        tests/test_LedgerMessages.cpp
        tests/test_LedgerDatabase.cpp
        tests/test_IdempotencyTable.cpp
        tests/test_AuditChain.cpp
        tests/test_LedgerAccess.cpp
        tests/test_SessionTable.cpp
        tests/test_LedgerWorker.cpp
        tests/test_LedgerAuthorisation.cpp
        tests/test_LedgerServer.cpp
        tests/test_LedgerHostile.cpp
        tests/test_ResponseCollector.cpp
        tests/test_LedgerClient.cpp
        tests/test_AuditPublisher.cpp
        tests/test_AuditFollower.cpp
        tests/test_FluentForward.cpp
        tests/test_AuditForwarder.cpp
        tests/test_ClearingSaga.cpp
        tests/test_ClearingService.cpp
        tests/test_LedgerAdmin.cpp

        tests/test_JobqDefinitions.cpp
        tests/test_JobqMessages.cpp
        tests/test_JobTable.cpp
        tests/test_ServiceQueue.cpp
        tests/test_BrokerJournal.cpp
        tests/test_Broker.cpp
        tests/test_BrokerLiveness.cpp
        tests/test_BrokerSecurity.cpp
        tests/test_BrokerStatistics.cpp
        tests/test_BrokerPair.cpp
        tests/test_Worker.cpp
        tests/test_JobClient.cpp
        tests/test_JobqLargeResult.cpp
        tests/test_JobqApplication.cpp

        tests/test_FleetDefinitions.cpp
        tests/test_FleetMessages.cpp
        tests/test_FleetRecord.cpp
        apps/fleet/c/FleetRecord.c
        tests/test_DeviceFleet.cpp
        tests/test_FirmwareDownloader.cpp
        tests/test_TopicAccessTable.cpp
        tests/test_IngestProxy.cpp
        tests/test_DurableIngest.cpp
        tests/test_FleetBackpressure.cpp
        tests/test_IngestProxyTree.cpp
        tests/test_DeviceRegistry.cpp
        tests/test_RegistryMirror.cpp
        tests/test_Dashboard.cpp
        tests/test_RecordingIndex.cpp
        tests/test_Recorder.cpp
        tests/test_Replayer.cpp
        tests/test_AlertRules.cpp
        tests/test_Alerter.cpp
        tests/test_LegacyFrameDecoder.cpp
        tests/test_LegacyGateway.cpp
        tests/test_FleetSecurity.cpp
        tests/test_RolloutPlan.cpp
        tests/test_RolloutServer.cpp

        tests/test_ArenaDefinitions.cpp
        tests/test_ArenaMessages.cpp
        tests/test_World.cpp
        tests/test_TickClock.cpp
        tests/test_InputQueue.cpp
        tests/test_SnapshotBuilder.cpp
        tests/test_InterestFilter.cpp
        tests/test_ReplayRecorder.cpp
        tests/test_Room.cpp
        tests/test_RoomServer.cpp
        tests/test_ArenaCheats.cpp
        tests/test_ArenaView.cpp
        tests/test_PlayerClient.cpp
        tests/test_BotClient.cpp
        tests/test_Lobby.cpp
        tests/test_Spectators.cpp
    )
    target_compile_definitions(${PROJECT_NAME}_test PRIVATE
        NETCOM_TEST_EXPECTED_DRAFT=$<BOOL:${LET_USE_DRAFT_API}>
        NETCOM_TEST_EXPECTED_IPC=$<NOT:$<PLATFORM_ID:Windows>>
        NETCOM_TEST_FLEET_DIRECTORY="${PROJECT_BINARY_DIR}/tests/fleet"
    )

    # the fleet tests write recordings, key files and allow-lists into a directory of the build
    file(MAKE_DIRECTORY ${PROJECT_BINARY_DIR}/tests/fleet)
    target_link_libraries(${PROJECT_NAME}_test PRIVATE
        ${PROJECT_NAME}_settings
        ${PROJECT_NAME}_ledger_lib
        ${PROJECT_NAME}_jobq_lib
        ${PROJECT_NAME}_fleet_lib
        ${PROJECT_NAME}_arena_lib
        ${PROJECT_NAME}_common_lib
        ${PROJECT_NAME}_modules
        ${PROJECT_NAME}_compression_lib
        ${PROJECT_NAME}_zlib_lib
        ${PROJECT_NAME}_msgpack_c_lib
        ${PROJECT_NAME}_sqlite_lib
        Catch2::Catch2
    )

    # the draft API tests are built only in the draft API build
    if (LET_USE_DRAFT_API)
        target_sources(${PROJECT_NAME}_test PRIVATE
            tests/test_DraftApi.cpp
            tests/test_DraftMulticast.cpp
            tests/test_DraftDgram.cpp
            tests/test_DraftOptions.cpp
            tests/test_DraftTuning.cpp
            tests/test_DraftPresence.cpp
            tests/test_DraftSubscriptions.cpp
            tests/test_ManualLastValueCache.cpp
            tests/test_DraftPoller.cpp
            tests/test_DraftIntrospection.cpp
            tests/test_LanFeed.cpp
            tests/test_PipeStatsMonitor.cpp
            tests/test_WorkerQueueProbe.cpp
        )
    endif()

    # the transport test builds expect their transports, the default build expects none of them
    target_compile_definitions(${PROJECT_NAME}_test PRIVATE
        NETCOM_TEST_EXPECTED_WS=$<BOOL:${NETCOM_HAVE_WS}>
        NETCOM_TEST_EXPECTED_WSS=$<BOOL:${LIBZMQ_HAVE_WSS}>
        NETCOM_TEST_EXPECTED_PGM=$<BOOL:${NETCOM_HAVE_PGM}>
        NETCOM_TEST_EXPECTED_NORM=$<BOOL:${NETCOM_HAVE_NORM}>
        NETCOM_TEST_EXPECTED_VMCI=$<BOOL:${NETCOM_HAVE_VMCI}>
        NETCOM_TEST_EXPECTED_LINUX_OPTIONS=$<PLATFORM_ID:Linux>
    )

    # the WebSocket tests are built only in the WebSocket and TLS test builds
    if (NETCOM_HAVE_WS)
        target_sources(${PROJECT_NAME}_test PRIVATE
            tests/test_TransportWebSocket.cpp
            tests/test_WebRelay.cpp
        )
        target_compile_definitions(${PROJECT_NAME}_test PRIVATE
            NETCOM_TEST_EXPECTED_CONNECTION_LIMIT=$<NOT:$<PLATFORM_ID:Windows>>
        )
    endif()

    # the secure WebSocket tests are built only in the TLS test build, they read the certificates of the build
    if (NETCOM_HAVE_WSS)
        target_sources(${PROJECT_NAME}_test PRIVATE
            tests/test_DraftSecureWebSocket.cpp
        )
        target_compile_definitions(${PROJECT_NAME}_test PRIVATE
            NETCOM_TEST_CERT_DIRECTORY="${NETCOM_TEST_CERT_DIRECTORY}"
        )
    endif()

    # the PGM tests are built only in the PGM test build
    if (NETCOM_HAVE_PGM)
        target_sources(${PROJECT_NAME}_test PRIVATE
            tests/test_TransportPgm.cpp
            tests/test_FloorRelay.cpp
        )
    endif()

    # the NORM tests are built only in the NORM test build
    if (NETCOM_HAVE_NORM)
        target_sources(${PROJECT_NAME}_test PRIVATE
            tests/test_DraftNorm.cpp
        )
    endif()

    # the VMCI and TIPC tests are built only in the VMCI test build
    if (NETCOM_HAVE_VMCI)
        target_sources(${PROJECT_NAME}_test PRIVATE
            tests/test_TransportVm.cpp
        )
    endif()
endif()

# copy the golden files of the tests next to the test executable
if (NETCOM_BUILD_TESTS AND EXISTS ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_data)
    file(COPY ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_data DESTINATION ${PROJECT_BINARY_DIR}/tests)
endif()

# introduce test
if (NETCOM_BUILD_TESTS)
    enable_testing()
    add_test(
        NAME ${PROJECT_NAME}_test
        COMMAND ${PROJECT_NAME}_test
        --reporter JUnit::out=test_results_junit.xml
        --reporter xml::out=test_results.xml
        --reporter console
    )

    # the end to end script of netcom_cli runs real processes, it needs the program and the example it talks to
    if (NOT WIN32 AND NETCOM_BUILD_BINARIES)
        add_test(
            NAME ${PROJECT_NAME}_cli_test
            COMMAND ${CMAKE_CURRENT_SOURCE_DIR}/tests/e2e/netcom_cli_test.sh ${PROJECT_BINARY_DIR}
        )
    endif()
endif()

# alias, export and install the libraries for the consumers, the compression library with the zlib it links
set(EXPORTED_LIBRARIES
    settings
    version
    zeromq
    messagepack
    sodium
    core_lib
    message_lib
    transport_lib
    security_lib
    patterns_lib
)
if (TARGET ${PROJECT_NAME}_compression_lib)
    list(APPEND EXPORTED_LIBRARIES zlib_lib compression_lib)
endif()
foreach (LIBRARY ${EXPORTED_LIBRARIES})
    # name the alias and the export without the library suffix
    string(REGEX REPLACE "_lib$" "" ALIAS_NAME ${LIBRARY})
    add_library(${PROJECT_NAME}::${ALIAS_NAME} ALIAS ${PROJECT_NAME}_${LIBRARY})
    set_target_properties(${PROJECT_NAME}_${LIBRARY} PROPERTIES EXPORT_NAME ${ALIAS_NAME})

    # install the library into the export of the package
    install(
        TARGETS ${PROJECT_NAME}_${LIBRARY}
        EXPORT ${PROJECT_NAME}-targets
        ARCHIVE DESTINATION ${CMAKE_INSTALL_LIBDIR}
    )

    # install the headers of a module library with the include tree, the compression headers are in message
    if (LIBRARY MATCHES "_lib$" AND IS_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}/${ALIAS_NAME}/include)
        install(
            DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}/${ALIAS_NAME}/include
            DESTINATION ${CMAKE_INSTALL_INCLUDEDIR}/${PROJECT_NAME}/${ALIAS_NAME}
            FILES_MATCHING PATTERN "*.h"
        )
    endif()
endforeach()
install(
    EXPORT ${PROJECT_NAME}-targets
    NAMESPACE ${PROJECT_NAME}::
    DESTINATION ${PACKAGE_DIRECTORY}
)

# write the package configuration that loads the dependencies before the libraries
file(WRITE ${PROJECT_BINARY_DIR}/${PROJECT_NAME}Config.cmake
    "include(CMakeFindDependencyMacro)\n"
    "include(\${CMAKE_CURRENT_LIST_DIR}/${PROJECT_NAME}-sodium-targets.cmake)\n"
    "find_dependency(Threads)\n"
    "find_dependency(ZeroMQ CONFIG)\n"
    "find_dependency(cppzmq CONFIG)\n"
    "find_dependency(msgpack-cxx CONFIG)\n"
    "include(\${CMAKE_CURRENT_LIST_DIR}/${PROJECT_NAME}-targets.cmake)\n"
)
include(CMakePackageConfigHelpers)
write_basic_package_version_file(${PROJECT_BINARY_DIR}/${PROJECT_NAME}ConfigVersion.cmake
    VERSION ${APP_VERSION_STRING}
    COMPATIBILITY SameMajorVersion
)
install(
    FILES
    ${PROJECT_BINARY_DIR}/${PROJECT_NAME}Config.cmake
    ${PROJECT_BINARY_DIR}/${PROJECT_NAME}ConfigVersion.cmake
    DESTINATION ${PACKAGE_DIRECTORY}
)

# enable the warnings and the optimizers of the main project
if (NETCOM_IS_MAIN_PROJECT)
    # compiler flag add macro
    macro(add_compiler_flags)
        foreach (flag ${ARGV})
            set(CMAKE_CXX_FLAGS "${CMAKE_CXX_FLAGS} ${flag}")
        endforeach()
    endmacro()

    # enable additional warnings
    add_compiler_flags(-Wall)
    add_compiler_flags(-Wextra)
    add_compiler_flags(-Wpedantic)
    add_compiler_flags(-Wconversion)
    add_compiler_flags(-Werror)
    add_compiler_flags(-pedantic-errors)
    add_compiler_flags(-fstrict-aliasing)
    add_compiler_flags(-fvisibility=hidden)
    add_compiler_flags(-fdiagnostics-show-option)
    add_compiler_flags(-Wconversion)
    add_compiler_flags(-Wold-style-cast)
    add_compiler_flags(-Wfloat-equal)
    add_compiler_flags(-Wlogical-op)
    add_compiler_flags(-Wundef)
    add_compiler_flags(-Wredundant-decls)
    add_compiler_flags(-Wwrite-strings)
    add_compiler_flags(-Wpointer-arith)
    add_compiler_flags(-Wcast-qual)
    add_compiler_flags(-Wformat=2)
    add_compiler_flags(-Wswitch-default)
    add_compiler_flags(-Wmissing-include-dirs)
    add_compiler_flags(-Wcast-align)
    add_compiler_flags(-Wnon-virtual-dtor)
    add_compiler_flags(-Wsign-conversion)
    add_compiler_flags(-Wdisabled-optimization)
    add_compiler_flags(-Winvalid-pch)
    add_compiler_flags(-Woverloaded-virtual)
    add_compiler_flags(-Wunused-but-set-variable)
    add_compiler_flags(-Wunused-result)
    add_compiler_flags(-Wsuggest-attribute=format)
    add_compiler_flags(-Wsuggest-attribute=noreturn)
    add_compiler_flags(-Wnoexcept)
    add_compiler_flags(-Wno-missing-field-initializers)
    add_compiler_flags(-Wdouble-promotion)
    add_compiler_flags(-Wtrampolines)
    add_compiler_flags(-Wzero-as-null-pointer-constant)
    add_compiler_flags(-Wvector-operation-performance)
    add_compiler_flags(-Wshift-overflow=2)
    add_compiler_flags(-Wduplicated-cond)
    add_compiler_flags(-Walloc-zero)
    add_compiler_flags(-Walloca)
    add_compiler_flags(-Wduplicated-branches)
    if (CMAKE_BUILD_TYPE STREQUAL "Debug")
        add_compiler_flags(-Wstrict-overflow=2)
        add_compiler_flags(-Wsuggest-attribute=const)
        add_compiler_flags(-Wsuggest-attribute=pure)
        add_compiler_flags(-Wsuggest-final-methods)
        add_compiler_flags(-Wsuggest-final-types)

        # the C++98 compatibility warnings exist in Clang only, GCC names every unknown one in a failed build
        if (CMAKE_CXX_COMPILER_ID MATCHES "Clang")
            add_compiler_flags(-Wno-c++98-compat)
            add_compiler_flags(-Wno-c++98-compat-pedantic)
            add_compiler_flags(-Wno-c++98-compat-bind-to-temporary-copy)
            add_compiler_flags(-Wno-c++98-compat-local-type-template-args)
        endif()
    endif()

    # add optimizers on builds
    if (CMAKE_BUILD_TYPE STREQUAL "Debug")
        set(CMAKE_CXX_FLAGS "${CMAKE_CXX_FLAGS} -g -O0")
    elseif (CMAKE_BUILD_TYPE STREQUAL "Release")
        set(CMAKE_CXX_FLAGS "${CMAKE_CXX_FLAGS} -O2")
    endif()
endif()

# check the compiler of the fuzz executables
if (NETCOM_IS_MAIN_PROJECT AND CMAKE_CXX_FLAGS MATCHES "fuzzer-no-link" AND NOT CMAKE_CXX_COMPILER_ID MATCHES "Clang")
    message(FATAL_ERROR "The fuzz executables need Clang")
endif()

# debug the project
string(SUBSTRING ${APP_GIT_HASH} 0 10 APP_GIT_HASH_SHORT)
message(STATUS "###################################################")
if (NETCOM_IS_MAIN_PROJECT)
    message(STATUS ">>> PROJECT_NAME        : ${PROJECT_NAME}      ")
else()
    message(STATUS ">>> PROJECT_NAME        : ${PROJECT_NAME} (sub)")
endif()
message(STATUS ">>> APP_VERSION_STRING  : ${APP_VERSION_STRING}    ")
message(STATUS ">>> APP_GIT_HASH        : ${APP_GIT_HASH_SHORT}    ")
message(STATUS ">>> CXX_COMPILER        : ${CMAKE_CXX_COMPILER_ID} ${CMAKE_CXX_COMPILER_VERSION}")
message(STATUS ">>> LIBZMQ_VERSION      : ${LIBZMQ_VERSION_MAJOR}.${LIBZMQ_VERSION_MINOR}.${LIBZMQ_VERSION_PATCH}")
message(STATUS ">>> LIBZMQ_CURVE        : ${LIBZMQ_HAVE_CURVE}    ")
message(STATUS ">>> LET_USE_DRAFT_API   : ${LET_USE_DRAFT_API}    ")
message(STATUS ">>> TEST_TRANSPORTS     : ws=${NETCOM_HAVE_WS} wss=${LIBZMQ_HAVE_WSS} pgm=${NETCOM_HAVE_PGM}")
message(STATUS ">>> TEST_TRANSPORTS     : norm=${NETCOM_HAVE_NORM} vmci=${NETCOM_HAVE_VMCI}")
message(STATUS "###################################################")
