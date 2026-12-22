#!/bin/bash

#
# jobq_load_test.sh
#
# Load driver of the job broker for tools/run_load_test.sh, with real processes on 127.0.0.1.
#
# The script builds nothing, the build directory must hold the four netcom_jobq programs.
# It runs a broker, workers and clients at the size and prints the lines that tools/load_report.py reads:
# "measured,jobq,strategy=S;workers=W;skew=K[;capacity=C],throughput|wait_p50|wait_p99,VALUE,UNIT" per case, the invariant
# "invariant,jobq,jobs done,ok|FAILED,DETAIL", and with --large-result the resident memory of the client and the worker,
# sampled about every 50 ms by the script from /proc/<pid>/status ("measured,jobq,process=client,rss_peak,VALUE,KiB").
# The soak size also prints "invariant,jobq,memory flat,ok|FAILED,DETAIL" from a sample after every round of clients.
# tools/run_load_test.sh jobq runs this script in place of a load program and passes its options on.
# Every wait has a deadline, the processes are stopped with kill -9 and the script ends them on exit.
#
# usage: tests/e2e/jobq_load_test.sh [build directory] [--size SIZE] [--seed N] [--strategy STRATEGY] [--workers LIST] [--skew N] [--capacity N] [--large-result SIZE]
#

set -euo pipefail

# settings with overridable defaults
SOURCE_DIRECTORY="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
readonly SOURCE_DIRECTORY
BUILD_DIRECTORY="${BUILD_DIRECTORY:-${SOURCE_DIRECTORY}/build}"
SIZE="smoke"
SEED="1"
STRATEGY="LEAST_RECENTLY_USED"
WORKER_COUNTS="4"
SKEW="1"
CAPACITY="1"
LARGE_RESULT=""

# print the usage text
print_usage() {
    echo "usage: tests/e2e/jobq_load_test.sh [build directory] [--size SIZE] [--seed N] [--strategy STRATEGY] [--workers LIST] [--skew N] [--capacity N] [--large-result SIZE]"
    echo "  build directory  CMake build directory with the jobq programs (default ${BUILD_DIRECTORY})"
    echo "  --size SIZE      size of the run: smoke, full or soak (default smoke)"
    echo "  --seed N         seed of the clients and the selection (default 1)"
    echo "  --strategy STRATEGY worker selection, or all for every strategy (default LEAST_RECENTLY_USED)"
    echo "  --workers LIST   worker counts, comma-separated (default 4)"
    echo "  --skew N         busy time of a slow job as a multiple of a normal one (default 1)"
    echo "  --capacity N     jobs that every worker runs at once, its credit (1 to 64, default 1)"
    echo "  --large-result SIZE size of a render result with K, M or G, none by default"
}

