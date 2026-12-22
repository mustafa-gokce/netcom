#!/bin/bash

#
# jobq_queue_depth_test.sh
#
# End-to-end test of the queue probe of the job broker with one slow worker, with real processes on 127.0.0.1.
#
# The script builds nothing, the build directory must be a draft API build that holds the netcom_jobq programs
# (tools/run_draft_api_test.sh --build-dir build-drafts); a stable build has no --queue-probe and skips the script with
# exit 0. It runs netcom_jobq_broker --queue-probe, workers of the burn service with a credit of 4 jobs, of which the
# first --slow ones burn every job for 30 s and the others for 20 ms, netcom_jobq_monitor --queues and a plain monitor,
# and one client that submits the jobs. The fast workers run out of jobs long before the slow ones finish their first
# credit, so the slow workers keep their whole credit in flight while the fast ones hold none: the depth per worker
# shows the worker that falls behind. The pipe counts of libzmq are the accounting of the high water mark, which the
# reader updates every low water mark (500 messages at the default 1000), so over TCP they stay below the mark, the
# peer state stays writable and the probe skips no worker; the script prints both measured values.
# The depth per worker of every publication goes to a CSV file "second,worker,inflight,writable,skipped" with --csv.
# Every check prints one line "invariant,jobq_queue_depth,NAME,ok|FAILED,DETAIL".
# Every case runs before the exit code is set, 0 means that every check passed.
#
# usage: tests/e2e/jobq_queue_depth_test.sh [build directory] [--workers N] [--slow N] [--jobs N] [--seed N] [--csv FILE]
#

set -euo pipefail

# settings with overridable defaults
SOURCE_DIRECTORY="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
readonly SOURCE_DIRECTORY
BUILD_DIRECTORY="${BUILD_DIRECTORY:-${SOURCE_DIRECTORY}/build-drafts}"
readonly TIMEOUT_SECONDS="${TIMEOUT_SECONDS:-180}"
WORKER_COUNT="4"
SLOW_COUNT="1"
JOB_COUNT="2000"
SEED="1"
CSV_PATH=""

# print the usage text
print_usage() {
    echo "usage: tests/e2e/jobq_queue_depth_test.sh [build directory] [--workers N] [--slow N] [--jobs N] [--seed N] [--csv FILE]"
    echo "  build directory  draft API build directory with the netcom_jobq programs (default ${BUILD_DIRECTORY})"
    echo "  --workers N      workers of the burn service, 2 to 16 (default ${WORKER_COUNT})"
    echo "  --slow N         workers that burn every job for 30 s, 1 to one less than the workers (default ${SLOW_COUNT})"
    echo "  --jobs N         jobs of the client, 100 to 100000 (default ${JOB_COUNT})"
    echo "  --seed N         seed of the broker, the workers and the client (default ${SEED})"
    echo "  --csv FILE       write the depth per worker of every publication to FILE"
    echo "  TIMEOUT_SECONDS  stops the whole run after that time (default ${TIMEOUT_SECONDS})"
}

# parse the arguments
while [[ $# -gt 0 ]]; do
    case "$1" in
        --workers | --slow | --jobs | --seed | --csv)
            if [[ $# -lt 2 ]]; then
                echo "$1 needs a value" >&2
                print_usage >&2
                exit 64
            fi
            case "$1" in
                --workers) WORKER_COUNT="$2" ;;
                --slow) SLOW_COUNT="$2" ;;
                --jobs) JOB_COUNT="$2" ;;
                --seed) SEED="$2" ;;
                --csv) CSV_PATH="$2" ;;
            esac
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
if [[ ! "${WORKER_COUNT}" =~ ^[0-9]+$ || "${WORKER_COUNT}" -lt 2 || "${WORKER_COUNT}" -gt 16 ]]; then
    echo "--workers needs a number from 2 to 16, got: ${WORKER_COUNT}" >&2
    exit 64
fi
if [[ ! "${SLOW_COUNT}" =~ ^[0-9]+$ || "${SLOW_COUNT}" -lt 1 || "${SLOW_COUNT}" -ge "${WORKER_COUNT}" ]]; then
    echo "--slow needs a number from 1 to $((WORKER_COUNT - 1)), got: ${SLOW_COUNT}" >&2
    exit 64
