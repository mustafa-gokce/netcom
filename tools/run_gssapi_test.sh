#!/bin/bash

#
# run_gssapi_test.sh
#
# Build libzmq with GSSAPI through its autotools and run its own GSSAPI test against a throw-away Kerberos realm.
#
# The CMake build of libzmq 4.3.5 has no GSSAPI switch, so the script copies dep/libzmq into BUILD/libzmq-gssapi
# (without writing into the submodule), runs autogen.sh and configure --with-libgssapi_krb5 and builds the test
# tests/test_security_gssapi. The realm exists only in BUILD/kerberos: its krb5.conf and kdc.conf, a database made with
# kdb5_util, the service principal zmqtest2/<host> that the test expects with a random key in a keytab, and a KDC of
# the current user on 127.0.0.1 and KDC_PORT. KRB5_CONFIG points the test at that realm, so the system configuration
# and its keytabs stay untouched; the KDC is stopped on exit. The counts of the test end the output.
# The script expects the result of the pinned libzmq: four cases pass and test_unauth_creds fails, because the GSSAPI
# server of libzmq 4.3.5 reads the ZAP reply but never acts on a denial (src/gssapi_server.cpp), so the message of an
# unauthorised peer arrives. Any other result, the fix of a newer pin included, fails the script.
# It needs the Kerberos KDC and admin tools (krb5kdc, kdb5_util, kadmin.local), the krb5-gssapi development files,
# autoconf, automake, libtool, pkg-config and make; CI installs them, and the gssapi job runs this script.
#
# usage: tools/run_gssapi_test.sh [--build-dir DIR]
#

set -euo pipefail

# settings with overridable defaults
SOURCE_DIRECTORY="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
readonly SOURCE_DIRECTORY
BUILD_DIRECTORY="${BUILD_DIRECTORY:-${SOURCE_DIRECTORY}/build-gssapi}"
readonly JOBS="${JOBS:-${CMAKE_BUILD_PARALLEL_LEVEL:-$(nproc)}}"
readonly KDC_PORT="${KDC_PORT:-28088}"
readonly REALM="GSSAPI.NETCOM.TEST"
readonly SERVICE_NAME="zmqtest2"

