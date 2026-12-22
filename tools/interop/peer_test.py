"""Check the MessagePack of netcom against a peer of another language: JavaScript or Go.

    python3 tools/interop/peer_test.py BUILD_DIRECTORY WORK_DIRECTORY PEER_COMMAND...

run_js.sh and run_go.sh install the pinned packages of a peer inside the build directory and call this script; it uses
the Python standard library and tools/msgpack_reference.py only. It writes WORK_DIRECTORY/cases.json, runs
PEER_COMMAND cases.json results.json in WORK_DIRECTORY and checks the results:

    read        the peer reads the golden files of tests/test_data/format and tests/test_data/fleet and the value
                matrix of interop_test.py, and gets the value that the reference names
    refuse      the peer refuses every rejected golden file
    write       the peer writes every value of the matrix, the reference reads it back as the same value
    bytes       the peer writes the shortest form, the bytes that netcom and the reference write
    netcom      netcom_cli dump reads what the peer wrote whenever it reads what the reference wrote
    shapes      peer-specific cases: Go structs as_array against MSGPACK_DEFINE_ARRAY, msgpackr records

The peer runs each case under several configurations, the defaults of each library and the fixed one with the options
that a netcom peer needs. A check that fails because of a known behaviour of a library prints `surprise` with the fix
and passes; an unknown failure prints FAILED, and so does a known surprise that no longer happens.

Values travel to and from the peer as tagged JSON: ["nil"], ["bool", b], ["int", "decimal"], ["float", "16 hex digits
of the float 64"], ["str", "hex of the UTF-8"], ["bin", "hex"], ["array", [...]], ["map", [[key, value], ...]],
["ext", type, "hex"], ["timestamp", "seconds", nanoseconds], or {"error": "text"} when the library refused.
"""

import argparse
import json
import os
import re
import struct
import subprocess
import sys
import tempfile

