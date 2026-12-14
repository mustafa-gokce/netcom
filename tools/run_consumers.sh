#!/bin/bash

#
# run_consumers.sh
#
# Build and run the consumer projects of the examples and two generated probes against this checkout of netcom.
#
# The examples NN_consume_with_add_subdirectory, NN_consume_with_fetch_content and NN_consume_installed_package are
# found by their names; each builds a program named like its directory without the number, which must exit with 0.
# The fetch content example takes the checkout through FETCHCONTENT_SOURCE_DIR_NETCOM in place of the download.
# The installed package example and the installed probe find netcom with find_package in the prefix that this script
# installs the checkout into, with the tests and the programs of netcom off.
# The standard probe adds the checkout without a C++ standard of its own, netcom must require C++17 of it.
# No compile command of a consumer may hold -Werror or -Wold-style-cast of netcom, and no build may print a compiler
# warning outside dep/; dependency warnings stay allowed as in the main build.
# CC and CXX select the compilers and CMAKE_GENERATOR the generator, as CMake reads them.
#
# usage: tools/run_consumers.sh [--build-dir DIR]
#

set -euo pipefail

# settings with overridable defaults
SOURCE_DIRECTORY="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
readonly SOURCE_DIRECTORY
BUILD_DIRECTORY="${BUILD_DIRECTORY:-${SOURCE_DIRECTORY}/build-consumers}"
readonly BUILD_TYPE="${BUILD_TYPE:-Debug}"
readonly TIMEOUT_SECONDS="${TIMEOUT_SECONDS:-60}"
readonly STANDARD_PROBE_PROJECT="consume_without_cxx_standard"
readonly INSTALLED_PROBE_PROJECT="consume_installed_probe"
readonly JOBS="${JOBS:-${CMAKE_BUILD_PARALLEL_LEVEL:-$(nproc)}}"

# print the usage text
print_usage() {
    echo "usage: tools/run_consumers.sh [--build-dir DIR]"
    echo "  --build-dir DIR  build directory of the projects and of the installed package (default ${BUILD_DIRECTORY})"
    echo "  BUILD_TYPE sets the build type (default ${BUILD_TYPE}), TIMEOUT_SECONDS stops a program after that"
    echo "  time (default ${TIMEOUT_SECONDS}), CC and CXX select the compilers"
    echo "  JOBS sets the build jobs (default ${JOBS}: CMAKE_BUILD_PARALLEL_LEVEL, else the processor count)"
}

# parse the arguments
while [[ $# -gt 0 ]]; do
    case "$1" in
        --build-dir) BUILD_DIRECTORY="$2"; shift 2 ;;
        --help) print_usage; exit 0 ;;
        *) echo "unknown option: $1" >&2; print_usage >&2; exit 64 ;;
    esac
done
mkdir -p "${BUILD_DIRECTORY}"
BUILD_DIRECTORY="$(cd "${BUILD_DIRECTORY}" && pwd)"
readonly BUILD_DIRECTORY
readonly INSTALL_DIRECTORY="${BUILD_DIRECTORY}/netcom-install"

# configure and build a project with its compile commands and a build log
build_project() {
    local project="$1"
    local project_directory="$2"
    shift 2
    echo "build    ${project}"
    cmake -S "${project_directory}" -B "${BUILD_DIRECTORY}/${project}" \
        -DCMAKE_BUILD_TYPE="${BUILD_TYPE}" -DCMAKE_EXPORT_COMPILE_COMMANDS=ON "$@"
    cmake --build "${BUILD_DIRECTORY}/${project}" --parallel "${JOBS}" 2>&1 | tee "${BUILD_DIRECTORY}/${project}.build.log"
}

# build the checkout without its tests and programs and install it into the prefix of the installed consumers
install_netcom() {
    echo "install  netcom into ${INSTALL_DIRECTORY}"
    cmake -S "${SOURCE_DIRECTORY}" -B "${BUILD_DIRECTORY}/netcom" -DCMAKE_BUILD_TYPE="${BUILD_TYPE}" \
        -DNETCOM_BUILD_BINARIES=OFF -DNETCOM_BUILD_TESTS=OFF
    cmake --build "${BUILD_DIRECTORY}/netcom" --parallel "${JOBS}"
    cmake --install "${BUILD_DIRECTORY}/netcom" --prefix "${INSTALL_DIRECTORY}"
}

