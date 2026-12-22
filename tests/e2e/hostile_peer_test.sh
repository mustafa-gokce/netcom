#!/bin/bash

#
# hostile_peer_test.sh
#
# Hostile peers against every server port of the four studies (L069, L082, L091 and L105).
#
# Garbage bytes, a truncated ZMTP greeting and a frame that announces a huge size go into the request port of the
# ledger server, the port of the clearing service, the audit feed and the control port of both programs.
# Ledger requests with a malformed MessagePack body in a valid envelope follow, one for every request type, and
# message types that no request uses.
# The same bytes then go into every port of the job broker, the fleetscope proxy with its legacy gateway, the arena
# lobby and a room node.
# After each attack the script checks that the server still answers the next valid client and that every control
# endpoint answers STATISTICS. The malformed counter of a shard (its worker's) does not count bytes that break the
# handshake, which end the connection, nor the ZMTP 1.0 frames: a lab-mode shard has no ZAP domain and takes such a
# peer, and its front end refuses a frame that is no envelope. The other servers take such a peer too and every one of
# them counts its frames as malformed; a shard counts every malformed body, the legacy gateway the bytes it skipped.
# Every program binds tcp://127.0.0.1:* and the script reads the bound endpoint from its "Started" line.
# Every case runs before the exit code is set, 0 means that every case passed.
#
# usage: tests/e2e/hostile_peer_test.sh [build directory]
#

set -euo pipefail

# settings with overridable defaults
SOURCE_DIRECTORY="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
readonly SOURCE_DIRECTORY
BUILD_DIRECTORY="${BUILD_DIRECTORY:-${SOURCE_DIRECTORY}/build}"
readonly TIMEOUT_SECONDS="${TIMEOUT_SECONDS:-120}"

# print the usage text
print_usage() {
    echo "usage: tests/e2e/hostile_peer_test.sh [build directory]"
    echo "  build directory  CMake build directory with the programs of the studies (default ${BUILD_DIRECTORY})"
    echo "  TIMEOUT_SECONDS stops a program after that time (default ${TIMEOUT_SECONDS})"
}

# check the arguments
while [[ $# -gt 0 ]]; do
    case "$1" in
        --help) print_usage; exit 0 ;;
        -*) echo "unexpected argument: $1" >&2; print_usage >&2; exit 64 ;;
        *) BUILD_DIRECTORY="$1"; shift ;;
    esac
done
BUILD_DIRECTORY="$(cd "${BUILD_DIRECTORY}" && pwd)"
readonly BUILD_DIRECTORY

readonly CLIENT="${BUILD_DIRECTORY}/netcom_ledger_client"
readonly SERVER="${BUILD_DIRECTORY}/netcom_ledger_server"
readonly CLEARING="${BUILD_DIRECTORY}/netcom_ledger_clearing"
readonly CLI="${BUILD_DIRECTORY}/netcom_cli"
readonly BROKER="${BUILD_DIRECTORY}/netcom_jobq_broker"
readonly WORKER="${BUILD_DIRECTORY}/netcom_jobq_worker"
readonly JOB_CLIENT="${BUILD_DIRECTORY}/netcom_jobq_client"
readonly PROXY="${BUILD_DIRECTORY}/netcom_fleet_proxy"
readonly DEVICES="${BUILD_DIRECTORY}/netcom_fleet_devices"
readonly LOBBY="${BUILD_DIRECTORY}/netcom_arena_lobby"
readonly ROOM="${BUILD_DIRECTORY}/netcom_arena_room"
readonly BOTS="${BUILD_DIRECTORY}/netcom_arena_bots"
for program in "${CLIENT}" "${SERVER}" "${CLEARING}" "${CLI}" "${BROKER}" "${WORKER}" "${JOB_CLIENT}" "${PROXY}" \
               "${DEVICES}" "${LOBBY}" "${ROOM}" "${BOTS}"; do
    if [[ ! -x "${program}" ]]; then
        echo "${program} is not built" >&2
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

