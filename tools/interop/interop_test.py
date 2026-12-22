"""Check the MessagePack, journal and ZeroMQ wire of netcom against pip msgpack and pyzmq.

    build/venv/bin/python tools/interop/interop_test.py BUILD_DIRECTORY

BUILD_DIRECTORY is the build directory of netcom. The packages of requirements.txt are installed once in a venv:

    python3 -m venv build/venv
    build/venv/bin/pip install --require-hashes -r tools/interop/requirements.txt

This directory is the only place of netcom with pip packages (see
README.md); every other script uses the standard library only, and tools/msgpack_reference.py is the reference codec
that the C++ tests compare with. Here a third implementation, the msgpack package of PyPI, reads
and writes the same bytes:

    golden format       every file of tests/test_data/format: pip msgpack decodes the value the reference names, writes
                        the same bytes where the file is in its shortest form, and refuses every rejected input
    golden protocol     every released envelope of tests/test_data/protocol: fields, body and bytes
    value matrix        boundary values of the format in both directions between pip msgpack and the reference codec:
                        integer and length boundaries, floats, NaN, empty containers, nesting, timestamps in the three
                        layouts and before 1970, an unknown extension type, non-ASCII strings
    python surprises    tuple becomes list, float 32 becomes float 64, strict_map_key, the decoder limits, duplicate
                        map keys and integers above 64 bits; each case passes when Python behaves as described
    python features     the options that a Python peer of netcom needs: timestamp= and datetime=True, use_single_float,
                        object_pairs_hook, default=, and the header routing of Unpacker with read_array_header,
                        read_map_header and skip
    journal             files of netcom_example_29_message_journal read by pip msgpack and binascii.crc32, and files of
                        pip msgpack read and continued by the example, a torn tail included
    zeromq REQ/REP      a pyzmq REQ socket asks the ControlServer of netcom_example_33_heartbeat_control
    zeromq others       DEALER/ROUTER, PUB/SUB and CURVE are not written yet, they report skipped with the reason

Every case prints ok, FAILED with the reason, or skipped with the reason, never nothing. The exit code is 0 when no case
failed, 1 when one did or the pip packages are missing.
"""

import argparse
import binascii
import datetime
import math
import os
import queue
import subprocess
import sys
import tempfile
import threading
import time
from collections import namedtuple

# the pip packages of requirements.txt, main reports when they are missing
try:
    import msgpack
    import zmq
    MISSING_PACKAGE = None
except ImportError as error:
    MISSING_PACKAGE = str(error)

# root of the repository, two levels above this file
SOURCE_DIRECTORY = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))

# golden files of the C++ tests
FORMAT_DIRECTORY = os.path.join(SOURCE_DIRECTORY, 'tests', 'test_data', 'format')
PROTOCOL_DIRECTORY = os.path.join(SOURCE_DIRECTORY, 'tests', 'test_data', 'protocol')

# programs of the build directory that the cases run
JOURNAL_PROGRAM = 'netcom_example_29_message_journal'
CONTROL_PROGRAM = 'netcom_example_33_heartbeat_control'
CLI_PROGRAM = 'netcom_cli'

# journal of example 29: record type and wall time of the first record
EVENT_RECORD_TYPE = 1
FIRST_WALL_TIME = 1700000000000

# bytes of a journal record that a crash leaves behind in the torn tail cases
TORN_SIZE = 7

# control messages of docs/PROTOCOL.md, sections 3 and 4
STATISTICS_COMMAND = 2
UNSUPPORTED_MESSAGE_TYPE = 9
UNKNOWN_MESSAGE_TYPE = 0x7FFF

# netcom's money, the extension type 1: the amount in minor units as a big-endian int64 and the currency code
MONEY_EXTENSION_TYPE = 1

# seconds that a program may take to start, to answer and to end
START_TIMEOUT = 10
ANSWER_TIMEOUT_MSEC = 5000
CONTROL_RUN_SECONDS = 3
END_TIMEOUT = 20


# an extension of a type that MessagePack reserves, pip msgpack's ExtType only holds the types 0 to 127
ReservedExtension = namedtuple('ReservedExtension', 'code data')


