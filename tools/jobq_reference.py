"""Encode, decode and check the jobq messages with a second implementation of section 11 of docs/PROTOCOL.md.

    python3 tools/jobq_reference.py --self-test
    python3 tools/jobq_reference.py --golden DIRECTORY
    python3 tools/jobq_reference.py --dump FILE MESSAGE
    python3 tools/jobq_reference.py --list
    python3 tools/jobq_reference.py --repository DIRECTORY

The C++ classes of apps/jobq/include/JobqMessages.h are the production implementation, this one cross-checks them from
a shell without a build. It is written from section 11 of docs/PROTOCOL.md and builds on the MessagePack encoder and
decoder of tools/msgpack_reference.py, which shares no code with msgpack-c either (the msgpack package is not needed).
The self-test checks the encoder against byte strings typed from the section, never against its own output alone.

    --golden DIRECTORY    write one file per message and header variant (tests/test_data/jobq/<message>.msgpack) and
                          one file per refusal rule (invalid_<message>_<rule>.msgpack)
    --dump FILE MESSAGE   decode a file as the named message and print its fields, or the refusal
    --list                list the golden files with the message that decodes each of them
    --repository DIRECTORY  the golden files below the root of a repository (tests/test_data/jobq); a file is written
                          only when its bytes changed

A decoded message is a dict of its fields. A refused body raises Malformed, the MALFORMED_PAYLOAD of section 3.2; a
body that is not MessagePack at all raises the DecodeError of tools/msgpack_reference.py (TRUNCATED, TRAILING_BYTES,
LIMIT_EXCEEDED, ...), which the C++ side reports under the same names. A string that is not UTF-8 and a timestamp
that is not one are refused where a field is read; the value of a skipped header key and a field behind the known ones
are never looked at, as in the C++ readers.
"""

import argparse
import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))

import msgpack_reference as mp  # noqa: E402

# limits of the default build of netcom (CMakeLists.txt) and of the jobq settings (apps/jobq/include/JobqSettings.h)
MAXIMUM_MESSAGE_SIZE = 65536
MAXIMUM_ARRAY_SIZE = 4096
MAXIMUM_MAP_SIZE = 64
MAXIMUM_STRING_SIZE = 4096
MAXIMUM_BINARY_SIZE = 61440
MAXIMUM_EXTENSION_SIZE = 16
MAXIMUM_NESTING_DEPTH = 8
JOB_HEADER_RESERVE_SIZE = 512
MAXIMUM_PAYLOAD_SIZE = MAXIMUM_BINARY_SIZE - JOB_HEADER_RESERVE_SIZE
MAXIMUM_SERVICE_NAME_SIZE = 32
MAXIMUM_PEER_NAME_SIZE = 32
MAXIMUM_HEADER_KEY_COUNT = 8
MAXIMUM_WORKER_CREDIT = 64
MAXIMUM_LISTED_DEAD_LETTER_COUNT = 100

# fields of the older layout of SUBMIT, before the client name was appended (apps/jobq/include/JobqDefinitions.h)
UNNAMED_SUBMIT_FIELD_COUNT = 3

# integer ranges
UINT8 = (1 << 8) - 1
UINT32 = (1 << 32) - 1
UINT64 = (1 << 64) - 1
INT64 = (1 << 63) - 1

# message types of section 11.1
MESSAGE_TYPES = {
    'submit': 0x0201, 'accepted': 0x0202, 'rejected': 0x0203, 'ready': 0x0204, 'job': 0x0205, 'result': 0x0206,
    'failed': 0x0207, 'disconnect': 0x0208, 'chunk': 0x0209, 'credit': 0x020A, 'statistics': 0x020B,
    'trace': 0x020C, 'peer_state': 0x020D, 'dead_letters': 0x0000,
}

# numbers of section 11.4, the highest known number of every column
HIGHEST_STATUS = 16
HIGHEST_PAIR_STATE = 4
HIGHEST_EVENT = 10

# fields of every message in wire order: the name and the kind of its value
FIELDS = {
    'submit': (('jobId', 'u64'), ('header', 'header'), ('payload', 'payload'), ('clientName', 'peer')),
    'accepted': (('jobId', 'u64'), ('queuedCount', 'u64')),
    'rejected': (('jobId', 'u64'), ('status', 'status'), ('limit', 'u64')),
    'ready': (('protocolVersion', 'u8'), ('workerName', 'peer'), ('service', 'service'), ('credit', 'credit')),
    'job': (('jobId', 'u64'), ('header', 'job_header'), ('payload', 'payload')),
    'result': (('jobId', 'u64'), ('attempt', 'u32'), ('status', 'status'), ('payload', 'payload'),
               ('chunkCount', 'u64'), ('resultSize', 'u64'), ('resultChecksum', 'u32')),
    'failed': (('jobId', 'u64'), ('status', 'status'), ('attemptCount', 'u32'), ('reasonText', 'text')),
    'disconnect': (('status', 'status'), ('reasonText', 'text')),
    'chunk': (('jobId', 'u64'), ('attempt', 'u32'), ('chunkIndex', 'u64'), ('chunkCount', 'u64')),
    'credit': (('jobId', 'u64'), ('attempt', 'u32'), ('credit', 'credit')),
    'statistics': (('brokerName', 'peer'), ('pairState', 'pair_state'), ('draining', 'bool'),
                   ('counters', 'counters'), ('services', 'services')),
    'trace': (('jobId', 'u64'), ('traceId', 'u64'), ('event', 'event'), ('service', 'service'),
              ('workerName', 'peer'), ('attempt', 'u32'), ('status', 'status_or_none')),
    'peer_state': (('pairState', 'pair_state'), ('brokerName', 'peer')),
}