fi
if [[ ! "${JOB_COUNT}" =~ ^[0-9]+$ || "${JOB_COUNT}" -lt 100 || "${JOB_COUNT}" -gt 100000 ]]; then
    echo "--jobs needs a number from 100 to 100000, got: ${JOB_COUNT}" >&2
    exit 64
fi
if [[ ! "${SEED}" =~ ^[0-9]+$ || "${SEED}" -lt 1 ]]; then
    echo "--seed needs a number above 0, got: ${SEED}" >&2
    exit 64
fi
if [[ ! -d "${BUILD_DIRECTORY}" ]]; then
    echo "${BUILD_DIRECTORY} is not a directory" >&2
    exit 66
fi
BUILD_DIRECTORY="$(cd "${BUILD_DIRECTORY}" && pwd)"
readonly BUILD_DIRECTORY WORKER_COUNT SLOW_COUNT JOB_COUNT SEED CSV_PATH

# the programs of the build directory
readonly BROKER="${BUILD_DIRECTORY}/netcom_jobq_broker"
readonly WORKER="${BUILD_DIRECTORY}/netcom_jobq_worker"
readonly CLIENT="${BUILD_DIRECTORY}/netcom_jobq_client"
readonly MONITOR="${BUILD_DIRECTORY}/netcom_jobq_monitor"
for program in "${BROKER}" "${WORKER}" "${CLIENT}" "${MONITOR}"; do
    if [[ ! -x "${program}" ]]; then
        echo "${program} is not built" >&2
        exit 66
    fi
done

# a stable build has no probe, the smoke of every script passes it by
if [[ "$("${BROKER}" --help)" != *"--queue-probe"* ]]; then
    echo "skipped  netcom_jobq_broker --queue-probe: ${BUILD_DIRECTORY} is no draft API build"
    exit 0
fi
WORK_DIRECTORY="$(mktemp -d)"
readonly WORK_DIRECTORY
readonly WILDCARD="tcp://127.0.0.1:*"
readonly CAPACITY=4
readonly FAST_MILLISECONDS=20
readonly SLOW_MILLISECONDS=30000
failed_count=0

# stop every program that the script started and remove the work directory on exit
# shellcheck disable=SC2317,SC2329 # the EXIT trap calls it, shellcheck 0.9 and 0.11 do not see that
clean_up() {
    local job
    for job in $(jobs -p); do
        kill -9 "${job}" 2>/dev/null || true
    done
    wait 2>/dev/null || true
    rm -rf "${WORK_DIRECTORY}"
}
trap clean_up EXIT

# the whole run must end in time, a watchdog stops the script, the trap stops the programs
( sleep "${TIMEOUT_SECONDS}" > /dev/null 2>&1; echo "jobq_queue_depth_test: timeout after ${TIMEOUT_SECONDS} s" >&2; kill -TERM $$ ) &

# report an invariant
invariant() {
    local name="$1"
    local passed="$2"
    local detail="$3"
    if [[ "${passed}" == "yes" ]]; then
        echo "invariant,jobq_queue_depth,${name},ok,${detail}"
    else
        echo "invariant,jobq_queue_depth,${name},FAILED,${detail}"
        failed_count=$((failed_count + 1))
    fi
}

# wait up to 20 s for the Started line of a class in the output of a program and print its endpoint
started_endpoint() {
    local name="$1"
    local class="$2"
    local file="${WORK_DIRECTORY}/${name}.out"
    local line
    for _ in $(seq 1 200); do
        line="$(grep -m 1 -E "^Started ${class} on tcp://127\.0\.0\.1:[0-9]+$" "${file}" 2>/dev/null || true)"
        if [[ -n "${line}" ]]; then
            echo "${line##* on }"
            return 0
        fi
        sleep 0.1
    done
    echo "${name} did not print its Started ${class} line:" >&2
    cat "${WORK_DIRECTORY}/${name}.err" >&2 || true
    return 1
}

