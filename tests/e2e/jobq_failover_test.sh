#!/bin/bash

#
# jobq_failover_test.sh
#
# Failover test of the Binary Star pair with real processes on 127.0.0.1: every queued job completes after the failover.
#
# The script builds nothing, the build directory must hold the four netcom_jobq programs.
# It starts a primary and a backup broker, workers that know both, and a client with both endpoints,
# stops the primary while jobs are queued and waits until the backup is ACTIVE and the client is done.
# It counts the jobs that were unfinished at the kill and the jobs completed after it and prints
# "jobs queued at the failover: N; completed after: N" and "invariant,jobq,failover completed,ok|FAILED,DETAIL".
# The exit code is 1 when the two counts differ or a job ended without a result.
# Every wait has a deadline, the processes are stopped with kill -9 and the script ends them on exit.
#
# usage: tests/e2e/jobq_failover_test.sh [build directory] [--jobs N] [--seed N]
#

set -euo pipefail

# settings with overridable defaults
SOURCE_DIRECTORY="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
readonly SOURCE_DIRECTORY
BUILD_DIRECTORY="${BUILD_DIRECTORY:-${SOURCE_DIRECTORY}/build}"
JOB_COUNT="100"
SEED="1"

# print the usage text
print_usage() {
    echo "usage: tests/e2e/jobq_failover_test.sh [build directory] [--jobs N] [--seed N]"
    echo "  build directory  CMake build directory with the jobq programs (default ${BUILD_DIRECTORY})"
    echo "  --jobs N         jobs that the client submits (default 100)"
    echo "  --seed N         seed of the client and the kill time (default 1)"
}