# write the source of a probe that builds an endpoint with the core library and reports the CURVE of libzmq
write_probe_source() {
    local probe_directory="$1"
    mkdir -p "${probe_directory}"
    cat > "${probe_directory}/main.cpp" << 'PROBE_SOURCE'
#include <iostream>

#include <zmq.h>

#include "core/include/Endpoint.h"

int main()
{
    std::cout << "probe " << netcom::Endpoint::getTcpWildcardEndpoint("127.0.0.1")
              << " curve=" << zmq_has("curve") << std::endl;
    return zmq_has("curve") == 1 ? 0 : 1;
}
PROBE_SOURCE
}

# write a consumer that adds the checkout without a C++ standard of its own
write_standard_probe() {
    local probe_directory="${BUILD_DIRECTORY}/${STANDARD_PROBE_PROJECT}-source"
    write_probe_source "${probe_directory}"
    cat > "${probe_directory}/CMakeLists.txt" << PROBE_PROJECT
cmake_minimum_required(VERSION 3.16)
project(${STANDARD_PROBE_PROJECT} LANGUAGES C CXX)
add_subdirectory("${SOURCE_DIRECTORY}" netcom EXCLUDE_FROM_ALL)
add_executable(${STANDARD_PROBE_PROJECT} main.cpp)
target_link_libraries(${STANDARD_PROBE_PROJECT} PRIVATE netcom::settings netcom::core netcom::zeromq)
PROBE_PROJECT
}

# write a consumer of the installed package
write_installed_probe() {
    local probe_directory="${BUILD_DIRECTORY}/${INSTALLED_PROBE_PROJECT}-source"
    write_probe_source "${probe_directory}"
    cat > "${probe_directory}/CMakeLists.txt" << PROBE_PROJECT
cmake_minimum_required(VERSION 3.16)
project(${INSTALLED_PROBE_PROJECT} LANGUAGES C CXX)
find_package(netcom 1.0 CONFIG REQUIRED)
add_executable(${INSTALLED_PROBE_PROJECT} main.cpp)
target_link_libraries(${INSTALLED_PROBE_PROJECT} PRIVATE netcom::settings netcom::core netcom::zeromq netcom::sodium)
PROBE_PROJECT
}

# fail when a compile command of a consumer project holds a warning flag of netcom
check_compile_commands() {
    local project="$1"
    local compile_commands="${BUILD_DIRECTORY}/${project}/compile_commands.json"
    local command_count
    local flagged_count
    if [[ ! -f "${compile_commands}" ]]; then
        echo "failed   ${project}: no compile_commands.json" >&2
        return 1
    fi
    command_count="$(grep -c '"command"' "${compile_commands}" || true)"
    # the file of an entry follows its command, the -isystem paths of a command name dep/ as well
    flagged_count="$(awk '/"command":/ { command = $0 }
        /"file":/ && !/\/dep\// && command ~ /-Werror|-Wold-style-cast/ { count++ }
        END { print count + 0 }' "${compile_commands}")"
    if [[ "${command_count}" == "0" || "${flagged_count}" != "0" ]]; then
        echo "failed   ${project}: ${flagged_count} of ${command_count} compile commands hold -Werror or" \
            "-Wold-style-cast" >&2
        return 1
    fi
    echo "passed   ${project}: no compile command of its own holds -Werror or -Wold-style-cast"
}

# fail when the build of a consumer project printed a compiler warning outside dep/
check_build_output() {
    local project="$1"
    local warning_count
    warning_count="$(grep -i 'warning:' "${BUILD_DIRECTORY}/${project}.build.log" | grep -cv '/dep/' || true)"
    if [[ "${warning_count}" != "0" ]]; then
        echo "failed   ${project}: its build printed ${warning_count} warnings outside dep/" >&2
        return 1
    fi
    echo "passed   ${project}: its build printed no warning outside dep/"
}

