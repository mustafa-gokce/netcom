"""Write the golden files and the fuzz seeds of the ledger messages with the reference MessagePack implementation.

    python3 tools/ledger_reference.py --self-test
    python3 tools/ledger_reference.py --golden DIRECTORY      (tests/test_data/ledger/*.msgpack)
    python3 tools/ledger_reference.py --corpus DIRECTORY      (fuzz/corpus/ledger_messages/)
    python3 tools/ledger_reference.py --repository DIRECTORY  (both below the root of a repository)
    python3 tools/ledger_reference.py --list

The layouts are the ledger chapter of docs/PROTOCOL.md: every message is an array of its fields in wire order, money is
the extension type 1 of 11 bytes (the amount in minor units as a big-endian int64, then the three ASCII letters of the
currency code), times are the timestamp extension -1. The bytes come from tools/msgpack_reference.py, which shares no
code with msgpack-c, so tests/test_LedgerMessages.cpp compares the C++ encoder with an independent one.
A seed of fuzz/fuzz_LedgerMessages.cpp starts with the two bytes of the message type, big-endian, then the body.
A file is written only when its bytes changed.
"""

import argparse
import os
import struct
import sys

# the reference tool is next to this one, the import shares no code with msgpack-c
TOOLS_DIRECTORY = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, TOOLS_DIRECTORY)

import msgpack_reference as reference  # noqa: E402

# directories of the golden files and of the seeds below the root of a repository
GOLDEN_SUBDIRECTORY = os.path.join('tests', 'test_data', 'ledger')
CORPUS_SUBDIRECTORY = os.path.join('fuzz', 'corpus', 'ledger_messages')

# largest seed: the two bytes of the message type and a body of 4095 bytes, one more than libFuzzer's default
MAXIMUM_SEED_SIZE = 4097

# extension type of money, core/include/Definitions.h
MONEY_EXTENSION_TYPE = 1

# message types of apps/ledger/include/LedgerDefinitions.h; the audit entry has no type on the wire, the fuzz target
# uses 0x0100, the first value of the range, for its body
AUDIT_ENTRY_FUZZ_TYPE = 0x0100
MESSAGE_TYPES = {
    'login_request': 0x0101, 'login_response': 0x0102, 'open_account_request': 0x0103, 'deposit_request': 0x0105,
    'withdraw_request': 0x0107, 'transfer_request': 0x0109, 'entry_response': 0x010A, 'balance_request': 0x010B,
    'balance_response': 0x010C, 'statement_request': 0x010D, 'statement_response': 0x010E, 'hold_request': 0x010F,
    'credit_request': 0x0111, 'settle_request': 0x0113, 'reverse_request': 0x0115, 'audit_range_request': 0x0117,
    'audit_range_response': 0x0118, 'audit_record': 0x0119, 'audit_head': 0x011A, 'audit_entry': AUDIT_ENTRY_FUZZ_TYPE,
}

# ledger status values of docs/PROTOCOL.md section 10.1 that the golden files use
ACCEPTED = 1
INSUFFICIENT_FUNDS = 2
INVALID_CREDENTIALS = 17

# entry kinds of section 10.2
KIND_OPEN = 1
KIND_DEPOSIT = 2
KIND_TRANSFER = 4

# values that tests/test_LedgerMessages.cpp builds again from the same numbers
REQUEST_KEY = bytes(range(0x01, 0x11))
HOLD_KEY = bytes(range(0x11, 0x21))
RECORD_HASH = bytes(range(0x40, 0x60))
SECOND_HASH = bytes(range(0x60, 0x80))
TOKEN = bytes((0xA0 + index) % 256 for index in range(48))
WALL_TIME = 1700000000123
EXPIRY_TIME = 1700000900000
ENVELOPE_REQUEST_ID = 7


def money(amount, code):
    """Return the extension 1: the amount as a big-endian int64, then the three letters of the currency code."""
    return reference.Ext(MONEY_EXTENSION_TYPE, struct.pack('>q', amount) + code.encode('ascii'))


