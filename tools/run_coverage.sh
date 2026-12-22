#!/bin/bash

#
# run_coverage.sh
#
# Measure the line coverage of the library with Clang source-based coverage and check it against the floors.
#
# The coverage flags reach CMake from outside through CMAKE_CXX_FLAGS, CXX selects the Clang compiler.
# The tests, every example and every end to end script (tests/e2e/<study>_<scenario>_test.sh, called with the build
# directory) run with a profile file per process, llvm-profdata merges them and llvm-cov reports the own sources
# without dep/, tests/, fuzz/ and examples/. The HTML report lands in the coverage directory of the build.
# The floors are the rows of the "Coverage floors" table in docs/OVERVIEW.md, written as | core | 90 % |; each library
# directory with sources must reach its floor once the table exists, a floor is only ever raised. The apps directories
# are reported and have no floor.
#
# usage: tools/run_coverage.sh [--build-dir DIR]
#

set -euo pipefail

# settings with overridable defaults
SOURCE_DIRECTORY="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
readonly SOURCE_DIRECTORY
BUILD_DIRECTORY="${BUILD_DIRECTORY:-${SOURCE_DIRECTORY}/build-coverage}"
readonly C_COMPILER="${CC:-clang}"
readonly COMPILER="${CXX:-clang++}"
readonly LLVM_PROFDATA="${LLVM_PROFDATA:-llvm-profdata}"
readonly LLVM_COV="${LLVM_COV:-llvm-cov}"
readonly COVERAGE_FLAGS="-fprofile-instr-generate -fcoverage-mapping"
readonly IGNORED_FILES='/dep/|/tests/|/fuzz/|/examples/|/build[^/]*/'
readonly JOBS="${JOBS:-${CMAKE_BUILD_PARALLEL_LEVEL:-$(nproc)}}"

# print the usage text
print_usage() {
    echo "usage: tools/run_coverage.sh [--build-dir DIR]"
    echo "  --build-dir DIR  build directory (default ${BUILD_DIRECTORY})"
    echo "  CC and CXX select the Clang compilers (default ${C_COMPILER} and ${COMPILER}), LLVM_PROFDATA and LLVM_COV"
    echo "  the LLVM tools of the same version (default ${LLVM_PROFDATA} and ${LLVM_COV})"
    echo "  JOBS sets the build jobs (default ${JOBS}: CMAKE_BUILD_PARALLEL_LEVEL, else the processor count)"
}

# parse the arguments
while [[ $# -gt 0 ]]; do
    case "$1" in
        --build-dir) BUILD_DIRECTORY="$2"; shift 2 ;;
        --help) print_usage; exit 0 ;;
        *) echo "unknown option: $1" >&2; print_usage >&2; exit 64 ;;
    esac
done

# the profile files are named by an absolute path, an end to end script may run its programs in another directory
mkdir -p "${BUILD_DIRECTORY}"
BUILD_DIRECTORY="$(cd "${BUILD_DIRECTORY}" && pwd)"
readonly BUILD_DIRECTORY
readonly PROFILE_DIRECTORY="${BUILD_DIRECTORY}/profiles"
readonly PROFILE_DATA="${BUILD_DIRECTORY}/coverage.profdata"

# configure the project with the coverage flags
cmake -S "${SOURCE_DIRECTORY}" -B "${BUILD_DIRECTORY}" -DCMAKE_BUILD_TYPE=Debug \
    -DCMAKE_C_COMPILER="${C_COMPILER}" -DCMAKE_CXX_COMPILER="${COMPILER}" \
    -DCMAKE_CXX_FLAGS="${COVERAGE_FLAGS} -Wno-unknown-warning-option"

# build the project
cmake --build "${BUILD_DIRECTORY}" --parallel "${JOBS}"

