#!/bin/bash

#
# arena_replay_test.sh
#
# End-to-end test of the arena replays with real processes on 127.0.0.1.
#
# The script builds nothing, the build directory must hold netcom_arena_room, netcom_arena_bots, netcom_arena_replay and
# netcom_cli.
# The golden leg replays tests/test_data/arena/golden_match.replay and compares its final checksum with the one in
# tests/test_data/arena/golden_match.checksum, netcom_arena_replay prints "replay: equal to golden".
# The live leg runs a room node with --record and scripted bots for a few seconds, stops the node through its control
# endpoint, replays the new file and requires every recorded keyframe checksum to be reached again (mismatches 0).
# A third leg replays a copy of the live file cut at half its size: the torn record at the cut is skipped and counted. A
# cut that falls on a record boundary tears nothing, so one byte less is cut then, which always lies inside a record.
# Every program binds tcp://127.0.0.1:* and the script reads the bound endpoint from its "Started <Class> on
# <endpoint>" line, so no port is fixed. Every case runs before the exit code is set, 0 means that every case passed.
#
# The golden files are made by the test of the bots, not by a running room: Room plays three scripted players for 600 ticks
# with fixed wall times, so the bytes are the same on every run. To make them again after a change of the replay format:
#   NETCOM_TEST_REGENERATE_GOLDEN=1 ./netcom_test "[testRegenerateGolden]"   (in the build directory, it writes tests/test_data/arena)
# then review the diff, run "./netcom_test [testGolden]" and this script, and commit both files with the reason.
#
# usage: tests/e2e/arena_replay_test.sh [build directory] [--seconds N] [--seed N]
#

set -euo pipefail

# settings with overridable defaults
SOURCE_DIRECTORY="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
readonly SOURCE_DIRECTORY
BUILD_DIRECTORY="${BUILD_DIRECTORY:-${SOURCE_DIRECTORY}/build}"
readonly TIMEOUT_SECONDS="${TIMEOUT_SECONDS:-60}"
SECONDS_OF_MATCH=5
SEED=1

# print the usage text
print_usage() {
    echo "usage: tests/e2e/arena_replay_test.sh [build directory] [--seconds N] [--seed N]"
    echo "  build directory  CMake build directory with the arena programs (default ${BUILD_DIRECTORY})"
    echo "  --seconds N      length of the live match in seconds (default ${SECONDS_OF_MATCH})"
    echo "  --seed N         seed of the room and the bots of the live match (default ${SEED})"
    echo "  TIMEOUT_SECONDS stops a program after that time (default ${TIMEOUT_SECONDS})"
}

# parse the arguments
BUILD_GIVEN="false"
while [[ $# -gt 0 ]]; do
    case "$1" in
        --help) print_usage; exit 0 ;;
        --seconds) SECONDS_OF_MATCH="${2:-}"; shift 2 || { print_usage >&2; exit 64; } ;;
        --seed) SEED="${2:-}"; shift 2 || { print_usage >&2; exit 64; } ;;
        -*) echo "unknown option: $1" >&2; print_usage >&2; exit 64 ;;
        *)
            if [[ "${BUILD_GIVEN}" == "true" ]]; then
                echo "unexpected argument: $1" >&2
                print_usage >&2
                exit 64
            fi
            BUILD_DIRECTORY="$1"
            BUILD_GIVEN="true"
            shift
            ;;
    esac
done
for value in "${SECONDS_OF_MATCH}" "${SEED}"; do
    if [[ ! "${value}" =~ ^[0-9]+$ ]]; then
        echo "--seconds and --seed need a number, got: ${value}" >&2
        exit 64
    fi
done
readonly SECONDS_OF_MATCH
readonly SEED

BUILD_DIRECTORY="$(cd "${BUILD_DIRECTORY}" && pwd)"
readonly BUILD_DIRECTORY
readonly ROOM="${BUILD_DIRECTORY}/netcom_arena_room"
readonly BOTS="${BUILD_DIRECTORY}/netcom_arena_bots"
readonly REPLAY="${BUILD_DIRECTORY}/netcom_arena_replay"
readonly CLI="${BUILD_DIRECTORY}/netcom_cli"
readonly GOLDEN_REPLAY="${SOURCE_DIRECTORY}/tests/test_data/arena/golden_match.replay"
readonly GOLDEN_CHECKSUM_FILE="${SOURCE_DIRECTORY}/tests/test_data/arena/golden_match.checksum"
for program in "${ROOM}" "${BOTS}" "${REPLAY}" "${CLI}"; do
    if [[ ! -x "${program}" ]]; then
        echo "${program} is not built" >&2
        exit 1
    fi
