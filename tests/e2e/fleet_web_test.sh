#!/bin/bash

#
# fleet_web_test.sh
#
# End-to-end test of the browser dashboard relay of the fleet, with real processes on 127.0.0.1 (L119).
#
# The script builds nothing, the build directory must be a WebSocket test build that holds netcom_fleet_web
# (tools/run_websocket_test.sh --build-dir build-ws); another build skips the script with exit 0.
# It runs the central proxy, the simulated devices on two sites for the given seconds and netcom_fleet_web with the
# public prefix site1. and room for two browsers. tools/zws_client.py plays the browsers: it speaks bare ZWS2.0 as the
# page does, subscribes with a message whose body starts with 01 and decodes every publication with its own
# MessagePack reader. A browser of every topic must see site1 only, every sample decoded and no gap, and must stay
# connected for the whole run, past the heartbeat period that the relay leaves off. A browser of one device sees that
# device only. A third browser is shut down at the connection limit, a subscription above the size limit ends its
# connection, and a second relay with a frame cap below a sample relays nothing.
# Every check prints one line "invariant,fleet_web,NAME,ok|FAILED,DETAIL".
# Every case runs before the exit code is set, 0 means that every check passed.
#
# Every program binds a wildcard port and the script reads the bound endpoints from its "Started <Class> on
# <endpoint>" lines, in the order in which the program prints them.
#
# usage: tests/e2e/fleet_web_test.sh [build directory] [--devices N] [--seconds S] [--seed N]
#

set -euo pipefail

# settings with overridable defaults
SOURCE_DIRECTORY="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
readonly SOURCE_DIRECTORY
BUILD_DIRECTORY="${BUILD_DIRECTORY:-${SOURCE_DIRECTORY}/build-ws}"
readonly TIMEOUT_SECONDS="${TIMEOUT_SECONDS:-180}"
readonly DEFAULT_DEVICE_COUNT=20
readonly DEFAULT_RUN_SECONDS=12
readonly DEFAULT_SEED=1
DEVICE_COUNT="${DEFAULT_DEVICE_COUNT}"
RUN_SECONDS="${DEFAULT_RUN_SECONDS}"
SEED="${DEFAULT_SEED}"

# print the usage text
print_usage() {
    echo "usage: tests/e2e/fleet_web_test.sh [build directory] [--devices N] [--seconds S] [--seed N]"
    echo "  build directory  WebSocket test build directory with netcom_fleet_web (default ${BUILD_DIRECTORY})"
    echo "  --devices N      simulated devices on two sites (default ${DEFAULT_DEVICE_COUNT})"
    echo "  --seconds S      seconds that the devices publish, at least 10 (default ${DEFAULT_RUN_SECONDS})"
    echo "  --seed N         seed of the devices (default ${DEFAULT_SEED})"
    echo "  TIMEOUT_SECONDS  stops the whole run after that time (default ${TIMEOUT_SECONDS})"
}

# read the arguments
while [[ $# -gt 0 ]]; do
    case "$1" in
        --help) print_usage; exit 0 ;;
        --devices) DEVICE_COUNT="${2:?--devices needs a number}"; shift 2 ;;
        --seconds) RUN_SECONDS="${2:?--seconds needs a number}"; shift 2 ;;
        --seed) SEED="${2:?--seed needs a number}"; shift 2 ;;
        -*) echo "unexpected argument: $1" >&2; print_usage >&2; exit 64 ;;
        *) BUILD_DIRECTORY="$1"; shift ;;
    esac
done
readonly DEVICE_COUNT RUN_SECONDS SEED

# the numbers are whole numbers, a fleet has a device on every site, the browsers need ten seconds of samples
readonly SENSOR_COUNT=2
readonly SITE_COUNT=2
readonly MINIMUM_SECONDS=10
if [[ ! "${DEVICE_COUNT}" =~ ^[0-9]+$ || ! "${RUN_SECONDS}" =~ ^[0-9]+$ || ! "${SEED}" =~ ^[0-9]+$ \
      || "${DEVICE_COUNT}" -lt "${SITE_COUNT}" || "${RUN_SECONDS}" -lt "${MINIMUM_SECONDS}" ]]; then
    echo "the values are whole numbers, at least ${SITE_COUNT} devices and ${MINIMUM_SECONDS} seconds" >&2
    print_usage >&2
    exit 64
