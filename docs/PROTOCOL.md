# netcom Protocol Specification, Version 1

This document specifies the netcom message protocol: the envelope that frames every message, the generic messages, the
error codes, the rules by which the protocol grows, the limits of a build, the record of the journal file and the way
that messages travel in ZeroMQ frames. It is normative for
the C++ library in `message/`, `transport/` and `patterns/` and for the Python reference in
`tools/msgpack_reference.py`; the interop test in `tools/interop/` checks both against the pip package `msgpack`.

The key words MUST, MUST NOT, SHOULD and MAY are used as in RFC 2119.

## 1. Scope and assumptions

- A message is one MessagePack object. MessagePack is specified at `github.com/msgpack/msgpack/blob/master/spec.md`;
  netcom writes every integer in its smallest format and every string as `str`, every byte string as `bin`.
- ZeroMQ delivers whole frames, so the protocol needs no length field and no resynchronisation on a socket. The journal
  file of section 7 is the one byte stream of netcom, and it carries a CRC32 per record for that reason.
- A message is untrusted until a reader has decoded it. Section 6 lists the limits that a reader applies before it
  allocates anything for the message.
- Multi-byte integers inside MessagePack are big-endian, as the MessagePack format says. The one number that netcom
  writes outside MessagePack, the credit of a worker (section 8.4), is big-endian too.

## 2. Envelope

Every netcom message travels inside an envelope: an array of five elements.

| Index | Field | MessagePack type | Description |
|------:|-------|------------------|-------------|
| 0 | `version` | unsigned integer, at most 255 | Protocol version, `1` in this document |
| 1 | `messageType` | unsigned integer, at most 65535 | Type of the body, see section 2.1 |
| 2 | `requestId` | unsigned integer, 64 bits | Number that pairs a response with its request, `0` for a message without one |
| 3 | `sentTime` | integer, 64 bits signed | Wall time of the sender in milliseconds since 1970-01-01 00:00:00 UTC |
| 4 | `body` | `bin` | The MessagePack bytes of the message itself |

Design rules that follow from the table:

- The body is nested as `bin`, not as an inline object. A broker reads the first four fields and forwards the body
  without decoding it, and a message authentication code covers the raw bytes of the body.
- The version is the first element of every version of the layout, so a reader knows the layout before it reads any
  other field. A reader of version 1 answers every other version with `UNSUPPORTED_VERSION`.
- The wall time is the system clock of the sender. Receivers measure their own timeouts and deadlines with a steady
  clock and use `sentTime` for logs, ordering across hosts and age checks. A receiver that rejects old messages sizes a
  skew window of its own, netcom does not reject a message because of its time.
- An envelope keeps the bytes that it was built from or decoded from. A forwarded envelope is byte for byte equal to the
  received one, fields that a newer version appended included.

### 2.1 Message types

The message type is an unsigned 16-bit number. Types `0x0000` to `0x00FF` belong to the library, every case study owns a
range of its own above that.

| Value | Name | Body |
|------:|------|------|
| `0x0000` | `UNKNOWN` | never sent, the name of a number that the receiver does not know |
| `0x0001` | `HEARTBEAT` | section 3.1 |
| `0x0002` | `ERROR_RESPONSE` | section 3.2 |
| `0x0003` | `CONTROL_REQUEST` | section 3.3 |
| `0x0004` | `CONTROL_RESPONSE` | section 3.4 |

A receiver that does not implement the type of a well formed envelope answers with an `ERROR_RESPONSE` whose status is
`UNSUPPORTED_MESSAGE_TYPE` and whose request id is the request id of the envelope (section 4). A message type is never
reused for another layout.

### 2.2 Example

The envelope with message type 3, request id 1, sent time 1700000000123 and the body `82 A4 6E 61 6D 65 A4 70 69 6E 67
A5 63 6F 75 6E 74 03` (the map `{"name": "ping", "count": 3}`) is 33 bytes:

```
95                                  array of 5
01                                  version 1
03                                  message type 3
01                                  request id 1
CF 00 00 01 8B CF E5 68 7B          sent time 1700000000123 (uint 64: the value is above 4294967295)
C4 12                               bin 8 of 18 bytes
82 A4 6E 61 6D 65 A4 70 69 6E 67 A5 63 6F 75 6E 74 03     the body
```

