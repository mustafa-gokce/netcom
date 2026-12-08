# restrict outdated cmake versions
cmake_minimum_required(VERSION 3.16)

# set version numbers
set(APP_VERSION_MAJOR 0)
set(APP_VERSION_MINOR 1)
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

# set project name, C is the language of libsodium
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

# require C++ 2017 of the consumers of the libraries
target_compile_features(${PROJECT_NAME}_settings INTERFACE cxx_std_17)

# link the Windows executables without the DLLs of the MinGW runtime
target_link_options(${PROJECT_NAME}_settings INTERFACE $<$<PLATFORM_ID:Windows>:-static>)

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

    core/include/Utils.h core/src/Utils.cpp
)
target_link_libraries(${PROJECT_NAME}_core_lib PRIVATE
    ${PROJECT_NAME}_settings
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
message(STATUS "###################################################")
