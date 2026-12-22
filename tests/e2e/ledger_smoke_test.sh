#!/bin/bash

#
# ledger_smoke_test.sh
#
# End-to-end smoke test of the ledger server and client with real processes on 127.0.0.1 (L062).
#
# It starts netcom_ledger_server --insecure on tcp://127.0.0.1:* with a database in a temporary directory and
# reads the bound endpoint from its "Started LedgerServer on <endpoint>" line.
# The client opens alice with 10000 and bob with 0, transfers 2500 from alice to bob, and the script checks the
# balances 7500 and 2500, the statement lines of both, the refusals INSUFFICIENT_FUNDS, UNKNOWN_ACCOUNT and
# SAME_ACCOUNT, the line mode of the shell command, and STATUS and STOP through the control endpoint.
# netcom_ledger_admin check prints the invariant lines "invariant,ledger,<name>,ok|FAILED,<detail>".
# A misused command line of the server ends with 64, a database or key directory that it can not open with 1.
# Every program binds tcp://127.0.0.1:* and the script reads the bound endpoint from its "Started" line.
# Every case runs before the exit code is set, 0 means that every case passed.
#
# usage: tests/e2e/ledger_smoke_test.sh [build directory]
#

set -euo pipefail

# settings with overridable defaults
SOURCE_DIRECTORY="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
readonly SOURCE_DIRECTORY
BUILD_DIRECTORY="${BUILD_DIRECTORY:-${SOURCE_DIRECTORY}/build}"
readonly TIMEOUT_SECONDS="${TIMEOUT_SECONDS:-120}"

