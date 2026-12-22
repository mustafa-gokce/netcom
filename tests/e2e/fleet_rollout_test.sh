#!/bin/bash

#
# fleet_rollout_test.sh
#
# End-to-end test of the firmware rollout of the fleet case study with real processes on 127.0.0.1.
#
# The script builds nothing, the build directory must hold the netcom_fleet programs.
# It writes a 4 MB test image (build/firmware-2.1.bin), runs the devices, the proxy and netcom_fleet_admin rollout
# with two waves through the flaky profile of tools/hostile_relay.py, and checks: every device updated or reported
# failed, the hash verified on every updated device, and a halted wave when the failure limit is forced.
# The forced halt is a second rollout through the slow profile with a short wave timeout, its devices go silent.
# It enrols and revokes a device with netcom_fleet_admin first, the allow-list must follow.
# Then the enrolled device in C publishes through a proxy with keys to an alerter whose rules fire on every sensor.
# Every check prints one line "invariant,fleet,NAME,ok|FAILED,DETAIL", the same lines as the .ps1 twin.
# Every case runs before the exit code is set, 0 means that every check passed.
#
# Every program binds its control endpoint on tcp://127.0.0.1:* and the script reads it from the "Started ControlServer
# on <endpoint>" line. The rollout ROUTER and the proxy have several data endpoints, so the script picks free ports.
#
# usage: tests/e2e/fleet_rollout_test.sh [build directory] [--devices N] [--seed N]
#

set -euo pipefail

# settings with overridable defaults
SOURCE_DIRECTORY="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
readonly SOURCE_DIRECTORY
BUILD_DIRECTORY="${BUILD_DIRECTORY:-${SOURCE_DIRECTORY}/build}"
readonly TIMEOUT_SECONDS="${TIMEOUT_SECONDS:-300}"
DEVICE_COUNT="20"
SEED="1"

# print the usage text
print_usage() {
    echo "usage: tests/e2e/fleet_rollout_test.sh [build directory] [--devices N] [--seed N]"
    echo "  build directory  CMake build directory with the netcom_fleet programs (default ${BUILD_DIRECTORY})"
    echo "  --devices N      simulated devices of the rollout, at least 2 (default ${DEVICE_COUNT})"
    echo "  --seed N         seed of the image, the devices and the relay (default ${SEED})"
    echo "  TIMEOUT_SECONDS  stops the whole run after that time (default ${TIMEOUT_SECONDS})"
}

# read the arguments
while [[ $# -gt 0 ]]; do
    case "$1" in
        --help) print_usage; exit 0 ;;
        --devices) DEVICE_COUNT="${2:?--devices needs a number}"; shift 2 ;;
        --seed) SEED="${2:?--seed needs a number}"; shift 2 ;;
        -*) echo "unexpected argument: $1" >&2; print_usage >&2; exit 64 ;;
        *) BUILD_DIRECTORY="$1"; shift ;;
    esac
done
readonly DEVICE_COUNT SEED

# the numbers are whole numbers, two waves need a device in each
if [[ ! "${DEVICE_COUNT}" =~ ^[0-9]+$ || ! "${SEED}" =~ ^[0-9]+$ || "${DEVICE_COUNT}" -lt 2 ]]; then
    echo "the device count is a whole number of at least 2 and the seed a whole number" >&2
    print_usage >&2
    exit 64
fi

BUILD_DIRECTORY="$(cd "${BUILD_DIRECTORY}" && pwd)"
readonly BUILD_DIRECTORY
readonly DEVICES="${BUILD_DIRECTORY}/netcom_fleet_devices"
readonly PROXY="${BUILD_DIRECTORY}/netcom_fleet_proxy"
readonly ADMIN="${BUILD_DIRECTORY}/netcom_fleet_admin"
readonly ALERTER="${BUILD_DIRECTORY}/netcom_fleet_alerter"
readonly CDEVICE="${BUILD_DIRECTORY}/netcom_fleet_cdevice"
readonly CLI="${BUILD_DIRECTORY}/netcom_cli"
readonly RELAY="${SOURCE_DIRECTORY}/tools/hostile_relay.py"
for program in "${DEVICES}" "${PROXY}" "${ADMIN}" "${ALERTER}" "${CDEVICE}" "${CLI}"; do
    if [[ ! -x "${program}" ]]; then
        echo "${program} is not built" >&2
        exit 1
    fi
