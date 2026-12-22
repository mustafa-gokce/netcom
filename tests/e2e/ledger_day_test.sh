#!/bin/bash

#
# ledger_day_test.sh
#
# Fault day of the ledger: clients, transfers, hard kills, backup, restore and replay (L070).
#
# Two shards, the clearing service and the audit follower run; the clients open accounts and send transfers,
# cross-shard ones among them. The kill schedule of the seed kills servers and the clearing service with
# kill -9 (Stop-Process on Windows) and starts them again; a backup is taken while the transfers run.
# At the end the backup is restored to a second file with --replay of the audit store, as on a new host.
# The four invariant lines are identical in the .ps1 twin: "money conserved", "no transfer applied twice",
# "audit chain valid" and "no saga left open".
# Every program binds tcp://127.0.0.1:* at its first start and the script reads the bound endpoint from its "Started"
# line; a program that is started again after a kill binds the endpoint of its first start.
# Every case runs before the exit code is set, 0 means that every case passed.
#
# usage: tests/e2e/ledger_day_test.sh [build directory] [--clients COUNT] [--transfers COUNT] [--kills COUNT] [--seed SEED] [--relay PROFILE]
#

set -euo pipefail

# settings with overridable defaults
SOURCE_DIRECTORY="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
readonly SOURCE_DIRECTORY
BUILD_DIRECTORY="${BUILD_DIRECTORY:-${SOURCE_DIRECTORY}/build}"
readonly TIMEOUT_SECONDS="${TIMEOUT_SECONDS:-120}"
CLIENT_COUNT="${CLIENT_COUNT:-4}"
TRANSFER_COUNT="${TRANSFER_COUNT:-200}"
KILL_COUNT="${KILL_COUNT:-2}"
SEED="${SEED:-42}"
RELAY_PROFILE="${RELAY_PROFILE:-clean}"

# print the usage text
print_usage() {
    echo "usage: tests/e2e/ledger_day_test.sh [build directory] [--clients COUNT] [--transfers COUNT] [--kills COUNT] [--seed SEED] [--relay PROFILE]"
    echo "  build directory  CMake build directory with the ledger programs (default ${BUILD_DIRECTORY})"
    echo "  --clients COUNT  client processes (default ${CLIENT_COUNT})"
    echo "  --transfers COUNT transfers of all clients together (default ${TRANSFER_COUNT})"
    echo "  --kills COUNT    hard kills of the schedule (default ${KILL_COUNT})"
    echo "  --seed SEED      seed of the accounts, amounts and kill schedule (default ${SEED})"
    echo "  --relay PROFILE  profile of tools/hostile_relay.py between clients and servers (default ${RELAY_PROFILE})"
    echo "  TIMEOUT_SECONDS stops a program after that time (default ${TIMEOUT_SECONDS})"
}

# check the arguments
while [[ $# -gt 0 ]]; do
    case "$1" in
        --help) print_usage; exit 0 ;;
        --clients) CLIENT_COUNT="${2:?--clients needs a value}"; shift 2 ;;
        --transfers) TRANSFER_COUNT="${2:?--transfers needs a value}"; shift 2 ;;
        --kills) KILL_COUNT="${2:?--kills needs a value}"; shift 2 ;;
        --seed) SEED="${2:?--seed needs a value}"; shift 2 ;;
        --relay) RELAY_PROFILE="${2:?--relay needs a value}"; shift 2 ;;
        -*) echo "unexpected argument: $1" >&2; print_usage >&2; exit 64 ;;
        *) BUILD_DIRECTORY="$1"; shift ;;
    esac
done
readonly CLIENT_COUNT
readonly TRANSFER_COUNT
readonly KILL_COUNT
readonly SEED
readonly RELAY_PROFILE
BUILD_DIRECTORY="$(cd "${BUILD_DIRECTORY}" && pwd)"
readonly BUILD_DIRECTORY