# parse the arguments
while [[ $# -gt 0 ]]; do
    case "$1" in
        --size)
            if [[ $# -lt 2 ]]; then
                echo "--size needs a value" >&2
                print_usage >&2
                exit 64
            fi
            SIZE="$2"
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
        --strategy)
            if [[ $# -lt 2 ]]; then
                echo "--strategy needs a value" >&2
                print_usage >&2
                exit 64
            fi
            STRATEGY="$2"
            shift 2
            ;;
        --workers)
            if [[ $# -lt 2 ]]; then
                echo "--workers needs a value" >&2
                print_usage >&2
                exit 64
            fi
            WORKER_COUNTS="$2"
            shift 2
            ;;
        --skew)
            if [[ $# -lt 2 ]]; then
                echo "--skew needs a value" >&2
                print_usage >&2
                exit 64
            fi
            SKEW="$2"
            shift 2
            ;;
        --capacity)
            if [[ $# -lt 2 ]]; then
                echo "--capacity needs a value" >&2
                print_usage >&2
                exit 64
            fi
            CAPACITY="$2"
            shift 2
            ;;
        --large-result)
            if [[ $# -lt 2 ]]; then
                echo "--large-result needs a value" >&2
                print_usage >&2
                exit 64
            fi
            LARGE_RESULT="$2"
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
case "${SIZE}" in
    smoke | full | soak) ;;
    *) echo "--size must be one of smoke, full, soak, got: ${SIZE}" >&2; exit 64 ;;
esac
if [[ ! "${SEED}" =~ ^[0-9]+$ ]]; then
    echo "--seed needs a number, got: ${SEED}" >&2
    exit 64
fi
case "${STRATEGY}" in
    ROUND_ROBIN | LEAST_RECENTLY_USED | LEAST_LOADED | POWER_OF_TWO_CHOICES | STICKY_KEY | all) ;;
    *) echo "--strategy must be one of ROUND_ROBIN, LEAST_RECENTLY_USED, LEAST_LOADED, POWER_OF_TWO_CHOICES, STICKY_KEY, all, got: ${STRATEGY}" >&2; exit 64 ;;
esac
if [[ ! "${WORKER_COUNTS}" =~ ^[0-9]+(,[0-9]+)*$ ]]; then
    echo "--workers needs numbers separated by commas, got: ${WORKER_COUNTS}" >&2
    exit 64
fi
if [[ ! "${SKEW}" =~ ^[0-9]+$ ]]; then
    echo "--skew needs a number, got: ${SKEW}" >&2
    exit 64
fi
if [[ ! "${CAPACITY}" =~ ^[0-9]+$ || "${CAPACITY}" -lt 1 || "${CAPACITY}" -gt 64 ]]; then
    echo "--capacity needs a number from 1 to 64, got: ${CAPACITY}" >&2
    exit 64
fi
if [[ -n "${LARGE_RESULT}" && ! "${LARGE_RESULT}" =~ ^[0-9]+[KMG]?$ ]]; then
    echo "--large-result needs a size such as 200M, got: ${LARGE_RESULT}" >&2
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
for program in "${BROKER}" "${WORKER}" "${CLIENT}"; do
    if [[ ! -x "${program}" ]]; then
        echo "${program} is not built" >&2
        exit 66
    fi
done
readonly BURN_MILLISECONDS=20
readonly CLIENT_COUNT=4
readonly STEP_SECONDS="${STEP_SECONDS:-60}"
readonly SOAK_SECONDS="${SOAK_SECONDS:-600}"
readonly SOAK_BAND_PERCENT="${SOAK_BAND_PERCENT:-25}"
case "${SIZE}" in
    smoke) JOBS_PER_CASE=400 ;;
    full) JOBS_PER_CASE=4000 ;;
    soak) JOBS_PER_CASE=1000 ;;
esac
readonly JOBS_PER_CASE

# a client waits for a job as long as the slow worker would need for every job of a case, and a case for its clients,
# so that a strategy that queues jobs behind the slow worker shows in the wait and not in failed jobs
CLIENT_TIMEOUT_MSEC=$(( JOBS_PER_CASE * BURN_MILLISECONDS * SKEW + 60000 ))
if [[ "${CLIENT_TIMEOUT_MSEC}" -lt 240000 ]]; then
    CLIENT_TIMEOUT_MSEC=240000
fi
readonly CLIENT_TIMEOUT_MSEC
CASE_SECONDS="${CASE_SECONDS:-600}"
if [[ "${CASE_SECONDS}" -lt $(( CLIENT_TIMEOUT_MSEC / 1000 + 60 )) ]]; then
    CASE_SECONDS=$(( CLIENT_TIMEOUT_MSEC / 1000 + 60 ))
fi
readonly CASE_SECONDS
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

# the milliseconds of the system clock
get_milliseconds() {
    echo $(( ${EPOCHREALTIME/[.,]/} / 1000 ))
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

# get a value in KiB of the status file of a process, empty when the process is gone
get_memory() {
    awk -v key="$2:" '$1 == key { print $2 }' "/proc/$1/status" 2> /dev/null || true
}

# get the number after "name=" in a summary line
get_summary_value() {
    echo "$1" | sed -E "s/.* $2=([0-9]+).*/\\1/"
}

# the totals of the whole run for the invariant
total_submitted=0
total_done=0
total_failed=0
total_wrong=0
problems=""

# start a broker with a strategy and the workers of a case, the endpoints are in CLIENT_ENDPOINT and WORKER_PIDS
start_stack() {
    local strategy="$1"
    local worker_count="$2"
    local skew="$3"
    local service="$4"
    local extra_worker_option="$5"
    local extra_worker_value="$6"
    local label="$7"
    "${BROKER}" --seed "${SEED}" --strategy "${strategy}" --clients "tcp://127.0.0.1:*" --workers "tcp://127.0.0.1:*" \
        --statistics "tcp://127.0.0.1:*" --control "" \
        > "${WORK_DIRECTORY}/${label}-broker.txt" 2> "${WORK_DIRECTORY}/${label}-broker.err" &
    BROKER_PID=$!
    local line
    line="$(wait_for_line "${WORK_DIRECTORY}/${label}-broker.txt" "^Started Broker on tcp://127\\.0\\.0\\.1:[0-9]+\$")" || return 1
    CLIENT_ENDPOINT="${line##* on }"
    line="$(wait_for_line "${WORK_DIRECTORY}/${label}-broker.txt" "^Started BrokerWorkers on tcp://127\\.0\\.0\\.1:[0-9]+\$")" || return 1
    local worker_endpoint="${line##* on }"
    WORKER_PIDS=()
    local index busy
    for index in $(seq 1 "${worker_count}"); do
        busy="${BURN_MILLISECONDS}"
        if [[ "${index}" -eq "${worker_count}" && "${worker_count}" -gt 1 ]]; then
            busy=$(( BURN_MILLISECONDS * skew ))
        fi
        "${WORKER}" --service "${service}" --ms "${busy}" --seed $(( SEED * 100 + index )) --name "load-${index}" \
            --capacity "${CAPACITY}" --brokers "${worker_endpoint}" --control "" ${extra_worker_option:+"${extra_worker_option}" "${extra_worker_value}"} \
            > "${WORK_DIRECTORY}/${label}-worker-${index}.txt" 2> "${WORK_DIRECTORY}/${label}-worker-${index}.err" &
        WORKER_PIDS+=("$!")
    done
}

# stop the programs of a case
stop_stack() {
    local process
    for process in "${BROKER_PID}" "${WORKER_PIDS[@]}"; do
        kill -9 "${process}" 2> /dev/null || true
        wait "${process}" 2> /dev/null || true
    done
}

# run the clients of a case in parallel, each with its own seed so that the job ids differ, and add up their summaries
# the results are in CASE_DONE, CASE_FAILED, CASE_WRONG, CASE_ELAPSED, CASE_P50 and CASE_P99
run_clients() {
    local label="$1"
    local jobs="$2"
    local round="$3"
    local per_client=$(( jobs / CLIENT_COUNT ))
    local pids=()
    local index
    local started
    started="$(get_milliseconds)"
    for index in $(seq 1 "${CLIENT_COUNT}"); do
        "${CLIENT}" --brokers "${CLIENT_ENDPOINT}" --name "load-${index}" --seed $(( SEED * 100000 + round * 100 + index )) --timeout "${CLIENT_TIMEOUT_MSEC}" \
            submit-batch burn "${per_client}" > "${WORK_DIRECTORY}/${label}-client-${index}.txt" 2>&1 &
        pids+=("$!")
    done
    local deadline=$((SECONDS + CASE_SECONDS))
    local pid
    for pid in "${pids[@]}"; do
        while kill -0 "${pid}" 2> /dev/null; do
            if [[ "${SECONDS}" -ge "${deadline}" ]]; then
                kill -9 "${pid}" 2> /dev/null || true
            fi
            sleep 0.05
        done
        wait "${pid}" 2> /dev/null || true
    done
    CASE_ELAPSED=$(( $(get_milliseconds) - started ))
    CASE_DONE=0
    CASE_FAILED=0
    CASE_WRONG=0
    CASE_P50=0
    CASE_P99=0
    CASE_SUBMITTED=$(( per_client * CLIENT_COUNT ))
    local summary value
    for index in $(seq 1 "${CLIENT_COUNT}"); do
        summary="$(grep -E '^summary ' "${WORK_DIRECTORY}/${label}-client-${index}.txt" || true)"
        if [[ -z "${summary}" ]]; then
            CASE_FAILED=$(( CASE_FAILED + per_client ))
            continue
        fi
        CASE_DONE=$(( CASE_DONE + $(get_summary_value "${summary}" "done") ))
        CASE_FAILED=$(( CASE_FAILED + $(get_summary_value "${summary}" failed) ))
        CASE_WRONG=$(( CASE_WRONG + $(get_summary_value "${summary}" wrong) ))
        value="$(get_summary_value "${summary}" p50_ms)"
        if [[ "${value}" -gt "${CASE_P50}" ]]; then CASE_P50="${value}"; fi
        value="$(get_summary_value "${summary}" p99_ms)"
        if [[ "${value}" -gt "${CASE_P99}" ]]; then CASE_P99="${value}"; fi
    done
    total_submitted=$(( total_submitted + CASE_SUBMITTED ))
    total_done=$(( total_done + CASE_DONE ))
    total_failed=$(( total_failed + CASE_FAILED ))
    total_wrong=$(( total_wrong + CASE_WRONG ))
}

# one case: a broker with a strategy and workers, the clients and the three measured lines
run_case() {
    local strategy="$1"
    local worker_count="$2"
    local label="${strategy}-${worker_count}"
    start_stack "${strategy}" "${worker_count}" "${SKEW}" burn "" "" "${label}" || { problems+="the stack of ${label} did not start; "; stop_stack; return; }
    run_clients "${label}" "${JOBS_PER_CASE}" 0
    stop_stack
    local case_text="strategy=${strategy};workers=${worker_count};skew=${SKEW}"
    if [[ "${CAPACITY}" -ne 1 ]]; then
        case_text+=";capacity=${CAPACITY}"
    fi
    local throughput=0
    if [[ "${CASE_ELAPSED}" -gt 0 ]]; then
        throughput="$(awk -v done="${CASE_DONE}" -v ms="${CASE_ELAPSED}" 'BEGIN { printf "%.1f", done * 1000 / ms }')"
    fi
    echo "measured,jobq,${case_text},throughput,${throughput},jobs/s"
    echo "measured,jobq,${case_text},wait_p50,${CASE_P50},ms"
    echo "measured,jobq,${case_text},wait_p99,${CASE_P99},ms"
    if [[ "${CASE_DONE}" -ne "${CASE_SUBMITTED}" || "${CASE_FAILED}" -ne 0 || "${CASE_WRONG}" -ne 0 ]]; then
        problems+="${label}: ${CASE_DONE} of ${CASE_SUBMITTED} done, ${CASE_FAILED} failed, ${CASE_WRONG} wrong; "
    fi
}

# large results: the client streams a rendered result to a file, the resident memory of the client and the worker is the measure
run_large_result() {
    local text="${LARGE_RESULT}"
    local bytes="${text%[KMG]}"
    case "${text}" in
        *K) bytes=$(( bytes * 1024 )) ;;
        *M) bytes=$(( bytes * 1024 * 1024 )) ;;
        *G) bytes=$(( bytes * 1024 * 1024 * 1024 )) ;;
    esac
    local label="large"
    start_stack LEAST_RECENTLY_USED 1 1 render --result-size "${bytes}" "${label}" || { problems+="the stack of the large result did not start; "; stop_stack; return; }
    echo "payload" > "${WORK_DIRECTORY}/render-input.txt"
    "${CLIENT}" --brokers "${CLIENT_ENDPOINT}" --name "large" --seed $(( SEED * 100000 + 99999 )) --timeout 240000 \
        --output "${WORK_DIRECTORY}/render-output.bin" submit render "${WORK_DIRECTORY}/render-input.txt" \
        > "${WORK_DIRECTORY}/${label}-client.txt" 2>&1 &
    local client_pid=$!
    local client_peak=0 worker_peak=0 value
    local deadline=$((SECONDS + CASE_SECONDS))
    while kill -0 "${client_pid}" 2> /dev/null; do
        if [[ "${SECONDS}" -ge "${deadline}" ]]; then
            kill -9 "${client_pid}" 2> /dev/null || true
        fi
        value="$(get_memory "${client_pid}" VmHWM)"
        if [[ -n "${value}" ]]; then client_peak="${value}"; fi
        value="$(get_memory "${WORKER_PIDS[0]}" VmHWM)"
        if [[ -n "${value}" ]]; then worker_peak="${value}"; fi
        sleep 0.05
    done
    local client_status=0
    wait "${client_pid}" || client_status=$?
    stop_stack
    local written=0
    if [[ -f "${WORK_DIRECTORY}/render-output.bin" ]]; then
        written="$(stat -c %s "${WORK_DIRECTORY}/render-output.bin")"
    fi
    total_submitted=$(( total_submitted + 1 ))
    if [[ "${client_status}" == "0" && "${written}" == "${bytes}" ]]; then
        total_done=$(( total_done + 1 ))
    else
        total_failed=$(( total_failed + 1 ))
        problems+="the result of ${bytes} bytes arrived as ${written} bytes, exit code ${client_status}; "
    fi
    echo "measured,jobq,process=client,rss_peak,${client_peak},KiB"
    echo "measured,jobq,process=worker,rss_peak,${worker_peak},KiB"
}