# valid golden files with a header that no current writer writes: version 1, a newer key, values left unread
HAND_BUILT_GOLDEN_NAMES = ('submit_v1', 'submit_extra_key', 'submit_unread_values', 'job_v1')

# fields of one dead letter and of one service row
DEAD_LETTER_FIELDS = (('jobId', 'u64'), ('clientName', 'peer'), ('service', 'service'), ('status', 'status'),
                      ('attemptCount', 'u32'), ('failedTime', 'ms'))
SERVICE_ROW_FIELDS = (('service', 'service'), ('queuedCount', 'u64'), ('runningCount', 'u64'), ('workerCount', 'u64'),
                      ('deadLetterCount', 'u64'), ('medianWait', 'ms'), ('tailWait', 'ms'))


class Malformed(Exception):
    """A body that is MessagePack but not the message: the MALFORMED_PAYLOAD of section 3.2."""


class Unreadable:
    """A string that is not UTF-8 or a timestamp that is not one: msgpack-c unpacks it, a field reader refuses it."""

    def __init__(self, kind):
        self.kind = kind

    def __repr__(self):
        return 'Unreadable(%s)' % self.kind


# ---------------------------------------------------------------------------------------------------------------------
# encoder


def get_timestamp(milliseconds):
    """Return the timestamp extension of a wall time in milliseconds."""
    seconds, remainder = divmod(milliseconds, 1000)
    return mp.Timestamp(seconds, remainder * 1000000)


def get_header(service, priority=2, deadline=0, trace=0, attempt=None):
    """Return the header of a job as its map: a deadline and a trace id of zero are not written."""
    pairs = [('service', service), ('priority', priority)]
    if deadline != 0:
        pairs.append(('deadline', get_timestamp(deadline)))
    if trace != 0:
        pairs.append(('trace', trace))
    if attempt is not None:
        pairs.append(('attempt', attempt))
    return mp.Map(pairs)


def get_row(fields, values):
    """Return the array of the values of one record, in the order of the fields."""
    return [encode_field(kind, values[name]) for name, kind in fields]


def encode_field(kind, value):
    """Return the Python value that stands for a field of a kind, a header is built by get_header."""
    if kind == 'counters':
        return [[name, count] for name, count in value]
    if kind == 'services':
        return [get_row(SERVICE_ROW_FIELDS, row) for row in value]
    return value


def get_written_fields(name, values):
    """Return the fields that a writer writes: a submission without a client name has the older layout."""
    if name == 'submit' and not values.get('clientName'):
        return FIELDS[name][:UNNAMED_SUBMIT_FIELD_COUNT]
    return FIELDS[name]


def encode_body(name, values):
    """Return the MessagePack bytes of the body of a message from the dict of its fields."""
    if name == 'dead_letters':
        return mp.encode([get_row(DEAD_LETTER_FIELDS, letter) for letter in values])
    return mp.encode(get_row(get_written_fields(name, values), values))


# ---------------------------------------------------------------------------------------------------------------------
# decoder


def read_integer(value, maximum):
    """Return an unsigned integer up to the maximum, a boolean is no integer."""
    if isinstance(value, bool) or not isinstance(value, int) or not 0 <= value <= maximum:
        raise Malformed('integer expected up to %d, got %r' % (maximum, value))
    return value


def read_text(value, maximum, minimum=0):
    """Return a str of at least the minimum and at most the maximum number of UTF-8 bytes."""
    if isinstance(value, Unreadable):
        raise Malformed('text expected, got %s' % value.kind)
    if not isinstance(value, str) or not minimum <= len(value.encode('utf-8')) <= maximum:
        raise Malformed('text of %d to %d bytes expected' % (minimum, maximum))
    return value


def read_number(value, highest, none_allowed=False):
    """Return a number of a column of section 11.4: 1 to the highest, and 0 only when a step has no outcome."""
    number = read_integer(value, UINT8)
    if not (1 <= number <= highest or (none_allowed and number == 0)):
        raise Malformed('number %d is not in the table' % number)
    return number


