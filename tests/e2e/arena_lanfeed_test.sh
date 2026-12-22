#!/bin/bash

#
# arena_lanfeed_test.sh
#
# End-to-end test of the LAN spectator feed of the arena, with real processes on the loopback interface (L113).
#
# The script builds nothing, the build directory must be a draft API build that holds netcom_arena_lanfeed and
# netcom_arena_lanview (tools/run_draft_api_test.sh --build-dir build-draft-api); another build skips the script with
# exit 0. It runs a room node without a lobby, random bots in room 1 for the given seconds, netcom_arena_lanfeed on the
# snapshot PUB of the node and viewers of room 1 on the feed udp://127.0.0.1;239.192.20.2:5542; the last viewer joins
# at half time. When the bots are done the script stops the room node, so the feed goes silent, and every viewer
# recovers once over TCP. Every viewer must then show the newest tick of the feed.
# With --loss above 0 the script runs itself again inside the multicast lab (tools/multicast_lab.sh), where netem drops
# that share of the packets of lo: TCP repairs its losses, the datagrams stay lost, every viewer finds gaps and
# recovers. Without loss the viewers see no gap.
# Every check prints one line "invariant,arena_lanfeed,NAME,ok|FAILED,DETAIL", the counts of each viewer one line
# "measured,arena_lanfeed,...". Every case runs before the exit code is set, 0 means that every check passed.
#
# The TCP programs bind wildcard ports and the script reads the bound endpoints from their "Started <Class> on
# <endpoint>" lines; the feed has the fixed UDP port 5542, udp:// has no wildcard port.
#
# usage: tests/e2e/arena_lanfeed_test.sh [build directory] [--viewers N] [--loss PERCENT] [--seconds S] [--seed N]
#

set -euo pipefail

# settings with overridable defaults
SOURCE_DIRECTORY="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
readonly SOURCE_DIRECTORY
BUILD_DIRECTORY="${BUILD_DIRECTORY:-${SOURCE_DIRECTORY}/build-draft-api}"
readonly TIMEOUT_SECONDS="${TIMEOUT_SECONDS:-180}"
readonly DEFAULT_VIEWER_COUNT=3
readonly DEFAULT_LOSS_PERCENT=0
readonly DEFAULT_RUN_SECONDS=12
readonly DEFAULT_SEED=1
VIEWER_COUNT="${DEFAULT_VIEWER_COUNT}"
LOSS_PERCENT="${DEFAULT_LOSS_PERCENT}"
RUN_SECONDS="${DEFAULT_RUN_SECONDS}"
SEED="${DEFAULT_SEED}"
ARGUMENTS=("$@")

# print the usage text
print_usage() {
    echo "usage: tests/e2e/arena_lanfeed_test.sh [build directory] [--viewers N] [--loss PERCENT] [--seconds S] [--seed N]"
    echo "  build directory  draft API build directory with netcom_arena_lanfeed (default ${BUILD_DIRECTORY})"
    echo "  --viewers N      viewers of room 1, the last one joins late, 2 to 20 (default ${DEFAULT_VIEWER_COUNT})"
    echo "  --loss PERCENT   packets of lo that netem drops inside the multicast lab, 0 to 50 (default ${DEFAULT_LOSS_PERCENT})"
    echo "  --seconds S      seconds that the bots play, at least 6 (default ${DEFAULT_RUN_SECONDS})"
    echo "  --seed N         seed of the room node and the bots (default ${DEFAULT_SEED})"
    echo "  TIMEOUT_SECONDS  stops the whole run after that time (default ${TIMEOUT_SECONDS})"
}