done
WORK_DIRECTORY="$(mktemp -d)"
readonly WORK_DIRECTORY
readonly IMAGE="${BUILD_DIRECTORY}/firmware-2.1.bin"
readonly IMAGE_SIZE=$((4 * 1024 * 1024))
readonly PLAN="canary:site1,waves:site2..site2"
readonly SITE_COUNT=2
readonly HALT_WAVE_TIMEOUT_SECONDS=15
readonly CDEVICE_SAMPLE_COUNT=20
readonly CDEVICE_SENSOR_COUNT=4
readonly LOOPBACK="127.0.0.1"
readonly WAVE_PATTERN='^(canary|wave [0-9]+): devices ([0-9]+), updated ([0-9]+), resumed ([0-9]+), failed ([0-9]+), bytes ([0-9]+), time ([0-9.]+) s(, timed out)?(, halted)?$'
failed_count=0

# stop the programs that are still running and remove the work directory on exit
# shellcheck disable=SC2317,SC2329
clean_up() {
    local job
    for job in $(jobs -p); do
        kill "${job}" 2>/dev/null || true
    done
    wait 2>/dev/null || true
    rm -rf "${WORK_DIRECTORY}"
}
trap clean_up EXIT

# the whole run must end in time, a watchdog stops the script and its programs
( sleep "${TIMEOUT_SECONDS}" > /dev/null 2>&1; echo "fleet_rollout_test: timeout after ${TIMEOUT_SECONDS} s" >&2; kill -TERM $$ ) &
watchdog_job=$!
readonly watchdog_job

# report an invariant as the line that the twin prints too
invariant() {
    local name="$1"
    local passed="$2"
    local detail="$3"
    if [[ "${passed}" == "yes" ]]; then
        echo "invariant,fleet,${name},ok,${detail}"
    else
        echo "invariant,fleet,${name},FAILED,${detail}"
        failed_count=$((failed_count + 1))
    fi
}

# get a free port, the port is free when the script asks and the program binds it right after
pick_port() {
    python3 -c 'import socket; s = socket.socket(); s.bind(("127.0.0.1", 0)); print(s.getsockname()[1]); s.close()'
}

# start a program in the background with its output in files of the work directory, expose its pid in LAST_PID
start_program() {
    local name="$1"
    shift
    "$@" > "${WORK_DIRECTORY}/${name}.out" 2> "${WORK_DIRECTORY}/${name}.err" &
    LAST_PID=$!
}

# wait until the output of a program holds a line that matches the pattern, then print the matching line
wait_for_line() {
    local name="$1"
    local pattern="$2"
    for _ in $(seq 1 200); do
        if grep -E -q "${pattern}" "${WORK_DIRECTORY}/${name}.out" 2>/dev/null; then
            grep -E -m 1 "${pattern}" "${WORK_DIRECTORY}/${name}.out"
            return 0
        fi
        sleep 0.1
    done
    return 1
}

# get the endpoint of the Started line of a class in the output of a program
started_endpoint() {
    wait_for_line "$1" "^Started $2 on tcp://127\\.0\\.0\\.1:[0-9]+\$" | sed -E 's/^Started [A-Za-z]+ on //'
}

# stop a program through its control endpoint and wait for it
stop_program() {
    local endpoint="$1"
    local pid="$2"
    timeout 10 "${CLI}" control "${endpoint}" stop > /dev/null 2>&1 || kill "${pid}" 2>/dev/null || true
    wait "${pid}" 2>/dev/null || true
}

# get the sum of a field of the wave lines of a run, the fields are 2 devices, 3 updated, 4 resumed, 5 failed, 6 bytes
wave_sum() {
    local name="$1"
    local field="$2"
    local sum=0
    local line
    while IFS= read -r line; do
        if [[ "${line}" =~ ${WAVE_PATTERN} ]]; then
            sum=$((sum + BASH_REMATCH[field]))
        fi
    done < "${WORK_DIRECTORY}/${name}-admin.out"
    echo "${sum}"
}

# get the wave lines of a run
wave_lines() {
    grep -E "${WAVE_PATTERN}" "${WORK_DIRECTORY}/$1-admin.out" || true
}

