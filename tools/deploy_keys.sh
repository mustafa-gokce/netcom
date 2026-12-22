#!/bin/bash

#
# deploy_keys.sh
#
# Install the key files of a netcom service from a source directory into its key directory with owner-only permissions.
#
# The library never changes permissions, so the deploy step does: the key directory gets 700, every secret key file
# (NAME.key_secret) and every ticket key file 600, every public key file (NAME.key) 644, all owned by the user that runs
# the script. An existing file is replaced only with --replace, the old one is kept as NAME.key_secret.previous until the
# rotation is over (docs/SECURITY.md, key rotation). A secret key in the source directory with any group or other
# permission is refused, it may have leaked. The script prints one line per installed file and never prints a key.
# Every check runs before the first file is written, so a refusal leaves the key directory as it was. A target that
# already holds the same bytes is only tightened, so a second run changes nothing and keeps the previous secret.
#
# exit codes: 0 done, 1 the file system ignores the permissions, 64 wrong usage, 66 source or key file missing,
#             73 target differs without --replace or is not a plain file, 77 secret key of the source open to others
#
# usage: tools/deploy_keys.sh SOURCE_DIRECTORY KEY_DIRECTORY [--name NAME ...] [--ticket-key FILE] [--replace]
#

set -euo pipefail

# print the usage text
print_usage() {
    echo "usage: tools/deploy_keys.sh SOURCE_DIRECTORY KEY_DIRECTORY [--name NAME ...] [--ticket-key FILE] [--replace]"
    echo "  SOURCE_DIRECTORY  directory with the generated key files, such as the output of netcom_cli keygen"
    echo "  KEY_DIRECTORY     key directory of the service, created with 700 when it does not exist"
    echo "  --name NAME       key pair to install, such as arena_room, repeatable (default every pair of the source)"
    echo "  --ticket-key FILE ticket key file to install with 600 as well"
    echo "  --replace         replace existing files and keep the old secret key as NAME.key_secret.previous"
}

# parse the arguments
SOURCE_KEY_DIRECTORY=""
TARGET_KEY_DIRECTORY=""
NAMES=()
TICKET_KEY_FILE=""
REPLACE="false"
while [[ $# -gt 0 ]]; do
    case "$1" in
        --help) print_usage; exit 0 ;;
        --name) NAMES+=("${2:-}"); shift 2 || { print_usage >&2; exit 64; } ;;
        --ticket-key) TICKET_KEY_FILE="${2:-}"; shift 2 || { print_usage >&2; exit 64; } ;;
        --replace) REPLACE="true"; shift ;;
        -*) echo "unknown option: $1" >&2; print_usage >&2; exit 64 ;;
        *)
            if [[ -z "${SOURCE_KEY_DIRECTORY}" ]]; then
                SOURCE_KEY_DIRECTORY="$1"
            elif [[ -z "${TARGET_KEY_DIRECTORY}" ]]; then
                TARGET_KEY_DIRECTORY="$1"
            else
                echo "unexpected argument: $1" >&2
                print_usage >&2
                exit 64
            fi
            shift
            ;;
    esac
done
if [[ -z "${SOURCE_KEY_DIRECTORY}" || -z "${TARGET_KEY_DIRECTORY}" ]]; then
    echo "SOURCE_DIRECTORY and KEY_DIRECTORY are needed" >&2
    print_usage >&2
    exit 64
fi
readonly SOURCE_KEY_DIRECTORY TARGET_KEY_DIRECTORY TICKET_KEY_FILE REPLACE

# settings
readonly DIRECTORY_MODE="700"
readonly SECRET_MODE="600"
readonly PUBLIC_MODE="644"
readonly SECRET_SUFFIX=".key_secret"
readonly PUBLIC_SUFFIX=".key"
readonly PREVIOUS_SUFFIX=".previous"

# print an error line to the standard error
fail() {
    local code="$1"
    shift
    echo "deploy_keys: $*" >&2
    exit "${code}"
}

# get the permissions of a file as octal digits, GNU stat first and the BSD form second
get_mode() {
    stat -c '%a' "$1" 2>/dev/null || stat -f '%Lp' "$1"
}

# get whether a name is made of letters, digits, minus and underscore only, so it can not leave the directory
get_name_valid() {
    [[ "$1" =~ ^[A-Za-z0-9_-]+$ ]]
}

