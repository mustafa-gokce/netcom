#!/bin/bash

#
# run_multicast_lab_test.sh
#
# Run the multicast examples and the multi-homed example of a build inside the lab and check what each case of the
# lectures claims.
#
# The script builds nothing. Each case runs an example with tools/multicast_lab.sh, so it never touches a real NIC:
#   udp   example 43 of a build with the draft API: a group without an interface and without a route is lost in
#         silence, the route delivers it, ZMQ_MULTICAST_LOOP 0 keeps the datagrams from the sending host on d0, and
#         netem drops datagrams that nothing repairs, and ZMQ_TOS leaves the ToS byte of a datagram at 0
#   pgm   example 45 of a PGM build: raw pgm aborts without CAP_NET_RAW and runs in the lab, pgm keeps the loop off
#         on d0, and the NAKs of epgm get every quote that netem drops repaired from the window (NCF and RDATA)
#   norm  example 46 of a NORM build: a unicast endpoint with both ends on one host aborts, so does a group without
#         an interface or a route; a loss run with and without autoparity measures what NACKs and parity repair, the
#         counts vary from run to run on one host, so the loss runs are measured lines and their invariant asks only
#         that the example ended without an abort
#   tcp   example 50 of every build: ZMQ_TOS marks the packets of the PUSH on lo and not those of the PULL, a client
#         pinned to d0 reaches the address of d0, and in a build with the draft API ZMQ_PRIORITY 7 aborts the process
#         without CAP_NET_ADMIN while the root of the namespace of the lab may set it
# A case of an example that the build does not hold prints a skip line with its reason, never a silent pass.
# Every case prints "invariant,multicast,NAME,ok|FAILED,DETAIL", a failed one the output of its example too, every
# count "measured,multicast,NAME,VALUE,UNIT" with the host, and --csv FILE writes one row per loss run: transport,
# loss percent, sent, received, host.
# The exit code is 1 when an invariant failed. Linux only, the lab needs unprivileged user namespaces and the modules
# dummy and sch_netem (docs/MULTICAST.md).
#
# usage: tools/run_multicast_lab_test.sh [build directory] [--build-dir DIR] [--loss PERCENT] [--csv FILE]
#                                        [--autoparity N]
#

set -euo pipefail

# settings with overridable defaults
SOURCE_DIRECTORY="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
readonly SOURCE_DIRECTORY
BUILD_DIRECTORY="${BUILD_DIRECTORY:-${SOURCE_DIRECTORY}/build-drafts}"
LOSS_PERCENT="10"
AUTOPARITY="2"
CSV_FILE=""
readonly LAB="${SOURCE_DIRECTORY}/tools/multicast_lab.sh"
HOST_NAME="$(hostname)"
readonly HOST_NAME

# print the usage text
print_usage() {
    echo "usage: tools/run_multicast_lab_test.sh [build directory] [--build-dir DIR] [--loss PERCENT] [--csv FILE]"
    echo "                                        [--autoparity N]"
    echo "  build directory  CMake build directory with the examples (default ${BUILD_DIRECTORY})"
    echo "  --build-dir DIR  the same as the build directory"
    echo "  --loss PERCENT   packets of lo that netem drops in the loss cases, 1 to 90 (default 10)"
    echo "  --autoparity N   ZMQ_NORM_NUM_AUTOPARITY of the second NORM loss run, 1 to 16 (default 2)"
    echo "  --csv FILE       write one row per loss run: transport,loss_percent,sent,received,host"
}

# stop with the usage when an option misses its value
require_value() {
    if [[ $# -lt 2 ]]; then
        echo "missing value of $1" >&2
        print_usage >&2
        exit 64
    fi
}

# parse the arguments
while [[ $# -gt 0 ]]; do
    case "$1" in
        --build-dir) require_value "$@"; BUILD_DIRECTORY="$2"; shift 2 ;;
        --loss) require_value "$@"; LOSS_PERCENT="$2"; shift 2 ;;
        --autoparity) require_value "$@"; AUTOPARITY="$2"; shift 2 ;;
        --csv) require_value "$@"; CSV_FILE="$2"; shift 2 ;;
        --help) print_usage; exit 0 ;;
        -*) echo "unknown option: $1" >&2; print_usage >&2; exit 64 ;;
        *) BUILD_DIRECTORY="$1"; shift ;;
    esac
