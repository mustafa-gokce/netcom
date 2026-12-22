#!/bin/bash

#
# arena_load_test.sh
#
# Load day of the arena with real processes on 127.0.0.1: a lobby, two room nodes and processes of bots.
#
# The script builds nothing, the build directory must hold netcom_arena_lobby, netcom_arena_room, netcom_arena_bots and
# netcom_cli. The lobby writes a new ticket key that it shares with both nodes, netcom_cli keygen writes the arena_room
# CURVE key pair of the nodes: the bots pin the key of their node from the answer of the lobby and play on CURVE. The
# lobby itself runs without a key pair, because a room node reports to the lobby over a plain DEALER and a lobby on
# CURVE would refuse its reports; the node tokens of the ticket key keep a stranger from registering a node.
# It raises the soft limit of open files to the hard limit with ulimit -n, no root needed, and prints the limits used.
# The bots are split over --processes netcom_arena_bots processes, each with its --first-index, so the names differ.
# The lobby places them into --rooms rooms; with --relay PROFILE a quarter of the bots talks to the lobby through
# tools/hostile_relay.py with that profile. (The room nodes check tickets, so a bot can not join a node without the
# lobby; the relay therefore sits in front of the lobby, where the bots ask for their room, and not in front of a node.)
# Halfway through the run room node 2 is killed: the lobby must re-place every player of it, the count of its
# "re-placed N players" lines must equal the players of node 2, and their match state is lost by design.
# At the end the control endpoints give the statistics: the tick p99 of the surviving node must stay within
# --budget-ms, no bot may have given up or been kicked or refused (each bots process prints its summary line), the
# players of the killed node come back through their reservations, and the resident memory of node 1, sampled once a
# second, must stay within a quarter above its reference, taken after the re-placed players settled in (invariant
# "memory flat"). Every invariant is printed as an "invariant,arena,NAME,ok|FAILED,DETAIL" line with the measured
# lines after it.
# The script is the load driver of tools/run_load_test.sh arena as well, which passes the build directory, --size,
# --seed and its further options: smoke is the size of every push (32 bots, 4 rooms, 36 seconds, the shortest run that
# lets the re-placed players settle and leaves seconds for the memory check), full the size of the nightly load job (100
# bots, 4 rooms, 60 seconds, the size of CI) and soak 200 bots for 30 minutes; an explicit option overrides the value of
# the size, the 1000 bots of L106 are given as options.
# The lobby and the nodes end by themselves TIMEOUT_SECONDS after the run if the script is killed, and every wait of
# the script is bounded by TIMEOUT_SECONDS.
# The programs run inside the work directory with the core size limit raised to the hard limit, so a program that
# aborts leaves its core there where the system writes cores to the working directory. A run that fails keeps the work
# directory with the output of every program, KEEP_WORK_DIRECTORY keeps it after a run that passed as well.
# The measured lines are "measured,arena,bots=B;rooms=R,tick_p50|tick_p99|bytes_per_second_per_player,VALUE,UNIT".
# Every case runs before the exit code is set, 0 means that every invariant held.
#
# usage: tests/e2e/arena_load_test.sh [build directory] [--size SIZE] [--bots N] [--rooms N] [--seconds N]
#        [--budget-ms N] [--seed N] [--processes N] [--relay PROFILE]
#

set -euo pipefail

# settings with overridable defaults
SOURCE_DIRECTORY="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
readonly SOURCE_DIRECTORY
BUILD_DIRECTORY="${BUILD_DIRECTORY:-${SOURCE_DIRECTORY}/build}"
readonly TIMEOUT_SECONDS="${TIMEOUT_SECONDS:-120}"
SIZE="smoke"
BOT_COUNT=""
ROOM_COUNT=""
SECONDS_OF_RUN=""
BUDGET_MSEC=8
SEED=1
PROCESS_COUNT=""
RELAY_PROFILE=""