class Results:
    """The outcome of every case, printed as it is known."""

    def __init__(self):
        self.failed = 0
        self.passed = 0
        self.skipped = 0

    def check(self, name, condition, reason=''):
        """Print ok or FAILED with the reason for a case, return the condition."""
        if condition:
            self.passed += 1
            print('ok       %s' % name)
        else:
            self.failed += 1
            print('FAILED   %s%s' % (name, ': ' + reason if reason else ''))
        return condition

    def skip(self, name, reason):
        """Print a skipped case with its reason."""
        self.skipped += 1
        print('skipped  %s: %s' % (name, reason))


# ---------------------------------------------------------------------------------------------------------------------
# conversion between pip msgpack and the reference codec


def from_pip(value, reference):
    """Return a value of pip msgpack in the types of the reference codec, so that reference.same compares them."""
    if isinstance(value, (msgpack.ExtType, ReservedExtension)):
        return reference.Ext(value.code, value.data)
    if isinstance(value, msgpack.Timestamp):
        return reference.Timestamp(value.seconds, value.nanoseconds)
    if isinstance(value, dict):
        return reference.Map((from_pip(key, reference), from_pip(element, reference)) for key, element in value.items())
    if isinstance(value, (list, tuple)):
        return [from_pip(element, reference) for element in value]
    return value


def to_pip(value, reference):
    """Return a value of the reference codec in the types that pip msgpack packs the same way."""
    if isinstance(value, reference.Ext):
        return msgpack.ExtType(value.type, value.data)
    if isinstance(value, reference.Timestamp):
        return msgpack.Timestamp(value.seconds, value.nanoseconds)
    if isinstance(value, (dict, reference.Map)):
        return {to_pip(key, reference): to_pip(element, reference) for key, element in reference.as_pairs(value)}
    if isinstance(value, list):
        return [to_pip(element, reference) for element in value]
    return value


def as_float32(value, reference):
    """Return the value with every float 64 read from a float 32 typed as Float32 again, for reference.same."""
    if isinstance(value, float):
        return reference.Float32(value)
    return value


def get_extension(code, data):
    """Return an extension that pip msgpack reads, of a reserved type as well."""
    if code < 0:
        return ReservedExtension(code, data)
    return msgpack.ExtType(code, data)


def unpack_pip(data):
    """Return the value of bytes as pip msgpack reads them with every key type and every extension type allowed."""
    return msgpack.unpackb(data, raw=False, strict_map_key=False, ext_hook=get_extension)


def pack_pip(value):
    """Return the bytes of a value as pip msgpack writes them: str as str, bytes as bin, the shortest forms."""
    return msgpack.packb(value, use_bin_type=True)


def has_pip_form(value, reference):
    """Get whether pip msgpack can write a value as the reference does: no float 32, reserved type or duplicate key."""
    if isinstance(value, reference.Float32):
        return False
    if isinstance(value, reference.Ext) and value.type < 0:
        return False
    if isinstance(value, (dict, reference.Map)):
        pairs = reference.as_pairs(value)
        if len(set(key for key, _ in pairs)) != len(pairs):
            return False
        return all(has_pip_form(key, reference) and has_pip_form(element, reference) for key, element in pairs)
    if isinstance(value, list):
        return all(has_pip_form(element, reference) for element in value)
    return True


# ---------------------------------------------------------------------------------------------------------------------
# golden files


def read_file(path):
    """Return the bytes of a file."""
    with open(path, 'rb') as source:
        return source.read()


