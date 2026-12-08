# netcom Protocol Specification, Version 1

This document specifies the netcom message protocol: the envelope that frames every message, the generic messages, the
error codes, the rules by which the protocol grows and the limits of a build. It is normative for
the C++ library in `message/` and for the Python reference in
`tools/msgpack_reference.py`; the interop test in `tools/interop/` checks both against the pip package `msgpack`.

The key words MUST, MUST NOT, SHOULD and MAY are used as in RFC 2119.

## 1. Scope and assumptions

- A message is one MessagePack object. MessagePack is specified at `github.com/msgpack/msgpack/blob/master/spec.md`;
  netcom writes every integer in its smallest format and every string as `str`, every byte string as `bin`.
- ZeroMQ delivers whole frames, so the protocol needs no length field and no resynchronisation on a socket.
- A message is untrusted until a reader has decoded it. Section 6 lists the limits that a reader applies before it
  allocates anything for the message.
- Multi-byte integers inside MessagePack are big-endian, as the MessagePack format says.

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

## 9. Not part of version 1

- Authentication and encryption of messages. CURVE and ZAP protect the connection, a message authentication code over
  the body of an envelope is a feature of a case study.
- Message compression, fragmentation and reassembly of a message above the maximum message size. The bytes go in a
  sequence of messages of the application.
- A schema language and code generation. The layouts of this document are the schema.
- msgpack-rpc. Its requests and responses are arrays that carry a type number, an id, a method and parameters; netcom
  keeps the type and the id in the envelope and the method and parameters in the body, so a broker forwards without
  decoding.
