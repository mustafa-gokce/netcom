#!/bin/bash

#
# fleet_lvc_draft_test.sh
#
# End-to-end test of the two last value caches of the fleet on one feed, with real processes on 127.0.0.1.
#
# The script builds nothing, the build directory must be a draft API build that holds the netcom_fleet programs and
# netcom_fleet_lvc (tools/run_draft_api_test.sh --build-dir build-drafts); a stable build skips the script with exit 0.
# It runs the central proxy, the simulated devices for the given seconds, the stable cache of netcom_fleet_cache --mode
# lvc (XPUB_VERBOSE and XPUB_MANUAL, L086) and the draft cache of netcom_fleet_lvc (XPUB_MANUAL_LAST_VALUE, L126), both
# subscribed to the public XPUB of the proxy. After the devices end, a late subscriber of each cache reads the replay
# with netcom_cli listen: the two replays must hold the same topics with the same sequence numbers, which are the last
# values of the feed. A second subscriber of the draft cache joins while the first one listens, so its first replay
# goes to it alone; the counters of the draft cache show that and the number of subscribed prefixes.
# Every check prints one line "invariant,fleet_lvc,NAME,ok|FAILED,DETAIL".
# Every case runs before the exit code is set, 0 means that every check passed.
#
# Every program binds tcp://127.0.0.1:* and the script reads the bound endpoints from its "Started <Class> on
# <endpoint>" lines, in the order in which the program prints them.
#
# usage: tests/e2e/fleet_lvc_draft_test.sh [build directory] [--devices N] [--seconds S] [--seed N]
#

set -euo pipefail

# settings with overridable defaults
SOURCE_DIRECTORY="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
readonly SOURCE_DIRECTORY
BUILD_DIRECTORY="${BUILD_DIRECTORY:-${SOURCE_DIRECTORY}/build-drafts}"
readonly TIMEOUT_SECONDS="${TIMEOUT_SECONDS:-180}"
DEVICE_COUNT="50"
RUN_SECONDS="10"
SEED="1"