# print the usage text
print_usage() {
    echo "usage: tests/e2e/ledger_smoke_test.sh [build directory]"
    echo "  build directory  CMake build directory with the ledger programs (default ${BUILD_DIRECTORY})"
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

readonly SERVER="${BUILD_DIRECTORY}/netcom_ledger_server"
readonly CLIENT="${BUILD_DIRECTORY}/netcom_ledger_client"
readonly ADMIN="${BUILD_DIRECTORY}/netcom_ledger_admin"
readonly CLI="${BUILD_DIRECTORY}/netcom_cli"
for program in "${SERVER}" "${CLIENT}" "${ADMIN}" "${CLI}"; do
    if [[ ! -x "${program}" ]]; then
        echo "${program} is not built" >&2
        exit 1
    fi
done
WORK_DIRECTORY="$(mktemp -d)"
readonly WORK_DIRECTORY
readonly DATABASE="${WORK_DIRECTORY}/ledger.db"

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

# run a program to its end, keep its output in a file and print its exit code
# arguments: output file, program, then the arguments of the program
run_program() {
    local output="$1"
    shift
    local exit_code=0
    timeout "${TIMEOUT_SECONDS}" "$@" < /dev/null > "${output}" 2> "${output}.err" || exit_code=$?
    echo "${exit_code}"
}

# run the client in the lab mode against the server, keep its output in a file and print its exit code
# arguments: output file, then the command
run_client() {
    local output="$1"
    shift
    run_program "${output}" "${CLIENT}" --insecure --server "${SERVER_ENDPOINT}" "$@"
}

# get the value of a counter of the STATISTICS answer of the control endpoint
get_statistic() {
    local name="$1"
    timeout "${TIMEOUT_SECONDS}" "${CLI}" control "${SERVER_CONTROL}" statistics 2> /dev/null | awk -v name="${name}" '$1 == name { print $2 }'
}

# a server refuses a misused command line with 64 and a database it can not open with 1, before it binds anything
exit_code="$(run_program "${WORK_DIRECTORY}/bogus.txt" "${SERVER}" --insecure --bogus)"
shard_exit_code="$(run_program "${WORK_DIRECTORY}/shard.txt" "${SERVER}" --insecure --shard 1 --shards 1 \
    --database "${WORK_DIRECTORY}/shard.db" --endpoint "tcp://127.0.0.1:*" --control "tcp://127.0.0.1:*")"
if [[ "${exit_code}" == "64" && "${shard_exit_code}" == "64" ]]; then
    report "server refuses an unknown option and a shard outside --shards with 64" "pass"
else
    report "server refuses an unknown option and a shard outside --shards with 64 (${exit_code}, ${shard_exit_code})" "fail"
fi
exit_code="$(run_program "${WORK_DIRECTORY}/no-directory.txt" "${SERVER}" --insecure --audit-endpoint none \
    --database "${WORK_DIRECTORY}/no/such/directory/ledger.db" --endpoint "tcp://127.0.0.1:*" --control "tcp://127.0.0.1:*")"
keys_exit_code="$(run_program "${WORK_DIRECTORY}/no-keys.txt" "${SERVER}" --keys "${WORK_DIRECTORY}/no-keys" \
    --audit-endpoint none --database "${WORK_DIRECTORY}/keys.db" --endpoint "tcp://127.0.0.1:*" --control "tcp://127.0.0.1:*")"
if [[ "${exit_code}" == "1" && "${keys_exit_code}" == "1" ]] \
   && ! grep -q "^Started LedgerServer" "${WORK_DIRECTORY}/no-directory.txt" "${WORK_DIRECTORY}/no-keys.txt"; then
    report "server without its database or without its keys ends with 1 and never starts" "pass"
else
    report "server without its database or without its keys ends with 1 and never starts (${exit_code}, ${keys_exit_code})" "fail"
fi

# the lab server of the smoke test, with one worker and no audit feed
"${SERVER}" --insecure --database "${DATABASE}" --endpoint "tcp://127.0.0.1:*" --audit-endpoint none \
    --control "tcp://127.0.0.1:*" --workers 1 > "${WORK_DIRECTORY}/server.txt" 2> "${WORK_DIRECTORY}/server.err" &
server_pid=$!
if ! started_line="$(wait_for_line "${WORK_DIRECTORY}/server.txt" '^Started LedgerServer on tcp://127\.0\.0\.1:[0-9]+$')"; then
    echo "the server did not start" >&2
    cat "${WORK_DIRECTORY}/server.err" >&2 || true
    exit 1
fi
SERVER_ENDPOINT="$(echo "${started_line}" | get_endpoint)"
SERVER_CONTROL="$(wait_for_line "${WORK_DIRECTORY}/server.txt" '^Started ControlServer on tcp://127\.0\.0\.1:[0-9]+$' | get_endpoint)"
readonly SERVER_ENDPOINT
readonly SERVER_CONTROL
if grep -q -F "(--insecure: no CURVE, no ZAP, no sessions, never for real money)" "${WORK_DIRECTORY}/server.err"; then
    report "server names the lab mode when it starts" "pass"
else
    report "server names the lab mode when it starts" "fail"
fi

# alice opens with 10000 cents and bob with nothing
exit_code="$(run_client "${WORK_DIRECTORY}/open-alice.txt" open alice 10000)"
bob_exit_code="$(run_client "${WORK_DIRECTORY}/open-bob.txt" open bob 0)"
if [[ "${exit_code}" == "0" && "${bob_exit_code}" == "0" ]] \
   && grep -q "^status: ACCEPTED$" "${WORK_DIRECTORY}/open-alice.txt" \
   && grep -q "^shard: shard-0$" "${WORK_DIRECTORY}/open-alice.txt" \
   && grep -q -E "^entry id: [0-9]+$" "${WORK_DIRECTORY}/open-alice.txt" \
   && grep -q "^balance: 100.00 EUR$" "${WORK_DIRECTORY}/open-alice.txt" \
   && grep -q "^balance: 0.00 EUR$" "${WORK_DIRECTORY}/open-bob.txt"; then
    report "open alice 10000 and bob 0" "pass"
else
    report "open alice 10000 and bob 0" "fail"
fi

# a transfer of 2500 leaves 7500 and 2500
exit_code="$(run_client "${WORK_DIRECTORY}/transfer.txt" transfer alice bob 2500)"
run_client "${WORK_DIRECTORY}/balance-alice.txt" balance alice > /dev/null
run_client "${WORK_DIRECTORY}/balance-bob.txt" balance bob > /dev/null
if [[ "${exit_code}" == "0" ]] && grep -q "^status: ACCEPTED$" "${WORK_DIRECTORY}/transfer.txt" \
   && grep -q "^balance: 75.00 EUR$" "${WORK_DIRECTORY}/balance-alice.txt" \
   && grep -q "^balance: 25.00 EUR$" "${WORK_DIRECTORY}/balance-bob.txt"; then
    report "transfer 2500 from alice to bob gives the balances 7500 and 2500" "pass"
else
    report "transfer 2500 from alice to bob gives the balances 7500 and 2500" "fail"
fi

# each statement holds the opening and the transfer, newest balance last
alice_exit_code="$(run_client "${WORK_DIRECTORY}/statement-alice.txt" statement alice)"
bob_exit_code="$(run_client "${WORK_DIRECTORY}/statement-bob.txt" statement bob)"
if [[ "${alice_exit_code}" == "0" && "${bob_exit_code}" == "0" ]] \
   && [[ "$(grep -c "^line: " "${WORK_DIRECTORY}/statement-alice.txt")" == "2" ]] \
   && [[ "$(grep -c "^line: " "${WORK_DIRECTORY}/statement-bob.txt")" == "2" ]] \
   && grep -q -E "^line: [0-9]+ open 100\.00 EUR balance 100\.00 EUR time [0-9]+$" "${WORK_DIRECTORY}/statement-alice.txt" \
   && grep "^line: " "${WORK_DIRECTORY}/statement-alice.txt" | tail -n 1 | grep -q -E "^line: [0-9]+ transfer .* balance 75\.00 EUR time [0-9]+$" \
   && grep "^line: " "${WORK_DIRECTORY}/statement-bob.txt" | tail -n 1 | grep -q -E "^line: [0-9]+ transfer .* balance 25\.00 EUR time [0-9]+$" \
   && grep -q "^more: no$" "${WORK_DIRECTORY}/statement-alice.txt"; then
    report "statements of alice and bob" "pass"
else
    report "statements of alice and bob" "fail"
fi

# the refusals of the book end the client with 1 and change nothing
funds_exit_code="$(run_client "${WORK_DIRECTORY}/funds.txt" transfer bob alice 999999)"
unknown_exit_code="$(run_client "${WORK_DIRECTORY}/unknown.txt" balance nobody)"
same_exit_code="$(run_client "${WORK_DIRECTORY}/same.txt" transfer alice alice 100)"
run_client "${WORK_DIRECTORY}/balance-after.txt" balance bob > /dev/null
if [[ "${funds_exit_code}" == "1" ]] && grep -q "^status: INSUFFICIENT_FUNDS$" "${WORK_DIRECTORY}/funds.txt"; then
    report "transfer above the balance is INSUFFICIENT_FUNDS" "pass"
else
    report "transfer above the balance is INSUFFICIENT_FUNDS" "fail"
fi
if [[ "${unknown_exit_code}" == "1" ]] && grep -q "^status: UNKNOWN_ACCOUNT$" "${WORK_DIRECTORY}/unknown.txt"; then
    report "balance of an account that does not exist is UNKNOWN_ACCOUNT" "pass"
else
    report "balance of an account that does not exist is UNKNOWN_ACCOUNT" "fail"
fi
if [[ "${same_exit_code}" == "1" ]] && grep -q "^status: SAME_ACCOUNT$" "${WORK_DIRECTORY}/same.txt" \
   && grep -q "^balance: 25.00 EUR$" "${WORK_DIRECTORY}/balance-after.txt"; then
    report "transfer to the same account is SAME_ACCOUNT and the balances stay" "pass"
else
    report "transfer to the same account is SAME_ACCOUNT and the balances stay" "fail"
fi

# the shell runs one command per line, skips comments and stops at exit
printf 'deposit bob 500\n# a comment\n\nbalance bob\nexit\nwithdraw bob 500\n' > "${WORK_DIRECTORY}/shell-input.txt"
exit_code=0
timeout "${TIMEOUT_SECONDS}" "${CLIENT}" --insecure --server "${SERVER_ENDPOINT}" shell < "${WORK_DIRECTORY}/shell-input.txt" \
    > "${WORK_DIRECTORY}/shell.txt" 2> "${WORK_DIRECTORY}/shell.err" || exit_code=$?
if [[ "${exit_code}" == "0" ]] && [[ "$(grep -c "^status: ACCEPTED$" "${WORK_DIRECTORY}/shell.txt")" == "2" ]] \
   && [[ "$(grep -c "^balance: 30.00 EUR$" "${WORK_DIRECTORY}/shell.txt")" == "2" ]]; then
    report "shell runs the lines up to exit" "pass"
else
    report "shell runs the lines up to exit" "fail"
fi
printf 'balance bob\nbogus words\nbalance alice\n' > "${WORK_DIRECTORY}/shell-misuse.txt"
exit_code=0
timeout "${TIMEOUT_SECONDS}" "${CLIENT}" --insecure --server "${SERVER_ENDPOINT}" shell < "${WORK_DIRECTORY}/shell-misuse.txt" \
    > "${WORK_DIRECTORY}/shell-misuse-out.txt" 2> /dev/null || exit_code=$?
if [[ "${exit_code}" == "64" ]] && [[ "$(grep -c "^status: ACCEPTED$" "${WORK_DIRECTORY}/shell-misuse-out.txt")" == "2" ]]; then
    report "shell goes on after a misused line and ends with 64" "pass"
else
    report "shell goes on after a misused line and ends with 64" "fail"
fi

# the control endpoint answers STATUS and the counters of the server
exit_code="$(run_program "${WORK_DIRECTORY}/status.txt" "${CLI}" control "${SERVER_CONTROL}" status)"
posted_count="$(get_statistic posted)"
stale_count="$(get_statistic stale)"
requests_count="$(get_statistic requests)"
if [[ "${exit_code}" == "0" ]] && grep -q "^STATUS: running$" "${WORK_DIRECTORY}/status.txt" \
   && [[ "${posted_count}" == "4" && "${stale_count}" == "0" && "${requests_count:-0}" -ge 14 ]]; then
    report "control STATUS and STATISTICS (posted ${posted_count}, requests ${requests_count})" "pass"
else
    report "control STATUS and STATISTICS (posted ${posted_count}, requests ${requests_count})" "fail"
fi

# STOP closes the server cleanly with 0
exit_code="$(run_program "${WORK_DIRECTORY}/stop.txt" "${CLI}" control "${SERVER_CONTROL}" stop)"
server_exit_code=0
wait "${server_pid}" || server_exit_code=$?
if [[ "${exit_code}" == "0" && "${server_exit_code}" == "0" ]] && grep -q "^STOP: stopping$" "${WORK_DIRECTORY}/stop.txt" \
   && grep -q "^Closed LedgerServer$" "${WORK_DIRECTORY}/server.txt"; then
    report "control STOP closes the server with 0" "pass"
else
    report "control STOP closes the server with 0 (${server_exit_code})" "fail"
fi

# the database of the whole run holds its invariants
check_exit_code="$(run_program "${WORK_DIRECTORY}/check.txt" "${ADMIN}" check --database "${DATABASE}")"
grep -E "^invariant,ledger," "${WORK_DIRECTORY}/check.txt" || true
if [[ "${check_exit_code}" == "0" ]] && grep -q -E "^invariant,ledger," "${WORK_DIRECTORY}/check.txt" \
   && ! grep -q -E "^invariant,ledger,[^,]*,FAILED," "${WORK_DIRECTORY}/check.txt"; then
    report "invariants of the database" "pass"
else
    report "invariants of the database" "fail"
fi

# every case ran, the exit code tells whether all of them passed
echo "result   passed=${passed_count} failed=${failed_count}"
if [[ "${failed_count}" -gt 0 ]]; then
    exit 1
fi