def check_golden_format(results, reference):
    """Decode, write and refuse the golden files of the format families with pip msgpack."""
    for entry in reference.get_format_entries():
        name = 'golden format %s' % entry.name
        path = os.path.join(FORMAT_DIRECTORY, entry.name + '.msgpack')
        if not os.path.exists(path):
            results.check(name, False, 'file %s is missing' % path)
            continue
        data = read_file(path)
        if data != entry.data:
            results.check(name, False, 'the file differs from the reference, run tools/msgpack_reference.py')
            continue

        # a rejected input must be refused
        if entry.error is not None:
            try:
                value = unpack_pip(data)
                results.check(name, False, 'accepted %r, the reference refuses it with %s' % (value, entry.error))
            except ValueError as error:
                results.check(name, True, '%s: %s' % (type(error).__name__, error))
            continue

        # the value is the one the reference names, a float 32 compared in its own width
        decoded = from_pip(unpack_pip(data), reference)
        if entry.name.startswith('float32_'):
            decoded = as_float32(decoded, reference)
        expected = entry.value
        if entry.name == 'map_duplicate_keys':
            expected = reference.Map([expected[-1]])
        if not results.check(name + ' decode', reference.same(decoded, expected), 'decoded %.60r' % (decoded,)):
            continue

        # pip msgpack writes the same bytes when the file is in the shortest form of a value that it can write
        if reference.encode(expected) == data and has_pip_form(expected, reference):
            written = pack_pip(to_pip(expected, reference))
            results.check(name + ' write', written == data, 'wrote %s' % reference.get_hex_text(written[:24]))


def check_golden_protocol(results, reference):
    """Read and write the released envelopes with pip msgpack."""
    for specification in reference.get_envelope_specifications():
        name = 'golden protocol %s' % specification.name
        path = os.path.join(PROTOCOL_DIRECTORY, 'envelope-v1-%s.msgpack' % specification.name)
        if not os.path.exists(path):
            results.check(name, False, 'file %s is missing' % path)
            continue
        data = read_file(path)

        # the five fields of version 1
        fields = unpack_pip(data)
        expected = [reference.ENVELOPE_VERSION, specification.message_type, specification.request_id,
                    specification.sent_time, specification.body]
        results.check(name + ' decode', fields == expected, 'decoded %.60r' % (fields,))

        # the body is a document of its own, empty for an empty body
        if specification.body:
            body = from_pip(unpack_pip(fields[4]), reference)
            results.check(name + ' body', reference.same(body, reference.decode(specification.body)),
                          'body %.60r' % (body,))

        # pip msgpack writes the released bytes
        results.check(name + ' write', pack_pip(expected) == data, 'the written bytes differ')


# ---------------------------------------------------------------------------------------------------------------------
# value matrix


def get_matrix_values(reference):
    """Return the boundary values of the format as (name, value of the reference codec)."""
    values = []

    # integers at every boundary of a format
    for number in (0, 127, 128, 255, 256, 65535, 65536, (1 << 32) - 1, 1 << 32, (1 << 63) - 1, 1 << 63, (1 << 64) - 1,
                   -1, -32, -33, -128, -129, -32768, -32769, -(1 << 31), -(1 << 31) - 1, -(1 << 63)):
        values.append(('integer %d' % number, number))

    # floats, NaN and infinities are compared by their bits, a whole float must stay a float
    for number in (1.5, 21.0, 0.1, -0.0, float('nan'), float('inf'), float('-inf'), sys.float_info.max):
        values.append(('float %r' % number, number))

    # nil, bool and empty containers
    values.extend([('nil', None), ('false', False), ('true', True), ('empty array', []), ('empty map', {}),
                   ('empty str', ''), ('empty bin', b'')])

    # str and bin at the boundaries of fixstr, str 8, 16 and 32
    for length in (31, 32, 255, 256, 65535, 65536):
        values.append(('str of %d' % length, 'a' * length))
        values.append(('bin of %d' % length, bytes(index % 251 for index in range(length))))

    # arrays and maps at the boundaries of fixarray, array 16 and 32
    for length in (15, 16, 65535, 65536):
        values.append(('array of %d' % length, list(range(length))))
        values.append(('map of %d' % length, {'k%d' % index: index for index in range(length)}))

    # nesting of the maximum depth of the default build
    nested = [1]
    for _ in range(7):
        nested = [nested]
    values.append(('nested depth 8', nested))
    values.append(('nested maps', {'outer': {'inner': {'leaf': [1, 2.5, None, 'x', b'\x00']}}}))

    # timestamps in the 32, 64 and 96 bit layouts, before 1970 as well
    for seconds, nanoseconds in ((0, 0), ((1 << 32) - 1, 0), (1700000000, 123456789), ((1 << 34) - 1, 999999999),
                                 (1 << 34, 0), (-1, 500000000), (-(1 << 63), 0)):
        values.append(('timestamp %d.%09d' % (seconds, nanoseconds), reference.Timestamp(seconds, nanoseconds)))

    # an extension type that no reader knows and the money type of the protocol
    values.append(('unknown extension 42', reference.Ext(42, b'\x01\x02\x03')))
    values.append(('money extension 1', reference.Ext(1, b'EUR' + bytes(8))))

    # non-ASCII text in UTF-8
    values.append(('utf-8 text', 'héllo € \U0001f600 日本'))
    return values


