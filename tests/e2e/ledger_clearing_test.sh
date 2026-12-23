#!/bin/bash

#
# ledger_clearing_test.sh
#
# End-to-end test of the cross-shard transfers through the clearing service (L068).
#
# Two shards and the clearing service run in the lab mode; alice lands on shard 0 and carol on shard 1.
# A transfer from alice to carol goes through hold, credit and settle; a transfer to an unknown account is reversed.
# The clearing service is killed during a saga and started again: it prints "resumed saga <id>: held", ends the
# saga with "resumed saga <id>: settled", and the client gets the outcome of its transfer once.
# netcom_ledger_admin check over both databases and the saga log prints the invariant lines, the clearing
# accounts sum to zero and "no saga left open".
# The shards and the clearing service get free ports of their own, because a restarted program needs the endpoint
# of its first run; the control endpoints bind tcp://127.0.0.1:*, and the script waits for every "Started" line.
# Every case runs before the exit code is set, 0 means that every case passed.
#
# usage: tests/e2e/ledger_clearing_test.sh [build directory]
#

set -euo pipefail

# settings with overridable defaults
SOURCE_DIRECTORY="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
readonly SOURCE_DIRECTORY
BUILD_DIRECTORY="${BUILD_DIRECTORY:-${SOURCE_DIRECTORY}/build}"
readonly TIMEOUT_SECONDS="${TIMEOUT_SECONDS:-120}"

