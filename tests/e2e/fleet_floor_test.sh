#!/bin/bash

#
# fleet_floor_test.sh
#
# End-to-end test of the plant floor of the fleet, with real processes on 127.0.0.1 (L117).
#
# The script builds nothing, the build directory must be a PGM test build that holds netcom_fleet_floor
# (tools/run_pgm_test.sh --build-dir build-pgm); another build skips the script with exit 0.
# It runs the central proxy, the simulated devices on two sites, netcom_fleet_floor --relay of the public prefix site1.
# under a new floor key on epgm://127.0.0.1;239.192.20.5:5548, and a forger: a second relay of every site under
# another key on the same group. For 1, 10 and 50 panels, up to --panels, one process of that many panels reads the
# floor for a phase, then one process of that many panels reads the public XPUB of the proxy over TCP for a phase.
# Between the start and the end of every phase the script sums the bytes that the proxy sent on its public port
# (bytes_acked of ss): over epgm they stay those of the two relays, over TCP they grow with the panels.
# Then the relay runs as an allow-listed CURVE consumer of a second proxy with keys: its line of the allow-list names
# site1. only, so the proxy refuses the prefix site2. that the relay asks for and the panel shows site1. alone.
# A loopback interface carries epgm without the multicast lab, OpenPGM loops its packets back on lo.
# Every check prints one line "invariant,fleet_floor,NAME,ok|FAILED,DETAIL", every phase one line
# "measured,fleet_floor,TRANSPORT,PANELS,PROXY_BYTES_PER_SECOND", a CSV of the bytes per panel.
# Every case runs before the exit code is set, 0 means that every check passed.
#
# Every TCP program binds a wildcard port and the script reads the bound endpoints from its "Started <Class> on
# <endpoint>" lines, in the order in which the program prints them.
#
# usage: tests/e2e/fleet_floor_test.sh [build directory] [--panels N] [--seconds S] [--seed N]
#

set -euo pipefail

# settings with overridable defaults
SOURCE_DIRECTORY="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
readonly SOURCE_DIRECTORY
BUILD_DIRECTORY="${BUILD_DIRECTORY:-${SOURCE_DIRECTORY}/build-pgm}"
readonly TIMEOUT_SECONDS="${TIMEOUT_SECONDS:-300}"
readonly DEFAULT_PANEL_COUNT=10
readonly DEFAULT_RUN_SECONDS=12
readonly DEFAULT_SEED=1
PANEL_COUNT="${DEFAULT_PANEL_COUNT}"
RUN_SECONDS="${DEFAULT_RUN_SECONDS}"
SEED="${DEFAULT_SEED}"

# print the usage text
print_usage() {
    echo "usage: tests/e2e/fleet_floor_test.sh [build directory] [--panels N] [--seconds S] [--seed N]"
    echo "  build directory  PGM test build directory with netcom_fleet_floor (default ${BUILD_DIRECTORY})"
    echo "  --panels N       most panels of a phase, 1 to 100, phases of 1, 10 and 50 below it (default ${DEFAULT_PANEL_COUNT})"
    echo "  --seconds S      seconds of all phases together, at least 8 (default ${DEFAULT_RUN_SECONDS})"
    echo "  --seed N         seed of the devices (default ${DEFAULT_SEED})"
    echo "  TIMEOUT_SECONDS  stops the whole run after that time (default ${TIMEOUT_SECONDS})"
}

# read the arguments
while [[ $# -gt 0 ]]; do
    case "$1" in
        --help) print_usage; exit 0 ;;
        --panels) PANEL_COUNT="${2:?--panels needs a number}"; shift 2 ;;
        --seconds) RUN_SECONDS="${2:?--seconds needs a number}"; shift 2 ;;
        --seed) SEED="${2:?--seed needs a number}"; shift 2 ;;
        -*) echo "unexpected argument: $1" >&2; print_usage >&2; exit 64 ;;
        *) BUILD_DIRECTORY="$1"; shift ;;
    esac
done
readonly PANEL_COUNT RUN_SECONDS SEED

