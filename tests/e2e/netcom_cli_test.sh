#!/bin/bash

#
# netcom_cli_test.sh
#
# End-to-end test of netcom_cli with real processes on 127.0.0.1.
#
# The script builds nothing, the build directory must hold netcom_cli and the example 33 program.
# It checks --help and --version (exit 0), a wrong command line (exit 64, the reason and the usage on the standard
# error), capabilities, dump with a refused file, keygen, ping and control against a running program, and send with
# listen for the socket types pub with sub and push with pull. Every program binds tcp://127.0.0.1:* and the script
# reads the bound endpoint from its "Started <Class> on <endpoint>" line, so no port is fixed.
# Every case runs before the exit code is set, 0 means that every case passed.
#
# usage: tests/e2e/netcom_cli_test.sh [build directory]
#

set -euo pipefail

# settings with overridable defaults
SOURCE_DIRECTORY="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
readonly SOURCE_DIRECTORY
BUILD_DIRECTORY="${BUILD_DIRECTORY:-${SOURCE_DIRECTORY}/build}"
readonly TIMEOUT_SECONDS="${TIMEOUT_SECONDS:-60}"

# print the usage text
print_usage() {
    echo "usage: tests/e2e/netcom_cli_test.sh [build directory]"
    echo "  build directory  CMake build directory with netcom_cli (default ${BUILD_DIRECTORY})"
    echo "  TIMEOUT_SECONDS stops a program after that time (default ${TIMEOUT_SECONDS})"
}