def read_milliseconds(value):
    """Return unsigned milliseconds that fit a signed 64 bit count."""
    return read_integer(value, INT64)


def read_timestamp(value):
    """Return a wall time in milliseconds, the sub-millisecond part is dropped as in MessageReader."""
    if isinstance(value, Unreadable):
        raise Malformed('timestamp expected, got %s' % value.kind)
    if not isinstance(value, mp.Timestamp):
        raise Malformed('timestamp expected')
    milliseconds = value.seconds * 1000 + value.nanoseconds // 1000000
    if not -(1 << 63) <= milliseconds <= INT64:
        raise Malformed('timestamp does not fit milliseconds of 64 bits')
    return milliseconds


def read_header(value, attempt_read):
    """Return the header of a job as a dict, with the defaults of section 11.2 for the keys that are missing."""
    if not isinstance(value, (dict, mp.Map)):
        raise Malformed('header must be a map')
    pairs = mp.as_pairs(value)
    if len(pairs) > MAXIMUM_HEADER_KEY_COUNT:
        raise Malformed('more than %d keys' % MAXIMUM_HEADER_KEY_COUNT)
    header = {'service': None, 'priority': 2, 'deadline': 0, 'trace': 0, 'attempt': 1}
    keys = []
    for key, element in pairs:
        if not isinstance(key, str) or len(key.encode('utf-8')) > MAXIMUM_STRING_SIZE or key in keys:
            raise Malformed('key must be text that the map has once')
        keys.append(key)
        if key == 'service':
            header['service'] = read_text(element, MAXIMUM_SERVICE_NAME_SIZE, 1)
        elif key == 'priority':
            header['priority'] = read_number(element, 3)
        elif key == 'deadline':
            header['deadline'] = read_timestamp(element)
        elif key == 'trace':
            header['trace'] = read_integer(element, UINT64)
        elif key == 'attempt' and attempt_read:
            header['attempt'] = read_integer(element, UINT32)
    if header['service'] is None:
        raise Malformed('service is missing')
    return header


def read_field(kind, value):
    """Return the Python value of a field of a kind or raise Malformed."""
    result = None
    if kind == 'u64':
        result = read_integer(value, UINT64)
    elif kind == 'u32':
        result = read_integer(value, UINT32)
    elif kind == 'u8':
        result = read_integer(value, UINT8)
    elif kind == 'ms':
        result = read_milliseconds(value)
    elif kind == 'status':
        result = read_number(value, HIGHEST_STATUS)
    elif kind == 'status_or_none':
        result = read_number(value, HIGHEST_STATUS, True)
    elif kind == 'pair_state':
        result = read_number(value, HIGHEST_PAIR_STATE)
    elif kind == 'event':
        result = read_number(value, HIGHEST_EVENT)
    elif kind == 'service':
        result = read_text(value, MAXIMUM_SERVICE_NAME_SIZE, 1)
    elif kind == 'peer':
        result = read_text(value, MAXIMUM_PEER_NAME_SIZE)
    elif kind == 'text':
        result = read_text(value, MAXIMUM_STRING_SIZE)
    elif kind == 'credit':
        result = read_integer(value, MAXIMUM_WORKER_CREDIT)
        if result < 1:
            raise Malformed('credit of %d' % result)
    elif kind == 'bool':
        if not isinstance(value, bool):
            raise Malformed('boolean expected')
        result = value
    elif kind == 'payload':
        if not isinstance(value, bytes) or len(value) > MAXIMUM_PAYLOAD_SIZE:
            raise Malformed('binary up to %d bytes expected' % MAXIMUM_PAYLOAD_SIZE)
        result = value
    elif kind == 'counters':
        if not isinstance(value, list):
            raise Malformed('array of counters expected')
        result = [read_record((('name', 'text'), ('value', 'u64')), row) for row in value]
        result = [(row['name'], row['value']) for row in result]
    elif kind == 'services':
        if not isinstance(value, list):
            raise Malformed('array of service rows expected')
        result = [read_record(SERVICE_ROW_FIELDS, row) for row in value]
    else:
        raise ValueError('unknown kind %s' % kind)
    return result


def read_record(fields, value):
    """Return the dict of the fields of an array that has at least as many elements, later ones are skipped."""
    if not isinstance(value, list) or len(value) < len(fields):
        raise Malformed('array of %d fields expected' % len(fields))
    return {name: read_field(kind, element) for (name, kind), element in zip(fields, value)}


def get_limits():
    """Return the limits of the MessageReader of the default build."""
    return mp.Limits(maximum_size=MAXIMUM_MESSAGE_SIZE, maximum_depth=MAXIMUM_NESTING_DEPTH,
                     maximum_array=MAXIMUM_ARRAY_SIZE, maximum_map=MAXIMUM_MAP_SIZE, maximum_str=MAXIMUM_STRING_SIZE,
                     maximum_bin=MAXIMUM_BINARY_SIZE, maximum_ext=MAXIMUM_EXTENSION_SIZE)