# read the arguments
while [[ $# -gt 0 ]]; do
    case "$1" in
        --help) print_usage; exit 0 ;;
        --viewers) VIEWER_COUNT="${2:?--viewers needs a number}"; shift 2 ;;
        --loss) LOSS_PERCENT="${2:?--loss needs a number}"; shift 2 ;;
        --seconds) RUN_SECONDS="${2:?--seconds needs a number}"; shift 2 ;;
        --seed) SEED="${2:?--seed needs a number}"; shift 2 ;;
        -*) echo "unexpected argument: $1" >&2; print_usage >&2; exit 64 ;;
        *) BUILD_DIRECTORY="$1"; shift ;;
    esac
done
readonly VIEWER_COUNT LOSS_PERCENT RUN_SECONDS SEED

# the numbers are whole numbers in their ranges, the late viewer needs a few seconds of play
readonly MINIMUM_VIEWER_COUNT=2
readonly MAXIMUM_VIEWER_COUNT=20
readonly MAXIMUM_LOSS_PERCENT=50
readonly MINIMUM_SECONDS=6
if [[ ! "${VIEWER_COUNT}" =~ ^[0-9]+$ || ! "${LOSS_PERCENT}" =~ ^[0-9]+$ || ! "${RUN_SECONDS}" =~ ^[0-9]+$ \
      || ! "${SEED}" =~ ^[0-9]+$ || "${VIEWER_COUNT}" -lt "${MINIMUM_VIEWER_COUNT}" \
      || "${VIEWER_COUNT}" -gt "${MAXIMUM_VIEWER_COUNT}" || "${LOSS_PERCENT}" -gt "${MAXIMUM_LOSS_PERCENT}" \
      || "${RUN_SECONDS}" -lt "${MINIMUM_SECONDS}" ]]; then
    echo "the values are whole numbers: ${MINIMUM_VIEWER_COUNT} to ${MAXIMUM_VIEWER_COUNT} viewers," \
        "0 to ${MAXIMUM_LOSS_PERCENT} percent loss, at least ${MINIMUM_SECONDS} seconds" >&2
    print_usage >&2
    exit 64
fi

BUILD_DIRECTORY="$(cd "${BUILD_DIRECTORY}" && pwd)"
readonly BUILD_DIRECTORY
readonly ROOM="${BUILD_DIRECTORY}/netcom_arena_room"
readonly BOTS="${BUILD_DIRECTORY}/netcom_arena_bots"
readonly LANFEED="${BUILD_DIRECTORY}/netcom_arena_lanfeed"
readonly LANVIEW="${BUILD_DIRECTORY}/netcom_arena_lanview"
readonly CLI="${BUILD_DIRECTORY}/netcom_cli"
for program in "${ROOM}" "${BOTS}" "${CLI}"; do
    if [[ ! -x "${program}" ]]; then
        echo "${program} is not built" >&2
        exit 1
    fi
done

# a build without the draft API has no LAN feed, the smoke of every script passes it by
if [[ ! -x "${LANFEED}" || ! -x "${LANVIEW}" ]]; then
    echo "skipped  netcom_arena_lanfeed: ${BUILD_DIRECTORY} is no draft API build"
    exit 0
fi

# a run with loss happens inside the multicast lab, whose netem drops packets of lo
if [[ "${LOSS_PERCENT}" -gt 0 && -z "${ARENA_LANFEED_IN_LAB:-}" ]]; then
    export ARENA_LANFEED_IN_LAB=1
    exec "${SOURCE_DIRECTORY}/tools/multicast_lab.sh" run --loss "${LOSS_PERCENT}" -- "${BASH_SOURCE[0]}" \
        "${ARGUMENTS[@]}"
fi
WORK_DIRECTORY="$(mktemp -d)"
readonly WORK_DIRECTORY
readonly WILDCARD="tcp://127.0.0.1:*"
readonly TCP_PATTERN='tcp://127\.0\.0\.1:[0-9]+$'
readonly FEED_ENDPOINT="udp://127.0.0.1;239.192.20.2:5542"
readonly ROOM_ID=1
readonly BOT_COUNT=3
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
( sleep "${TIMEOUT_SECONDS}" > /dev/null 2>&1; echo "arena_lanfeed_test: timeout after ${TIMEOUT_SECONDS} s" >&2; kill -TERM $$ ) &