The released envelopes are golden files in `tests/test_data/protocol/envelope-v1-*.msgpack`. The Python reference
writes them (`tools/msgpack_reference.py --protocol`), `tests/test_MessageCompatibility.cpp` reads every one with the
C++ reader and builds it again byte for byte, and `tools/interop/interop_test.py` decodes it with the pip package.

### 2.3 Extension types

MessagePack leaves the meaning of the extension types 0 to 127 to the application. netcom registers them here, in
`core/include/Definitions.h`, before a message uses one.

| Type | Name | Data |
|-----:|------|------|
| `-1` | timestamp | The timestamp extension of MessagePack in its 4, 8 or 12 byte layout, read as wall time in milliseconds |
| `-128` to `-2` | reserved | Types of MessagePack, a netcom writer never writes them |
| `0` to `127` | free | Not used in version 1, a case study registers a type here before it sends it |

A reader that gets an extension of a type that it does not expect refuses the field as `MALFORMED_PAYLOAD`. The data of
an extension is at most the maximum extension size of section 6.

## 3. Generic messages

The body of a generic message is an array. The field counts are constants of `core/include/Definitions.h`.

### 3.1 Heartbeat (`0x0001`), 2 fields

| Index | Field | Type | Description |
|------:|-------|------|-------------|
| 0 | `name` | `str` | Name of the sending peer, at most the maximum string size |
| 1 | `heartbeatCounter` | unsigned integer, 64 bits | Counter that grows with every heartbeat of the peer |

### 3.2 Error response (`0x0002`), 2 fields

| Index | Field | Type | Description |
|------:|-------|------|-------------|
| 0 | `status` | unsigned integer, at most 255 | Reason of the refusal, a value of section 4 |
| 1 | `requestId` | unsigned integer, 64 bits | Request id of the refused request, `0` when the request had none that could be read |

A receiver refuses a status that section 4 does not list. The envelope that carries an error response has the
message type `ERROR_RESPONSE` and the same request id as the refused request.

### 3.3 Control request (`0x0003`), 1 field

| Index | Field | Type | Description |
|------:|-------|------|-------------|
| 0 | `command` | unsigned integer, at most 255 | `1` STATUS, `2` STATISTICS, `3` STOP; `0` is unknown and never sent |

### 3.4 Control response (`0x0004`), 3 fields

| Index | Field | Type | Description |
|------:|-------|------|-------------|
| 0 | `command` | unsigned integer, at most 255 | The command that the response answers |
| 1 | `statusText` | `str` | Status text of the program |
| 2 | `statistics` | array | Zero or more statistics, each an array of 2 fields: `name` (`str`) and `value` (unsigned integer, 64 bits) |

A response to a command other than STATISTICS SHOULD carry an empty statistics array.

## 4. Error codes

The status of a decoding or a request is a `MessageStatusType`. Its number is the code that an error response carries.

| Code | Name | Meaning |
|-----:|------|---------|
| 0 | `UNKNOWN` | Reason not given or not understood |
| 1 | `DECODED` | The message is decoded, never sent as an error |
| 2 | `TOO_LARGE` | The message is above the maximum message size |
| 3 | `TRUNCATED` | The message ends inside an object |
| 4 | `MALFORMED_PAYLOAD` | The bytes do not form the expected message: wrong type, wrong field count, bad UTF-8, value out of range |
| 5 | `LIMIT_EXCEEDED` | An object is above a limit of section 6 |
| 6 | `TRAILING_BYTES` | Bytes follow the message |
| 7 | `OUT_OF_MEMORY` | Memory for the message is not available |
| 8 | `UNSUPPORTED_VERSION` | The envelope version is not the protocol version of the receiver |
| 9 | `UNSUPPORTED_MESSAGE_TYPE` | The receiver does not implement the message type |
| 10 | `BUSY` | The receiver can not handle the message now: the peer is above its rate or its number of pending requests |

A number is never reused for another meaning. A new code takes the next number, and a reader that gets a number that it
does not know treats the message as `MALFORMED_PAYLOAD`.

An error response answers a request that a server can not or will not handle. Its request id is the request id of the
envelope. When the envelope itself could not be read, for example for a version error or a malformed frame, the request
id is `0`.

## 5. Versioning and evolution

The protocol grows by appending, so that an old reader and a new writer, and a new reader and an old writer, understand
each other.

1. **Appending fields is compatible.** A newer version of a message layout appends fields behind the last field of the
   older layout and changes nothing before them. A reader reads the fields that it knows and leaves the rest unread,
   and the envelope keeps them in its bytes for a broker to forward. This holds for the envelope (5 fields) and for the
   body of every generic message.
