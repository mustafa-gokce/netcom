#!/bin/bash

#
# run_load_test.sh
#
# Run the load driver of a study at a size, sample its resident memory and summarise the report.
#
# The driver is the program netcom_<study>_load of the build directory; it takes --size smoke|full|soak and --seed N
# and prints the invariant and measured lines that tools/load_report.py reads.
# This script adds the machine lines and samples the resident memory of the driver from /proc/<pid>/status every
# SAMPLE_PERIOD_SECONDS, from the first sample after the driver started, so a smoke run of less than a second is
# measured too.
# The soak size also checks that the resident memory stays within SOAK_BAND_PERCENT of its sample after
# SOAK_WARM_UP_SECONDS, because a driver builds its tables and fills its queues first.
# A study that runs several programs has the script tests/e2e/<study>_load_test.sh as its driver instead: it gets the
# build directory first, then --size, --seed and every further option of this command line, and it samples the
# memory of its own programs, so this script samples nothing for it.
# The report lands in the build directory, the exit code is 1 when an invariant failed; numbers never gate.
# A study whose apps directory does not exist yet is skipped with a line.
#
# usage: tools/run_load_test.sh <ledger|arena|jobq|fleet> --size smoke|full|soak [--seed N] [--build-dir DIR]
#            [driver options]
#

set -euo pipefail

# settings with overridable defaults
SOURCE_DIRECTORY="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
readonly SOURCE_DIRECTORY
BUILD_DIRECTORY="${BUILD_DIRECTORY:-${SOURCE_DIRECTORY}/build}"
SIZE=""
SEED="${SEED:-1}"
readonly SOAK_BAND_PERCENT="${SOAK_BAND_PERCENT:-25}"
readonly SOAK_WARM_UP_SECONDS="${SOAK_WARM_UP_SECONDS:-60}"
readonly SAMPLE_PERIOD_SECONDS="${SAMPLE_PERIOD_SECONDS:-0.2}"

# print the usage text
print_usage() {
    echo "usage: tools/run_load_test.sh <ledger|arena|jobq|fleet> --size smoke|full|soak [--seed N] [--build-dir DIR]"
    echo "           [driver options]"
    echo "  --size SIZE      size of the run: smoke for a quick check, full and soak for the nightly runs"
    echo "  --seed N         seed of the driver (default ${SEED})"
    echo "  --build-dir DIR  build directory with the load driver (default ${BUILD_DIRECTORY})"
    echo "  driver options   further --name VALUE pairs for a script driver, such as --strategy all for jobq"
    echo "  SOAK_BAND_PERCENT is the allowed growth of the resident memory in a soak run (default ${SOAK_BAND_PERCENT})"
    echo "  SOAK_WARM_UP_SECONDS is the time before the base sample of the band (default ${SOAK_WARM_UP_SECONDS})"
    echo "  SAMPLE_PERIOD_SECONDS is the time between two memory samples (default ${SAMPLE_PERIOD_SECONDS})"
}

# parse the arguments, the options that this script does not know go to a script driver
STUDY=""
DRIVER_OPTIONS=()
while [[ $# -gt 0 ]]; do
    case "$1" in
        --size) SIZE="$2"; shift 2 ;;
        --seed) SEED="$2"; shift 2 ;;
        --build-dir) BUILD_DIRECTORY="$2"; shift 2 ;;
        --help) print_usage; exit 0 ;;
        -*)
            if [[ $# -lt 2 ]]; then
                echo "option without a value: $1" >&2
                print_usage >&2
                exit 64
            fi
            DRIVER_OPTIONS+=("$1" "$2")
            shift 2
            ;;
        *)
            if [[ -n "${STUDY}" ]]; then
                echo "unexpected argument: $1" >&2
                print_usage >&2
                exit 64
            fi
            STUDY="$1"
            shift
            ;;
    esac
done
readonly BUILD_DIRECTORY
readonly SEED

# study and size must be known
case "${STUDY}" in
    ledger | arena | jobq | fleet) ;;
    *) echo "unknown study: '${STUDY}', expected ledger, arena, jobq or fleet" >&2; print_usage >&2; exit 64 ;;
esac
readonly STUDY
case "${SIZE}" in
    smoke | full | soak) ;;
    *) echo "unknown size: '${SIZE}', expected smoke, full or soak" >&2; print_usage >&2; exit 64 ;;
esac
readonly SIZE
if [[ ! "${SEED}" =~ ^[0-9]+$ ]]; then
    echo "--seed needs a number, got: ${SEED}" >&2
    exit 64
fi

# skip a study that does not exist yet
if [[ ! -d "${SOURCE_DIRECTORY}/apps/${STUDY}" ]]; then
    echo "skipped  ${STUDY} ${SIZE} (apps/${STUDY} does not exist yet)"
    exit 0
fi

# driver must be built, or be a script of the study that takes the further options
DRIVER_SCRIPT="false"
DRIVER="${BUILD_DIRECTORY}/netcom_${STUDY}_load"
if [[ -x "${SOURCE_DIRECTORY}/tests/e2e/${STUDY}_load_test.sh" ]]; then
    DRIVER_SCRIPT="true"
    DRIVER="${SOURCE_DIRECTORY}/tests/e2e/${STUDY}_load_test.sh"