done
if [[ ! "${LOSS_PERCENT}" =~ ^[0-9]+$ ]] || ((LOSS_PERCENT < 1 || LOSS_PERCENT > 90)); then
    echo "--loss takes a whole percent from 1 to 90" >&2
    print_usage >&2
    exit 64
fi
if [[ ! "${AUTOPARITY}" =~ ^[0-9]+$ ]] || ((AUTOPARITY < 1 || AUTOPARITY > 16)); then
    echo "--autoparity takes a count from 1 to 16" >&2
    print_usage >&2
    exit 64
fi
if [[ ! -d "${BUILD_DIRECTORY}" ]]; then
    echo "build directory not found: ${BUILD_DIRECTORY}" >&2
    exit 66
fi
BUILD_DIRECTORY="$(cd "${BUILD_DIRECTORY}" && pwd)"
readonly BUILD_DIRECTORY LOSS_PERCENT CSV_FILE
readonly AUTOPARITY

# the log of every case stays in a work directory that the script removes on exit
WORK_DIRECTORY="$(mktemp -d)"
readonly WORK_DIRECTORY
trap 'rm -rf "${WORK_DIRECTORY}"' EXIT
FAILED_COUNT=0
CASE_COUNT=0
if [[ -n "${CSV_FILE}" ]]; then
    echo "transport,loss_percent,sent,received,host" > "${CSV_FILE}"
fi

# print the line of an invariant, count a failure and print the log of its case, which the exit removes
print_invariant() {
    local name="$1"
    local passed="$2"
    local detail="$3"
    CASE_COUNT=$((CASE_COUNT + 1))
    if [[ "${passed}" == "yes" ]]; then
        echo "invariant,multicast,${name},ok,${detail}"
        return
    fi
    FAILED_COUNT=$((FAILED_COUNT + 1))
    echo "invariant,multicast,${name},FAILED,${detail}"
    echo "output of the case ${name}:"
    sed 's/^/    /' "${log}"
}

# run a command of the lab, keep its output in the log of the case and expose its exit code
run_case() {
    local log_file="$1"
    shift
    local status=0
    "$@" > "${log_file}" 2>&1 || status=$?
    echo "${status}"
}

# print a loss run as a measured line and a row of the CSV file
print_loss_run() {
    local transport="$1"
    local sent="$2"
    local received="$3"
    echo "measured,multicast,${transport} loss ${LOSS_PERCENT} percent,${received} of ${sent},messages on ${HOST_NAME}"
    if [[ -n "${CSV_FILE}" ]]; then
        echo "${transport},${LOSS_PERCENT},${sent},${received},${HOST_NAME}" >> "${CSV_FILE}"
    fi
}

# the lab must start, or no case can run
if ! "${LAB}" show > "${WORK_DIRECTORY}/show.log" 2>&1; then
    cat "${WORK_DIRECTORY}/show.log" >&2
    echo "the multicast lab does not start on this host, no case ran" >&2
    exit 69
fi

# udp: RADIO and DISH of example 43
RADIO_DISH="${BUILD_DIRECTORY}/netcom_example_43_multicast_radio_dish"
if [[ ! -x "${RADIO_DISH}" ]]; then
    echo "skipped  udp cases: ${RADIO_DISH} is not built, the build has no draft API"