# run a rollout: admin, relay on the rollout path and fresh devices, expose the exit code of the admin in LAST_EXIT
run_rollout() {
    local name="$1"
    local relay_profile="$2"
    local rollout_id="$3"
    local version="$4"
    local halt_at="$5"
    local wave_timeout="$6"
    local rollout_port
    local command_port
    local admin_pid
    local relay_pid
    local devices_pid
    local relay_endpoint
    local devices_control
    rollout_port="$(pick_port)"
    command_port="$(pick_port)"
    LAST_EXIT=1

    # the admin binds the ROUTER and announces through the proxy
    start_program "${name}-admin" "${ADMIN}" rollout --image "${IMAGE}" --firmware "${version}" --plan "${PLAN}" \
        --halt-at "${halt_at}" --rollout-id "${rollout_id}" --rollout "tcp://${LOOPBACK}:${rollout_port}" \
        --announce "tcp://${LOOPBACK}:${proxy_ingest}" --wave-timeout "${wave_timeout}" --control "tcp://${LOOPBACK}:*"
    admin_pid=${LAST_PID}
    started_endpoint "${name}-admin" RolloutServer > /dev/null || { echo "the ${name} admin did not start" >&2; return 1; }

    # the devices fetch through the hostile relay, the samples and the announcements take the proxy
    start_program "${name}-relay" python3 -u "${RELAY}" --target "${LOOPBACK}:${rollout_port}" \
        --listen "${LOOPBACK}:0" --profile "${relay_profile}" --seed "${SEED}" --log "${WORK_DIRECTORY}/${name}-relay.log"
    relay_pid=${LAST_PID}
    relay_endpoint="$(started_endpoint "${name}-relay" HostileRelay)" || { echo "the ${name} relay did not start" >&2; return 1; }
    start_program "${name}-devices" "${DEVICES}" --devices "${DEVICE_COUNT}" --sensors 1 --sites "${SITE_COUNT}" \
        --rate 1 --seed "${SEED}" --dropout-chance 0 --firmware 1.0.0 --live "tcp://${LOOPBACK}:${proxy_ingest}" \
        --bind "" --durable "" --presence "" --command "tcp://${LOOPBACK}:${command_port}" --rollout "${relay_endpoint}" \
        --announce "tcp://${LOOPBACK}:${proxy_public}" --control "tcp://${LOOPBACK}:*"
    devices_pid=${LAST_PID}
    devices_control="$(started_endpoint "${name}-devices" ControlServer)" || { echo "the ${name} devices did not start" >&2; return 1; }

    # the admin ends the rollout on its own, complete or halted
    LAST_EXIT=0
    wait "${admin_pid}" || LAST_EXIT=$?
    stop_program "${devices_control}" "${devices_pid}"
    kill "${relay_pid}" 2>/dev/null || true
    wait "${relay_pid}" 2>/dev/null || true
}

# the image of the rollout, the same bytes for a seed, and its hash as the devices compute it
python3 -c 'import random, sys; size = int(sys.argv[2]); open(sys.argv[3], "wb").write(random.Random(int(sys.argv[1])).getrandbits(8 * size).to_bytes(size, "little"))' \
    "${SEED}" "${IMAGE_SIZE}" "${IMAGE}"
image_hash="$(python3 -c 'import hashlib, sys; print(hashlib.blake2b(open(sys.argv[1], "rb").read(), digest_size=32).hexdigest())' "${IMAGE}")"

# enrol a device, its line holds its public key and the record never holds its secret key, then revoke it
key_directory="${WORK_DIRECTORY}/keys"
allow_list="${key_directory}/allow-list.txt"
mkdir -p "${key_directory}"
keygen_exit=0
"${CLI}" keygen --directory "${key_directory}" --name fleet-proxy > /dev/null 2>&1 || keygen_exit=$?
enrol_exit=0
"${ADMIN}" enrol site1.dev0042 --keys "${key_directory}" --allow-list "${allow_list}" \
    > "${WORK_DIRECTORY}/enrol.out" 2> "${WORK_DIRECTORY}/enrol.err" || enrol_exit=$?
device_public_key="$(sed -n 1p "${key_directory}/site1_dev0042.key" 2>/dev/null)" || true
device_secret_key="$(sed -n 2p "${key_directory}/site1_dev0042.key_secret" 2>/dev/null)" || true
enrolled="no"
if [[ -n "${device_public_key}" ]] && grep -q -x -F "device site1.dev0042 ${device_public_key}" "${allow_list}"; then
    enrolled="yes"
fi
secret_printed="yes"
if [[ -n "${device_secret_key}" ]] && ! grep -q -F "${device_secret_key}" "${WORK_DIRECTORY}/enrol.out"; then
    secret_printed="no"
fi
revoke_exit=0
"${ADMIN}" revoke site1.dev0042 --keys "${key_directory}" --allow-list "${allow_list}" > /dev/null 2>&1 || revoke_exit=$?
revoked="no"
if ! grep -q "site1.dev0042" "${allow_list}"; then
    revoked="yes"
