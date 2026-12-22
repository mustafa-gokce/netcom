#!/bin/bash

#
# run_libzmq_perf.sh
#
# Build the performance tools of libzmq and measure the latency and the throughput of tcp on the loopback address.
#
# libzmq's tools local_lat, remote_lat, local_thr and remote_thr link its shared library, which the static build of
# netcom does not make, so the script configures dep/libzmq alone in BUILD/libzmq: Release, BUILD_SHARED ON,
# WITH_PERF_TOOL ON, without libsodium and CURVE; nothing is written into the submodule. benchmark_radix_tree is built
# beside them. Each of RUNS runs measures MESSAGE_SIZE bytes: ROUNDTRIP_COUNT round trips for the latency (half a round
# trip, as libzmq prints it) and MESSAGE_COUNT messages for the throughput, and prints one CSV line with the machine
# name and the load average, because the numbers depend on the load; the medians follow. Numbers of two machines are
# never compared. An ENDPOINT of ipc:// runs the same tools over a Unix domain socket, an ENDPOINT of inproc:// runs
# inproc_lat and inproc_thr, which keep both sides in one process.
#
# usage: tools/run_libzmq_perf.sh [--build-dir DIR] [--runs N]
#

set -euo pipefail

# settings with overridable defaults
SOURCE_DIRECTORY="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
readonly SOURCE_DIRECTORY
BUILD_DIRECTORY="${BUILD_DIRECTORY:-${SOURCE_DIRECTORY}/build-perf}"
readonly JOBS="${JOBS:-${CMAKE_BUILD_PARALLEL_LEVEL:-$(nproc)}}"
readonly MESSAGE_SIZE="${MESSAGE_SIZE:-64}"
readonly ROUNDTRIP_COUNT="${ROUNDTRIP_COUNT:-10000}"
readonly MESSAGE_COUNT="${MESSAGE_COUNT:-1000000}"
readonly ENDPOINT="${ENDPOINT:-tcp://127.0.0.1:5555}"
RUNS=5

# print the usage text
print_usage() {
    echo "usage: tools/run_libzmq_perf.sh [--build-dir DIR] [--runs N]"
    echo "  --build-dir DIR  build directory (default ${BUILD_DIRECTORY})"
    echo "  --runs N         measurements of latency and throughput (default ${RUNS})"
    echo "  MESSAGE_SIZE (default ${MESSAGE_SIZE}), ROUNDTRIP_COUNT (default ${ROUNDTRIP_COUNT}), MESSAGE_COUNT"
    echo "  (default ${MESSAGE_COUNT}) and ENDPOINT (default ${ENDPOINT}, also ipc:// or inproc://) set the measurement"
    echo "  JOBS sets the build jobs (default ${JOBS}: CMAKE_BUILD_PARALLEL_LEVEL, else the processor count)"
}

