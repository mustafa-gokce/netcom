#!/bin/bash

#
# run_examples.sh
#
# Run every example program of a build directory and fail when one of them does not end with exit code 0.
#
# The script builds nothing, the build directory must hold every example program.
# Every example ends by itself in its default mode, a long-running one gets the arguments that examples/README.md lists
# for the runner, so its output stays deterministic. The draft example is skipped with a line when it is not built.
# So is every other example that only a build with the draft API, PGM or NORM has.
# So is an example of the WebSocket, TLS or VMCI test build in every build without that transport.
# Exit code 0 of an example is the expected result, 1 is not, 64 is a wrong command line.
# Every example must also answer --help with its usage on the standard output and exit code 0, and an unknown option with
# its usage on the standard error and exit code 64.
# Every example runs before the exit code is set.
#
# usage: tools/run_examples.sh [build directory]
#

set -euo pipefail

# settings with overridable defaults
SOURCE_DIRECTORY="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
readonly SOURCE_DIRECTORY
readonly TIMEOUT_SECONDS="${TIMEOUT_SECONDS:-60}"
readonly RUN_SECONDS="${RUN_SECONDS:-2}"

# print the usage text
print_usage() {
    echo "usage: tools/run_examples.sh [build directory]"
    echo "  build directory  CMake build directory with the example programs (default build)"
    echo "  TIMEOUT_SECONDS stops an example after that time (default ${TIMEOUT_SECONDS})"
    echo "  RUN_SECONDS sets the run time of the examples that take --seconds (default ${RUN_SECONDS})"
}

# check the arguments
if [[ $# -ge 1 && "$1" == "--help" ]]; then
    print_usage
    exit 0
fi
if [[ $# -gt 1 ]]; then
    echo "unexpected argument: $2" >&2
    print_usage >&2
    exit 64
fi

# select the build directory
BUILD_DIRECTORY="$(cd "${1:-${SOURCE_DIRECTORY}/build}" && pwd)"
readonly BUILD_DIRECTORY
WORK_DIRECTORY="$(mktemp -d)"
readonly WORK_DIRECTORY

# remove the work directory on exit
clean_up() {
    rm -rf "${WORK_DIRECTORY}"
}
trap clean_up EXIT

# get the runner arguments of an example from its row in examples/README.md, none when it has no row
get_example_arguments() {
    local example_name="$1"
    local index_file="${SOURCE_DIRECTORY}/examples/README.md"
    if [[ ! -f "${index_file}" ]]; then
        return 0
    fi
    awk -F '|' -v name="${example_name}" -v seconds="${RUN_SECONDS}" '
        $2 ~ "^ *" name " *$" {
            arguments = $4
            gsub(/`/, "", arguments)
            gsub(/^ +| +$/, "", arguments)
            gsub(/SECONDS/, seconds, arguments)
            print arguments
            exit
        }' "${index_file}"
}

# get the part of libzmq that a build needs for an example, empty for an example of every build
get_example_build_part() {
    case "$1" in
        *draft* | 43_multicast_radio_dish | 44_dgram_gateway) echo "the draft API" ;;
        45_pgm_feed) echo "PGM" ;;
        46_norm_feed) echo "NORM" ;;
        47_websocket) echo "WebSocket" ;;
        48_secure_websocket) echo "TLS" ;;
        49_vm_transports) echo "VMCI" ;;
        *) echo "" ;;
    esac
}

# run an example with its runner arguments
run_example() {
    local program="$1"
    local log_file="$2"
    local example_name="$3"
    local arguments=()
    read -r -a arguments <<< "$(get_example_arguments "${example_name}")"
    timeout "${TIMEOUT_SECONDS}" "${program}" "${arguments[@]}" > "${log_file}" 2>&1
}

# check the usage contract of an example: --help prints the usage on the standard output and ends with 0,
# an unknown option names its reason and prints the usage on the standard error and ends with 64
check_usage() {
    local program="$1"
    local program_name="$2"
    local help_status=0
    local misuse_status=0
    timeout "${TIMEOUT_SECONDS}" "${program}" --help > "${WORK_DIRECTORY}/help.out" 2> "${WORK_DIRECTORY}/help.err" || help_status=$?
    timeout "${TIMEOUT_SECONDS}" "${program}" --unknown-option > "${WORK_DIRECTORY}/misuse.out" 2> "${WORK_DIRECTORY}/misuse.err" || misuse_status=$?
    if [[ "${help_status}" != "0" || -s "${WORK_DIRECTORY}/help.err" ]] \
       || [[ "$(head -n 1 "${WORK_DIRECTORY}/help.out")" != "usage: ${program_name} [options]"* ]]; then
        echo "usage   ${program_name}: --help must print the usage on the standard output and end with 0 (exit code ${help_status})" >&2
        return 1
    fi
    if [[ "${misuse_status}" != "64" || -s "${WORK_DIRECTORY}/misuse.out" ]] \
       || ! grep -q "^usage: ${program_name} \[options\]" "${WORK_DIRECTORY}/misuse.err"; then
        echo "usage   ${program_name}: an unknown option must print the usage on the standard error and end with 64 (exit code ${misuse_status})" >&2
        return 1
    fi
    return 0
}

# run every example of the examples directory in the order of its number
failed_examples=()
skipped_examples=()
passed_count=0
for source_file in "${SOURCE_DIRECTORY}"/examples/[0-9][0-9]_*.cpp; do
    # skip the pattern itself when there is no example yet
    if [[ ! -e "${source_file}" ]]; then
        continue
    fi
    example_name="$(basename "${source_file}" .cpp)"
    program_name="netcom_example_${example_name}"
    program="${BUILD_DIRECTORY}/${program_name}"
    log_file="${WORK_DIRECTORY}/${program_name}.log"

    # program must be built, the draft example only in the draft build
    if [[ ! -x "${program}" && "${example_name}" == *draft* ]]; then
        echo "skipped  ${program_name} (not built without the draft API)"
        skipped_examples+=("${program_name}")
        continue
    fi

    # an example of another part of libzmq only in a build with that part
    build_part="$(get_example_build_part "${example_name}")"
    if [[ ! -x "${program}" && -n "${build_part}" ]]; then
        echo "skipped  ${program_name} (not built without ${build_part})"
        skipped_examples+=("${program_name}")
        continue
    fi
    if [[ ! -x "${program}" ]]; then
        echo "failed   ${program_name} (not found in ${BUILD_DIRECTORY})" >&2
        failed_examples+=("${program_name}")
        continue
    fi

    # run the example and keep its exit code
    exit_code=0
    run_example "${program}" "${log_file}" "${example_name}" || exit_code=$?
    if [[ "${exit_code}" != "0" ]]; then
        cat "${log_file}" >&2 2>/dev/null || true
        echo "failed   ${program_name} (exit code ${exit_code})" >&2
        failed_examples+=("${program_name}")
        continue
    fi
    if ! check_usage "${program}" "${program_name}"; then
        failed_examples+=("${program_name}")
        continue
    fi
    echo "passed   ${program_name}"
    passed_count=$((passed_count + 1))
done

# notify the user
if [[ ${#failed_examples[@]} -gt 0 ]]; then
    echo "examples failed: $(IFS=,; echo "${failed_examples[*]}")" >&2
    exit 1
fi
echo "examples passed: ${passed_count}, skipped: ${#skipped_examples[@]}"