# the numbers are whole numbers, a phase needs a few seconds of samples
readonly MAXIMUM_PANEL_COUNT=100
readonly MINIMUM_SECONDS=8
if [[ ! "${PANEL_COUNT}" =~ ^[0-9]+$ || ! "${RUN_SECONDS}" =~ ^[0-9]+$ || ! "${SEED}" =~ ^[0-9]+$ \
      || "${PANEL_COUNT}" -lt 1 || "${PANEL_COUNT}" -gt "${MAXIMUM_PANEL_COUNT}" \
      || "${RUN_SECONDS}" -lt "${MINIMUM_SECONDS}" ]]; then
    echo "the values are whole numbers, 1 to ${MAXIMUM_PANEL_COUNT} panels and at least ${MINIMUM_SECONDS} seconds" >&2
    print_usage >&2
    exit 64
fi

BUILD_DIRECTORY="$(cd "${BUILD_DIRECTORY}" && pwd)"
readonly BUILD_DIRECTORY
readonly DEVICES="${BUILD_DIRECTORY}/netcom_fleet_devices"
readonly PROXY="${BUILD_DIRECTORY}/netcom_fleet_proxy"
readonly FLOOR="${BUILD_DIRECTORY}/netcom_fleet_floor"
readonly ADMIN="${BUILD_DIRECTORY}/netcom_fleet_admin"
readonly CLI="${BUILD_DIRECTORY}/netcom_cli"
for program in "${DEVICES}" "${PROXY}" "${ADMIN}" "${CLI}"; do
    if [[ ! -x "${program}" ]]; then
        echo "${program} is not built" >&2
        exit 1
    fi
done

# a build without OpenPGM has no netcom_fleet_floor, the smoke of every script passes it by
if [[ ! -x "${FLOOR}" ]]; then
    echo "skipped  netcom_fleet_floor: ${BUILD_DIRECTORY} is no PGM test build"
    exit 0
fi
if ! command -v ss > /dev/null; then
    echo "ss of iproute2 is not installed, the script reads the bytes of the proxy with it" >&2
    exit 1
fi
WORK_DIRECTORY="$(mktemp -d)"
readonly WORK_DIRECTORY
readonly WILDCARD="tcp://127.0.0.1:*"
readonly TCP_PATTERN='tcp://127\.0\.0\.1:[0-9]+$'
readonly FLOOR_ENDPOINT="epgm://127.0.0.1;239.192.20.5:5548"
readonly PUBLIC_PREFIX="site1."
readonly DEVICE_COUNT=20
readonly SENSOR_COUNT=2
readonly SITE_COUNT=2
readonly FLOOR_KEY="${WORK_DIRECTORY}/floor.key"
readonly FORGER_KEY="${WORK_DIRECTORY}/forger.key"
readonly KEY_DIRECTORY="${WORK_DIRECTORY}/keys"
readonly ALLOW_LIST="${KEY_DIRECTORY}/allow-list.txt"
readonly SECURE_DEVICE_COUNT=4
failed_count=0

# the panel counts of the phases: 1, 10 and 50 below the most panels, then the most panels
panel_counts=()
for count in 1 10 50; do
    if [[ "${count}" -lt "${PANEL_COUNT}" ]]; then
        panel_counts+=("${count}")
    fi