fi
second_revoke_exit=0
"${ADMIN}" revoke site1.dev0042 --keys "${key_directory}" --allow-list "${allow_list}" > /dev/null 2>&1 || second_revoke_exit=$?

# the device in C with its enrolled key, a proxy with keys and an alerter whose limits every value is above
"${CLI}" keygen --directory "${key_directory}" --name alerter > /dev/null
echo "consumer alerter alerter $(sed -n 1p "${key_directory}/alerter.key") \"\"" >> "${allow_list}"
"${ADMIN}" enrol site9.dev0001 --keys "${key_directory}" --allow-list "${allow_list}" > /dev/null
printf 'threshold site9 %s above -20 -10\n' temp hum pres volt > "${WORK_DIRECTORY}/cdevice-rules.txt"
secure_ingest="$(pick_port)"
secure_alerter="$(pick_port)"
start_program secure-proxy "${PROXY}" --mode metrics --ingest "tcp://${LOOPBACK}:${secure_ingest}" \
    --public "tcp://${LOOPBACK}:*" --alerter "tcp://${LOOPBACK}:${secure_alerter}" --capture "" --durable-input "" \
    --durable-output "" --keys "${key_directory}" --allow-list "${allow_list}" --control "tcp://${LOOPBACK}:*"
secure_proxy_pid=${LAST_PID}
secure_proxy_control="$(started_endpoint secure-proxy ControlServer)" || { echo "the secured proxy did not start" >&2; exit 1; }
start_program cdevice-alerter "${ALERTER}" --rules "${WORK_DIRECTORY}/cdevice-rules.txt" \
    --feed "tcp://${LOOPBACK}:${secure_alerter}" --keys "${key_directory}" --control "tcp://${LOOPBACK}:*"
alerter_pid=${LAST_PID}
alerter_control="$(started_endpoint cdevice-alerter ControlServer)" || { echo "the alerter did not start" >&2; exit 1; }
cdevice_exit=0
timeout 60 "${CDEVICE}" --name site9.dev0001 --live "tcp://${LOOPBACK}:${secure_ingest}" --keys "${key_directory}" \
    --rate 10 --count "${CDEVICE_SAMPLE_COUNT}" > "${WORK_DIRECTORY}/cdevice.out" 2> "${WORK_DIRECTORY}/cdevice.err" || cdevice_exit=$?
wrong_name_exit=0
"${CDEVICE}" --name c-device-1 > /dev/null 2>&1 || wrong_name_exit=$?
sleep 0.5
stop_program "${alerter_control}" "${alerter_pid}"
stop_program "${secure_proxy_control}" "${secure_proxy_pid}"
cdevice_summary="$(grep '^summary ' "${WORK_DIRECTORY}/cdevice.out")" || true
cdevice_topics="$(sed -n -E 's/^ALERT (site9\.dev0001\.(temp|hum|pres|volt)) .*$/\1/p' "${WORK_DIRECTORY}/cdevice-alerter.out" | sort -u | wc -l | tr -d ' ')"
cdevice_gaps="$(sed -n -E 's/^gaps: ([0-9]+)$/\1/p' "${WORK_DIRECTORY}/cdevice-alerter.out")" || true

# the proxy carries the samples of the devices and the announcements of the rollouts
proxy_ingest="$(pick_port)"
proxy_public="$(pick_port)"
start_program proxy "${PROXY}" --mode metrics --ingest "tcp://${LOOPBACK}:${proxy_ingest}" \
    --public "tcp://${LOOPBACK}:${proxy_public}" --alerter "" --capture "" --durable-input "" --durable-output "" \
    --control "tcp://${LOOPBACK}:*"
proxy_pid=${LAST_PID}
proxy_control="$(started_endpoint proxy ControlServer)" || { echo "the proxy did not start" >&2; exit 1; }

# the rollout through the flaky link may lose any number of devices, so it never halts
run_rollout flaky flaky 1 2.1.0 100% 600 || exit 1
flaky_exit="${LAST_EXIT}"

# the forced halt: the slow link starves the canary, its devices count as failed at the short wave timeout
run_rollout halt slow 2 2.1.0 5% "${HALT_WAVE_TIMEOUT_SECONDS}" || exit 1
halt_exit="${LAST_EXIT}"
stop_program "${proxy_control}" "${proxy_pid}"

