#!/bin/bash

#
# ledger_forward_test.sh
#
# End-to-end test of the audit shipping to Fluentd with dropped acks and restarts on 127.0.0.1 (L138).
#
# It starts tools/fluent_forward_server.py in the role of Fluentd, one netcom_ledger_server --insecure with its audit
# feed and netcom_ledger_forwarder, which follows the feed, keeps the verified records in its store and ships them.
# A client shell posts --records entries, one audit record each, while the script restarts the receiver and then
# the forwarder --restarts times; every receiver run leaves its first --drop-acks acks unanswered.
# The forwarder runs one form after the other: packed, compressed, forward and message.
# The receiver keeps every record once, so the script checks that its output holds the sequences 1..n once with an
# intact chain, that every dropped ack brought its records twice, and that a restarted forwarder read fewer
# records than the store holds because it resumed after its acknowledged sequence.
# With fluent-bit on the PATH a forwarder ships a few records to its stdout output, else the case is skipped.
# A misused command line of the forwarder ends with 64.
# Every case runs before the exit code is set, 0 means that every case passed.
#
# usage: tests/e2e/ledger_forward_test.sh [build directory] [--records N] [--drop-acks N] [--restarts N] [--seed N]
#

set -euo pipefail

# settings with overridable defaults
SOURCE_DIRECTORY="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
readonly SOURCE_DIRECTORY
BUILD_DIRECTORY="${BUILD_DIRECTORY:-${SOURCE_DIRECTORY}/build}"
readonly TIMEOUT_SECONDS="${TIMEOUT_SECONDS:-120}"
readonly PYTHON="${PYTHON:-python3}"
RECORDS=1000
DROP_ACKS=5
RESTARTS=2
SEED=1

# print the usage text
print_usage() {
    echo "usage: tests/e2e/ledger_forward_test.sh [build directory] [--records N] [--drop-acks N] [--restarts N] [--seed N]"
    echo "  build directory  CMake build directory with the ledger programs (default ${BUILD_DIRECTORY})"
    echo "  --records N      audit records that the client posts (default ${RECORDS})"
    echo "  --drop-acks N    acks that every run of the receiver leaves unanswered (default ${DROP_ACKS})"
    echo "  --restarts N     restarts of the receiver and of the forwarder (default ${RESTARTS})"
    echo "  --seed N         seed of the retry jitter of the forwarder (default ${SEED})"
    echo "  TIMEOUT_SECONDS stops a program after that time (default ${TIMEOUT_SECONDS})"
}

# check the arguments
get_number() {
    if [[ ! "$2" =~ ^[0-9]+$ ]]; then
        echo "$1 needs a number" >&2
        print_usage >&2
        exit 64
    fi
    echo "$2"
}
while [[ $# -gt 0 ]]; do
    case "$1" in
        --help) print_usage; exit 0 ;;
        --records) RECORDS="$(get_number "$1" "${2:-}")"; shift 2 ;;
        --drop-acks) DROP_ACKS="$(get_number "$1" "${2:-}")"; shift 2 ;;
        --restarts) RESTARTS="$(get_number "$1" "${2:-}")"; shift 2 ;;
        --seed) SEED="$(get_number "$1" "${2:-}")"; shift 2 ;;
        -*) echo "unexpected argument: $1" >&2; print_usage >&2; exit 64 ;;
        *) BUILD_DIRECTORY="$1"; shift ;;
    esac
done
if [[ "${RECORDS}" -lt 2 ]]; then
    echo "--records needs at least 2" >&2
    exit 64
fi
BUILD_DIRECTORY="$(cd "${BUILD_DIRECTORY}" && pwd)"
readonly BUILD_DIRECTORY RECORDS DROP_ACKS RESTARTS SEED

readonly SERVER="${BUILD_DIRECTORY}/netcom_ledger_server"
readonly CLIENT="${BUILD_DIRECTORY}/netcom_ledger_client"
readonly FORWARDER="${BUILD_DIRECTORY}/netcom_ledger_forwarder"
readonly CLI="${BUILD_DIRECTORY}/netcom_cli"
readonly RECEIVER="${SOURCE_DIRECTORY}/tools/fluent_forward_server.py"
for program in "${SERVER}" "${CLIENT}" "${FORWARDER}" "${CLI}"; do
    if [[ ! -x "${program}" ]]; then
        echo "${program} is not built" >&2
        exit 1
    fi
done
WORK_DIRECTORY="$(mktemp -d)"
readonly WORK_DIRECTORY
readonly OUTPUT="${WORK_DIRECTORY}/received.jsonl"
readonly MODES=(packed compressed forward message)