# print the rows of the worker table of every publication of a monitor output as "second,worker,inflight,writable,skipped"
get_depth_rows() {
    awk '
        /^broker / { ++second; table = ""; next }
        /^worker / { table = "worker"; next }
        /^pipe / || /^service / || /^counters:/ { table = ""; next }
        table == "worker" && NF == 4 && $2 ~ /^[0-9]+$/ { print second "," $1 "," $2 "," $3 "," $4 }
    ' "$1"
}

# print the largest number of pipe rows of one publication of a monitor output and the largest count queued out
get_pipe_maxima() {
    awk '
        /^broker / { table = ""; if (rows > most) { most = rows } rows = 0; next }
        /^pipe / { table = "pipe"; next }
        /^worker / || /^service / || /^counters:/ { table = ""; next }
        table == "pipe" && NF == 3 && $2 ~ /^[0-9]+$/ { ++rows; if ($2 + 0 > out) { out = $2 + 0 } }
        END { if (rows > most) { most = rows } print most + 0, out + 0 }
    ' "$1"
}

# the broker with its probe and the two monitors
"${BROKER}" --seed "${SEED}" --clients "${WILDCARD}" --workers "${WILDCARD}" --statistics "${WILDCARD}" --control "" \
    --queue-probe > "${WORK_DIRECTORY}/broker.out" 2> "${WORK_DIRECTORY}/broker.err" &
broker_pid=$!
client_endpoint="$(started_endpoint broker Broker)"
worker_endpoint="$(started_endpoint broker BrokerWorkers)"
statistics_endpoint="$(started_endpoint broker BrokerStatistics)"
"${MONITOR}" --statistics "${statistics_endpoint}" --queues \
    > "${WORK_DIRECTORY}/monitor.out" 2> "${WORK_DIRECTORY}/monitor.err" &
"${MONITOR}" --statistics "${statistics_endpoint}" \
    > "${WORK_DIRECTORY}/plain.out" 2> "${WORK_DIRECTORY}/plain.err" &

# the slow workers come first in the names
for index in $(seq 1 "${WORKER_COUNT}"); do
    busy="${FAST_MILLISECONDS}"
    if [[ "${index}" -le "${SLOW_COUNT}" ]]; then
        busy="${SLOW_MILLISECONDS}"
    fi
    "${WORKER}" --service burn --name "depth-${index}" --ms "${busy}" --capacity "${CAPACITY}" \
        --seed $((SEED * 100 + index)) --brokers "${worker_endpoint}" --control "" \
        > "${WORK_DIRECTORY}/worker-${index}.out" 2> "${WORK_DIRECTORY}/worker-${index}.err" &
done

# the jobs go out once the probe reports every worker, so that the slow ones take no more than their credit
reported=0
for _ in $(seq 1 200); do
    reported="$(get_depth_rows "${WORK_DIRECTORY}/monitor.out" | awk -F, '{ print $1 }' | uniq -c \
        | awk '{ if ($1 > most) { most = $1 } } END { print most + 0 }')"
    if [[ "${reported}" -ge "${WORKER_COUNT}" ]]; then
        break
    fi
    sleep 0.1
done
if [[ "${reported}" -ge "${WORKER_COUNT}" ]]; then
    invariant workers_reported yes "${reported} workers in the queue table before the jobs"
else
    invariant workers_reported no "${reported} of ${WORKER_COUNT} workers in the queue table"
fi
"${CLIENT}" --brokers "${client_endpoint}" --name depth --seed "${SEED}" submit-batch burn "${JOB_COUNT}" \
    > "${WORK_DIRECTORY}/client.out" 2> "${WORK_DIRECTORY}/client.err" || true

# one more publication after the last job
sleep 1.5

# every job ends with its result
summary="$(grep -m 1 -E '^summary ' "${WORK_DIRECTORY}/client.out" || true)"
done_count="$(echo "${summary}" | sed -n -E 's/.* done=([0-9]+).*/\1/p')"
failed_jobs="$(echo "${summary}" | sed -n -E 's/.* failed=([0-9]+).*/\1/p')"
if [[ "${done_count}" == "${JOB_COUNT}" && "${failed_jobs}" == "0" ]]; then
    invariant jobs_done yes "${done_count} of ${JOB_COUNT} jobs done"