readonly SERVER="${BUILD_DIRECTORY}/netcom_ledger_server"
readonly CLIENT="${BUILD_DIRECTORY}/netcom_ledger_client"
readonly CLEARING="${BUILD_DIRECTORY}/netcom_ledger_clearing"
readonly AUDIT="${BUILD_DIRECTORY}/netcom_ledger_audit"
readonly ADMIN="${BUILD_DIRECTORY}/netcom_ledger_admin"
readonly CLI="${BUILD_DIRECTORY}/netcom_cli"
readonly RELAY="${SOURCE_DIRECTORY}/tools/hostile_relay.py"
readonly ACCOUNT_COUNT=8
readonly ACCOUNT_CANDIDATE_COUNT=64
readonly OPENING_AMOUNT=1000000
readonly HAND_RETRY_COUNT=6
readonly FOLLOWER_WAIT_SECONDS=60
readonly START_ATTEMPT_COUNT=3
readonly STOP_WAIT_SECONDS=10
for program in "${SERVER}" "${CLIENT}" "${CLEARING}" "${AUDIT}" "${ADMIN}" "${CLI}"; do
    if [[ ! -x "${program}" ]]; then
        echo "${program} is not built" >&2
        exit 1
    fi
done
if [[ "${RELAY_PROFILE}" != "clean" ]] && ! command -v python3 > /dev/null; then
    echo "python3 is needed for tools/hostile_relay.py" >&2
    exit 1
fi
WORK_DIRECTORY="$(mktemp -d)"
readonly WORK_DIRECTORY
readonly SAGA_LOG="${WORK_DIRECTORY}/saga.journal"
readonly STORE="${WORK_DIRECTORY}/audit.journal"
readonly PROGRESS_DIRECTORY="${WORK_DIRECTORY}/progress"
mkdir -p "${PROGRESS_DIRECTORY}"