done
for file in "${GOLDEN_REPLAY}" "${GOLDEN_CHECKSUM_FILE}"; do
    if [[ ! -f "${file}" ]]; then
        echo "${file} is missing" >&2
        exit 1
    fi
done
WORK_DIRECTORY="$(mktemp -d)"
readonly WORK_DIRECTORY

# stop the programs that are still running and remove the work directory on exit
clean_up() {
    local job
    for job in $(jobs -p); do
        kill "${job}" 2>/dev/null || true
    done
    rm -rf "${WORK_DIRECTORY}"
}
trap clean_up EXIT

# count the cases
passed_count=0
failed_count=0

# report a case
report() {
    local name="$1"
    local result="$2"
    if [[ "${result}" == "pass" ]]; then
        echo "passed   ${name}"
        passed_count=$((passed_count + 1))
    else
        echo "failed   ${name}" >&2
        failed_count=$((failed_count + 1))
    fi
}

# run the replay tool with the timeout, keep its output in files and print its exit code
run_replay() {
    local exit_code=0
    timeout "${TIMEOUT_SECONDS}" "${REPLAY}" "$@" > "${WORK_DIRECTORY}/replay.txt" 2> "${WORK_DIRECTORY}/replay.err" || exit_code=$?
    echo "${exit_code}"
}

# wait until a file holds a line that matches the pattern, then print the matching line
wait_for_line() {
    local file="$1"
    local pattern="$2"
    for _ in $(seq 1 100); do
        if grep -E -q "${pattern}" "${file}" 2>/dev/null; then
            grep -E -m 1 "${pattern}" "${file}"
            return 0
        fi
        sleep 0.1
    done
    return 1
}

# get the endpoint of a "Started <Class> on <endpoint>" line
get_endpoint() {
    sed -E 's/^Started [A-Za-z]+ on //'
}

# stop a program through its control endpoint and wait for its end, a program that does not end in time is killed
stop_program() {
    local job="$1"
    local control_endpoint="$2"
    local name="$3"
    "${CLI}" control "${control_endpoint}" stop > /dev/null 2>&1 || true
    if ! timeout "${TIMEOUT_SECONDS}" tail --pid="${job}" -f /dev/null; then
        echo "${name} did not stop within ${TIMEOUT_SECONDS} s and is killed" >&2
        kill -9 "${job}" 2>/dev/null || true
    fi
    wait "${job}" 2>/dev/null || true
}

# leg 1: the golden replay reaches the checksum of the golden file
golden_checksum="$(tr -d '\n' < "${GOLDEN_CHECKSUM_FILE}")"
exit_code="$(run_replay "${GOLDEN_REPLAY}" --golden "${golden_checksum}")"
if [[ "${exit_code}" == "0" ]] && grep -q "^replay: equal to golden$" "${WORK_DIRECTORY}/replay.txt"; then
    report "golden replay is equal to golden" "pass"
else
    report "golden replay is equal to golden" "fail"
fi

# the golden replay differs from a wrong checksum with the exit code 1
exit_code="$(run_replay "${GOLDEN_REPLAY}" --golden 00000000)"
if [[ "${exit_code}" == "1" ]] && grep -q "^replay: differs from golden 00000000" "${WORK_DIRECTORY}/replay.txt"; then
    report "golden replay differs from a wrong checksum" "pass"
else
    report "golden replay differs from a wrong checksum" "fail"
fi

# --print-checksum prints the line of the golden file
exit_code="$(run_replay "${GOLDEN_REPLAY}" --print-checksum)"
if [[ "${exit_code}" == "0" && "$(tr -d '\n' < "${WORK_DIRECTORY}/replay.txt")" == "${golden_checksum}" ]]; then
    report "golden replay prints its checksum" "pass"
else
    report "golden replay prints its checksum" "fail"
fi