# print the usage text
print_usage() {
    echo "usage: tools/run_gssapi_test.sh [--build-dir DIR]"
    echo "  --build-dir DIR  build directory of libzmq and of the realm (default ${BUILD_DIRECTORY})"
    echo "  KDC_PORT sets the port of the throw-away KDC on 127.0.0.1 (default ${KDC_PORT})"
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
readonly COPY_DIRECTORY="${BUILD_DIRECTORY}/libzmq-gssapi"
readonly REALM_DIRECTORY="${BUILD_DIRECTORY}/kerberos"

# find a tool on the path or in the system directories of the Kerberos server tools
find_tool() {
    local tool="$1"
    local directory
    if command -v "${tool}" > /dev/null; then
        command -v "${tool}"
        return 0
    fi
    for directory in /usr/sbin /usr/local/sbin /sbin; do
        if [[ -x "${directory}/${tool}" ]]; then
            echo "${directory}/${tool}"
            return 0
        fi
    done
    echo "${tool} is not found, the test needs the Kerberos KDC and admin tools" >&2
    return 1
}
KDC_PROGRAM="$(find_tool krb5kdc)"
readonly KDC_PROGRAM
KDB_PROGRAM="$(find_tool kdb5_util)"
readonly KDB_PROGRAM
KADMIN_PROGRAM="$(find_tool kadmin.local)"
readonly KADMIN_PROGRAM
for tool in autoconf automake libtoolize pkg-config make; do
    if ! command -v "${tool}" > /dev/null; then
        echo "${tool} is not found, libzmq builds with autoconf, automake, libtool, pkg-config and make" >&2
        exit 1
    fi
done
if ! pkg-config --exists krb5-gssapi; then
    echo "pkg-config does not find krb5-gssapi, install the Kerberos development files" >&2
    exit 1
fi

# copy libzmq without its git link and build its GSSAPI test with autotools
echo "copy libzmq into ${COPY_DIRECTORY}"
rm -rf "${COPY_DIRECTORY}"
mkdir -p "${COPY_DIRECTORY}"
tar -C "${SOURCE_DIRECTORY}/dep/libzmq" --exclude=.git -cf - . | tar -C "${COPY_DIRECTORY}" -xf -
cd "${COPY_DIRECTORY}"
./autogen.sh
./configure --with-libgssapi_krb5 --without-docs --disable-shared
make -j "${JOBS}" tests/test_security_gssapi

# write the configuration of the throw-away realm, the KDC answers only on the loopback address
HOST_NAME="$(hostname | tr '[:upper:]' '[:lower:]')"
readonly HOST_NAME
readonly PRINCIPAL="${SERVICE_NAME}/${HOST_NAME}@${REALM}"
readonly KEYTAB_FILE="${REALM_DIRECTORY}/${SERVICE_NAME}.keytab"
rm -rf "${REALM_DIRECTORY}"
mkdir -p "${REALM_DIRECTORY}"
chmod 700 "${REALM_DIRECTORY}"
export KRB5_CONFIG="${REALM_DIRECTORY}/krb5.conf"
export KRB5_KDC_PROFILE="${REALM_DIRECTORY}/kdc.conf"
cat > "${KRB5_CONFIG}" << KRB5_CONFIGURATION
[libdefaults]
    default_realm = ${REALM}
    dns_lookup_kdc = false
    dns_lookup_realm = false
    dns_canonicalize_hostname = false
    rdns = false
    qualify_shortname = ""

[realms]
    ${REALM} = {
        kdc = 127.0.0.1:${KDC_PORT}
    }

[domain_realm]
    ${HOST_NAME} = ${REALM}
KRB5_CONFIGURATION
cat > "${KRB5_KDC_PROFILE}" << KDC_CONFIGURATION
[kdcdefaults]
    kdc_listen = 127.0.0.1:${KDC_PORT}
    kdc_tcp_listen = 127.0.0.1:${KDC_PORT}

[realms]
    ${REALM} = {
        database_name = ${REALM_DIRECTORY}/principal
        key_stash_file = ${REALM_DIRECTORY}/stash
        acl_file = ${REALM_DIRECTORY}/kadm5.acl
        kdc_listen = 127.0.0.1:${KDC_PORT}
        kdc_tcp_listen = 127.0.0.1:${KDC_PORT}
    }

[logging]
    kdc = FILE:${REALM_DIRECTORY}/kdc.log
KDC_CONFIGURATION
touch "${REALM_DIRECTORY}/kadm5.acl"

# create the database and the service principal with a random key in a keytab of the build directory
MASTER_PASSWORD="$(head -c 24 /dev/urandom | od -An -tx1 | tr -d ' \n')"
readonly MASTER_PASSWORD
"${KDB_PROGRAM}" -r "${REALM}" create -s -P "${MASTER_PASSWORD}" > /dev/null
"${KADMIN_PROGRAM}" -r "${REALM}" -q "addprinc -randkey ${PRINCIPAL}" > /dev/null
"${KADMIN_PROGRAM}" -r "${REALM}" -q "ktadd -k ${KEYTAB_FILE} ${PRINCIPAL}" > /dev/null
echo "realm ${REALM} with ${PRINCIPAL} in ${REALM_DIRECTORY}"

# start the KDC of the realm and stop it on exit
"${KDC_PROGRAM}" -n -r "${REALM}" &
KDC_PROCESS=$!
readonly KDC_PROCESS
stop_kdc() {
    kill "${KDC_PROCESS}" 2> /dev/null || true
    wait "${KDC_PROCESS}" 2> /dev/null || true
}
trap stop_kdc EXIT
for _ in $(seq 1 50); do
    if grep -q "commencing operation" "${REALM_DIRECTORY}/kdc.log" 2> /dev/null; then
        break
    fi
    sleep 0.1
done

# run the GSSAPI test of libzmq with the keytab for the server and the client role, it fails while the fault is there
export KRB5_KTNAME="FILE:${KEYTAB_FILE}"
export KRB5_CLIENT_KTNAME="FILE:${KEYTAB_FILE}"
TEST_STATUS=0
TEST_OUTPUT="$(./tests/test_security_gssapi 2>&1)" || TEST_STATUS=$?
readonly TEST_OUTPUT TEST_STATUS
echo "${TEST_OUTPUT}"

# compare each case and the counts with the result of the pinned libzmq
EXPECTED_RESULTS=(test_valid_creds:PASS test_null_creds:PASS test_plain_creds:PASS test_vanilla_socket:PASS
    test_unauth_creds:FAIL)
readonly EXPECTED_RESULTS
for result in "${EXPECTED_RESULTS[@]}"; do
    if ! grep -q ":${result}" <<< "${TEST_OUTPUT}"; then
        echo "unexpected result of the GSSAPI test of libzmq: no ${result}" >&2
        exit 1
    fi
done
if [[ "${TEST_STATUS}" -eq 0 ]] || ! grep -q '^5 Tests 1 Failures 0 Ignored' <<< "${TEST_OUTPUT}"; then
    echo "unexpected counts of the GSSAPI test of libzmq: not 5 tests with the 1 known failure" >&2
    exit 1
fi
echo "GSSAPI test of libzmq: 4 cases pass, test_unauth_creds fails as expected: a ZAP denial does not stop the peer"