def check_value_matrix(results, reference):
    """Write every boundary value with one codec and read it with the other, in both directions."""
    for name, value in get_matrix_values(reference):
        reference_bytes = reference.encode(value)
        pip_bytes = pack_pip(to_pip(value, reference))

        # both codecs pick the same form, float 64 for a float and else the shortest, so the bytes are the same
        results.check('matrix %s same bytes' % name, pip_bytes == reference_bytes,
                      'pip %s, reference %s' % (reference.get_hex_text(pip_bytes[:12]),
                                                reference.get_hex_text(reference_bytes[:12])))

        # pip msgpack to the reference codec
        decoded = reference.decode(pip_bytes)
        results.check('matrix %s pip to reference' % name, reference.same(decoded, reference.logical(value)),
                      'decoded %.60r' % (decoded,))

        # the reference codec to pip msgpack
        decoded = from_pip(unpack_pip(reference_bytes), reference)
        results.check('matrix %s reference to pip' % name, reference.same(decoded, reference.logical(value)),
                      'decoded %.60r' % (decoded,))


def check_python_surprises(results, reference):
    """Show the behaviour of pip msgpack that a C++ peer must know, each case passes when it holds."""

    # a tuple comes back as a list
    results.check('surprise tuple comes back as list', msgpack.unpackb(pack_pip((1, 2))) == [1, 2], 'not [1, 2]')

    # a float 32 of C++ becomes a float 64 in Python, 0.1f is not 0.1
    widened = msgpack.unpackb(reference.encode(reference.Float32(0.1)))
    results.check('surprise float32 0.1 is read as %r' % widened,
                  widened != 0.1 and math.isclose(widened, 0.1, rel_tol=1e-7), 'unexpected value')

    # integer map keys are refused unless strict_map_key is off
    integer_keys = reference.encode(reference.Map([(1, 'one'), (2, 'two')]))
    try:
        msgpack.unpackb(integer_keys)
        results.check('surprise strict_map_key refuses integer keys', False, 'the default accepted them')
    except ValueError:
        results.check('surprise strict_map_key refuses integer keys', True)
    results.check('surprise strict_map_key=False reads integer keys',
                  msgpack.unpackb(integer_keys, strict_map_key=False) == {1: 'one', 2: 'two'}, 'wrong map')

    # the limits of the decoder refuse a container above them
    try:
        msgpack.unpackb(reference.encode(list(range(16))), max_array_len=10)
        results.check('surprise max_array_len refuses 16 elements', False, 'the limit did not hold')
    except ValueError:
        results.check('surprise max_array_len refuses 16 elements', True)

    # a reserved extension type other than the timestamp -1 needs an ext_hook, ExtType holds only the types 0 to 127
    try:
        msgpack.unpackb(reference.encode(reference.Ext(-2, b'\x00')))
        results.check('surprise reserved extension type -2 needs an ext_hook', False, 'the default read it')
    except ValueError:
        results.check('surprise reserved extension type -2 needs an ext_hook', True)

    # duplicate keys are not an error, the last value wins
    duplicate = msgpack.unpackb(reference.encode(reference.Map([('a', 1), ('a', 2)])))
    results.check('surprise duplicate key keeps the last value', duplicate == {'a': 2}, 'read %r' % (duplicate,))

    # an integer outside the 64 bit range can not be written
    for number in (1 << 64, -(1 << 63) - 1):
        try:
            pack_pip(number)
            results.check('surprise %d is refused' % number, False, 'it was written')
        except OverflowError:
            results.check('surprise %d is refused' % number, True)


class Money:
    """An amount of money of a Python program, written by default= as netcom's money extension."""

    def __init__(self, amount, currency):
        self.amount = amount
        self.currency = currency