# soak: one broker and workers for SOAK_SECONDS, batches of clients one after another, the memory of the broker and
# the workers is sampled after every batch and must stay within its band after the warm-up
run_soak() {
    local strategy="${STRATEGY}"
    if [[ "${strategy}" == "all" ]]; then
        strategy="LEAST_RECENTLY_USED"
    fi
    local worker_count="${WORKER_COUNTS%%,*}"
    start_stack "${strategy}" "${worker_count}" "${SKEW}" burn "" "" soak || { problems+="the stack of the soak did not start; "; stop_stack; return; }
    # the broker keeps the last 10000 finished jobs against duplicates, so its memory grows until that many are done
    # and is flat after it: the warm-up ends then or after half of the soak time
    local warmup_jobs=12000
    local warmup_seconds=$(( SOAK_SECONDS / 2 ))
    local started_second="${SECONDS}"
    local round=0
    local -a first_memory=() last_memory=()
    local -a names=(broker)
    mapfile -t -O 1 names < <(seq 1 "${worker_count}")
    local -a pids=("${BROKER_PID}" "${WORKER_PIDS[@]}")
    local peak_broker=0 value index
    while [[ $(( SECONDS - started_second )) -lt "${SOAK_SECONDS}" ]]; do
        round=$(( round + 1 ))
        run_clients soak "${JOBS_PER_CASE}" "${round}"
        if [[ "${CASE_DONE}" -ne "${CASE_SUBMITTED}" || "${CASE_FAILED}" -ne 0 || "${CASE_WRONG}" -ne 0 ]]; then
            problems+="soak round ${round}: ${CASE_DONE} of ${CASE_SUBMITTED} done, ${CASE_FAILED} failed, ${CASE_WRONG} wrong; "
            break
        fi

        # the memory of the round, the first value counts when the warm-up is over
        for index in "${!pids[@]}"; do
            value="$(get_memory "${pids[${index}]}" VmRSS)"
            [[ -n "${value}" ]] || continue
            if [[ -z "${first_memory[${index}]:-}" && ( "${total_done}" -ge "${warmup_jobs}" || $(( SECONDS - started_second )) -ge "${warmup_seconds}" ) ]]; then
                first_memory[index]="${value}"
            fi
            last_memory[index]="${value}"
        done
    done
    value="$(get_memory "${BROKER_PID}" VmHWM)"
    peak_broker="${value:-0}"
    stop_stack
    echo "measured,jobq,size=soak,rounds,${round},rounds"
    echo "measured,jobq,process=broker,rss_peak,${peak_broker},KiB"
    local memory_status="ok" memory_detail="no sample after the warm-up of ${warmup_jobs} jobs or ${warmup_seconds} s" allowed
    for index in "${!first_memory[@]}"; do
        allowed=$(( first_memory[index] * (100 + SOAK_BAND_PERCENT) / 100 ))
        if [[ "${index}" -eq 0 ]]; then memory_detail=""; else memory_detail+="; "; fi
        memory_detail+="${names[${index}]} ${first_memory[${index}]} KiB after the warm-up and ${last_memory[${index}]} KiB at the end of ${round} rounds, allowed ${allowed} KiB"
        if [[ "${last_memory[${index}]}" -gt "${allowed}" ]]; then
            memory_status="FAILED"
            break
        fi
    done
    echo "invariant,jobq,memory flat,${memory_status},${memory_detail}"
    if [[ "${memory_status}" != "ok" ]]; then
        problems+="the memory of ${names[${index}]} grew; "
    fi
}