else
    invariant jobs_done no "client summary: ${summary:-none}"
    cat "${WORK_DIRECTORY}/client.err" >&2 || true
fi

# the slow workers hold their whole credit in a publication where the fast workers hold nothing
get_depth_rows "${WORK_DIRECTORY}/monitor.out" > "${WORK_DIRECTORY}/depth.csv"
behind_seconds="$(awk -F, -v slow="${SLOW_COUNT}" -v capacity="${CAPACITY}" '
    { split($2, parts, "-"); index_ = parts[2] + 0 }
    index_ >= 1 && index_ <= slow && $3 == capacity { ++full[$1] }
    index_ > slow && $3 == 0 { ++idle[$1] }
    index_ > slow { ++fast[$1] }
    END { for (second in full) { if (full[second] == slow && idle[second] == fast[second] && fast[second] > 0) { ++count } } print count + 0 }
' "${WORK_DIRECTORY}/depth.csv")"
if [[ "${behind_seconds}" -ge 1 ]]; then
    invariant slow_worker_behind yes "${behind_seconds} publications with ${CAPACITY} jobs in flight on every slow worker and none on the fast ones"
else
    invariant slow_worker_behind no "no publication with the slow workers full and the fast ones idle"
    tail -n 30 "${WORK_DIRECTORY}/monitor.out" >&2 || true
fi

# every fast worker ran jobs
busy_fast="$(awk -F, -v slow="${SLOW_COUNT}" '
    { split($2, parts, "-") } parts[2] + 0 > slow && $3 > 0 { busy[$2] = 1 }
    END { for (worker in busy) { ++count } print count + 0 }
' "${WORK_DIRECTORY}/depth.csv")"
if [[ "${busy_fast}" -eq $((WORKER_COUNT - SLOW_COUNT)) ]]; then
    invariant fast_workers_busy yes "${busy_fast} fast workers with jobs in flight"
else
    invariant fast_workers_busy no "${busy_fast} of $((WORKER_COUNT - SLOW_COUNT)) fast workers with jobs in flight"
fi

# one pipe per worker in the pipe table
read -r pipe_count pipe_out <<< "$(get_pipe_maxima "${WORK_DIRECTORY}/monitor.out")"
if [[ "${pipe_count}" -eq "${WORKER_COUNT}" ]]; then
    invariant pipe_rows yes "${pipe_count} pipes in the pipe table"
else
    invariant pipe_rows no "${pipe_count} pipes in the pipe table, expected ${WORKER_COUNT}"
fi

# the plain monitor prints neither the tables nor the rows of the probe
if grep -q -E '^(worker|pipe) |queue\.|pipe\.' "${WORK_DIRECTORY}/plain.out"; then
    invariant default_output_unchanged no "the monitor without --queues printed rows of the probe"
else
    invariant default_output_unchanged yes "no row of the probe without --queues"
fi

# the measured skips and the largest count of a pipe: the counts stay below the high water mark
skipped="$(awk -F, '{ if ($5 > most) { most = $5 } } END { print most + 0 }' "${WORK_DIRECTORY}/depth.csv")"
echo "measured,jobq_queue_depth,skipped,${skipped},times"
echo "measured,jobq_queue_depth,pipe_queued_out_max,${pipe_out},messages"
if [[ -n "${CSV_PATH}" ]]; then
    { echo "second,worker,inflight,writable,skipped"; cat "${WORK_DIRECTORY}/depth.csv"; } > "${CSV_PATH}"
fi

# the broker with its probe ends in order
broker_exit=0
kill -TERM "${broker_pid}"
wait "${broker_pid}" || broker_exit=$?
if [[ "${broker_exit}" -eq 0 ]]; then
    invariant broker_stopped yes "exit 0 after SIGTERM"
else
    invariant broker_stopped no "exit ${broker_exit} after SIGTERM"
    tail -n 30 "${WORK_DIRECTORY}/broker.err" >&2 || true
fi

# report the result
echo "jobq_queue_depth_test: ${failed_count} failed"
if [[ "${failed_count}" -ne 0 ]]; then
    exit 1
fi
exit 0