# stop the programs that are still running and remove the work directory on exit
clean_up() {
    local job
    for job in $(jobs -p); do
        kill -KILL "${job}" 2>/dev/null || true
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

# get whether a process runs, one that ended and waits for its parent does not
get_running() {
    local state
    state="$(ps -o stat= -p "$1" 2>/dev/null || true)"
    [[ -n "${state}" && "${state}" != Z* ]]
}

# stop a program through its control endpoint, then by force after a bounded wait
stop_program() {
    local pid="$1"
    local control="$2"
    if [[ -n "${control}" ]]; then
        timeout "${STOP_WAIT_SECONDS}" "${CLI}" control "${control}" stop > /dev/null 2>&1 || true
    else
        kill -TERM "${pid}" 2>/dev/null || true
    fi
    for _ in $(seq 1 $((STOP_WAIT_SECONDS * 10))); do
        if ! get_running "${pid}"; then
            break
        fi
        sleep 0.1
    done
    kill -KILL "${pid}" 2>/dev/null || true
    wait "${pid}" 2>/dev/null || true
}

# the endpoints of the programs, the first start binds a free port and every restart binds the same one again
shard_endpoint_0="tcp://127.0.0.1:*"
shard_endpoint_1="tcp://127.0.0.1:*"
audit_endpoint_0="tcp://127.0.0.1:*"
audit_endpoint_1="tcp://127.0.0.1:*"
clearing_endpoint="tcp://127.0.0.1:*"
shard_list=""

# start counters, the output of every start has a file of its own
start_number=0

# start a shard on its database, a few attempts with a growing pause, the process id and the endpoints are kept
shard_pid_0=0
shard_pid_1=0
shard_control_0=""
shard_control_1=""
start_shard() {
    local shard="$1"
    local endpoint_name="shard_endpoint_${shard}"
    local audit_name="audit_endpoint_${shard}"
    local attempt
    for attempt in $(seq 1 "${START_ATTEMPT_COUNT}"); do
        start_number=$((start_number + 1))
        local log="${WORK_DIRECTORY}/shard-${shard}-${start_number}.txt"
        "${SERVER}" --insecure --shard "${shard}" --shards 2 --workers 2 --seed "${SEED}" --database "${WORK_DIRECTORY}/shard-${shard}.db" \
            --endpoint "${!endpoint_name}" --audit-endpoint "${!audit_name}" --control "tcp://127.0.0.1:*" > "${log}" 2>&1 &
        local pid=$!
        printf -v "shard_pid_${shard}" '%s' "${pid}"
        local server_line
        local audit_line
        if server_line="$(wait_for_line "${log}" '^Started LedgerServer on tcp://127\.0\.0\.1:[0-9]+$')" \
           && audit_line="$(wait_for_line "${log}" '^Started AuditPublisher on tcp://127\.0\.0\.1:[0-9]+$')"; then
            printf -v "${endpoint_name}" '%s' "$(echo "${server_line}" | get_endpoint)"
            printf -v "${audit_name}" '%s' "$(echo "${audit_line}" | get_endpoint)"
            printf -v "shard_control_${shard}" '%s' "$(grep -E -m 1 '^Started ControlServer on ' "${log}" | get_endpoint || true)"
            return 0
        fi
        echo "info     shard ${shard} did not start, attempt ${attempt} of ${START_ATTEMPT_COUNT}" >&2
        kill -KILL "${pid}" 2>/dev/null || true
        wait "${pid}" 2>/dev/null || true
        sleep "${attempt}"
    done
    return 1
}

# start the clearing service on its saga log, a restart resumes the open sagas
clearing_pid=0
clearing_control=""
start_clearing() {
    local attempt
    for attempt in $(seq 1 "${START_ATTEMPT_COUNT}"); do
        start_number=$((start_number + 1))
        local log="${WORK_DIRECTORY}/clearing-${start_number}.txt"
        "${CLEARING}" --insecure --shards 2 --seed "${SEED}" --server "${shard_list}" --endpoint "${clearing_endpoint}" \
            --control "tcp://127.0.0.1:*" --journal "${SAGA_LOG}" > "${log}" 2>&1 &
        clearing_pid=$!
        local clearing_line
        if clearing_line="$(wait_for_line "${log}" '^Started ClearingService on tcp://127\.0\.0\.1:[0-9]+$')"; then
            clearing_endpoint="$(echo "${clearing_line}" | get_endpoint)"
            clearing_control="$(grep -E -m 1 '^Started ControlServer on ' "${log}" | get_endpoint || true)"
            return 0
        fi
        echo "info     the clearing service did not start, attempt ${attempt} of ${START_ATTEMPT_COUNT}" >&2
        kill -KILL "${clearing_pid}" 2>/dev/null || true
        wait "${clearing_pid}" 2>/dev/null || true
        sleep "${attempt}"
    done
    return 1
}

# start the follower of both feeds, its store grows over the whole day
follower_pid=0
follower_control=""
start_follower() {
    start_number=$((start_number + 1))
    local log="${WORK_DIRECTORY}/follower-${start_number}.txt"
    "${AUDIT}" --insecure --shards 2 --seed "${SEED}" --follow "${audit_endpoint_0},${audit_endpoint_1}" --server "${shard_list}" \
        --store "${STORE}" --control "tcp://127.0.0.1:*" > "${log}" 2>&1 &
    follower_pid=$!
    wait_for_line "${log}" '^Started AuditFollower on ' > /dev/null || return 1
    follower_control="$(grep -E -m 1 '^Started ControlServer on ' "${log}" | get_endpoint || true)"
}

# get the amount in cents of a transfer, it depends on the seed and the number
get_amount() {
    echo $(((SEED + $1 * 13) % 90 + 10))
}

# get the index of the account that pays in a transfer and the one that is paid, 0 to ACCOUNT_COUNT - 1
get_from_account() {
    echo $(((SEED + $1 * 5) % ACCOUNT_COUNT))
}
get_to_account() {
    local from
    from="$(get_from_account "$1")"
    echo $(((from + 1 + (SEED + $1 * 3) % (ACCOUNT_COUNT - 1)) % ACCOUNT_COUNT))
}

# get the 32 hexadecimal digits of the request key of a transfer
get_request_key() {
    printf '%032x' "$1"
}

# run the client with the timeout, keep its output in a file and print its exit code
run_client() {
    local output="$1"
    shift
    local exit_code=0
    timeout "${TIMEOUT_SECONDS}" "${CLIENT}" --insecure --shards 2 --server "${client_shard_list}" --clearing "${client_clearing_endpoint}" \
        --seed "${SEED}" "$@" > "${output}" 2> "${output}.err" || exit_code=$?
    echo "${exit_code}"
}

# run a client command until it is ACCEPTED, with a bounded number of attempts that wait longer each time
run_until_accepted() {
    local output="$1"
    shift
    local attempt=0
    local exit_code
    while [[ "${attempt}" -le "${HAND_RETRY_COUNT}" ]]; do
        exit_code="$(run_client "${output}" "$@")"
        if [[ "${exit_code}" == "0" ]] && grep -q "^status: ACCEPTED$" "${output}"; then
            return 0
        fi
        attempt=$((attempt + 1))
        sleep "${attempt}"
    done
    return 1
}

# one client process: its share of the transfers, every one with its request key until it is ACCEPTED
run_worker() {
    local worker="$1"
    local number
    for number in $(seq "${worker}" "${CLIENT_COUNT}" "${TRANSFER_COUNT}"); do
        if run_until_accepted "${WORK_DIRECTORY}/transfer-${number}.txt" transfer "${ACCOUNTS[$(get_from_account "${number}")]}" \
            "${ACCOUNTS[$(get_to_account "${number}")]}" "$(get_amount "${number}")" --request-key "$(get_request_key "${number}")"; then
            : > "${PROGRESS_DIRECTORY}/ok-${number}"
        else
            : > "${PROGRESS_DIRECTORY}/failed-${number}"
        fi
    done
}

# get the number of transfers that ended
get_ended_count() {
    find "${PROGRESS_DIRECTORY}" -type f | wc -l
}

# get the number of records of a chain from a "chain valid: N records" line, empty when it is not valid
get_chain_count() {
    local exit_code=0
    timeout "${TIMEOUT_SECONDS}" "${ADMIN}" verify-audit "$@" > "${WORK_DIRECTORY}/verify.txt" 2> /dev/null || exit_code=$?
    if [[ "${exit_code}" == "0" ]]; then
        sed -n -E 's/^chain valid: ([0-9]+) records$/\1/p' "${WORK_DIRECTORY}/verify.txt" | tail -n 1
    fi
}

# the two shards, the clearing service and the follower, the clients reach them straight or through the relays
started="pass"
start_shard 0 || started="fail"
start_shard 1 || started="fail"
shard_list="0=${shard_endpoint_0},1=${shard_endpoint_1}"
if [[ "${started}" == "pass" ]]; then
    start_clearing || started="fail"
fi
if [[ "${started}" == "pass" ]]; then
    start_follower || started="fail"
fi
client_shard_list="${shard_list}"
client_clearing_endpoint="${clearing_endpoint}"
if [[ "${started}" == "pass" && "${RELAY_PROFILE}" != "clean" ]]; then
    relay_endpoints=()
    relay_number=0
    for target in "${shard_endpoint_0}" "${shard_endpoint_1}" "${clearing_endpoint}"; do
        relay_number=$((relay_number + 1))
        python3 -u "${RELAY}" --target "${target#tcp://}" --listen 127.0.0.1:0 --profile "${RELAY_PROFILE}" --seed "${SEED}" \
            --log "${WORK_DIRECTORY}/relay-${relay_number}.log" > "${WORK_DIRECTORY}/relay-${relay_number}.txt" 2>&1 &
        if relay_line="$(wait_for_line "${WORK_DIRECTORY}/relay-${relay_number}.txt" '^Started HostileRelay on tcp://127\.0\.0\.1:[0-9]+$')"; then
            relay_endpoints+=("$(echo "${relay_line}" | get_endpoint)")
        else
            started="fail"
        fi
    done
    if [[ "${started}" == "pass" ]]; then
        client_shard_list="0=${relay_endpoints[0]},1=${relay_endpoints[1]}"
        client_clearing_endpoint="${relay_endpoints[2]}"
    fi
fi
report "two shards, the clearing service and the audit follower started" "${started}"
if [[ "${started}" != "pass" ]]; then
    echo "result   passed=${passed_count} failed=${failed_count}"
    exit 1
fi

# the accounts are opened with retries, the shard of an account comes from its name, so names are tried until each shard has half
accounts_zero=()
accounts_one=()
for candidate in $(seq 1 "${ACCOUNT_CANDIDATE_COUNT}"); do
    if [[ "${#accounts_zero[@]}" -ge $((ACCOUNT_COUNT / 2)) && "${#accounts_one[@]}" -ge $((ACCOUNT_COUNT / 2)) ]]; then
        break
    fi
    if run_until_accepted "${WORK_DIRECTORY}/open-${candidate}.txt" open "day-${candidate}" "${OPENING_AMOUNT}"; then
        if grep -q "^shard: shard-0$" "${WORK_DIRECTORY}/open-${candidate}.txt"; then
            accounts_zero+=("day-${candidate}")
        else
            accounts_one+=("day-${candidate}")
        fi
    fi
done
ACCOUNTS=()
for index in $(seq 0 $((ACCOUNT_COUNT / 2 - 1))); do
    ACCOUNTS+=("${accounts_zero[${index}]:-missing}" "${accounts_one[${index}]:-missing}")
done
if [[ "${#accounts_zero[@]}" -ge $((ACCOUNT_COUNT / 2)) && "${#accounts_one[@]}" -ge $((ACCOUNT_COUNT / 2)) ]]; then
    report "accounts opened, ${#ACCOUNTS[@]} of them on both shards (${accounts_zero[*]:0:$((ACCOUNT_COUNT / 2))} | ${accounts_one[*]:0:$((ACCOUNT_COUNT / 2))})" "pass"
else
    report "accounts opened on both shards (${#accounts_zero[@]} on shard 0, ${#accounts_one[@]} on shard 1)" "fail"
fi

# the schedule of the day: the kills of the seed and one backup, ordered by the number of transfers that ended
events=()
for kill_number in $(seq 0 $((KILL_COUNT - 1))); do
    if [[ "${KILL_COUNT}" -gt 0 ]]; then
        events+=("$((TRANSFER_COUNT * (kill_number + 1) / (KILL_COUNT + 1))) kill $(((SEED + kill_number * 2) % 3))")
    fi
done
events+=("$((TRANSFER_COUNT / 2)) backup 0")
mapfile -t events < <(printf '%s\n' "${events[@]}" | sort -n -s -k1,1)

# the clients run in the background
worker_jobs=()
for worker in $(seq 1 "${CLIENT_COUNT}"); do
    run_worker "${worker}" &
    worker_jobs+=($!)
done

# the kills and the backup happen while the transfers run
kill_count=0
backup_ok="pass"
for event in "${events[@]}"; do
    read -r threshold kind target <<< "${event}"
    for _ in $(seq 1 $((TIMEOUT_SECONDS * 5))); do
        if [[ "$(get_ended_count)" -ge "${threshold}" ]]; then
            break
        fi
        sleep 0.2
    done
    if [[ "${kind}" == "kill" ]]; then
        restarted=0
        case "${target}" in
            0) kill -KILL "${shard_pid_0}" 2>/dev/null || true; wait "${shard_pid_0}" 2>/dev/null || true; start_shard 0 || restarted=$?; name="shard 0" ;;
            1) kill -KILL "${shard_pid_1}" 2>/dev/null || true; wait "${shard_pid_1}" 2>/dev/null || true; start_shard 1 || restarted=$?; name="shard 1" ;;
            *) kill -KILL "${clearing_pid}" 2>/dev/null || true; wait "${clearing_pid}" 2>/dev/null || true; start_clearing || restarted=$?; name="the clearing service" ;;
        esac
        if [[ "${restarted}" == "0" ]]; then
            kill_count=$((kill_count + 1))
            echo "info     kill ${kill_count} of ${KILL_COUNT}: ${name} after ${threshold} transfers, started again"
        else
            echo "info     ${name} did not start again after its kill" >&2
        fi
    else
        for shard in 0 1; do
            backup_exit_code=0
            timeout "${TIMEOUT_SECONDS}" "${ADMIN}" backup --database "${WORK_DIRECTORY}/shard-${shard}.db" --to "${WORK_DIRECTORY}/backup-${shard}.db" \
                > "${WORK_DIRECTORY}/backup-${shard}.txt" 2>&1 || backup_exit_code=$?
            if [[ "${backup_exit_code}" != "0" ]]; then
                backup_ok="fail"
            fi
        done
        echo "info     backup of both shards after ${threshold} transfers"
    fi