def write_money(value):
    """Write a Money as the extension 1 of netcom, the default= of packb; any other type is refused."""
    if isinstance(value, Money):
        return msgpack.ExtType(MONEY_EXTENSION_TYPE, value.amount.to_bytes(8, 'big', signed=True) +
                               value.currency.encode('ascii'))
    raise TypeError('can not write %r' % (value,))


def check_python_features(results, reference):
    """Use the options of pip msgpack that a Python peer of netcom needs, against the bytes of the reference."""

    # timestamp=2 reads the nanoseconds as an int, timestamp=3 a datetime of microseconds in UTC
    data = reference.encode(reference.Timestamp(1700000000, 123456789))
    nanoseconds = msgpack.unpackb(data, timestamp=2)
    results.check('feature timestamp=2 reads the nanoseconds', nanoseconds == 1700000000123456789,
                  'read %r' % nanoseconds)
    moment = msgpack.unpackb(data, timestamp=3)
    expected = datetime.datetime(2023, 11, 14, 22, 13, 20, 123456, tzinfo=datetime.timezone.utc)
    results.check('feature timestamp=3 reads a datetime without the last 789 nanoseconds', moment == expected,
                  'read %r' % (moment,))

    # datetime=True writes an aware datetime as the timestamp extension and refuses a naive one
    written = msgpack.packb(expected, datetime=True)
    results.check('feature datetime=True writes the timestamp extension',
                  written == reference.encode(reference.Timestamp(1700000000, 123456000)),
                  'wrote %s' % reference.get_hex_text(written))
    try:
        msgpack.packb(expected.replace(tzinfo=None), datetime=True)
        results.check('feature datetime=True refuses a naive datetime', False, 'it was written')
    except ValueError:
        results.check('feature datetime=True refuses a naive datetime', True)

    # use_single_float writes the float 32 of a C++ float
    written = msgpack.packb(0.1, use_single_float=True)
    results.check('feature use_single_float writes float 32', written == reference.encode(reference.Float32(0.1)),
                  'wrote %s' % reference.get_hex_text(written))

    # object_pairs_hook sees every pair, the duplicate key that a dict hides as well
    pairs = msgpack.unpackb(reference.encode(reference.Map([('a', 1), ('a', 2)])), object_pairs_hook=list)
    results.check('feature object_pairs_hook sees the duplicate key', pairs == [('a', 1), ('a', 2)],
                  'read %r' % (pairs,))

    # default= writes a class of the program as netcom's money extension
    written = msgpack.packb([Money(1250, 'EUR')], default=write_money)
    results.check('feature default= writes money as extension 1',
                  written == reference.encode([reference.Ext(MONEY_EXTENSION_TYPE, bytes.fromhex('00000000000004e2') +
                                                             b'EUR')]),
                  'wrote %s' % reference.get_hex_text(written))

    # header routing: read the type of every envelope, skip the fields that the route does not need
    for specification in reference.get_envelope_specifications():
        unpacker = msgpack.Unpacker()
        unpacker.feed(read_file(os.path.join(PROTOCOL_DIRECTORY, 'envelope-v1-%s.msgpack' % specification.name)))
        fields = unpacker.read_array_header()
        version = unpacker.unpack()
        message_type = unpacker.unpack()
        unpacker.skip()
        unpacker.skip()
        body = unpacker.unpack()
        expected = (5, reference.ENVELOPE_VERSION, specification.message_type, specification.body)
        results.check('feature read_array_header and skip route envelope %s' % specification.name,
                      (fields, version, message_type, body) == expected, 'read %r' % ((fields, version, message_type),))

    # read_map_header reads the size of a map and leaves its pairs to the caller
    unpacker = msgpack.Unpacker(raw=False)
    unpacker.feed(reference.encode({'sensor': 3, 'value': 2.5}))
    size = unpacker.read_map_header()
    first = (unpacker.unpack(), unpacker.unpack())
    results.check('feature read_map_header reads the pairs one by one', (size, first) == (2, ('sensor', 3)),
                  'read %r' % ((size, first),))


# ---------------------------------------------------------------------------------------------------------------------
# journal


