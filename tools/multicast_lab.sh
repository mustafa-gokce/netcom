#!/bin/bash

#
# multicast_lab.sh
#
# Run a command inside the multicast lab, an unprivileged user and network namespace that never touches a real NIC.
#
# The lab has lo and a dummy device d0 with the multicast flag and the address 10.9.0.1/24, and the route 239.0.0.0/8
# goes to d0, so a multicast endpoint without an interface works there; d0 stands for the NIC of a real host and drops
# what it sends, only the copy that the kernel loops back reaches a receiver of the same host. Datagrams of the lab
# never leave it, the host keeps its own devices and routes. The root of the namespace is the user who started it, with
# CAP_NET_ADMIN and CAP_NET_RAW over the devices of the lab only: tc, raw pgm and tools/lab_sniffer.py work inside.
#   show                      print the devices, the addresses and the routes of the lab
#   run COMMAND [ARGUMENT]    run the command inside the lab and end with its exit code
#   sniff DEVICE [COMMAND]    print what DEVICE sends with tools/lab_sniffer.py while the command runs, or for
#                             --seconds without a command
# --no-route leaves the route out (the silent loss of a group without an interface), --loss PERCENT drops packets of lo
# with netem (TCP repairs its own losses, UDP does not), --pgm-port PORT decodes the UDP payload of that port as PGM.
# Linux only, there is no PowerShell twin (docs/PLATFORMS.md). Ubuntu 24.04 restricts unprivileged user namespaces:
# sudo sysctl -w kernel.apparmor_restrict_unprivileged_userns=0 allows them, the CI job does it with sudo. The modules
# dummy and sch_netem must be loaded once by root (sudo modprobe -a dummy sch_netem), a namespace cannot load them.
#
# usage: tools/multicast_lab.sh show|run|sniff [--no-route] [--loss PERCENT] [--seconds N] [--pgm-port PORT] [DEVICE]
#        [--] [COMMAND [ARGUMENT ...]]
#

set -euo pipefail

# settings with overridable defaults
SOURCE_DIRECTORY="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
readonly SOURCE_DIRECTORY
readonly LAB_DEVICE="d0"
readonly LAB_ADDRESS="10.9.0.1/24"
readonly LAB_ROUTE="239.0.0.0/8"
readonly SNIFFER_READY_SECONDS=5
readonly SNIFFER_TAIL_SECONDS="${SNIFFER_TAIL_SECONDS:-0.5}"

# print the usage text
print_usage() {
    echo "usage: tools/multicast_lab.sh show|run|sniff [--no-route] [--loss PERCENT] [--seconds N] [--pgm-port PORT] [DEVICE]"
    echo "       [--] [COMMAND [ARGUMENT ...]]"
    echo "  show              print the devices, the addresses and the routes of the lab"
    echo "  run COMMAND       run the command inside the lab and end with its exit code"
    echo "  sniff DEVICE      print what DEVICE (lo or ${LAB_DEVICE}) sends while the command runs"
    echo "  --no-route        leave out the route of ${LAB_ROUTE} to ${LAB_DEVICE}"
    echo "  --loss PERCENT    drop packets of lo with netem, 0 to 100 (default none)"
    echo "  --seconds N       time that sniff listens without a command (default 10)"
    echo "  --pgm-port PORT   UDP port whose payload sniff decodes as PGM, the port of an epgm endpoint"
    echo "  the lab: lo and the dummy device ${LAB_DEVICE} ${LAB_ADDRESS} with the multicast flag, route ${LAB_ROUTE} dev ${LAB_DEVICE}"
}

# stop with the usage when an option misses its value
require_value() {
    if [[ $# -lt 2 ]]; then
        echo "missing value of $1" >&2
        print_usage >&2
        exit 64
    fi
}

# read the action, the options, the device of sniff and the command, in this order
INSIDE="no"
if [[ $# -gt 0 && "$1" == "--inside" ]]; then
    INSIDE="yes"
    shift
fi
if [[ $# -gt 0 && "$1" == "--help" ]]; then
    print_usage
    exit 0
fi
ACTION="${1:-}"
case "${ACTION}" in
    show | run | sniff) shift ;;
    "") echo "missing action: show, run or sniff" >&2; print_usage >&2; exit 64 ;;
    *) echo "unknown action: ${ACTION}" >&2; print_usage >&2; exit 64 ;;
esac
ROUTE="yes"
LOSS_PERCENT=""
SNIFF_SECONDS="10"
PGM_PORTS=()
while [[ $# -gt 0 ]]; do
    case "$1" in
        --help) print_usage; exit 0 ;;
        --no-route) ROUTE="no"; shift ;;
        --loss) require_value "$@"; LOSS_PERCENT="$2"; shift 2 ;;
        --seconds) require_value "$@"; SNIFF_SECONDS="$2"; shift 2 ;;
        --pgm-port) require_value "$@"; PGM_PORTS+=("--pgm-port" "$2"); shift 2 ;;
        --) shift; break ;;
        -*) echo "unknown option: $1" >&2; print_usage >&2; exit 64 ;;
        *) break ;;
    esac