done
report "kill schedule of the seed ${SEED} ran (${kill_count} of ${KILL_COUNT} kills, every program started again)" "$([[ "${kill_count}" == "${KILL_COUNT}" ]] && echo pass || echo fail)"
report "backup of both shards taken during the transfers" "${backup_ok}"

# every transfer ends ACCEPTED, the clients repeat a request with its key until it does
for job in "${worker_jobs[@]}"; do
    wait "${job}" 2>/dev/null || true
done
accepted_count="$(find "${PROGRESS_DIRECTORY}" -name 'ok-*' | wc -l)"
if [[ "${accepted_count}" == "${TRANSFER_COUNT}" ]]; then
    report "every transfer ended ACCEPTED (${accepted_count} of ${TRANSFER_COUNT})" "pass"
else
    report "every transfer ended ACCEPTED (${accepted_count} of ${TRANSFER_COUNT})" "fail"
fi

# the follower holds every record of both shards in spite of the kills
database_count=0
for shard in 0 1; do
    count="$(get_chain_count --database "${WORK_DIRECTORY}/shard-${shard}.db")"
    database_count=$((database_count + ${count:-0}))
done
store_count=""
for _ in $(seq 1 $((FOLLOWER_WAIT_SECONDS * 2))); do
    store_count="$(get_chain_count --journal "${STORE}")"
    if [[ -n "${store_count}" && "${store_count}" == "${database_count}" ]]; then
        break
    fi
    sleep 0.5