# parse the arguments
while [[ $# -gt 0 ]]; do
    case "$1" in
        --build-dir | --runs)
            if [[ $# -lt 2 ]]; then
                echo "missing value of $1" >&2
                print_usage >&2
                exit 64
            fi
            if [[ "$1" == "--build-dir" ]]; then
                BUILD_DIRECTORY="$2"
            elif [[ "$2" =~ ^[1-9][0-9]*$ ]]; then
                RUNS="$2"
            else
                echo "--runs needs a positive number: $2" >&2
                print_usage >&2
                exit 64
            fi
            shift 2
            ;;
        --help) print_usage; exit 0 ;;
        *) echo "unknown option: $1" >&2; print_usage >&2; exit 64 ;;
    esac
done
mkdir -p "${BUILD_DIRECTORY}"
BUILD_DIRECTORY="$(cd "${BUILD_DIRECTORY}" && pwd)"
readonly BUILD_DIRECTORY RUNS
readonly LIBZMQ_DIRECTORY="${BUILD_DIRECTORY}/libzmq"
readonly TOOL_DIRECTORY="${LIBZMQ_DIRECTORY}/bin"

# configure and build libzmq alone with its performance tools
cmake -S "${SOURCE_DIRECTORY}/dep/libzmq" -B "${LIBZMQ_DIRECTORY}" -DCMAKE_BUILD_TYPE=Release \
    -DCMAKE_POLICY_VERSION_MINIMUM=3.5 -DBUILD_SHARED=ON -DBUILD_STATIC=ON -DBUILD_TESTS=OFF -DWITH_PERF_TOOL=ON \
    -DWITH_LIBSODIUM=OFF -DENABLE_CURVE=OFF -DWITH_DOCS=OFF -DENABLE_CPACK=OFF
cmake --build "${LIBZMQ_DIRECTORY}" --parallel "${JOBS}" \
    --target local_lat remote_lat local_thr remote_thr inproc_lat inproc_thr benchmark_radix_tree

# get the value of a line of a tool output, such as "average latency: 21.355 [us]"
get_value() {
    local output="$1"
    local label="$2"
    local unit="$3"
    echo "${output}" | sed -n "s/^${label}: \([0-9.]*\) \[${unit}\]$/\1/p" | head -n 1
}

# get the median of the numbers on the standard input
get_median() {
    sort -g | awk '{ values[NR] = $1 } END { if (NR % 2) { print values[(NR + 1) / 2] } else {
        print (values[NR / 2] + values[NR / 2 + 1]) / 2 } }'
}

# measure the latency and the throughput, one CSV line per run
HOST_NAME="$(hostname)"
readonly HOST_NAME
LATENCIES=()
THROUGHPUTS=()
echo "host,run,load_average,message_size,roundtrip_count,latency_us,message_count,throughput_msg_s,throughput_mbit_s"
for run in $(seq 1 "${RUNS}"); do
    load_average="$(cut -d ' ' -f 1 /proc/loadavg)"
    if [[ "${ENDPOINT}" == inproc://* ]]; then
        latency_output="$("${TOOL_DIRECTORY}/inproc_lat" "${MESSAGE_SIZE}" "${ROUNDTRIP_COUNT}")"
        throughput_output="$("${TOOL_DIRECTORY}/inproc_thr" "${MESSAGE_SIZE}" "${MESSAGE_COUNT}")"
    else
        "${TOOL_DIRECTORY}/local_lat" "${ENDPOINT}" "${MESSAGE_SIZE}" "${ROUNDTRIP_COUNT}" > /dev/null &
        local_process=$!
        latency_output="$("${TOOL_DIRECTORY}/remote_lat" "${ENDPOINT}" "${MESSAGE_SIZE}" "${ROUNDTRIP_COUNT}")"
        wait "${local_process}"
        "${TOOL_DIRECTORY}/remote_thr" "${ENDPOINT}" "${MESSAGE_SIZE}" "${MESSAGE_COUNT}" > /dev/null &
        remote_process=$!
        throughput_output="$("${TOOL_DIRECTORY}/local_thr" "${ENDPOINT}" "${MESSAGE_SIZE}" "${MESSAGE_COUNT}")"
        wait "${remote_process}"
    fi
    latency="$(get_value "${latency_output}" "average latency" "us")"
    messages_per_second="$(get_value "${throughput_output}" "mean throughput" "msg\/s")"
    megabits_per_second="$(get_value "${throughput_output}" "mean throughput" "Mb\/s")"
    if [[ -z "${latency}" || -z "${messages_per_second}" ]]; then
        echo "the output of the tools has no latency or throughput line:" >&2
        echo "${latency_output}" "${throughput_output}" >&2
        exit 1
    fi
    LATENCIES+=("${latency}")
    THROUGHPUTS+=("${messages_per_second}")
    echo "${HOST_NAME},${run},${load_average},${MESSAGE_SIZE},${ROUNDTRIP_COUNT},${latency},${MESSAGE_COUNT},\
${messages_per_second},${megabits_per_second}"
done

# print the medians of the runs
echo "median latency of ${RUNS} runs: $(printf '%s\n' "${LATENCIES[@]}" | get_median) us"
echo "median throughput of ${RUNS} runs: $(printf '%s\n' "${THROUGHPUTS[@]}" | get_median) msg/s"