def mark_unreadable(value, data, entries):
    """Return a value with every invalid string and timestamp as Unreadable, entries walks the trace of the value."""
    start, _, end, _ = next(entries)
    if isinstance(value, str) or (isinstance(value, mp.Ext) and value.type == mp.TIMESTAMP_EXTENSION_TYPE):
        try:
            return mp.decode(data[start:end])
        except mp.DecodeError as error:
            return Unreadable(error.kind)
    if isinstance(value, mp.Map):
        pairs = []
        for key, element in value:
            marked_key = mark_unreadable(key, data, entries)
            pairs.append((marked_key, mark_unreadable(element, data, entries)))
        return mp.Map(pairs)
    if isinstance(value, dict):
        pairs = []
        for key, element in value.items():
            marked_key = mark_unreadable(key, data, entries)
            pairs.append((marked_key, mark_unreadable(element, data, entries)))
        return mp.Map(pairs)
    if isinstance(value, list):
        return [mark_unreadable(element, data, entries) for element in value]
    return value


def decode_value(data):
    """Return the MessagePack value of a body, every invalid string and timestamp in it as Unreadable."""
    try:
        return mp.decode(data, get_limits())
    except mp.DecodeError as error:
        if error.kind not in ('INVALID_TIMESTAMP', 'INVALID_UTF8'):
            raise

    # msgpack-c unpacks an invalid string or timestamp, only the reader of a field refuses it, a skipped one never
    trace = []
    value = mp.decode(data, get_limits(), trace, validate_utf8=False, decode_timestamps=False)
    return mark_unreadable(value, data, iter(trace))


def decode_body(name, data):
    """Return the fields of a named message as a dict, Malformed for a refused body, DecodeError for no MessagePack."""
    try:
        value = decode_value(data)
    except mp.DecodeError as error:
        # msgpack-c refuses the never used byte while it unpacks, the MALFORMED_PAYLOAD of MessageReader
        if error.kind == 'INVALID_FORMAT':
            raise Malformed(str(error))
        raise
    if name == 'dead_letters':
        if not isinstance(value, list) or len(value) > MAXIMUM_LISTED_DEAD_LETTER_COUNT:
            raise Malformed('array of at most %d dead letters expected' % MAXIMUM_LISTED_DEAD_LETTER_COUNT)
        return [read_record(DEAD_LETTER_FIELDS, letter) for letter in value]
    fields = FIELDS[name]
    required = UNNAMED_SUBMIT_FIELD_COUNT if name == 'submit' else len(fields)
    if not isinstance(value, list) or len(value) < required:
        raise Malformed('array of %d fields expected' % required)
    result = {}
    for (field, kind), element in zip(fields, value):
        if kind in ('header', 'job_header'):
            result[field] = read_header(element, kind == 'job_header')
        else:
            result[field] = read_field(kind, element)

    # a submission of the older layout names no client
    if name == 'submit' and len(value) < len(fields):
        result['clientName'] = ''
    return result


# ---------------------------------------------------------------------------------------------------------------------
# golden files


def get_job_fields(job_id, header, payload=b''):
    """Return the fields of a SUBMIT without a client name or of a JOB."""
    return {'jobId': job_id, 'header': header, 'payload': payload}


def get_submit_fields(job_id, header, payload, client_name):
    """Return the fields of a SUBMIT with a client name."""
    return dict(get_job_fields(job_id, header, payload), clientName=client_name)


