#!/bin/bash

#
# jobq_restart_test.sh
#
# Restart test of the job broker with real processes on 127.0.0.1: a hard kill loses no accepted job.
#
# The script builds nothing, the build directory must hold the netcom_jobq programs and netcom_cli.
# It starts a broker with a journal in a temporary work directory, two burn workers and a client that submits a batch
# with a fixed seed. Every program binds tcp://127.0.0.1:* and the script reads the bound endpoints from the
# "Started <Class> on <endpoint>" lines. After a number of finished jobs that follows the seed it freezes the workers
# and the client, reads the counters of the broker from its control endpoint and kills it with SIGKILL. It starts the
# broker again on the same journal and the same ports for clients and workers; the broker logs "recovered N jobs",
# the client resubmits the jobs that it still waits for and the workers register again.
# It prints the invariant lines "invariant,jobq,restart lost none,ok|FAILED,DETAIL" and
# "invariant,jobq,restart done once,ok|FAILED,DETAIL" in the words of the .ps1 twin and the measured line
# "measured,jobq,restart,flush=MODE,..." with the times of the batch; the exit code is 1 when one invariant failed.
# Every wait has a deadline, the trap kills every program that the script started and removes the work directory.
#
# usage: tests/e2e/jobq_restart_test.sh [build directory] [--jobs N] [--flush MODE] [--seed N]
#

set -euo pipefail

# settings with overridable defaults
SOURCE_DIRECTORY="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
readonly SOURCE_DIRECTORY
BUILD_DIRECTORY="${BUILD_DIRECTORY:-${SOURCE_DIRECTORY}/build}"
JOB_COUNT="100"
FLUSH_MODE="record"
SEED="1"

# print the usage text
print_usage() {
    echo "usage: tests/e2e/jobq_restart_test.sh [build directory] [--jobs N] [--flush MODE] [--seed N]"
    echo "  build directory  CMake build directory with the jobq programs (default ${BUILD_DIRECTORY})"
    echo "  --jobs N         jobs that the client submits (default 100)"
    echo "  --flush MODE     journal flush of the broker, record or batch (default record)"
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
        --flush)
            if [[ $# -lt 2 ]]; then
                echo "--flush needs a value" >&2
                print_usage >&2
                exit 64
            fi
            FLUSH_MODE="$2"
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
if [[ ! "${JOB_COUNT}" =~ ^[0-9]+$ || "${JOB_COUNT}" =~ ^0+$ ]]; then
    echo "--jobs needs a number above 0, got: ${JOB_COUNT}" >&2
    exit 64
fi
case "${FLUSH_MODE}" in
    record | batch) ;;
    *) echo "--flush must be one of record, batch, got: ${FLUSH_MODE}" >&2; exit 64 ;;
esac
if [[ ! "${SEED}" =~ ^[0-9]+$ ]]; then
    echo "--seed needs a number, got: ${SEED}" >&2
    exit 64
fi
if [[ ! -d "${BUILD_DIRECTORY}" ]]; then
    echo "${BUILD_DIRECTORY} is not a directory" >&2
    exit 66
fi
BUILD_DIRECTORY="$(cd "${BUILD_DIRECTORY}" && pwd)"
readonly BUILD_DIRECTORY JOB_COUNT FLUSH_MODE SEED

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
readonly BURN_MILLISECONDS=50
readonly CLIENT_TIMEOUT_MILLISECONDS=$((30000 + JOB_COUNT * BURN_MILLISECONDS))
readonly STEP_SECONDS="${STEP_SECONDS:-60}"
readonly RUN_SECONDS="${RUN_SECONDS:-$((CLIENT_TIMEOUT_MILLISECONDS / 1000 + 60))}"
WORK_DIRECTORY="$(mktemp -d)"
readonly WORK_DIRECTORY
readonly JOURNAL="${WORK_DIRECTORY}/jobq.journal"

# kill every program that the script started and remove the work directory on exit
# shellcheck disable=SC2317,SC2329 # the EXIT trap calls it, shellcheck 0.9 and 0.11 do not see that
clean_up() {
    local job
    for job in $(jobs -p); do
        kill -CONT "${job}" 2>/dev/null || true
        kill -9 "${job}" 2>/dev/null || true
        wait "${job}" 2>/dev/null || true
    done
    rm -rf "${WORK_DIRECTORY}"
}
trap clean_up EXIT
trap 'exit 130' INT
trap 'exit 143' TERM

# print the end of every output file, for a failed run
print_logs() {
    local log
    for log in "${WORK_DIRECTORY}"/*.txt "${WORK_DIRECTORY}"/*.err; do
        if [[ -f "${log}" ]]; then
            echo "--- ${log##*/}" >&2
            tail -n 15 "${log}" >&2 || true
        fi
    done
}

