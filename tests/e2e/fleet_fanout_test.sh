#!/bin/bash

#
# fleet_fanout_test.sh
#
# End-to-end load and chaos test of the fleet case study with real processes on 127.0.0.1.
#
# The script builds nothing, the build directory must hold the netcom_fleet programs.
# It runs two regional proxies (--node 1 and 2) that forward to a central one, the devices sharded over the regional
# proxies, the last value cache, the registry, a recorder per regional node, the dashboard in plain mode and the
# alerter on the lossless feed of the central proxy. It ramps the publish rate in steps and prints one ramp line per
# step, kills a regional proxy with SIGKILL and starts it again on the same ports, then replays both recordings.
# --relay PROFILE puts tools/hostile_relay.py on the regional-to-central link.
# The devices run until the ramp is over, the restarted proxy delivers again and no batch of the outage waits any more,
# then the script stops them: a ramp step starts one command process per device, and on a slow host these take longer
# than any fixed run time of the devices.
#
# The checks account for every batch and every sample by sequence numbers:
# the replayed recording equals the generated stream minus the gaps, the gaps equal the batches that the devices gave
# up and the proxies refused, and the alerter's gaps cover the drops of its queue in the central proxy. A killed proxy
# can not report what it held, so with --kill-proxy-at the rest of the gaps is printed as lost in the killed proxy and
# must stay within the queues of one node, without a kill (0) the gaps must equal the reported drops exactly. The
# resident memory of every program is sampled once per second by the script and must stay within the band RSS_BAND_MIB.
# Every check prints one line "invariant,fleet,NAME,ok|FAILED,DETAIL", the same lines as the .ps1 twin.
# Every case runs before the exit code is set, 0 means that every check passed.
#
# Every program binds tcp://127.0.0.1:* and the script reads the bound endpoints from its "Started <Class> on
# <endpoint>" lines, in the order in which the program prints them. The restarted proxy takes the endpoints of the
# killed one, so the devices and the recorder reconnect to it.
#
# usage: tests/e2e/fleet_fanout_test.sh [build directory] [--relay PROFILE] [--ramp START:END] [--kill-proxy-at S]
#        [--seed N] [--devices N]
#

set -euo pipefail

# settings with overridable defaults
SOURCE_DIRECTORY="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
readonly SOURCE_DIRECTORY
BUILD_DIRECTORY="${BUILD_DIRECTORY:-${SOURCE_DIRECTORY}/build}"
readonly TIMEOUT_SECONDS="${TIMEOUT_SECONDS:-300}"
readonly RSS_BAND_MIB="${RSS_BAND_MIB:-512}"
RELAY_PROFILE=""
RAMP="1000:10000"
KILL_PROXY_AT_SECONDS="10"
SEED="1"
DEVICE_COUNT="200"

# print the usage text
print_usage() {
    echo "usage: tests/e2e/fleet_fanout_test.sh [build directory] [--relay PROFILE] [--ramp START:END]"
    echo "       [--kill-proxy-at S] [--seed N] [--devices N]"
    echo "  build directory     CMake build directory with the netcom_fleet programs (default ${BUILD_DIRECTORY})"
    echo "  --relay PROFILE     hostile relay profile on the regional-to-central link (default none)"
    echo "  --ramp START:END    publish rate ramp in messages per second (default ${RAMP})"
    echo "  --kill-proxy-at S   seconds after the start at which a regional proxy is killed, 0 for none (default ${KILL_PROXY_AT_SECONDS})"
    echo "  --seed N            seed of the devices, the alerter and the relay (default ${SEED})"
    echo "  --devices N         simulated devices (default ${DEVICE_COUNT})"
    echo "  TIMEOUT_SECONDS     stops the whole run after that time (default ${TIMEOUT_SECONDS})"
    echo "  RSS_BAND_MIB        largest resident memory of a program in MiB (default ${RSS_BAND_MIB})"
}