# run the tests, the examples and the end to end scripts, each process writes its own profile
rm -rf "${PROFILE_DIRECTORY}"
mkdir -p "${PROFILE_DIRECTORY}"
export LLVM_PROFILE_FILE="${PROFILE_DIRECTORY}/%p-%m.profraw"
"${BUILD_DIRECTORY}/netcom_test" --order decl --reporter compact
"${SOURCE_DIRECTORY}/tools/run_examples.sh" "${BUILD_DIRECTORY}"
for script in "${SOURCE_DIRECTORY}"/tests/e2e/*_test.sh; do
    # skip the pattern itself when there is no end to end script yet
    if [[ -e "${script}" ]]; then
        "${script}" "${BUILD_DIRECTORY}"
    fi
done
unset LLVM_PROFILE_FILE

# merge the profiles of every process
"${LLVM_PROFDATA}" merge -sparse "${PROFILE_DIRECTORY}"/*.profraw -o "${PROFILE_DATA}"

# list the measured programs, the test executable first
objects=("${BUILD_DIRECTORY}/netcom_test")
for program in "${BUILD_DIRECTORY}"/netcom_*_*; do
    if [[ -x "${program}" && -f "${program}" ]]; then
        objects+=("-object" "${program}")
    fi
done

# report every own source and write the HTML report
"${LLVM_COV}" report "${objects[@]}" -instr-profile="${PROFILE_DATA}" -ignore-filename-regex="${IGNORED_FILES}"
"${LLVM_COV}" show "${objects[@]}" -instr-profile="${PROFILE_DATA}" -ignore-filename-regex="${IGNORED_FILES}" \
    -format=html -output-dir="${BUILD_DIRECTORY}/coverage" > /dev/null

# sum the lines per library directory and check them against the floors of docs/OVERVIEW.md
"${LLVM_COV}" export "${objects[@]}" -instr-profile="${PROFILE_DATA}" -ignore-filename-regex="${IGNORED_FILES}" \
    -summary-only > "${BUILD_DIRECTORY}/coverage.json"
python3 - "${BUILD_DIRECTORY}/coverage.json" "${SOURCE_DIRECTORY}" << 'COVERAGE_CHECK'
import json
import os
import re
import sys

# sum the covered and the counted lines of every library directory
coverage_file, source_directory = sys.argv[1], sys.argv[2]
with open(coverage_file, encoding='utf-8') as report:
    files = json.load(report)['data'][0]['files']
directories = {}
for entry in files:
    path = os.path.relpath(entry['filename'], source_directory).replace(os.sep, '/')
    match = re.match(r'^(apps/[a-z]+|core|message|transport|security|patterns)/', path)
    if match is None:
        continue
    lines = entry['summary']['lines']
    covered, count = directories.get(match.group(1), (0, 0))
    directories[match.group(1)] = (covered + lines['covered'], count + lines['count'])
for directory, (covered, count) in sorted(directories.items()):
    print('coverage %-16s %6.1f %% of %d lines' % (directory, 100.0 * covered / max(count, 1), count))

# read the floors of the table, none before the table exists
overview_path = os.path.join(source_directory, 'docs', 'OVERVIEW.md')
floors = {}
in_table = False
if os.path.exists(overview_path):
    with open(overview_path, encoding='utf-8') as overview:
        for line in overview:
            if re.match(r'^#+ .*Coverage floors', line, re.IGNORECASE):
                in_table = True
                continue
            if in_table and line.startswith('#'):
                break
            row = re.match(r'^\|\s*([a-z/]+)\s*\|\s*([0-9]+(\.[0-9]+)?)\s*%\s*\|', line)
            if in_table and row is not None:
                floors[row.group(1)] = float(row.group(2))
if not in_table:
    print('coverage floors: none yet, docs/OVERVIEW.md has no Coverage floors table')
    sys.exit(0)

# every library directory with sources must reach its floor
failures = []
for directory, (covered, count) in sorted(directories.items()):
    percent = 100.0 * covered / max(count, 1)
    if directory not in floors and directory.startswith('apps/'):
        continue
    if directory not in floors:
        failures.append('%s has no floor in docs/OVERVIEW.md' % directory)
    elif percent < floors[directory]:
        failures.append('%s at %.1f %% is below its floor of %.1f %%' % (directory, percent, floors[directory]))
for failure in failures:
    print('coverage failed: %s' % failure, file=sys.stderr)
if failures:
    sys.exit(1)
library_count = sum(1 for directory in directories if not directory.startswith('apps/'))
print('coverage passed: %d library directories at or above their floors' % library_count)
COVERAGE_CHECK