# leg 2: a live match, recorded by a room node and played by scripted bots
mkdir -p "${WORK_DIRECTORY}/records"
cat > "${WORK_DIRECTORY}/walk.txt" <<'SCRIPT'
# a walk with a few shots
12 d
8 s
12 a
6 f
10 w
4 -
SCRIPT
timeout "${TIMEOUT_SECONDS}" "${ROOM}" --endpoint "tcp://127.0.0.1:*" --snapshot-endpoint "tcp://127.0.0.1:*" \
    --spectator-endpoint "tcp://127.0.0.1:*" --control "tcp://127.0.0.1:*" --lobby "" --seed "${SEED}" \
    --room-size 4 --rooms 2 --record "${WORK_DIRECTORY}/records" --seconds $((SECONDS_OF_MATCH + 20)) \
    > "${WORK_DIRECTORY}/room.txt" 2> "${WORK_DIRECTORY}/room.err" &
room_job=$!
live_file=""
started_line="$(wait_for_line "${WORK_DIRECTORY}/room.txt" '^Started RoomServer on tcp://127\.0\.0\.1:[0-9]+$' || true)"
control_line="$(wait_for_line "${WORK_DIRECTORY}/room.txt" '^Started ControlServer on tcp://127\.0\.0\.1:[0-9]+$' || true)"
if [[ -n "${started_line}" && -n "${control_line}" ]]; then
    endpoint="$(echo "${started_line}" | get_endpoint)"
    room_control="$(echo "${control_line}" | get_endpoint)"
    bots_exit_code=0
    timeout "${TIMEOUT_SECONDS}" "${BOTS}" --room "${endpoint}" --count 3 --first-index 100 --seed "${SEED}" \
        --behaviour scripted --script "${WORK_DIRECTORY}/walk.txt" --seconds "${SECONDS_OF_MATCH}" --control "" \
        > "${WORK_DIRECTORY}/bots.txt" 2> "${WORK_DIRECTORY}/bots.err" || bots_exit_code=$?

    # stop the node through its control endpoint, it closes the matches and their replay files
    stop_program "${room_job}" "${room_control}" "the room node"
    if [[ "${bots_exit_code}" == "0" ]] && grep -q "^bots: 3 playing 3 gave-up 0 kicked 0 refused 0 inputs [1-9][0-9]*$" "${WORK_DIRECTORY}/bots.txt"; then
        report "scripted bots play the live match" "pass"
    else
        report "scripted bots play the live match" "fail"
    fi
    live_file="$(find "${WORK_DIRECTORY}/records" -name 'room-*.replay' | sort | head -n 1)"
else
    kill "${room_job}" 2>/dev/null || true
    report "scripted bots play the live match" "fail"
fi

# the recorded match replays without a mismatch
if [[ -n "${live_file}" ]]; then
    exit_code="$(run_replay "${live_file}")"
    if [[ "${exit_code}" == "0" ]] && grep -q "mismatches 0$" "${WORK_DIRECTORY}/replay.txt" \
       && grep -E -q "checksums [1-9][0-9]* " "${WORK_DIRECTORY}/replay.txt"; then
        report "live replay has no mismatch" "pass"
    else
        report "live replay has no mismatch" "fail"
    fi
else
    report "live replay has no mismatch" "fail"
fi

# leg 3: a copy of the live file cut at half its size replays up to the torn record and counts its bytes
cut_passed="fail"
if [[ -n "${live_file}" ]]; then
    live_size="$(wc -c < "${live_file}")"
    cut_file="${WORK_DIRECTORY}/cut.replay"
    for cut_size in $((live_size / 2)) $((live_size / 2 - 1)); do
        head -c "${cut_size}" "${live_file}" > "${cut_file}"
        exit_code="$(run_replay "${cut_file}")"
        if [[ "${exit_code}" == "0" ]] \
           && grep -E -q "mismatches 0 skipped [1-9][0-9]* bytes$" "${WORK_DIRECTORY}/replay.txt"; then
            cut_passed="pass"
            break
        fi
    done
fi
report "cut replay skips its torn record" "${cut_passed}"

# notify the user
if [[ ${failed_count} -gt 0 ]]; then
    echo "arena replay cases failed: ${failed_count}, passed: ${passed_count}" >&2
    exit 1
fi
echo "arena replay cases passed: ${passed_count}"