# run the cases of the size
if [[ "${SIZE}" == "soak" ]]; then
    run_soak
else
    STRATEGIES=("${STRATEGY}")
    if [[ "${STRATEGY}" == "all" ]]; then
        STRATEGIES=(ROUND_ROBIN LEAST_RECENTLY_USED LEAST_LOADED POWER_OF_TWO_CHOICES STICKY_KEY)
    fi
    IFS=',' read -r -a WORKER_LIST <<< "${WORKER_COUNTS}"
    for strategy in "${STRATEGIES[@]}"; do
        for worker_count in "${WORKER_LIST[@]}"; do
            if [[ "${worker_count}" -lt 1 ]]; then
                continue
            fi
            run_case "${strategy}" "${worker_count}"
        done
    done
fi
if [[ -n "${LARGE_RESULT}" ]]; then
    run_large_result
fi

# every job of the run ended once with the right result
detail="${total_done} of ${total_submitted} jobs done, ${total_failed} failed, ${total_wrong} wrong"
if [[ -z "${problems}" && "${total_done}" -eq "${total_submitted}" && "${total_submitted}" -gt 0 ]]; then
    echo "invariant,jobq,jobs done,ok,${detail}"
    exit 0
fi
echo "invariant,jobq,jobs done,FAILED,${detail}; ${problems}"
exit 1
