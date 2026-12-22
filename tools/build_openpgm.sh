#!/bin/bash

#
# build_openpgm.sh
#
# Build OpenPGM from its pinned submodule and install it into the build directory of the PGM test build.
#
# The sources of dep/openpgm/openpgm/pgm are copied into BUILD/openpgm-source first, so the autotools never write into
# the submodule. The release tag ships only openpgm-5.2.pc.in although its configure script writes openpgm-5.3.pc, so
# the script writes openpgm-5.3.pc.in into the copy. OpenPGM is built as a static library with position-independent
# code and installed into BUILD/openpgm, where the NETCOM_TEST_PGM block of CMakeLists.txt finds it with pkg-config.
# DISABLE_REUSEPORT makes the epgm sockets share their UDP port with SO_REUSEADDR: with SO_REUSEPORT the kernel hashes
# each unicast NAK to one of the sockets of the host, so a PUB beside a SUB on one host misses the NAKs of whole runs.
# A build directory whose OpenPGM was built from the same commit with the same flags is left as it is.
# It needs perl, autoconf, automake, libtool and make on the path.
#
# usage: tools/build_openpgm.sh [--build-dir DIR]
#

set -euo pipefail

# settings with overridable defaults
SOURCE_DIRECTORY="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
readonly SOURCE_DIRECTORY
BUILD_DIRECTORY="${BUILD_DIRECTORY:-${SOURCE_DIRECTORY}/build-pgm}"
readonly JOBS="${JOBS:-${CMAKE_BUILD_PARALLEL_LEVEL:-$(nproc)}}"
readonly OPENPGM_SOURCE="${SOURCE_DIRECTORY}/dep/openpgm/openpgm/pgm"
readonly OPENPGM_FLAGS="-DDISABLE_REUSEPORT"

# print the usage text
print_usage() {
    echo "usage: tools/build_openpgm.sh [--build-dir DIR]"
    echo "  --build-dir DIR  build directory of the PGM test build (default ${BUILD_DIRECTORY})"
    echo "  JOBS sets the build jobs (default ${JOBS}: CMAKE_BUILD_PARALLEL_LEVEL, else the processor count)"
}

# parse the arguments
while [[ $# -gt 0 ]]; do
    case "$1" in
        --build-dir)
            if [[ $# -lt 2 ]]; then
                echo "missing value of --build-dir" >&2
                print_usage >&2
                exit 64
            fi
            BUILD_DIRECTORY="$2"
            shift 2
            ;;
        --help) print_usage; exit 0 ;;
        *) echo "unknown option: $1" >&2; print_usage >&2; exit 64 ;;
    esac
done
mkdir -p "${BUILD_DIRECTORY}"
BUILD_DIRECTORY="$(cd "${BUILD_DIRECTORY}" && pwd)"
readonly BUILD_DIRECTORY
readonly COPY_DIRECTORY="${BUILD_DIRECTORY}/openpgm-source"
readonly PREFIX_DIRECTORY="${BUILD_DIRECTORY}/openpgm"
readonly PACKAGE_FILE="${PREFIX_DIRECTORY}/lib/pkgconfig/openpgm-5.3.pc"
readonly BUILD_KEY_FILE="${PREFIX_DIRECTORY}/build-key"

# check the submodule and the tools
if [[ ! -f "${OPENPGM_SOURCE}/configure.ac" ]]; then
    echo "${OPENPGM_SOURCE} is empty, run: git submodule update --init dep/openpgm" >&2
    exit 1
fi
for tool in perl autoconf autoheader aclocal automake libtoolize make; do
    if ! command -v "${tool}" > /dev/null; then
        echo "${tool} is not found, OpenPGM builds with perl, autoconf, automake, libtool and make" >&2
        exit 1
    fi
done

# leave an OpenPGM of the same commit and flags as it is
COMMIT="$(git -C "${SOURCE_DIRECTORY}/dep/openpgm" rev-parse HEAD)"
readonly COMMIT
readonly BUILD_KEY="${COMMIT} ${OPENPGM_FLAGS}"
if [[ -f "${PACKAGE_FILE}" && -f "${BUILD_KEY_FILE}" && "$(cat "${BUILD_KEY_FILE}")" == "${BUILD_KEY}" ]]; then
    echo "OpenPGM ${COMMIT:0:12} is installed in ${PREFIX_DIRECTORY}"
    exit 0
fi

# copy the sources and write the missing package file template
echo "copy OpenPGM ${COMMIT:0:12} into ${COPY_DIRECTORY}"
rm -rf "${COPY_DIRECTORY}" "${PREFIX_DIRECTORY}"
mkdir -p "${COPY_DIRECTORY}"
cp -R "${OPENPGM_SOURCE}/." "${COPY_DIRECTORY}/"
cp "${COPY_DIRECTORY}/openpgm-5.2.pc.in" "${COPY_DIRECTORY}/openpgm-5.3.pc.in"

# generate the build scripts as bootstrap.sh of OpenPGM does
cd "${COPY_DIRECTORY}"
libtoolize --force --copy
aclocal
autoheader
automake --copy --add-missing
autoconf

# build and install the static library
CPPFLAGS="${OPENPGM_FLAGS}" ./configure --prefix="${PREFIX_DIRECTORY}" --disable-shared --enable-static --with-pic
make -j "${JOBS}"
make install
echo "${BUILD_KEY}" > "${BUILD_KEY_FILE}"
echo "OpenPGM ${COMMIT:0:12} is installed in ${PREFIX_DIRECTORY}"