2. **Anything else is a new version.** Removing, reordering, inserting or retyping a field, changing the meaning of a
   value or changing the form of the message (array to map) changes `version` of the envelope, the first element of an
   array in every version. A reader of version 1 refuses an array with another version with `UNSUPPORTED_VERSION` before
   it reads another field. The version is the only field that no change may move.
3. **A reader never fills in a field that is missing.** A message with fewer fields than the layout that its version
   released is `MALFORMED_PAYLOAD`, there are no silent defaults. A reader that knows appended fields sees from the
   length of the array whether the writer sent them. A field that a writer may leave empty is sent as `nil` and read
   as such.
4. **Numbers are never reused.** Message types, status codes and command numbers keep their meaning for ever.
5. **Layouts are arrays.** A message is an array in the order of its fields, the smallest form. A map form of the
   envelope costs 10 bytes more with one-letter keys and 44 bytes more with the names of the fields
   (`tests/test_MessageCompatibility.cpp` prints the sizes of every golden message).
6. **Every released message has a golden file.** The bytes of a released message never change. The test of a new version
   reads the golden files of the old ones.

The compatibility matrix of an envelope is:

| Writer | Reader | Result |
|--------|--------|--------|
| version 1 | version 1 | decoded |
| version 1 with appended fields | version 1 | decoded, appended fields kept in the bytes |
| version 1 | version 1 that knows appended fields | decoded, the reader sees the end of the array and reads no appended field |
| version 2 | version 1 | `UNSUPPORTED_VERSION` |
| version 1 | version 2 | the reader of version 2 decides, it SHOULD read version 1 |

Appended fields keep the version number: a writer with appended fields still sends `version` 1.

## 6. Limits

A reader checks a message against the limits of its build before it allocates the objects of the message. The values
are constants of the build (`MAXIMUM_*` in `CMakeLists.txt`, `core/include/Settings.h`). The second column is the
default build, the third the small-limit build of `tools/run_small_limit_test.sh` that the tests run on a second time.

| Limit | Default | Small-limit | Meaning |
|-------|--------:|------------:|---------|
| `MAXIMUM_MESSAGE_SIZE` | 65536 | 1024 | Bytes of one frame, enforced by ZeroMQ (`ZMQ_MAXMSGSIZE`) and again by the reader |
| `MAXIMUM_FRAME_COUNT` | 8 | 4 | Frames of one multipart message |
| `MAXIMUM_ARRAY_SIZE` | 4096 | 16 | Elements of one array |
| `MAXIMUM_MAP_SIZE` | 64 | 8 | Pairs of one map |
| `MAXIMUM_STRING_SIZE` | 4096 | 128 | Bytes of one string |
| `MAXIMUM_BINARY_SIZE` | 61440 | 768 | Bytes of one binary, so the body of an envelope fits a frame with its header |
| `MAXIMUM_EXTENSION_SIZE` | 16 | 16 | Bytes of the data of one extension, without the type byte |
| `MAXIMUM_NESTING_DEPTH` | 8 | 4 | Levels of nested arrays and maps |
| `MAXIMUM_PENDING_REQUESTS` | 64 | 4 | Requests of a peer that wait for their response |

The checks happen in this order: the size of the frame against the maximum message size, then the walk of the bytes with
the counts, the sizes and the depth, then the decoding with the same limits, then the typed readers. A message that
fails a check is refused with the status of section 4: `TOO_LARGE`, `LIMIT_EXCEEDED`, `TRUNCATED`, `MALFORMED_PAYLOAD` or
`TRAILING_BYTES`. A reader also refuses strings that are not valid UTF-8, floating point numbers that are not finite and
a timestamp extension with more than 999999999 nanoseconds.

The limits apply to the body of an envelope again when the body is decoded: the body is a message of its own.

## 7. Journal records

`MessageJournal` appends records to a binary file, `MessageStreamReader` reads them back from bytes that arrive in chunks
of any size. A record is an array of five elements.

| Index | Field | MessagePack type | Description |
|------:|-------|------------------|-------------|
| 0 | `sequence` | unsigned integer, 64 bits | Number of the record, one more than the record before, starting at 1 |
| 1 | `wallTime` | integer, 64 bits signed | Wall time of the append in milliseconds since 1970 |
| 2 | `recordType` | unsigned integer, at most 65535 | Type of the payload, chosen by the user of the journal |
| 3 | `payload` | `bin` | MessagePack bytes of the payload, at most the maximum binary size |
| 4 | `crc32` | unsigned integer, at most 4294967295 | CRC32 of the packed bytes of fields 0 to 3 |