# parse the arguments
while [[ $# -gt 0 ]]; do
    case "$1" in
        --jobs)
            if [[ $# -lt 2 ]]; then
                echo "--jobs needs a value" >&2
                print_usage >&2
                exit 64
            fi
            JOB_COUNT="$2"
            shift 2
            ;;
        --seed)
            if [[ $# -lt 2 ]]; then
                echo "--seed needs a value" >&2
                print_usage >&2
                exit 64
            fi
            SEED="$2"
            shift 2
            ;;
        --help) print_usage; exit 0 ;;
        -*) echo "unknown option: $1" >&2; print_usage >&2; exit 64 ;;
        *)
            BUILD_DIRECTORY="$1"
            shift
            ;;
    esac
done

# the values must be valid
if [[ ! "${JOB_COUNT}" =~ ^[0-9]+$ || "${JOB_COUNT}" -lt 1 ]]; then
    echo "--jobs needs a number of at least 1, got: ${JOB_COUNT}" >&2
    exit 64
fi
if [[ ! "${SEED}" =~ ^[0-9]+$ ]]; then
    echo "--seed needs a number, got: ${SEED}" >&2
    exit 64
fi
if [[ ! -d "${BUILD_DIRECTORY}" ]]; then
    echo "${BUILD_DIRECTORY} is not a directory" >&2
    exit 66
fi
BUILD_DIRECTORY="$(cd "${BUILD_DIRECTORY}" && pwd)"
readonly BUILD_DIRECTORY

# the programs of the build directory
readonly BROKER="${BUILD_DIRECTORY}/netcom_jobq_broker"
readonly WORKER="${BUILD_DIRECTORY}/netcom_jobq_worker"
readonly CLIENT="${BUILD_DIRECTORY}/netcom_jobq_client"
readonly CLI="${BUILD_DIRECTORY}/netcom_cli"
for program in "${BROKER}" "${WORKER}" "${CLIENT}" "${CLI}"; do
    if [[ ! -x "${program}" ]]; then
        echo "${program} is not built" >&2
        exit 66
    fi
done
readonly WORKER_COUNT=2
readonly BURN_MILLISECONDS=40
readonly STEP_SECONDS="${STEP_SECONDS:-60}"
readonly RUN_SECONDS="${RUN_SECONDS:-180}"
readonly START_ATTEMPTS=3
WORK_DIRECTORY="$(mktemp -d)"
readonly WORK_DIRECTORY

# kill every program that the script started and remove the work directory on exit
# shellcheck disable=SC2317,SC2329 # the EXIT trap calls it, shellcheck 0.9 and 0.11 do not see that
clean_up() {
    local job
    for job in $(jobs -p); do
        kill -CONT "${job}" 2>/dev/null || true
        kill -9 "${job}" 2>/dev/null || true
        wait "${job}" 2>/dev/null || true
    done
    if [[ -n "${KEEP_WORK_DIRECTORY:-}" ]]; then
        echo "the logs are in ${WORK_DIRECTORY}"
    else
        rm -rf "${WORK_DIRECTORY}"
    fi
}
trap clean_up EXIT

# print a failed invariant, then end the run
fail() {
    echo "$1" >&2
    echo "invariant,jobq,failover completed,FAILED,$1"
    exit 1
}

# wait up to the step time for a line of a file that matches a pattern and print it
wait_for_line() {
    local file="$1"
    local pattern="$2"
    local deadline=$((SECONDS + STEP_SECONDS))
    while [[ "${SECONDS}" -lt "${deadline}" ]]; do
        if grep -m 1 -E "${pattern}" "${file}" 2>/dev/null; then
            return 0
        fi
        sleep 0.05
    done
    return 1
}

# get the endpoint of the "Started <class> on <endpoint>" line of a program, false when there is none
get_endpoint() {
    local file="$1"
    local class="$2"
    local line
    line="$(wait_for_line "${file}" "^Started ${class} on tcp://127\\.0\\.0\\.1:[0-9]+\$")" || return 1
    echo "${line##* on }"
}

# wait up to the step time until a broker printed its started lines, false when the process ended before
wait_for_start() {
    local file="$1"
    local process="$2"
    local deadline=$((SECONDS + STEP_SECONDS))
    while [[ "${SECONDS}" -lt "${deadline}" ]]; do
        if grep -q -E "^Started BrokerPair on " "${file}" 2>/dev/null; then
            return 0
        fi
        if ! kill -0 "${process}" 2>/dev/null; then
            return 1
        fi
        sleep 0.05
    done
    return 1
}

# get a counter of a broker from its control endpoint, empty when the broker does not answer
get_counter() {
    local endpoint="$1"
    local name="$2"
    "${CLI}" control "${endpoint}" statistics --timeout 1000 2> /dev/null | awk -v name="${name}" '$1 == name { print $2 }'
}

# start the pair on two free state ports, each broker needs the port of the other at its start; a port that another
# program took between the reservation and the bind ends a broker, then the pair starts again on other ports,
# at most START_ATTEMPTS times, and a failure reports every attempt
start_report=""
pair_started="false"
for attempt in $(seq 1 "${START_ATTEMPTS}"); do
    read -r PRIMARY_STATE_PORT BACKUP_STATE_PORT < <(python3 -c '
import socket
sockets = [socket.socket() for _ in range(2)]
for one in sockets:
    one.bind(("127.0.0.1", 0))
print(*[one.getsockname()[1] for one in sockets])
')
    PRIMARY_LOG="${WORK_DIRECTORY}/primary-${attempt}.txt"
    BACKUP_LOG="${WORK_DIRECTORY}/backup-${attempt}.txt"
    "${BROKER}" --primary --seed "${SEED}" --clients "tcp://127.0.0.1:*" --workers "tcp://127.0.0.1:*" \
        --statistics "tcp://127.0.0.1:*" --control "tcp://127.0.0.1:*" \
        --state "tcp://127.0.0.1:${PRIMARY_STATE_PORT}" --peer "tcp://127.0.0.1:${BACKUP_STATE_PORT}" \
        > "${PRIMARY_LOG}" 2> "${PRIMARY_LOG%.txt}.err" &
    PRIMARY_PROCESS=$!
    "${BROKER}" --backup --seed "${SEED}" --clients "tcp://127.0.0.1:*" --workers "tcp://127.0.0.1:*" \
        --statistics "tcp://127.0.0.1:*" --control "tcp://127.0.0.1:*" \
        --state "tcp://127.0.0.1:${BACKUP_STATE_PORT}" --peer "tcp://127.0.0.1:${PRIMARY_STATE_PORT}" \
        > "${BACKUP_LOG}" 2> "${BACKUP_LOG%.txt}.err" &
    BACKUP_PROCESS=$!
    if wait_for_start "${PRIMARY_LOG}" "${PRIMARY_PROCESS}" && wait_for_start "${BACKUP_LOG}" "${BACKUP_PROCESS}"; then
        pair_started="true"
        break
    fi
    start_report+="attempt ${attempt} on the state ports ${PRIMARY_STATE_PORT} and ${BACKUP_STATE_PORT} did not start; "
    kill -9 "${PRIMARY_PROCESS}" "${BACKUP_PROCESS}" 2>/dev/null || true
    wait "${PRIMARY_PROCESS}" "${BACKUP_PROCESS}" 2>/dev/null || true
done
[[ "${pair_started}" == "true" ]] || fail "the pair did not start after ${START_ATTEMPTS} attempts: ${start_report}"
if [[ -n "${start_report}" ]]; then
    echo "the pair started after a retry: ${start_report}"
fi
PRIMARY_CLIENTS="$(get_endpoint "${PRIMARY_LOG}" Broker)" || fail "no Started Broker line of the primary"
PRIMARY_WORKERS="$(get_endpoint "${PRIMARY_LOG}" BrokerWorkers)" || fail "no Started BrokerWorkers line of the primary"
PRIMARY_CONTROL="$(get_endpoint "${PRIMARY_LOG}" ControlServer)" || fail "no Started ControlServer line of the primary"
BACKUP_CLIENTS="$(get_endpoint "${BACKUP_LOG}" Broker)" || fail "no Started Broker line of the backup"
BACKUP_WORKERS="$(get_endpoint "${BACKUP_LOG}" BrokerWorkers)" || fail "no Started BrokerWorkers line of the backup"
BACKUP_CONTROL="$(get_endpoint "${BACKUP_LOG}" ControlServer)" || fail "no Started ControlServer line of the backup"

# the pair must have seen each other before the jobs come, a backup that never heard the primary does not take over
wait_for_line "${PRIMARY_LOG}" "^primary: ACTIVE" > /dev/null || fail "the primary did not become ACTIVE"
wait_for_line "${BACKUP_LOG}" "^backup: PASSIVE" > /dev/null || fail "the backup did not become PASSIVE"

# the workers know both brokers, the client knows both brokers
WORKER_PROCESSES=()
for index in $(seq 1 "${WORKER_COUNT}"); do
    "${WORKER}" --service burn --ms "${BURN_MILLISECONDS}" --seed $((SEED * 100 + index)) --name "failover-${index}" \
        --brokers "${PRIMARY_WORKERS},${BACKUP_WORKERS}" --control "tcp://127.0.0.1:*" \
        > "${WORK_DIRECTORY}/worker${index}.txt" 2> "${WORK_DIRECTORY}/worker${index}.err" &
    WORKER_PROCESSES+=("$!")
done
"${CLIENT}" --brokers "${PRIMARY_CLIENTS},${BACKUP_CLIENTS}" --seed "${SEED}" --timeout 120000 \
    submit-batch burn "${JOB_COUNT}" > "${WORK_DIRECTORY}/client.txt" 2> "${WORK_DIRECTORY}/client.err" &
CLIENT_PROCESS=$!

# the kill time comes from the seed: after this many finished jobs, a fifth to three fifths of the batch
KILL_AFTER=$(( JOB_COUNT / 5 + (SEED * 7919) % (JOB_COUNT * 2 / 5 + 1) ))
if [[ "${KILL_AFTER}" -ge "${JOB_COUNT}" ]]; then
    KILL_AFTER=$(( JOB_COUNT - 1 ))
fi
deadline=$((SECONDS + RUN_SECONDS))
finished_primary=0
while [[ "${SECONDS}" -lt "${deadline}" ]]; do
    finished_primary="$(get_counter "${PRIMARY_CONTROL}" finished)"
    finished_primary="${finished_primary:-0}"
    if [[ "${finished_primary}" -ge "${KILL_AFTER}" ]]; then
        break
    fi
    if ! kill -0 "${CLIENT_PROCESS}" 2> /dev/null; then
        break
    fi
    sleep 0.05
done

# freeze the workers so that no job completes during the count, let the results in flight arrive, then count and kill
for process in "${WORKER_PROCESSES[@]}"; do
    kill -STOP "${process}"
done
sleep 0.5
finished_primary="$(get_counter "${PRIMARY_CONTROL}" finished)"
finished_primary="${finished_primary:-0}"
kill -9 "${PRIMARY_PROCESS}" 2> /dev/null || true
wait "${PRIMARY_PROCESS}" 2> /dev/null || true
for process in "${WORKER_PROCESSES[@]}"; do
    kill -CONT "${process}"
done
queued_at_failover=$((JOB_COUNT - finished_primary))
if [[ "${queued_at_failover}" -le 0 ]]; then
    fail "the batch of ${JOB_COUNT} jobs was done before the kill, use more jobs"
fi

# the backup takes over when the client and the workers turn to it, the client ends when every job has a result
deadline=$((SECONDS + RUN_SECONDS))
while kill -0 "${CLIENT_PROCESS}" 2> /dev/null; do
    if [[ "${SECONDS}" -ge "${deadline}" ]]; then
        fail "the client did not end within ${RUN_SECONDS} s after the failover"
    fi
    sleep 0.1
done
client_status=0
wait "${CLIENT_PROCESS}" || client_status=$?
summary="$(grep -E '^summary ' "${WORK_DIRECTORY}/client.txt" || true)"
[[ -n "${summary}" ]] || fail "the client printed no summary, exit code ${client_status}"
done_count="$(echo "${summary}" | sed -E 's/.* done=([0-9]+).*/\1/')"
failed_count="$(echo "${summary}" | sed -E 's/.* failed=([0-9]+).*/\1/')"
wrong_count="$(echo "${summary}" | sed -E 's/.* wrong=([0-9]+).*/\1/')"
resubmitted_count="$(echo "${summary}" | sed -E 's/.* resubmitted=([0-9]+).*/\1/')"
failover_count="$(echo "${summary}" | sed -E 's/.* failovers=([0-9]+).*/\1/')"

# the backup finished what the primary had not, its counters reach the control endpoint within 20 ms
sleep 0.3
finished_backup="$(get_counter "${BACKUP_CONTROL}" finished)"
finished_backup="${finished_backup:-0}"
echo "${summary}"
echo "jobs queued at the failover: ${queued_at_failover}; completed after: ${finished_backup}"
detail="${queued_at_failover} queued at the kill of ${JOB_COUNT} jobs, ${finished_backup} completed by the backup, client done=${done_count} failed=${failed_count} wrong=${wrong_count} resubmitted=${resubmitted_count} failovers=${failover_count}"
if [[ "${client_status}" == "0" && "${done_count}" == "${JOB_COUNT}" && "${failed_count}" == "0" && "${wrong_count}" == "0" \
      && "${finished_backup}" == "${queued_at_failover}" ]]; then
    echo "invariant,jobq,failover completed,ok,${detail}"
    exit 0
fi
echo "backup counters: dispatched=$(get_counter "${BACKUP_CONTROL}" dispatched) accepted=$(get_counter "${BACKUP_CONTROL}" accepted) duplicated=$(get_counter "${BACKUP_CONTROL}" duplicated) requeued=$(get_counter "${BACKUP_CONTROL}" requeued) failed=$(get_counter "${BACKUP_CONTROL}" failed)"
echo "invariant,jobq,failover completed,FAILED,${detail}"
exit 1