else
    log="${WORK_DIRECTORY}/udp_no_route.log"
    status="$(run_case "${log}" "${LAB}" run --no-route -- "${RADIO_DISH}" --mode lab --no-interface)"
    if [[ "${status}" == "1" ]] && grep -q "^  first DISH: room.7. 0," "${log}" \
       && grep -q "^PASS two DISHes joined" "${log}"; then
        print_invariant "udp without a route" yes "every call succeeded and the DISHes received nothing, exit ${status}"
    else
        print_invariant "udp without a route" no "exit ${status}, expected 1 with no snapshot received"
    fi

    log="${WORK_DIRECTORY}/udp_route.log"
    status="$(run_case "${log}" "${LAB}" run -- "${RADIO_DISH}" --mode lab --no-interface)"
    if [[ "${status}" == "0" ]] && grep -q "^  first DISH: room.7. 20," "${log}"; then
        print_invariant "udp with the route" yes "the route of the lab delivers the group without an interface"
    else
        print_invariant "udp with the route" no "exit ${status}, expected 0 with 20 snapshots on each DISH"
    fi

    log="${WORK_DIRECTORY}/udp_loop_off.log"
    status="$(run_case "${log}" "${LAB}" run -- "${RADIO_DISH}" --mode loop-off)"
    if [[ "${status}" == "0" ]] && grep -q "^ZMQ_MULTICAST_LOOP 0: the DISH received 0 of" "${log}"; then
        print_invariant "udp loop 0 on d0" yes "a DISH of the sending host receives nothing on d0 with the loop off"
    else
        print_invariant "udp loop 0 on d0" no "exit ${status}, expected 0 with nothing received with the loop off"
    fi

    log="${WORK_DIRECTORY}/udp_tos.log"
    status="$(run_case "${log}" "${LAB}" sniff lo -- "${RADIO_DISH}" --mode early --hops 3 --tos 184)"
    if [[ "${status}" == "0" ]] && grep -q "^UDP .* tos 0x00 (DSCP 0) ttl 3 " "${log}" \
       && ! grep -q "^UDP .* tos 0xB8" "${log}"; then
        print_invariant "udp tos ignored" yes "ZMQ_TOS 184 on the RADIO, every datagram has the ToS 0x00 and the TTL 3"
    else
        print_invariant "udp tos ignored" no "exit ${status}, expected 0 with datagrams of ToS 0x00 and TTL 3 only"
    fi

    log="${WORK_DIRECTORY}/udp_loss.log"
    status="$(run_case "${log}" "${LAB}" run --loss "${LOSS_PERCENT}" -- "${RADIO_DISH}" --mode loss)"
    counts="$(sed -n 's/^radio sent \([0-9]*\), dish received \([0-9]*\)$/\1 \2/p' "${log}")"
    sent="${counts% *}"
    received="${counts#* }"
    if [[ "${status}" == "0" && -n "${counts}" ]] && ((received > 0 && received < sent)); then
        print_invariant "udp netem loss" yes "netem dropped datagrams and nothing repaired them, ${received} of ${sent}"
        print_loss_run udp "${sent}" "${received}"
    else
        print_invariant "udp netem loss" no "exit ${status}, counts '${counts}', expected some but not all received"
    fi
fi

# pgm and epgm: example 45 of a build with PGM
PGM_FEED="${BUILD_DIRECTORY}/netcom_example_45_pgm_feed"
if [[ ! -x "${PGM_FEED}" ]]; then
    echo "skipped  pgm cases: ${PGM_FEED} is not built, the build has no PGM"
