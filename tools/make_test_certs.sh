#!/bin/bash

#
# make_test_certs.sh
#
# Write a throw-away certificate authority and a server certificate for the wss:// tests and example 48 with openssl.
#
# The directory gets ca.pem, the certificate of the authority that a client trusts, server.pem and server.key, the
# certificate and the key of the server for the names localhost and 127.0.0.1, signed by that authority, and
# other-ca.pem, a second authority that signed nothing the server has, for the case of an untrusted certificate.
# The keys are P-256 keys without a pass phrase, the certificates are valid for DAYS days. Files that are still valid
# for one more day are left as they are, so every configure of the TLS test build can call the script.
# Nothing it writes belongs into the repository: the keys are for tests on the loopback interface only.
#
# usage: tools/make_test_certs.sh [--out-dir DIR] [--days N]
#

set -euo pipefail

# settings with overridable defaults
SOURCE_DIRECTORY="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
readonly SOURCE_DIRECTORY
OUTPUT_DIRECTORY="${SOURCE_DIRECTORY}/build-wss/test-certs"
VALID_DAYS=30
readonly CURVE_NAME="prime256v1"
readonly SERVER_NAMES="DNS:localhost,IP:127.0.0.1"
readonly SECONDS_PER_DAY=86400

# print the usage text
print_usage() {
    echo "usage: tools/make_test_certs.sh [--out-dir DIR] [--days N]"
    echo "  --out-dir DIR  directory of ca.pem, server.pem, server.key and other-ca.pem (default ${OUTPUT_DIRECTORY})"
    echo "  --days N       days that the certificates are valid (default ${VALID_DAYS})"
    echo "  the server certificate names ${SERVER_NAMES}, a file that is valid for one more day is kept"
}

# parse the arguments
while [[ $# -gt 0 ]]; do
    case "$1" in
        --out-dir|--days)
            if [[ $# -lt 2 ]]; then
                echo "missing value of $1" >&2
                print_usage >&2
                exit 64
            fi
            if [[ "$1" == "--out-dir" ]]; then
                OUTPUT_DIRECTORY="$2"
            elif [[ "$2" =~ ^[1-9][0-9]{0,3}$ ]]; then
                VALID_DAYS="$2"
            else
                echo "--days needs a number from 1 to 9999, not $2" >&2
                print_usage >&2
                exit 64
            fi
            shift 2
            ;;
        --help) print_usage; exit 0 ;;
        *) echo "unknown option: $1" >&2; print_usage >&2; exit 64 ;;
    esac
done
readonly OUTPUT_DIRECTORY VALID_DAYS

# openssl writes the keys and the certificates
if ! command -v openssl > /dev/null; then
    echo "openssl is missing, install it with: sudo apt install openssl" >&2
    exit 1
fi

# keep certificates that are still valid tomorrow
is_valid_tomorrow() {
    local certificate="$1"
    [[ -f "${certificate}" ]] && openssl x509 -in "${certificate}" -noout -checkend "${SECONDS_PER_DAY}" > /dev/null
}
if is_valid_tomorrow "${OUTPUT_DIRECTORY}/ca.pem" && is_valid_tomorrow "${OUTPUT_DIRECTORY}/server.pem" \
        && is_valid_tomorrow "${OUTPUT_DIRECTORY}/other-ca.pem" && [[ -f "${OUTPUT_DIRECTORY}/server.key" ]]; then
    echo "certificates in ${OUTPUT_DIRECTORY} are valid for one more day, kept"
    exit 0
fi
mkdir -p "${OUTPUT_DIRECTORY}"
WORK_DIRECTORY="$(mktemp -d "${OUTPUT_DIRECTORY}/work.XXXXXX")"
readonly WORK_DIRECTORY
trap 'rm -rf "${WORK_DIRECTORY}"' EXIT

# a configuration of its own, the one of the system may add extensions twice, which makes a certificate invalid
printf '[req]\ndistinguished_name = name\nprompt = no\n[name]\nCN = netcom\n[authority]\n%s\n%s\n%s\n' \
    'basicConstraints = critical,CA:TRUE' 'keyUsage = critical,keyCertSign,cRLSign' 'subjectKeyIdentifier = hash' \
    > "${WORK_DIRECTORY}/openssl.cnf"

# write an authority: a self-signed certificate that may sign others
make_authority() {
    local name="$1"
    local common_name="$2"
    openssl req -config "${WORK_DIRECTORY}/openssl.cnf" -extensions authority -x509 -newkey ec \
        -pkeyopt "ec_paramgen_curve:${CURVE_NAME}" -nodes -days "${VALID_DAYS}" -subj "/CN=${common_name}" \
        -keyout "${WORK_DIRECTORY}/${name}.key" -out "${WORK_DIRECTORY}/${name}.pem" 2> /dev/null
}
make_authority ca "netcom test authority"
make_authority other-ca "netcom other test authority"

# write the server key and its certificate, signed by the first authority, with the names in subjectAltName
printf 'basicConstraints=CA:FALSE\nkeyUsage=critical,digitalSignature\nextendedKeyUsage=serverAuth\n' \
    > "${WORK_DIRECTORY}/server.ext"
printf 'subjectAltName=%s\n' "${SERVER_NAMES}" >> "${WORK_DIRECTORY}/server.ext"
openssl req -config "${WORK_DIRECTORY}/openssl.cnf" -newkey ec -pkeyopt "ec_paramgen_curve:${CURVE_NAME}" -nodes \
    -subj "/CN=localhost" \
    -keyout "${WORK_DIRECTORY}/server.key" -out "${WORK_DIRECTORY}/server.csr" 2> /dev/null
openssl x509 -req -in "${WORK_DIRECTORY}/server.csr" -CA "${WORK_DIRECTORY}/ca.pem" \
    -CAkey "${WORK_DIRECTORY}/ca.key" -CAcreateserial -days "${VALID_DAYS}" \
    -extfile "${WORK_DIRECTORY}/server.ext" -out "${WORK_DIRECTORY}/server.pem" 2> /dev/null
openssl verify -CAfile "${WORK_DIRECTORY}/ca.pem" "${WORK_DIRECTORY}/server.pem" > /dev/null

# expose the four files, the keys of the authorities stay in the work directory and go with it
for file in ca.pem server.pem server.key other-ca.pem; do
    install -m 600 "${WORK_DIRECTORY}/${file}" "${OUTPUT_DIRECTORY}/${file}"
done
echo "certificates in ${OUTPUT_DIRECTORY}: ca.pem, server.pem and server.key for ${SERVER_NAMES}, other-ca.pem;" \
    "valid for ${VALID_DAYS} days"