def get_golden_entries():
    """Return the golden files as a dict from the file name to the bytes and to the message that decodes them."""
    entries = {}

    def add(name, message, values, data=None):
        entries[name] = (message, encode_body(message, values) if data is None else data)

    # a job with every header key, the deadline in the 64 bit layout of the timestamp
    deadline = 1767225600123
    add('submit', 'submit', get_job_fields(42, get_header('render', 3, deadline, 7), b'hello'))
    add('submit_minimal', 'submit', get_job_fields(1, get_header('a')))
    add('submit_limits', 'submit',
        get_job_fields(UINT64, get_header('s' * 32, 1, 1 << 40, UINT64), bytes(range(256)) * 4))
    add('submit_named', 'submit', get_submit_fields(43, get_header('render'), b'named', 'client-0000002a'))
    add('submit_named_limit', 'submit', get_submit_fields(44, get_header('render'), b'', 'c' * MAXIMUM_PEER_NAME_SIZE))
    add('submit_v1', 'submit', get_job_fields(5, mp.Map([('service', 'render')]), b'v1'))
    add('submit_extra_key', 'submit',
        get_job_fields(6, mp.Map([('service', 'render'), ('x-note', ['newer', {'writer': True}]), ('attempt', 9)]),
                       b'extra'))
    nanoseconds_deadline = mp.Raw(bytes([0xC7, 12, 0xFF]) + (10 ** 9).to_bytes(4, 'big') + (5).to_bytes(8, 'big'), None)
    unread_header = mp.Map([('service', 'render'), ('x-text', mp.Raw(b'\xa2\xff\xfe', None)),
                            ('x-time', nanoseconds_deadline)])
    add('submit_unread_values', 'submit', None,
        mp.encode([8, unread_header, b'unread', 'client-8', mp.Raw(b'\xa1\xff', None)]))
    add('job', 'job', get_job_fields((1 << 40) + 5, get_header('render', 2, 0, 0, 2), b'hello'))
    add('job_v1', 'job', get_job_fields(9, mp.Map([('service', 'render')]), b''))
    add('accepted', 'accepted', {'jobId': 42, 'queuedCount': 7})
    add('rejected', 'rejected', {'jobId': UINT64, 'status': 2, 'limit': 10000})
    add('ready', 'ready', {'protocolVersion': 2, 'workerName': 'worker-1', 'service': 'render', 'credit': 4})
    add('result_inline', 'result',
        {'jobId': 42, 'attempt': 1, 'status': 1, 'payload': b'done', 'chunkCount': 0, 'resultSize': 4,
         'resultChecksum': 0})
    add('result_chunked', 'result',
        {'jobId': 42, 'attempt': 2, 'status': 1, 'payload': b'', 'chunkCount': 3, 'resultSize': 150000,
         'resultChecksum': 0xDEADBEEF})
    add('failed', 'failed', {'jobId': 42, 'status': 6, 'attemptCount': 3, 'reasonText': 'worker lost three times'})
    add('disconnect', 'disconnect', {'status': 9, 'reasonText': 'draining'})
    add('chunk', 'chunk', {'jobId': 42, 'attempt': 1, 'chunkIndex': 2, 'chunkCount': 3})
    add('credit', 'credit', {'jobId': 42, 'attempt': 1, 'credit': 4})
    add('statistics', 'statistics',
        {'brokerName': 'broker-a', 'pairState': 3, 'draining': False,
         'counters': [('jobs.accepted', 100000), ('jobs.done', UINT64)],
         'services': [{'service': 'render', 'queuedCount': 5, 'runningCount': 2, 'workerCount': 3,
                       'deadLetterCount': 1, 'medianWait': 12, 'tailWait': 340},
                      {'service': 'encode', 'queuedCount': 0, 'runningCount': 0, 'workerCount': 1,
                       'deadLetterCount': 0, 'medianWait': 0, 'tailWait': 0}]})
    add('trace', 'trace',
        {'jobId': 42, 'traceId': 7, 'event': 4, 'service': 'render', 'workerName': 'worker-1', 'attempt': 1,
         'status': 0})
    add('trace_finished', 'trace',
        {'jobId': 42, 'traceId': 7, 'event': 6, 'service': 'render', 'workerName': '', 'attempt': 1, 'status': 1})
    add('peer_state', 'peer_state', {'pairState': 3, 'brokerName': 'broker-a'})
    add('dead_letters', 'dead_letters',
        [{'jobId': 42, 'clientName': 'client-1', 'service': 'render', 'status': 6, 'attemptCount': 3,
          'failedTime': 1767225600123},
         {'jobId': 41, 'clientName': 'client-2', 'service': 'render', 'status': 7, 'attemptCount': 1,
          'failedTime': 1767225500000}])
    add('dead_letters_empty', 'dead_letters', [])
    entries.update(get_invalid_entries())
    return entries