# read the arguments
while [[ $# -gt 0 ]]; do
    case "$1" in
        --help) print_usage; exit 0 ;;
        --relay) RELAY_PROFILE="${2:?--relay needs a profile}"; shift 2 ;;
        --ramp) RAMP="${2:?--ramp needs START:END}"; shift 2 ;;
        --kill-proxy-at) KILL_PROXY_AT_SECONDS="${2:?--kill-proxy-at needs seconds}"; shift 2 ;;
        --seed) SEED="${2:?--seed needs a number}"; shift 2 ;;
        --devices) DEVICE_COUNT="${2:?--devices needs a number}"; shift 2 ;;
        -*) echo "unexpected argument: $1" >&2; print_usage >&2; exit 64 ;;
        *) BUILD_DIRECTORY="$1"; shift ;;
    esac
done
readonly RELAY_PROFILE RAMP KILL_PROXY_AT_SECONDS SEED DEVICE_COUNT

# the ramp is two rates and the other numbers are whole numbers, a fleet has a device on every site
readonly SENSOR_COUNT=4
readonly SITE_COUNT=4
if [[ ! "${RAMP}" =~ ^[0-9]+:[0-9]+$ || ! "${KILL_PROXY_AT_SECONDS}" =~ ^[0-9]+$ || ! "${SEED}" =~ ^[0-9]+$ \
      || ! "${DEVICE_COUNT}" =~ ^[0-9]+$ || ! "${RSS_BAND_MIB}" =~ ^[0-9]+$ || "${DEVICE_COUNT}" -lt "${SITE_COUNT}" ]]; then
    echo "the ramp is START:END, the other values are whole numbers and there are at least ${SITE_COUNT} devices" >&2
    print_usage >&2
    exit 64
fi
readonly RAMP_START="${RAMP%%:*}"
readonly RAMP_END="${RAMP##*:}"

BUILD_DIRECTORY="$(cd "${BUILD_DIRECTORY}" && pwd)"
readonly BUILD_DIRECTORY
readonly DEVICES="${BUILD_DIRECTORY}/netcom_fleet_devices"
readonly PROXY="${BUILD_DIRECTORY}/netcom_fleet_proxy"
readonly CACHE="${BUILD_DIRECTORY}/netcom_fleet_cache"
readonly RECORDER="${BUILD_DIRECTORY}/netcom_fleet_recorder"
readonly DASHBOARD="${BUILD_DIRECTORY}/netcom_fleet_dashboard"
readonly ALERTER="${BUILD_DIRECTORY}/netcom_fleet_alerter"
readonly CLI="${BUILD_DIRECTORY}/netcom_cli"
readonly RELAY="${SOURCE_DIRECTORY}/tools/hostile_relay.py"
for program in "${DEVICES}" "${PROXY}" "${CACHE}" "${RECORDER}" "${DASHBOARD}" "${ALERTER}" "${CLI}"; do
    if [[ ! -x "${program}" ]]; then
        echo "${program} is not built" >&2
        exit 1
    fi
done
WORK_DIRECTORY="$(mktemp -d)"
readonly WORK_DIRECTORY
readonly RAMP_STEP_COUNT=4
readonly COMMAND_JOBS=8
readonly RESTART_DELAY_SECONDS=3
readonly DRAIN_SECONDS=30

# a refused batch waits at most the longest retry delay (4 s), and a device sends its next one a batch period (1 s) later
readonly BACKLOG_SECONDS=5
readonly WILDCARD="tcp://127.0.0.1:*"
readonly STARTED_PATTERN='tcp://127\.0\.0\.1:[0-9]+$'

# a killed node holds at most the queues of its durable PULL and PUSH and one batch in hand
readonly NODE_DURABLE_QUEUE=2001

# the run is at least four ramp steps, and twice the time to the kill so that the proxy is back for a while
RUN_SECONDS=$((KILL_PROXY_AT_SECONDS * 2 + RESTART_DELAY_SECONDS))
if [[ "${RUN_SECONDS}" -lt 20 ]]; then
    RUN_SECONDS=20
