#!/bin/bash

#
# ledger_curve_test.sh
#
# End-to-end test of CURVE, ZAP, the allow-list and the key rotation of the ledger (L064).
#
# netcom_ledger_admin keygen writes the server keys and the session key, add-client-key allows alice.
# The script checks that alice is accepted and that a wrong key and no key are refused, each refusal counted by
# the ZapHandler in the STATISTICS answer of the control endpoint; a revoked key is refused after the restart.
# A rotation runs a second server with --key-name server-next while the clients move with --server-key.
# add-user stores a password hash, login prints the session and its expiry, a request without it is refused.
# Every program binds tcp://127.0.0.1:* and the script reads the bound endpoint from its "Started" line.
# Every case runs before the exit code is set, 0 means that every case passed.
#
# usage: tests/e2e/ledger_curve_test.sh [build directory]
#

set -euo pipefail

# settings with overridable defaults
SOURCE_DIRECTORY="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
readonly SOURCE_DIRECTORY
BUILD_DIRECTORY="${BUILD_DIRECTORY:-${SOURCE_DIRECTORY}/build}"
readonly TIMEOUT_SECONDS="${TIMEOUT_SECONDS:-120}"

# print the usage text
print_usage() {
    echo "usage: tests/e2e/ledger_curve_test.sh [build directory]"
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
readonly OPENING_AMOUNT=100000
readonly STOP_WAIT_SECONDS=10
readonly PASSWORD="a long password of the test"
for program in "${SERVER}" "${CLIENT}" "${ADMIN}" "${CLI}"; do
    if [[ ! -x "${program}" ]]; then
        echo "${program} is not built" >&2
        exit 1
    fi
done
WORK_DIRECTORY="$(mktemp -d)"
readonly WORK_DIRECTORY
readonly KEYS="${WORK_DIRECTORY}/keys"
readonly DATABASE="${WORK_DIRECTORY}/ledger.db"
mkdir -p "${KEYS}"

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

# run the admin to its end, keep its output in a file and print its exit code
run_admin() {
    local exit_code=0
    timeout "${TIMEOUT_SECONDS}" "${ADMIN}" "$@" > "${WORK_DIRECTORY}/admin.txt" 2> "${WORK_DIRECTORY}/admin.err" || exit_code=$?
    echo "${exit_code}"
}

# run the client as a key name against a server, keep its output in a file and print its exit code
# arguments: key name, name of the public key of the server, endpoint, output file, then the command
run_client() {
    local key_name="$1"
    local server_key="$2"
    local endpoint="$3"
    local output="$4"
    shift 4
    local exit_code=0
    timeout "${TIMEOUT_SECONDS}" "${CLIENT}" --keys "${KEYS}" --name "${key_name}" --server-key "${server_key}" \
        --server "${endpoint}" --password-file "${WORK_DIRECTORY}/password.txt" "$@" > "${output}" 2> "${output}.err" || exit_code=$?
    echo "${exit_code}"
}

# get the value of a counter of the STATISTICS answer of a control endpoint
get_statistic() {
    local control="$1"
    local name="$2"
    timeout "${TIMEOUT_SECONDS}" "${CLI}" control "${control}" statistics 2> /dev/null | awk -v name="${name}" '$1 == name { print $2 }'
}

# start a secured server on the shared database, the endpoints go to SERVER_ENDPOINT and SERVER_CONTROL
start_server() {
    local name="$1"
    local key_name="$2"
    "${SERVER}" --keys "${KEYS}" --key-name "${key_name}" --database "${DATABASE}" --endpoint "tcp://127.0.0.1:*" \
        --audit-endpoint none --control "tcp://127.0.0.1:*" --workers 1 > "${WORK_DIRECTORY}/${name}.txt" 2> "${WORK_DIRECTORY}/${name}.err" &
    SERVER_PID=$!
    local started_line
    if started_line="$(wait_for_line "${WORK_DIRECTORY}/${name}.txt" '^Started LedgerServer on tcp://127\.0\.0\.1:[0-9]+$')"; then
        SERVER_ENDPOINT="$(echo "${started_line}" | get_endpoint)"
        SERVER_CONTROL="$(grep -E -m 1 '^Started ControlServer on ' "${WORK_DIRECTORY}/${name}.txt" | get_endpoint)"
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

# stop a server with the termination signal, then by force after a bounded wait
stop_server() {
    kill -TERM "$1" 2>/dev/null || true
    for _ in $(seq 1 $((STOP_WAIT_SECONDS * 10))); do
        if ! get_running "$1"; then
            break
        fi
        sleep 0.1
    done
    kill -KILL "$1" 2>/dev/null || true
    wait "$1" 2>/dev/null || true
}

# keys: the server and its successor, the allowed client alice and the stranger mallory
keys_ok="pass"
for key_name in server server-next alice mallory; do
    if [[ "$(run_admin keygen --directory "${KEYS}" --name "${key_name}")" != "0" ]]; then
        keys_ok="fail"
    fi
done
if [[ -f "${KEYS}/session.secret" && -f "${KEYS}/server.key_secret" ]]; then
    report "keygen wrote the key pairs and the session key" "${keys_ok}"
else
    report "keygen wrote the key pairs and the session key" "fail"
fi
exit_code="$(run_admin keygen --directory "${KEYS}" --name alice)"
if [[ "${exit_code}" == "1" ]]; then
    report "keygen does not overwrite a key pair" "pass"
else
    report "keygen does not overwrite a key pair" "fail"
fi

# the allow-list holds alice only, a file that is no key is refused
exit_code="$(run_admin add-client-key --directory "${KEYS}" --role client alice "${KEYS}/alice.key")"
echo "this is not a key" > "${WORK_DIRECTORY}/garbage.key"
garbage_exit_code="$(run_admin add-client-key --directory "${KEYS}" --role client garbage "${WORK_DIRECTORY}/garbage.key")"
if [[ "${exit_code}" == "0" && "${garbage_exit_code}" == "1" ]] && grep -q "^client alice$" "${KEYS}/ledger.access" \
   && ! grep -q "garbage" "${KEYS}/ledger.access"; then
    report "add-client-key allows alice and refuses a file without a key" "pass"
else
    report "add-client-key allows alice and refuses a file without a key" "fail"
fi

# add-user reads the password from a file and never prints it
echo "${PASSWORD}" > "${WORK_DIRECTORY}/password.txt"
exit_code="$(run_admin add-user --database "${DATABASE}" --password-file "${WORK_DIRECTORY}/password.txt" alice)"
if [[ "${exit_code}" == "0" ]] && grep -q "^user stored: alice$" "${WORK_DIRECTORY}/admin.txt" \
   && ! grep -q -F "${PASSWORD}" "${WORK_DIRECTORY}/admin.txt" "${WORK_DIRECTORY}/admin.err"; then
    report "add-user stores alice and prints no password" "pass"
else
    report "add-user stores alice and prints no password" "fail"
fi

# the secured server of the shard
SERVER_PID=0
SERVER_ENDPOINT=""
SERVER_CONTROL=""
if ! start_server "server-one" "server"; then
    echo "the server did not start" >&2
    cat "${WORK_DIRECTORY}/server-one.err" >&2 || true
    exit 1
fi
first_pid="${SERVER_PID}"
first_endpoint="${SERVER_ENDPOINT}"
first_control="${SERVER_CONTROL}"

# the right key and the session of a login are accepted
exit_code="$(run_client alice server "${first_endpoint}" "${WORK_DIRECTORY}/login.txt" login alice)"
if [[ "${exit_code}" == "0" ]] && grep -q "^status: ACCEPTED$" "${WORK_DIRECTORY}/login.txt" \
   && grep -q -E "^expires: [0-9]+$" "${WORK_DIRECTORY}/login.txt" && [[ -f "${KEYS}/alice.session" ]]; then
    report "login with the right key and password prints the session and its expiry" "pass"
else
    report "login with the right key and password prints the session and its expiry" "fail"
fi
exit_code="$(run_client alice server "${first_endpoint}" "${WORK_DIRECTORY}/open.txt" open alice "${OPENING_AMOUNT}")"
allowed_count="$(get_statistic "${first_control}" zap_allowed)"
if [[ "${exit_code}" == "0" ]] && grep -q "^status: ACCEPTED$" "${WORK_DIRECTORY}/open.txt" && [[ "${allowed_count:-0}" -ge 1 ]]; then
    report "the right key is accepted and counted as allowed" "pass"
else
    report "the right key is accepted and counted as allowed" "fail"
fi

# a wrong password gets no session
echo "another password of the test" > "${WORK_DIRECTORY}/wrong-password.txt"
exit_code=0
timeout "${TIMEOUT_SECONDS}" "${CLIENT}" --keys "${KEYS}" --name alice --server-key server --server "${first_endpoint}" \
    --session "${WORK_DIRECTORY}/wrong.session" --password-file "${WORK_DIRECTORY}/wrong-password.txt" login alice \
    > "${WORK_DIRECTORY}/wrong-login.txt" 2> /dev/null || exit_code=$?
if [[ "${exit_code}" != "0" ]] && ! grep -q "^status: ACCEPTED$" "${WORK_DIRECTORY}/wrong-login.txt" && [[ ! -f "${WORK_DIRECTORY}/wrong.session" ]]; then
    report "login with a wrong password is refused and keeps no session" "pass"
else
    report "login with a wrong password is refused and keeps no session" "fail"
fi

# the right key without a session is refused by the server
exit_code=0
timeout "${TIMEOUT_SECONDS}" "${CLIENT}" --keys "${KEYS}" --name alice --server-key server --server "${first_endpoint}" \
    --session "${WORK_DIRECTORY}/no-such.session" balance alice > "${WORK_DIRECTORY}/no-session.txt" 2> /dev/null || exit_code=$?
if [[ "${exit_code}" != "0" ]] && grep -q "^status: NOT_AUTHENTICATED$" "${WORK_DIRECTORY}/no-session.txt"; then
    report "a request without a session is refused" "pass"
else
    report "a request without a session is refused" "fail"
fi

# a key that is not on the allow-list is refused and counted as denied
denied_before="$(get_statistic "${first_control}" zap_denied)"
exit_code="$(run_client mallory server "${first_endpoint}" "${WORK_DIRECTORY}/mallory.txt" balance alice)"
denied_after="$(get_statistic "${first_control}" zap_denied)"
if [[ "${exit_code}" != "0" ]] && ! grep -q "^status: ACCEPTED$" "${WORK_DIRECTORY}/mallory.txt" \
   && [[ "${denied_after:-0}" -gt "${denied_before:-0}" ]]; then
    report "a wrong key is refused and counted as denied (${denied_before} to ${denied_after})" "pass"
else
    report "a wrong key is refused and counted as denied (${denied_before} to ${denied_after})" "fail"
fi

# a client without CURVE never passes the handshake, so ZAP is not asked for it and the allowed counter stays
allowed_before="$(get_statistic "${first_control}" zap_allowed)"
exit_code=0
timeout "${TIMEOUT_SECONDS}" "${CLIENT}" --insecure --server "${first_endpoint}" balance alice > "${WORK_DIRECTORY}/no-key.txt" 2> /dev/null || exit_code=$?
allowed_after="$(get_statistic "${first_control}" zap_allowed)"
if [[ "${exit_code}" != "0" ]] && ! grep -q "^status: ACCEPTED$" "${WORK_DIRECTORY}/no-key.txt" \
   && [[ "${allowed_after:-0}" == "${allowed_before:-0}" ]]; then
    report "a client without a key is refused and nothing is allowed" "pass"
else
    report "a client without a key is refused and nothing is allowed" "fail"
fi

# the allowed client is not disturbed by the refusals
exit_code="$(run_client alice server "${first_endpoint}" "${WORK_DIRECTORY}/balance.txt" balance alice)"
if [[ "${exit_code}" == "0" ]] && grep -q "^balance: 1000.00 EUR$" "${WORK_DIRECTORY}/balance.txt"; then
    report "the allowed key still works after the refusals" "pass"
else
    report "the allowed key still works after the refusals" "fail"
fi

# a revoked key works until the server restarts
exit_code="$(run_admin revoke --directory "${KEYS}" alice)"
if [[ "${exit_code}" == "0" ]] && ! grep -q "alice" "${KEYS}/ledger.access"; then
    report "revoke removes alice from the allow-list" "pass"
else
    report "revoke removes alice from the allow-list" "fail"
fi
exit_code="$(run_client alice server "${first_endpoint}" "${WORK_DIRECTORY}/before-restart.txt" balance alice)"
if [[ "${exit_code}" == "0" ]] && grep -q "^status: ACCEPTED$" "${WORK_DIRECTORY}/before-restart.txt"; then
    report "a revoked key is still accepted until the restart" "pass"
else
    report "a revoked key is still accepted until the restart" "fail"
fi
stop_server "${first_pid}"
if ! start_server "server-two" "server"; then
    echo "the restarted server did not start" >&2
    exit 1
fi
second_pid="${SERVER_PID}"
exit_code="$(run_client alice server "${SERVER_ENDPOINT}" "${WORK_DIRECTORY}/after-restart.txt" balance alice)"
denied_count="$(get_statistic "${SERVER_CONTROL}" zap_denied)"
if [[ "${exit_code}" != "0" ]] && ! grep -q "^status: ACCEPTED$" "${WORK_DIRECTORY}/after-restart.txt" && [[ "${denied_count:-0}" -ge 1 ]]; then
    report "a revoked key is refused after the restart" "pass"
else
    report "a revoked key is refused after the restart" "fail"
fi
stop_server "${second_pid}"

# key rotation: alice is allowed again, the old and the new server run on the same database
exit_code="$(run_admin add-client-key --directory "${KEYS}" --role client alice "${KEYS}/alice.key")"
if ! start_server "server-old" "server"; then
    echo "the old server did not start" >&2
    exit 1
fi
old_pid="${SERVER_PID}"
old_endpoint="${SERVER_ENDPOINT}"
if ! start_server "server-new" "server-next"; then
    echo "the new server did not start" >&2
    exit 1
fi
new_pid="${SERVER_PID}"
new_endpoint="${SERVER_ENDPOINT}"
exit_code="$(run_client alice server "${old_endpoint}" "${WORK_DIRECTORY}/old-old.txt" balance alice)"
if [[ "${exit_code}" == "0" ]] && grep -q "^status: ACCEPTED$" "${WORK_DIRECTORY}/old-old.txt"; then
    report "rotation: the old server answers a client that trusts the old key" "pass"
else
    report "rotation: the old server answers a client that trusts the old key" "fail"
fi
exit_code="$(run_client alice server-next "${new_endpoint}" "${WORK_DIRECTORY}/new-new.txt" balance alice)"
if [[ "${exit_code}" == "0" ]] && grep -q "^status: ACCEPTED$" "${WORK_DIRECTORY}/new-new.txt" \
   && grep -q "^balance: 1000.00 EUR$" "${WORK_DIRECTORY}/new-new.txt"; then
    report "rotation: the new server answers a client with --server-key server-next" "pass"
else
    report "rotation: the new server answers a client with --server-key server-next" "fail"
fi
exit_code="$(run_client alice server "${new_endpoint}" "${WORK_DIRECTORY}/old-new.txt" balance alice)"
if [[ "${exit_code}" != "0" ]] && ! grep -q "^status: ACCEPTED$" "${WORK_DIRECTORY}/old-new.txt"; then
    report "rotation: a client that still trusts the old key does not reach the new server" "pass"
else
    report "rotation: a client that still trusts the old key does not reach the new server" "fail"
fi
stop_server "${old_pid}"
exit_code="$(run_client alice server-next "${new_endpoint}" "${WORK_DIRECTORY}/after-rotation.txt" balance alice)"
if [[ "${exit_code}" == "0" ]] && grep -q "^status: ACCEPTED$" "${WORK_DIRECTORY}/after-rotation.txt"; then
    report "rotation: the new server alone serves the clients" "pass"
else
    report "rotation: the new server alone serves the clients" "fail"
fi
stop_server "${new_pid}"

# the database of the whole run holds its invariants
check_exit_code="$(run_admin check --database "${DATABASE}")"
grep -E "^invariant,ledger," "${WORK_DIRECTORY}/admin.txt" || true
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