# wait until a file holds a line that matches the pattern, then print the matching line
wait_for_line() {
    local file="$1"
    local pattern="$2"
    for _ in $(seq 1 200); do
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

# get the port of an endpoint tcp://127.0.0.1:PORT
get_port() {
    echo "${1##*:}"
}

# get the value of a counter of the STATISTICS answer of a control endpoint, empty without an answer
get_statistic() {
    local control="$1"
    local name="$2"
    local answer
    answer="$(timeout "${TIMEOUT_SECONDS}" "${CLI}" control "${control}" statistics 2> /dev/null || true)"
    awk -v name="${name}" '$1 == name { print $2 }' <<< "${answer}"
}

# wait until a counter of a control endpoint reaches a value, the program publishes its counters once a period
wait_for_statistic() {
    local control="$1"
    local name="$2"
    local value="$3"
    local current
    for _ in $(seq 1 100); do
        current="$(get_statistic "${control}" "${name}")"
        if [[ "${current}" == "${value}" ]]; then
            return 0
        fi
        sleep 0.1
    done
    return 1
}

# send the bytes of a file to a port and close the connection, a refused or reset connection is no failure
send_file() {
    local port="$1"
    local file="$2"
    # the child shell expands its own arguments, the single quotes are intended
    # shellcheck disable=SC2016
    timeout 10 bash -c 'exec 3<>"/dev/tcp/127.0.0.1/$1"; cat "$2" >&3; sleep 0.2; exec 3>&-' _ "${port}" "${file}" 2> /dev/null || true
}

# start a shard in the lab mode, its output goes to a file of its own
start_shard() {
    local shard="$1"
    "${SERVER}" --insecure --shard "${shard}" --shards 2 --workers 2 \
        --database "${WORK_DIRECTORY}/shard-${shard}.db" \
        --endpoint "tcp://127.0.0.1:*" --audit-endpoint "tcp://127.0.0.1:*" --control "tcp://127.0.0.1:*" \
        > "${WORK_DIRECTORY}/shard-${shard}.log" 2>&1 &
    wait_for_line "${WORK_DIRECTORY}/shard-${shard}.log" "^Started ControlServer on " > /dev/null
}

# run the client against the two shards and the clearing service, keep its output and expose its exit code
run_client() {
    local exit_code=0
    timeout "${TIMEOUT_SECONDS}" "${CLIENT}" --insecure --shards 2 --server "${SHARD_LIST}" \
        --clearing "${CLEARING_ENDPOINT}" "$@" \
        > "${WORK_DIRECTORY}/out.txt" 2> "${WORK_DIRECTORY}/err.txt" || exit_code=$?
    echo "${exit_code}"
}

# the service: two shards, each with an audit feed and a control endpoint, and the clearing service
start_shard 0
start_shard 1
for shard in 0 1; do
    log="${WORK_DIRECTORY}/shard-${shard}.log"
    endpoint="$(wait_for_line "${log}" '^Started LedgerServer on tcp://127\.0\.0\.1:[0-9]+$' | get_endpoint)"
    audit="$(wait_for_line "${log}" '^Started AuditPublisher on tcp://127\.0\.0\.1:[0-9]+$' | get_endpoint)"
    control="$(wait_for_line "${log}" '^Started ControlServer on tcp://127\.0\.0\.1:[0-9]+$' | get_endpoint)"
    if [[ -z "${endpoint}" || -z "${audit}" || -z "${control}" ]]; then
        echo "shard ${shard} did not start" >&2
        cat "${log}" >&2 || true
        exit 1
    fi
    eval "SHARD_ENDPOINT_${shard}=${endpoint}"
    eval "SHARD_AUDIT_${shard}=${audit}"
    eval "SHARD_CONTROL_${shard}=${control}"
done
readonly SHARD_LIST="0=${SHARD_ENDPOINT_0},1=${SHARD_ENDPOINT_1}"
"${CLEARING}" --insecure --shards 2 --server "${SHARD_LIST}" \
    --endpoint "tcp://127.0.0.1:*" --control "tcp://127.0.0.1:*" \
    --journal "${WORK_DIRECTORY}/saga.journal" > "${WORK_DIRECTORY}/clearing.log" 2>&1 &
CLEARING_ENDPOINT="$(wait_for_line "${WORK_DIRECTORY}/clearing.log" '^Started ClearingService on tcp://127\.0\.0\.1:[0-9]+$' | get_endpoint)"
CLEARING_CONTROL="$(wait_for_line "${WORK_DIRECTORY}/clearing.log" '^Started ControlServer on tcp://127\.0\.0\.1:[0-9]+$' | get_endpoint)"
if [[ -z "${CLEARING_ENDPOINT}" || -z "${CLEARING_CONTROL}" ]]; then
    echo "the clearing service did not start" >&2
    exit 1
fi
readonly CLEARING_ENDPOINT CLEARING_CONTROL

# a valid client opens an account on shard 0 and reads its balance, used after every attack
account="hostile-main"
exit_code="$(run_client open "${account}" 100000)"
if [[ "${exit_code}" == "0" ]] && grep -q "^status: ACCEPTED$" "${WORK_DIRECTORY}/out.txt"; then
    report "valid client opens an account" "pass"
else
    report "valid client opens an account" "fail"
fi

# check that the next valid client is served and that the balance did not move
check_served() {
    local exit_code
    exit_code="$(run_client balance "${account}")"
    [[ "${exit_code}" == "0" ]] && grep -q "^status: ACCEPTED$" "${WORK_DIRECTORY}/out.txt" \
        && grep -q "^balance: 1000.00 EUR$" "${WORK_DIRECTORY}/out.txt"
}

# check that a control endpoint still answers STATISTICS
check_control() {
    # the whole answer is read first, a search that stops early would end the program with a broken pipe
    local answer
    answer="$(timeout "${TIMEOUT_SECONDS}" "${CLI}" control "$1" statistics 2> /dev/null || true)"
    grep -q "^STATISTICS: running$" <<< "${answer}"
}

# the bytes of the attacks
head -c 4096 /dev/urandom > "${WORK_DIRECTORY}/garbage.bin"
head -c 300 /dev/zero | tr '\0' 'A' > "${WORK_DIRECTORY}/letters.bin"
printf 'GET / HTTP/1.1\r\nHost: x\r\n\r\n' > "${WORK_DIRECTORY}/http.bin"
printf '\xff\x00\x00\x00\x00\x00\x00\x00\x01\x7f' > "${WORK_DIRECTORY}/greeting-cut.bin"
printf '\xff\x00\x00\x00\x00\x00\x00\x00\x01\x7f\x03' > "${WORK_DIRECTORY}/greeting-short.bin"
printf '\xff\x00\x00\x00\x00\x00\x00\x00\x01\x7f\x09\x09' > "${WORK_DIRECTORY}/greeting-version.bin"
{
    printf '\xff\x00\x00\x00\x00\x00\x00\x00\x01\x7f\x03\x01NULL'
    head -c 16 /dev/zero
    printf '\x00'
    head -c 31 /dev/zero
    printf '\x02\xff\xff\xff\xff\xff\xff\xff\x7f'
} > "${WORK_DIRECTORY}/frame-huge.bin"
printf '\x01\x00\x08\x00garbage' > "${WORK_DIRECTORY}/zmtp1.bin"

# every port gets every attack, then the program must still serve
attack_names="garbage letters http greeting-cut greeting-short greeting-version frame-huge zmtp1"
for target in "request port of shard 0:${SHARD_ENDPOINT_0}" "request port of shard 1:${SHARD_ENDPOINT_1}" \
              "audit feed of shard 0:${SHARD_AUDIT_0}" "audit feed of shard 1:${SHARD_AUDIT_1}" \
              "control port of shard 0:${SHARD_CONTROL_0}" "control port of the clearing service:${CLEARING_CONTROL}" \
              "port of the clearing service:${CLEARING_ENDPOINT}"; do
    target_name="${target%%:*}"
    target_port="$(get_port "${target#*:}")"
    for attack in ${attack_names}; do
        send_file "${target_port}" "${WORK_DIRECTORY}/${attack}.bin"
    done
    if check_served && check_control "${SHARD_CONTROL_0}" && check_control "${SHARD_CONTROL_1}" && check_control "${CLEARING_CONTROL}"; then
        report "hostile bytes into the ${target_name}" "pass"
    else
        report "hostile bytes into the ${target_name}" "fail"
    fi
done

# bytes that break the ZMTP handshake never reach a decoder, the malformed counters of the shards stay at zero
sleep 1
malformed_0="$(get_statistic "${SHARD_CONTROL_0}" malformed)"
malformed_1="$(get_statistic "${SHARD_CONTROL_1}" malformed)"
if [[ "${malformed_0}" == "0" && "${malformed_1}" == "0" ]]; then
    report "hostile bytes are not counted as malformed" "pass"
else
    report "hostile bytes are not counted as malformed" "fail"
fi

# many connections that send nothing and close at once do not stop a server
for _ in $(seq 1 100); do
    # the child shell expands its own argument, the single quotes are intended
    # shellcheck disable=SC2016
    timeout 5 bash -c 'exec 3<>"/dev/tcp/127.0.0.1/$1"; exec 3>&-' _ "$(get_port "${SHARD_ENDPOINT_0}")" 2> /dev/null || true
done
if check_served; then
    report "connections that close at once" "pass"
else
    report "connections that close at once" "fail"
fi

# malformed MessagePack in a valid envelope, one body shape after the other for every request type
request_types="257 259 261 263 265 267 269 271 273 275 277 279"
bodies="c0 90 c1 91c0 92c0c0 dcffff ddffffffff dfffffffff 92dbffffffff61 92c600011170"
sent_count=0
sleep 1
malformed_before="$(get_statistic "${SHARD_CONTROL_0}" malformed)"
error_answers=0
for message_type in ${request_types}; do
    for body in ${bodies}; do
        run_client send-bytes 0 "${message_type}" "${body}" > /dev/null
        sent_count=$((sent_count + 1))
        if grep -q "^answer type: 0002$" "${WORK_DIRECTORY}/out.txt"; then
            error_answers=$((error_answers + 1))
        fi
    done
done
if [[ "${error_answers}" == "${sent_count}" ]]; then
    report "malformed bodies are answered with an error response" "pass"
else
    report "malformed bodies are answered with an error response" "fail"
fi
if [[ -n "${malformed_before}" ]] && wait_for_statistic "${SHARD_CONTROL_0}" malformed $((malformed_before + sent_count)); then
    report "malformed bodies are counted" "pass"
else
    report "malformed bodies are counted" "fail"
fi
if check_served; then
    report "valid client after the malformed bodies" "pass"
else
    report "valid client after the malformed bodies" "fail"
fi

# message types that no request uses are unsupported and are not counted as malformed
sleep 1
malformed_before="$(get_statistic "${SHARD_CONTROL_0}" malformed)"
unsupported_answers=0
unsupported_types="1 3 256 258 260 266 280 281 282 400 511 512 65535"
unsupported_count=0
for message_type in ${unsupported_types}; do
    run_client send-bytes 0 "${message_type}" "c0" > /dev/null
    unsupported_count=$((unsupported_count + 1))
    if grep -q "^answer type: 0002$" "${WORK_DIRECTORY}/out.txt"; then
        unsupported_answers=$((unsupported_answers + 1))
    fi
done
sleep 1
malformed_after="$(get_statistic "${SHARD_CONTROL_0}" malformed)"
if [[ "${unsupported_answers}" == "${unsupported_count}" && "${malformed_after}" == "${malformed_before}" ]] && check_served; then
    report "unsupported message types" "pass"
else
    report "unsupported message types" "fail"
fi

# a large body of valid MessagePack that is no message is refused too
big_body="$(printf 'dd0000ffff%.0s' 1)$(head -c 2000 /dev/zero | tr '\0' '1' | sed 's/1/c0/g')"
run_client send-bytes 0 267 "${big_body}" > /dev/null
if grep -q "^answer type: 0002$" "${WORK_DIRECTORY}/out.txt" && check_served; then
    report "a large array with nil elements" "pass"
else
    report "a large array with nil elements" "fail"
fi

# send every attack into every port of a list "name:endpoint" and run a check after each port
attack_ports() {
    local check="$1"
    shift
    local target
    local target_name
    local target_port
    local attack
    for target in "$@"; do
        target_name="${target%%:*}"
        target_port="$(get_port "${target#*:}")"
        for attack in ${attack_names}; do
            send_file "${target_port}" "${WORK_DIRECTORY}/${attack}.bin"
        done
        if "${check}"; then
            report "hostile bytes into the ${target_name}" "pass"
        else
            report "hostile bytes into the ${target_name}" "fail"
        fi
    done
}

# start a program in the background with its output in a file of the work directory, wait for its first Started line
start_server() {
    local name="$1"
    shift
    "$@" > "${WORK_DIRECTORY}/${name}.log" 2>&1 &
    wait_for_line "${WORK_DIRECTORY}/${name}.log" "^Started ControlServer on " > /dev/null
}

# get the endpoint of the Started line with the given class and number of a program
get_started() {
    local name="$1"
    local class="$2"
    local number="$3"
    wait_for_line "${WORK_DIRECTORY}/${name}.log" "^Started ${class} on tcp://127\.0\.0\.1:[0-9]+$" > /dev/null || return 0
    grep -E "^Started ${class} on tcp://127\.0\.0\.1:[0-9]+$" "${WORK_DIRECTORY}/${name}.log" | sed -n "${number}p" | get_endpoint
}

# the job broker with one echo worker (L082), a valid client gets the result of one job
readonly WILDCARD="tcp://127.0.0.1:*"
start_server broker "${BROKER}" --name hostile --clients "${WILDCARD}" --workers "${WILDCARD}" \
    --statistics "${WILDCARD}" --control "${WILDCARD}"
BROKER_CLIENTS="$(get_started broker Broker 1)"
BROKER_WORKERS="$(get_started broker BrokerWorkers 1)"
BROKER_STATISTICS="$(get_started broker BrokerStatistics 1)"
BROKER_CONTROL="$(get_started broker ControlServer 1)"
start_server worker "${WORKER}" --service echo --name hostile-worker --brokers "${BROKER_WORKERS}" --control "${WILDCARD}"
WORKER_CONTROL="$(get_started worker ControlServer 1)"
if [[ -z "${BROKER_CLIENTS}" || -z "${BROKER_WORKERS}" || -z "${BROKER_STATISTICS}" || -z "${BROKER_CONTROL}" \
      || -z "${WORKER_CONTROL}" ]]; then
    echo "the job broker or its worker did not start" >&2
    cat "${WORK_DIRECTORY}/broker.log" "${WORK_DIRECTORY}/worker.log" >&2 || true
    exit 1
fi
readonly BROKER_CLIENTS BROKER_WORKERS BROKER_STATISTICS BROKER_CONTROL WORKER_CONTROL
echo "a job of the hostile peer test" > "${WORK_DIRECTORY}/job.txt"

# check that the broker runs the next job of a valid client and that both control endpoints answer
check_jobq_served() {
    timeout "${TIMEOUT_SECONDS}" "${JOB_CLIENT}" --name hostile-client --brokers "${BROKER_CLIENTS}" --timeout 20000 \
        submit echo "${WORK_DIRECTORY}/job.txt" > "${WORK_DIRECTORY}/job.out" 2> "${WORK_DIRECTORY}/job.err" \
        && grep -q "^result of job " "${WORK_DIRECTORY}/job.out" \
        && check_control "${BROKER_CONTROL}" && check_control "${WORKER_CONTROL}"
}
if check_jobq_served; then
    report "valid client of the job broker" "pass"
else
    report "valid client of the job broker" "fail"
fi
attack_ports check_jobq_served "client port of the job broker:${BROKER_CLIENTS}" \
    "worker port of the job broker:${BROKER_WORKERS}" "statistics feed of the job broker:${BROKER_STATISTICS}" \
    "control port of the job broker:${BROKER_CONTROL}" "control port of the job worker:${WORKER_CONTROL}"
sleep 1
broker_malformed="$(get_statistic "${BROKER_CONTROL}" malformed)"
if [[ "${broker_malformed:-0}" -ge 1 ]]; then
    report "the job broker counts the frames of a ZMTP 1.0 peer as malformed" "pass"
else
    report "the job broker counts the frames of a ZMTP 1.0 peer as malformed" "fail"
fi

# the fleetscope proxy with its live, alerter and durable sockets and the legacy gateway (L091), a valid device
# publishes through it to a valid subscriber
start_server proxy "${PROXY}" --mode metrics --ingest "${WILDCARD}" --public "${WILDCARD}" --alerter "${WILDCARD}" \
    --durable-input "${WILDCARD}" --durable-output "${WILDCARD}" --legacy "${WILDCARD}" --interval 3600 \
    --control "${WILDCARD}"
PROXY_INGEST="$(get_started proxy IngestProxy 1)"
PROXY_PUBLIC="$(get_started proxy IngestProxy 2)"
PROXY_ALERTER="$(get_started proxy IngestProxy 3)"
PROXY_DURABLE_INPUT="$(get_started proxy DurableIngest 1)"
PROXY_DURABLE_OUTPUT="$(get_started proxy DurableIngest 2)"
PROXY_LEGACY="$(get_started proxy LegacyGateway 1)"
PROXY_CONTROL="$(get_started proxy ControlServer 1)"
if [[ -z "${PROXY_INGEST}" || -z "${PROXY_PUBLIC}" || -z "${PROXY_ALERTER}" || -z "${PROXY_DURABLE_INPUT}" \
      || -z "${PROXY_DURABLE_OUTPUT}" || -z "${PROXY_LEGACY}" || -z "${PROXY_CONTROL}" ]]; then
    echo "the fleetscope proxy did not start" >&2
    cat "${WORK_DIRECTORY}/proxy.log" >&2 || true
    exit 1
fi
readonly PROXY_INGEST PROXY_PUBLIC PROXY_ALERTER PROXY_DURABLE_INPUT PROXY_DURABLE_OUTPUT PROXY_LEGACY PROXY_CONTROL

# check that a subscriber of the public side receives the samples of two devices and that the control endpoint answers
check_fleet_served() {
    timeout "${TIMEOUT_SECONDS}" "${CLI}" listen sub "${PROXY_PUBLIC}" --limit 1 --seconds 20 \
        > "${WORK_DIRECTORY}/listen.out" 2> "${WORK_DIRECTORY}/listen.err" &
    local listener=$!
    wait_for_line "${WORK_DIRECTORY}/listen.out" "^Started Subscriber on " > /dev/null || true
    timeout "${TIMEOUT_SECONDS}" "${DEVICES}" --devices 2 --sensors 1 --sites 1 --rate 10 --live "${PROXY_INGEST}" \
        --bind "" --durable "" --presence "" --command "" --rollout "" --announce "" --duration 2 --control "" \
        > "${WORK_DIRECTORY}/devices.out" 2>&1 || true
    wait "${listener}" || true
    grep -E -q "^received [1-9][0-9]*, " "${WORK_DIRECTORY}/listen.out" && check_control "${PROXY_CONTROL}"
}
if check_fleet_served; then
    report "valid device and subscriber of the fleetscope proxy" "pass"
else
    report "valid device and subscriber of the fleetscope proxy" "fail"
fi
attack_ports check_fleet_served "ingest port of the fleetscope proxy:${PROXY_INGEST}" \
    "public port of the fleetscope proxy:${PROXY_PUBLIC}" "alerter port of the fleetscope proxy:${PROXY_ALERTER}" \
    "durable input of the fleetscope proxy:${PROXY_DURABLE_INPUT}" \
    "durable output of the fleetscope proxy:${PROXY_DURABLE_OUTPUT}" \
    "legacy gateway of the fleetscope proxy:${PROXY_LEGACY}" "control port of the fleetscope proxy:${PROXY_CONTROL}"
sleep 1
proxy_malformed="$(get_statistic "${PROXY_CONTROL}" malformed)"
durable_malformed="$(get_statistic "${PROXY_CONTROL}" durable_malformed)"
if [[ "${proxy_malformed:-0}" -ge 1 && "${durable_malformed:-0}" -ge 1 ]]; then
    report "the fleetscope proxy counts the frames of a ZMTP 1.0 peer as malformed" "pass"
else
    report "the fleetscope proxy counts the frames of a ZMTP 1.0 peer as malformed" "fail"
fi
legacy_skipped="$(get_statistic "${PROXY_CONTROL}" legacy_skipped_bytes)"
legacy_accepted="$(get_statistic "${PROXY_CONTROL}" legacy_accepted)"
if [[ "${legacy_skipped:-0}" -gt 0 && "${legacy_accepted:-0}" -ge 8 ]]; then
    report "the legacy gateway counts the bytes that it skipped" "pass"
else
    report "the legacy gateway counts the bytes that it skipped" "fail"
fi

# the arena lobby with its spectator proxy and one room node (L105), two valid bots get placed and play
start_server lobby "${LOBBY}" --endpoint "${WILDCARD}" --spectator-endpoint "${WILDCARD}" --control "${WILDCARD}"
LOBBY_ENDPOINT="$(get_started lobby Lobby 1)"
LOBBY_SPECTATORS="$(get_started lobby SpectatorProxy 1)"
LOBBY_CONTROL="$(get_started lobby ControlServer 1)"
if [[ -z "${LOBBY_ENDPOINT}" || -z "${LOBBY_SPECTATORS}" || -z "${LOBBY_CONTROL}" ]]; then
    echo "the arena lobby did not start" >&2
    cat "${WORK_DIRECTORY}/lobby.log" >&2 || true
    exit 1
fi
start_server room "${ROOM}" --lobby "${LOBBY_ENDPOINT}" --endpoint "${WILDCARD}" --snapshot-endpoint "${WILDCARD}" \
    --spectator-endpoint "${WILDCARD}" --control "${WILDCARD}"
ROOM_ENDPOINT="$(get_started room RoomServer 1)"
ROOM_SNAPSHOTS="$(get_started room RoomSimulation 1)"
ROOM_SPECTATORS="$(get_started room RoomSpectators 1)"
ROOM_CONTROL="$(get_started room ControlServer 1)"
if [[ -z "${ROOM_ENDPOINT}" || -z "${ROOM_SNAPSHOTS}" || -z "${ROOM_SPECTATORS}" || -z "${ROOM_CONTROL}" ]]; then
    echo "the arena room node did not start" >&2
    cat "${WORK_DIRECTORY}/room.log" >&2 || true
    exit 1
fi
readonly LOBBY_ENDPOINT LOBBY_SPECTATORS LOBBY_CONTROL ROOM_ENDPOINT ROOM_SNAPSHOTS ROOM_SPECTATORS ROOM_CONTROL

# check that two bots get a room through the lobby and play, and that both control endpoints answer
check_arena_served() {
    timeout "${TIMEOUT_SECONDS}" "${BOTS}" --lobby "${LOBBY_ENDPOINT}" --count 2 --seconds 2 --control "" \
        > "${WORK_DIRECTORY}/bots.out" 2> "${WORK_DIRECTORY}/bots.err" \
        && grep -q "^bots: 2 playing 2 gave-up 0 kicked 0 refused 0 " "${WORK_DIRECTORY}/bots.out" \
        && check_control "${LOBBY_CONTROL}" && check_control "${ROOM_CONTROL}"
}
wait_for_statistic "${LOBBY_CONTROL}" nodes 1 || true
if check_arena_served; then
    report "valid bots of the arena" "pass"
else
    report "valid bots of the arena" "fail"
fi
attack_ports check_arena_served "player port of the arena lobby:${LOBBY_ENDPOINT}" \
    "spectator port of the arena lobby:${LOBBY_SPECTATORS}" "control port of the arena lobby:${LOBBY_CONTROL}" \
    "player port of the arena room node:${ROOM_ENDPOINT}" "snapshot feed of the arena room node:${ROOM_SNAPSHOTS}" \
    "spectator port of the arena room node:${ROOM_SPECTATORS}" "control port of the arena room node:${ROOM_CONTROL}"
sleep 1
lobby_malformed="$(get_statistic "${LOBBY_CONTROL}" malformed)"
room_malformed="$(get_statistic "${ROOM_CONTROL}" malformed)"
if [[ "${lobby_malformed:-0}" -ge 1 && "${room_malformed:-0}" -ge 1 ]]; then
    report "the arena lobby and room node count the frames of a ZMTP 1.0 peer as malformed" "pass"
else
    report "the arena lobby and room node count the frames of a ZMTP 1.0 peer as malformed" "fail"
fi

# the servers of every study still run after all attacks: two shards, the clearing service, the broker, its worker,
# the proxy, the lobby and the room node
running_count=0
for job in $(jobs -p); do
    if kill -0 "${job}" 2>/dev/null; then
        running_count=$((running_count + 1))
    fi
done
if [[ "${running_count}" -ge 8 ]]; then
    report "the programs run after all attacks" "pass"
else
    report "the programs run after all attacks" "fail"
fi

# every case ran, the exit code tells whether all of them passed
echo "result   passed=${passed_count} failed=${failed_count}"
if [[ "${failed_count}" -gt 0 ]]; then
    exit 1
fi