def get_invalid_entries():
    """Return the golden files of the refusals: each breaks one rule of section 11 and nothing else."""
    entries = {}

    def submit(rule, header, message='submit'):
        entries['invalid_%s_%s' % (message, rule)] = (message, mp.encode([1, header, b'x']))

    def ready(rule, name='worker-1', service='render', credit=1):
        entries['invalid_ready_' + rule] = ('ready', mp.encode([2, name, service, credit]))

    good = [('service', 'render')]
    submit('missing_service', mp.Map([('priority', 2)]))
    submit('empty_header', mp.Map([]))
    submit('duplicate_key', mp.Map(good + [('priority', 2), ('priority', 3)]))
    submit('duplicate_unknown_key', mp.Map(good + [('x', 1), ('x', 2)]))
    submit('nine_keys', mp.Map(good + [('k%d' % number, number) for number in range(8)]))
    submit('priority_zero', mp.Map(good + [('priority', 0)]))
    submit('priority_four', mp.Map(good + [('priority', 4)]))
    submit('priority_text', mp.Map(good + [('priority', 'high')]))
    submit('service_empty', mp.Map([('service', '')]))
    submit('service_long', mp.Map([('service', 's' * 33)]))
    submit('service_binary', mp.Map([('service', b'render')]))
    submit('deadline_integer', mp.Map(good + [('deadline', 1767225600)]))
    submit('deadline_nanoseconds', mp.Map(good + [('deadline', mp.Raw(
        bytes([0xC7, 12, 0xFF]) + (10 ** 9).to_bytes(4, 'big') + (5).to_bytes(8, 'big'), None))]))
    submit('service_not_utf8', mp.Map([('service', mp.Raw(b'\xa2\xff\xfe', None))]))
    submit('trace_text', mp.Map(good + [('trace', '7')]))
    submit('header_array', ['render'])
    submit('header_key_integer', mp.Map(good + [(1, 2)]))
    submit('attempt_text', mp.Map(good + [('attempt', 'two')]), 'job')
    submit('attempt_large', mp.Map(good + [('attempt', 1 << 32)]), 'job')
    entries['invalid_submit_client_name_long'] = ('submit', mp.encode([1, mp.Map(good), b'x', 'c' * 33]))
    entries['invalid_submit_client_name_binary'] = ('submit', mp.encode([1, mp.Map(good), b'x', b'client']))
    ready('credit_zero', credit=0)
    ready('credit_65', credit=65)
    ready('worker_name_long', name='w' * 33)
    ready('service_empty', service='')
    entries['invalid_ready_version_text'] = ('ready', mp.encode(['2', 'worker-1', 'render', 1]))
    entries['invalid_rejected_status_zero'] = ('rejected', mp.encode([1, 0, 0]))
    entries['invalid_rejected_status_17'] = ('rejected', mp.encode([1, HIGHEST_STATUS + 1, 0]))
    entries['invalid_result_status_zero'] = ('result', mp.encode([1, 1, 0, b'', 0, 0, 0]))
    entries['invalid_result_checksum_large'] = ('result', mp.encode([1, 1, 1, b'', 0, 0, 1 << 32]))
    entries['invalid_failed_text_binary'] = ('failed', mp.encode([1, 6, 1, b'text']))
    entries['invalid_disconnect_status_zero'] = ('disconnect', mp.encode([0, 'x']))
    entries['invalid_credit_zero'] = ('credit', mp.encode([1, 1, 0]))
    entries['invalid_credit_65'] = ('credit', mp.encode([1, 1, 65]))
    entries['invalid_trace_event_zero'] = ('trace', mp.encode([1, 0, 0, 'render', '', 1, 0]))
    entries['invalid_trace_status_17'] = ('trace', mp.encode([1, 0, 1, 'render', '', 1, 17]))
    entries['invalid_peer_state_zero'] = ('peer_state', mp.encode([0, 'broker-a']))
    entries['invalid_peer_state_five'] = ('peer_state', mp.encode([5, 'broker-a']))
    entries['invalid_statistics_pair_state_zero'] = ('statistics', mp.encode(['b', 0, False, [], []]))
    entries['invalid_statistics_draining_integer'] = ('statistics', mp.encode(['b', 3, 0, [], []]))
    entries['invalid_statistics_row_short'] = ('statistics', mp.encode(['b', 3, False, [], [['render', 1, 2]]]))
    entries['invalid_statistics_wait_negative'] = (
        'statistics', mp.encode(['b', 3, False, [], [['render', 1, 2, 3, 4, -1, 0]]]))
    letter = [1, 'client-1', 'render', 6, 3, 1767225600123]
    entries['invalid_dead_letters_101'] = ('dead_letters', mp.encode([letter] * 101))
    entries['invalid_dead_letters_status_zero'] = ('dead_letters', mp.encode([[1, 'c', 'render', 0, 3, 0]]))
    entries['invalid_dead_letters_not_array'] = ('dead_letters', mp.encode({'jobId': 1}))
    entries['invalid_accepted_negative'] = ('accepted', mp.encode([-1, 0]))
    entries['invalid_accepted_short'] = ('accepted', mp.encode([1]))
    return entries


def write_golden(directory):
    """Write the golden files and print a summary, a file is written only when its bytes changed."""
    entries = get_golden_entries()
    os.makedirs(directory, exist_ok=True)
    changed = 0
    for name, (_, data) in sorted(entries.items()):
        path = os.path.join(directory, name + '.msgpack')
        if os.path.exists(path):
            with open(path, 'rb') as existing:
                if existing.read() == data:
                    continue
        with open(path, 'wb') as output:
            output.write(data)
        changed += 1
    print('%s: %d files, %d written' % (directory, len(entries), changed))


# ---------------------------------------------------------------------------------------------------------------------
# self-test