# check the arguments
if [[ $# -ge 1 && "$1" == "--help" ]]; then
    print_usage
    exit 0
fi
if [[ $# -gt 1 || ( $# -eq 1 && "$1" == -* ) ]]; then
    echo "unexpected argument: $1" >&2
    print_usage >&2
    exit 64
fi
if [[ $# -eq 1 ]]; then
    BUILD_DIRECTORY="$1"
fi
BUILD_DIRECTORY="$(cd "${BUILD_DIRECTORY}" && pwd)"
readonly BUILD_DIRECTORY
readonly CLI="${BUILD_DIRECTORY}/netcom_cli"
readonly SERVER="${BUILD_DIRECTORY}/netcom_example_33_heartbeat_control"
for program in "${CLI}" "${SERVER}"; do
    if [[ ! -x "${program}" ]]; then
        echo "${program} is not built" >&2
        exit 1
    fi
done
WORK_DIRECTORY="$(mktemp -d)"
readonly WORK_DIRECTORY

# stop the programs that are still running and remove the work directory on exit
clean_up() {
    local job
    for job in $(jobs -p); do
        kill "${job}" 2>/dev/null || true
    done
    rm -rf "${WORK_DIRECTORY}"
}
trap clean_up EXIT

# count the cases
passed_count=0
failed_count=0

# report a case
report() {
    local name="$1"
    local result="$2"
    if [[ "${result}" == "pass" ]]; then
        echo "passed   ${name}"
        passed_count=$((passed_count + 1))
    else
        echo "failed   ${name}" >&2
        failed_count=$((failed_count + 1))
    fi
}

# run a command with the timeout, keep its standard output and error in files and expose its exit code
run_cli() {
    local exit_code=0
    timeout "${TIMEOUT_SECONDS}" "${CLI}" "$@" > "${WORK_DIRECTORY}/out.txt" 2> "${WORK_DIRECTORY}/err.txt" || exit_code=$?
    echo "${exit_code}"
}

# wait until a file holds a line that matches the pattern, then print the matching line
wait_for_line() {
    local file="$1"
    local pattern="$2"
    for _ in $(seq 1 100); do
        if grep -E -q "${pattern}" "${file}" 2>/dev/null; then
            grep -E -m 1 "${pattern}" "${file}"
            return 0
        fi
        sleep 0.1
    done
    return 1
}

# get the endpoint of a "Started <Class> on <endpoint>" line
get_endpoint() {
    sed -E 's/^Started [A-Za-z]+ on //'
}

# --help answers on the standard output with the exit code 0
exit_code="$(run_cli --help)"
if [[ "${exit_code}" == "0" && "$(head -n 1 "${WORK_DIRECTORY}/out.txt")" == "usage: netcom_cli [options] COMMAND [ARGUMENT...]" \
      && ! -s "${WORK_DIRECTORY}/err.txt" ]]; then
    report "help" "pass"
else
    report "help" "fail"
fi

# --version answers on the standard output with the exit code 0
exit_code="$(run_cli --version)"
if [[ "${exit_code}" == "0" ]] && grep -E -q '^netcom_cli [0-9]+\.[0-9]+\.[0-9]+ \(' "${WORK_DIRECTORY}/out.txt"; then
    report "version" "pass"
else
    report "version" "fail"
fi

# a wrong command line names its reason and prints the usage on the standard error and ends with the exit code 64
for arguments in "--bogus" "bogus" "ping" "capabilities extra" "send req tcp://127.0.0.1:1 text" "control tcp://127.0.0.1:1 restart" ""; do
    # shellcheck disable=SC2086
    exit_code="$(run_cli ${arguments})"
    if [[ "${exit_code}" == "64" && ! -s "${WORK_DIRECTORY}/out.txt" ]] && grep -q "^netcom_cli: " "${WORK_DIRECTORY}/err.txt" \
       && grep -q "^usage: netcom_cli \[options\] COMMAND" "${WORK_DIRECTORY}/err.txt"; then
        report "misuse: ${arguments:-no arguments}" "pass"
    else
        report "misuse: ${arguments:-no arguments}" "fail"
    fi
done

# capabilities prints the capability line
exit_code="$(run_cli capabilities)"
if [[ "${exit_code}" == "0" ]] && grep -E -q '^libzmq [0-9]+\.[0-9]+\.[0-9]+ curve=1 ' "${WORK_DIRECTORY}/out.txt"; then
    report "capabilities" "pass"
else
    report "capabilities" "fail"
fi

# dump prints a file as text and names the status of a file that it refuses
printf '\x93\x01\x02\x03' > "${WORK_DIRECTORY}/array.msgpack"
exit_code="$(run_cli dump "${WORK_DIRECTORY}/array.msgpack")"
if [[ "${exit_code}" == "0" && "$(head -n 1 "${WORK_DIRECTORY}/out.txt")" == "array 3" ]]; then
    report "dump" "pass"
else
    report "dump" "fail"
fi
printf '\xdd\xff\xff\xff\xff' > "${WORK_DIRECTORY}/bomb.msgpack"
exit_code="$(run_cli dump "${WORK_DIRECTORY}/bomb.msgpack")"
if [[ "${exit_code}" == "1" && "$(cat "${WORK_DIRECTORY}/out.txt")" == "LIMIT_EXCEEDED" ]]; then
    report "dump of a bomb" "pass"
else
    report "dump of a bomb" "fail"
fi

# keygen writes the key files into an existing directory and prints the public key only
mkdir "${WORK_DIRECTORY}/keys"
exit_code="$(run_cli keygen --directory "${WORK_DIRECTORY}/keys" --name server)"
if [[ "${exit_code}" == "0" && -f "${WORK_DIRECTORY}/keys/server.key" && -f "${WORK_DIRECTORY}/keys/server.key_secret" ]] \
   && grep -q "^public key: " "${WORK_DIRECTORY}/out.txt" \
   && ! grep -q -F "$(sed -n 2p "${WORK_DIRECTORY}/keys/server.key_secret")" "${WORK_DIRECTORY}/out.txt"; then
    report "keygen" "pass"
else
    report "keygen" "fail"
fi

# ping and control against a running program that binds a wildcard control endpoint
timeout "${TIMEOUT_SECONDS}" "${SERVER}" --seconds 60 --endpoint "tcp://127.0.0.1:*" > "${WORK_DIRECTORY}/server.txt" 2> "${WORK_DIRECTORY}/server.err" &
server_job=$!
if started_line="$(wait_for_line "${WORK_DIRECTORY}/server.txt" '^Started ControlServer on tcp://127\.0\.0\.1:[0-9]+$')"; then
    endpoint="$(echo "${started_line}" | get_endpoint)"
    exit_code="$(run_cli ping "${endpoint}" --attempts 2)"
    if [[ "${exit_code}" == "0" ]] && grep -q "^2 sent, 2 answered$" "${WORK_DIRECTORY}/out.txt"; then
        report "ping" "pass"
    else
        report "ping" "fail"
    fi
    exit_code="$(run_cli control "${endpoint}" statistics)"
    if [[ "${exit_code}" == "0" ]] && grep -q "^STATISTICS: running$" "${WORK_DIRECTORY}/out.txt" \
       && grep -q "^known_peers" "${WORK_DIRECTORY}/out.txt"; then
        report "control statistics" "pass"
    else
        report "control statistics" "fail"
    fi
    exit_code="$(run_cli control "${endpoint}" stop)"
    server_exit_code=0
    wait "${server_job}" || server_exit_code=$?
    if [[ "${exit_code}" == "0" && "${server_exit_code}" == "0" ]] && grep -q "^STOP: stopping$" "${WORK_DIRECTORY}/out.txt"; then
        report "control stop" "pass"
    else
        report "control stop" "fail"
    fi
else
    kill "${server_job}" 2>/dev/null || true
    report "ping" "fail"
    report "control statistics" "fail"
    report "control stop" "fail"
fi

# a control command to an endpoint that nobody serves ends after its bounded retries with one report
exit_code="$(run_cli control tcp://127.0.0.1:1 status --timeout 100)"
if [[ "${exit_code}" == "1" ]] && grep -q "EXHAUSTED after 5 attempts" "${WORK_DIRECTORY}/err.txt"; then
    report "control retries" "pass"
else
    report "control retries" "fail"
fi

# send pub binds, waits for the first subscription and publishes, listen sub receives
timeout "${TIMEOUT_SECONDS}" "${CLI}" send pub "tcp://127.0.0.1:*" hello --count 3 --wait 20000 > "${WORK_DIRECTORY}/send.txt" 2> "${WORK_DIRECTORY}/send.err" &
send_job=$!
if started_line="$(wait_for_line "${WORK_DIRECTORY}/send.txt" '^Started Publisher on tcp://127\.0\.0\.1:[0-9]+$')"; then
    endpoint="$(echo "${started_line}" | get_endpoint)"
    exit_code="$(run_cli listen sub "${endpoint}" --limit 3 --seconds 20)"
    send_exit_code=0
    wait "${send_job}" || send_exit_code=$?
    if [[ "${exit_code}" == "0" && "${send_exit_code}" == "0" ]] && grep -q "^received 3, missed 0$" "${WORK_DIRECTORY}/out.txt" \
       && grep -q "request=3 " "${WORK_DIRECTORY}/out.txt"; then
        report "send pub and listen sub" "pass"
    else
        report "send pub and listen sub" "fail"
    fi
else
    kill "${send_job}" 2>/dev/null || true
    report "send pub and listen sub" "fail"
fi

# listen pull binds, send push connects and sends
timeout "${TIMEOUT_SECONDS}" "${CLI}" listen pull "tcp://127.0.0.1:*" --limit 2 --seconds 20 > "${WORK_DIRECTORY}/listen.txt" 2> "${WORK_DIRECTORY}/listen.err" &
listen_job=$!
if started_line="$(wait_for_line "${WORK_DIRECTORY}/listen.txt" '^Started Puller on tcp://127\.0\.0\.1:[0-9]+$')"; then
    endpoint="$(echo "${started_line}" | get_endpoint)"
    exit_code="$(run_cli send push "${endpoint}" job --count 2)"
    listen_exit_code=0
    wait "${listen_job}" || listen_exit_code=$?
    if [[ "${exit_code}" == "0" && "${listen_exit_code}" == "0" ]] && grep -q "^received 2, missed 0$" "${WORK_DIRECTORY}/listen.txt"; then
        report "send push and listen pull" "pass"
    else
        report "send push and listen pull" "fail"
    fi
else
    kill "${listen_job}" 2>/dev/null || true
    report "send push and listen pull" "fail"
fi

# notify the user
if [[ ${failed_count} -gt 0 ]]; then
    echo "netcom_cli cases failed: ${failed_count}, passed: ${passed_count}" >&2
    exit 1
fi
echo "netcom_cli cases passed: ${passed_count}"