elif [[ ${#DRIVER_OPTIONS[@]} -gt 0 ]]; then
    echo "unknown option: ${DRIVER_OPTIONS[0]}, the driver of ${STUDY} is a program" >&2
    print_usage >&2
    exit 64
fi
readonly DRIVER_SCRIPT
readonly DRIVER
if [[ ! -x "${DRIVER}" ]]; then
    echo "${DRIVER} is not found or not executable" >&2
    exit 66
fi
readonly REPORT_FILE="${BUILD_DIRECTORY}/load_${STUDY}_${SIZE}_${SEED}.txt"

# get a value in KiB of the status file of a process, empty when the process is gone
get_memory_value() {
    local process_id="$1"
    local key="$2"
    awk -v key="${key}:" '$1 == key { print $2 }' "/proc/${process_id}/status" 2>/dev/null || true
}

# write the machine lines
{
    echo "machine,host,$(hostname)"
    echo "machine,cores,$(nproc)"
    echo "machine,compiler,$(grep -E '^CMAKE_CXX_COMPILER:' "${BUILD_DIRECTORY}/CMakeCache.txt" | cut -d= -f2)"
    echo "machine,build type,$(grep -E '^CMAKE_BUILD_TYPE:' "${BUILD_DIRECTORY}/CMakeCache.txt" | cut -d= -f2)"
} > "${REPORT_FILE}"

# run the driver and sample the resident memory of a program driver, the samples start when the process is the driver
# and no longer the shell that starts it
if [[ "${DRIVER_SCRIPT}" == "true" ]]; then
    "${DRIVER}" "${BUILD_DIRECTORY}" --size "${SIZE}" --seed "${SEED}" "${DRIVER_OPTIONS[@]}" >> "${REPORT_FILE}" 2>&1 &
else
    "${DRIVER}" --size "${SIZE}" --seed "${SEED}" >> "${REPORT_FILE}" 2>&1 &
fi
readonly DRIVER_PROCESS_ID=$!
DRIVER_PATH="$(readlink -f "${DRIVER}")"
readonly DRIVER_PATH
readonly START_SECONDS="${SECONDS}"
first_memory=""
warm_memory=""
last_memory=""
peak_memory=""
while [[ "${DRIVER_SCRIPT}" == "false" ]] && kill -0 "${DRIVER_PROCESS_ID}" 2>/dev/null; do
    if [[ "$(readlink -f "/proc/${DRIVER_PROCESS_ID}/exe" 2>/dev/null || true)" == "${DRIVER_PATH}" ]]; then
        memory="$(get_memory_value "${DRIVER_PROCESS_ID}" VmRSS)"
        peak="$(get_memory_value "${DRIVER_PROCESS_ID}" VmHWM)"
        # a driver that ends between the two reads leaves one of them empty, that sample is dropped
        if [[ -n "${memory}" && -n "${peak}" ]]; then
            first_memory="${first_memory:-${memory}}"
            if [[ $(( SECONDS - START_SECONDS )) -ge "${SOAK_WARM_UP_SECONDS}" ]]; then
                warm_memory="${warm_memory:-${memory}}"
            fi
            last_memory="${memory}"
            peak_memory="${peak}"
        fi
    fi
    sleep "${SAMPLE_PERIOD_SECONDS}"
done
driver_status=0
wait "${DRIVER_PROCESS_ID}" || driver_status=$?

# write the memory lines and the soak invariant
if [[ -n "${first_memory}" ]]; then
    {
        echo "measured,${STUDY},size=${SIZE},rss_first,${first_memory},KiB"
        if [[ -n "${warm_memory}" ]]; then
            echo "measured,${STUDY},size=${SIZE},rss_warm,${warm_memory},KiB"
        fi
        echo "measured,${STUDY},size=${SIZE},rss_last,${last_memory},KiB"
        echo "measured,${STUDY},size=${SIZE},rss_peak,${peak_memory},KiB"
    } >> "${REPORT_FILE}"
fi
if [[ "${SIZE}" == "soak" && "${DRIVER_SCRIPT}" == "false" ]]; then
    allowed_memory=$(( ${warm_memory:-0} * (100 + SOAK_BAND_PERCENT) / 100 ))
    if [[ -n "${last_memory}" && "${last_memory}" -le "${allowed_memory}" ]]; then
        echo "invariant,${STUDY},memory flat,ok,${last_memory} KiB of at most ${allowed_memory} KiB" >> "${REPORT_FILE}"
    else
        echo "invariant,${STUDY},memory flat,FAILED,${last_memory:-none} KiB of at most ${allowed_memory} KiB" \
            >> "${REPORT_FILE}"
    fi
fi
if [[ "${driver_status}" != "0" ]]; then
    echo "invariant,${STUDY},driver exit,FAILED,exit code ${driver_status}" >> "${REPORT_FILE}"
fi

# summarise the report, a failed invariant fails the run
cat "${REPORT_FILE}"
python3 "${SOURCE_DIRECTORY}/tools/load_report.py" "${REPORT_FILE}" --study "${STUDY}"