The CRC32 is CRC-32/ISO-HDLC (polynomial `0xEDB88320` reflected, initial value and final XOR `0xFFFFFFFF`, the CRC32 of
zlib and of `binascii.crc32`). It covers the bytes after the array header `95` up to the CRC32 field, so it covers the
encoded form of the four fields and not their values. The CRC32 field is in its smallest format.

Example: sequence 1, wall time 1700000000000, record type 3 and the payload `C0` give 20 bytes.

```
95                                  array of 5
01                                  sequence 1
CF 00 00 01 8B CF E5 68 00          wall time 1700000000000
03                                  record type 3
C4 01 C0                            payload, bin 8 of 1 byte
CE 6D 34 3F 0B                      CRC32 of  01 CF 00 00 01 8B CF E5 68 00 03 C4 01 C0
```

### 7.1 Reading rules

- A record starts with the byte `95`. The reader skips every byte before it that is not `95`, and counts the skipped
  bytes.
- A record is read with the limits of section 6 and must fit into the maximum message size. A start that does not
  complete within that many bytes is given up, so a corrupt length can not hold the reader.
- A record that is not an array of exactly five elements, whose fields have another type or lie out of range, or whose
  CRC32 does not hold, is skipped one byte at a time: the reader goes on at the next `95`. Every byte that belongs to no
  intact record is counted.
- The end of the stream makes the reader skip an unfinished record the same way, so the records behind a torn record
  are found. Before the end, an unfinished record waits for the rest of its bytes.
- The result does not depend on the sizes of the chunks, a feed of single bytes reads the same records as one feed of
  the whole stream.
- The sequence is not checked by the reader. A gap in the sequence shows a record that was lost.

### 7.2 Writing rules and durability

- A record is written with one call. A journal created with `flushEveryRecord` flushes after every record, another
  one when `flush()` or `close()` is called, so a batch of records costs one flush.
- `open()` continues the sequence after the last intact record of an existing file. The bytes of a torn record of an
  earlier crash stay in the file, and the next record follows them. A reader skips them, as they form no intact record.
  A file that exists but can not be read fails `open()`, so a journal never numbers its records from 1 again on top of
  old ones.
- A flushed record survives the crash of the process. It does not survive a power cut: the system may still hold the
  bytes in its cache, and only `fsync` of the file or of the device would make them durable. netcom does not call it.
- The file is opened in binary mode. In text mode on Windows a written `0A` becomes `0D 0A` and a read `1A` ends the
  file, so a CRC32 would fail.
- A record that holds bytes of another record in its payload is not special. After a corrupt record, the reader may find
  a record that lies inside its payload, so a payload that itself holds journal records is best put in a journal of
  its own.
- The sequence of a full journal (the record with the sequence 18446744073709551615 was written) has no successor, so
  the journal refuses a new record.

The records and the fixed layout are the only part of the protocol without the append rule of section 5: a new record
layout is a new `recordType` with its own payload, the array of five stays.

## 8. ZeroMQ framing

Every netcom message is one frame that holds one envelope, with the exceptions that this section lists. The sockets of
netcom set `ZMQ_MAXMSGSIZE` to the maximum message size, so ZeroMQ closes a connection that sends a larger frame, and the
reader checks again. A multipart message has at most the maximum frame count frames.

### 8.1 Requests and responses

A client is a `DEALER` socket (never a `REQ`, which locks the step of requests and responses). It sends one frame, the
envelope, and the server answers with one frame, the envelope of the response. The response has the same request id as
the request. A client that sends the same request again after a timeout keeps the request id, so a server that handles
requests idempotently answers once.

A `ROUTER` server sees every message with the routing id of the peer as its first frame.

| Peer | Frames that the server receives | Frames that the server sends |
|------|---------------------------------|------------------------------|
| `DEALER` | routing id, envelope | routing id, envelope |
| `REQ` | routing id, empty frame, envelope | routing id, empty frame, envelope |

The empty frame is the delimiter that `REQ` adds and expects. The server answers a peer in the shape of its requests.
A message of one frame has no request and is dropped with a warning. A message with other frames is refused and
answered with an error response `MALFORMED_PAYLOAD` whose request id is `0`.