# stop the programs that are still running and remove the work directory on exit
clean_up() {
    local job
    for job in $(jobs -p); do
        kill -KILL "${job}" 2>/dev/null || true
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

# get the number of records that the receiver kept
get_received_count() {
    if [[ -f "${OUTPUT}" ]]; then
        wc -l < "${OUTPUT}" | tr -d ' '
    else
        echo 0
    fi
}

# wait until the receiver kept at least that many records, up to the timeout
wait_for_received() {
    local count="$1"
    for _ in $(seq 1 $((TIMEOUT_SECONDS * 10))); do
        if [[ "$(get_received_count)" -ge "${count}" ]]; then
            return 0
        fi
        sleep 0.1
    done
    return 1
}

# sum a counter over the summary lines of a set of logs
sum_counter() {
    local name="$1"
    shift
    cat "$@" | grep -E '^summary ' | tr ' ' '\n' | awk -F= -v name="${name}" '$1 == name { sum += $2 } END { print sum + 0 }'
}

# wait until the forwarder runs together got the ack of every record, up to the timeout: the receiver holds the records
# of a chunk before a dropped ack is sent again, and only an acknowledged record is skipped by the next run
wait_for_acknowledged() {
    local count="$1"
    local earlier
    local current
    earlier="$(sum_counter acknowledged "${WORK_DIRECTORY}"/forwarder-*.txt)"
    for _ in $(seq 1 $((TIMEOUT_SECONDS * 10))); do
        current="$(timeout "${TIMEOUT_SECONDS}" "${CLI}" control "${forwarder_control}" statistics 2>/dev/null \
            | awk '$1 == "acknowledged" { print $NF }')" || true
        if [[ $((earlier + ${current:-0})) -ge "${count}" ]]; then
            return 0
        fi
        sleep 0.1
    done
    return 1
}

# a misused command line of the forwarder ends with 64 before it connects anything
exit_code=0
timeout "${TIMEOUT_SECONDS}" "${FORWARDER}" --bogus > /dev/null 2>&1 || exit_code=$?
mode_exit_code=0
timeout "${TIMEOUT_SECONDS}" "${FORWARDER}" --insecure --mode gzip > /dev/null 2>&1 || mode_exit_code=$?
if [[ "${exit_code}" == "64" && "${mode_exit_code}" == "64" ]]; then
    report "forwarder refuses an unknown option and an unknown form with 64" "pass"
else
    report "forwarder refuses an unknown option and an unknown form with 64 (${exit_code}, ${mode_exit_code})" "fail"
fi

# the receiver keeps its port over its restarts
receiver_number=0
receiver_pid=0
receiver_port=0
start_receiver() {
    receiver_number=$((receiver_number + 1))
    local log="${WORK_DIRECTORY}/receiver-${receiver_number}.txt"
    "${PYTHON}" "${RECEIVER}" --listen "127.0.0.1:${receiver_port}" --output "${OUTPUT}" --drop-acks "${DROP_ACKS}" \
        --summary "${WORK_DIRECTORY}/receiver-${receiver_number}.summary" > "${log}" 2> "${log}.err" &
    receiver_pid=$!
    local line
    line="$(wait_for_line "${log}" '^Started FluentForward on tcp://127\.0\.0\.1:[0-9]+$')" || return 1
    receiver_port="${line##*:}"
}
stop_receiver() {
    kill -TERM "${receiver_pid}" 2>/dev/null || true
    wait "${receiver_pid}" 2>/dev/null || true
}

# the forwarder resumes from its checkpoint and its store over its restarts, each run takes the next form
forwarder_number=0
forwarder_pid=0
forwarder_control=""
start_forwarder() {
    local mode="${MODES[$((forwarder_number % ${#MODES[@]}))]}"
    forwarder_number=$((forwarder_number + 1))
    local log="${WORK_DIRECTORY}/forwarder-${forwarder_number}.txt"
    "${FORWARDER}" --insecure --follow "${AUDIT_ENDPOINT}" --server "${SERVER_ENDPOINT}" --seed "${SEED}" \
        --store "${WORK_DIRECTORY}/store.journal" --checkpoint "${WORK_DIRECTORY}/checkpoint.journal" \
        --fluentd "tcp://127.0.0.1:${receiver_port}" --mode "${mode}" --batch 50 --ack-timeout 300 \
        --control "tcp://127.0.0.1:*" > "${log}" 2> "${log}.err" &
    forwarder_pid=$!
    wait_for_line "${log}" '^Started AuditForwarder on ' > /dev/null || return 1
    forwarder_control="$(wait_for_line "${log}" '^Started ControlServer on ' | get_endpoint)"
    echo "info     forwarder run ${forwarder_number} ships the form ${mode}"
}
stop_forwarder() {
    timeout "${TIMEOUT_SECONDS}" "${CLI}" control "${forwarder_control}" stop > /dev/null 2>&1 || kill -TERM "${forwarder_pid}" 2>/dev/null || true
    wait "${forwarder_pid}" 2>/dev/null || true
}

# the receiver, the lab server with its audit feed and the forwarder
start_receiver || { echo "the receiver did not start" >&2; exit 1; }
"${SERVER}" --insecure --database "${WORK_DIRECTORY}/ledger.db" --endpoint "tcp://127.0.0.1:*" \
    --audit-endpoint "tcp://127.0.0.1:*" --control "tcp://127.0.0.1:*" --workers 2 \
    > "${WORK_DIRECTORY}/server.txt" 2> "${WORK_DIRECTORY}/server.err" &
if ! server_line="$(wait_for_line "${WORK_DIRECTORY}/server.txt" '^Started LedgerServer on tcp://127\.0\.0\.1:[0-9]+$')" \
   || ! audit_line="$(wait_for_line "${WORK_DIRECTORY}/server.txt" '^Started AuditPublisher on tcp://127\.0\.0\.1:[0-9]+$')"; then
    echo "the server did not start" >&2
    cat "${WORK_DIRECTORY}/server.err" >&2 || true
    exit 1
fi
SERVER_ENDPOINT="$(echo "${server_line}" | get_endpoint)"
AUDIT_ENDPOINT="$(echo "${audit_line}" | get_endpoint)"
SERVER_CONTROL="$(wait_for_line "${WORK_DIRECTORY}/server.txt" '^Started ControlServer on ' | get_endpoint)"
readonly SERVER_ENDPOINT AUDIT_ENDPOINT SERVER_CONTROL
start_forwarder || { echo "the forwarder did not start" >&2; exit 1; }

# the client posts the records in the background: two openings, then deposits
{
    echo "open alice 100000"
    echo "open bob 0"
    for _ in $(seq 3 "${RECORDS}"); do
        echo "deposit bob 1"
    done
} > "${WORK_DIRECTORY}/shell-input.txt"
timeout "${TIMEOUT_SECONDS}" "${CLIENT}" --insecure --server "${SERVER_ENDPOINT}" shell \
    < "${WORK_DIRECTORY}/shell-input.txt" > "${WORK_DIRECTORY}/shell.txt" 2> "${WORK_DIRECTORY}/shell.err" &
client_pid=$!

# restart the receiver, then the forwarder, at even steps of the received records
restart_failed=0
for restart in $(seq 1 "${RESTARTS}"); do
    wait_for_received $((RECORDS * restart / (RESTARTS + 1))) || restart_failed=1
    stop_receiver
    start_receiver || restart_failed=1
    stop_forwarder
    start_forwarder || restart_failed=1
done
client_exit_code=0
wait "${client_pid}" || client_exit_code=$?
accepted_count="$(grep -c '^status: ACCEPTED$' "${WORK_DIRECTORY}/shell.txt" || true)"
if [[ "${restart_failed}" == "0" && "${client_exit_code}" == "0" && "${accepted_count}" == "${RECORDS}" ]]; then
    report "client posts ${RECORDS} records over ${RESTARTS} restarts of the receiver and of the forwarder" "pass"
else
    report "client posts ${RECORDS} records over ${RESTARTS} restarts (${client_exit_code}, ${accepted_count} accepted)" "fail"
fi

# every record arrives and is acknowledged, then the forwarder and the receiver stop and print their summaries
wait_for_received "${RECORDS}" || true
wait_for_acknowledged "${RECORDS}" || true
stop_forwarder
stop_receiver
timeout "${TIMEOUT_SECONDS}" "${CLI}" control "${SERVER_CONTROL}" stop > /dev/null 2>&1 || true
received_count="$(get_received_count)"
check_exit_code=0
"${PYTHON}" "${RECEIVER}" --check "${OUTPUT}" --records "${RECORDS}" > "${WORK_DIRECTORY}/check.txt" 2>&1 || check_exit_code=$?
cat "${WORK_DIRECTORY}/check.txt"
if [[ "${check_exit_code}" == "0" && "${received_count}" == "${RECORDS}" ]]; then
    report "receiver holds ${RECORDS} records once by sequence with an intact chain" "pass"
else
    report "receiver holds ${received_count} of ${RECORDS} records once by sequence with an intact chain" "fail"
fi

# every dropped ack brought its chunk again, so its records came twice, and the chain never broke
receiver_logs=("${WORK_DIRECTORY}"/receiver-*.summary)
forwarder_logs=("${WORK_DIRECTORY}"/forwarder-*.txt)
dropped_count="$(sum_counter dropped "${receiver_logs[@]}")"
duplicate_count="$(sum_counter duplicates "${receiver_logs[@]}")"
broken_count="$(sum_counter broken "${receiver_logs[@]}")"
gap_count="$(sum_counter gaps "${receiver_logs[@]}")"
sent_count="$(sum_counter sent "${forwarder_logs[@]}")"
resent_count="$(sum_counter resent "${forwarder_logs[@]}")"
acknowledged_count="$(sum_counter acknowledged "${forwarder_logs[@]}")"
exhausted_count="$(sum_counter exhausted "${forwarder_logs[@]}")"
echo "info     sent ${sent_count} chunks, resent ${resent_count}, acknowledged ${acknowledged_count} records, exhausted ${exhausted_count}"
echo "info     receiver dropped ${dropped_count} acks, dropped ${duplicate_count} duplicates"
if [[ "${dropped_count}" -ge "${DROP_ACKS}" && "${dropped_count}" -le "$((DROP_ACKS * (RESTARTS + 1)))" \
      && "${duplicate_count}" -ge "${dropped_count}" && "${broken_count}" == "0" && "${gap_count}" == "0" \
      && "${acknowledged_count}" -ge "${RECORDS}" ]] \
   && { [[ "${DROP_ACKS}" == "0" ]] || [[ "${resent_count}" -ge 1 ]]; }; then
    report "dropped acks are resent and received once, no gap and no broken chain" "pass"
else
    report "dropped acks are resent and received once (dropped ${dropped_count}, resent ${resent_count}, gaps ${gap_count}, broken ${broken_count})" "fail"
fi
if [[ "${DROP_ACKS}" -lt 5 ]] || grep -q -F "stays unacknowledged, it is kept" "${WORK_DIRECTORY}"/forwarder-1.txt.err; then
    report "an exhausted retry policy is reported and the chunk is kept" "pass"
else
    report "an exhausted retry policy is reported and the chunk is kept" "fail"
fi

# a restarted forwarder resumes after its acknowledged sequence
last_log="${WORK_DIRECTORY}/forwarder-${forwarder_number}.txt"
last_read="$(sum_counter read "${last_log}")"
if [[ "${RESTARTS}" == "0" ]] || [[ "${last_read}" -lt "${RECORDS}" ]]; then
    report "restarted forwarder resumes after its acknowledged sequence (read ${last_read} of ${RECORDS})" "pass"
else
    report "restarted forwarder resumes after its acknowledged sequence (read ${last_read} of ${RECORDS})" "fail"
fi

# Fluent Bit takes the same forms when it is installed
if command -v fluent-bit > /dev/null 2>&1; then
    rm -f "${WORK_DIRECTORY}/checkpoint.journal"
    fluent_port="$("${PYTHON}" -c 'import socket; s = socket.socket(); s.bind(("127.0.0.1", 0)); print(s.getsockname()[1])')"
    fluent-bit -i forward -p listen=127.0.0.1 -p "port=${fluent_port}" -o stdout -m '*' > "${WORK_DIRECTORY}/fluent-bit.txt" 2>&1 &
    fluent_pid=$!
    sleep 1
    receiver_port="${fluent_port}"
    start_forwarder
    sleep 3
    stop_forwarder
    kill -TERM "${fluent_pid}" 2>/dev/null || true
    wait "${fluent_pid}" 2>/dev/null || true
    grep -m 3 -F "ledger.audit" "${WORK_DIRECTORY}/fluent-bit.txt" || true
    if grep -q -F "ledger.audit" "${WORK_DIRECTORY}/fluent-bit.txt"; then
        report "Fluent Bit prints the shipped records" "pass"
    else
        report "Fluent Bit prints the shipped records" "fail"
    fi
else
    echo "skipped: fluent-bit not found"
fi

# every case ran, the exit code tells whether all of them passed
echo "result   passed=${passed_count} failed=${failed_count}"
if [[ "${failed_count}" -gt 0 ]]; then
    exit 1
fi