# run the program of a consumer project, it must exit with 0
run_project() {
    local project="$1"
    local program="$2"
    local log_file="${BUILD_DIRECTORY}/${project}.run.log"
    timeout "${TIMEOUT_SECONDS}" "${BUILD_DIRECTORY}/${project}/${program}" > "${log_file}" 2>&1 \
        || { cat "${log_file}" >&2; return 1; }
    cat "${log_file}"

    # the generated probes have no usage contract, the examples have
    if [[ "${project}" != [0-9][0-9]_* ]]; then
        return 0
    fi

    # --help must print the usage on the standard output with 0, an unknown option on the standard error with 64
    local help_status=0
    local misuse_status=0
    timeout "${TIMEOUT_SECONDS}" "${BUILD_DIRECTORY}/${project}/${program}" --help > "${log_file}.help" 2> "${log_file}.help.err" || help_status=$?
    timeout "${TIMEOUT_SECONDS}" "${BUILD_DIRECTORY}/${project}/${program}" --unknown-option > "${log_file}.misuse" 2> "${log_file}.misuse.err" || misuse_status=$?
    if [[ "${help_status}" != "0" || -s "${log_file}.help.err" ]] || ! grep -q "^usage: .* \[options\]" "${log_file}.help"; then
        echo "failed   ${project}: --help must print the usage on the standard output and end with 0 (exit code ${help_status})" >&2
        return 1
    fi
    if [[ "${misuse_status}" != "64" || -s "${log_file}.misuse" ]] || ! grep -q "^usage: .* \[options\]" "${log_file}.misuse.err"; then
        echo "failed   ${project}: an unknown option must print the usage on the standard error and end with 64 (exit code ${misuse_status})" >&2
        return 1
    fi
}

# install the checkout for the installed consumers
install_netcom

# build every consumer of the examples
projects=()
programs=()
for project_directory in "${SOURCE_DIRECTORY}"/examples/[0-9][0-9]_consume_*/; do
    # skip the pattern itself when there is no consumer example yet
    if [[ ! -d "${project_directory}" ]]; then
        continue
    fi
    project="$(basename "${project_directory}")"
    case "${project}" in
        *_consume_with_fetch_content)
            build_project "${project}" "${project_directory}" -DFETCHCONTENT_SOURCE_DIR_NETCOM="${SOURCE_DIRECTORY}"
            ;;
        *_consume_installed_package)
            build_project "${project}" "${project_directory}" -DCMAKE_PREFIX_PATH="${INSTALL_DIRECTORY}"
            ;;
        *)
            build_project "${project}" "${project_directory}"
            ;;
    esac
    projects+=("${project}")
    programs+=("${project#[0-9][0-9]_}")
done

# build the two probes
write_standard_probe
build_project "${STANDARD_PROBE_PROJECT}" "${BUILD_DIRECTORY}/${STANDARD_PROBE_PROJECT}-source"
projects+=("${STANDARD_PROBE_PROJECT}")
programs+=("${STANDARD_PROBE_PROJECT}")
write_installed_probe
build_project "${INSTALLED_PROBE_PROJECT}" "${BUILD_DIRECTORY}/${INSTALLED_PROBE_PROJECT}-source" \
    -DCMAKE_PREFIX_PATH="${INSTALL_DIRECTORY}"
projects+=("${INSTALLED_PROBE_PROJECT}")
programs+=("${INSTALLED_PROBE_PROJECT}")

# check and run every consumer
failed_steps=()
for index in "${!projects[@]}"; do
    project="${projects[${index}]}"
    check_compile_commands "${project}" || failed_steps+=("${project} compile commands")
    check_build_output "${project}" || failed_steps+=("${project} warnings")
    if run_project "${project}" "${programs[${index}]}"; then
        echo "passed   ${project}"
    else
        echo "failed   ${project}" >&2
        failed_steps+=("${project}")
    fi
done

# notify the user
if [[ ${#failed_steps[@]} -gt 0 ]]; then
    echo "consumers failed: $(IFS=,; echo "${failed_steps[*]}")" >&2
    exit 1
fi
echo "consumers passed: ${#projects[@]}, skipped: 0"
