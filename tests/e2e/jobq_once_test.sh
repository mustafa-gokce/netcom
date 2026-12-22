#!/bin/bash

#
# jobq_once_test.sh
#
# Chaos test of the job broker with real processes on 127.0.0.1: every job is done once and none is lost or failed.
#
# The script builds nothing, the build directory must hold the four netcom_jobq programs.
# It runs a broker pair with journals, workers and a client, and while the client submits it kills workers at
# random, restarts the broker, fails the pair over and, with --relay, puts tools/hostile_relay.py with the profile
# between the client and the brokers. It samples the resident memory of every process once a second.
# It prints the invariant lines "invariant,jobq,done once,...", "invariant,jobq,none lost,..." and
# "invariant,jobq,memory flat,..." in the words of the .ps1 twin; the exit code is 1 when one failed.
# Every wait has a deadline, the processes are stopped with kill -9 and the script ends them on exit.
#
# usage: tests/e2e/jobq_once_test.sh [build directory] [--jobs N] [--kill-workers N] [--failover N] [--relay PROFILE] [--seed N] [--restart-broker]
#

set -euo pipefail

# settings with overridable defaults
SOURCE_DIRECTORY="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
readonly SOURCE_DIRECTORY
BUILD_DIRECTORY="${BUILD_DIRECTORY:-${SOURCE_DIRECTORY}/build}"
JOB_COUNT="200"
KILL_WORKER_COUNT="2"
FAILOVER_COUNT="0"
RELAY_PROFILE=""
SEED="1"
RESTART_BROKER="false"

# print the usage text
print_usage() {
    echo "usage: tests/e2e/jobq_once_test.sh [build directory] [--jobs N] [--kill-workers N] [--failover N] [--relay PROFILE] [--seed N] [--restart-broker]"
    echo "  build directory  CMake build directory with the jobq programs (default ${BUILD_DIRECTORY})"
    echo "  --jobs N         jobs that the client submits (default 200)"
    echo "  --kill-workers N workers killed at random during the run (default 2)"
    echo "  --failover N     failovers of the broker pair during the run (default 0)"
    echo "  --relay PROFILE  profile of tools/hostile_relay.py between client and brokers, none by default"
    echo "  --seed N         seed of the client, the kills and the relay (default 1)"
    echo "  --restart-broker kill and restart the active broker once during the run"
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
        --kill-workers)
            if [[ $# -lt 2 ]]; then
                echo "--kill-workers needs a value" >&2
                print_usage >&2
                exit 64
            fi
            KILL_WORKER_COUNT="$2"
            shift 2
            ;;
        --failover)
            if [[ $# -lt 2 ]]; then
                echo "--failover needs a value" >&2
                print_usage >&2
                exit 64
            fi
            FAILOVER_COUNT="$2"
            shift 2
            ;;
        --relay)
            if [[ $# -lt 2 ]]; then
                echo "--relay needs a value" >&2
                print_usage >&2
                exit 64
            fi
            RELAY_PROFILE="$2"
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
        --restart-broker) RESTART_BROKER="true"; shift ;;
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
if [[ ! "${KILL_WORKER_COUNT}" =~ ^[0-9]+$ ]]; then
    echo "--kill-workers needs a number, got: ${KILL_WORKER_COUNT}" >&2
    exit 64
fi
if [[ ! "${FAILOVER_COUNT}" =~ ^[0-9]+$ ]]; then
    echo "--failover needs a number, got: ${FAILOVER_COUNT}" >&2
    exit 64
fi
case "${RELAY_PROFILE}" in
    "" | clean | lan | wan | slow | flaky | blackhole | partition | stall | corrupt) ;;
    *) echo "--relay must be one of clean, lan, wan, slow, flaky, blackhole, partition, stall, corrupt, got: ${RELAY_PROFILE}" >&2; exit 64 ;;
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
readonly BURN_MILLISECONDS=25
readonly STEP_SECONDS="${STEP_SECONDS:-60}"
readonly RUN_SECONDS="${RUN_SECONDS:-300}"
readonly START_ATTEMPTS=3
readonly MEMORY_BAND_PERCENT="${MEMORY_BAND_PERCENT:-25}"
readonly MEMORY_SLACK_KIB="${MEMORY_SLACK_KIB:-8192}"
WORKER_COUNT=$(( KILL_WORKER_COUNT + 1 ))
if [[ "${WORKER_COUNT}" -lt 3 ]]; then
    WORKER_COUNT=3
fi
readonly WORKER_COUNT
WORK_DIRECTORY="$(mktemp -d)"
readonly WORK_DIRECTORY

# kill every program that the script started and remove the work directory on exit
# shellcheck disable=SC2317,SC2329 # the EXIT trap calls it, shellcheck 0.9 and 0.11 do not see that
clean_up() {
    local job
    for job in $(jobs -p); do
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
    echo "invariant,jobq,done once,FAILED,$1"
    exit 1
}

# the milliseconds since the start of the script
get_elapsed_milliseconds() {
    echo $(( (${EPOCHREALTIME/[.,]/} - START_MICROSECONDS) / 1000 ))
}
START_MICROSECONDS="${EPOCHREALTIME/[.,]/}"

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
        if grep -q -E "^Started BrokerWorkers on " "${file}" 2>/dev/null; then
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
    "${CLI}" control "$1" statistics --timeout 1000 2> /dev/null | awk -v name="$2" '$1 == name { print $2 }'
}