# print both invariants as failed, then end the run
fail() {
    echo "$1" >&2
    print_logs
    echo "invariant,jobq,restart lost none,FAILED,$1"
    echo "invariant,jobq,restart done once,FAILED,$1"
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

# get the endpoint of the "Started <class> on <endpoint>" line of a program, 1 when there is none in time
get_endpoint() {
    local file="$1"
    local class="$2"
    local line
    line="$(wait_for_line "${file}" "^Started ${class} on tcp://127\\.0\\.0\\.1:[0-9]+\$")" || return 1
    echo "${line##* on }"
}

# get a counter of a broker from its control endpoint, empty when the broker does not answer
get_counter() {
    local endpoint="$1"
    local name="$2"
    "${CLI}" control "${endpoint}" statistics --timeout 1000 2> /dev/null | awk -v name="${name}" '$1 == name { print $2 }'
}

# start the broker on the journal, the log names and the endpoints of clients and workers are the arguments
start_broker() {
    "${BROKER}" --name restart --seed "${SEED}" --clients "$2" --workers "$3" --statistics "tcp://127.0.0.1:*" \
        --control "tcp://127.0.0.1:*" --journal "${JOURNAL}" --flush "${FLUSH_MODE}" \
        > "${WORK_DIRECTORY}/$1.txt" 2> "${WORK_DIRECTORY}/$1.err" &
}

# the first broker binds free ports, the second one takes them over
start_broker broker1 "tcp://127.0.0.1:*" "tcp://127.0.0.1:*"
BROKER_PROCESS=$!
CLIENTS_ENDPOINT="$(get_endpoint "${WORK_DIRECTORY}/broker1.txt" Broker)" || fail "the broker did not start"
WORKERS_ENDPOINT="$(get_endpoint "${WORK_DIRECTORY}/broker1.txt" BrokerWorkers)" || fail "the broker did not start"
CONTROL_ENDPOINT="$(get_endpoint "${WORK_DIRECTORY}/broker1.txt" ControlServer)" || fail "the broker did not start"
readonly CLIENTS_ENDPOINT WORKERS_ENDPOINT

# the burn workers and the client with the fixed seed
WORKER_PROCESSES=()
for index in $(seq 1 "${WORKER_COUNT}"); do
    "${WORKER}" --service burn --ms "${BURN_MILLISECONDS}" --capacity 1 --seed $((SEED * 100 + index)) \
        --name "restart-${index}" --brokers "${WORKERS_ENDPOINT}" --control "tcp://127.0.0.1:*" \
        > "${WORK_DIRECTORY}/worker${index}.txt" 2> "${WORK_DIRECTORY}/worker${index}.err" &
    WORKER_PROCESSES+=("$!")
    get_endpoint "${WORK_DIRECTORY}/worker${index}.txt" Worker > /dev/null || fail "the worker ${index} did not start"
done
"${CLIENT}" --name client --brokers "${CLIENTS_ENDPOINT}" --seed "${SEED}" \
    --timeout "${CLIENT_TIMEOUT_MILLISECONDS}" submit-batch burn "${JOB_COUNT}" \
    > "${WORK_DIRECTORY}/client.txt" 2> "${WORK_DIRECTORY}/client.err" &
CLIENT_PROCESS=$!
start_milliseconds="$(date +%s%3N)"

# the kill time comes from the seed: after this many finished jobs, a fifth to three fifths of the batch
KILL_AFTER=$((JOB_COUNT / 5 + (SEED * 7919) % (JOB_COUNT * 2 / 5 + 1)))
if [[ "${KILL_AFTER}" -ge "${JOB_COUNT}" ]]; then
    KILL_AFTER=$((JOB_COUNT - 1))
fi
deadline=$((SECONDS + RUN_SECONDS))
finished_count=0
while [[ "${SECONDS}" -lt "${deadline}" ]]; do
    finished_count="$(get_counter "${CONTROL_ENDPOINT}" finished)"
    if [[ "${finished_count:-0}" -ge "${KILL_AFTER}" ]] || ! kill -0 "${CLIENT_PROCESS}" 2> /dev/null; then
        break
    fi
    sleep 0.05
done

# freeze the workers and the client so that the counters stand still, let the last batch reach the journal
for process in "${WORKER_PROCESSES[@]}" "${CLIENT_PROCESS}"; do
    kill -STOP "${process}" 2> /dev/null || true
done
sleep 0.5
accepted_count="$(get_counter "${CONTROL_ENDPOINT}" accepted)"
finished_count="$(get_counter "${CONTROL_ENDPOINT}" finished)"
failed_count="$(get_counter "${CONTROL_ENDPOINT}" failed)"
[[ -n "${accepted_count}" && -n "${finished_count}" && -n "${failed_count}" ]] \
    || fail "the broker did not answer on its control endpoint before the kill"
open_count=$((accepted_count - finished_count - failed_count))
[[ "${open_count}" -gt 0 ]] || fail "the batch of ${JOB_COUNT} jobs was done before the kill, use more jobs"

# the hard kill, no flush and no goodbye
kill -9 "${BROKER_PROCESS}" 2> /dev/null || true
wait "${BROKER_PROCESS}" 2> /dev/null || true

# the broker starts again on the same journal and the same ports, then the workers and the client go on
start_broker broker2 "${CLIENTS_ENDPOINT}" "${WORKERS_ENDPOINT}"
RESTARTED_CONTROL_ENDPOINT="$(get_endpoint "${WORK_DIRECTORY}/broker2.txt" ControlServer)" \
    || fail "the restarted broker did not start"
get_endpoint "${WORK_DIRECTORY}/broker2.txt" BrokerWorkers > /dev/null || fail "the restarted broker did not start"
recovered_line="$(wait_for_line "${WORK_DIRECTORY}/broker2.err" 'recovered [0-9]+ jobs')" \
    || fail "the restarted broker did not recover its journal"
recovered_count="$(echo "${recovered_line}" | sed -E 's/.*recovered ([0-9]+) jobs.*/\1/')"
echo "jobs open at the kill: ${open_count}; recovered after it: ${recovered_count}"
for process in "${WORKER_PROCESSES[@]}" "${CLIENT_PROCESS}"; do
    kill -CONT "${process}" 2> /dev/null || true
done

# the client ends when every job has a result
deadline=$((SECONDS + RUN_SECONDS))
while kill -0 "${CLIENT_PROCESS}" 2> /dev/null; do
    if [[ "${SECONDS}" -ge "${deadline}" ]]; then
        fail "the client did not end within ${RUN_SECONDS} s after the restart"
    fi
    sleep 0.1
done
client_status=0
wait "${CLIENT_PROCESS}" || client_status=$?
elapsed_milliseconds=$(($(date +%s%3N) - start_milliseconds))
summary="$(grep -E '^summary ' "${WORK_DIRECTORY}/client.txt" || true)"
[[ -n "${summary}" ]] || fail "the client printed no summary, exit code ${client_status}"
get_summary_value() {
    echo "${summary}" | sed -E "s/.* $1=([0-9]+).*/\\1/"
}
submitted_count="$(get_summary_value submitted)"
done_count="$(get_summary_value "done")"
client_failed_count="$(get_summary_value failed)"
wrong_count="$(get_summary_value wrong)"
duplicate_count="$(get_summary_value duplicates)"
resubmitted_count="$(get_summary_value resubmitted)"
echo "${summary}"

# the restarted broker ended every job that it knew, its gauges reach the control endpoint within 20 ms
sleep 0.3
queued_count="$(get_counter "${RESTARTED_CONTROL_ENDPOINT}" queued_jobs)"
running_count="$(get_counter "${RESTARTED_CONTROL_ENDPOINT}" running_jobs)"
unroutable_count="$(get_counter "${RESTARTED_CONTROL_ENDPOINT}" unroutable)"

# no accepted job lost: the journal brought back every job that was open at the kill and the broker ended them all
invariant_failures=0
lost_detail="${open_count} open at the kill of ${accepted_count} accepted, ${finished_count} finished and ${failed_count} failed, ${recovered_count} recovered, ${queued_count:-unknown} queued and ${running_count:-unknown} running at the end"
if [[ "${recovered_count}" -ge "${open_count}" && "${queued_count}" == "0" && "${running_count}" == "0" ]]; then
    echo "invariant,jobq,restart lost none,ok,${lost_detail}"
else
    echo "invariant,jobq,restart lost none,FAILED,${lost_detail}"
    invariant_failures=$((invariant_failures + 1))
fi

# every job exactly once at the client: each one done, none failed, none counted twice and every result right
once_detail="client exit ${client_status}, submitted=${submitted_count} done=${done_count} failed=${client_failed_count} wrong=${wrong_count}, ${duplicate_count} second results dropped, ${resubmitted_count} resubmitted, ${unroutable_count:-unknown} unroutable at the restarted broker"
if [[ "${client_status}" == "0" && "${submitted_count}" == "${JOB_COUNT}" && "${done_count}" == "${JOB_COUNT}" \
      && "${client_failed_count}" == "0" && "${wrong_count}" == "0" ]]; then
    echo "invariant,jobq,restart done once,ok,${once_detail}"
else
    echo "invariant,jobq,restart done once,FAILED,${once_detail}"
    invariant_failures=$((invariant_failures + 1))
fi

# the times of the batch with the flush mode, the freeze of half a second included
client_elapsed="$(get_summary_value elapsed_ms)"
p50_milliseconds="$(get_summary_value p50_ms)"
p99_milliseconds="$(get_summary_value p99_ms)"
echo "measured,jobq,restart,flush=${FLUSH_MODE},jobs=${JOB_COUNT},milliseconds=${elapsed_milliseconds},client_ms=${client_elapsed},p50_ms=${p50_milliseconds},p99_ms=${p99_milliseconds},recovered=${recovered_count}"

# a failed invariant fails the run
if [[ "${invariant_failures}" -gt 0 ]]; then
    print_logs
    exit 1
fi
exit 0