def get_program(build_directory, name):
    """Return the path of a program of the build directory, None when it is not built."""
    for file_name in (name, name + '.exe'):
        path = os.path.join(build_directory, file_name)
        if os.path.isfile(path):
            return path
    return None


def run_program(arguments, working_directory):
    """Run a program to its end and return its exit code and standard output, the exit code -1 when it hangs."""
    try:
        completed = subprocess.run(arguments, cwd=working_directory, stdout=subprocess.PIPE, stderr=subprocess.PIPE,
                                   universal_newlines=True, timeout=END_TIMEOUT)
    except subprocess.TimeoutExpired:
        return -1, ''
    return completed.returncode, completed.stdout


def get_journal_record(sequence, wall_time, record_type, payload):
    """Return a journal record written with pip msgpack and binascii.crc32, the layout of docs/PROTOCOL.md 7."""
    head = pack_pip(sequence) + pack_pip(wall_time) + pack_pip(record_type) + pack_pip(payload)
    return b'\x95' + head + pack_pip(binascii.crc32(head) & 0xFFFFFFFF)


def get_event_record(number):
    """Return the record of a number as example 29 writes it."""
    return get_journal_record(number + 1, FIRST_WALL_TIME + number, EVENT_RECORD_TYPE, pack_pip([number, 'event']))


def read_journal(data):
    """Return the records of journal bytes read with pip msgpack, and the reason when a record is wrong."""
    unpacker = msgpack.Unpacker(raw=False)
    unpacker.feed(data)
    records = []
    offset = 0
    for fields in unpacker:
        end = unpacker.tell()
        record = data[offset:end]
        if not isinstance(fields, list) or len(fields) != 5:
            return records, 'the record at %d is no array of 5' % offset
        sequence, wall_time, record_type, payload, crc = fields

        # the CRC32 covers the bytes between the array header and the CRC32 field
        if binascii.crc32(record[1:len(record) - len(pack_pip(crc))]) & 0xFFFFFFFF != crc:
            return records, 'the CRC32 of the record at %d does not hold' % offset

        # every field is in its shortest form
        if get_journal_record(sequence, wall_time, record_type, payload) != record:
            return records, 'the record at %d is not written in the shortest form' % offset
        records.append((sequence, wall_time, record_type, payload))
        offset = end
    return records, None


def check_journal(results, build_directory, reference):
    """Read journals of example 29 with pip msgpack, and let the example read and continue journals of pip msgpack."""
    program = get_program(build_directory, JOURNAL_PROGRAM)
    if program is None:
        results.skip('journal', '%s is not built in %s' % (JOURNAL_PROGRAM, build_directory))
        return
    with tempfile.TemporaryDirectory(dir=build_directory) as directory:
        # C++ to Python: every record of the example, its fields and its payload
        record_count = 50
        cpp_path = os.path.join(directory, 'cpp.journal')
        exit_code, _ = run_program([program, 'write', cpp_path, str(record_count)], directory)
        results.check('journal C++ writes %d records' % record_count, exit_code == 0, 'exit code %d' % exit_code)
        records, error = read_journal(read_file(cpp_path)) if exit_code == 0 else ([], 'no file')
        results.check('journal C++ to python records', error is None and len(records) == record_count,
                      error or '%d records' % len(records))
        expected = [(number + 1, FIRST_WALL_TIME + number, EVENT_RECORD_TYPE, pack_pip([number, 'event']))
                    for number in range(record_count)]
        results.check('journal C++ to python fields', records == expected, 'the fields differ')

        # Python to C++: the same records with a torn tail, read by the example
        python_path = os.path.join(directory, 'python.journal')
        python_bytes = b''.join(get_event_record(number) for number in range(record_count))
        results.check('journal python bytes equal the C++ bytes', python_bytes == read_file(cpp_path),
                      'the bytes differ')
        results.check('journal python bytes equal the reference', python_bytes == b''.join(
            reference.encode_journal_record(number + 1, FIRST_WALL_TIME + number, EVENT_RECORD_TYPE,
                                            pack_pip([number, 'event'])) for number in range(record_count)),
                      'the bytes differ')
        with open(python_path, 'wb') as target:
            target.write(python_bytes + get_event_record(record_count)[:TORN_SIZE])
        exit_code, output = run_program([program, 'read', python_path], directory)
        lines = output.splitlines()
        expected_lines = ['%d records' % record_count, 'first sequence 1, last sequence %d' % record_count,
                          'torn tail %d bytes' % TORN_SIZE, 'skipped bytes %d' % TORN_SIZE]
        results.check('journal python to C++ with a torn tail', exit_code == 0 and lines == expected_lines,
                      'exit code %d, output %r' % (exit_code, lines))

        # the example continues the file of Python after its torn tail
        appended_count = 3
        exit_code, _ = run_program([program, 'write', python_path, str(appended_count)], directory)
        exit_code_read, output = run_program([program, 'read', python_path], directory)
        lines = output.splitlines()
        total_count = record_count + appended_count
        expected_lines = ['%d records' % total_count, 'first sequence 1, last sequence %d' % total_count,
                          'skipped bytes %d' % TORN_SIZE]
        results.check('journal C++ continues the python file', exit_code == 0 and exit_code_read == 0
                      and lines == expected_lines, 'exit codes %d %d, output %r' % (exit_code, exit_code_read, lines))

        # Python reads the continued file: the torn bytes are found between the records
        data = read_file(python_path)
        tail_offset = len(python_bytes) + TORN_SIZE
        tail_records, error = read_journal(data[tail_offset:])
        results.check('journal python reads the continued records', error is None
                      and [record[0] for record in tail_records] == list(range(record_count + 1, total_count + 1)),
                      error or 'sequences %r' % [record[0] for record in tail_records])