fi
readonly RUN_SECONDS
failed_count=0
SECONDS=0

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

# the whole run must end in time, a watchdog stops the script, the trap stops the programs
( sleep "${TIMEOUT_SECONDS}" > /dev/null 2>&1; echo "fleet_fanout_test: timeout after ${TIMEOUT_SECONDS} s" >&2; kill -TERM $$ ) &
watchdog_job=$!
readonly watchdog_job

# report an invariant as the line that the twin prints too
invariant() {
    local name="$1"
    local passed="$2"
    local detail="$3"
    if [[ "${passed}" == "yes" ]]; then
        echo "invariant,fleet,${name},ok,${detail}"
    else
        echo "invariant,fleet,${name},FAILED,${detail}"
        failed_count=$((failed_count + 1))
    fi
}

# start a program in the background with its output in files of the work directory, expose its pid in LAST_PID
start_program() {
    local name="$1"
    shift
    "$@" > "${WORK_DIRECTORY}/${name}.out" 2> "${WORK_DIRECTORY}/${name}.err" &
    LAST_PID=$!
}

# wait until the output of a program holds the given number of Started lines of a class, then print the endpoint of
# the last of them, fail when the program ends or the lines do not come within 20 s
started_endpoint() {
    local name="$1"
    local class="$2"
    local number="$3"
    local pid="$4"
    local file="${WORK_DIRECTORY}/${name}.out"
    local lines
    for _ in $(seq 1 200); do
        lines="$(grep -E "^Started ${class} on ${STARTED_PATTERN}" "${file}" 2>/dev/null || true)"
        if [[ -n "${lines}" && "$(echo "${lines}" | wc -l)" -ge "${number}" ]]; then
            echo "${lines}" | sed -n "${number}p" | sed -E 's/^Started [A-Za-z]+ on //'
            return 0
        fi
        if ! kill -0 "${pid}" 2>/dev/null; then
            break
        fi
        sleep 0.1
    done
    echo "${name} did not print Started ${class} line ${number}:" >&2
    cat "${WORK_DIRECTORY}/${name}.err" >&2 || true
    return 1
}

# get one statistic of a program through its control endpoint, 0 when the program does not answer
statistic() {
    local endpoint="$1"
    local key="$2"
    local value
    value="$(timeout 10 "${CLI}" control "${endpoint}" statistics --timeout 1000 2>/dev/null \
        | awk -v key="${key}" '$1 == key { print $NF; exit }')" || true
    echo "${value:-0}"
}

# get the value of a "name: value" line of an output file, 0 without one
field() {
    local file="$1"
    local name="$2"
    local value
    value="$(sed -n -E "s/^${name}: ([0-9]+)\$/\\1/p" "${file}" | tail -n 1)" || true
    echo "${value:-0}"
}

# stop a program through its control endpoint, then by SIGTERM, and wait for it
stop_program() {
    local endpoint="$1"
    local pid="$2"
    if ! timeout 10 "${CLI}" control "${endpoint}" stop --timeout 1000 > /dev/null 2>&1; then
        kill "${pid}" 2>/dev/null || true
    fi
    wait "${pid}" 2>/dev/null || true
}

# the resident memory of every program in MiB, sampled by the script
declare -A peak_rss
sample_memory() {
    local name
    local pid
    local rss
    for name in "${!program_pids[@]}"; do
        pid="${program_pids[${name}]}"
        rss="$(awk '/^VmRSS:/ { print int($2 / 1024) }' "/proc/${pid}/status" 2>/dev/null || true)"
        if [[ -n "${rss}" && "${rss}" -gt "${peak_rss[${name}]:-0}" ]]; then
            peak_rss[${name}]="${rss}"
        fi
    done
}
declare -A program_pids

