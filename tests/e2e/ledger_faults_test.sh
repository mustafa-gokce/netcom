#!/bin/bash

#
# ledger_faults_test.sh
#
# Chaos test of the ledger through the hostile relay (L069).
#
# Clients send transfers to a server through tools/hostile_relay.py with a profile (flaky, wan, stall, partition,
# blackhole; corrupt needs CURVE) and a seed, while the audit follower follows the feed through a second relay.
# Every request ends with an answer or OUTCOME_UNKNOWN and its retry report; unknown outcomes are retried with
# their request keys after the faults, so every transfer is applied once.
# netcom_ledger_admin check prints the invariant lines, and verify-audit checks the store of the follower.
# Every program binds tcp://127.0.0.1:* and the script reads the bound endpoint from its "Started" line.
# Every case runs before the exit code is set, 0 means that every case passed.
#
# usage: tests/e2e/ledger_faults_test.sh [build directory] [--relay PROFILE] [--seed SEED]
#

set -euo pipefail

# settings with overridable defaults
SOURCE_DIRECTORY="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
readonly SOURCE_DIRECTORY
BUILD_DIRECTORY="${BUILD_DIRECTORY:-${SOURCE_DIRECTORY}/build}"
readonly TIMEOUT_SECONDS="${TIMEOUT_SECONDS:-120}"
RELAY_PROFILE="${RELAY_PROFILE:-flaky}"
SEED="${SEED:-7}"

# print the usage text
print_usage() {
    echo "usage: tests/e2e/ledger_faults_test.sh [build directory] [--relay PROFILE] [--seed SEED]"
    echo "  build directory  CMake build directory with the ledger programs (default ${BUILD_DIRECTORY})"
    echo "  --relay PROFILE  profile of tools/hostile_relay.py (default ${RELAY_PROFILE})"
    echo "  --seed SEED      seed of the relay and of the amounts (default ${SEED})"
    echo "  TIMEOUT_SECONDS stops a program after that time (default ${TIMEOUT_SECONDS})"
}

# check the arguments
while [[ $# -gt 0 ]]; do
    case "$1" in
        --help) print_usage; exit 0 ;;
        --relay) RELAY_PROFILE="${2:?--relay needs a value}"; shift 2 ;;
        --seed) SEED="${2:?--seed needs a value}"; shift 2 ;;
        -*) echo "unexpected argument: $1" >&2; print_usage >&2; exit 64 ;;
        *) BUILD_DIRECTORY="$1"; shift ;;
    esac
done
readonly RELAY_PROFILE
readonly SEED
BUILD_DIRECTORY="$(cd "${BUILD_DIRECTORY}" && pwd)"
readonly BUILD_DIRECTORY

readonly SERVER="${BUILD_DIRECTORY}/netcom_ledger_server"
readonly CLIENT="${BUILD_DIRECTORY}/netcom_ledger_client"
readonly ADMIN="${BUILD_DIRECTORY}/netcom_ledger_admin"
readonly AUDIT="${BUILD_DIRECTORY}/netcom_ledger_audit"
readonly CLI="${BUILD_DIRECTORY}/netcom_cli"
readonly RELAY="${SOURCE_DIRECTORY}/tools/hostile_relay.py"
readonly TRANSFER_COUNT=16
readonly FAULT_SECONDS=25
readonly FOLLOWER_WAIT_SECONDS=60
readonly STOP_WAIT_SECONDS=10
readonly OPENING_AMOUNT=1000000
for program in "${SERVER}" "${CLIENT}" "${ADMIN}" "${AUDIT}" "${CLI}"; do
    if [[ ! -x "${program}" ]]; then
        echo "${program} is not built" >&2
        exit 1
    fi
done
if ! command -v python3 > /dev/null; then
    echo "python3 is needed for tools/hostile_relay.py" >&2
    exit 1
fi
WORK_DIRECTORY="$(mktemp -d)"
readonly WORK_DIRECTORY
readonly DATABASE="${WORK_DIRECTORY}/ledger.db"
readonly STORE="${WORK_DIRECTORY}/audit.journal"