done
panel_counts+=("${PANEL_COUNT}")
readonly PHASE_SECONDS=$(( RUN_SECONDS / (2 * ${#panel_counts[@]}) > 2 ? RUN_SECONDS / (2 * ${#panel_counts[@]}) : 2 ))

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
( sleep "${TIMEOUT_SECONDS}" > /dev/null 2>&1; echo "fleet_floor_test: timeout after ${TIMEOUT_SECONDS} s" >&2; kill -TERM $$ ) &

# report an invariant
invariant() {
    local name="$1"
    local passed="$2"
    local detail="$3"
    if [[ "${passed}" == "yes" ]]; then
        echo "invariant,fleet_floor,${name},ok,${detail}"
    else
        echo "invariant,fleet_floor,${name},FAILED,${detail}"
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
    local pattern="$5"
    local file="${WORK_DIRECTORY}/${name}.out"
    local lines
    for _ in $(seq 1 200); do
        lines="$(grep -E "^Started ${class} on ${pattern}" "${file}" 2>/dev/null || true)"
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

# keep the statistics of a program in a file of the work directory, empty when the program does not answer;
# the programs set their counters between two polls of 100 ms, so the request waits for two polls
read_statistics() {
    local endpoint="$1"
    local name="$2"
    sleep 0.2
    timeout 10 "${CLI}" control "${endpoint}" statistics --timeout 1000 > "${WORK_DIRECTORY}/${name}.statistics" \
        2>/dev/null || true
}

# get one statistic of the kept statistics, 0 when it is missing
statistic() {
    local name="$1"
    local key="$2"
    local value
    value="$(awk -v key="${key}" '$1 == key { print $NF; exit }' "${WORK_DIRECTORY}/${name}.statistics")"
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

# print the bytes that the proxy sent and its peers acknowledged on the open connections of its public port
proxy_bytes() {
    ss -tinH state established "( sport = :${proxy_public##*:} )" \
        | grep -o -E 'bytes_acked:[0-9]+' | awk -F: '{ sum += $2 } END { print sum + 0 }'
}

# run one phase: a process of that many panels of the floor or of the proxy over TCP, keep its statistics and print
# the bytes per second of the proxy in the phase
run_phase() {
    local transport="$1"
    local count="$2"
    local name="${transport}${count}"
    local arguments=(--panel --panels "${count}" --control "${WILDCARD}")
    if [[ "${transport}" == "epgm" ]]; then
        arguments+=(--floor "${FLOOR_ENDPOINT}" --floor-key "${FLOOR_KEY}")
    else
        arguments+=(--tcp --upstream "${proxy_public}" --prefix "${PUBLIC_PREFIX}")
    fi
    local before_bytes before_time after_bytes after_time panels_pid panels_control
    before_bytes="$(proxy_bytes)"
    before_time="$(date +%s.%N)"
    start_program "${name}" "${FLOOR}" "${arguments[@]}"
    panels_pid=${LAST_PID}
    panels_control="$(started_endpoint "${name}" ControlServer 1 "${panels_pid}" "${TCP_PATTERN}")" || exit 1
    sleep "${PHASE_SECONDS}"
    after_bytes="$(proxy_bytes)"
    after_time="$(date +%s.%N)"
    read_statistics "${panels_control}" "${name}"
    stop_program "${panels_control}" "${panels_pid}"
    phase_rate[${name}]="$(awk -v bytes=$((after_bytes - before_bytes)) -v start="${before_time}" -v end="${after_time}" \
        'BEGIN { printf "%d", bytes / (end - start) }')"
    echo "measured,fleet_floor,${transport},${count},${phase_rate[${name}]}"
}

# a key for the relay and the panels, another one for the forger
head -c 32 /dev/urandom > "${FLOOR_KEY}"
head -c 32 /dev/urandom > "${FORGER_KEY}"

# the central proxy without a durable path
start_program proxy "${PROXY}" --mode metrics --ingest "${WILDCARD}" --public "${WILDCARD}" \
    --alerter "" --durable-input "" --interval 3600 --control "${WILDCARD}"
proxy_pid=${LAST_PID}
proxy_control="$(started_endpoint proxy ControlServer 1 "${proxy_pid}" "${TCP_PATTERN}")" || exit 1
proxy_ingest="$(started_endpoint proxy IngestProxy 1 "${proxy_pid}" "${TCP_PATTERN}")" || exit 1
proxy_public="$(started_endpoint proxy IngestProxy 2 "${proxy_pid}" "${TCP_PATTERN}")" || exit 1

# the relay of the public site and the forger of every site on the same group
start_program relay "${FLOOR}" --relay --upstream "${proxy_public}" --floor "${FLOOR_ENDPOINT}" \
    --floor-key "${FLOOR_KEY}" --public "${PUBLIC_PREFIX}" --control "${WILDCARD}"
relay_pid=${LAST_PID}
relay_control="$(started_endpoint relay ControlServer 1 "${relay_pid}" "${TCP_PATTERN}")" || exit 1
start_program forger "${FLOOR}" --relay --upstream "${proxy_public}" --floor "${FLOOR_ENDPOINT}" \
    --floor-key "${FORGER_KEY}" --public "site" --control "${WILDCARD}"
forger_pid=${LAST_PID}
forger_control="$(started_endpoint forger ControlServer 1 "${forger_pid}" "${TCP_PATTERN}")" || exit 1
invariant relays_started yes "relay of ${PUBLIC_PREFIX} and forger of every site on ${FLOOR_ENDPOINT}"

# the devices publish on the live path on two sites until a stop
start_program devices "${DEVICES}" --devices "${DEVICE_COUNT}" --sensors "${SENSOR_COUNT}" --sites "${SITE_COUNT}" \
    --seed "${SEED}" --dropout-chance 0 --live "${proxy_ingest}" --bind "" --durable "" --presence "" \
    --command "" --rollout "" --announce "" --duration 0 --control "${WILDCARD}"
devices_pid=${LAST_PID}
devices_control="$(started_endpoint devices ControlServer 1 "${devices_pid}" "${TCP_PATTERN}")" || exit 1
sleep 1

# every panel count over epgm, then over TCP
declare -A phase_rate
echo "measured,fleet_floor,transport,panels,proxy_bytes_per_second"
for count in "${panel_counts[@]}"; do
    run_phase epgm "${count}"
    run_phase tcp "${count}"
done

# the relay signed every publication of the public site, the PUB took all of them
read_statistics "${relay_control}" relay
relay_received="$(statistic relay received)"
relay_relayed="$(statistic relay relayed)"
relay_dropped="$(statistic relay dropped)"
if [[ "${relay_received}" -gt 0 && "${relay_relayed}" == "${relay_received}" && "${relay_dropped}" == "0" ]]; then
    invariant records_relayed yes "received ${relay_received}, relayed ${relay_relayed} signed records"
else
    invariant records_relayed no "received ${relay_received}, relayed ${relay_relayed}, dropped ${relay_dropped}"
fi

# every panel of every phase showed every public topic and no other one
public_device_count=$(((DEVICE_COUNT + SITE_COUNT - 1) / SITE_COUNT))
expected_topics=$((public_device_count * SENSOR_COUNT))
panel_failures=""
for count in "${panel_counts[@]}"; do
    for transport in epgm tcp; do
        served="$(statistic "${transport}${count}" served_panels)"
        topics="$(statistic "${transport}${count}" topics)"
        if [[ "${served}" != "${count}" || "${topics}" != "${expected_topics}" ]]; then
            panel_failures+=" ${transport} ${count}: ${served} served, ${topics} topics;"
        fi
    done
done
if [[ -z "${panel_failures}" ]]; then
    invariant panels yes "every panel of every phase showed the ${expected_topics} topics of ${PUBLIC_PREFIX}"
else
    invariant panels no "${panel_failures}"
fi

# the panels of the floor dropped every record of the forger, those of the proxy saw no tag
tag_failures=""
for count in "${panel_counts[@]}"; do
    if [[ "$(statistic "epgm${count}" bad_tags)" == "0" || "$(statistic "tcp${count}" bad_tags)" != "0" ]]; then
        tag_failures+=" ${count}"
    fi
done
if [[ -z "${tag_failures}" ]]; then
    invariant bad_tags_dropped yes "the panels of the floor dropped the forged records of every site"
else
    invariant bad_tags_dropped no "phases of${tag_failures} panels"
fi

# the bytes of the proxy stay flat over epgm and grow with the panels over TCP
first_count="${panel_counts[0]}"
epgm_first="${phase_rate[epgm${first_count}]}"
epgm_most="${phase_rate[epgm${PANEL_COUNT}]}"
tcp_most="${phase_rate[tcp${PANEL_COUNT}]}"
if [[ "${epgm_first}" -gt 0 && "${epgm_most}" -le $((2 * epgm_first)) \
      && "${tcp_most}" -ge $((epgm_most * PANEL_COUNT / 4)) ]]; then
    invariant proxy_bytes yes "epgm ${epgm_first} to ${epgm_most} B/s, TCP ${tcp_most} B/s with ${PANEL_COUNT} panels"
else
    invariant proxy_bytes no "epgm ${epgm_first} to ${epgm_most} B/s, TCP ${tcp_most} B/s with ${PANEL_COUNT} panels"
fi

# stop the devices, the relays and the proxy
stop_program "${devices_control}" "${devices_pid}"
stop_program "${forger_control}" "${forger_pid}"
stop_program "${relay_control}" "${relay_pid}"
stop_program "${proxy_control}" "${proxy_pid}"

# the keys of a secured fleet: the proxy, the relay as a consumer of site1. only and the enrolled devices
mkdir "${KEY_DIRECTORY}"
for name in fleet-proxy floor-relay; do
    if ! "${CLI}" keygen --directory "${KEY_DIRECTORY}" --name "${name}" > /dev/null; then
        echo "netcom_cli keygen of ${name} failed" >&2
        exit 1
    fi
done
echo "consumer floor-relay dashboard $(cat "${KEY_DIRECTORY}/floor-relay.key") ${PUBLIC_PREFIX}" > "${ALLOW_LIST}"
for site in $(seq 1 "${SITE_COUNT}"); do
    for number in $(seq 1 $((SECURE_DEVICE_COUNT / SITE_COUNT))); do
        device="$(printf 'site%d.dev%04d' "${site}" "${number}")"
        if ! "${ADMIN}" enrol "${device}" --keys "${KEY_DIRECTORY}" --allow-list "${ALLOW_LIST}" > /dev/null; then
            echo "netcom_fleet_admin enrol of ${device} failed" >&2
            exit 1
        fi
    done
done

# the secured proxy, the relay that asks for one prefix more than its line allows, the devices and one panel
start_program secure_proxy "${PROXY}" --mode metrics --ingest "${WILDCARD}" --public "${WILDCARD}" \
    --alerter "" --durable-input "" --interval 3600 --keys "${KEY_DIRECTORY}" --allow-list "${ALLOW_LIST}" \
    --control "${WILDCARD}"
proxy_pid=${LAST_PID}
proxy_control="$(started_endpoint secure_proxy ControlServer 1 "${proxy_pid}" "${TCP_PATTERN}")" || exit 1
proxy_ingest="$(started_endpoint secure_proxy IngestProxy 1 "${proxy_pid}" "${TCP_PATTERN}")" || exit 1
proxy_public="$(started_endpoint secure_proxy IngestProxy 2 "${proxy_pid}" "${TCP_PATTERN}")" || exit 1
start_program secure_relay "${FLOOR}" --relay --upstream "${proxy_public}" --floor "${FLOOR_ENDPOINT}" \
    --floor-key "${FLOOR_KEY}" --public "${PUBLIC_PREFIX},site2." --keys "${KEY_DIRECTORY}" --control "${WILDCARD}"
relay_pid=${LAST_PID}
relay_control="$(started_endpoint secure_relay ControlServer 1 "${relay_pid}" "${TCP_PATTERN}")" || exit 1
start_program secure_devices "${DEVICES}" --devices "${SECURE_DEVICE_COUNT}" --sensors "${SENSOR_COUNT}" \
    --sites "${SITE_COUNT}" --seed "${SEED}" --dropout-chance 0 --live "${proxy_ingest}" --bind "" --durable "" \
    --presence "" --command "" --rollout "" --announce "" --duration 0 --keys "${KEY_DIRECTORY}" \
    --control "${WILDCARD}"
devices_pid=${LAST_PID}
devices_control="$(started_endpoint secure_devices ControlServer 1 "${devices_pid}" "${TCP_PATTERN}")" || exit 1
start_program secure_panel "${FLOOR}" --panel --floor "${FLOOR_ENDPOINT}" --floor-key "${FLOOR_KEY}" \
    --control "${WILDCARD}"
panel_pid=${LAST_PID}
panel_control="$(started_endpoint secure_panel ControlServer 1 "${panel_pid}" "${TCP_PATTERN}")" || exit 1
sleep "${PHASE_SECONDS}"
read_statistics "${proxy_control}" secure_proxy
read_statistics "${panel_control}" secure_panel
stop_program "${panel_control}" "${panel_pid}"
stop_program "${devices_control}" "${devices_pid}"
stop_program "${relay_control}" "${relay_pid}"
stop_program "${proxy_control}" "${proxy_pid}"

# the proxy let the relay in and refused its second prefix, the panel shows every topic of site1. and no other one
refused_subscriptions="$(statistic secure_proxy refused_subscriptions)"
secure_topics="$(statistic secure_panel topics)"
other_topics="$(grep '^value ' "${WORK_DIRECTORY}/secure_panel.out" | grep -c -v "^value ${PUBLIC_PREFIX//./\\.}" || true)"
expected_topics=$((SECURE_DEVICE_COUNT * SENSOR_COUNT / SITE_COUNT))
passed="no"
if [[ "${refused_subscriptions}" -gt 0 && "${secure_topics}" == "${expected_topics}" && "${other_topics}" == "0" ]]; then
    passed="yes"
fi
invariant curve_consumer "${passed}" "refused subscriptions ${refused_subscriptions}, the panel shows ${secure_topics} \
of ${expected_topics} topics of ${PUBLIC_PREFIX} and ${other_topics} others"

# report the result
echo "fleet_floor_test: ${failed_count} failed"
if [[ "${failed_count}" -ne 0 ]]; then
    exit 1
fi
exit 0