# start a proxy of a regional node, on wildcard ports or on the endpoints of the node that it replaces
# expose its pid in LAST_PID, its control endpoint in LAST_CONTROL and its endpoints in LAST_INGEST, LAST_INPUT and
# LAST_OUTPUT
start_regional() {
    local name="$1"
    local node="$2"
    local ingest="$3"
    local input="$4"
    local output="$5"
    start_program "${name}" "${PROXY}" --mode metrics --node "${node}" --ingest "${ingest}" --public "${WILDCARD}" \
        --alerter "" --durable-input "${input}" --durable-output "${output}" --upstream "${upstream}" \
        --interval 3600 --control "${WILDCARD}"
    local pid=${LAST_PID}
    LAST_CONTROL="$(started_endpoint "${name}" ControlServer 1 "${pid}")" || return 1
    LAST_INGEST="$(started_endpoint "${name}" IngestProxy 1 "${pid}")" || return 1
    LAST_INPUT="$(started_endpoint "${name}" DurableIngest 1 "${pid}")" || return 1
    LAST_OUTPUT="$(started_endpoint "${name}" DurableIngest 2 "${pid}")" || return 1
    LAST_PID=${pid}
}

# the central proxy with the lossless alerter feed and no durable path
start_program central "${PROXY}" --mode metrics --ingest "${WILDCARD}" --public "${WILDCARD}" \
    --alerter "${WILDCARD}" --durable-input "" --interval 3600 --control "${WILDCARD}"
central_pid=${LAST_PID}
central_control="$(started_endpoint central ControlServer 1 "${central_pid}")" || exit 1
central_ingest="$(started_endpoint central IngestProxy 1 "${central_pid}")" || exit 1
central_public="$(started_endpoint central IngestProxy 2 "${central_pid}")" || exit 1
central_alerter="$(started_endpoint central IngestProxy 3 "${central_pid}")" || exit 1
program_pids[central]=${central_pid}

# the regional proxies forward to the central one, through the hostile relay when it is asked for
upstream="${central_ingest}"
relay_pid=""
if [[ -n "${RELAY_PROFILE}" ]]; then
    start_program relay python3 -u "${RELAY}" --target "${central_ingest#tcp://}" --listen "127.0.0.1:0" \
        --profile "${RELAY_PROFILE}" --seed "${SEED}" --log "${WORK_DIRECTORY}/relay.log"
    relay_pid=${LAST_PID}
    upstream="$(started_endpoint relay HostileRelay 1 "${relay_pid}")" || exit 1
fi
declare -a regional_pid regional_control regional_ingest regional_input regional_output
for node in 1 2; do
    start_regional "regional${node}" "${node}" "${WILDCARD}" "${WILDCARD}" "${WILDCARD}" || exit 1
    regional_pid[node]=${LAST_PID}
    regional_control[node]="${LAST_CONTROL}"
    regional_ingest[node]="${LAST_INGEST}"
    regional_input[node]="${LAST_INPUT}"
    regional_output[node]="${LAST_OUTPUT}"
    program_pids[regional${node}]=${LAST_PID}
done

# the last value cache of the central public feed and the registry
start_program cache "${CACHE}" --mode lvc --upstream "${central_public}" --downstream "${WILDCARD}" \
    --control "${WILDCARD}"
cache_pid=${LAST_PID}
cache_control="$(started_endpoint cache ControlServer 1 "${cache_pid}")" || exit 1
cache_downstream="$(started_endpoint cache LastValueCache 1 "${cache_pid}")" || exit 1
program_pids[cache]=${cache_pid}
start_program registry "${CACHE}" --mode registry --snapshot "${WILDCARD}" --updates "${WILDCARD}" \
    --presence "${WILDCARD}" --control "${WILDCARD}"
registry_pid=${LAST_PID}
registry_control="$(started_endpoint registry ControlServer 1 "${registry_pid}")" || exit 1
registry_snapshot="$(started_endpoint registry DeviceRegistry 1 "${registry_pid}")" || exit 1
registry_updates="$(started_endpoint registry DeviceRegistry 2 "${registry_pid}")" || exit 1
registry_presence="$(started_endpoint registry DeviceRegistry 3 "${registry_pid}")" || exit 1
program_pids[registry]=${registry_pid}