# the reference codec and the value matrix, both import without pip packages
sys.path.insert(0, os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import msgpack_reference as reference  # noqa: E402
import interop_test  # noqa: E402

# golden files of the C++ tests
FLEET_DIRECTORY = os.path.join(interop_test.SOURCE_DIRECTORY, 'tests', 'test_data', 'fleet')

# program of the build directory that reads what a peer wrote
CLI_PROGRAM = 'netcom_cli'

# seconds that a peer may take for every case of every configuration
PEER_TIMEOUT = 600

# configurations of the peers
MSGPACK_JS = '@msgpack/msgpack'
MSGPACK_JS_FIXED = '@msgpack/msgpack fixed'
MSGPACKR = 'msgpackr'
MSGPACKR_FIXED = 'msgpackr fixed'
MSGPACK_GO = 'vmihailenco/msgpack'
MSGPACK_GO_FIXED = 'vmihailenco/msgpack fixed'
JAVASCRIPT = (MSGPACK_JS, MSGPACK_JS_FIXED, MSGPACKR, MSGPACKR_FIXED)

# case names of the integers beyond 2^53 and of the timestamps that a Date of milliseconds can not hold
BEYOND_2_53 = r'(integer (9223372036854775807|9223372036854775808|18446744073709551615|-9223372036854775808))'
BEYOND_DATE = (r'(timestamp (1700000000\.123456789|17179869183\.999999999|-9223372036854775808\.000000000)|'
               r'timestamp_(64_one_nanosecond|64_32bit_seconds_and_nanoseconds|64_maximum|96_minimum|96_maximum))')

# known behaviours of the libraries: configurations, check, case name pattern and what a netcom peer does about it
SURPRISES = [
    ((MSGPACK_JS,), 'read', r'(golden int_(uint64_max|int64_min)|matrix %s)$' % BEYOND_2_53,
     'an integer beyond 2^53 comes back as the nearest Number; useBigInt64: true reads every int 64 as a BigInt'),
    ((MSGPACK_JS, MSGPACKR), 'write', r'matrix %s$' % BEYOND_2_53,
     'a Number beyond 2^53 is no exact integer and goes out as a float 64; write a BigInt, for which '
     '@msgpack/msgpack needs useBigInt64: true'),
    ((MSGPACKR,), 'write', r'matrix integer (4294967296|-2147483649)$',
     'msgpackr writes a Number beyond 32 bits as a float 64; write it as a BigInt'),
    ((MSGPACK_JS, MSGPACKR), 'read', r'(golden|matrix) %s$' % BEYOND_DATE,
     'a timestamp becomes a Date of milliseconds: the nanoseconds round away and a date beyond the year 275760 is '
     'invalid; an extension for -1 with BigInt seconds and the nanoseconds keeps it'),
    ((MSGPACK_JS, MSGPACKR), 'write', r'matrix %s$' % BEYOND_DATE,
     'a Date holds milliseconds; an extension for -1 writes the seconds and the nanoseconds'),
    ((MSGPACK_JS, MSGPACK_JS_FIXED, MSGPACKR), 'read', r'golden map_(integer_keys|map16_65535|map32_65536)$',
     'a map becomes an Object and its integer keys strings; msgpackr reads a Map with mapsAsObjects: false, '
     '@msgpack/msgpack has no option'),
    (JAVASCRIPT, 'write', r'matrix float 21\.0$',
     'a whole float goes out as an integer, which netcom reads as a scaled sample value: 21.0 degrees arrive as 0.21; '
     'forceIntegerToFloat: true of @msgpack/msgpack writes every Number as a float 64, then an integer must be a '
     'BigInt, msgpackr has no option'),
    (JAVASCRIPT, 'read', r'matrix float 21\.0$',
     'a whole float comes back as the same Number as an integer; no option, the program must know the type of a field'),
    (JAVASCRIPT, 'write', r'matrix float -0\.0$',
     '-0 is a safe integer to both encoders and goes out as the integer 0; forceIntegerToFloat: true of '
     '@msgpack/msgpack writes every Number as a float 64 and keeps the sign, msgpackr has no option'),
    (JAVASCRIPT + (MSGPACK_GO, MSGPACK_GO_FIXED), 'refuse', r'golden invalid_utf8_(str|overlong)$',
     'invalid UTF-8 is not refused: msgpackr puts replacement characters in, @msgpack/msgpack reads a short str as '
     'other characters without a check, a Go string keeps the bytes; netcom refuses it'),
    ((MSGPACK_JS, MSGPACKR, MSGPACK_GO, MSGPACK_GO_FIXED), 'refuse', r'golden invalid_timestamp_nanoseconds$',
     'a timestamp of 1000000000 nanoseconds is read as the next second; the extension for -1 of the fixed '
     'JavaScript configurations refuses it, as netcom does'),
    ((MSGPACKR, MSGPACKR_FIXED), 'refuse', r'golden invalid_0xc1$',
     'msgpackr reads the never used byte 0xC1 as an object instead of refusing it; no option'),
    ((MSGPACKR,), 'read', r'(golden ext_\w+|matrix (unknown|money) extension \d+)$',
     'msgpackr refuses an extension type without a registered reader; addExtension for every type, an opaque one '
     'for the types that the program does not know'),
    ((MSGPACKR,), 'write', r'matrix (unknown|money) extension \d+$',
     'msgpackr writes an object of an unregistered class as a map of its fields; addExtension with a class per type'),
    ((MSGPACKR,), 'bytes', r'matrix (empty map|map of 15|nested maps)$',
     'msgpackr writes every map as map 16, which netcom reads; variableMapSize: true writes the shortest form'),
    ((MSGPACKR,), 'write', r'matrix map of 65536$',
     'msgpackr refuses a map above 65535 pairs; variableMapSize: true writes map 32'),
    ((MSGPACKR_FIXED,), 'bytes', r'matrix integer (4294967296|9223372036854775807)$',
     'msgpackr writes a BigInt below 2^63 as int 64, which netcom reads as the same integer; no option'),
    ((MSGPACK_GO,), 'read', r'golden map_(integer_keys|map16_65535|map32_65536)$',
     'a map is read as map[string]interface{} and an integer key is refused; SetMapDecoder with DecodeUntypedMap '
     'reads map[interface{}]interface{}'),
    ((MSGPACK_GO,), 'read', r'(golden ext_\w+|matrix (unknown|money) extension \d+)$',
     'an extension type without a registered Go type is refused, and the library takes -128 for its interned '
     'strings; RegisterExtDecoder for every type, an opaque one for the types that the program does not know'),
    ((MSGPACK_GO,), 'bytes', r'matrix (integer -?\d+|array of \d+|map of \d+|nested depth 8|nested maps)$',
     'an int64 goes out as int 64 in 9 bytes, which netcom reads; UseCompactInts(true) writes the shortest form'),
    ((MSGPACK_GO_FIXED,), 'bytes', r'matrix map of (15|16|65535|65536)$',
     'a Go map has no order, SetSortMapKeys(true) writes the keys sorted with k10 before k2; netcom reads any order, '
     'an as_array struct keeps the order of its fields'),
]


# ---------------------------------------------------------------------------------------------------------------------
# tagged values


def to_tagged(value):
    """Return a value of the reference codec as tagged JSON."""
    value = reference.logical(value)
    if value is None:
        return ['nil']
    if isinstance(value, bool):
        return ['bool', value]
    if isinstance(value, int):
        return ['int', str(value)]
    if isinstance(value, float):
        return ['float', struct.pack('>d', value).hex()]
    if isinstance(value, str):
        return ['str', value.encode('utf-8').hex()]
    if isinstance(value, bytes):
        return ['bin', value.hex()]
    if isinstance(value, reference.Timestamp):
        return ['timestamp', str(value.seconds), value.nanoseconds]
    if isinstance(value, reference.Ext):
        return ['ext', value.type, value.data.hex()]
    if isinstance(value, (dict, reference.Map)):
        return ['map', [[to_tagged(key), to_tagged(element)] for key, element in reference.as_pairs(value)]]
    return ['array', [to_tagged(element) for element in value]]


def from_tagged(tagged):
    """Return tagged JSON as a value of the reference codec, every float a float 64 and every map a Map."""
    kind = tagged[0]
    if kind == 'nil':
        return None
    if kind == 'bool':
        return bool(tagged[1])
    if kind == 'int':
        return int(tagged[1])
    if kind == 'float':
        return struct.unpack('>d', bytes.fromhex(tagged[1]))[0]
    if kind == 'str':
        return bytes.fromhex(tagged[1]).decode('utf-8', errors='surrogateescape')
    if kind == 'bin':
        return bytes.fromhex(tagged[1])
    if kind == 'timestamp':
        return reference.Timestamp(int(tagged[1]), tagged[2])
    if kind == 'ext':
        return reference.Ext(tagged[1], bytes.fromhex(tagged[2]))
    if kind == 'map':
        return reference.Map((from_tagged(key), from_tagged(element)) for key, element in tagged[1])
    return [from_tagged(element) for element in tagged[1]]


def widen(value):
    """Return a value with every float 32 as a float 64 and every dict as a Map, the forms that a peer reports."""
    value = reference.logical(value)
    if isinstance(value, reference.Float32):
        return float(value)
    if isinstance(value, (dict, reference.Map)):
        return reference.Map((widen(key), widen(element)) for key, element in reference.as_pairs(value))
    if isinstance(value, list):
        return [widen(element) for element in value]
    return value


def get_canonical(value):
    """Return a value with the pairs of every map in the order of their key bytes, as a Go map comes in any order."""
    if isinstance(value, (dict, reference.Map)):
        pairs = [(get_canonical(key), get_canonical(element)) for key, element in reference.as_pairs(value)]
        return reference.Map(sorted(pairs, key=lambda pair: reference.encode(pair[0])))
    if isinstance(value, list):
        return [get_canonical(element) for element in value]
    return value


def is_same(first, second):
    """Get whether two values are the same by type and bits, maps compared without their order."""
    return reference.same(get_canonical(first), get_canonical(second))


def has_peer_form(value):
    """Get whether a peer can write a value as the reference does: no float 32, reserved type or duplicate key."""
    return interop_test.has_pip_form(value, reference)


# ---------------------------------------------------------------------------------------------------------------------
# cases


def get_cases():
    """Return every case as a dict: name, hex of the bytes, tagged value or None for a rejected input, write flag."""
    cases = []

    # golden files of the format families, the rejected ones must be refused
    for entry in reference.get_format_entries():
        value = widen(entry.value)
        if entry.name == 'map_duplicate_keys':
            value = reference.Map([value[-1]])
        cases.append({'name': 'golden %s' % entry.name, 'hex': entry.data.hex(),
                      'value': None if entry.error is not None else to_tagged(value), 'write': False})

    # golden files of the fleet, the bytes that netcom writes for its own messages
    for name in sorted(os.listdir(FLEET_DIRECTORY)):
        data = interop_test.read_file(os.path.join(FLEET_DIRECTORY, name))
        cases.append({'name': 'fleet %s' % name[:-len('.msgpack')], 'hex': data.hex(),
                      'value': to_tagged(widen(reference.decode(data))), 'write': False})

    # the value matrix in both directions
    for name, value in interop_test.get_matrix_values(reference):
        cases.append({'name': 'matrix %s' % name, 'hex': reference.encode(value).hex(), 'value': to_tagged(value),
                      'write': has_peer_form(value)})
    return cases


# ---------------------------------------------------------------------------------------------------------------------
# netcom


def get_netcom_reads(build_directory, data_list):
    """Return for each bytes whether netcom_cli dump reads them."""
    program = interop_test.get_program(build_directory, CLI_PROGRAM)
    reads = []
    with tempfile.TemporaryDirectory() as directory:
        path = os.path.join(directory, 'peer.msgpack')
        for data in data_list:
            with open(path, 'wb') as output:
                output.write(data)
            completed = subprocess.run([program, 'dump', path], stdout=subprocess.DEVNULL,
                                       stderr=subprocess.DEVNULL, timeout=interop_test.END_TIMEOUT)
            reads.append(completed.returncode == 0)
    return reads


# ---------------------------------------------------------------------------------------------------------------------
# checks


def get_failures(cases, outcome, netcom_reads):
    """Return the number of checks of one configuration and its failed checks as (check, case name, reason)."""
    failures = []
    count = 0
    for index, case in enumerate(cases):
        result = outcome.get(case['name'])
        if result is None:
            failures.append(('read', case['name'], 'the peer did not report the case'))
            continue

        # a rejected input must be refused, a valid one read as the value that the reference names
        count += 1
        read = result['read']
        if case['value'] is None:
            if not isinstance(read, dict):
                failures.append(('refuse', case['name'], 'accepted %.60r' % (from_tagged(read),)))
        elif isinstance(read, dict):
            failures.append(('read', case['name'], read['error']))
        elif not is_same(from_tagged(read), from_tagged(case['value'])):
            failures.append(('read', case['name'], 'read %.60r' % (from_tagged(read),)))
        if not case['write']:
            continue

        # the written bytes must read back as the value, in the shortest form, and netcom must read them
        count += 3
        written = result.get('written')
        if written is None or isinstance(written, dict):
            failures.append(('write', case['name'], written['error'] if written else 'nothing written'))
            continue
        data = bytes.fromhex(written)
        try:
            value = widen(reference.decode(data))
        except reference.DecodeError as error:
            failures.append(('write', case['name'], str(error)))
            continue
        if not is_same(value, widen(from_tagged(case['value']))):
            failures.append(('write', case['name'], 'wrote %s' % reference.get_hex_text(data[:12])))
        elif data != bytes.fromhex(case['hex']):
            failures.append(('bytes', case['name'], 'wrote %s' % reference.get_hex_text(data[:12])))
        if netcom_reads[index] is not None and not netcom_reads[index]:
            failures.append(('netcom', case['name'], 'netcom_cli dump refused %s' % reference.get_hex_text(data[:12])))
    return count, failures


def get_surprise(configuration, check, case_name):
    """Return the index of the known behaviour that explains a failed check, None for a real failure."""
    for index, (configurations, surprise_check, pattern, _) in enumerate(SURPRISES):
        if configuration in configurations and check == surprise_check and re.match(pattern, case_name):
            return index
    return None


def check_shapes(results, shapes, cases, build_directory):
    """Check the shapes of a peer: Go structs against the fleet sample of netcom, msgpackr records."""
    golden = dict((case['name'], bytes.fromhex(case['hex'])) for case in cases)
    sample = golden['fleet sample-float']
    for name, shape in sorted(shapes.items()):
        written = shape.get('written')
        if not isinstance(written, str):
            results.check('shape %s' % name, False, 'nothing written')
            continue
        data = bytes.fromhex(written)
        if name == 'msgpackr records':
            print_surprise(results, 'shape %s' % name, get_netcom_reads(build_directory, [data]) == [False],
                           'useRecords: true writes a record extension 0x72 followed by the record definition, bytes '
                           'that only msgpackr reads and netcom refuses; useRecords: false writes maps')
            continue
        value = reference.decode(data)
        if name == 'go as_array struct fixed':
            results.check('shape %s writes the bytes of MSGPACK_DEFINE_ARRAY' % name, data == sample,
                          'wrote %s' % reference.get_hex_text(data))
        elif name == 'go as_array struct':
            surprise = is_same(value, reference.decode(sample)) and data != sample
            print_surprise(results, 'shape %s' % name, surprise, 'the fields uint8 go out as uint 8, which netcom '
                           'reads; UseCompactInts(true) writes the bytes of MSGPACK_DEFINE_ARRAY')
        elif name == 'go struct without as_array':
            print_surprise(results, 'shape %s' % name, isinstance(value, (dict, reference.Map)),
                           'a struct goes out as a map of its field names; MSGPACK_DEFINE_ARRAY reads an array, '
                           'as_array writes one')
        else:
            results.check('shape %s writes maps' % name,
                          isinstance(value, list) and all(isinstance(element, (dict, reference.Map))
                                                          for element in value),
                          'wrote %s' % reference.get_hex_text(data[:12]))


def print_surprise(results, name, happened, reason):
    """Print a known behaviour that happened as a surprise, or FAILED when it no longer happens."""
    if happened:
        results.passed += 1
        print('surprise %s: %s' % (name, reason))
    else:
        results.check(name, False, 'the known behaviour no longer happens: %s' % reason)


def get_netcom_checks(build_directory, cases, outcome):
    """Return for each case whether netcom reads what the peer wrote, None where the bytes equal the reference."""
    reads = [None] * len(cases)
    indexes = []
    for index, case in enumerate(cases):
        written = outcome.get(case['name'], {}).get('written')
        if isinstance(written, str) and written != case['hex']:
            indexes.append(index)
    if not indexes:
        return reads

    # netcom must read the bytes of the peer whenever it reads the bytes of the reference
    peer_reads = get_netcom_reads(build_directory, [bytes.fromhex(outcome[cases[index]['name']]['written'])
                                                    for index in indexes])
    reference_reads = get_netcom_reads(build_directory, [bytes.fromhex(cases[index]['hex']) for index in indexes])
    for position, index in enumerate(indexes):
        reads[index] = peer_reads[position] or not reference_reads[position]
    return reads


def main():
    """Write the cases, run the peer, check its results and print the counts, return 0 when no check failed."""
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument('build_directory', help='build directory of netcom, for example build')
    parser.add_argument('work_directory', help='directory of the peer, it gets cases.json and results.json')
    parser.add_argument('peer_command', nargs=argparse.REMAINDER, help='command that runs the peer')
    arguments = parser.parse_args()
    if not arguments.peer_command:
        parser.error('the peer command is missing')
    build_directory = os.path.abspath(arguments.build_directory)
    work_directory = os.path.abspath(arguments.work_directory)

    # netcom reads what the peer wrote, so a run without its program would prove less than it says
    if interop_test.get_program(build_directory, CLI_PROGRAM) is None:
        print('peer_test: %s is not built in %s' % (CLI_PROGRAM, build_directory), file=sys.stderr)
        return 1

    # write the cases and run the peer
    cases = get_cases()
    cases_path = os.path.join(work_directory, 'cases.json')
    results_path = os.path.join(work_directory, 'results.json')
    with open(cases_path, 'w') as output:
        json.dump(cases, output)
    completed = subprocess.run(arguments.peer_command + [cases_path, results_path], cwd=work_directory,
                               timeout=PEER_TIMEOUT)
    if completed.returncode != 0:
        print('peer_test: the peer ended with exit code %d' % completed.returncode, file=sys.stderr)
        return 1
    with open(results_path) as source:
        results = json.load(source)
    print(', '.join('%s %s' % pair for pair in sorted(results['versions'].items())))

    # every configuration: its failures are known surprises or real failures
    counts = interop_test.Results()
    happened = set()
    for name, outcome in sorted(results['configurations'].items()):
        netcom_reads = get_netcom_checks(build_directory, cases, outcome)
        count, failures = get_failures(cases, outcome, netcom_reads)
        explained = {}
        for check, case_name, reason in failures:
            index = get_surprise(name, check, case_name)
            if index is None:
                counts.check('%s %s %s' % (name, check, case_name), False, reason)
                continue
            happened.add((name, index))
            explained.setdefault(index, []).append(case_name)
        counts.check('%s: %d checks' % (name, count - len(failures)), True)
        counts.passed += count - len(failures) - 1
        for index, case_names in sorted(explained.items()):
            counts.passed += len(case_names) - 1
            print_surprise(counts, '%s %s %s%s' % (name, SURPRISES[index][1], case_names[0],
                                                   ' and %d more' % (len(case_names) - 1) if len(case_names) > 1
                                                   else ''), True, SURPRISES[index][3])

    # a known behaviour that did not happen means that the library changed
    for index, (configurations, check, pattern, reason) in enumerate(SURPRISES):
        for name in configurations:
            if name in results['configurations'] and (name, index) not in happened:
                print_surprise(counts, '%s %s %s' % (name, check, pattern), False, reason)
    check_shapes(counts, results.get('shapes', {}), cases, build_directory)
    print('%d passed, %d failed, %d skipped' % (counts.passed, counts.failed, counts.skipped))
    return 1 if counts.failed else 0


if __name__ == '__main__':
    sys.exit(main())
