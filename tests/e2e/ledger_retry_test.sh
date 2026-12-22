#!/bin/bash

#
# ledger_retry_test.sh
#
# End-to-end test of the idempotent retries and the failover of the ledger client (L063).
#
# Two servers share one database; the first is reached through tools/hostile_relay.py with the flaky profile.
# The client sends its transfers with --server <relay>,<second server>, and the first server is stopped in the
# middle, so requests are retried with the same request key and fail over to the second server.
# A transfer sent again by hand with --request-key is answered from its stored response.
# The statements show every transfer once; the retry reports name the attempts and the endpoints.
# netcom_ledger_admin check prints the invariant lines, "no transfer applied twice" among them.
# Every program binds tcp://127.0.0.1:* and the script reads the bound endpoint from its "Started" line.
# Every case runs before the exit code is set, 0 means that every case passed.
#
# usage: tests/e2e/ledger_retry_test.sh [build directory] [--seed SEED]
#

set -euo pipefail

# settings with overridable defaults
SOURCE_DIRECTORY="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
readonly SOURCE_DIRECTORY
BUILD_DIRECTORY="${BUILD_DIRECTORY:-${SOURCE_DIRECTORY}/build}"
readonly TIMEOUT_SECONDS="${TIMEOUT_SECONDS:-120}"
SEED="${SEED:-11}"

# print the usage text
print_usage() {
    echo "usage: tests/e2e/ledger_retry_test.sh [build directory] [--seed SEED]"
    echo "  build directory  CMake build directory with the ledger programs (default ${BUILD_DIRECTORY})"
    echo "  --seed SEED      seed of the relay profile (default ${SEED})"
    echo "  TIMEOUT_SECONDS stops a program after that time (default ${TIMEOUT_SECONDS})"
}

# check the arguments
while [[ $# -gt 0 ]]; do
    case "$1" in
        --help) print_usage; exit 0 ;;
        --seed) SEED="${2:?--seed needs a value}"; shift 2 ;;
        -*) echo "unexpected argument: $1" >&2; print_usage >&2; exit 64 ;;
        *) BUILD_DIRECTORY="$1"; shift ;;
    esac
done
readonly SEED
BUILD_DIRECTORY="$(cd "${BUILD_DIRECTORY}" && pwd)"
readonly BUILD_DIRECTORY

readonly SERVER="${BUILD_DIRECTORY}/netcom_ledger_server"
readonly CLIENT="${BUILD_DIRECTORY}/netcom_ledger_client"
readonly ADMIN="${BUILD_DIRECTORY}/netcom_ledger_admin"
readonly RELAY="${SOURCE_DIRECTORY}/tools/hostile_relay.py"
readonly TRANSFER_COUNT=12
readonly KILL_AFTER_COUNT=5
readonly HAND_RETRY_COUNT=3
readonly OPENING_AMOUNT=1000000
readonly TRANSFER_AMOUNT=100
for program in "${SERVER}" "${CLIENT}" "${ADMIN}"; do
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