# a recorder per regional node, the script creates the directory of each, the recorder never creates one
declare -a recorder_pid recorder_control
for node in 1 2; do
    mkdir -p "${WORK_DIRECTORY}/recording${node}"
    start_program "recorder${node}" "${RECORDER}" record --directory "${WORK_DIRECTORY}/recording${node}" \
        --rotate 1M --source "${regional_output[node]}" --name "recorder${node}" --control "${WILDCARD}"
    recorder_pid[node]=${LAST_PID}
    recorder_control[node]="$(started_endpoint "recorder${node}" ControlServer 1 "${LAST_PID}")" || exit 1
    program_pids[recorder${node}]=${LAST_PID}
done

# the dashboard in plain mode on the cache and the alerter on the lossless feed
start_program dashboard "${DASHBOARD}" --plain --values "${cache_downstream}" --snapshot "${registry_snapshot}" \
    --updates "${registry_updates}" --seed "${SEED}"
dashboard_pid=${LAST_PID}
program_pids[dashboard]=${dashboard_pid}
start_program alerter "${ALERTER}" --rules "${SOURCE_DIRECTORY}/apps/fleet/rules.txt" --feed "${central_alerter}" \
    --seed "${SEED}" --control "${WILDCARD}"
alerter_pid=${LAST_PID}
alerter_control="$(started_endpoint alerter ControlServer 1 "${alerter_pid}")" || exit 1
program_pids[alerter]=${alerter_pid}

# the rate of every sensor at a ramp step, at least one sample per second
ramp_rate() {
    local step="$1"
    local messages=$((RAMP_START + (RAMP_END - RAMP_START) * step / (RAMP_STEP_COUNT - 1)))
    local rate=$((messages / (DEVICE_COUNT * SENSOR_COUNT)))
    echo $((rate < 1 ? 1 : rate))
}

# the devices are sharded over both regional proxies, on the live and on the durable path
# a device in a dropout answers no rate command, so the ramp runs without dropouts
start_program devices "${DEVICES}" --devices "${DEVICE_COUNT}" --sensors "${SENSOR_COUNT}" --sites "${SITE_COUNT}" \
    --rate "$(ramp_rate 0)" --seed "${SEED}" --dropout-chance 0 --live "${regional_ingest[1]},${regional_ingest[2]}" --bind "" \
    --durable "${regional_input[1]},${regional_input[2]}" --layout row --presence "${registry_presence}" \
    --command "${WILDCARD}" --rollout "" --announce "" --control "${WILDCARD}"
devices_pid=${LAST_PID}
devices_control="$(started_endpoint devices ControlServer 1 "${devices_pid}")" || exit 1
devices_command="$(started_endpoint devices DeviceFleet 1 "${devices_pid}")" || exit 1
program_pids[devices]=${devices_pid}

# set the rate of every device with the control command of the devices, eight commands at a time
# the sites share the devices evenly, a name beyond the devices of a site is refused at once
set_rate() {
    local rate="$1"
    local site
    local number
    local site_devices=$(((DEVICE_COUNT + SITE_COUNT - 1) / SITE_COUNT))
    for site in $(seq 1 "${SITE_COUNT}"); do
        for number in $(seq 1 "${site_devices}"); do
            printf 'site%d.dev%04d\n' "${site}" "${number}"
        done
    done | xargs -P "${COMMAND_JOBS}" -I DEVICE timeout 10 "${DEVICES}" --command "${devices_command}" control DEVICE \
        rate "${rate}" > /dev/null 2>&1 || true
}