done
if [[ "${database_count}" -gt 0 && "${store_count}" == "${database_count}" ]]; then
    report "the store of the follower holds every record of both shards" "pass"
else
    report "the store of the follower holds every record of both shards (${store_count:-none} of ${database_count})" "fail"
fi
stop_program "${follower_pid}" "${follower_control}"

# everything stops, so the databases are read at rest
stop_program "${clearing_pid}" "${clearing_control}"
stop_program "${shard_pid_0}" "${shard_control_0}"
stop_program "${shard_pid_1}" "${shard_control_1}"

# the four invariant lines of the databases and the saga log
live_exit_code=0
timeout "${TIMEOUT_SECONDS}" "${ADMIN}" check --database "${WORK_DIRECTORY}/shard-0.db,${WORK_DIRECTORY}/shard-1.db" --journal "${SAGA_LOG}" \
    > "${WORK_DIRECTORY}/check-live.txt" 2> /dev/null || live_exit_code=$?
live_lines="$(grep -E '^invariant,ledger,' "${WORK_DIRECTORY}/check-live.txt" || true)"
echo "${live_lines}"
if [[ "${live_exit_code}" == "0" && "$(echo "${live_lines}" | wc -l)" == "4" ]]; then
    report "invariants of the databases and the saga log" "pass"