# refuse a secret file of the source that is missing, not a plain file or readable by others
check_secret_source() {
    local path="$1"
    if [[ -L "${path}" || ! -f "${path}" ]]; then
        fail 66 "secret key file is missing or not a plain file: ${path}"
    fi
    local mode
    mode="$(get_mode "${path}")"
    # the group and other digits must be zero: a leaked key is replaced, never installed
    if (( (8#${mode} & 8#077) != 0 )); then
        fail 77 "secret key file is open to others (${mode}), generate a new pair: ${path}"
    fi
}

# get whether the target of an install already holds the bytes of its source
get_same_bytes() {
    [[ -f "$2" ]] && cmp -s "$1" "$2"
}

# create the temporary file of an install next to its target, so the final rename never crosses a file system
make_temporary_file() {
    mktemp "${TARGET_KEY_DIRECTORY}/.deploy.XXXXXX"
}

# install one file: copy to a temporary file, set the mode, keep the old secret as previous when asked, rename into place
install_file() {
    local source_path="$1"
    local target_name="$2"
    local mode="$3"
    local keep_previous="$4"
    local target_path="${TARGET_KEY_DIRECTORY}/${target_name}"

    # a target with the same bytes is only tightened, so a second run keeps the previous secret of a rotation
    if get_same_bytes "${source_path}" "${target_path}"; then
        chmod "${mode}" "${target_path}"
        echo "unchanged ${target_name} ${mode}"
        return
    fi
    local temporary_path
    temporary_path="$(make_temporary_file)"
    TEMPORARY_FILES+=("${temporary_path}")
    cat "${source_path}" > "${temporary_path}"
    chmod "${mode}" "${temporary_path}"

    # the old secret stays as NAME.key_secret.previous until the rotation is over
    if [[ -f "${target_path}" && "${keep_previous}" == "true" ]]; then
        local previous_path="${target_path}${PREVIOUS_SUFFIX}"
        local previous_temporary
        previous_temporary="$(make_temporary_file)"
        TEMPORARY_FILES+=("${previous_temporary}")
        cat "${target_path}" > "${previous_temporary}"
        chmod "${SECRET_MODE}" "${previous_temporary}"
        mv -f "${previous_temporary}" "${previous_path}"
        echo "kept ${target_name}${PREVIOUS_SUFFIX} ${SECRET_MODE}"
    fi
    mv -f "${temporary_path}" "${target_path}"
    echo "installed ${target_name} ${mode}"
}

# remove the temporary files that an interrupted run left behind
TEMPORARY_FILES=()
cleanup() {
    local temporary
    for temporary in "${TEMPORARY_FILES[@]+"${TEMPORARY_FILES[@]}"}"; do
        rm -f "${temporary}"
    done
}
trap cleanup EXIT

# the source must be a directory that is not the key directory
if [[ ! -d "${SOURCE_KEY_DIRECTORY}" ]]; then
    fail 66 "source directory does not exist: ${SOURCE_KEY_DIRECTORY}"
fi
if [[ -d "${TARGET_KEY_DIRECTORY}" \
    && "$(cd "${SOURCE_KEY_DIRECTORY}" && pwd -P)" == "$(cd "${TARGET_KEY_DIRECTORY}" && pwd -P)" ]]; then
    fail 64 "source directory and key directory are the same directory"
fi

# find the key pairs of the source when no name is given: every secret key file is a pair
if [[ ${#NAMES[@]} -eq 0 ]]; then
    for candidate in "${SOURCE_KEY_DIRECTORY}"/*"${SECRET_SUFFIX}"; do
        if [[ -e "${candidate}" ]]; then
            candidate="${candidate##*/}"
            NAMES+=("${candidate%"${SECRET_SUFFIX}"}")
        fi
    done
fi
if [[ ${#NAMES[@]} -eq 0 && -z "${TICKET_KEY_FILE}" ]]; then
    fail 66 "no key pair found in ${SOURCE_KEY_DIRECTORY}"
fi

# check every file before the first one is written
PLAN=()
for name in "${NAMES[@]+"${NAMES[@]}"}"; do
    if ! get_name_valid "${name}"; then
        fail 64 "name holds a character outside letters, digits, minus and underscore: ${name}"
    fi
    check_secret_source "${SOURCE_KEY_DIRECTORY}/${name}${SECRET_SUFFIX}"
    PLAN+=("${SOURCE_KEY_DIRECTORY}/${name}${SECRET_SUFFIX}|${name}${SECRET_SUFFIX}|${SECRET_MODE}|true")
    public_path="${SOURCE_KEY_DIRECTORY}/${name}${PUBLIC_SUFFIX}"
    if [[ -L "${public_path}" || ! -f "${public_path}" ]]; then
        fail 66 "public key file is missing or not a plain file: ${public_path}"
    fi
    PLAN+=("${public_path}|${name}${PUBLIC_SUFFIX}|${PUBLIC_MODE}|false")
done
if [[ -n "${TICKET_KEY_FILE}" ]]; then
    check_secret_source "${TICKET_KEY_FILE}"
    PLAN+=("${TICKET_KEY_FILE}|${TICKET_KEY_FILE##*/}|${SECRET_MODE}|true")
fi
for entry in "${PLAN[@]}"; do
    IFS='|' read -r source_path target_name _ _ <<< "${entry}"
    target_path="${TARGET_KEY_DIRECTORY}/${target_name}"
    if [[ -L "${target_path}" || ( -e "${target_path}" && ! -f "${target_path}" ) ]]; then
        fail 73 "${target_name} in ${TARGET_KEY_DIRECTORY} is not a plain file"
    fi
    if [[ -e "${target_path}" && "${REPLACE}" != "true" ]] \
        && ! get_same_bytes "${source_path}" "${target_path}"; then
        fail 73 "${target_name} exists in ${TARGET_KEY_DIRECTORY} with other bytes, use --replace to rotate it"
    fi
done

# create the key directory owner-only, an existing one is tightened
if [[ ! -d "${TARGET_KEY_DIRECTORY}" ]]; then
    (umask 077 && mkdir -p "${TARGET_KEY_DIRECTORY}")
fi
chmod "${DIRECTORY_MODE}" "${TARGET_KEY_DIRECTORY}"
umask 077

# install the files, secret keys first
for entry in "${PLAN[@]}"; do
    IFS='|' read -r source_path target_name mode keep_previous <<< "${entry}"
    install_file "${source_path}" "${target_name}" "${mode}" "${keep_previous}"
done

# check the permissions that the install left, a file system that ignores chmod is an error
check_mode() {
    local path="$1"
    local expected="$2"
    local mode
    mode="$(get_mode "${path}")"
    if [[ "${mode}" != "${expected}" ]]; then
        fail 1 "permissions of ${path##*/} are ${mode}, expected ${expected}: the file system ignores chmod"
    fi
}
check_mode "${TARGET_KEY_DIRECTORY}" "${DIRECTORY_MODE}"
for entry in "${PLAN[@]}"; do
    IFS='|' read -r _ target_name mode _ <<< "${entry}"
    check_mode "${TARGET_KEY_DIRECTORY}/${target_name}" "${mode}"
done