else
    if [[ "$(id -u)" == "0" ]]; then
        echo "skipped  raw pgm outside the lab: root has CAP_NET_RAW, so nothing aborts"
    else
        log="${WORK_DIRECTORY}/pgm_raw_outside.log"
        status="$(run_case "${log}" "${PGM_FEED}" --raw)"
        if [[ "${status}" == "134" ]] && grep -q "CAP_NET_RAW" "${log}"; then
            print_invariant "raw pgm outside the lab" yes "OpenPGM needs CAP_NET_RAW, libzmq aborts after the connect"
        else
            print_invariant "raw pgm outside the lab" no "exit ${status}, expected 134 after the CAP_NET_RAW error"
        fi
    fi

    log="${WORK_DIRECTORY}/pgm_raw_lab.log"
    status="$(run_case "${log}" "${LAB}" run -- "${PGM_FEED}" --raw)"
    if [[ "${status}" == "0" ]] && grep -q "^the SUB received 40 of 40 quotes" "${log}"; then
        print_invariant "raw pgm in the lab" yes "the root of the namespace has CAP_NET_RAW, 40 of 40 quotes"
    else
        print_invariant "raw pgm in the lab" no "exit ${status}, expected 0 with 40 of 40 quotes"
    fi

    log="${WORK_DIRECTORY}/pgm_loop_d0.log"
    status="$(run_case "${log}" "${LAB}" run -- "${PGM_FEED}" --interface "10.9.0.1")"
    if [[ "${status}" == "0" ]] && grep -q "^the SUB received 0 of 40 quotes" "${log}"; then
        print_invariant "epgm loop on d0" yes "pgm turns the loop off, a SUB of the sending host gets nothing on d0"
    else
        print_invariant "epgm loop on d0" no "exit ${status}, expected 0 with 0 of 40 quotes"
    fi

    log="${WORK_DIRECTORY}/pgm_loss.log"
    status="$(run_case "${log}" "${LAB}" run --loss "${LOSS_PERCENT}" -- "${PGM_FEED}" --messages 1000)"
    counts="$(sed -n 's/^the SUB received \([0-9]*\) of \([0-9]*\) quotes$/\2 \1/p' "${log}")"
    sent="${counts% *}"
    received="${counts#* }"
    if [[ "${status}" == "0" && -n "${counts}" ]] && ((received == sent)); then
        print_invariant "epgm netem loss" yes "NAK, NCF and RDATA repaired every quote, ${received} of ${sent}"
    else
        print_invariant "epgm netem loss" no "exit ${status}, counts '${counts}', expected every quote after repair"
    fi
    if [[ -n "${counts}" ]]; then
        print_loss_run epgm "${sent}" "${received}"
    fi
fi

# norm: example 46 of a build with NORM
NORM_FEED="${BUILD_DIRECTORY}/netcom_example_46_norm_feed"
if [[ ! -x "${NORM_FEED}" ]]; then
    echo "skipped  norm cases: ${NORM_FEED} is not built, the build has no NORM"
else
    log="${WORK_DIRECTORY}/norm_unicast.log"
    status="$(run_case "${log}" "${LAB}" run -- "${NORM_FEED}" --unicast)"
    if [[ "${status}" == "134" ]] && grep -q "Address already in use" "${log}"; then
        print_invariant "norm unicast on one host" yes "both ends bind the port of 127.0.0.1, libzmq aborts"
    else
        print_invariant "norm unicast on one host" no "exit ${status}, expected 134 after Address already in use"
    fi

    log="${WORK_DIRECTORY}/norm_no_route.log"
    status="$(run_case "${log}" "${LAB}" run --no-route -- "${NORM_FEED}" --interface "")"
    if [[ "${status}" == "134" ]] && grep -q "No such device" "${log}"; then
        print_invariant "norm without a route" yes "a group without an interface and a route, libzmq aborts"
    else
        print_invariant "norm without a route" no "exit ${status}, expected 134 after No such device"
    fi

    for parity in 0 "${AUTOPARITY}"; do
        log="${WORK_DIRECTORY}/norm_loss_${parity}.log"
        status="$(run_case "${log}" "${LAB}" run --loss "${LOSS_PERCENT}" -- "${NORM_FEED}" --messages 1000 \
            --autoparity "${parity}")"
        counts="$(sed -n 's/^the SUB received \([0-9]*\) of \([0-9]*\) samples$/\2 \1/p' "${log}")"
        sent="${counts% *}"
        received="${counts#* }"
        if [[ "${status}" == "0" || "${status}" == "1" ]] && [[ -n "${counts}" ]]; then
            print_invariant "norm netem loss autoparity ${parity}" yes \
                "the run ended with ${status}, ${received} of ${sent} samples"
        else
            print_invariant "norm netem loss autoparity ${parity}" no \
                "exit ${status}, counts '${counts}', expected an end with 0 or 1 and a count"
        fi
        if [[ -n "${counts}" ]]; then
            print_loss_run "norm autoparity ${parity}" "${sent}" "${received}"
        fi
    done