else
    report "invariants of the databases and the saga log" "fail"
fi

# the backup is restored to new files with the audit store replayed after it, as on a new host
restore_ok="pass"
for shard in 0 1; do
    restore_exit_code=0
    timeout "${TIMEOUT_SECONDS}" "${ADMIN}" restore --from "${WORK_DIRECTORY}/backup-${shard}.db" --to "${WORK_DIRECTORY}/restored-${shard}.db" \
        --replay "${STORE}" > "${WORK_DIRECTORY}/restore-${shard}.txt" 2>&1 || restore_exit_code=$?
    live_chain="$(get_chain_count --database "${WORK_DIRECTORY}/shard-${shard}.db")"
    restored_chain="$(get_chain_count --database "${WORK_DIRECTORY}/restored-${shard}.db")"
    if [[ "${restore_exit_code}" != "0" ]] || ! grep -q -E "^records replayed: [0-9]+$" "${WORK_DIRECTORY}/restore-${shard}.txt" \
       || ! grep -q "^money conserved: yes$" "${WORK_DIRECTORY}/restore-${shard}.txt" || [[ -z "${live_chain}" || "${restored_chain}" != "${live_chain}" ]]; then
        restore_ok="fail"
    fi
done
report "restore of the backup with --replay gives the chain of the live shards" "${restore_ok}"
restored_exit_code=0
timeout "${TIMEOUT_SECONDS}" "${ADMIN}" check --database "${WORK_DIRECTORY}/restored-0.db,${WORK_DIRECTORY}/restored-1.db" \
    > "${WORK_DIRECTORY}/check-restored.txt" 2> /dev/null || restored_exit_code=$?
restored_lines="$(grep -E '^invariant,ledger,' "${WORK_DIRECTORY}/check-restored.txt" || true)"
if [[ "${restored_exit_code}" == "0" && "${restored_lines}" == "${live_lines}" ]]; then
    report "the restored databases show the same invariant lines" "pass"
else
    report "the restored databases show the same invariant lines" "fail"
fi

# every case ran, the exit code tells whether all of them passed
echo "result   passed=${passed_count} failed=${failed_count}"
if [[ "${failed_count}" -gt 0 ]]; then
    exit 1
fi