# print the usage text
print_usage() {
    echo "usage: tests/e2e/ledger_clearing_test.sh [build directory]"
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

readonly CLIENT="${BUILD_DIRECTORY}/netcom_ledger_client"
readonly SERVER="${BUILD_DIRECTORY}/netcom_ledger_server"
readonly CLEARING="${BUILD_DIRECTORY}/netcom_ledger_clearing"
readonly ADMIN="${BUILD_DIRECTORY}/netcom_ledger_admin"
for program in "${CLIENT}" "${SERVER}" "${CLEARING}" "${ADMIN}"; do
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

# get a port that nothing listens on, the restartable programs need an endpoint that stays; the range ends below the
# ports of outgoing connections (32768 and up), which stay taken for a minute after their end without a listener
get_free_port() {
    local port
    for _ in $(seq 1 50); do
        port="$(shuf -i 20000-32767 -n 1)"
        if ! (exec 3<>"/dev/tcp/127.0.0.1/${port}") 2>/dev/null; then
            echo "${port}"
            return 0
        fi
    done
    return 1
}

SHARD_PORT_0="$(get_free_port)"
SHARD_PORT_1="$(get_free_port)"
CLEARING_PORT="$(get_free_port)"
readonly SHARD_PORT_0
readonly SHARD_PORT_1
readonly CLEARING_PORT
readonly SHARD_LIST="0=tcp://127.0.0.1:${SHARD_PORT_0},1=tcp://127.0.0.1:${SHARD_PORT_1}"
readonly CLEARING_ENDPOINT="tcp://127.0.0.1:${CLEARING_PORT}"

# print the end of the output of a program that did not start, then end the run
fail_start() {
    echo "the $1 did not start" >&2
    tail -n 15 "$2" >&2
    exit 1
}

# start a shard in the lab mode, its output goes to a file of its own
shard_pid_0=""
shard_pid_1=""
start_shard() {
    local shard="$1"
    local port="$2"
    "${SERVER}" --insecure --shard "${shard}" --shards 2 --workers 1 \
        --database "${WORK_DIRECTORY}/shard-${shard}.db" \
        --endpoint "tcp://127.0.0.1:${port}" --audit-endpoint none --control "tcp://127.0.0.1:*" \
        >> "${WORK_DIRECTORY}/shard-${shard}.log" 2>&1 &
    if [[ "${shard}" == "0" ]]; then shard_pid_0=$!; else shard_pid_1=$!; fi
    wait_for_line "${WORK_DIRECTORY}/shard-${shard}.log" "^Started LedgerServer on " > /dev/null \
        || fail_start "shard ${shard}" "${WORK_DIRECTORY}/shard-${shard}.log"
}

# start the clearing service, its output goes to a file that a restart appends to
clearing_pid=""
start_clearing() {
    "${CLEARING}" --insecure --shards 2 --server "${SHARD_LIST}" \
        --endpoint "${CLEARING_ENDPOINT}" --control "tcp://127.0.0.1:*" \
        --journal "${WORK_DIRECTORY}/saga.journal" \
        >> "${WORK_DIRECTORY}/clearing.log" 2>&1 &
    clearing_pid=$!
    wait_for_line "${WORK_DIRECTORY}/clearing.log" "^Started ClearingService on " > /dev/null \
        || fail_start "clearing service" "${WORK_DIRECTORY}/clearing.log"
}

# run the client against the two shards and the clearing service, keep its output and expose its exit code
run_client() {
    local exit_code=0
    timeout "${TIMEOUT_SECONDS}" "${CLIENT}" --insecure --shards 2 --server "${SHARD_LIST}" \
        --clearing "${CLEARING_ENDPOINT}" "$@" \
        > "${WORK_DIRECTORY}/out.txt" 2> "${WORK_DIRECTORY}/err.txt" || exit_code=$?
    echo "${exit_code}"
}

# get the number of the shard that holds an account, the client prints it also for an unknown account
get_shard_of() {
    run_client balance "$1" > /dev/null
    sed -n -E 's/^shard: shard-([0-9]+)$/\1/p' "${WORK_DIRECTORY}/out.txt"
}

# find account names on the two shards by the line "shard: shard-N" of the balance command
find_account() {
    local wanted="$1"
    local skip="$2"
    local number
    for number in $(seq 1 200); do
        if [[ "$(get_shard_of "acct-${number}")" == "${wanted}" ]]; then
            if [[ "${skip}" == "0" ]]; then
                echo "acct-${number}"
                return 0
            fi
            skip=$((skip - 1))
        fi
    done
    return 1
}

# start the whole service
start_shard 0 "${SHARD_PORT_0}"
start_shard 1 "${SHARD_PORT_1}"
start_clearing
alice="$(find_account 0 0)"
carol="$(find_account 1 0)"
ghost="$(find_account 1 1)"
if [[ -z "${alice}" || -z "${carol}" || -z "${ghost}" ]]; then
    echo "no account name found for both shards" >&2
    exit 1
fi

# the accounts of the two shards open with their money
exit_code="$(run_client open "${alice}" 100000)"
if [[ "${exit_code}" == "0" ]] && grep -q "^status: ACCEPTED$" "${WORK_DIRECTORY}/out.txt" \
   && grep -q "^shard: shard-0$" "${WORK_DIRECTORY}/out.txt" && grep -q -E "^request key: [0-9a-f]{32}$" "${WORK_DIRECTORY}/out.txt"; then
    report "open on shard 0" "pass"
else
    report "open on shard 0" "fail"
fi
exit_code="$(run_client open "${carol}" 5000)"
if [[ "${exit_code}" == "0" ]] && grep -q "^shard: shard-1$" "${WORK_DIRECTORY}/out.txt"; then
    report "open on shard 1" "pass"
else
    report "open on shard 1" "fail"
fi

# a transfer across the shards settles, the answer comes from the clearing service
exit_code="$(run_client transfer "${alice}" "${carol}" 30000)"
if [[ "${exit_code}" == "0" ]] && grep -q "^status: ACCEPTED$" "${WORK_DIRECTORY}/out.txt" \
   && grep -q "^shard: clearing$" "${WORK_DIRECTORY}/out.txt"; then
    report "settled transfer" "pass"
else
    report "settled transfer" "fail"
fi
run_client balance "${alice}" > /dev/null
alice_settled="$(grep -c "^balance: 700.00 EUR$" "${WORK_DIRECTORY}/out.txt" || true)"
run_client balance "${carol}" > /dev/null
carol_settled="$(grep -c "^balance: 350.00 EUR$" "${WORK_DIRECTORY}/out.txt" || true)"
if [[ "${alice_settled}" == "1" && "${carol_settled}" == "1" ]]; then
    report "balances after the settled transfer" "pass"
else
    report "balances after the settled transfer" "fail"
fi

# a transfer to an account that does not exist is reversed and the money comes back
exit_code="$(run_client transfer "${alice}" "${ghost}" 10000)"
if [[ "${exit_code}" == "1" ]] && grep -q "^status: UNKNOWN_ACCOUNT$" "${WORK_DIRECTORY}/out.txt"; then
    report "reversed transfer" "pass"
else
    report "reversed transfer" "fail"
fi
run_client balance "${alice}" > /dev/null
if grep -q "^balance: 700.00 EUR$" "${WORK_DIRECTORY}/out.txt" && grep -q "^held: 0.00 EUR$" "${WORK_DIRECTORY}/out.txt"; then
    report "balance after the reversed transfer" "pass"
else
    report "balance after the reversed transfer" "fail"
fi

# a transfer without enough money fails at the hold
exit_code="$(run_client transfer "${alice}" "${carol}" 9999999)"
if [[ "${exit_code}" == "1" ]] && grep -q "^status: INSUFFICIENT_FUNDS$" "${WORK_DIRECTORY}/out.txt"; then
    report "transfer without funds" "pass"
else
    report "transfer without funds" "fail"
fi

# a wrong command line ends with the exit code 64 and prints no status
for arguments in "" "bogus" "transfer ${alice} ${carol}" "deposit ${alice} abc" "send-bytes 0 zz 00"; do
    # shellcheck disable=SC2086
    exit_code="$(run_client ${arguments})"
    if [[ "${exit_code}" == "64" && ! -s "${WORK_DIRECTORY}/out.txt" ]]; then
        report "misuse: ${arguments:-no arguments}" "pass"
    else
        report "misuse: ${arguments:-no arguments}" "fail"
    fi
done

# the shard of the target dies, the transfer holds the money and the client gets no answer
kill -9 "${shard_pid_1}" 2>/dev/null || true
wait "${shard_pid_1}" 2>/dev/null || true
request_key="0123456789abcdef0123456789abcdef"
exit_code="$(run_client --request-key "${request_key}" transfer "${alice}" "${carol}" 20000)"
if [[ "${exit_code}" == "1" ]] && grep -q "^status: OUTCOME_UNKNOWN$" "${WORK_DIRECTORY}/out.txt" \
   && grep -q "^request key: ${request_key}$" "${WORK_DIRECTORY}/out.txt" \
   && grep -q "^report: " "${WORK_DIRECTORY}/out.txt"; then
    report "transfer without an answer is unknown" "pass"
else
    report "transfer without an answer is unknown" "fail"
fi
run_client balance "${alice}" > /dev/null
if grep -q "^held: 200.00 EUR$" "${WORK_DIRECTORY}/out.txt"; then
    report "money is held while the saga waits" "pass"
else
    report "money is held while the saga waits" "fail"
fi

# the clearing service is killed in the middle of the saga and started again with the same saga log
kill -9 "${clearing_pid}" 2>/dev/null || true
wait "${clearing_pid}" 2>/dev/null || true
start_shard 1 "${SHARD_PORT_1}"
start_clearing
if wait_for_line "${WORK_DIRECTORY}/clearing.log" "^resumed saga [0-9]+: held$" > /dev/null; then
    report "saga resumed from the log" "pass"
else
    report "saga resumed from the log" "fail"
fi
if wait_for_line "${WORK_DIRECTORY}/clearing.log" "^resumed saga [0-9]+: settled$" > /dev/null; then
    report "resumed saga settled" "pass"
else
    report "resumed saga settled" "fail"
fi

# the retry with the same request key gets the outcome, and a second retry gets the same one
exit_code="$(run_client --request-key "${request_key}" transfer "${alice}" "${carol}" 20000)"
first_entry="$(sed -n -E 's/^entry id: ([0-9]+)$/\1/p' "${WORK_DIRECTORY}/out.txt")"
if [[ "${exit_code}" == "0" && -n "${first_entry}" ]] && grep -q "^status: ACCEPTED$" "${WORK_DIRECTORY}/out.txt"; then
    report "outcome of the resumed saga" "pass"
else
    report "outcome of the resumed saga" "fail"
fi
exit_code="$(run_client --request-key "${request_key}" transfer "${alice}" "${carol}" 20000)"
second_entry="$(sed -n -E 's/^entry id: ([0-9]+)$/\1/p' "${WORK_DIRECTORY}/out.txt")"
if [[ "${exit_code}" == "0" && "${second_entry}" == "${first_entry}" ]]; then
    report "outcome delivered once" "pass"
else
    report "outcome delivered once" "fail"
fi
run_client balance "${alice}" > /dev/null
alice_final="$(grep -c "^balance: 500.00 EUR$" "${WORK_DIRECTORY}/out.txt" || true)"
run_client balance "${carol}" > /dev/null
carol_final="$(grep -c "^balance: 550.00 EUR$" "${WORK_DIRECTORY}/out.txt" || true)"
if [[ "${alice_final}" == "1" && "${carol_final}" == "1" ]]; then
    report "balances after the resumed transfer" "pass"
else
    report "balances after the resumed transfer" "fail"
fi

# the programs end by their signal, so the databases and the saga log are closed for the check
kill -TERM "${shard_pid_0}" "${shard_pid_1}" "${clearing_pid}" 2>/dev/null || true
wait "${shard_pid_0}" "${shard_pid_1}" "${clearing_pid}" 2>/dev/null || true

# the invariants of both databases and the saga log
exit_code=0
timeout "${TIMEOUT_SECONDS}" "${ADMIN}" check \
    --database "${WORK_DIRECTORY}/shard-0.db,${WORK_DIRECTORY}/shard-1.db" \
    --journal "${WORK_DIRECTORY}/saga.journal" \
    > "${WORK_DIRECTORY}/check.txt" 2> "${WORK_DIRECTORY}/check-err.txt" || exit_code=$?
if [[ "${exit_code}" == "0" ]] \
   && grep -q "^invariant,ledger,money conserved,ok," "${WORK_DIRECTORY}/check.txt" \
   && grep -q "^invariant,ledger,no transfer applied twice,ok," "${WORK_DIRECTORY}/check.txt" \
   && grep -q "^invariant,ledger,audit chain valid,ok," "${WORK_DIRECTORY}/check.txt" \
   && grep -q "^invariant,ledger,no saga left open,ok," "${WORK_DIRECTORY}/check.txt"; then
    report "invariants of the ledger" "pass"
else
    report "invariants of the ledger" "fail"
    cat "${WORK_DIRECTORY}/check.txt" >&2
fi

# summary and exit code
echo "${passed_count} passed, ${failed_count} failed"
if [[ "${failed_count}" -gt 0 ]]; then
    exit 1
fi