# ---------------------------------------------------------------------------------------------------------------------
# ZeroMQ


def read_lines(stream, lines):
    """Put every line of a stream into a queue, None at its end."""
    for line in stream:
        lines.put(line.rstrip('\n'))
    lines.put(None)


def wait_for_line(lines, prefix):
    """Return the first line that starts with the prefix, None when the program ends or does not print it in time."""
    while True:
        try:
            line = lines.get(timeout=START_TIMEOUT)
        except queue.Empty:
            return None
        if line is None or line.startswith(prefix):
            return line


def get_envelope(message_type, request_id, body):
    """Return the bytes of an envelope of version 1 with the wall time of now."""
    return pack_pip([1, message_type, request_id, int(time.time() * 1000), body])


def is_envelope(answer, message_type, request_id):
    """Get whether an answer is an envelope of version 1 with the message type and the request id."""
    return isinstance(answer, list) and len(answer) == 5 and answer[:3] == [1, message_type, request_id]


def ask(socket, envelope):
    """Send an envelope on a REQ socket and return the decoded answer, None when it does not come in time."""
    socket.send(envelope)
    try:
        return unpack_pip(socket.recv())
    except zmq.Again:
        return None


def check_control(results, build_directory, reference):
    """Ask the ControlServer of example 33 with a pyzmq REQ socket: the statistics and an unknown message type."""
    program = get_program(build_directory, CONTROL_PROGRAM)
    if program is None:
        results.skip('zeromq REQ/REP', '%s is not built in %s' % (CONTROL_PROGRAM, build_directory))
        return

    # the program binds a free port and prints it
    process = subprocess.Popen([program, '--seconds', str(CONTROL_RUN_SECONDS), '--endpoint', 'tcp://127.0.0.1:*'],
                               stdout=subprocess.PIPE, stderr=subprocess.DEVNULL, universal_newlines=True)
    lines = queue.Queue()
    reader = threading.Thread(target=read_lines, args=(process.stdout, lines))
    reader.daemon = True
    reader.start()
    started = 'Started ControlServer on '
    line = wait_for_line(lines, started)
    if not results.check('zeromq REQ/REP server started', line is not None, 'no "%s" line' % started.strip()):
        process.kill()
        process.wait()
        return
    endpoint = line[len(started):]

    # the socket gives up an answer that does not come and drops what it did not send
    context = zmq.Context()
    socket = context.socket(zmq.REQ)
    socket.setsockopt(zmq.LINGER, 0)
    socket.setsockopt(zmq.RCVTIMEO, ANSWER_TIMEOUT_MSEC)
    socket.setsockopt(zmq.SNDTIMEO, ANSWER_TIMEOUT_MSEC)
    socket.setsockopt(zmq.REQ_RELAXED, 1)
    socket.setsockopt(zmq.REQ_CORRELATE, 1)
    socket.connect(endpoint)
    try:
        # STATISTICS is answered with the counters of the program
        request_id = 77
        answer = ask(socket, get_envelope(reference.CONTROL_REQUEST, request_id, pack_pip([STATISTICS_COMMAND])))
        valid = is_envelope(answer, reference.CONTROL_RESPONSE, request_id)
        body = unpack_pip(answer[4]) if valid else None
        names = [statistic[0] for statistic in body[2]] if valid and len(body) == 3 else []
        results.check('zeromq REQ/REP statistics', valid and body[0] == STATISTICS_COMMAND and body[1] == 'running'
                      and names == ['expired_peers', 'known_peers'], 'answer %.80r' % (answer,))

        # a message type that the control endpoint does not implement is refused with its request id
        request_id = 78
        answer = ask(socket, get_envelope(UNKNOWN_MESSAGE_TYPE, request_id, pack_pip([STATISTICS_COMMAND])))
        valid = is_envelope(answer, reference.ERROR_RESPONSE, request_id)
        body = unpack_pip(answer[4]) if valid else None
        results.check('zeromq REQ/REP unknown message type', valid and body == [UNSUPPORTED_MESSAGE_TYPE, request_id],
                      'answer %.80r' % (answer,))
    finally:
        socket.close()
        context.term()

    # the program stops itself when its run time is over
    try:
        exit_code = process.wait(timeout=CONTROL_RUN_SECONDS + END_TIMEOUT)
    except subprocess.TimeoutExpired:
        process.kill()
        exit_code = process.wait()
    results.check('zeromq REQ/REP server ended', exit_code == 0, 'exit code %d' % exit_code)