def stamp(milliseconds):
    """Return the timestamp extension -1 of a wall time in milliseconds."""
    return reference.Timestamp(milliseconds // 1000, (milliseconds % 1000) * 1000000)


def statement_line(entry_id, kind, amount, balance, milliseconds):
    """Return one line of a statement."""
    return [entry_id, kind, money(amount, 'EUR'), money(balance, 'EUR'), stamp(milliseconds)]


def audit_entry(kind, account, amount, hold_key, postings, owner):
    """Return the 13 fields of an audit entry of the first shard."""
    return ['shard-0', 7, 42, kind, account, 'EUR', money(amount, 'EUR'), hold_key, postings, stamp(WALL_TIME),
            'insecure', REQUEST_KEY, owner]


def get_bodies():
    """Return the bodies of the golden files as a list of (name, value) in the order of the catalogue."""
    transfer = [REQUEST_KEY, 'alice-main', 'bob-main', money(2500, 'EUR'), TOKEN]
    transfer_entry = audit_entry(KIND_TRANSFER, 'alice-main', 2500, b'',
                                 [['alice-main', -2500], ['bob-main', 2500]], '')
    open_entry = audit_entry(KIND_OPEN, 'alice-main', 10000, b'', [['@external:EUR', -10000], ['alice-main', 10000]],
                             'alice')
    lines = [statement_line(1, KIND_DEPOSIT, 10000, 10000, 1700000000000),
             statement_line(2, KIND_TRANSFER, -2500, 7500, WALL_TIME)]
    return [
        ('login_request', ['alice', 'correct horse battery staple']),
        ('login_response', [ACCEPTED, TOKEN, stamp(EXPIRY_TIME)]),
        ('login_response_refused', [INVALID_CREDENTIALS, b'', stamp(0)]),
        ('open_account_request', [REQUEST_KEY, 'alice-main', money(10000, 'EUR'), TOKEN]),
        ('deposit_request', [REQUEST_KEY, 'alice-main', money(5000, 'EUR'), TOKEN]),
        ('deposit_request_extremes', [REQUEST_KEY, 'alice-main', money((1 << 63) - 1, 'KWD'), TOKEN]),
        ('withdraw_request', [REQUEST_KEY, 'alice-main', money(1500, 'JPY'), TOKEN]),
        ('withdraw_request_negative', [REQUEST_KEY, 'alice-main', money(-1, 'JPY'), b'']),
        ('transfer_request', transfer),
        ('transfer_request_new_writer', transfer + ['memo', 7]),
        ('transfer_request_reordered', [REQUEST_KEY, 'bob-main', 'alice-main', money(2500, 'EUR'), TOKEN]),
        ('entry_response', [ACCEPTED, 42, money(7500, 'EUR')]),
        ('entry_response_refused', [INSUFFICIENT_FUNDS, 0, money(0, 'EUR')]),
        ('entry_response_new_writer', [ACCEPTED, 42, money(7500, 'EUR'), 'fee', money(25, 'EUR')]),
        ('balance_request', ['alice-main', TOKEN]),
        ('balance_response', [ACCEPTED, money(7500, 'EUR'), money(2500, 'EUR')]),
        ('statement_request', ['alice-main', 0, 100, TOKEN]),
        ('statement_request_largest', ['alice-main', (1 << 64) - 1, (1 << 32) - 1, b'']),
        ('statement_response', [ACCEPTED, lines, True]),
        ('statement_response_empty', [ACCEPTED, [], False]),
        ('statement_response_new_writer', [ACCEPTED, [line + ['note'] for line in lines], False, 'cursor']),
        ('hold_request', [REQUEST_KEY, HOLD_KEY, 'alice-main', money(2500, 'EUR'), 'alice']),
        ('credit_request', [REQUEST_KEY, HOLD_KEY, 'bob-main', money(2500, 'EUR')]),
        ('settle_request', [REQUEST_KEY, HOLD_KEY]),
        ('reverse_request', [REQUEST_KEY, HOLD_KEY]),
        ('audit_range_request', [1, 64]),
        ('audit_range_request_largest', [0, (1 << 64) - 1]),
        ('audit_range_response', [ACCEPTED, [[reference.encode(open_entry), SECOND_HASH],
                                             [reference.encode(transfer_entry), RECORD_HASH]], 2]),
        ('audit_record', [reference.encode(transfer_entry), RECORD_HASH]),
        ('audit_head', ['shard-0', 2, RECORD_HASH]),
        ('audit_entry', transfer_entry),
        ('audit_entry_open', open_entry),
        ('audit_entry_hold', audit_entry(5, 'alice-main', 2500, HOLD_KEY, [], '')),
    ]


def get_message_type(name):
    """Return the message type of a golden file: the longest catalogue name that starts its name."""
    matches = [key for key in MESSAGE_TYPES if name == key or name.startswith(key + '_')]
    return MESSAGE_TYPES[max(matches, key=len)]


def get_golden_entries():
    """Return the golden files as (file name, bytes): the bodies and the envelope of the transfer request."""
    entries = [('%s.msgpack' % name, reference.encode(value)) for name, value in get_bodies()]
    body = reference.encode([REQUEST_KEY, 'alice-main', 'bob-main', money(2500, 'EUR'), TOKEN])
    envelope = reference.encode_envelope(reference.ENVELOPE_VERSION, MESSAGE_TYPES['transfer_request'],
                                         ENVELOPE_REQUEST_ID, WALL_TIME, body)
    entries.append(('transfer_request_envelope.msgpack', envelope))
    return entries


def get_hostile_bodies():
    """Return the bodies of the damaged seeds as (name, message type, bytes): each one breaks one rule of section 10."""
    transfer = [REQUEST_KEY, 'alice-main', 'bob-main', money(2500, 'EUR'), TOKEN]

    def with_field(index, value):
        """Return the transfer request with one field replaced."""
        fields = list(transfer)
        fields[index] = value
        return reference.encode(fields)

    transfer_type = MESSAGE_TYPES['transfer_request']
    good = reference.encode(transfer)
    entry = audit_entry(KIND_TRANSFER, 'alice-main', 2500, b'', [['alice-main', -2500], ['bob-main', 2500]], '')
    lines = [statement_line(1, KIND_DEPOSIT, 10000, 10000, 1700000000000)]
    return [
        ('transfer_request_float_amount', transfer_type, with_field(3, 25.0)),
        ('transfer_request_float32_amount', transfer_type, with_field(3, reference.Float32(25.0))),
        ('transfer_request_integer_amount', transfer_type, with_field(3, 2500)),
        ('transfer_request_wrong_extension', transfer_type, with_field(3, reference.Ext(2, bytes(11)))),
        ('transfer_request_short_money', transfer_type, with_field(3, reference.Ext(1, bytes(10)))),
        ('transfer_request_long_money', transfer_type, with_field(3, reference.Ext(1, bytes(12)))),
        ('transfer_request_unknown_currency', transfer_type, with_field(3, money(2500, 'XYZ'))),
        ('transfer_request_lowercase_currency', transfer_type, with_field(3, money(2500, 'eur'))),
        ('transfer_request_short_key', transfer_type, with_field(0, REQUEST_KEY[:15])),
        ('transfer_request_long_key', transfer_type, with_field(0, REQUEST_KEY + b'\x00')),
        ('transfer_request_key_as_string', transfer_type, with_field(0, 'abcdefghijklmnop')),
        ('transfer_request_name_as_integer', transfer_type, with_field(1, 7)),
        ('transfer_request_invalid_utf8', transfer_type, with_field(1, reference.Raw(b'\xa2\xff\xfe', None))),
        ('transfer_request_huge_token', transfer_type, with_field(4, bytes(513))),
        ('transfer_request_missing_token', transfer_type, reference.encode(transfer[:4])),
        ('transfer_request_empty_array', transfer_type, reference.encode([])),
        ('transfer_request_not_an_array', transfer_type, reference.encode({'amount': 2500})),
        ('transfer_request_trailing_byte', transfer_type, good + b'\x00'),
        ('transfer_request_truncated', transfer_type, good[:len(good) - 5]),
        ('transfer_request_array_bomb', transfer_type, b'\xdd\xff\xff\xff\xff'),
        ('transfer_request_moved_amount', transfer_type,
         reference.encode([REQUEST_KEY, transfer[3], 'alice-main', 'bob-main', TOKEN])),
        ('login_request_long_name', MESSAGE_TYPES['login_request'], reference.encode(['u' * 33, 'correct horse'])),
        ('login_response_status_zero', MESSAGE_TYPES['login_response'], reference.encode([0, b'', stamp(0)])),
        ('login_response_status_unknown', MESSAGE_TYPES['login_response'], reference.encode([99, b'', stamp(0)])),
        ('login_response_status_wide', MESSAGE_TYPES['login_response'], reference.encode([257, b'', stamp(0)])),
        ('login_response_status_float', MESSAGE_TYPES['login_response'], reference.encode([1.0, TOKEN, stamp(0)])),
        ('entry_response_negative_id', MESSAGE_TYPES['entry_response'],
         reference.encode([ACCEPTED, -1, money(0, 'EUR')])),
        ('statement_request_wide_count', MESSAGE_TYPES['statement_request'],
         reference.encode(['alice-main', 0, 1 << 32, b''])),
        ('statement_response_unknown_kind', MESSAGE_TYPES['statement_response'],
         reference.encode([ACCEPTED, [[1, 9, money(1, 'EUR'), money(1, 'EUR'), stamp(0)]], False])),
        ('statement_response_short_line', MESSAGE_TYPES['statement_response'],
         reference.encode([ACCEPTED, [lines[0][:4]], False])),
        ('statement_response_not_bool', MESSAGE_TYPES['statement_response'],
         reference.encode([ACCEPTED, lines, 1])),
        ('statement_response_line_bomb', MESSAGE_TYPES['statement_response'], b'\x93\x01\xdd\xff\xff\xff\xff'),
        ('audit_record_short_hash', MESSAGE_TYPES['audit_record'],
         reference.encode([reference.encode(entry), RECORD_HASH[:31]])),
        ('audit_head_long_hash', MESSAGE_TYPES['audit_head'],
         reference.encode(['shard-0', 2, RECORD_HASH + b'\x00'])),
        ('audit_range_request_negative', MESSAGE_TYPES['audit_range_request'], reference.encode([-1, 5])),
        ('audit_entry_currency_mismatch', AUDIT_ENTRY_FUZZ_TYPE,
         reference.encode(entry[:5] + ['USD'] + entry[6:])),
        ('audit_entry_short_hold_key', AUDIT_ENTRY_FUZZ_TYPE, reference.encode(entry[:7] + [HOLD_KEY[:8]] + entry[8:])),
        ('audit_entry_bad_posting', AUDIT_ENTRY_FUZZ_TYPE,
         reference.encode(entry[:8] + [[['alice-main']]] + entry[9:])),
        ('reserved_type_0104', 0x0104, reference.encode([REQUEST_KEY, 'alice-main', 'bob-main', money(1, 'EUR'), b''])),
        ('unknown_type_0200', 0x0200, reference.encode([])),
    ]


def get_seed_files():
    """Return the seeds of fuzz_LedgerMessages as {file name: bytes}: two bytes of type, big-endian, then the body."""
    seeds = {}
    for name, value in get_bodies():
        seeds['%s.bin' % name] = struct.pack('>H', get_message_type(name)) + reference.encode(value)
    for name, message_type, data in get_hostile_bodies():
        seeds['%s.bin' % name] = struct.pack('>H', message_type) + data
    return seeds


def write_golden(directory):
    """Write the golden files into a directory and print a summary."""
    files = dict(get_golden_entries())
    changed = reference.write_files(directory, files)
    print('%s: %d files, %d written' % (directory, len(files), changed))


def write_corpus(directory):
    """Write the seeds into a directory and print a summary."""
    files = get_seed_files()
    changed = reference.write_files(directory, files)
    print('%s: %d seeds, %d written' % (directory, len(files), changed))


def print_list():
    """Print every golden file and every seed with its size and the start of its bytes."""
    for name, data in get_golden_entries():
        print('golden/%-44s %5d bytes  %s%s' % (name, len(data), reference.get_hex_text(data[:10]),
                                                 ' ..' if len(data) > 10 else ''))
    for name, data in sorted(get_seed_files().items()):
        print('corpus/%-44s %5d bytes  %s%s' % (name, len(data), reference.get_hex_text(data[:12]),
                                                 ' ..' if len(data) > 12 else ''))


# ---------------------------------------------------------------------------------------------------------------------
# self-test


def get_spec_bytes():
    """Return (name, value, hex) typed from the specification and section 10 of PROTOCOL.md, not from the encoder."""
    key = ''.join('%02x' % value for value in range(0x01, 0x11))
    hold = ''.join('%02x' % value for value in range(0x11, 0x21))
    return [
        # money: 11 bytes in an ext 8 (c7 0b 01), the amount big-endian, then E U R
        ('money 0 EUR', money(0, 'EUR'), 'c70b01' + '00' * 8 + '455552'),
        ('money -2500 EUR', money(-2500, 'EUR'), 'c70b01' + 'fffffffffffff63c' + '455552'),
        ('money largest KWD', money((1 << 63) - 1, 'KWD'), 'c70b01' + '7fffffffffffffff' + '4b5744'),
        ('money smallest JPY', money(-(1 << 63), 'JPY'), 'c70b01' + '8000000000000000' + '4a5059'),

        # two strings: fixarray 2, fixstr 3 "bob", fixstr 8 "secret12"
        ('login request', ['bob', 'secret12'], '92' + 'a3626f62' + 'a87365637265743132'),

        # an empty token is bin 8 of length 0
        ('balance request', ['alice', b''], '92' + 'a5616c696365' + 'c400'),
        ('audit range request', [1, (1 << 64) - 1], '92' + '01' + 'cfffffffffffffffff'),
        ('refused entry response', [INSUFFICIENT_FUNDS, 0, money(0, 'EUR')],
         '93' + '02' + '00' + 'c70b01' + '00' * 8 + '455552'),

        # two 16-byte keys are bin 8 of length 0x10
        ('settle request', [REQUEST_KEY, HOLD_KEY], '92' + 'c410' + key + 'c410' + hold),

        # the expiry time 1700000000 s is 0x6553f100 in a timestamp 32
        ('login response', [ACCEPTED, b'\x01', stamp(1700000000000)], '93' + '01' + 'c40101' + 'd6ff6553f100'),

        # a time with milliseconds is a timestamp 64: nanoseconds 123000000 << 34 | seconds
        ('timestamp 64', stamp(WALL_TIME), 'd7ff' + '%016x' % ((123000000 << 34) | 1700000000)),
    ]


def check_spec_bytes(failures):
    """Check the encoder and the decoder against the bytes typed from the specification."""
    for name, value, hex_text in get_spec_bytes():
        expected = bytes.fromhex(hex_text)
        encoded = reference.encode(value)
        if encoded != expected:
            failures.append('%s: encoded %s instead of %s' % (name, encoded.hex(), hex_text))
        try:
            decoded = reference.decode(expected)
        except reference.DecodeError as error:
            failures.append('%s: does not decode: %s' % (name, error))
            continue
        if not reference.same(decoded, value):
            failures.append('%s: decoded %r instead of %r' % (name, decoded, value))


def check_catalogue(failures):
    """Check that every golden file is an array of its field count and that the names are unique."""
    field_counts = {'login_request': 2, 'login_response': 3, 'open_account_request': 4, 'deposit_request': 4,
                    'withdraw_request': 4, 'transfer_request': 5, 'entry_response': 3, 'balance_request': 2,
                    'balance_response': 3, 'statement_request': 4, 'statement_response': 3, 'hold_request': 5,
                    'credit_request': 4, 'settle_request': 2, 'reverse_request': 2, 'audit_range_request': 2,
                    'audit_range_response': 3, 'audit_record': 2, 'audit_head': 3, 'audit_entry': 13}
    names = [name for name, _ in get_bodies()]
    if len(names) != len(set(names)):
        failures.append('a golden name is used twice')
    for name, value in get_bodies():
        count = field_counts[max([key for key in field_counts if name == key or name.startswith(key + '_')],
                                 key=len)]
        if not isinstance(value, list) or len(value) < count:
            failures.append('%s has fewer than %d fields' % (name, count))
        try:
            decoded = reference.decode(reference.encode(value))
        except reference.DecodeError as error:
            failures.append('%s does not decode: %s' % (name, error))
            continue
        if not reference.same(decoded, value):
            failures.append('%s changes in a round trip' % name)
    for name, data in get_golden_entries():
        try:
            reference.decode(data)
        except reference.DecodeError as error:
            failures.append('%s does not decode: %s' % (name, error))


def check_seeds(failures):
    """Check the seeds: the type in the first two bytes, the size and the decoder verdict of the hostile ones."""
    seeds = get_seed_files()
    for name, data in sorted(seeds.items()):
        if len(data) > MAXIMUM_SEED_SIZE:
            failures.append('%s has %d bytes, the limit is %d' % (name, len(data), MAXIMUM_SEED_SIZE))
        if len(data) < 2:
            failures.append('%s has no message type' % name)
    for name, message_type, data in get_hostile_bodies():
        seed = seeds['%s.bin' % name]
        if struct.unpack('>H', seed[:2])[0] != message_type or seed[2:] != data:
            failures.append('%s does not start with its message type' % name)
    for name, data in get_golden_entries():
        if name.startswith('transfer_request_envelope'):
            decoded = reference.decode(data)
            if decoded[1] != MESSAGE_TYPES['transfer_request'] or decoded[2] != ENVELOPE_REQUEST_ID:
                failures.append('the envelope of the transfer request is wrong')


def check_files(failures):
    """Check the files of the repository that holds this tool against the generated bytes, if they exist."""
    root = os.path.dirname(TOOLS_DIRECTORY)
    golden = os.path.join(root, GOLDEN_SUBDIRECTORY)
    corpus = os.path.join(root, CORPUS_SUBDIRECTORY)
    for directory, files in ((golden, dict(get_golden_entries())), (corpus, get_seed_files())):
        if not os.path.isdir(directory):
            failures.append('%s does not exist, write it with --repository' % directory)
            continue
        for name, data in sorted(files.items()):
            path = os.path.join(directory, name)
            if not os.path.exists(path):
                failures.append('%s is missing' % path)
                continue
            with open(path, 'rb') as stored:
                if stored.read() != data:
                    failures.append('%s differs from the generated bytes' % path)


def self_test():
    """Check the layouts against bytes typed from the specification, return the exit code."""
    failures = []
    check_spec_bytes(failures)
    check_catalogue(failures)
    check_seeds(failures)
    check_files(failures)
    for failure in failures:
        print('self-test failed: %s' % failure)
    if failures:
        return 1
    print('self-test passed')
    return 0


# ---------------------------------------------------------------------------------------------------------------------
# command line


def parse_arguments():
    """Parse the command line."""
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument('--self-test', action='store_true', help='run the built-in checks')
    parser.add_argument('--golden', metavar='DIRECTORY', help='write the golden files of the ledger messages')
    parser.add_argument('--corpus', metavar='DIRECTORY', help='write the seed corpus of fuzz_LedgerMessages')
    parser.add_argument('--repository', metavar='DIRECTORY',
                        help='write golden files and corpus below the root of a repository')
    parser.add_argument('--list', action='store_true', help='list the golden files and the seeds')
    return parser, parser.parse_args()


def main():
    """Run the mode of the command line."""
    parser, arguments = parse_arguments()
    if arguments.self_test:
        return self_test()
    if arguments.golden is None and arguments.corpus is None and arguments.repository is None and not arguments.list:
        parser.print_help()
        return 2
    try:
        if arguments.list:
            print_list()
        if arguments.golden is not None:
            write_golden(arguments.golden)
        if arguments.corpus is not None:
            write_corpus(arguments.corpus)
        if arguments.repository is not None:
            write_golden(os.path.join(arguments.repository, GOLDEN_SUBDIRECTORY))
            write_corpus(os.path.join(arguments.repository, CORPUS_SUBDIRECTORY))
    except OSError as error:
        print('ledger_reference: %s' % error, file=sys.stderr)
        return 1
    return 0


if __name__ == '__main__':
    sys.exit(main())