# print a ramp line: the offered rate and what the central proxy took and the alerter feed dropped since the last one
last_ramp_second=0
last_central_ingest=0
last_alerter_dropped=0
print_ramp_line() {
    local step="$1"
    local offered="$2"
    local ingest
    local dropped
    local elapsed=$((SECONDS - last_ramp_second))
    ingest="$(statistic "${central_control}" ingest_messages)"
    dropped="$(statistic "${central_control}" alerter_dropped)"
    echo "ramp,fleet,${step},offered=${offered},delivered=$(((ingest - last_central_ingest) / (elapsed < 1 ? 1 : elapsed))),alerter_dropped=$((dropped - last_alerter_dropped))"
    last_ramp_second=${SECONDS}
    last_central_ingest=${ingest}
    last_alerter_dropped=${dropped}
}

# check that the kill case is over: the restarted proxy delivers again or had its time to do so, and the given up
# batches stood still for the time of the backlog, so that a later batch of its device shows every gap in the recording
kill_case_over() {
    local given_up
    if [[ "${KILL_PROXY_AT_SECONDS}" == "0" || "${restarted}" == "failed" ]]; then
        return 0
    fi
    if [[ "${restarted}" == "no" ]]; then
        return 1
    fi
    if [[ "${first_check_second}" -eq 0 ]]; then
        first_check_second=${SECONDS}
    fi
    given_up="$(statistic "${devices_control}" given_up)"
    if [[ "${given_up}" != "${last_given_up}" ]]; then
        last_given_up="${given_up}"
        given_up_second=${SECONDS}
    fi
    [[ "${SECONDS}" -ge $((first_check_second + DRAIN_SECONDS)) ]] \
        || [[ $((SECONDS - given_up_second)) -gt "${BACKLOG_SECONDS}" \
              && "$(statistic "${recorder_control[2]}" records)" -gt "${records_at_restart}" \
              && "$(statistic "${alerter_control}" samples)" -gt "${alerter_samples_at_restart}" ]]
}

# ramp the rate in steps, kill a regional proxy at the given second and start it again on the same endpoints
step=1
killed="no"
restarted="no"
kill_second=0
first_check_second=0
last_given_up=-1
given_up_second=0
killed_reported=0
killed_given_up=0
killed_forged=0
alerter_samples_at_restart=0
records_at_restart=0
while kill -0 "${devices_pid}" 2>/dev/null; do
    sample_memory
    if [[ "${step}" -lt "${RAMP_STEP_COUNT}" && "${SECONDS}" -ge $((RUN_SECONDS * step / RAMP_STEP_COUNT)) ]]; then
        print_ramp_line "$((step - 1))" "$((RAMP_START + (RAMP_END - RAMP_START) * (step - 1) / (RAMP_STEP_COUNT - 1)))"
        set_rate "$(ramp_rate "${step}")"
        step=$((step + 1))
    fi
    if [[ "${KILL_PROXY_AT_SECONDS}" -gt 0 && "${killed}" == "no" && "${SECONDS}" -ge "${KILL_PROXY_AT_SECONDS}" ]]; then
        killed_forged=$(($(statistic "${regional_control[2]}" durable_forged) \
            + $(statistic "${regional_control[2]}" durable_malformed)))
        killed_given_up="$(statistic "${devices_control}" given_up)"
        kill -9 "${regional_pid[2]}" 2>/dev/null || true
        wait "${regional_pid[2]}" 2>/dev/null || true
        unset 'program_pids[regional2]'
        killed="yes"
        kill_second=${SECONDS}
    fi
    if [[ "${killed}" == "yes" && "${restarted}" == "no" && "${SECONDS}" -ge $((kill_second + RESTART_DELAY_SECONDS)) ]]; then
        if start_regional regional2b 2 "${regional_ingest[2]}" "${regional_input[2]}" "${regional_output[2]}"; then
            restarted="yes"
            regional_pid[2]=${LAST_PID}
            regional_control[2]="${LAST_CONTROL}"
            program_pids[regional2b]=${LAST_PID}
            alerter_samples_at_restart="$(statistic "${alerter_control}" samples)"
            records_at_restart="$(statistic "${recorder_control[2]}" records)"
        else
            restarted="failed"
        fi
    fi
    if [[ "${step}" -eq "${RAMP_STEP_COUNT}" && "${SECONDS}" -ge "${RUN_SECONDS}" ]] && kill_case_over; then
        break
    fi
    sleep 1