# report an invariant
invariant() {
    local name="$1"
    local passed="$2"
    local detail="$3"
    if [[ "${passed}" == "yes" ]]; then
        echo "invariant,arena_lanfeed,${name},ok,${detail}"
    else
        echo "invariant,arena_lanfeed,${name},FAILED,${detail}"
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

# wait until the output of a program holds a Started line of a class, then print its endpoint, fail when the program
# ends or the line does not come within 20 s
started_endpoint() {
    local name="$1"
    local class="$2"
    local pid="$3"
    local line
    for _ in $(seq 1 200); do
        line="$(grep -m 1 -E "^Started ${class} on ${TCP_PATTERN}" "${WORK_DIRECTORY}/${name}.out" 2>/dev/null || true)"
        if [[ -n "${line}" ]]; then
            echo "${line}" | sed -E 's/^Started [A-Za-z]+ on //'
            return 0
        fi
        if ! kill -0 "${pid}" 2>/dev/null; then
            break
        fi
        sleep 0.1
    done
    echo "${name} did not print a Started ${class} line:" >&2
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

# start a viewer of room 1, expose its control endpoint in LAST_CONTROL
start_viewer() {
    local index="$1"
    start_program "viewer${index}" "${LANVIEW}" --room "${ROOM_ID}" --feed "${FEED_ENDPOINT}" \
        --recovery "${feed_recovery}" --control "${WILDCARD}"
    viewer_pids[index]=${LAST_PID}
    viewer_controls[index]="$(started_endpoint "viewer${index}" ControlServer "${LAST_PID}")" || exit 1
}

# the room node without a lobby, its snapshot PUB carries the room topics
start_program room "${ROOM}" --endpoint "${WILDCARD}" --snapshot-endpoint "${WILDCARD}" \
    --spectator-endpoint "${WILDCARD}" --control "${WILDCARD}" --lobby "" --seed "${SEED}" --rooms 1 \
    --seconds $((RUN_SECONDS + 60))
room_pid=${LAST_PID}
room_control="$(started_endpoint room ControlServer "${room_pid}")" || exit 1
room_endpoint="$(started_endpoint room RoomServer "${room_pid}")" || exit 1
room_snapshot="$(started_endpoint room RoomSimulation "${room_pid}")" || exit 1

# the feed of the room node and every viewer but the late one
start_program lanfeed "${LANFEED}" --upstream "${room_snapshot}" --feed "${FEED_ENDPOINT}" --recovery "${WILDCARD}" \
    --control "${WILDCARD}"
feed_pid=${LAST_PID}
feed_control="$(started_endpoint lanfeed ControlServer "${feed_pid}")" || exit 1
feed_recovery="$(started_endpoint lanfeed LanRecovery "${feed_pid}")" || exit 1
viewer_pids=()
viewer_controls=()
for index in $(seq 1 $((VIEWER_COUNT - 1))); do
    start_viewer "${index}"
done
invariant started yes "loss ${LOSS_PERCENT} percent, feed ${FEED_ENDPOINT}, recovery ${feed_recovery}, ${VIEWER_COUNT} viewers"

# the bots play in room 1, the last viewer joins at half time
start_program bots "${BOTS}" --room "${room_endpoint}" --count "${BOT_COUNT}" --seed "${SEED}" \
    --seconds "${RUN_SECONDS}" --control ""
bots_pid=${LAST_PID}
sleep $((RUN_SECONDS / 2))
start_viewer "${VIEWER_COUNT}"
wait "${bots_pid}" 2>/dev/null || true

# the stop of the room node silences the feed, every viewer recovers once after the silence of the feed
stop_program "${room_control}" "${room_pid}"
sleep 3

# the feed sent every snapshot that it received once and refused none
read_statistics "${feed_control}" lanfeed
feed_received="$(statistic lanfeed received)"
feed_sent="$(statistic lanfeed sent)"
feed_oversize="$(statistic lanfeed oversize)"
feed_dropped="$(statistic lanfeed dropped)"
feed_malformed="$(statistic lanfeed malformed)"
newest_tick="$(statistic lanfeed newest_tick)"
if [[ "${feed_sent}" -gt 0 && "${feed_received}" == "${feed_sent}" && "${feed_oversize}" == "0" \
      && "${feed_dropped}" == "0" && "${feed_malformed}" == "0" ]]; then
    invariant snapshots_sent yes "every snapshot that reached the feed went out once as a datagram"
else
    invariant snapshots_sent no \
        "received ${feed_received}, sent ${feed_sent}, oversize ${feed_oversize}, dropped ${feed_dropped}, malformed ${feed_malformed}"
fi

# every viewer received part of the feed or all of it, found gaps only under loss, recovered and shows the newest tick
received_failures=""
gap_failures=""
recovery_failures=""
tick_failures=""
for index in $(seq 1 "${VIEWER_COUNT}"); do
    read_statistics "${viewer_controls[index]}" "viewer${index}"
    received="$(statistic "viewer${index}" received)"
    gaps="$(statistic "viewer${index}" gaps)"
    missing="$(statistic "viewer${index}" missing)"
    recoveries="$(statistic "viewer${index}" recoveries)"
    shown_tick="$(statistic "viewer${index}" shown_tick)"
    echo "measured,arena_lanfeed,viewer ${index},loss ${LOSS_PERCENT} percent,received ${received} of ${feed_sent}," \
        "gaps ${gaps}, missing ${missing}, recoveries ${recoveries}, shown tick ${shown_tick} of ${newest_tick}"
    if [[ "${received}" -le 0 || "${received}" -gt "${feed_sent}" ]]; then
        received_failures+=" ${index}"
    fi
    if [[ "${LOSS_PERCENT}" -gt 0 && "${gaps}" == "0" ]] || [[ "${LOSS_PERCENT}" == "0" && "${gaps}" != "0" ]]; then
        gap_failures+=" ${index}"
    fi
    if [[ "${recoveries}" -lt 1 ]]; then
        recovery_failures+=" ${index}"
    fi
    if [[ "${newest_tick}" -le 0 || "${shown_tick}" != "${newest_tick}" ]]; then
        tick_failures+=" ${index}"
    fi
done
if [[ -z "${received_failures}" ]]; then
    invariant received yes "every viewer received datagrams, none more than the feed sent"
else
    invariant received no "viewers${received_failures}"
fi
if [[ -z "${gap_failures}" && "${LOSS_PERCENT}" -gt 0 ]]; then
    invariant gaps yes "every viewer found gaps by the sequence of the room topic"
elif [[ -z "${gap_failures}" ]]; then
    invariant gaps yes "no viewer found a gap without loss"
else
    invariant gaps no "viewers${gap_failures}"
fi
if [[ -z "${recovery_failures}" ]]; then
    invariant recoveries yes "every viewer recovered the state of the feed over TCP"
else
    invariant recoveries no "viewers${recovery_failures}"
fi
if [[ -z "${tick_failures}" ]]; then
    invariant newest_tick yes "every viewer shows tick ${newest_tick}, the newest tick of the feed"
else
    invariant newest_tick no "viewers${tick_failures} do not show tick ${newest_tick}"
fi

# stop the viewers and the feed
for index in $(seq 1 "${VIEWER_COUNT}"); do
    stop_program "${viewer_controls[index]}" "${viewer_pids[index]}"
done
stop_program "${feed_control}" "${feed_pid}"

# report the result
echo "arena_lanfeed_test: ${failed_count} failed"
if [[ "${failed_count}" -ne 0 ]]; then
    exit 1
fi
exit 0