# print the usage text
print_usage() {
    echo "usage: tests/e2e/arena_load_test.sh [build directory] [--size SIZE] [--bots N] [--rooms N] [--seconds N]"
    echo "       [--budget-ms N] [--seed N] [--processes N] [--relay PROFILE]"
    echo "  build directory  CMake build directory with the arena programs (default ${BUILD_DIRECTORY})"
    echo "  --size SIZE      smoke (32 bots, 4 rooms, 36 s), full (100, 4, 60 s) or soak (200, 4, 1800 s) (default ${SIZE})"
    echo "  --bots N         bots of the run, at most 500 per process (default of the size)"
    echo "  --rooms N        rooms that the lobby fills with the bots (default of the size)"
    echo "  --seconds N      length of the run, room node 2 is killed halfway (default of the size)"
    echo "  --budget-ms N    tick budget, a tick p99 above it fails the run (default ${BUDGET_MSEC})"
    echo "  --seed N         seed of the rooms and the bots (default ${SEED})"
    echo "  --processes N    netcom_arena_bots processes that share the bots (default of the size, 250 bots each at most)"
    echo "  --relay PROFILE  profile of tools/hostile_relay.py for a quarter of the bots, such as wan (default none)"
    echo "  TIMEOUT_SECONDS bounds every wait and ends the programs that long after the run (default ${TIMEOUT_SECONDS})"
    echo "  KEEP_WORK_DIRECTORY keeps the work directory with the logs after a run that passed, a failed run keeps it always"
}

# parse the arguments
BUILD_GIVEN="false"
while [[ $# -gt 0 ]]; do
    case "$1" in
        --help) print_usage; exit 0 ;;
        --size) SIZE="${2:-}"; shift 2 || { print_usage >&2; exit 64; } ;;
        --bots) BOT_COUNT="${2:-}"; shift 2 || { print_usage >&2; exit 64; } ;;
        --rooms) ROOM_COUNT="${2:-}"; shift 2 || { print_usage >&2; exit 64; } ;;
        --seconds) SECONDS_OF_RUN="${2:-}"; shift 2 || { print_usage >&2; exit 64; } ;;
        --budget-ms) BUDGET_MSEC="${2:-}"; shift 2 || { print_usage >&2; exit 64; } ;;
        --seed) SEED="${2:-}"; shift 2 || { print_usage >&2; exit 64; } ;;
        --processes) PROCESS_COUNT="${2:-}"; shift 2 || { print_usage >&2; exit 64; } ;;
        --relay) RELAY_PROFILE="${2:-}"; shift 2 || { print_usage >&2; exit 64; } ;;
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
PROCESS_GIVEN="${PROCESS_COUNT}"
case "${SIZE}" in
    smoke) BOT_COUNT="${BOT_COUNT:-32}"; ROOM_COUNT="${ROOM_COUNT:-4}"; SECONDS_OF_RUN="${SECONDS_OF_RUN:-36}"; PROCESS_COUNT="${PROCESS_COUNT:-2}" ;;
    full) BOT_COUNT="${BOT_COUNT:-100}"; ROOM_COUNT="${ROOM_COUNT:-4}"; SECONDS_OF_RUN="${SECONDS_OF_RUN:-60}"; PROCESS_COUNT="${PROCESS_COUNT:-2}" ;;
    soak) BOT_COUNT="${BOT_COUNT:-200}"; ROOM_COUNT="${ROOM_COUNT:-4}"; SECONDS_OF_RUN="${SECONDS_OF_RUN:-1800}"; PROCESS_COUNT="${PROCESS_COUNT:-2}" ;;
    *) echo "unknown size: '${SIZE}', expected smoke, full or soak" >&2; print_usage >&2; exit 64 ;;
esac
for value in "${BOT_COUNT}" "${ROOM_COUNT}" "${SECONDS_OF_RUN}" "${BUDGET_MSEC}" "${SEED}" "${PROCESS_COUNT}"; do
    if [[ ! "${value}" =~ ^[0-9]+$ ]]; then
        echo "--bots, --rooms, --seconds, --budget-ms, --seed and --processes need a number, got: ${value}" >&2
        exit 64
    fi