def get_spec_vectors():
    """Return bytes typed from section 11 with the message and the fields that they must decode to."""
    return [
        # ACCEPTED: jobId 42, queuedCount 300
        ('accepted', bytes.fromhex('92 2a cd 01 2c'), {'jobId': 42, 'queuedCount': 300}),
        # REJECTED: jobId 1, status QUEUE_FULL, limit 10000
        ('rejected', bytes.fromhex('93 01 02 cd 27 10'), {'jobId': 1, 'status': 2, 'limit': 10000}),
        # READY: version 2, worker "w", service "s", credit 64
        ('ready', bytes.fromhex('94 02 a1 77 a1 73 40'),
         {'protocolVersion': 2, 'workerName': 'w', 'service': 's', 'credit': 64}),
        # SUBMIT with a header that holds the service and the priority 3 and a payload of two bytes
        ('submit', bytes.fromhex('93 07 82 a7 73 65 72 76 69 63 65 a1 73 a8 70 72 69 6f 72 69 74 79 03 c4 02 01 02'),
         {'jobId': 7, 'header': {'service': 's', 'priority': 3, 'deadline': 0, 'trace': 0, 'attempt': 1},
          'payload': b'\x01\x02', 'clientName': ''}),
        # SUBMIT of version 1: the header holds the service only
        ('submit', bytes.fromhex('93 07 81 a7 73 65 72 76 69 63 65 a1 73 c4 00'),
         {'jobId': 7, 'header': {'service': 's', 'priority': 2, 'deadline': 0, 'trace': 0, 'attempt': 1},
          'payload': b'', 'clientName': ''}),
        # SUBMIT with the appended client name "c"
        ('submit', bytes.fromhex('94 07 81 a7 73 65 72 76 69 63 65 a1 73 c4 00 a1 63'),
         {'jobId': 7, 'header': {'service': 's', 'priority': 2, 'deadline': 0, 'trace': 0, 'attempt': 1},
          'payload': b'', 'clientName': 'c'}),
        # PEER_STATE: ACTIVE of broker "b"
        ('peer_state', bytes.fromhex('92 03 a1 62'), {'pairState': 3, 'brokerName': 'b'}),
        # CREDIT: job 5, attempt 1, 4 chunks
        ('credit', bytes.fromhex('93 05 01 04'), {'jobId': 5, 'attempt': 1, 'credit': 4}),
        # the empty dead letter listing
        ('dead_letters', bytes.fromhex('90'), []),
    ]


def get_encoded_vectors():
    """Return bytes that the encoder must write, typed from section 11: the smallest format of every integer."""
    return [
        ('accepted', {'jobId': 42, 'queuedCount': 300}, bytes.fromhex('92 2a cd 01 2c')),
        ('accepted', {'jobId': UINT64, 'queuedCount': 0}, bytes.fromhex('92 cf ff ff ff ff ff ff ff ff 00')),
        ('credit', {'jobId': 256, 'attempt': 65536, 'credit': 4}, bytes.fromhex('93 cd 01 00 ce 00 01 00 00 04')),
        ('peer_state', {'pairState': 4, 'brokerName': 'b'}, bytes.fromhex('92 04 a1 62')),
        # a submission with a client name appends it, one without writes the older layout of three fields
        ('submit', {'jobId': 7, 'header': mp.Map([('service', 's')]), 'payload': b'', 'clientName': 'c'},
         bytes.fromhex('94 07 81 a7 73 65 72 76 69 63 65 a1 73 c4 00 a1 63')),
        ('submit', {'jobId': 7, 'header': mp.Map([('service', 's')]), 'payload': b'', 'clientName': ''},
         bytes.fromhex('93 07 81 a7 73 65 72 76 69 63 65 a1 73 c4 00')),
    ]


def check_vectors(failures):
    """Check the decoder and the encoder against the bytes typed from the section."""
    for name, data, expected in get_spec_vectors():
        try:
            decoded = decode_body(name, data)
        except (Malformed, mp.DecodeError) as error:
            failures.append('vector %s %s: %s' % (name, data.hex(), error))
            continue
        if decoded != expected:
            failures.append('vector %s %s decodes to %r' % (name, data.hex(), decoded))
    for name, values, expected in get_encoded_vectors():
        data = encode_body(name, values)
        if data != expected:
            failures.append('encoding of %s is %s, expected %s' % (name, data.hex(), expected.hex()))


def encode_decoded(message, decoded):
    """Return the bytes of decoded fields written again, a header with the keys that get_header writes."""
    if message == 'dead_letters':
        return encode_body(message, decoded)
    values = dict(decoded)
    if message in ('submit', 'job'):
        header = decoded['header']
        attempt = header['attempt'] if message == 'job' else None
        values['header'] = get_header(header['service'], header['priority'], header['deadline'], header['trace'],
                                      attempt)
    return encode_body(message, values)


def check_golden(failures):
    """Check that every valid file decodes, re-encodes to its bytes, and that every invalid file is refused."""
    for name, (message, data) in sorted(get_golden_entries().items()):
        try:
            decoded = decode_body(message, data)
        except Malformed as error:
            if not name.startswith('invalid_'):
                failures.append('%s is refused: %s' % (name, error))
            continue
        except mp.DecodeError as error:
            failures.append('%s is no MessagePack: %s' % (name, error))
            continue
        if name.startswith('invalid_'):
            failures.append('%s is accepted' % name)
        elif name not in HAND_BUILT_GOLDEN_NAMES and encode_decoded(message, decoded) != data:
            failures.append('%s does not re-encode to its bytes' % name)