fi

BUILD_DIRECTORY="$(cd "${BUILD_DIRECTORY}" && pwd)"
readonly BUILD_DIRECTORY
readonly DEVICES="${BUILD_DIRECTORY}/netcom_fleet_devices"
readonly PROXY="${BUILD_DIRECTORY}/netcom_fleet_proxy"
readonly WEB="${BUILD_DIRECTORY}/netcom_fleet_web"
readonly CLI="${BUILD_DIRECTORY}/netcom_cli"
readonly ZWS_CLIENT="${SOURCE_DIRECTORY}/tools/zws_client.py"
for program in "${DEVICES}" "${PROXY}" "${CLI}"; do
    if [[ ! -x "${program}" ]]; then
        echo "${program} is not built" >&2
        exit 1
    fi
done

# a build without the WebSocket transport has no netcom_fleet_web, the smoke of every script passes it by
if [[ ! -x "${WEB}" ]]; then
    echo "skipped  netcom_fleet_web: ${BUILD_DIRECTORY} is no WebSocket test build"
    exit 0
fi
WORK_DIRECTORY="$(mktemp -d)"
readonly WORK_DIRECTORY
readonly WILDCARD="tcp://127.0.0.1:*"
readonly WEB_WILDCARD="ws://127.0.0.1:*/fleet"
readonly TCP_PATTERN='tcp://127\.0\.0\.1:[0-9]+$'
readonly WEB_PATTERN='ws://127\.0\.0\.1:[0-9]+/fleet$'
readonly PUBLIC_PREFIX="site1."
readonly DEVICE_PREFIX="site1.dev0001."
readonly CONNECTION_LIMIT=2
readonly SMALL_FRAME_SIZE=32
readonly SUBSCRIPTION_SIZE=256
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

# the whole run must end in time, a watchdog stops the script, the trap stops the programs
( sleep "${TIMEOUT_SECONDS}" > /dev/null 2>&1; echo "fleet_web_test: timeout after ${TIMEOUT_SECONDS} s" >&2; kill -TERM $$ ) &