done
print_ramp_line "$((step - 1))" "${RAMP_END}"
stop_program "${devices_control}" "${devices_pid}"
unset 'program_pids[devices]'
killed_reported=$((killed_forged))

# the recorders and the alerter drain until their counters stand still for three checks, within the bound
wait_for_quiet() {
    local endpoint="$1"
    local key="$2"
    local previous=-1
    local quiet=0
    local current
    for _ in $(seq 1 $((DRAIN_SECONDS * 2))); do
        current="$(statistic "${endpoint}" "${key}")"
        if [[ "${current}" == "${previous}" ]]; then
            quiet=$((quiet + 1))
        else
            quiet=0
        fi
        previous="${current}"
        if [[ "${quiet}" -ge 3 ]]; then
            return 0
        fi
        sleep 0.5
    done
}
for node in 1 2; do
    wait_for_quiet "${recorder_control[node]}" received
done
wait_for_quiet "${alerter_control}" samples
sample_memory

# read the counters of the proxies before they stop, a killed instance reported until its kill
proxy_reported=${killed_reported}
for node in 1 2; do
    proxy_reported=$((proxy_reported + $(statistic "${regional_control[node]}" durable_forged) \
        + $(statistic "${regional_control[node]}" durable_malformed)))
done
alerter_proxy_dropped="$(statistic "${central_control}" alerter_dropped)"
records_at_end="$(statistic "${recorder_control[2]}" records)"
recorder_failed=$(($(statistic "${recorder_control[1]}" failed) + $(statistic "${recorder_control[2]}" failed)))

# stop the programs, the recorders, the alerter and the devices print their final lines
for node in 1 2; do
    stop_program "${recorder_control[node]}" "${recorder_pid[node]}"
done
stop_program "${alerter_control}" "${alerter_pid}"
kill "${dashboard_pid}" 2>/dev/null || true
wait "${dashboard_pid}" 2>/dev/null || true
stop_program "${registry_control}" "${registry_pid}"
stop_program "${cache_control}" "${cache_pid}"
for node in 1 2; do
    stop_program "${regional_control[node]}" "${regional_pid[node]}"
done
stop_program "${central_control}" "${central_pid}"
if [[ -n "${relay_pid}" ]]; then
    kill "${relay_pid}" 2>/dev/null || true
    wait "${relay_pid}" 2>/dev/null || true
fi

# replay both recordings as fast as they read
declare -a replay_exit_code
for node in 1 2; do
    replay_exit=0
    timeout 120 "${RECORDER}" replay --directory "${WORK_DIRECTORY}/recording${node}" --speed 0 \
        > "${WORK_DIRECTORY}/replay${node}.out" 2> "${WORK_DIRECTORY}/replay${node}.err" || replay_exit=$?
    replay_exit_code[node]="${replay_exit}"
done
sum_field() {
    echo $(($(field "${WORK_DIRECTORY}/replay1.out" "$1") + $(field "${WORK_DIRECTORY}/replay2.out" "$1")))
}
replayed_batches="$(sum_field batches)"
batch_gaps="$(sum_field "batch gaps")"
repeated="$(sum_field "repeated batches")"
undecoded="$(sum_field "undecoded records")"
skipped_bytes="$(sum_field "skipped bytes")"
devices_taken="$(field "${WORK_DIRECTORY}/devices.out" batches)"
devices_given_up="$(field "${WORK_DIRECTORY}/devices.out" "given up")"
generated_batches=$((devices_taken + devices_given_up))
alerter_samples="$(field "${WORK_DIRECTORY}/alerter.out" samples)"
alerter_gaps="$(field "${WORK_DIRECTORY}/alerter.out" gaps)"