# get the resident memory of a process in KiB, empty when it is gone
get_memory() {
    awk '$1 == "VmRSS:" { print $2 }' "/proc/$1/status" 2> /dev/null || true
}

# get free ports, the brokers need the same ports after a restart
# the ports of one broker: clients, workers, statistics, state, control
reserve_ports() {
    local -a ports
    read -r -a ports < <(python3 -c '
import socket
sockets = [socket.socket() for _ in range(10)]
for one in sockets:
    one.bind(("127.0.0.1", 0))
print(*[one.getsockname()[1] for one in sockets])
')
    PRIMARY_PORTS=("${ports[@]:0:5}")
    BACKUP_PORTS=("${ports[@]:5:5}")
}

# the pair or the single broker, with its journal in the work directory
PAIR="false"
if [[ "${FAILOVER_COUNT}" -gt 0 ]]; then
    PAIR="true"
fi
declare -A BROKER_PROCESS
declare -A BROKER_LOG
declare -A BROKER_STARTS
BROKER_STARTS[primary]=0
BROKER_STARTS[backup]=0

# start a broker of a role on its ports and wait until it listens, false when it ended before
start_broker() {
    local role="$1"
    local -a ports
    local role_option state_port peer_port
    if [[ "${role}" == "primary" ]]; then
        ports=("${PRIMARY_PORTS[@]}")
        role_option="--primary"
        peer_port="${BACKUP_PORTS[3]}"
    else
        ports=("${BACKUP_PORTS[@]}")
        role_option="--backup"
        peer_port="${PRIMARY_PORTS[3]}"
    fi
    state_port="${ports[3]}"
    BROKER_STARTS[${role}]=$(( BROKER_STARTS[${role}] + 1 ))
    local log="${WORK_DIRECTORY}/${role}-${BROKER_STARTS[${role}]}.txt"
    local -a pair_options=()
    if [[ "${PAIR}" == "true" ]]; then
        pair_options=("${role_option}" --state "tcp://127.0.0.1:${state_port}" --peer "tcp://127.0.0.1:${peer_port}")
    fi
    "${BROKER}" --name "${role}" --seed "${SEED}" --journal "${WORK_DIRECTORY}/${role}.journal" \
        --clients "tcp://127.0.0.1:${ports[0]}" --workers "tcp://127.0.0.1:${ports[1]}" \
        --statistics "tcp://127.0.0.1:${ports[2]}" --control "tcp://127.0.0.1:${ports[4]}" "${pair_options[@]}" \
        > "${log}" 2> "${log%.txt}.err" &
    BROKER_PROCESS[${role}]=$!
    BROKER_LOG[${role}]="${log}"
    wait_for_start "${log}" "${BROKER_PROCESS[${role}]}"
}

# start a worker with a name and a seed, the process id is in LAST_WORKER
WORKER_STARTS=0
start_worker() {
    WORKER_STARTS=$(( WORKER_STARTS + 1 ))
    local brokers="tcp://127.0.0.1:${PRIMARY_PORTS[1]}"
    if [[ "${PAIR}" == "true" ]]; then
        brokers="${brokers},tcp://127.0.0.1:${BACKUP_PORTS[1]}"
    fi
    "${WORKER}" --service burn --ms "${BURN_MILLISECONDS}" --seed $(( SEED * 1000 + WORKER_STARTS )) \
        --name "once-${WORKER_STARTS}" --brokers "${brokers}" --control "tcp://127.0.0.1:*" \
        > "${WORK_DIRECTORY}/worker-${WORKER_STARTS}.txt" 2> "${WORK_DIRECTORY}/worker-${WORKER_STARTS}.err" &
    LAST_WORKER=$!
}

# start the brokers on free ports; a port that another program took between the reservation and the bind ends a
# broker, then the brokers start again on other ports, at most START_ATTEMPTS times, and a failure reports every attempt
start_report=""
brokers_started="false"
for attempt in $(seq 1 "${START_ATTEMPTS}"); do
    reserve_ports
    if start_broker primary && { [[ "${PAIR}" != "true" ]] || start_broker backup; }; then
        brokers_started="true"
        break
    fi
    start_report+="attempt ${attempt} on the ports ${PRIMARY_PORTS[*]} ${BACKUP_PORTS[*]} did not start; "
    for role in primary backup; do
        if [[ -n "${BROKER_PROCESS[${role}]:-}" ]]; then
            kill -9 "${BROKER_PROCESS[${role}]}" 2>/dev/null || true
            wait "${BROKER_PROCESS[${role}]}" 2>/dev/null || true
        fi
    done
    rm -f "${WORK_DIRECTORY}/primary.journal" "${WORK_DIRECTORY}/backup.journal"
done
[[ "${brokers_started}" == "true" ]] || fail "the brokers did not start after ${START_ATTEMPTS} attempts: ${start_report}"
if [[ -n "${start_report}" ]]; then
    echo "the brokers started after a retry: ${start_report}"
fi
if [[ "${PAIR}" == "true" ]]; then
    # the pair must have seen each other, a backup that never heard the primary does not take over
    wait_for_line "${BROKER_LOG[primary]}" "^primary: ACTIVE" > /dev/null || fail "the primary did not become ACTIVE"
    wait_for_line "${BROKER_LOG[backup]}" "^backup: PASSIVE" > /dev/null || fail "the backup did not become PASSIVE"
fi
WORKER_PROCESSES=()
for _ in $(seq 1 "${WORKER_COUNT}"); do
    start_worker
    WORKER_PROCESSES+=("${LAST_WORKER}")
done

# the client reaches the brokers directly or through the hostile relay of its profile
CLIENT_BROKERS="tcp://127.0.0.1:${PRIMARY_PORTS[0]}"
if [[ "${PAIR}" == "true" ]]; then
    CLIENT_BROKERS="${CLIENT_BROKERS},tcp://127.0.0.1:${BACKUP_PORTS[0]}"
fi
if [[ -n "${RELAY_PROFILE}" ]]; then
    relay_endpoints=()
    relay_index=0
    for port in "${PRIMARY_PORTS[0]}" $( [[ "${PAIR}" == "true" ]] && echo "${BACKUP_PORTS[0]}" ); do
        relay_index=$(( relay_index + 1 ))
        python3 "${SOURCE_DIRECTORY}/tools/hostile_relay.py" --target "127.0.0.1:${port}" --listen "127.0.0.1:0" \
            --profile "${RELAY_PROFILE}" --seed "${SEED}" > "${WORK_DIRECTORY}/relay-${relay_index}.txt" 2>&1 &
        relay_endpoint="$(get_endpoint "${WORK_DIRECTORY}/relay-${relay_index}.txt" HostileRelay)" \
            || fail "no Started HostileRelay line of relay ${relay_index}"
        relay_endpoints+=("${relay_endpoint}")
    done
    CLIENT_BROKERS="$(IFS=,; echo "${relay_endpoints[*]}")"
fi
"${CLIENT}" --brokers "${CLIENT_BROKERS}" --seed "${SEED}" --timeout 240000 submit-batch burn "${JOB_COUNT}" \
    > "${WORK_DIRECTORY}/client.txt" 2> "${WORK_DIRECTORY}/client.err" &
CLIENT_PROCESS=$!

# the events of the run at random times of the seed, within the expected time of the batch
RANDOM="${SEED}"
span_milliseconds=$(( JOB_COUNT * BURN_MILLISECONDS * 6 / (WORKER_COUNT * 10) + 600 ))
events=()
for _ in $(seq 1 "${KILL_WORKER_COUNT}"); do
    events+=("$(( 300 + (RANDOM * 32768 + RANDOM) % span_milliseconds )) worker")
done
for _ in $(seq 1 "${FAILOVER_COUNT}"); do
    events+=("$(( 300 + (RANDOM * 32768 + RANDOM) % span_milliseconds )) failover")
done
if [[ "${RESTART_BROKER}" == "true" ]]; then
    events+=("$(( 300 + (RANDOM * 32768 + RANDOM) % span_milliseconds )) restart")
fi
EVENT_LINES=()
if [[ ${#events[@]} -gt 0 ]]; then
    mapfile -t EVENT_LINES < <(printf '%s\n' "${events[@]}" | sort -n)
fi

# get the role that the clients talk to, the one whose log ends with ACTIVE
get_active_role() {
    local role last
    for role in primary backup; do
        [[ -n "${BROKER_LOG[${role}]:-}" ]] || continue
        last="$(grep -E "^${role}: " "${BROKER_LOG[${role}]}" 2> /dev/null | tail -1 || true)"
        if [[ "${last}" == "${role}: ACTIVE" ]]; then
            echo "${role}"
            return 0
        fi
    done
    echo "primary"
}

# wait up to the step time until a broker has this many workers
wait_for_workers() {
    local endpoint="$1"
    local count="$2"
    local deadline=$((SECONDS + STEP_SECONDS))
    local workers
    while [[ "${SECONDS}" -lt "${deadline}" ]]; do
        workers="$(get_counter "${endpoint}" workers)"
        if [[ "${workers:-0}" -ge "${count}" ]]; then
            return 0
        fi
        sleep 0.1
    done
    return 1
}

# kill -9 the active broker and start it again on its ports with its journal
kill_active_broker() {
    local role other
    role="$(get_active_role)"
    kill -9 "${BROKER_PROCESS[${role}]}" 2> /dev/null || true
    wait "${BROKER_PROCESS[${role}]}" 2> /dev/null || true
    broker_kills=$(( broker_kills + 1 ))
    if [[ "${PAIR}" == "true" ]]; then
        other="backup"
        if [[ "${role}" == "backup" ]]; then
            other="primary"
        fi
        # the other broker takes over when the clients turn to it
        wait_for_line "${BROKER_LOG[${other}]}" "^${other}: ACTIVE" > /dev/null || fail "the ${other} broker did not become ACTIVE after the kill of ${role}"

        # a restarted broker is PRIMARY or BACKUP until it hears its peer and takes workers in that time,
        # so it starts again when the workers have registered at the broker that is ACTIVE now
        local -a other_ports
        if [[ "${other}" == "primary" ]]; then
            other_ports=("${PRIMARY_PORTS[@]}")
        else
            other_ports=("${BACKUP_PORTS[@]}")
        fi
        wait_for_workers "tcp://127.0.0.1:${other_ports[4]}" "${WORKER_COUNT}" || fail "the workers did not register at the ${other} broker"
    fi
    start_broker "${role}" || fail "the ${role} broker did not start again on its ports"

    # a restarted broker that has not heard its peer never takes over, so the next kill waits until it is PASSIVE
    if [[ "${PAIR}" == "true" ]]; then
        wait_for_line "${BROKER_LOG[${role}]}" "^${role}: PASSIVE" > /dev/null || fail "the restarted ${role} broker did not hear its peer"
    fi
}

# kill -9 a random worker and start another one in its place
kill_random_worker() {
    local victim_index=$(( RANDOM % ${#WORKER_PROCESSES[@]} ))
    kill -9 "${WORKER_PROCESSES[${victim_index}]}" 2> /dev/null || true
    wait "${WORKER_PROCESSES[${victim_index}]}" 2> /dev/null || true
    start_worker
    WORKER_PROCESSES[victim_index]="${LAST_WORKER}"
    worker_kills=$(( worker_kills + 1 ))
}

# run the events while the client works, sample the resident memory once a second
declare -A MEMORY_FIRST
declare -A MEMORY_LAST
declare -A MEMORY_SAMPLES
sample_memory() {
    local process memory
    for process in "$@"; do
        memory="$(get_memory "${process}")"
        [[ -n "${memory}" ]] || continue
        MEMORY_SAMPLES[${process}]=$(( ${MEMORY_SAMPLES[${process}]:-0} + 1 ))
        if [[ "${MEMORY_SAMPLES[${process}]}" -eq 2 ]]; then
            MEMORY_FIRST[${process}]="${memory}"
        fi
        MEMORY_LAST[${process}]="${memory}"
    done
}
worker_kills=0
broker_kills=0
event_index=0
last_sample_second=-1
deadline=$((SECONDS + RUN_SECONDS))
while kill -0 "${CLIENT_PROCESS}" 2> /dev/null; do
    if [[ "${SECONDS}" -ge "${deadline}" ]]; then
        fail "the client did not end within ${RUN_SECONDS} s"
    fi
    if [[ "${event_index}" -lt "${#EVENT_LINES[@]}" ]]; then
        event_line="${EVENT_LINES[${event_index}]}"
        if [[ "$(get_elapsed_milliseconds)" -ge "${event_line%% *}" ]]; then
            event_index=$(( event_index + 1 ))
            case "${event_line##* }" in
                worker) kill_random_worker ;;
                *) kill_active_broker ;;
            esac
        fi
    fi
    if [[ "${SECONDS}" -ne "${last_sample_second}" ]]; then
        last_sample_second="${SECONDS}"
        sample_memory "${CLIENT_PROCESS}" "${BROKER_PROCESS[primary]}" "${BROKER_PROCESS[backup]:-}" "${WORKER_PROCESSES[@]}"
    fi
    sleep 0.05
done
client_status=0
wait "${CLIENT_PROCESS}" || client_status=$?

# the client summary tells how every job ended
summary="$(grep -E '^summary ' "${WORK_DIRECTORY}/client.txt" || true)"
[[ -n "${summary}" ]] || fail "the client printed no summary, exit code ${client_status}"
get_summary_value() {
    echo "${summary}" | sed -E "s/.* $1=([0-9]+).*/\\1/"
}
done_count="$(get_summary_value "done")"
failed_count="$(get_summary_value failed)"
wrong_count="$(get_summary_value wrong)"
duplicate_count="$(get_summary_value duplicates)"
resubmitted_count="$(get_summary_value resubmitted)"
failover_count="$(get_summary_value failovers)"
echo "${summary}"
echo "events: ${worker_kills} workers killed, ${broker_kills} brokers killed, ${event_index} of ${#EVENT_LINES[@]} events before the end of the batch"

# every job ends once at the client, with a result that matches its payload, and none is lost
detail="${done_count} done of ${JOB_COUNT}, ${wrong_count} wrong, ${duplicate_count} duplicate answers dropped by the client, ${resubmitted_count} resubmitted, ${failover_count} client failovers, ${worker_kills} workers killed, ${broker_kills} brokers killed, relay=${RELAY_PROFILE:-none}"
status=0
if [[ "${client_status}" == "0" && "${done_count}" == "${JOB_COUNT}" && "${wrong_count}" == "0" ]]; then
    echo "invariant,jobq,done once,ok,${detail}"
else
    echo "invariant,jobq,done once,FAILED,${detail}"
    status=1
fi
if [[ "$(( done_count + failed_count ))" == "${JOB_COUNT}" && "${failed_count}" == "0" ]]; then
    echo "invariant,jobq,none lost,ok,${JOB_COUNT} submitted and ${done_count} done, ${failed_count} failed"
else
    echo "invariant,jobq,none lost,FAILED,${JOB_COUNT} submitted, ${done_count} done, ${failed_count} failed"
    status=1
fi

# the resident memory of every process with enough samples stays within its band over the run
memory_status="ok"
memory_detail="no process with three samples"
checked_count=0
for process in "${!MEMORY_FIRST[@]}"; do
    if [[ "${MEMORY_SAMPLES[${process}]}" -lt 3 ]]; then
        continue
    fi
    checked_count=$(( checked_count + 1 ))
    allowed=$(( MEMORY_FIRST[${process}] * (100 + MEMORY_BAND_PERCENT) / 100 + MEMORY_SLACK_KIB ))
    if [[ "${MEMORY_LAST[${process}]}" -gt "${allowed}" ]]; then
        memory_status="FAILED"
        memory_detail="process ${process} grew from ${MEMORY_FIRST[${process}]} KiB to ${MEMORY_LAST[${process}]} KiB, allowed ${allowed} KiB"
        break
    fi
    memory_detail="${checked_count} processes within ${MEMORY_BAND_PERCENT} percent and ${MEMORY_SLACK_KIB} KiB of their second sample"
done
echo "invariant,jobq,memory flat,${memory_status},${memory_detail}"
if [[ "${memory_status}" != "ok" ]]; then
    status=1
fi
exit "${status}"