done
DEVICE=""
if [[ "${ACTION}" == "sniff" && $# -gt 0 ]]; then
    DEVICE="$1"
    shift
fi
if [[ $# -gt 0 && "$1" == "--" ]]; then
    shift
fi
COMMAND=("$@")
readonly ACTION DEVICE ROUTE LOSS_PERCENT SNIFF_SECONDS

# the action decides what else the command line needs
if [[ "${ACTION}" == "show" && ${#COMMAND[@]} -gt 0 ]]; then
    echo "unexpected argument: ${COMMAND[0]}" >&2
    print_usage >&2
    exit 64
fi
if [[ "${ACTION}" == "run" && ${#COMMAND[@]} -eq 0 ]]; then
    echo "missing command of run" >&2
    print_usage >&2
    exit 64
fi
if [[ "${ACTION}" == "sniff" && -z "${DEVICE}" ]]; then
    echo "missing device of sniff" >&2
    print_usage >&2
    exit 64
fi
if [[ -n "${LOSS_PERCENT}" && ! "${LOSS_PERCENT}" =~ ^[0-9]+([.][0-9]+)?$ ]] \
   || [[ ! "${SNIFF_SECONDS}" =~ ^[0-9]+([.][0-9]+)?$ ]]; then
    echo "--loss and --seconds take a number" >&2
    print_usage >&2
    exit 64
fi

# outside the lab: enter a new user and network namespace and run this script again inside it
if [[ "${INSIDE}" == "no" ]]; then
    for tool in unshare ip tc python3; do
        if ! command -v "${tool}" > /dev/null; then
            echo "${tool} is not installed, the lab needs unshare, ip, tc and python3" >&2
            exit 69
        fi
    done
    if ! unshare --user --map-root-user --net true 2> /dev/null; then
        echo "the kernel refuses an unprivileged user namespace; on Ubuntu 24.04 run once:" >&2
        echo "  sudo sysctl -w kernel.apparmor_restrict_unprivileged_userns=0" >&2
        exit 69
    fi
    ARGUMENTS=("${ACTION}")
    if [[ "${ROUTE}" == "no" ]]; then
        ARGUMENTS+=("--no-route")
    fi
    if [[ -n "${LOSS_PERCENT}" ]]; then
        ARGUMENTS+=("--loss" "${LOSS_PERCENT}")
    fi
    ARGUMENTS+=("--seconds" "${SNIFF_SECONDS}" ${PGM_PORTS[@]+"${PGM_PORTS[@]}"} "--")
    if [[ -n "${DEVICE}" ]]; then
        ARGUMENTS+=("${DEVICE}")
    fi
    exec unshare --user --map-root-user --net "${BASH_SOURCE[0]}" --inside "${ARGUMENTS[@]}" \
        ${COMMAND[@]+"${COMMAND[@]}"}
fi

# inside the lab: lo, the dummy device with the multicast flag and its address, the route of the groups
ip link set lo up
if ! ip link add "${LAB_DEVICE}" type dummy 2> /dev/null; then
    echo "the dummy device can not be created: the module dummy is not loaded, run once: sudo modprobe dummy" >&2
    exit 69
fi
ip link set "${LAB_DEVICE}" multicast on
ip address add "${LAB_ADDRESS}" dev "${LAB_DEVICE}"
ip link set "${LAB_DEVICE}" up
if [[ "${ROUTE}" == "yes" ]]; then
    ip route add "${LAB_ROUTE}" dev "${LAB_DEVICE}"
fi
if [[ -n "${LOSS_PERCENT}" ]]; then
    if ! tc qdisc add dev lo root netem loss "${LOSS_PERCENT}%" 2> /dev/null; then
        echo "netem can not drop packets: the module sch_netem is not loaded, run once: sudo modprobe sch_netem" >&2
        exit 69
    fi
fi

# show the lab
if [[ "${ACTION}" == "show" ]]; then
    echo "devices:"
    ip -brief address show
    echo "routes:"
    ip route show
    echo "queueing disciplines:"
    tc qdisc show dev lo
    exit 0
fi

# run the command in the lab
if [[ "${ACTION}" == "run" ]]; then
    exec "${COMMAND[@]}"
fi

# sniff the device while the command runs, the sniffer says when its socket is ready
SNIFFER_ERRORS="$(mktemp)"
readonly SNIFFER_ERRORS
sniffer_seconds="${SNIFF_SECONDS}"
if [[ ${#COMMAND[@]} -gt 0 ]]; then
    sniffer_seconds="0"
fi
python3 -u "${SOURCE_DIRECTORY}/tools/lab_sniffer.py" --device "${DEVICE}" --seconds "${sniffer_seconds}" \
    ${PGM_PORTS[@]+"${PGM_PORTS[@]}"} 2> "${SNIFFER_ERRORS}" &
sniffer_pid=$!
for _ in $(seq 1 $((SNIFFER_READY_SECONDS * 10))); do
    if grep -q "^listening on" "${SNIFFER_ERRORS}" || ! kill -0 "${sniffer_pid}" 2> /dev/null; then
        break
    fi
    sleep 0.1
done
if ! grep -q "^listening on" "${SNIFFER_ERRORS}"; then
    cat "${SNIFFER_ERRORS}" >&2
    rm -f "${SNIFFER_ERRORS}"
    exit 1
fi
if [[ ${#COMMAND[@]} -eq 0 ]]; then
    wait "${sniffer_pid}" || true
    rm -f "${SNIFFER_ERRORS}"
    exit 0
fi
command_status=0
"${COMMAND[@]}" || command_status=$?
sleep "${SNIFFER_TAIL_SECONDS}"
kill -TERM "${sniffer_pid}" 2> /dev/null || true
wait "${sniffer_pid}" || true
rm -f "${SNIFFER_ERRORS}"
exit "${command_status}"
