#!/bin/bash

#
# socks_proxy_test.sh
#
# Inherited sockets and SOCKS5 proxies of example 51 (L123).
#
# tools/inherit_socket.py plays the supervisor: it binds a port of the system and starts the example with the socket as
# descriptor 3, which the example adopts with ZMQ_USE_FD. tools/socks5_server.py then runs twice, once without
# authentication and once with the user alice and the password secret of RFC 1929, and the example connects a REQ
# through each. Without a login the requests come back through the proxy; with the login a build with the draft API
# gets its replies and a stable build refuses the login in netcom, so the example passes in both. The script reads the
# lines of each proxy: the CONNECT with the reply 00, and the accepted login in a build with the draft API.
# Every case runs before the exit code is set, 0 means that every case passed. POSIX only: Windows passes no
# descriptor numbers to a child, so the script has no PowerShell twin.
#
# usage: tests/e2e/socks_proxy_test.sh [build directory]
#

set -euo pipefail

# settings with overridable defaults
SOURCE_DIRECTORY="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
readonly SOURCE_DIRECTORY
BUILD_DIRECTORY="${BUILD_DIRECTORY:-${SOURCE_DIRECTORY}/build}"
readonly TIMEOUT_SECONDS="${TIMEOUT_SECONDS:-60}"

# print the usage text
print_usage() {
    echo "usage: tests/e2e/socks_proxy_test.sh [build directory]"
    echo "  build directory  CMake build directory with example 51 (default ${BUILD_DIRECTORY})"
    echo "  TIMEOUT_SECONDS stops a program after that time (default ${TIMEOUT_SECONDS})"
}

# check the arguments
while [[ $# -gt 0 ]]; do
    case "$1" in
        --help) print_usage; exit 0 ;;
        -*) echo "unexpected argument: $1" >&2; print_usage >&2; exit 64 ;;
        *) BUILD_DIRECTORY="$1"; shift ;;
    esac
done
BUILD_DIRECTORY="$(cd "${BUILD_DIRECTORY}" && pwd)"
readonly BUILD_DIRECTORY
readonly EXAMPLE="${BUILD_DIRECTORY}/netcom_example_51_inherited_sockets"
if [[ ! -x "${EXAMPLE}" ]]; then
    echo "${EXAMPLE} is not built" >&2
    exit 1
fi
WORK_DIRECTORY="$(mktemp -d)"
readonly WORK_DIRECTORY

# stop the proxies that are still running and remove the work directory on exit, only the trap calls it
# shellcheck disable=SC2317
clean_up() {
    local job
    for job in $(jobs -p); do
        kill "${job}" 2>/dev/null || true
    done
    rm -rf "${WORK_DIRECTORY}"
}
trap clean_up EXIT
FAILED_COUNT=0

# print the result of a case and count a failure
report_case() {
    local name="$1"
    local passed="$2"
    if [[ "${passed}" == "yes" ]]; then
        echo "passed   ${name}"
        return
    fi
    FAILED_COUNT=$((FAILED_COUNT + 1))
    echo "FAILED   ${name}"
}

# start a proxy on a port of the system and expose the port once its first line is there
start_proxy() {
    local log_file="$1"
    shift
    python3 "${SOURCE_DIRECTORY}/tools/socks5_server.py" --port 0 --seconds "${TIMEOUT_SECONDS}" "$@" \
        > "${log_file}" 2>&1 &
    local attempt
    for attempt in $(seq 1 50); do
        if grep -q "^listening on" "${log_file}"; then
            sed -n 's/^listening on 127\.0\.0\.1:\([0-9]*\),.*/\1/p' "${log_file}"
            return
        fi
        sleep 0.1
    done
    echo "the proxy did not start after ${attempt} checks" >&2
    cat "${log_file}" >&2
    exit 1
}

# the supervisor passes its listening socket as descriptor 3
status=0
timeout "${TIMEOUT_SECONDS}" python3 "${SOURCE_DIRECTORY}/tools/inherit_socket.py" -- "${EXAMPLE}" --fd 3 \
    > "${WORK_DIRECTORY}/inherit.log" 2>&1 || status=$?
if [[ "${status}" == "0" ]] \
   && grep -q "^ZMQ_USE_FD 3, last_endpoint tcp://127.0.0.1:" "${WORK_DIRECTORY}/inherit.log"; then
    report_case "the example adopted descriptor 3 of the supervisor" yes
else
    report_case "the example adopted descriptor 3 of the supervisor (exit ${status})" no
    cat "${WORK_DIRECTORY}/inherit.log"
fi

# a proxy without authentication relays the requests
port="$(start_proxy "${WORK_DIRECTORY}/open_proxy.log")"
status=0
timeout "${TIMEOUT_SECONDS}" "${EXAMPLE}" --socks "127.0.0.1:${port}" > "${WORK_DIRECTORY}/open.log" 2>&1 || status=$?
if [[ "${status}" == "0" ]] && grep -q "^PASS every request through the SOCKS5 proxy" "${WORK_DIRECTORY}/open.log" \
   && grep -q "^CONNECT 127\.0\.0\.1:[0-9]* from .*, reply 00$" "${WORK_DIRECTORY}/open_proxy.log"; then
    report_case "the requests came back through the proxy without authentication" yes
else
    report_case "the requests came back through the proxy without authentication (exit ${status})" no
    cat "${WORK_DIRECTORY}/open.log" "${WORK_DIRECTORY}/open_proxy.log"
fi

# a proxy with the login of RFC 1929 relays only for a build with the draft API
port="$(start_proxy "${WORK_DIRECTORY}/login_proxy.log" --user alice --password secret)"
status=0
timeout "${TIMEOUT_SECONDS}" "${EXAMPLE}" --socks "127.0.0.1:${port}" --user alice --password secret \
    > "${WORK_DIRECTORY}/login.log" 2>&1 || status=$?
if grep -q " draft=1 " "${WORK_DIRECTORY}/login.log"; then
    if [[ "${status}" == "0" ]] && grep -q "^login of alice accepted$" "${WORK_DIRECTORY}/login_proxy.log"; then
        report_case "the proxy accepted the login of a build with the draft API" yes
    else
        report_case "the proxy accepted the login of a build with the draft API (exit ${status})" no
        cat "${WORK_DIRECTORY}/login.log" "${WORK_DIRECTORY}/login_proxy.log"
    fi
elif [[ "${status}" == "0" ]] \
     && grep -q "^PASS the login of RFC 1929 needs the draft API" "${WORK_DIRECTORY}/login.log"; then
    report_case "a stable build refused the login before it reached the proxy" yes
else
    report_case "a stable build refused the login before it reached the proxy (exit ${status})" no
    cat "${WORK_DIRECTORY}/login.log"
fi

# report the result
if ((FAILED_COUNT != 0)); then
    echo "result   ${FAILED_COUNT} case(s) failed"
    exit 1
fi
echo "result   every case passed"
exit 0