# report an invariant
invariant() {
    local name="$1"
    local passed="$2"
    local detail="$3"
    if [[ "${passed}" == "yes" ]]; then
        echo "invariant,fleet_web,${name},ok,${detail}"
    else
        echo "invariant,fleet_web,${name},FAILED,${detail}"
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
# netcom_fleet_web sets its counters between two polls of 100 ms and a request gets those of the poll before,
# so the request waits for two polls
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

# get a number of the summary line of a browser, such as samples or gaps
summary_number() {
    local file="$1"
    local key="$2"
    sed -n -E "s/^received .* ${key} ([0-9]+).*$/\\1/p" "${file}" | tail -n 1
}

# run a browser that subscribes to a prefix for some seconds, its lines go to a file of the work directory
start_browser() {
    local name="$1"
    local endpoint="$2"
    local prefix="$3"
    local seconds="$4"
    start_program "${name}" python3 "${ZWS_CLIENT}" "${endpoint}" --subscribe "${prefix}" --fleet --seconds "${seconds}"
}

# the central proxy without a durable path
start_program proxy "${PROXY}" --mode metrics --ingest "${WILDCARD}" --public "${WILDCARD}" \
    --alerter "" --durable-input "" --interval 3600 --control "${WILDCARD}"
proxy_pid=${LAST_PID}
proxy_control="$(started_endpoint proxy ControlServer 1 "${proxy_pid}" "${TCP_PATTERN}")" || exit 1
proxy_ingest="$(started_endpoint proxy IngestProxy 1 "${proxy_pid}" "${TCP_PATTERN}")" || exit 1
proxy_public="$(started_endpoint proxy IngestProxy 2 "${proxy_pid}" "${TCP_PATTERN}")" || exit 1

# the relay of the public site with room for two browsers, and a relay whose frame cap is below every sample
start_program web "${WEB}" --upstream "${proxy_public}" --web "${WEB_WILDCARD}" --public "${PUBLIC_PREFIX}" \
    --max-connections "${CONNECTION_LIMIT}" --control "${WILDCARD}"
web_pid=${LAST_PID}
web_control="$(started_endpoint web ControlServer 1 "${web_pid}" "${TCP_PATTERN}")" || exit 1
web_endpoint="$(started_endpoint web WebRelay 1 "${web_pid}" "${WEB_PATTERN}")" || exit 1
start_program small_web "${WEB}" --upstream "${proxy_public}" --web "${WEB_WILDCARD}" --public "${PUBLIC_PREFIX}" \
    --max-frame "${SMALL_FRAME_SIZE}" --control "${WILDCARD}"
small_web_pid=${LAST_PID}
small_web_control="$(started_endpoint small_web ControlServer 1 "${small_web_pid}" "${TCP_PATTERN}")" || exit 1
small_web_endpoint="$(started_endpoint small_web WebRelay 1 "${small_web_pid}" "${WEB_PATTERN}")" || exit 1
invariant web_started yes "netcom_fleet_web on ${web_endpoint} and ${small_web_endpoint}"

# the devices publish on the live path on two sites for the run and end by themselves
start_program devices "${DEVICES}" --devices "${DEVICE_COUNT}" --sensors "${SENSOR_COUNT}" --sites "${SITE_COUNT}" \
    --seed "${SEED}" --dropout-chance 0 --live "${proxy_ingest}" --bind "" --durable "" --presence "" \
    --command "" --rollout "" --announce "" --duration "${RUN_SECONDS}" --control "${WILDCARD}"
devices_pid=${LAST_PID}
sleep 1

# a browser of every topic for most of the run and a browser of one device for three seconds
browser_seconds=$((RUN_SECONDS - 3))
start_browser all_browser "${web_endpoint}" "" "${browser_seconds}"
all_browser_pid=${LAST_PID}
start_browser device_browser "${web_endpoint}" "${DEVICE_PREFIX}" 3
device_browser_pid=${LAST_PID}
sleep 1

# a third browser finds both places taken
read_statistics "${web_control}" before_third
refused_before="$(statistic before_third refused)"
start_browser third_browser "${web_endpoint}" "" 2
wait "${LAST_PID}" 2>/dev/null || true
read_statistics "${web_control}" after_third
refused_after="$(statistic after_third refused)"
# the shutdown may reach the connection before or after libzmq answered the upgrade, a browser without an answer
# prints no summary and received nothing
third_samples="$(summary_number "${WORK_DIRECTORY}/third_browser.out" samples)"
third_end="$(grep -o -E "the server (closed the connection|refused the upgrade)" "${WORK_DIRECTORY}/third_browser.out" \
    | tail -n 1)"
if [[ -n "${third_end}" && "${third_samples:-0}" == "0" && "${refused_after}" -gt "${refused_before}" ]]; then
    invariant connection_limit yes \
        "third browser shut down with ${CONNECTION_LIMIT} open (${third_end}), refused ${refused_after}"
else
    invariant connection_limit no "samples ${third_samples}, refused ${refused_before} to ${refused_after}"
fi

# the browser of one device sees that device only
wait "${device_browser_pid}" 2>/dev/null || true
device_samples="$(summary_number "${WORK_DIRECTORY}/device_browser.out" samples)"
device_others="$(grep -E '^sample ' "${WORK_DIRECTORY}/device_browser.out" | awk '{ print $2 }' \
    | grep -c -v -F "${DEVICE_PREFIX}" || true)"
if [[ "${device_samples:-0}" -gt 0 && "${device_others}" == "0" ]]; then
    invariant device_prefix yes "${device_samples} samples of ${DEVICE_PREFIX} and no other topic"
else
    invariant device_prefix no "${device_samples} samples, ${device_others} of other topics"
fi

# a subscription one byte above the size limit ends its connection before the relay reads it
read_statistics "${web_control}" before_long
subscriptions_before="$(statistic before_long subscriptions)"
long_prefix="$(head -c "${SUBSCRIPTION_SIZE}" /dev/zero | tr '\0' 's')"
start_browser long_browser "${web_endpoint}" "${long_prefix}" 2
wait "${LAST_PID}" 2>/dev/null || true
read_statistics "${web_control}" after_long
subscriptions_after="$(statistic after_long subscriptions)"
if grep -q "the server closed the connection" "${WORK_DIRECTORY}/long_browser.out" \
   && [[ "${subscriptions_after}" == "${subscriptions_before}" ]]; then
    invariant subscription_size yes "a subscription of $((SUBSCRIPTION_SIZE + 1)) bytes closed the connection"
else
    invariant subscription_size no "subscriptions ${subscriptions_before} to ${subscriptions_after}"
fi

# the relay with the small cap relays nothing and counts every sample
start_browser small_browser "${small_web_endpoint}" "" 2
wait "${LAST_PID}" 2>/dev/null || true
small_samples="$(summary_number "${WORK_DIRECTORY}/small_browser.out" samples)"
read_statistics "${small_web_control}" small_web
small_oversize="$(statistic small_web oversize)"
small_relayed="$(statistic small_web relayed)"
if [[ "${small_samples:-1}" == "0" && "${small_oversize}" -gt 0 && "${small_relayed}" == "0" ]]; then
    invariant frame_cap yes "${small_oversize} publications above ${SMALL_FRAME_SIZE} bytes, none relayed"
else
    invariant frame_cap no "samples ${small_samples}, oversize ${small_oversize}, relayed ${small_relayed}"
fi

# the browser of every topic decoded the public site only, without a gap, and stayed until its time was up
wait "${all_browser_pid}" 2>/dev/null || true
all_samples="$(summary_number "${WORK_DIRECTORY}/all_browser.out" samples)"
all_topics="$(summary_number "${WORK_DIRECTORY}/all_browser.out" topics)"
all_gaps="$(summary_number "${WORK_DIRECTORY}/all_browser.out" gaps)"
all_skipped="$(summary_number "${WORK_DIRECTORY}/all_browser.out" skipped)"
all_private="$(grep -E '^sample ' "${WORK_DIRECTORY}/all_browser.out" | awk '{ print $2 }' \
    | grep -c -v -F "${PUBLIC_PREFIX}" || true)"
public_device_count=$(((DEVICE_COUNT + SITE_COUNT - 1) / SITE_COUNT))
expected_topics=$((public_device_count * SENSOR_COUNT))
if [[ "${all_samples:-0}" -gt 0 && "${all_private}" == "0" && "${all_topics:-0}" -eq "${expected_topics}" ]]; then
    invariant public_only yes "${all_samples} samples of ${all_topics} topics, all of ${PUBLIC_PREFIX}"
else
    invariant public_only no "${all_samples} samples of ${all_topics} topics (${expected_topics}), ${all_private} private"
fi
if [[ "${all_gaps:-1}" == "0" && "${all_skipped:-2}" == "1" ]]; then
    invariant decoded yes "every publication decoded, no gap, the one skipped message is the routing id"
else
    invariant decoded no "gaps ${all_gaps}, skipped ${all_skipped}"
fi
if grep -q -E ": the time was up$" "${WORK_DIRECTORY}/all_browser.out" && kill -0 "${web_pid}" 2>/dev/null; then
    invariant no_heartbeat yes "a bare ZWS2.0 browser stayed ${browser_seconds} s, the relay runs"
else
    invariant no_heartbeat no "$(tail -n 1 "${WORK_DIRECTORY}/all_browser.out")"
fi

# the counters of the relay add up
wait "${devices_pid}" 2>/dev/null || true
read_statistics "${web_control}" web
received="$(statistic web received)"
relayed="$(statistic web relayed)"
dropped="$(statistic web dropped)"
oversize="$(statistic web oversize)"
if [[ "${received}" -gt 0 && "${received}" == "$((relayed + dropped + oversize))" && "${dropped}" == "0" ]]; then
    invariant relay_counters yes "received ${received}, relayed ${relayed}, dropped ${dropped}, oversize ${oversize}"
else
    invariant relay_counters no "received ${received}, relayed ${relayed}, dropped ${dropped}, oversize ${oversize}"
fi

# stop the relays and the proxy
stop_program "${small_web_control}" "${small_web_pid}"
stop_program "${web_control}" "${web_pid}"
stop_program "${proxy_control}" "${proxy_pid}"

# report the result
echo "fleet_web_test: ${failed_count} failed"
if [[ "${failed_count}" -ne 0 ]]; then
    exit 1
fi
exit 0