# the invariant lines, the same as the twin prints
passed="no"
if [[ "${replay_exit_code[1]}" == "0" && "${replay_exit_code[2]}" == "0" && "${replayed_batches}" -gt 0 \
      && "${undecoded}" == "0" && "${skipped_bytes}" == "0" && "${repeated}" == "0" && "${recorder_failed}" == "0" ]]; then
    passed="yes"
fi
invariant "recording replays" "${passed}" \
    "batches=${replayed_batches} undecoded=${undecoded} skipped_bytes=${skipped_bytes} repeated=${repeated} failed=${recorder_failed}"

passed="no"
if [[ "${generated_batches}" -gt 0 && "$((replayed_batches + batch_gaps))" == "${generated_batches}" ]]; then
    passed="yes"
fi
invariant "recording equals generated minus gaps" "${passed}" \
    "generated=${generated_batches} replayed=${replayed_batches} gaps=${batch_gaps}"

reported_drops=$((devices_given_up + proxy_reported))
killed_lost=$((batch_gaps - reported_drops))
passed="no"
if [[ "${killed}" == "no" && "${killed_lost}" == "0" ]] \
   || [[ "${killed}" == "yes" && "${killed_lost}" -ge 0 && "${killed_lost}" -le "${NODE_DURABLE_QUEUE}" ]]; then
    passed="yes"
fi
invariant "gaps equal reported drops" "${passed}" \
    "gaps=${batch_gaps} given_up=${devices_given_up} proxy_dropped=${proxy_reported} lost_in_killed_proxy=${killed_lost}"

alerter_lost=$((alerter_gaps - alerter_proxy_dropped))
passed="no"
if [[ "${alerter_samples}" -gt 0 && ( ( "${killed}" == "no" && -z "${RELAY_PROFILE}" && "${alerter_lost}" == "0" ) \
      || ( ( "${killed}" == "yes" || -n "${RELAY_PROFILE}" ) && "${alerter_lost}" -ge 0 ) ) ]]; then
    passed="yes"
fi
invariant "alerter gaps within reported drops and upstream loss" "${passed}" \
    "samples=${alerter_samples} gaps=${alerter_gaps} proxy_dropped=${alerter_proxy_dropped} lost_upstream=${alerter_lost}"

passed="no"
alerter_samples_at_end="${alerter_samples}"
if [[ "${KILL_PROXY_AT_SECONDS}" == "0" ]] \
   || [[ "${killed}" == "yes" && "${restarted}" == "yes" && "${records_at_end}" -gt "${records_at_restart}" \
         && "${alerter_samples_at_end}" -gt "${alerter_samples_at_restart}" ]]; then
    passed="yes"
fi
invariant "killed proxy restarted and delivered again" "${passed}" \
    "killed=${killed} restarted=${restarted} records_at_restart=${records_at_restart} records_at_end=${records_at_end} given_up_at_kill=${killed_given_up}"

passed="no"
if grep -q -E '[0-9]' "${WORK_DIRECTORY}/dashboard.out" 2>/dev/null; then
    passed="yes"
fi
invariant "dashboard printed its summary" "${passed}" "lines=$(wc -l < "${WORK_DIRECTORY}/dashboard.out")"

passed="yes"
memory_detail=""
for name in $(printf '%s\n' "${!peak_rss[@]}" | sort); do
    memory_detail="${memory_detail}${memory_detail:+ }${name}=${peak_rss[${name}]}"
    if [[ "${peak_rss[${name}]}" -gt "${RSS_BAND_MIB}" ]]; then
        passed="no"
    fi
done
invariant "resident memory within band" "${passed}" "band_mib=${RSS_BAND_MIB} ${memory_detail}"

# the watchdog is not needed any more
kill "${watchdog_job}" 2>/dev/null || true
if [[ "${failed_count}" -gt 0 ]]; then
    echo "${failed_count} invariants failed, the outputs:" >&2
    tail -n 5 "${WORK_DIRECTORY}"/*.err >&2 || true
    exit 1
fi
exit 0
