#!/bin/bash

#
# io_tuning_test.sh
#
# The thread priority aborts and the busy poll of example 52 (L124).
#
# zmq_ctx_set stores ZMQ_THREAD_PRIORITY and ZMQ_THREAD_SCHED_POLICY and only refuses a negative value; the threads of
# the context that the first socket starts apply them and libzmq aborts when the kernel refuses, which a user without
# CAP_SYS_NICE sees as exit 134 with "Operation not permitted" and the line of thread.cpp. The script runs the example
# with --thread-priority 10, then with --fifo too, and expects both aborts; root may raise a priority, so the two
# cases print a skip line there. With strace on the path it then runs the default steps and reads the answer of the
# kernel to SO_BUSY_POLL: EPERM for a user without CAP_NET_ADMIN while the example still passes, or a skip line in a
# stable build, whose libzmq never asks. Core files of the aborts are switched off, and a sanitizer build runs under
# strace without LeakSanitizer. Every case runs before the exit code is set, 0 means that every case passed. POSIX
# only: the scheduling classes and strace are Linux, so the script has no PowerShell twin.
#
# usage: tests/e2e/io_tuning_test.sh [build directory]
#

set -euo pipefail

# settings with overridable defaults
SOURCE_DIRECTORY="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
readonly SOURCE_DIRECTORY
BUILD_DIRECTORY="${BUILD_DIRECTORY:-${SOURCE_DIRECTORY}/build}"
readonly TIMEOUT_SECONDS="${TIMEOUT_SECONDS:-60}"
readonly THREAD_PRIORITY=10
readonly ABORT_EXIT_CODE=134

# print the usage text
print_usage() {
    echo "usage: tests/e2e/io_tuning_test.sh [build directory]"
    echo "  build directory  CMake build directory with example 52 (default ${BUILD_DIRECTORY})"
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
readonly EXAMPLE="${BUILD_DIRECTORY}/netcom_example_52_io_tuning"
if [[ ! -x "${EXAMPLE}" ]]; then
    echo "${EXAMPLE} is not built" >&2
    exit 1
fi
WORK_DIRECTORY="$(mktemp -d)"
readonly WORK_DIRECTORY
trap 'rm -rf "${WORK_DIRECTORY}"' EXIT
ulimit -c 0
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

# run the example with a thread priority and expect the abort at the line of thread.cpp
check_priority_abort() {
    local name="$1"
    local source_line="$2"
    shift 2
    local status=0
    timeout "${TIMEOUT_SECONDS}" "${EXAMPLE}" --thread-priority "${THREAD_PRIORITY}" "$@" \
        > "${WORK_DIRECTORY}/priority.out" 2>&1 || status=$?
    if [[ "${status}" == "${ABORT_EXIT_CODE}" ]] \
        && grep -q "Operation not permitted (.*thread.cpp:${source_line})" "${WORK_DIRECTORY}/priority.out"; then
        report_case "${name} aborts at thread.cpp:${source_line} with exit ${status}" yes
        return
    fi
    cat "${WORK_DIRECTORY}/priority.out"
    report_case "${name} aborts at thread.cpp:${source_line} (exit ${status})" no
}

# the priority and SCHED_FIFO abort only without CAP_SYS_NICE
if [[ "$(id -u)" == "0" ]]; then
    echo "skipped  the thread priority aborts: root may raise a priority"
else
    check_priority_abort "ZMQ_THREAD_PRIORITY ${THREAD_PRIORITY}" 326
    check_priority_abort "ZMQ_THREAD_PRIORITY ${THREAD_PRIORITY} with SCHED_FIFO" 315 --fifo
fi

# the kernel answers SO_BUSY_POLL, libzmq goes on whatever the answer
if ! command -v strace > /dev/null; then
    echo "skipped  SO_BUSY_POLL: strace is not on the path"
else
    # LeakSanitizer can not run under ptrace, a sanitizer build leaves it out for this run
    status=0
    ASAN_OPTIONS="${ASAN_OPTIONS:-}:detect_leaks=0" timeout "${TIMEOUT_SECONDS}" \
        strace -f -e trace=setsockopt -o "${WORK_DIRECTORY}/strace.out" "${EXAMPLE}" \
        > "${WORK_DIRECTORY}/busy.out" 2>&1 || status=$?
    busy_poll_line="$(grep -m 1 "SO_BUSY_POLL" "${WORK_DIRECTORY}/strace.out" || true)"
    if [[ "${status}" != "0" ]]; then
        cat "${WORK_DIRECTORY}/busy.out"
        report_case "the example passes under strace (exit ${status})" no
    elif grep -q "need the draft API" "${WORK_DIRECTORY}/busy.out"; then
        echo "skipped  SO_BUSY_POLL: a stable libzmq never sets it"
    elif [[ "$(id -u)" == "0" ]]; then
        report_case "root sets SO_BUSY_POLL: ${busy_poll_line}" "$([[ -n "${busy_poll_line}" ]] && echo yes || echo no)"
    else
        report_case "the kernel refuses SO_BUSY_POLL and the message arrives: ${busy_poll_line}" \
            "$([[ "${busy_poll_line}" == *"EPERM"* ]] && echo yes || echo no)"
    fi
fi

# report the result
if ((FAILED_COUNT != 0)); then
    echo "result   ${FAILED_COUNT} case(s) failed"
    exit 1
fi
echo "result   every case passed"
exit 0