# stop the programs that are still running and remove the work directory on exit
clean_up() {
    local job
    for job in $(jobs -p); do
        kill -KILL "${job}" 2>/dev/null || true
        wait "${job}" 2>/dev/null || true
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

# run the client with the timeout against an endpoint list, keep its output in a file and print its exit code
run_client() {
    local servers="$1"
    local output="$2"
    shift 2
    local exit_code=0
    timeout "${TIMEOUT_SECONDS}" "${CLIENT}" --insecure --server "${servers}" --seed "${SEED}" "$@" > "${output}" 2> "${output}.err" || exit_code=$?
    echo "${exit_code}"
}

# get the 32 hexadecimal digits of the request key of a transfer
get_request_key() {
    printf '%032x' "$1"
}

# start a server on the shared database and read its bound endpoint, the process id goes to SERVER_PID
start_server() {
    local name="$1"
    "${SERVER}" --insecure --database "${DATABASE}" --endpoint "tcp://127.0.0.1:*" --audit-endpoint none \
        --control "tcp://127.0.0.1:*" --workers 2 --seed "${SEED}" > "${WORK_DIRECTORY}/${name}.txt" 2> "${WORK_DIRECTORY}/${name}.err" &
    SERVER_PID=$!
    local started_line
    if started_line="$(wait_for_line "${WORK_DIRECTORY}/${name}.txt" '^Started LedgerServer on tcp://127\.0\.0\.1:[0-9]+$')"; then
        SERVER_ENDPOINT="$(echo "${started_line}" | get_endpoint)"
        return 0
    fi
    return 1
}

# two servers on one WAL database
SERVER_PID=0
SERVER_ENDPOINT=""
if ! start_server "first"; then
    echo "the first server did not start" >&2
    cat "${WORK_DIRECTORY}/first.err" >&2 || true
    exit 1
fi
readonly FIRST_PID="${SERVER_PID}"
readonly FIRST_ENDPOINT="${SERVER_ENDPOINT}"
if ! start_server "second"; then
    echo "the second server did not start" >&2
    cat "${WORK_DIRECTORY}/second.err" >&2 || true
    exit 1
fi
readonly SECOND_PID="${SERVER_PID}"
readonly SECOND_ENDPOINT="${SERVER_ENDPOINT}"
report "two servers on one database" "pass"

# the first server is reached through the relay with the flaky profile
python3 -u "${RELAY}" --target "${FIRST_ENDPOINT#tcp://}" --listen 127.0.0.1:0 --profile flaky --seed "${SEED}" \
    --log "${WORK_DIRECTORY}/relay.log" > "${WORK_DIRECTORY}/relay.txt" 2> "${WORK_DIRECTORY}/relay.err" &
if relay_line="$(wait_for_line "${WORK_DIRECTORY}/relay.txt" '^Started HostileRelay on tcp://127\.0\.0\.1:[0-9]+$')"; then
    RELAY_ENDPOINT="$(echo "${relay_line}" | get_endpoint)"
    report "relay with the flaky profile" "pass"
else
    echo "the relay did not start" >&2
    cat "${WORK_DIRECTORY}/relay.err" >&2 || true
    exit 1
fi
readonly RELAY_ENDPOINT
readonly ENDPOINT_LIST="${RELAY_ENDPOINT},${SECOND_ENDPOINT}"

# open the accounts through the second server, which the relay does not touch
exit_code="$(run_client "${SECOND_ENDPOINT}" "${WORK_DIRECTORY}/open-alice.txt" open alice "${OPENING_AMOUNT}")"
if [[ "${exit_code}" == "0" ]] && grep -q "^status: ACCEPTED$" "${WORK_DIRECTORY}/open-alice.txt"; then
    exit_code="$(run_client "${SECOND_ENDPOINT}" "${WORK_DIRECTORY}/open-bob.txt" open bob 0)"
fi
if [[ "${exit_code}" == "0" ]] && grep -q "^status: ACCEPTED$" "${WORK_DIRECTORY}/open-bob.txt"; then
    report "accounts opened" "pass"
else
    report "accounts opened" "fail"
fi

# send the transfers in the background with the relay first in the list, and stop the first server in the middle
# a client run that ends without ACCEPTED is sent again by hand with the same key, at most three times with a backoff
(
    for number in $(seq 1 "${TRANSFER_COUNT}"); do
        key="$(get_request_key "${number}")"
        output="${WORK_DIRECTORY}/transfer-${number}.txt"
        hand_retries=0
        while true; do
            exit_code="$(run_client "${ENDPOINT_LIST}" "${output}" transfer alice bob "${TRANSFER_AMOUNT}" --request-key "${key}")"
            if [[ "${exit_code}" == "0" ]] && grep -q "^status: ACCEPTED$" "${output}"; then
                break
            fi
            hand_retries=$((hand_retries + 1))
            if [[ "${hand_retries}" -gt "${HAND_RETRY_COUNT}" ]]; then
                break
            fi
            sleep "$((hand_retries / 2)).$((hand_retries % 2 * 5))"
        done
        echo "${number} ${hand_retries}" >> "${WORK_DIRECTORY}/progress.txt"
    done
    echo "done" >> "${WORK_DIRECTORY}/progress.txt"
) &
sender_job=$!
for _ in $(seq 1 $((TIMEOUT_SECONDS * 10))); do
    if [[ "$(grep -c -E '^[0-9]+ ' "${WORK_DIRECTORY}/progress.txt" 2>/dev/null || true)" -ge "${KILL_AFTER_COUNT}" ]]; then
        break
    fi
    sleep 0.1
done
kill -KILL "${FIRST_PID}" 2>/dev/null || true
first_exit_code=0
wait "${FIRST_PID}" 2>/dev/null || first_exit_code=$?
if [[ "${first_exit_code}" == "137" ]]; then
    report "first server stopped in the middle" "pass"
else
    report "first server stopped in the middle" "fail"
fi
for _ in $(seq 1 $((TIMEOUT_SECONDS * 10))); do
    if grep -q "^done$" "${WORK_DIRECTORY}/progress.txt" 2>/dev/null; then
        break
    fi
    sleep 0.1
done
wait "${sender_job}" 2>/dev/null || true

# every transfer was answered with ACCEPTED, with the same request key on every attempt
accepted_count=0
failed_over_count=0
retried_count=0
for number in $(seq 1 "${TRANSFER_COUNT}"); do
    output="${WORK_DIRECTORY}/transfer-${number}.txt"
    if grep -q "^status: ACCEPTED$" "${output}" 2>/dev/null; then
        accepted_count=$((accepted_count + 1))
    fi
    if grep -q "^report: " "${output}" 2>/dev/null; then
        retried_count=$((retried_count + 1))
        if grep "^report: " "${output}" | grep -F "${SECOND_ENDPOINT}" > /dev/null; then
            failed_over_count=$((failed_over_count + 1))
        fi
    fi
done
if [[ "${accepted_count}" == "${TRANSFER_COUNT}" ]]; then
    report "every transfer answered ACCEPTED (${accepted_count} of ${TRANSFER_COUNT})" "pass"
else
    report "every transfer answered ACCEPTED (${accepted_count} of ${TRANSFER_COUNT})" "fail"
fi
if [[ "${failed_over_count}" -ge 1 ]]; then
    report "a request failed over to the second server" "pass"
else
    report "a request failed over to the second server" "fail"
fi
hand_retry_total="$(awk '/^[0-9]+ / { total += $2 } END { print total + 0 }' "${WORK_DIRECTORY}/progress.txt" 2>/dev/null || echo 0)"
echo "info     transfers=${TRANSFER_COUNT} retried=${retried_count} failed_over=${failed_over_count} hand_retries=${hand_retry_total} seed=${SEED}"

# the statements show every transfer once
exit_code="$(run_client "${SECOND_ENDPOINT}" "${WORK_DIRECTORY}/statement-alice.txt" statement alice)"
transfer_lines="$(grep -c -E "^line: [0-9]+ transfer -1\.00 EUR " "${WORK_DIRECTORY}/statement-alice.txt" || true)"
all_lines="$(grep -c -E "^line: " "${WORK_DIRECTORY}/statement-alice.txt" || true)"
if [[ "${exit_code}" == "0" && "${transfer_lines}" == "${TRANSFER_COUNT}" && "${all_lines}" == "$((TRANSFER_COUNT + 1))" ]]; then
    report "statement of alice shows every transfer once (${transfer_lines} transfers in ${all_lines} lines)" "pass"
else
    report "statement of alice shows every transfer once (${transfer_lines} transfers in ${all_lines} lines)" "fail"
fi
exit_code="$(run_client "${SECOND_ENDPOINT}" "${WORK_DIRECTORY}/balance-alice.txt" balance alice)"
expected_alice="$(((OPENING_AMOUNT - TRANSFER_COUNT * TRANSFER_AMOUNT) / 100)).00 EUR"
if [[ "${exit_code}" == "0" && "$(get_field "${WORK_DIRECTORY}/balance-alice.txt" balance)" == "${expected_alice}" ]]; then
    report "balance of alice" "pass"
else
    report "balance of alice" "fail"
fi
exit_code="$(run_client "${SECOND_ENDPOINT}" "${WORK_DIRECTORY}/balance-bob.txt" balance bob)"
expected_bob="$((TRANSFER_COUNT * TRANSFER_AMOUNT / 100)).00 EUR"
if [[ "${exit_code}" == "0" && "$(get_field "${WORK_DIRECTORY}/balance-bob.txt" balance)" == "${expected_bob}" ]]; then
    report "balance of bob" "pass"
else
    report "balance of bob" "fail"
fi

# a transfer sent again by hand with its request key is answered from its stored response
original_entry="$(get_field "${WORK_DIRECTORY}/transfer-3.txt" "entry id")"
exit_code="$(run_client "${SECOND_ENDPOINT}" "${WORK_DIRECTORY}/again.txt" transfer alice bob "${TRANSFER_AMOUNT}" --request-key "$(get_request_key 3)")"
if [[ "${exit_code}" == "0" && "$(get_field "${WORK_DIRECTORY}/again.txt" "entry id")" == "${original_entry}" && -n "${original_entry}" ]] \
   && grep -q "^status: ACCEPTED$" "${WORK_DIRECTORY}/again.txt"; then
    report "a repeated request key gets the stored response" "pass"
else
    report "a repeated request key gets the stored response" "fail"
fi

# the same request key with another amount is refused
exit_code="$(run_client "${SECOND_ENDPOINT}" "${WORK_DIRECTORY}/other.txt" transfer alice bob 200 --request-key "$(get_request_key 3)")"
if grep -q "^status: DUPLICATE_REQUEST$" "${WORK_DIRECTORY}/other.txt" && [[ "${exit_code}" != "0" ]]; then
    report "a repeated request key with other content is refused" "pass"
else
    report "a repeated request key with other content is refused" "fail"
fi

# the statement is the same after the repeated requests
exit_code="$(run_client "${SECOND_ENDPOINT}" "${WORK_DIRECTORY}/statement-after.txt" statement alice)"
if [[ "$(grep -c -E '^line: ' "${WORK_DIRECTORY}/statement-after.txt" || true)" == "$((TRANSFER_COUNT + 1))" ]]; then
    report "the repeated requests posted nothing" "pass"
else
    report "the repeated requests posted nothing" "fail"
fi

# stop the second server and check the database, the invariant lines are the ones of the other scripts
kill -TERM "${SECOND_PID}" 2>/dev/null || true
wait "${SECOND_PID}" 2>/dev/null || true
check_exit_code=0
timeout "${TIMEOUT_SECONDS}" "${ADMIN}" check --database "${DATABASE}" > "${WORK_DIRECTORY}/check.txt" 2> "${WORK_DIRECTORY}/check.err" || check_exit_code=$?
grep -E "^invariant,ledger," "${WORK_DIRECTORY}/check.txt" || true
if [[ "${check_exit_code}" == "0" ]] \
   && grep -q -E "^invariant,ledger,no transfer applied twice,ok," "${WORK_DIRECTORY}/check.txt" \
   && grep -q -E "^invariant,ledger,money conserved,ok," "${WORK_DIRECTORY}/check.txt" \
   && grep -q -E "^invariant,ledger,audit chain valid,ok," "${WORK_DIRECTORY}/check.txt"; then
    report "invariants of the database" "pass"
else
    report "invariants of the database" "fail"
fi

# every case ran, the exit code tells whether all of them passed
echo "result   passed=${passed_count} failed=${failed_count}"
if [[ "${failed_count}" -gt 0 ]]; then
    exit 1
fi