# stop the programs that are still running and remove the work directory on exit, the relays by their process id
# files because they start in the subshell of a command substitution and are no jobs of this shell
clean_up() {
    local job
    for job in $(jobs -p); do
        kill -KILL "${job}" 2>/dev/null || true
    done
    local pid_file
    for pid_file in "${WORK_DIRECTORY}"/*.pid; do
        if [[ -f "${pid_file}" ]]; then
            kill -KILL "$(cat "${pid_file}")" 2>/dev/null || true
        fi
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

# get the value of a "name: value" line of the client output
get_field() {
    local file="$1"
    local name="$2"
    grep -E -m 1 "^${name}: " "${file}" | sed -E "s/^${name}: //" || true
}

# get the 32 hexadecimal digits of the request key of a transfer
get_request_key() {
    printf '%032x' "$1"
}

# get the amount in cents of a transfer, it depends on the seed and the number
get_amount() {
    echo $(((SEED * 31 + $1 * 17) % 90 + 10))
}

# run the client with the timeout against an endpoint list, keep its output in a file and print its exit code
run_client() {
    local servers="$1"
    local output="$2"
    shift 2
    local exit_code=0
    timeout "${TIMEOUT_SECONDS}" "${CLIENT}" --insecure --server "${servers}" --seed "${SEED}" "$@" > "${output}" 2> "${output}.err" || exit_code=$?
    echo "${exit_code}"
}

# start a relay in front of an endpoint with the profile of the run for a bounded time, print its endpoint
start_relay() {
    local name="$1"
    local target="$2"
    python3 -u "${RELAY}" --target "${target#tcp://}" --listen 127.0.0.1:0 --profile "${RELAY_PROFILE}" --seed "${SEED}" \
        --until "${FAULT_SECONDS}" --log "${WORK_DIRECTORY}/${name}.log" > "${WORK_DIRECTORY}/${name}.txt" 2> "${WORK_DIRECTORY}/${name}.err" &
    echo "$!" > "${WORK_DIRECTORY}/${name}.pid"
    local relay_line
    if relay_line="$(wait_for_line "${WORK_DIRECTORY}/${name}.txt" '^Started HostileRelay on tcp://127\.0\.0\.1:[0-9]+$')"; then
        echo "${relay_line}" | get_endpoint
        return 0
    fi
    return 1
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

# get the number of records of a chain from a "chain valid: N records" line
get_chain_count() {
    local exit_code=0
    timeout "${TIMEOUT_SECONDS}" "${ADMIN}" verify-audit "$@" > "${WORK_DIRECTORY}/verify.txt" 2> /dev/null || exit_code=$?
    if [[ "${exit_code}" == "0" ]]; then
        sed -n -E 's/^chain valid: ([0-9]+) records$/\1/p' "${WORK_DIRECTORY}/verify.txt" | tail -n 1
    fi
}

# the server with its audit feed
"${SERVER}" --insecure --database "${DATABASE}" --endpoint "tcp://127.0.0.1:*" --audit-endpoint "tcp://127.0.0.1:*" \
    --control "tcp://127.0.0.1:*" --workers 2 --seed "${SEED}" > "${WORK_DIRECTORY}/server.txt" 2> "${WORK_DIRECTORY}/server.err" &
server_pid=$!
server_line="$(wait_for_line "${WORK_DIRECTORY}/server.txt" '^Started LedgerServer on tcp://127\.0\.0\.1:[0-9]+$')" || {
    echo "the server did not start" >&2
    cat "${WORK_DIRECTORY}/server.err" >&2 || true
    exit 1
}
SERVER_ENDPOINT="$(echo "${server_line}" | get_endpoint)"
readonly SERVER_ENDPOINT
AUDIT_ENDPOINT="$(wait_for_line "${WORK_DIRECTORY}/server.txt" '^Started AuditPublisher on tcp://127\.0\.0\.1:[0-9]+$' | get_endpoint)" || {
    echo "the audit feed did not start" >&2
    exit 1
}
readonly AUDIT_ENDPOINT
SERVER_CONTROL="$(grep -E -m 1 '^Started ControlServer on ' "${WORK_DIRECTORY}/server.txt" | get_endpoint || true)"
readonly SERVER_CONTROL

# the relays in front of the requests and in front of the feed
if ! REQUEST_RELAY="$(start_relay "request-relay" "${SERVER_ENDPOINT}")" || ! FEED_RELAY="$(start_relay "feed-relay" "${AUDIT_ENDPOINT}")"; then
    echo "a relay did not start" >&2
    exit 1
fi
readonly REQUEST_RELAY
readonly FEED_RELAY
report "server and relays with the profile ${RELAY_PROFILE} and the seed ${SEED}" "pass"

# the follower follows the feed through its relay and fills gaps from the server
"${AUDIT}" --insecure --follow "${FEED_RELAY}" --server "${SERVER_ENDPOINT}" --store "${STORE}" \
    --control "tcp://127.0.0.1:*" --seed "${SEED}" > "${WORK_DIRECTORY}/follower.txt" 2> "${WORK_DIRECTORY}/follower.err" &
follower_pid=$!
if wait_for_line "${WORK_DIRECTORY}/follower.txt" '^Started AuditFollower on ' > /dev/null; then
    report "audit follower started" "pass"
else
    report "audit follower started" "fail"
fi

# the accounts are opened straight on the server, the faults start with the transfers
exit_code="$(run_client "${SERVER_ENDPOINT}" "${WORK_DIRECTORY}/open-alice.txt" open alice "${OPENING_AMOUNT}")"
if [[ "${exit_code}" == "0" ]] && grep -q "^status: ACCEPTED$" "${WORK_DIRECTORY}/open-alice.txt"; then
    exit_code="$(run_client "${SERVER_ENDPOINT}" "${WORK_DIRECTORY}/open-bob.txt" open bob 0)"
fi
if [[ "${exit_code}" == "0" ]] && grep -q "^status: ACCEPTED$" "${WORK_DIRECTORY}/open-bob.txt"; then
    report "accounts opened" "pass"
else
    report "accounts opened" "fail"
fi

# every request through the relay ends with ACCEPTED or OUTCOME_UNKNOWN and its report, never with another status
other_count=0
unknown_count=0
total_amount=0
for number in $(seq 1 "${TRANSFER_COUNT}"); do
    amount="$(get_amount "${number}")"
    total_amount=$((total_amount + amount))
    output="${WORK_DIRECTORY}/transfer-${number}.txt"
    exit_code="$(run_client "${REQUEST_RELAY}" "${output}" transfer alice bob "${amount}" --request-key "$(get_request_key "${number}")")"
    status="$(get_field "${output}" status)"
    if [[ "${status}" == "OUTCOME_UNKNOWN" || ( "${exit_code}" != "0" && -z "${status}" ) ]]; then
        unknown_count=$((unknown_count + 1))
        echo "${number}" >> "${WORK_DIRECTORY}/unknown.txt"
    elif [[ "${status}" != "ACCEPTED" ]]; then
        other_count=$((other_count + 1))
    fi
done
echo "info     profile=${RELAY_PROFILE} seed=${SEED} transfers=${TRANSFER_COUNT} unknown=${unknown_count}"
if [[ "${other_count}" == "0" ]]; then
    report "every request ended ACCEPTED or OUTCOME_UNKNOWN" "pass"
else
    report "every request ended ACCEPTED or OUTCOME_UNKNOWN (${other_count} other)" "fail"
fi

# the unknown outcomes are repeated with their request keys straight on the server, a transfer that was applied is answered from its stored response
retry_failed=0
if [[ -f "${WORK_DIRECTORY}/unknown.txt" ]]; then
    while read -r number; do
        amount="$(get_amount "${number}")"
        output="${WORK_DIRECTORY}/retry-${number}.txt"
        exit_code="$(run_client "${SERVER_ENDPOINT}" "${output}" transfer alice bob "${amount}" --request-key "$(get_request_key "${number}")")"
        if [[ "${exit_code}" != "0" ]] || ! grep -q "^status: ACCEPTED$" "${output}"; then
            retry_failed=$((retry_failed + 1))
        fi
    done < "${WORK_DIRECTORY}/unknown.txt"
fi
if [[ "${retry_failed}" == "0" ]]; then
    report "unknown outcomes repeated with their keys are answered ACCEPTED (${unknown_count} repeated)" "pass"
else
    report "unknown outcomes repeated with their keys are answered ACCEPTED (${retry_failed} failed)" "fail"
fi

# every transfer is in the statement once, whatever the faults did
exit_code="$(run_client "${SERVER_ENDPOINT}" "${WORK_DIRECTORY}/statement.txt" statement alice)"
transfer_lines="$(grep -c -E "^line: [0-9]+ transfer " "${WORK_DIRECTORY}/statement.txt" || true)"
if [[ "${exit_code}" == "0" && "${transfer_lines}" == "${TRANSFER_COUNT}" ]]; then
    report "statement of alice shows every transfer once (${transfer_lines} of ${TRANSFER_COUNT})" "pass"
else
    report "statement of alice shows every transfer once (${transfer_lines} of ${TRANSFER_COUNT})" "fail"
fi
expected_bob="$((total_amount / 100)).$(printf '%02d' $((total_amount % 100))) EUR"
exit_code="$(run_client "${SERVER_ENDPOINT}" "${WORK_DIRECTORY}/balance-bob.txt" balance bob)"
if [[ "${exit_code}" == "0" && "$(get_field "${WORK_DIRECTORY}/balance-bob.txt" balance)" == "${expected_bob}" ]]; then
    report "balance of bob is the sum of the amounts (${expected_bob})" "pass"
else
    report "balance of bob is the sum of the amounts (${expected_bob})" "fail"
fi

# the follower stores the whole chain of the shard in spite of the faults of its feed
database_count="$(get_chain_count --database "${DATABASE}")"
store_count=""
for _ in $(seq 1 $((FOLLOWER_WAIT_SECONDS * 2))); do
    store_count="$(get_chain_count --journal "${STORE}")"
    if [[ -n "${store_count}" && "${store_count}" == "${database_count}" ]]; then
        break
    fi
    sleep 0.5
done
if [[ -n "${database_count}" && "${store_count}" == "${database_count}" ]]; then
    report "verify-audit of the store of the follower: ${store_count} records like the database" "pass"
else
    report "verify-audit of the store of the follower: '${store_count}' records, database '${database_count}'" "fail"
fi

# the follower reports no broken chain
follower_control="$(grep -E -m 1 '^Started ControlServer on ' "${WORK_DIRECTORY}/follower.txt" | get_endpoint || true)"
broken="$(timeout "${TIMEOUT_SECONDS}" "${CLI}" control "${follower_control}" statistics 2> /dev/null | awk '$1 == "broken" { print $2 }')"
if [[ "${broken:-x}" == "0" ]]; then
    report "the audit follower counts no broken chain" "pass"
else
    report "the audit follower counts no broken chain" "fail"
fi
stop_program "${follower_pid}" "${follower_control}"

# the invariant lines of the database at rest
stop_program "${server_pid}" "${SERVER_CONTROL}"
check_exit_code=0
timeout "${TIMEOUT_SECONDS}" "${ADMIN}" check --database "${DATABASE}" > "${WORK_DIRECTORY}/check.txt" 2> "${WORK_DIRECTORY}/check.err" || check_exit_code=$?
grep -E "^invariant,ledger," "${WORK_DIRECTORY}/check.txt" || true
if [[ "${check_exit_code}" == "0" ]]; then
    report "invariants of the database" "pass"
else
    report "invariants of the database" "fail"
fi

# every case ran, the exit code tells whether all of them passed
echo "result   passed=${passed_count} failed=${failed_count}"
if [[ "${failed_count}" -gt 0 ]]; then
    exit 1
fi