def check_rules(failures):
    """Check the refusals that need a body no golden file holds."""
    big = MAXIMUM_PAYLOAD_SIZE + 1
    refused = [
        ('submit', mp.encode([1, get_header('a'), b'x' * big])),
        ('result', mp.encode([1, 1, 1, b'x' * big, 0, 0, 0])),
        ('accepted', bytes.fromhex('92 01')),
        ('accepted', bytes.fromhex('92 01 02 ff')),
        ('accepted', mp.encode([1, 2])[:2]),
        ('failed', mp.encode([1, 6, 1, mp.Raw(b'\xa1\xff', None)])),
    ]
    for name, data in refused:
        try:
            decode_body(name, data)
            failures.append('%s of %d bytes is accepted' % (name, len(data)))
        except (Malformed, mp.DecodeError):
            pass
    accepted = [
        ('submit', mp.encode([1, get_header('a'), b'x' * MAXIMUM_PAYLOAD_SIZE])),
        ('submit', mp.encode([1, mp.Map([('service', 'a')] + [('k%d' % number, number) for number in range(7)]), b''])),
        ('accepted', mp.encode([1, 2, 'a newer field'])),
        ('accepted', mp.encode([1, 2, mp.Raw(b'\xa1\xff', None)])),
        ('trace', mp.encode([1, 0, 1, 'render', '', 1, 0])),
    ]
    for name, data in accepted:
        try:
            decode_body(name, data)
        except (Malformed, mp.DecodeError) as error:
            failures.append('%s of %d bytes is refused: %s' % (name, len(data), error))
    if get_timestamp(1500) != mp.Timestamp(1, 500000000) or get_timestamp(-1) != mp.Timestamp(-1, 999000000):
        failures.append('get_timestamp rounds wrong')
    if read_timestamp(mp.Timestamp(1, 999999999)) != 1999:
        failures.append('read_timestamp does not drop the sub-millisecond part')


def check_files(failures):
    """Check that writing the golden files into a fresh directory is repeatable."""
    import tempfile
    with tempfile.TemporaryDirectory() as directory:
        entries = get_golden_entries()
        for name, (_, data) in entries.items():
            with open(os.path.join(directory, name + '.msgpack'), 'wb') as output:
                output.write(data)
        if sorted(os.listdir(directory)) != sorted(name + '.msgpack' for name in entries):
            failures.append('golden directory holds other files than the entries')
    if get_golden_entries() != entries:
        failures.append('golden entries are not repeatable')


def self_test():
    """Check the encoder and the decoder against section 11, return the exit code."""
    failures = []
    check_vectors(failures)
    check_golden(failures)
    check_rules(failures)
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
    parser.add_argument('--golden', metavar='DIRECTORY', help='write the golden files of the jobq messages')
    parser.add_argument('--dump', nargs=2, metavar=('FILE', 'MESSAGE'),
                        help='decode a file as a message (%s)' % ', '.join(sorted(MESSAGE_TYPES)))
    parser.add_argument('--list', action='store_true', help='list the golden files and their messages')
    parser.add_argument('--repository', metavar='DIRECTORY',
                        help='write the golden files below the root of a repository')
    return parser, parser.parse_args()


def run_dump(path, name):
    """Print the fields of a file decoded as a message, exit code 1 for a refusal."""
    if name not in MESSAGE_TYPES:
        raise ValueError('unknown message %s' % name)
    with open(path, 'rb') as source:
        data = source.read()
    try:
        print(decode_body(name, data))
    except (Malformed, mp.DecodeError) as error:
        print('refused: %s' % error)
        return 1
    return 0


def main():
    """Run the mode of the command line, a file that cannot be read is exit code 1."""
    parser, arguments = parse_arguments()
    if arguments.self_test:
        return self_test()
    handled = False
    result = 0
    try:
        if arguments.golden is not None:
            handled = True
            write_golden(arguments.golden)
        if arguments.repository is not None:
            handled = True
            write_golden(os.path.join(arguments.repository, 'tests', 'test_data', 'jobq'))
        if arguments.list:
            handled = True
            for name, (message, data) in sorted(get_golden_entries().items()):
                print('%-40s %-12s %6d bytes' % (name + '.msgpack', message, len(data)))
        if arguments.dump is not None:
            handled = True
            result = run_dump(*arguments.dump)
    except (OSError, ValueError) as error:
        print('jobq_reference: %s' % error, file=sys.stderr)
        return 1
    if not handled:
        parser.print_help()
        return 2
    return result


if __name__ == '__main__':
    sys.exit(main())