def check_zeromq_others(results, build_directory):
    """Report the ZeroMQ cases that need netcom_cli."""
    program = get_program(build_directory, CLI_PROGRAM)
    for name in ('zeromq DEALER/ROUTER envelopes', 'zeromq PUB/SUB topics', 'zeromq CURVE'):
        if name == 'zeromq CURVE' and not zmq.has('curve'):
            results.skip(name, 'pyzmq wheel without CURVE')
        elif program is None:
            results.skip(name, '%s is not built in %s' % (CLI_PROGRAM, build_directory))
        else:
            results.skip(name, 'the %s cases are not written yet' % CLI_PROGRAM)


# ---------------------------------------------------------------------------------------------------------------------
# command line


def main():
    """Run every case and print the counts, return 0 when no case failed."""
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument('build_directory', help='build directory of netcom, for example build')
    arguments = parser.parse_args()
    build_directory = os.path.abspath(arguments.build_directory)
    if not os.path.isdir(build_directory):
        print('interop_test: %s is no directory' % build_directory, file=sys.stderr)
        return 1

    # the pip packages must be installed
    if MISSING_PACKAGE is not None:
        print('interop_test: %s, install tools/interop/requirements.txt in a venv' % MISSING_PACKAGE, file=sys.stderr)
        return 1

    # load the reference codec
    sys.path.insert(0, os.path.join(SOURCE_DIRECTORY, 'tools'))
    import msgpack_reference

    # name the versions under test
    print('msgpack %s, pyzmq %s, libzmq %s, CURVE %s' % ('.'.join(str(part) for part in msgpack.version),
                                                         zmq.__version__, zmq.zmq_version(),
                                                         'yes' if zmq.has('curve') else 'no'))

    # run the cases
    results = Results()
    check_golden_format(results, msgpack_reference)
    check_golden_protocol(results, msgpack_reference)
    check_value_matrix(results, msgpack_reference)
    check_python_surprises(results, msgpack_reference)
    check_python_features(results, msgpack_reference)
    check_journal(results, build_directory, msgpack_reference)
    check_control(results, build_directory, msgpack_reference)
    check_zeromq_others(results, build_directory)
    print('%d passed, %d failed, %d skipped' % (results.passed, results.failed, results.skipped))
    return 1 if results.failed else 0


if __name__ == '__main__':
    sys.exit(main())