# print the usage text
print_usage() {
    echo "usage: tests/e2e/fleet_lvc_draft_test.sh [build directory] [--devices N] [--seconds S] [--seed N]"
    echo "  build directory  draft API build directory with the netcom_fleet programs (default ${BUILD_DIRECTORY})"
    echo "  --devices N      simulated devices (default ${DEVICE_COUNT})"
    echo "  --seconds S      seconds that the devices publish (default ${RUN_SECONDS})"
    echo "  --seed N         seed of the devices (default ${SEED})"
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

# the numbers are whole numbers, a fleet has a device on every site
readonly SENSOR_COUNT=2
readonly SITE_COUNT=2
if [[ ! "${DEVICE_COUNT}" =~ ^[0-9]+$ || ! "${RUN_SECONDS}" =~ ^[0-9]+$ || ! "${SEED}" =~ ^[0-9]+$ \
      || "${DEVICE_COUNT}" -lt "${SITE_COUNT}" || "${RUN_SECONDS}" -lt 1 ]]; then
    echo "the values are whole numbers, at least ${SITE_COUNT} devices and 1 second" >&2
    print_usage >&2
    exit 64
fi

BUILD_DIRECTORY="$(cd "${BUILD_DIRECTORY}" && pwd)"
readonly BUILD_DIRECTORY
readonly DEVICES="${BUILD_DIRECTORY}/netcom_fleet_devices"
readonly PROXY="${BUILD_DIRECTORY}/netcom_fleet_proxy"
readonly CACHE="${BUILD_DIRECTORY}/netcom_fleet_cache"
readonly LVC="${BUILD_DIRECTORY}/netcom_fleet_lvc"
readonly CLI="${BUILD_DIRECTORY}/netcom_cli"
for program in "${DEVICES}" "${PROXY}" "${CACHE}" "${CLI}"; do
    if [[ ! -x "${program}" ]]; then
        echo "${program} is not built" >&2
        exit 1
    fi
done

# a stable build has no netcom_fleet_lvc, the smoke of every script passes it by
if [[ ! -x "${LVC}" ]]; then
    echo "skipped  netcom_fleet_lvc: ${BUILD_DIRECTORY} is no draft API build"
    exit 0
fi
WORK_DIRECTORY="$(mktemp -d)"
readonly WORK_DIRECTORY
readonly WILDCARD="tcp://127.0.0.1:*"
readonly STARTED_PATTERN='tcp://127\.0\.0\.1:[0-9]+$'
readonly LISTEN_SECONDS=3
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
( sleep "${TIMEOUT_SECONDS}" > /dev/null 2>&1; echo "fleet_lvc_draft_test: timeout after ${TIMEOUT_SECONDS} s" >&2; kill -TERM $$ ) &

# report an invariant
invariant() {
    local name="$1"
    local passed="$2"
    local detail="$3"
    if [[ "${passed}" == "yes" ]]; then
        echo "invariant,fleet_lvc,${name},ok,${detail}"
    else
        echo "invariant,fleet_lvc,${name},FAILED,${detail}"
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

# stop a program through its control endpoint, then by SIGTERM, and wait for it
stop_program() {
    local endpoint="$1"
    local pid="$2"
    if ! timeout 10 "${CLI}" control "${endpoint}" stop --timeout 1000 > /dev/null 2>&1; then
        kill "${pid}" 2>/dev/null || true
    fi
    wait "${pid}" 2>/dev/null || true
}

# print the topic and the request id of every publication of a listen output, sorted, one pair per line
replay_pairs() {
    local file="$1"
    sed -n -E 's/^topic=([^ ]+) .*request=([0-9]+).*$/\1 \2/p' "${file}" | sort -u
}

# the central proxy without a durable path
start_program proxy "${PROXY}" --mode metrics --ingest "${WILDCARD}" --public "${WILDCARD}" \
    --alerter "" --durable-input "" --interval 3600 --control "${WILDCARD}"
proxy_pid=${LAST_PID}
proxy_control="$(started_endpoint proxy ControlServer 1 "${proxy_pid}")" || exit 1
proxy_ingest="$(started_endpoint proxy IngestProxy 1 "${proxy_pid}")" || exit 1
proxy_public="$(started_endpoint proxy IngestProxy 2 "${proxy_pid}")" || exit 1

# the stable cache and the draft cache on the same public feed
start_program cache "${CACHE}" --mode lvc --upstream "${proxy_public}" --downstream "${WILDCARD}" \
    --max-age 0 --control "${WILDCARD}"
cache_pid=${LAST_PID}
cache_control="$(started_endpoint cache ControlServer 1 "${cache_pid}")" || exit 1
cache_downstream="$(started_endpoint cache LastValueCache 1 "${cache_pid}")" || exit 1
start_program lvc "${LVC}" --upstream "${proxy_public}" --downstream "${WILDCARD}" --max-age 0 \
    --control "${WILDCARD}"
lvc_pid=${LAST_PID}
lvc_control="$(started_endpoint lvc ControlServer 1 "${lvc_pid}")" || exit 1
lvc_downstream="$(started_endpoint lvc ManualLastValueCache 1 "${lvc_pid}")" || exit 1
invariant lvc_started yes "netcom_fleet_lvc on ${lvc_downstream}"

# the devices publish on the live path for the run and end by themselves
start_program devices "${DEVICES}" --devices "${DEVICE_COUNT}" --sensors "${SENSOR_COUNT}" --sites "${SITE_COUNT}" \
    --seed "${SEED}" --dropout-chance 0 --live "${proxy_ingest}" --bind "" --durable "" --presence "" \
    --command "" --rollout "" --announce "" --duration "${RUN_SECONDS}" --control "${WILDCARD}"
devices_pid=${LAST_PID}
wait "${devices_pid}" 2>/dev/null || true
sleep 1

# a late subscriber of each cache reads the replay of every topic
start_program stable_listen "${CLI}" listen sub "${cache_downstream}" "" --seconds "${LISTEN_SECONDS}"
stable_listen_pid=${LAST_PID}
start_program draft_listen "${CLI}" listen sub "${lvc_downstream}" "" --seconds "${LISTEN_SECONDS}"
draft_listen_pid=${LAST_PID}

# a second subscriber of the draft cache joins one site while the first one listens
sleep 1
start_program site_listen "${CLI}" listen sub "${lvc_downstream}" "site1." --seconds 1
site_listen_pid=${LAST_PID}
sleep 0.5
subscribed_prefixes="$(statistic "${lvc_control}" subscribed)"
wait "${stable_listen_pid}" "${draft_listen_pid}" "${site_listen_pid}" 2>/dev/null || true

# the two replays are the same last values
replay_pairs "${WORK_DIRECTORY}/stable_listen.out" > "${WORK_DIRECTORY}/stable.pairs"
replay_pairs "${WORK_DIRECTORY}/draft_listen.out" > "${WORK_DIRECTORY}/draft.pairs"
stable_count="$(wc -l < "${WORK_DIRECTORY}/stable.pairs")"
draft_count="$(wc -l < "${WORK_DIRECTORY}/draft.pairs")"
expected_topics=$((DEVICE_COUNT * SENSOR_COUNT))
if [[ "${stable_count}" -ge "${expected_topics}" ]] \
   && cmp -s "${WORK_DIRECTORY}/stable.pairs" "${WORK_DIRECTORY}/draft.pairs"; then
    invariant equal_last_values yes "${draft_count} topics with the same sequence in both replays"
else
    invariant equal_last_values no "stable ${stable_count} draft ${draft_count} pairs, at least ${expected_topics} topics"
    diff "${WORK_DIRECTORY}/stable.pairs" "${WORK_DIRECTORY}/draft.pairs" | head -n 10 >&2 || true
fi

# the counters of the two caches
stable_topics="$(statistic "${cache_control}" topics)"
draft_topics="$(statistic "${lvc_control}" topics)"
draft_replays="$(statistic "${lvc_control}" replays)"
draft_exclusive="$(statistic "${lvc_control}" exclusive)"
if [[ "${stable_topics}" == "${draft_topics}" ]]; then
    invariant equal_topic_counts yes "${draft_topics} cached topics in each cache"
else
    invariant equal_topic_counts no "stable ${stable_topics} draft ${draft_topics}"
fi
if [[ "${draft_exclusive}" == "2" && "${draft_replays}" -ge "${draft_count}" ]]; then
    invariant exclusive_first_replays yes "${draft_exclusive} first replays alone, ${draft_replays} replays"
else
    invariant exclusive_first_replays no "${draft_exclusive} first replays alone, ${draft_replays} replays"
fi
if [[ "${subscribed_prefixes}" == "2" ]]; then
    invariant subscribed_prefixes yes "ZMQ_TOPICS_COUNT 2 for the prefixes \"\" and site1."
else
    invariant subscribed_prefixes no "ZMQ_TOPICS_COUNT ${subscribed_prefixes}, expected 2"
fi

# stop the caches and the proxy
stop_program "${lvc_control}" "${lvc_pid}"
stop_program "${cache_control}" "${cache_pid}"
stop_program "${proxy_control}" "${proxy_pid}"

# report the result
echo "fleet_lvc_draft_test: ${failed_count} failed"
if [[ "${failed_count}" -ne 0 ]]; then
    exit 1
fi
exit 0