done

# without --processes a process runs 250 bots at most, so 1000 bots run in 4 processes
readonly BOTS_PER_DEFAULT_PROCESS=250
default_process_count=$(( (BOT_COUNT + BOTS_PER_DEFAULT_PROCESS - 1) / BOTS_PER_DEFAULT_PROCESS ))
if [[ -z "${PROCESS_GIVEN}" && "${default_process_count}" -gt "${PROCESS_COUNT}" ]]; then
    PROCESS_COUNT="${default_process_count}"
fi
readonly SIZE BOT_COUNT ROOM_COUNT SECONDS_OF_RUN BUDGET_MSEC SEED PROCESS_COUNT RELAY_PROFILE

# the programs run inside the work directory, so a build directory that exists is named by its absolute path
BUILD_DIRECTORY="$(cd "${BUILD_DIRECTORY}" 2>/dev/null && pwd || echo "${BUILD_DIRECTORY}")"
readonly BUILD_DIRECTORY
readonly LOBBY="${BUILD_DIRECTORY}/netcom_arena_lobby"
readonly ROOM="${BUILD_DIRECTORY}/netcom_arena_room"
readonly BOTS="${BUILD_DIRECTORY}/netcom_arena_bots"
readonly CLI="${BUILD_DIRECTORY}/netcom_cli"
for program in "${LOBBY}" "${ROOM}" "${BOTS}" "${CLI}"; do
    if [[ ! -x "${program}" ]]; then
        echo "${program} is not built" >&2
        exit 1
    fi
done
if [[ "${BOT_COUNT}" -lt "${ROOM_COUNT}" || "${PROCESS_COUNT}" -lt 1 || "${PROCESS_COUNT}" -gt "${BOT_COUNT}" ]]; then
    echo "--bots must be at least --rooms and --processes between 1 and --bots" >&2
    exit 64
fi
readonly BOTS_PER_PROCESS_LIMIT=500
if [[ $(( (BOT_COUNT + PROCESS_COUNT - 1) / PROCESS_COUNT )) -gt "${BOTS_PER_PROCESS_LIMIT}" ]]; then
    echo "at most ${BOTS_PER_PROCESS_LIMIT} bots fit into one process, raise --processes" >&2
    exit 64
fi
WORK_DIRECTORY="$(mktemp -d)"
readonly WORK_DIRECTORY

# stop every program that is still running, remove the work directory of a run that passed and keep it otherwise
run_passed="false"
# shellcheck disable=SC2317,SC2329 # the EXIT trap calls it, shellcheck 0.9 and 0.11 do not see that
clean_up() {
    local job
    for job in $(jobs -p); do
        kill "${job}" 2>/dev/null || true
    done
    if [[ -n "${KEEP_WORK_DIRECTORY:-}" || "${run_passed}" != "true" ]]; then
        echo "the logs are in ${WORK_DIRECTORY}"
    else
        cd / && rm -rf "${WORK_DIRECTORY}"
    fi
}
trap clean_up EXIT

# run the programs inside the work directory, a program that aborts may leave its core there
cd "${WORK_DIRECTORY}"
ulimit -c "$(ulimit -H -c)" 2>/dev/null || true

# raise the soft limit of open files to the hard limit, no root needed, every socket of a bot is a file
ulimit_before="$(ulimit -n)"
ulimit -n "$(ulimit -H -n)" 2>/dev/null || true
echo "ulimit -n: soft limit ${ulimit_before} raised to $(ulimit -n), hard limit $(ulimit -H -n)"

# count the invariants
failed_count=0

# print an invariant line, the detail may contain commas
invariant() {
    local name="$1"
    local result="$2"
    local detail="$3"
    if [[ "${result}" == "ok" ]]; then
        echo "invariant,arena,${name},ok,${detail}"
    else
        echo "invariant,arena,${name},FAILED,${detail}"
        failed_count=$((failed_count + 1))
    fi
}

