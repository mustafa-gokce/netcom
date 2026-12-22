#!/bin/bash

#
# zmtp_versions_test.sh
#
# End-to-end test of the wire versions that libzmq 4.3.5 still speaks: a netcom SUB against a ZMTP 3.1, 3.0 and 2.0
# peer.
#
# The script builds nothing, the build directory must hold netcom_cli. For every version it starts
# tools/zmtp_old_peer.py on 127.0.0.1 with a free port, lets netcom_cli listen sub subscribe to "abc" there and compares
# what the peer read with the bytes of the RFCs: a SUBSCRIBE command towards 3.1 (RFC 37), a message that starts with 1
# towards 3.0 (RFC 23), and towards 2.0 (RFC 15) the short greeting of libzmq, an empty identity frame and the same
# message. Every check prints one line "invariant,zmtp,NAME,ok|FAILED,DETAIL".
# Every case runs before the exit code is set, 0 means that every check passed.
#
# usage: tests/e2e/zmtp_versions_test.sh [build directory]
#

set -euo pipefail

# settings with overridable defaults
SOURCE_DIRECTORY="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
readonly SOURCE_DIRECTORY
BUILD_DIRECTORY="${BUILD_DIRECTORY:-${SOURCE_DIRECTORY}/build}"
readonly PYTHON="${PYTHON:-python3}"

# print the usage text
print_usage() {
    echo "usage: tests/e2e/zmtp_versions_test.sh [build directory]"
    echo "  build directory  build directory with netcom_cli (default ${BUILD_DIRECTORY})"
    echo "  PYTHON           interpreter of tools/zmtp_old_peer.py (default ${PYTHON})"
}

# read the arguments
while [[ $# -gt 0 ]]; do
    case "$1" in
        --help) print_usage; exit 0 ;;
        -*) echo "unexpected argument: $1" >&2; print_usage >&2; exit 64 ;;
        *) BUILD_DIRECTORY="$1"; shift ;;
    esac
done
BUILD_DIRECTORY="$(cd "${BUILD_DIRECTORY}" && pwd)"
readonly BUILD_DIRECTORY
readonly CLI="${BUILD_DIRECTORY}/netcom_cli"
readonly PEER="${SOURCE_DIRECTORY}/tools/zmtp_old_peer.py"
if [[ ! -x "${CLI}" ]]; then
    echo "${CLI} is not built" >&2
    exit 1
fi
WORK_DIRECTORY="$(mktemp -d)"
readonly WORK_DIRECTORY
failed_count=0

# stop the programs that are still running and remove the work directory on exit
# shellcheck disable=SC2317,SC2329
clean_up() {
    local job
    for job in $(jobs -p); do
        kill -9 "${job}" 2>/dev/null || true
    done
    wait 2>/dev/null || true
    rm -rf "${WORK_DIRECTORY}"
}
trap clean_up EXIT

# report an invariant
invariant() {
    local name="$1"
    local passed="$2"
    local detail="$3"
    if [[ "${passed}" == "yes" ]]; then
        echo "invariant,zmtp,${name},ok,${detail}"
    else
        echo "invariant,zmtp,${name},FAILED,${detail}"
        failed_count=$((failed_count + 1))
    fi
}

# run the peer of a version against a subscriber of "abc", print the lines that the peer read
run_version() {
    local version="$1"
    local output="${WORK_DIRECTORY}/peer-${version}.out"
    "${PYTHON}" "${PEER}" --version "${version}" --timeout 10 > "${output}" 2> "${WORK_DIRECTORY}/peer-${version}.err" &
    local peer_pid=$!
    local endpoint=""
    for _ in $(seq 1 100); do
        endpoint="$(sed -n -E 's/^Started OldPeer on (tcp:\/\/127\.0\.0\.1:[0-9]+)$/\1/p' "${output}")"
        if [[ -n "${endpoint}" ]]; then
            break
        fi
        sleep 0.1
    done
    if [[ -n "${endpoint}" ]]; then
        timeout 10 "${CLI}" listen sub "${endpoint}" abc --seconds 2 > /dev/null 2>&1 || true
    fi
    wait "${peer_pid}" 2>/dev/null || true
    cat "${output}"
}

# ZMTP 3.1: the subscription is a SUBSCRIBE command
lines="$(run_version 3.1)"
frame="$(echo "${lines}" | sed -n 's/^frame //p')"
if [[ "${frame}" == "04 09 53 55 42 53 43 52 49 42 45 61 62 63" ]]; then
    invariant subscribe_command_3_1 yes "flags 04 body SUBSCRIBE abc"
else
    invariant subscribe_command_3_1 no "frame ${frame:-none}"
fi

# ZMTP 3.0: the subscription is a message that starts with 1
lines="$(run_version 3.0)"
frame="$(echo "${lines}" | sed -n 's/^frame //p')"
greeting="$(echo "${lines}" | sed -n 's/^greeting //p' | cut -d ' ' -f 1-12)"
if [[ "${frame}" == "00 01 61 62 63" && "${greeting}" == "ff 00 00 00 00 00 00 00 01 7f 03 01" ]]; then
    invariant subscribe_message_3_0 yes "libzmq greets with 3.1 and sends flags 00 body 01 abc"
else
    invariant subscribe_message_3_0 no "greeting ${greeting:-none} frame ${frame:-none}"
fi

# ZMTP 2.0: the short greeting with the type of a SUB, an empty identity, the same message
lines="$(run_version 2.0)"
frame="$(echo "${lines}" | sed -n 's/^frame //p')"
greeting="$(echo "${lines}" | sed -n 's/^greeting //p')"
identity="$(echo "${lines}" | sed -n 's/^identity //p')"
if [[ "${greeting}" == "ff 00 00 00 00 00 00 00 01 7f 03 02" && "${identity}" == "flags 00 size 0" \
      && "${frame}" == "00 01 61 62 63" ]]; then
    invariant subscribe_message_2_0 yes "greeting of 12 bytes, empty identity, flags 00 body 01 abc"
else
    invariant subscribe_message_2_0 no "greeting ${greeting:-none} identity ${identity:-none} frame ${frame:-none}"
fi

# report the result
echo "zmtp_versions_test: ${failed_count} failed"
if [[ "${failed_count}" -ne 0 ]]; then
    exit 1
fi
exit 0