The server refuses a request without calling its handler and answers with an error response when:

- the envelope can not be decoded: the status of the decoding (section 4) with request id `0`;
- the peer sent faster than its bucket refills, or has `MAXIMUM_PENDING_REQUESTS` requests that wait for a response:
  `BUSY` with the request id of the request.

The handler of the server answers with a status. `DECODED` and a response envelope is the answer, another status is
sent as an error response with the request id of the request, for example `UNSUPPORTED_MESSAGE_TYPE`.

### 8.2 Request and response framing of `RouterServer`

The routing id is the identity of the peer, chosen by the peer or by ZeroMQ. The server keeps the identity of the peer
for the response, forgets a peer that has been silent for the deactivation period, and counts a response to a peer that
left (`ZMQ_ROUTER_MANDATORY` makes the send fail instead of dropping the response). The user id of a peer that
authenticated with ZAP is the message property `User-Id` of the envelope frame, without ZAP empty or what the peer sent.

### 8.3 Publication

A publisher is a `PUB` or `XPUB` socket. A publication is two frames.

| Frame | Content |
|------:|---------|
| 0 | the topic, bytes without a meaning for the protocol, the subscribers match its prefix |
| 1 | the envelope |

The request id of the envelope is the sequence of the topic: the first publication of a topic has the request id 1 and
every further publication of the topic one more. The sequences of different topics are independent. A subscriber keeps
the expected sequence per topic: a sequence above the expected one is a gap, and a sequence below it is a duplicate,
except the sequence 1 when the expected one is above 2, which starts the new epoch of a restarted publisher.

A publisher with `ZMQ_CONFLATE` sends one frame, because conflation keeps only the newest single-part message for each
connection of the socket, not for each topic.

| Frame | Content |
|------:|---------|
| 0 | the topic, the byte `00`, the envelope |

The topic of a conflated publication does not contain the byte `00`, so the first `00` ends the topic. A subscriber
subscribes to a prefix of the topic as for a two-frame publication.

### 8.4 Worker pool

`WorkerPool` is a broker inside one process. Its front end is a `RouterServer` with the frames of section 8.1. Its back
end is an `inproc` `ROUTER` that talks to the `DEALER` of each worker thread. The routing id of the `DEALER` of a worker
is the name of the worker.

| Direction | Frames that the receiver gets | Meaning |
|-----------|-------------------------------|---------|
| worker to broker | worker id, `READY`, credit | The worker offers credit: the frame `READY` holds the ASCII bytes `READY`, the credit is 4 bytes, big-endian |
| broker to worker | client routing id, user id, envelope | A request for the worker, it uses one credit |
| worker to broker | worker id, client routing id, envelope | The response, it returns one credit; the broker sends it to the client |

The broker passes a request to a worker with credit, in the order of the requests, and keeps the others in its queue. A
response that the client can not receive is counted as unroutable. A request that the worker did not get comes back as
an error response `BUSY` to the client, and the credit of that worker stays used up.

### 8.5 Control

A program with a control endpoint answers `CONTROL_REQUEST` envelopes with `CONTROL_RESPONSE` envelopes on a `REP`
socket. The `ControlClient` is a `DEALER` that sends what a `REQ` would send, so it can give up a request that times
out without the lock step of `REQ`.

| Direction | Frames | Meaning |
|-----------|--------|---------|
| client to server | empty frame, envelope | The `REP` socket strips the empty delimiter and hands the envelope to the server |
| server to client | empty frame, envelope | The `CONTROL_RESPONSE`, or an `ERROR_RESPONSE` |

A `REP` socket that does not answer stalls, so the server answers every request: a request of another frame count or
an envelope that can not be decoded with an error response whose request id is `0`, another message type with
`UNSUPPORTED_MESSAGE_TYPE`, an unknown command with `MALFORMED_PAYLOAD` and a request that its handler leaves without
a response with `BUSY`. `STOP` is answered before the program stops.

## 9. Not part of version 1

- Authentication and encryption of messages. CURVE and ZAP protect the connection, a message authentication code over
  the body of an envelope is a feature of a case study.
- Message compression, fragmentation and reassembly of a message above the maximum message size. The bytes go in a
  sequence of messages of the application.
- A schema language and code generation. The layouts of this document are the schema.
- msgpack-rpc. Its requests and responses are arrays that carry a type number, an id, a method and parameters; netcom
  keeps the type and the id in the envelope and the method and parameters in the body, so a broker forwards without
  decoding.