fi

# tcp: example 50 of every build
MULTI_HOMED="${BUILD_DIRECTORY}/netcom_example_50_multi_homed"
if [[ ! -x "${MULTI_HOMED}" ]]; then
    echo "skipped  tcp cases: ${MULTI_HOMED} is not built, the build has no examples"
else
    log="${WORK_DIRECTORY}/tcp_tos.log"
    status="$(run_case "${log}" "${LAB}" sniff lo -- "${MULTI_HOMED}" --tos 184)"
    if [[ "${status}" == "0" ]] && grep -q "^TCP .* tos 0xB8 (DSCP 46) .* bytes [1-9]" "${log}" \
       && grep -q "^TCP .* tos 0x00 (DSCP 0) " "${log}"; then
        print_invariant "tcp tos on lo" yes "data went out with the ToS 0xB8 (DSCP 46), other packets carry 0x00"
    else
        print_invariant "tcp tos on lo" no "exit ${status}, expected 0 with TCP packets of ToS 0xB8 and of ToS 0x00"
    fi

    log="${WORK_DIRECTORY}/tcp_device.log"
    status="$(run_case "${log}" "${LAB}" run -- "${MULTI_HOMED}" --address 10.9.0.1 --device d0)"
    if [[ "${status}" == "0" ]] && grep -q "^PASS the client pinned to d0 got its reply" "${log}"; then
        print_invariant "tcp bindtodevice d0" yes "a client pinned to d0 reaches 10.9.0.1, one pinned to netcom0 retries"
    else
        print_invariant "tcp bindtodevice d0" no "exit ${status}, expected 0 with the reply of the client on d0"
    fi

    draft_build="no"
    if grep -q " draft=1 " "${log}"; then
        draft_build="yes"
    fi
    if [[ "${draft_build}" == "no" ]]; then
        echo "skipped  tcp priority cases: ZMQ_PRIORITY is a draft option, the build has no draft API"
    elif [[ "$(id -u)" == "0" ]]; then
        echo "skipped  tcp priority outside the lab: root has CAP_NET_ADMIN, so nothing aborts"
    else
        log="${WORK_DIRECTORY}/tcp_priority_outside.log"
        status="$(run_case "${log}" "${MULTI_HOMED}" --raw-priority 7)"
        if [[ "${status}" == "134" ]] && grep -q "Operation not permitted" "${log}"; then
            print_invariant "tcp priority 7 outside the lab" yes "SO_PRIORITY 7 needs CAP_NET_ADMIN, libzmq aborts"
        else
            print_invariant "tcp priority 7 outside the lab" no \
                "exit ${status}, expected 134 after Operation not permitted"
        fi
    fi
    if [[ "${draft_build}" == "yes" ]]; then
        log="${WORK_DIRECTORY}/tcp_priority_lab.log"
        status="$(run_case "${log}" "${LAB}" run -- "${MULTI_HOMED}" --raw-priority 7)"
        if [[ "${status}" == "0" ]] && grep -q "^the message arrived with priority 7" "${log}"; then
            print_invariant "tcp priority 7 in the lab" yes "the root of the namespace has CAP_NET_ADMIN over its lo"
        else
            print_invariant "tcp priority 7 in the lab" no "exit ${status}, expected 0 with the message delivered"
        fi
    fi
fi

# report the result
if ((CASE_COUNT == 0)); then
    echo "result   no case ran: the build directory holds no example of the lab"
    exit 0
fi
echo "result   passed=$((CASE_COUNT - FAILED_COUNT)) failed=${FAILED_COUNT}"
if ((FAILED_COUNT != 0)); then
    exit 1
fi
exit 0