# wait until a file holds a line that matches the pattern, then print the matching line
wait_for_line() {
    local file="$1"
    local pattern="$2"
    for _ in $(seq 1 150); do
        if grep -a -E -q "${pattern}" "${file}" 2>/dev/null; then
            grep -a -E -m 1 "${pattern}" "${file}"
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

# get the value of a counter from the control statistics of a program, 0 when the program does not answer
get_statistic() {
    local control_endpoint="$1"
    local counter="$2"
    local value
    value="$(timeout 10 "${CLI}" control "${control_endpoint}" statistics --timeout 1000 2>/dev/null | awk -v counter="${counter}" '$1 == counter { print $2 }' | head -n 1)"
    echo "${value:-0}"
}

# get the resident memory of a process in KiB, empty when the process is gone
get_resident_memory() {
    awk '$1 == "VmRSS:" { print $2 }' "/proc/$1/status" 2>/dev/null || true
}

# stop a program through its control endpoint and wait for its end, a program that does not end in time is killed;
# the exit status of the program lands in stopped_status, an abort before the stop included
stopped_status=0
stop_program() {
    local job="$1"
    local control_endpoint="$2"
    local name="$3"
    "${CLI}" control "${control_endpoint}" stop > /dev/null 2>&1 || true
    if ! timeout "${TIMEOUT_SECONDS}" tail --pid="${job}" -f /dev/null; then
        echo "${name} did not stop within ${TIMEOUT_SECONDS} s and is killed" >&2
        kill -9 "${job}" 2>/dev/null || true
    fi
    stopped_status=0
    wait "${job}" 2>/dev/null || stopped_status=$?
}

# the ticket key that the lobby and the nodes share, written by the lobby and never printed
readonly TICKET_KEY="${WORK_DIRECTORY}/ticket.key"
if ! "${LOBBY}" --generate-ticket-key "${TICKET_KEY}" > "${WORK_DIRECTORY}/ticket.out" 2>&1; then
    echo "the lobby could not write the ticket key:" >&2
    cat "${WORK_DIRECTORY}/ticket.out" >&2
    exit 1
fi

# the CURVE key pair of the room nodes, the bots get its public key from the lobby
readonly KEY_DIRECTORY="${WORK_DIRECTORY}/keys"
mkdir -p "${KEY_DIRECTORY}"
if ! "${CLI}" keygen --directory "${KEY_DIRECTORY}" --name arena_room > "${WORK_DIRECTORY}/keygen.out" 2>&1; then
    echo "netcom_cli could not write the key pair of the room nodes:" >&2
    cat "${WORK_DIRECTORY}/keygen.out" >&2
    exit 1
fi

# a program that outlives a killed script ends by itself this long after the run
readonly PROGRAM_SECONDS=$(( SECONDS_OF_RUN + TIMEOUT_SECONDS ))

# the bots play a few seconds longer than the run, so the numbers at its end are read while every bot still plays
readonly BOT_SECONDS=$(( SECONDS_OF_RUN + 5 ))

# the players of one room, every room of a node can take the players of the other node
ROOM_SIZE=$(( (BOT_COUNT + ROOM_COUNT - 1) / ROOM_COUNT ))
if [[ "${ROOM_SIZE}" -gt 64 ]]; then
    ROOM_SIZE=64
fi
readonly ROOM_SIZE

# the budget is the budget of an optimised build, the line names the build type of the programs
build_type="$(grep -E '^CMAKE_BUILD_TYPE:' "${BUILD_DIRECTORY}/CMakeCache.txt" 2>/dev/null | cut -d= -f2 || true)"
echo "arena load: ${BOT_COUNT} bots in ${PROCESS_COUNT} processes, ${ROOM_COUNT} rooms of up to ${ROOM_SIZE}, ${SECONDS_OF_RUN} s, seed ${SEED}, relay ${RELAY_PROFILE:-none}, build type ${build_type:-unknown}"

# the lobby
"${LOBBY}" --endpoint "tcp://127.0.0.1:*" --spectator-endpoint "tcp://127.0.0.1:*" --control "tcp://127.0.0.1:*" \
    --ticket-key "${TICKET_KEY}" --room-size "${ROOM_SIZE}" --seed "${SEED}" --seconds "${PROGRAM_SECONDS}" \
    > "${WORK_DIRECTORY}/lobby.out" 2> "${WORK_DIRECTORY}/lobby.err" &
lobby_job=$!
lobby_endpoint=""
lobby_control=""
if wait_for_line "${WORK_DIRECTORY}/lobby.out" '^Started Lobby on tcp://' > "${WORK_DIRECTORY}/lobby.line"; then
    lobby_endpoint="$(get_endpoint < "${WORK_DIRECTORY}/lobby.line")"
    lobby_control="$(wait_for_line "${WORK_DIRECTORY}/lobby.out" '^Started ControlServer on tcp://' | get_endpoint)"
fi
if [[ -z "${lobby_endpoint}" || -z "${lobby_control}" ]]; then
    echo "the lobby did not start" >&2
    exit 1
fi

# the room nodes: node N has its own ports because the endpoints are wildcards, and report to the lobby
node_control=()
node_job=()
for node in 1 2; do
    "${ROOM}" --node "${node}" --lobby "${lobby_endpoint}" --advertise 127.0.0.1 --ticket-key "${TICKET_KEY}" \
        --keys "${KEY_DIRECTORY}" --room-size "${ROOM_SIZE}" --rooms "${ROOM_COUNT}" --seed $(( SEED + node * 1000 )) \
        --endpoint "tcp://127.0.0.1:*" --snapshot-endpoint "tcp://127.0.0.1:*" --spectator-endpoint "tcp://127.0.0.1:*" \
        --control "tcp://127.0.0.1:*" --seconds "${PROGRAM_SECONDS}" \
        > "${WORK_DIRECTORY}/node${node}.out" 2> "${WORK_DIRECTORY}/node${node}.err" &
    node_job[node]=$!
    node_control[node]="$(wait_for_line "${WORK_DIRECTORY}/node${node}.out" '^Started ControlServer on tcp://' | get_endpoint || true)"
    if [[ -z "${node_control[node]}" ]]; then
        echo "room node ${node} did not start" >&2
        exit 1
    fi
done

# the lobby sees both nodes after their first reports
nodes_seen=""
for _ in $(seq 1 100); do
    if [[ "$(get_statistic "${lobby_control}" nodes)" == "2" ]]; then
        nodes_seen="yes"
        break
    fi
    sleep 0.2
done
if [[ -z "${nodes_seen}" ]]; then
    echo "the lobby did not see both room nodes" >&2
    exit 1
fi

# a quarter of the bots goes through the relay when a profile is given
relay_bots=0
relay_endpoint=""
if [[ -n "${RELAY_PROFILE}" ]]; then
    lobby_address="${lobby_endpoint#tcp://}"
    python3 "${SOURCE_DIRECTORY}/tools/hostile_relay.py" --target "${lobby_address}" --listen 127.0.0.1:0 \
        --profile "${RELAY_PROFILE}" --seed "${SEED}" > "${WORK_DIRECTORY}/relay.out" 2> "${WORK_DIRECTORY}/relay.err" &
    if relay_line="$(wait_for_line "${WORK_DIRECTORY}/relay.out" '^Started HostileRelay on tcp://')"; then
        relay_endpoint="$(echo "${relay_line}" | get_endpoint)"
        relay_bots=$(( BOT_COUNT / 4 ))
    else
        echo "the relay did not start" >&2
        exit 1
    fi
fi

# split the other bots over the processes, each process names its bots from its own first index
direct_bots=$(( BOT_COUNT - relay_bots ))
bot_job=()
first_index=0
process_total="${PROCESS_COUNT}"
for process in $(seq 1 "${process_total}"); do
    count=$(( direct_bots / process_total + (process <= direct_bots % process_total ? 1 : 0) ))
    "${BOTS}" --lobby "${lobby_endpoint}" --count "${count}" --first-index "${first_index}" --seed "${SEED}" \
        --seconds "${BOT_SECONDS}" \
        > "${WORK_DIRECTORY}/bots${process}.out" 2> "${WORK_DIRECTORY}/bots${process}.err" &
    bot_job+=("$!")
    first_index=$(( first_index + count ))
done
if [[ "${relay_bots}" -gt 0 ]]; then
    "${BOTS}" --lobby "${relay_endpoint}" --count "${relay_bots}" --first-index "${first_index}" --seed "${SEED}" \
        --seconds "${BOT_SECONDS}" \
        > "${WORK_DIRECTORY}/bots-relay.out" 2> "${WORK_DIRECTORY}/bots-relay.err" &
    bot_job+=("$!")
fi
run_start="$(date +%s.%N)"

# sample the resident memory of node 1 once a second into memory.csv; the reference is the first sample from the node
# timeout after the kill on that grew at most SETTLE_PERCENT in SETTLE_SECONDS, so it follows the re-placed players
# into the node however long they take, and it leaves at least CHECK_SECONDS of the run to check against it; a node
# that did not settle by then, such as a small node on a slow runner that grows in steps of its allocator, takes its
# sample of that last second
readonly SETTLE_SECONDS=3
readonly SETTLE_PERCENT=2
readonly CHECK_SECONDS=4
memory_reference=""
memory_reference_second=""
memory_last=""
memory_samples=()
half_second=$(( SECONDS_OF_RUN / 2 ))
first_reference_second=$(( half_second + 3 + SETTLE_SECONDS ))
last_reference_second=$(( SECONDS_OF_RUN - CHECK_SECONDS ))
killed_players=0
bytes_before=0
players_before=0
time_before="${run_start}"
echo "second,resident_kib" > "${WORK_DIRECTORY}/memory.csv"
for second in $(seq 1 "${SECONDS_OF_RUN}"); do
    # sleep until the second of the run on the wall clock, so the work of the loop never stretches a long run past the
    # end of the bots
    pause="$(awk -v start="${run_start}" -v second="${second}" -v now="$(date +%s.%N)" \
        'BEGIN { pause = start + second - now; printf "%.3f", (pause > 0 ? pause : 0) }')"
    sleep "${pause}"
    memory="$(get_resident_memory "${node_job[1]}")"
    if [[ -n "${memory}" ]]; then
        memory_last="${memory}"
        memory_samples[second]="${memory}"
        echo "${second},${memory}" >> "${WORK_DIRECTORY}/memory.csv"
        earlier="${memory_samples[second - SETTLE_SECONDS]:-}"
        if [[ -z "${memory_reference}" && "${second}" -ge "${first_reference_second}" \
            && "${second}" -le "${last_reference_second}" && -n "${earlier}" \
            && $(( memory * 100 )) -le $(( earlier * (100 + SETTLE_PERCENT) )) ]]; then
            memory_reference="${memory}"
            memory_reference_second="${second}"
        fi
    fi

    # halfway: read the numbers of node 1 and the players of node 2, then kill node 2 without a goodbye
    if [[ "${second}" -eq "${half_second}" ]]; then
        killed_players="$(get_statistic "${node_control[2]}" players)"
        bytes_before="$(get_statistic "${node_control[1]}" snapshot_bytes)"
        players_before="$(get_statistic "${node_control[1]}" players)"
        time_before="$(date +%s.%N)"
        echo "halfway: killing room node 2 with ${killed_players} players"
        kill -9 "${node_job[2]}" 2>/dev/null || true
        { wait "${node_job[2]}"; } 2>/dev/null || true
    fi
done
time_after="$(date +%s.%N)"

# a node that did not settle takes its sample of the last reference second, so the band still bounds its growth
memory_settled="true"
if [[ -z "${memory_reference}" && "${first_reference_second}" -le "${last_reference_second}" \
    && -n "${memory_samples[last_reference_second]:-}" ]]; then
    memory_reference="${memory_samples[last_reference_second]}"
    memory_reference_second="${last_reference_second}"
    memory_settled="false"
fi

# the numbers of the surviving node 1 and of the lobby, read before anything is stopped
bytes_after="$(get_statistic "${node_control[1]}" snapshot_bytes)"
players_after="$(get_statistic "${node_control[1]}" players)"
tick_p50_us="$(get_statistic "${node_control[1]}" tick_time_p50_us)"
tick_p99_us="$(get_statistic "${node_control[1]}" tick_time_p99_us)"
rooms_after="$(get_statistic "${node_control[1]}" rooms)"
commands_dropped="$(get_statistic "${node_control[1]}" commands_dropped)"
sends_blocked="$(get_statistic "${node_control[1]}" sends_blocked)"
dead_nodes="$(get_statistic "${lobby_control}" dead_nodes)"
replaced_players="$(get_statistic "${lobby_control}" replaced_players)"

# let the bots end by themselves, they stop at their --seconds
for job in "${bot_job[@]}"; do
    timeout "${TIMEOUT_SECONDS}" tail --pid="${job}" -f /dev/null || true
done
playing_count=0
gave_up_count=0
kicked_count=0
refused_count=0
summary_count=0
for file in "${WORK_DIRECTORY}"/bots*.out; do
    # the last line of a bots process is its summary: bots, playing, gave-up, kicked, refused and inputs
    summary="$(grep -a -E '^bots: [0-9]+ playing [0-9]+ gave-up [0-9]+ kicked [0-9]+ refused [0-9]+ ' "${file}" \
        | tail -n 1 || true)"
    if [[ -n "${summary}" ]]; then
        echo "${file##*/}: ${summary}"
        read -r _ _ _ playing _ gave_up _ kicked _ refused _ <<< "${summary}"
        summary_count=$(( summary_count + 1 ))
        playing_count=$(( playing_count + playing ))
        gave_up_count=$(( gave_up_count + gave_up ))
        kicked_count=$(( kicked_count + kicked ))
        refused_count=$(( refused_count + refused ))
    fi
done
expected_summary_count="${PROCESS_COUNT}"
if [[ "${relay_bots}" -gt 0 ]]; then
    expected_summary_count=$(( PROCESS_COUNT + 1 ))
fi

# every bot left or ended, so node 1 frees every seat, a lost seat within the session expiry of the node
readonly SEAT_WAIT_SECONDS=40
seated_after=""
seat_wait_start="${SECONDS}"
while [[ $(( SECONDS - seat_wait_start )) -lt "${SEAT_WAIT_SECONDS}" ]]; do
    seated_after="$(get_statistic "${node_control[1]}" players)"
    if [[ "${seated_after}" == "0" ]]; then
        break
    fi
    sleep 1
done
seat_wait_seconds=$(( SECONDS - seat_wait_start ))

# stop node 1 and the lobby through their control endpoints, node 2 is dead already
stop_program "${node_job[1]}" "${node_control[1]}" "room node 1"
node_status="${stopped_status}"
stop_program "${lobby_job}" "${lobby_control}" "the lobby"
lobby_status="${stopped_status}"

# the lobby logged every re-placed room, the players of the lines add up to the players of the dead node
replaced_logged=0
while read -r count; do
    replaced_logged=$(( replaced_logged + count ))
done < <(grep -a -o -E 're-placed [0-9]+ players of room [0-9]+ on node [0-9]+ \(match state lost\)' "${WORK_DIRECTORY}/lobby.err" | awk '{ print $2 }')

# invariants
tick_p99_budget_us=$(( BUDGET_MSEC * 1000 ))
if [[ "${tick_p99_us}" -le "${tick_p99_budget_us}" ]]; then
    invariant "tick budget" ok "p99 ${tick_p99_us} us of at most ${tick_p99_budget_us} us"
else
    invariant "tick budget" FAILED "p99 ${tick_p99_us} us above ${tick_p99_budget_us} us"
fi
if [[ "${replaced_logged}" -eq "${killed_players}" && "${dead_nodes}" -ge 1 ]]; then
    invariant "players re-placed" ok "${replaced_logged} players of the ${killed_players} on node 2 in the lobby log, ${replaced_players} counted"
else
    invariant "players re-placed" FAILED "${replaced_logged} players in the lobby log, ${killed_players} on node 2, ${dead_nodes} dead nodes"
fi
# a bot that was kicked or refused stopped playing as well as one that gave up
bots_detail="${gave_up_count} gave up, ${kicked_count} kicked, ${refused_count} refused of ${BOT_COUNT} bots"
bots_detail="${bots_detail}, ${playing_count} playing at the end"
bots_detail="${bots_detail}, ${summary_count} of ${expected_summary_count} summaries"
stopped_count=$(( gave_up_count + kicked_count + refused_count ))
if [[ "${stopped_count}" -eq 0 && "${summary_count}" -eq "${expected_summary_count}" ]]; then
    invariant "no bot gave up" ok "${bots_detail}"
else
    invariant "no bot gave up" FAILED "${bots_detail}"
fi
# the detail names a reference that is not a settled sample
allowed_memory=$(( ${memory_reference:-0} * 125 / 100 ))
settle_detail=""
if [[ "${memory_settled}" != "true" ]]; then
    settle_detail=", node 1 did not settle from second ${first_reference_second}"
fi
if [[ "${first_reference_second}" -gt "${last_reference_second}" ]]; then
    invariant "memory flat" ok "not checked, the run is too short for a settled reference after the kill"
elif [[ -z "${memory_reference}" ]]; then
    invariant "memory flat" FAILED "node 1 did not settle and has no sample at second ${last_reference_second}, ${memory_last:-no} KiB at the end"
elif [[ "${memory_last}" -le "${allowed_memory}" ]]; then
    invariant "memory flat" ok "node 1 ${memory_last} KiB of at most ${allowed_memory} KiB, reference ${memory_reference} KiB at second ${memory_reference_second}${settle_detail}"
else
    invariant "memory flat" FAILED "node 1 ${memory_last} KiB, reference ${memory_reference} KiB at second ${memory_reference_second}${settle_detail}, at most ${allowed_memory} KiB"
fi
if [[ "${seated_after}" == "0" ]]; then
    invariant "no ghost seat" ok "node 1 freed every seat ${seat_wait_seconds} s after the bots ended"
else
    invariant "no ghost seat" FAILED "node 1 still seats ${seated_after:-unknown} players ${seat_wait_seconds} s after the bots ended"
fi
if [[ "${node_status}" -eq 0 && "${lobby_status}" -eq 0 ]]; then
    invariant "programs ended" ok "room node 1 and the lobby ended with 0 after their stop"
else
    invariant "programs ended" FAILED "room node 1 ended with ${node_status}, the lobby with ${lobby_status}"
fi

# measured values: the case names the bots and the rooms of the run
case_name="bots=${BOT_COUNT};rooms=${ROOM_COUNT}"
echo "measured,arena,${case_name},tick_p50,${tick_p50_us},us"
echo "measured,arena,${case_name},tick_p99,${tick_p99_us},us"
bytes_rate="$(awk -v a="${bytes_before}" -v b="${bytes_after}" -v t0="${time_before}" -v t1="${time_after}" \
    -v p0="${players_before}" -v p1="${players_after}" 'BEGIN {
        players = (p0 + p1) / 2; seconds = t1 - t0
        if (players <= 0 || seconds <= 0) { print 0 } else { printf "%.0f", (b - a) / seconds / players }
    }')"
echo "measured,arena,${case_name},bytes_per_second_per_player,${bytes_rate},bytes/s"
echo "node 1 at the end of the run: ${rooms_after} rooms, ${players_after} players, ${commands_dropped} commands dropped, ${sends_blocked} sends blocked"

# every invariant must have held
if [[ "${failed_count}" -ne 0 ]]; then
    exit 1
fi
run_passed="true"
exit 0