# the numbers of the runs
manifest_hash="$(sed -n -E 's/^manifest: .* hash ([0-9A-Fa-f]+)$/\1/p' "${WORK_DIRECTORY}/flaky-admin.out" | head -n 1)" || true
manifest_size="$(sed -n -E 's/^manifest: .*, ([0-9]+) bytes, .*$/\1/p' "${WORK_DIRECTORY}/flaky-admin.out" | head -n 1)" || true
flaky_waves="$(wave_lines flaky | wc -l | tr -d ' ')"
flaky_devices="$(wave_sum flaky 2)"
flaky_updated="$(wave_sum flaky 3)"
flaky_resumed="$(wave_sum flaky 4)"
flaky_failed="$(wave_sum flaky 5)"
flaky_bytes="$(wave_sum flaky 6)"
flaky_resets="$(grep -c '"event": "reset"' "${WORK_DIRECTORY}/flaky-relay.log" 2>/dev/null)" || true
halt_waves="$(wave_lines halt | wc -l | tr -d ' ')"
halt_line="$(wave_lines halt | head -n 1)"
canary_devices=$(((DEVICE_COUNT + SITE_COUNT - 1) / SITE_COUNT))

# the invariant lines, the same as the twin prints
passed="no"
if [[ "${keygen_exit}" == "0" && "${enrol_exit}" == "0" && "${enrolled}" == "yes" && "${secret_printed}" == "no" \
      && "${revoke_exit}" == "0" && "${revoked}" == "yes" && "${second_revoke_exit}" == "1" ]]; then
    passed="yes"
fi
invariant "enrol and revoke" "${passed}" "enrol_exit=${enrol_exit} enrolled=${enrolled} secret_printed=${secret_printed} revoke_exit=${revoke_exit} revoked=${revoked} second_revoke_exit=${second_revoke_exit}"

passed="no"
if [[ "${cdevice_exit}" == "0" && "${cdevice_topics}" == "${CDEVICE_SENSOR_COUNT}" && "${cdevice_gaps}" == "0" && "${wrong_name_exit}" == "64" \
      && "${cdevice_summary}" == "summary device=site9.dev0001 sent=$((CDEVICE_SAMPLE_COUNT * CDEVICE_SENSOR_COUNT)) refused=0" ]]; then
    passed="yes"
fi
invariant "device in C with keys" "${passed}" "exit=${cdevice_exit} topics=${cdevice_topics} gaps=${cdevice_gaps} wrong_name_exit=${wrong_name_exit} ${cdevice_summary}"

passed="no"
if [[ "${flaky_exit}" == "0" && "${flaky_waves}" == "2" ]] && grep -q -x "rollout complete" "${WORK_DIRECTORY}/flaky-admin.out"; then
    passed="yes"
fi
invariant "rollout completed both waves" "${passed}" "exit=${flaky_exit} waves=${flaky_waves}"

passed="no"
if [[ "${flaky_devices}" == "${DEVICE_COUNT}" && "$((flaky_updated + flaky_failed))" == "${DEVICE_COUNT}" ]]; then
    passed="yes"
fi
invariant "every device updated or failed" "${passed}" "devices=${flaky_devices} updated=${flaky_updated} failed=${flaky_failed} resumed=${flaky_resumed}"

passed="no"
if [[ "${manifest_hash,,}" == "${image_hash}" && "${manifest_size}" == "${IMAGE_SIZE}" && "${flaky_updated}" -gt 0 \
      && "${flaky_bytes}" -ge "$((flaky_updated * IMAGE_SIZE))" ]]; then
    passed="yes"
fi
invariant "hash verified" "${passed}" "size=${manifest_size} hash_matches=$([[ "${manifest_hash,,}" == "${image_hash}" ]] && echo yes || echo no) updated=${flaky_updated} bytes=${flaky_bytes}"

passed="no"
if [[ "${flaky_resets}" -gt 0 ]]; then
    passed="yes"
fi
invariant "flaky link reset" "${passed}" "resets=${flaky_resets}"

passed="no"
if [[ "${halt_exit}" == "1" && "${halt_waves}" == "1" && "${halt_line}" == canary:*", timed out, halted" ]] \
      && grep -q -x "halted at canary" "${WORK_DIRECTORY}/halt-admin.out" \
      && [[ "$(wave_sum halt 2)" -le "${canary_devices}" && "$(wave_sum halt 5)" -gt 0 ]]; then
    passed="yes"
fi
invariant "forced halt" "${passed}" "exit=${halt_exit} waves=${halt_waves} failed=$(wave_sum halt 5)"

# the watchdog is not needed any more
kill "${watchdog_job}" 2>/dev/null || true
if [[ "${failed_count}" -gt 0 ]]; then
    echo "${failed_count} invariants failed" >&2
    exit 1
fi
exit 0
