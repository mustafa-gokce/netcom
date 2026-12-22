# netcom Protocol Specification, Version 1

This document specifies the netcom message protocol: the envelope that frames every message, the generic messages, the
error codes, the rules by which the protocol grows, the limits of a build, the record of the journal file and the way
that messages travel in ZeroMQ frames; sections 10 to 13 add the messages of the four case studies. It is normative for
the C++ library in `message/`, `transport/` and `patterns/` and for the Python reference in
`tools/msgpack_reference.py`; the interop test in `tools/interop/` checks both against the pip package `msgpack`, and
`run_js.sh` and `run_go.sh` there against the JavaScript and Go packages that netcom's peers use.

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
| `1` | money | An amount of money, `MONEY_EXTENSION_TYPE`; its layout belongs to the ledger case study |
| `-128` to `-2` | reserved | Types of MessagePack, a netcom writer never writes them |
| `0`, `2` to `127` | free | Not used in version 1, a case study registers a type here before it sends it |

A reader that gets an extension of a type that it does not expect refuses the field as `MALFORMED_PAYLOAD`. The data of
an extension is at most the maximum extension size of section 6.

The MessagePack specification gives three choices for an extension type that a program does not know: reject it, keep
it as opaque data, or pass it on untouched. The typed readers of netcom, such as the fleet decoder and the money of the
ledger, reject it; `MessageReader` and `MessageInspector` keep it as a type and its bytes; a broker forwards the body of
an envelope without looking inside. A type number means something only within one registry: Tarantool's decimal is the
extension 1 as well, and Fluentd's EventTime is the extension 0 (`tests/test_ProductionSamples.cpp`, L142).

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
  decoding. `message/include/RpcMessage.h` speaks msgpack-rpc to the peers that use it, such as Neovim (L140).

## 10. ledger, the banking ledger (`0x0100` to `0x01FF`)

The ledger owns the message types `0x0100` to `0x01FF` (`apps/ledger/include/LedgerDefinitions.h`). Every body is an
array of the fields below in this order; a reader takes an array with more fields and ignores the ones it does not
know (section 5), and refuses a missing field, a field of another type or a value outside its range with
`MALFORMED_PAYLOAD`. `money` is the extension type 1: 11 bytes, the amount in minor units as a big-endian int64,
then the three ASCII letters of an ISO 4217 code of the currency table (EUR, USD, GBP, CHF, TRY with 2 decimal
places, JPY with 0, KWD with 3); an unknown code is refused like a malformed field. `key` is `bin` of exactly 16
bytes. `token` is the session token of section 10.3 as `bin`, empty without a login. The golden files are
`tests/test_data/ledger/*.msgpack`, written by `tools/ledger_reference.py --golden`.

| Value | Name | Fields |
|------:|------|--------|
| `0x0101` | `LOGIN_REQUEST` | `userName` str, `password` str |
| `0x0102` | `LOGIN_RESPONSE` | `status`, `token` bin, `expiryTime` timestamp |
| `0x0103` | `OPEN_ACCOUNT_REQUEST` | `requestKey` key, `accountName` str, `openingAmount` money, `token` |
| `0x0105` | `DEPOSIT_REQUEST` | `requestKey` key, `accountName` str, `amount` money, `token` |
| `0x0107` | `WITHDRAW_REQUEST` | `requestKey` key, `accountName` str, `amount` money, `token` |
| `0x0109` | `TRANSFER_REQUEST` | `requestKey` key, `fromAccountName` str, `toAccountName` str, `amount` money, `token` |
| `0x010A` | `ENTRY_RESPONSE` | `status`, `entryId` uint 64, `balance` money |
| `0x010B` | `BALANCE_REQUEST` | `accountName` str, `token` |
| `0x010C` | `BALANCE_RESPONSE` | `status`, `balance` money, `heldAmount` money |
| `0x010D` | `STATEMENT_REQUEST` | `accountName` str, `afterEntryId` uint 64, `maximumLineCount` uint 32, `token` |
| `0x010E` | `STATEMENT_RESPONSE` | `status`, `lines` array of [`entryId` uint 64, `entryKind` uint 8, `amount` money, `balanceAfter` money, `wallTime` timestamp], `more` bool |
| `0x010F` | `HOLD_REQUEST` | `requestKey` key, `holdKey` key, `accountName` str, `amount` money, `ownerName` str |
| `0x0111` | `CREDIT_REQUEST` | `requestKey` key, `holdKey` key, `accountName` str, `amount` money |
| `0x0113` | `SETTLE_REQUEST` | `requestKey` key, `holdKey` key |
| `0x0115` | `REVERSE_REQUEST` | `requestKey` key, `holdKey` key |
| `0x0117` | `AUDIT_RANGE_REQUEST` | `firstSequence` uint 64, `lastSequence` uint 64 |
| `0x0118` | `AUDIT_RANGE_RESPONSE` | `status`, `records` array of `AUDIT_RECORD` bodies, `headSequence` uint 64 |
| `0x0119` | `AUDIT_RECORD` | `entryBytes` bin (an audit entry), `recordHash` bin of 32 bytes |
| `0x011A` | `AUDIT_HEAD` | `shardName` str, `headSequence` uint 64, `headHash` bin of 32 bytes |

The types `0x0104`, `0x0106`, `0x0108`, `0x0110`, `0x0112`, `0x0114` and `0x0116` are reserved: every request that
posts an entry is answered with an `ENTRY_RESPONSE`. A request that does not decode is answered with the
`ERROR_RESPONSE` of section 3.2; a request that decodes is always answered with its response type and a status.

### 10.1 Ledger status

`status` is an unsigned integer of at most 255 (`LedgerStatusType`): `1` ACCEPTED, `2` INSUFFICIENT_FUNDS, `3`
UNKNOWN_ACCOUNT, `4` DUPLICATE_REQUEST, `5` NOT_AUTHORISED, `6` STORAGE_FULL, `7` CURRENCY_MISMATCH, `8`
INVALID_AMOUNT, `9` AMOUNT_OVERFLOW, `10` ACCOUNT_EXISTS, `11` INVALID_ACCOUNT_NAME, `12` UNKNOWN_CURRENCY, `13`
STALE_REQUEST, `14` NOT_AUTHENTICATED, `15` SESSION_EXPIRED, `16` ACCOUNT_LOCKED, `17` INVALID_CREDENTIALS, `18`
WRONG_SHARD, `19` HOLD_NOT_FOUND, `20` STORAGE_FAILED, `21` BUSY, `22` INVALID_REQUEST, `23` SAME_ACCOUNT. `24`
OUTCOME_UNKNOWN is never sent: a client reports it when no answer arrived. `0` is never sent. A refusal carries entry
id 0 and zero in the currency of the request. BUSY, STORAGE_FULL and STORAGE_FAILED are transient: they are not
stored, and a retry with the same request key may succeed.

### 10.2 Audit entry

The `entryBytes` of an audit record are an array of 13 fields: `shardName` str, `sequence` uint 64 (from 1 without
gaps per shard), `entryId` uint 64, `entryKind` uint 8 (`1` OPEN, `2` DEPOSIT, `3` WITHDRAWAL, `4` TRANSFER, `5` HOLD,
`6` CREDIT, `7` SETTLE, `8` RELEASE), `accountName` str, `currencyCode` str of 3 letters, `amount` money, `holdKey` bin
(empty or 16 bytes), `postings` array of [`accountName` str, `amount` int 64] that sum to zero, `wallTime` timestamp,
`scope` str, `requestKey` key, `ownerName` str. `recordHash` is BLAKE2b-256 (libsodium `crypto_generichash`, 32 bytes,
no key) of the record hash before it followed by the entry bytes; the hash before the first record is 32 zero bytes.
Audit records are published on the topic `audit/<shardName>`, `AUDIT_HEAD` on the same topic every second.

### 10.3 Idempotency, replay window and sessions

- The idempotency key of a request is the pair of its scope (the ZAP user id of the connection, `insecure` without
  CURVE) and its request key. The server stores the response body of a request with the BLAKE2b-256 fingerprint of
  the message type and the request without its token; the same key with another fingerprint is DUPLICATE_REQUEST.
- The envelope request id is not the idempotency key: `RequestClient` numbers its requests from 1 in every process.
- A request whose sent time is more than 120 seconds before or after the wall time of the server is STALE_REQUEST.
  The window is longer than the whole retry span of a `RequestClient`, whose retries keep their first sent time.
- The token is a `TokenAuthority` token for the audience `ledger`, bound to the ZAP user id of the connection and
  signed with the session key of the key directory, which every shard and the clearing service share. Holds,
  credits, settlements and reversals need the clearing role, audit ranges the auditor role (section 7 of
  `docs/SECURITY.md`).

### 10.4 Decoding rules and measured sizes

The decoder of `apps/ledger/src/LedgerMessages.cpp` answers `MALFORMED_PAYLOAD` for: a body that is not an array of at
least the fields of its row, a field of another type (a float where an integer or money stands, an integer where a
string stands), an extension of another type than 1 or of another size than 11 bytes, money with a letter that is not an
uppercase ASCII letter or a code outside the currency table, a `key` that is not exactly 16 bytes, a hash that is not
exactly 32 bytes, a `holdKey` that is neither empty nor 16 bytes, a `token` above 512 bytes, a `userName` or an
`ownerName` above 32 bytes, a `password` above 128 bytes, a `status` of 0 or above 24, an `entryKind` of 0 or above 8,
an integer above its range (`maximumLineCount` is a `uint32`, a sequence a `uint64`), more than 100 statement lines,
more than 64 audit records, a posting that is not an array of an account and an `int64`, and an audit entry whose
`currencyCode` differs from the code of its `amount`. A body followed by more bytes is `TRAILING_BYTES`, a body that
ends inside an object `TRUNCATED`, a count or size above a limit of the build `LIMIT_EXCEEDED`. The rules that need the
state of the ledger are not the decoder's: an account name that breaks the naming rule, an amount of zero or below, a
transfer to the same account, a `maximumLineCount` of 0 or above the page size and an audit range of any size decode,
and the worker answers them with `INVALID_ACCOUNT_NAME`, `INVALID_AMOUNT`, `SAME_ACCOUNT` and a shortened page (a status
instead of an `ERROR_RESPONSE`). A field that a newer writer appended behind the last field of a row, of a statement
line, of a posting or of an audit record is ignored; the message keeps the bytes it was received with.

The idempotency fingerprint of section 10.3 hashes `getContentBytes()`: the array of the request without its `token`
(4 fields for a transfer), so a refreshed token keeps the fingerprint and a changed amount, name or key does not.

The measured sizes of the bodies of the golden files in the default build, in bytes, without the envelope (the
envelope of `transfer_request_envelope.msgpack` adds 17 bytes for request id 7: array header, version, message type,
request id, sent time and the `bin 8` header of the body). `money` is 14 bytes (`c7 0b 01` and 11 bytes), a 48-byte
token 50 bytes, a `key` 18 bytes, a timestamp with milliseconds 10 bytes.

| Message | Body bytes | Contents of the golden file |
|---------|-----------:|-----------------------------|
| `LOGIN_REQUEST` | 36 | `alice`, a 28-byte password |
| `LOGIN_RESPONSE` | 58 | `ACCEPTED`, a 48-byte token, the expiry time (10 for a refusal) |
| `OPEN_ACCOUNT_REQUEST` | 94 | key, `alice-main`, 100.00 EUR, token |
| `DEPOSIT_REQUEST` | 94 | key, `alice-main`, 50.00 EUR, token |
| `WITHDRAW_REQUEST` | 94 | key, `alice-main`, 1500 JPY, token |
| `TRANSFER_REQUEST` | 103 | key, `alice-main`, `bob-main`, 25.00 EUR, token (envelope 120) |
| `ENTRY_RESPONSE` | 17 | `ACCEPTED`, entry id 42, balance 75.00 EUR (the refusal also 17) |
| `BALANCE_REQUEST` | 62 | `alice-main`, token |
| `BALANCE_RESPONSE` | 30 | `ACCEPTED`, balance, held amount |
| `STATEMENT_REQUEST` | 64 | `alice-main`, after entry 0, 100 lines, token |
| `STATEMENT_RESPONSE` | 82 | `ACCEPTED`, 2 lines of 37 and 41 bytes, `more` (4 for an empty page) |
| `HOLD_REQUEST` | 68 | request key, hold key, `alice-main`, 25.00 EUR, `alice` |
| `CREDIT_REQUEST` | 60 | request key, hold key, `bob-main`, 25.00 EUR |
| `SETTLE_REQUEST` | 37 | request key, hold key |
| `REVERSE_REQUEST` | 37 | request key, hold key |
| `AUDIT_RANGE_REQUEST` | 3 | first sequence 1, last sequence 64 (11 for 0 to 2^64-1) |
| `AUDIT_RECORD` | 147 | the 110 bytes of a transfer entry, a 32-byte hash |
| `AUDIT_HEAD` | 44 | `shard-0`, sequence 2, a 32-byte hash |
| `AUDIT_RANGE_RESPONSE` | 308 | `ACCEPTED`, 2 records of 157 and 147 bytes, head sequence 2 |
| audit entry | 110 | a transfer with 2 postings (120 for an open entry with owner, 98 for a hold) |

A statement line is 37 to 41 bytes (entry ids below 128, amounts of two or three digits, a timestamp with milliseconds),
so a full page of 16 lines is 662 bytes and fits the small-limit build (message 1024, array 16, binary 768, depth 4),
and the default page of 100 lines is about 4.1 kB. A page of audit records is the size of its entries: with 64 records of
about 150 bytes it is above 9 kB, the server shortens it until it fits the message size of the build.

## 11. jobq, the job broker (`0x0200` to `0x02FF`)

The job broker of `apps/jobq` (`docs/JOBQ.md`) owns the message types `0x0200` to `0x02FF`. Its body layouts are arrays
like the generic messages, the field counts are constants of `apps/jobq/include/JobqDefinitions.h`, and its statuses
are the `JobqStatusType` of section 11.4, which travel inside the bodies; a message that can not be decoded is still
answered with the generic error response of section 3.2. The jobq protocol version of a worker is a field of `READY`;
version 2 is the protocol of this section, version 1 is the same without the header keys other than `service` and
without the `clientName` of `SUBMIT`, and a broker accepts both. `tools/jobq_reference.py` writes the golden files of
`tests/test_data/jobq/` from this section.

### 11.1 Message types

| Value | Name | From, to | Body |
|------:|------|----------|------|
| `0x0201` | `SUBMIT` | client, broker | `jobId` (unsigned 64), `header` (map, 11.2), `payload` (`bin`, at most `MaximumPayloadSize`), `clientName` (`str`, at most 32 bytes, appended: a body of the older three fields names no client) |
| `0x0202` | `ACCEPTED` | broker, client | `jobId`, `queuedCount` (unsigned 64): jobs queued for the service, this one included |
| `0x0203` | `REJECTED` | broker, client | `jobId`, `status` (11.4), `limit` (unsigned 64, `0` when the status has none) |
| `0x0204` | `READY` | worker, broker | `protocolVersion` (unsigned 8), `workerName` (`str`, at most 32 bytes), `service` (`str`, at most 32 bytes), `credit` (unsigned 32, 1 to 64) |
| `0x0205` | `JOB` | broker, worker | as `SUBMIT`, but `jobId` is the dispatch id of the broker (11.1) and the header carries the `attempt` of this run |
| `0x0206` | `RESULT` | worker, broker, client | `jobId`, `attempt` (unsigned 32), `status`, `payload` (`bin`, inline result, empty for a chunked one), `chunkCount` (unsigned 64, `0` inline), `resultSize` (unsigned 64), `resultChecksum` (CRC32, unsigned 32) |
| `0x0207` | `FAILED` | broker, client | `jobId`, `status`, `attemptCount` (unsigned 32), `reasonText` (`str`) |
| `0x0208` | `DISCONNECT` | broker or worker | `status`, `reasonText` (`str`) |
| `0x0209` | `CHUNK` | worker, broker, client | `jobId`, `attempt`, `chunkIndex` (unsigned 64, from `0`), `chunkCount` (unsigned 64); the bytes follow in a second frame |
| `0x020A` | `CREDIT` | client, broker, worker | `jobId`, `attempt`, `credit` (unsigned 32, 1 to 64): further chunks that the client accepts |
| `0x020B` | `STATISTICS` | broker, monitor | `brokerName` (`str`), `pairState` (11.4), `draining` (`bool`), `counters` (array of `[name, value]` as in 3.4), `services` (array of service rows, 11.3) |
| `0x020C` | `TRACE` | broker, monitor | `jobId`, `traceId` (unsigned 64), `event` (11.4), `service` (`str`), `workerName` (`str`, empty without one), `attempt`, `status` (`0` for a step without an outcome) |
| `0x020D` | `PEER_STATE` | broker, broker | `pairState`, `brokerName` (`str`) |

Two clients may choose the same job id, so the broker names a job to its workers by a dispatch id of its own: `JOB`
carries it, and the `jobId` of `RESULT`, `CHUNK` and `CREDIT` between broker and worker is the dispatch id. The broker
puts the job id of the client in its place before it forwards a `RESULT` or a `CHUNK`, and the dispatch id in place of
the job id before it forwards a `CREDIT`. The dispatch ids of a broker count up from its start time in milliseconds
shifted left by 20 bits, so a restarted broker does not reuse an id of its previous run, and a `RESULT` with a dispatch id
that the broker does not know is dropped and counted.

`HEARTBEAT` is the generic heartbeat of section 3.1 (`0x0001`) between broker and worker in both directions, and the
request of a client with unfinished jobs, which the broker answers with a heartbeat of the same request id.

The broker names a client by the `clientName` of its `SUBMIT` and the name of its `HEARTBEAT`, and a client that sends
no name by its routing id: the routing id itself when every byte is printable ASCII (`!` to `~`) and the first one is
not `#`, otherwise `#` and two hex digits per byte, as ZeroMQ generates binary routing ids. A claimed name must be such
a name itself, printable and without a leading `#`, so that it never names the connection of another client. Every
other message, such as `CREDIT`, speaks for the client that the latest named message of its connection named, and the
broker sends to the latest connection of a client. The name is at most 32 bytes; a client with a longer one is dropped
and counted as malformed. The `clientName` is a field appended to the older layout of `SUBMIT` (section 5, rule 1): a
writer without a name writes the three fields of that layout, and a reader of the older layout leaves the name unread.
A client that wants its jobs back after a reconnect or a restart of the broker names itself, as `JobClient` does with
its client name and a random suffix; the broker keeps the routing ids of libzmq and never sets `ROUTER_HANDOVER` (the
handover fault of `docs/ARENA.md` section 2.5). A `RESULT` or `FAILED` that the broker can not send to its client,
because the client is not connected or a restarted broker has not heard it yet, is held: it goes out at the next
message of that client, for as long as the broker retains the job (`RESULT_RETENTION_PERIOD_MSEC`, 60 s). The chunks
of a chunked result are not held; its client submits the job again.

### 11.2 The job header

The header is a map, so that a newer writer can add keys that an older reader skips. The keys are text:

| Key | Type | Default | Meaning |
|-----|------|---------|---------|
| `service` | `str`, 1 to 32 bytes | required | Service of the job; names that start with `mmi.` belong to the broker |
| `priority` | unsigned 8: `1` low, `2` normal, `3` high | `2` | Lane of the job |
| `deadline` | timestamp extension (`-1`) | none | Wall time by which the job must end |
| `trace` | unsigned 64 | `0` | Trace id, `0` for a job without a trace |
| `attempt` | unsigned 32 | `1` | Attempt of the run, written by the broker into `JOB` |

A reader skips a key that it does not know, refuses a header without `service`, with a duplicate key (an unknown one
too), with a key that is not text, with more than `MAXIMUM_HEADER_KEY_COUNT` (8) keys or with a known key of the wrong
type or out of range (a `service` outside 1 to 32 bytes, a `priority` outside 1 to 3), as `MALFORMED_PAYLOAD`. The
`attempt` belongs to the broker: a `SUBMIT` never carries it, and a broker that reads one ignores it, whatever its
type; only `JOB` carries it, and a `JOB` without it is attempt 1. A deadline of `0` is not written, and a reader takes
a `deadline` of `0` as none. The timestamp is the extension -1 in its 32, 64 or 96 bit layout, a nanosecond count above
999999999 is `MALFORMED_PAYLOAD`, and the sub-millisecond part of a time is dropped. The broker converts the
wall-time deadline to its steady clock on receipt and refuses a deadline that has passed with `REJECTED`
`DEADLINE_EXPIRED`; the deadline therefore depends on the clocks of client and broker agreeing to within the
deadlines that are used.

The broker answers two services itself, with a `RESULT` that carries the request id of the `SUBMIT`:

| Service | Payload of the `SUBMIT` | Payload of the `RESULT` |
|---------|-------------------------|-------------------------|
| `mmi.service` | the name of a service | `200` when a worker serves it, `404` otherwise |
| `mmi.deadletters` | the name of a service | an array of at most 100 dead letters, each `[jobId, clientName, service, status, attemptCount, failedTime]`, the newest first, never a payload |

### 11.3 Service rows of `STATISTICS`

Each row is an array of 7 fields: `service` (`str`), `queuedCount`, `runningCount`, `workerCount`, `deadLetterCount`
(unsigned 64 each), `medianWait` and `tailWait` (unsigned 64, milliseconds from acceptance to dispatch, p50 and p99
of the newest 1024 waits).

### 11.4 Numbers

| `status` | Name | `pairState` | Name | `event` | Name |
|---:|---|---:|---|---:|---|
| 1 | `DONE` | 1 | `PRIMARY` | 1 | `SUBMITTED` |
| 2 | `QUEUE_FULL` | 2 | `BACKUP` | 2 | `JOURNALED` |
| 3 | `QUOTA_EXCEEDED` | 3 | `ACTIVE` | 3 | `QUEUED` |
| 4 | `PAYLOAD_TOO_LARGE` | 4 | `PASSIVE` | 4 | `DISPATCHED` |
| 5 | `DEADLINE_EXPIRED` | | | 5 | `REQUEUED` |
| 6 | `DEAD_LETTERED` | | | 6 | `FINISHED` |
| 7 | `WORKER_FAILED` | | | 7 | `DELIVERED` |
| 8 | `NOT_AUTHORISED` | | | 8 | `FAILED` |
| 9 | `DRAINING` | | | 9 | `DEAD_LETTERED` |
| 10 | `NOT_ACTIVE` | | | 10 | `RECOVERED` |
| 11 | `UNSUPPORTED_VERSION` | | | | |
| 12 | `UNKNOWN_WORKER` | | | | |
| 13 | `TOO_MANY_SERVICES` | | | | |
| 14 | `INVALID_HEADER` | | | | |
| 15 | `CANCELLED` | | | | |
| 16 | `CORRUPT_RESULT` | | | | |

`0` is unknown in every column and never sent, except in the `status` of a `TRACE`, where `0` stands for a step
without an outcome. A reader treats a number that it does not know as `MALFORMED_PAYLOAD`.

A reader of a body refuses these as `MALFORMED_PAYLOAD`, on top of the rules of 11.2: a body that is not an array of at
least the fields of its table (fields behind the known ones come from a newer protocol and are left unread), a field of
another type, an unsigned integer that does not fit its width, a `status`, `event` or `pairState` that is `0` or not in
the table, a `workerName`, `brokerName` or `clientName` above 32 bytes, a `service` outside 1 to 32 bytes, a `credit` of
`READY` or `CREDIT` outside 1 to 64, a `payload` above `MaximumPayloadSize`, a list of more than 100 dead letters, a
time (`medianWait`, `tailWait`, `failedTime`: unsigned 64, milliseconds) above the largest signed 64 bit value, and a
field string that is not UTF-8. The value of a skipped header key and a field behind the known ones are never read, so
neither their type nor an invalid string or timestamp inside them refuses a body. A message with bytes behind it is
`TRAILING_BYTES` and one that ends early is `TRUNCATED` (section 3.2). The reader checks the size of every array, map,
string and binary against the limits of `MessageReader` before it allocates anything. A `protocolVersion` of `READY` is
any unsigned 8 bit number, the broker answers the ones it does not accept with `UNSUPPORTED_VERSION`. A writer puts
every integer in its smallest format and does not judge the values it is given, the reader is the boundary.

### 11.5 Framing

| Hop | Frames |
|-----|--------|
| client to broker | routing id (added by the `ROUTER`), envelope; a `CHUNK` never goes this way |
| client to broker through the tap | routing id of the tap `DEALER`, routing id of the client, envelope |
| broker to client | the routing frames of the client, envelope, and for `CHUNK` the data frame |
| worker to broker | routing id, envelope, and for `CHUNK` the data frame |
| broker to worker | routing id of the worker, envelope |
| statistics and traces | topic `jobq.statistics` or `jobq.trace`, envelope, as in 8.3 |
| peer state | topic `jobq.peer`, envelope, as in 8.3 |

The data frame of a `CHUNK` holds at most `ResultChunkSize` bytes, the maximum message size, so it passes every
`ZMQ_MAXMSGSIZE` on its way; the broker forwards it without a copy. Up to `CHUNK_CREDIT_WINDOW` (8) chunks of an
attempt may be in flight before the first `CREDIT`, every `CREDIT` adds its credit, and a `CHUNK` or `CREDIT` of an
older attempt is dropped. The trailing `RESULT` of a chunked result carries the chunk count, the size and the CRC32 of
the whole result; a client that sees another size or CRC32 ends the job with `CORRUPT_RESULT`.

### 11.6 Journal records of the broker

The broker journal is a journal of section 7. Its record types:

| Record type | Name | Payload |
|------------:|------|---------|
| 1 | `JOB_ACCEPTED` | `[clientName, submit]`: the client identity (`str`) and the bytes of the `SUBMIT` body (`bin`) |
| 2 | `JOB_DISPATCHED` | `[clientName, jobId, attempt, workerName]` |
| 3 | `JOB_REQUEUED` | `[clientName, jobId, attempt]` |
| 4 | `JOB_FINISHED` | `[clientName, jobId, status]` |
| 5 | `SNAPSHOT_STARTED` | `[jobCount]`: a compacted journal starts, its `JOB_ACCEPTED` records follow |
| 6 | `SNAPSHOT_FINISHED` | `[jobCount]`: the compacted journal holds every unfinished job |

A replay keeps every accepted job that did not finish, with its attempt count, as `QUEUED`; the header of a record of
a snapshot carries the attempt count in its `attempt` key. A compaction writes the snapshot to the file with the suffix
`.compact` and renames it over the journal; a `.compact` file without a `SNAPSHOT_FINISHED` record is discarded, and a
complete one without a journal beside it is the end of an interrupted compaction and becomes the journal.

The broker checks that the replay will read back every record that it appends. A `SUBMIT` body that is a valid
submission but too large for a record, because of header keys that the broker does not know, is written with its known
keys only, which is still a valid `SUBMIT` body. A replay that meets a torn or corrupt record counts its bytes, and the
broker then rewrites the journal as a snapshot, so that nothing is ever appended behind them. The jobs of a client come
back in the order in which the broker accepted them.

## 12. fleetscope, the telemetry fan-out (`0x0300` to `0x03FF`)

The device fleet of `apps/fleet` (`docs/FLEETSCOPE.md`) owns the message types `0x0300` to `0x03FF`. Its bodies are
arrays like the generic messages; section 5 of `docs/FLEETSCOPE.md` lists every type with its fields, the field counts
and limits are constants of `apps/fleet/include/FleetDefinitions.h` and `FleetSettings.h`, and
`tools/msgpack_reference.py --fleet` writes the golden files of `tests/test_data/fleet/` from that table.

### 12.1 Framing

Two paths of the fleet carry a first frame beside the envelope, the exceptions to the one-frame rule of section 8:

| Path | Sockets | Frames |
|------|---------|--------|
| Live sample | device `PUB` to proxy `XSUB`, proxy `XPUB` to `SUB` | the topic `site.device.sensor`, the envelope of `SAMPLE` (section 8.3) |
| Manifest | rollout `PUB` to proxy `XSUB`, proxy `XPUB` to the device `SUB` | the topic `rollout.<site>`, the envelope of `MANIFEST` |
| Registry update | registry `XPUB` to mirror `SUB` | the device name, the envelope of `REGISTRY_UPDATE`; the heartbeat has the topic `~registry` |
| Durable batch | device `PUSH` to proxy `PULL`, proxy `PUSH` to recorder `PULL` | the device name, the envelope of `ROW_BATCH` or `COLUMN_BATCH` |
| Presence | device `PUSH` to registry `PULL` | the envelope of `PRESENCE_UPDATE` |
| Snapshot, command, rollout | `DEALER` to `ROUTER` | the envelope (section 8.1) |
| Legacy device | raw TCP to the gateway `STREAM` | the legacy frame of `docs/FLEETSCOPE.md` section 5, no ZMTP |

The device name frame of a durable batch lets the proxy check the sender without decoding the body: with an
allow-list, the `User-Id` property of that frame must name a line that may publish the prefix of the device (a device
its own, a gateway its sites), otherwise the batch is dropped and counted as forged. A durable message of another frame
count, with a device name that is not a valid name or with an envelope header that does not decode is dropped and
counted as malformed. The recorder keeps the envelope only, the batch body names the device again.

### 12.2 Sequences

- A live sample and a manifest carry the sequence of their topic as the request id of the envelope (section 8.3), so
  every subscriber counts the gaps of each topic; a device that starts again starts every topic at 1 again.
- A batch carries the batch sequence of its device in its body. The recorder and the replayer find a lost batch from
  that sequence; the request id of the envelope is the same number.
- The registry has one global sequence that travels in the body of `REGISTRY_UPDATE` and `SNAPSHOT_RESPONSE`; the
  request id of an update is the sequence of the device topic, so a mirror sees a gap per topic, and the heartbeat
  carries the global sequence and the entry count.
- A request on a `DEALER` keeps its request id over its retries (section 8.1), so a device that asks for a chunk again
  gets the same chunk.

### 12.3 Decoding rules

- A reader tolerates what a newer format adds: it leaves the elements after the known fields of an array unread
  (`MessageReader::readArray`), skips and counts a row or a column of an unknown sensor kind or number type, and reads
  a single sample of an unknown sensor kind with the scale one, which the dashboard and the alerter skip and count. A
  wrong type, a size above its limit or a column whose byte lengths do not match its sample count refuses the whole
  message with `MALFORMED_PAYLOAD`.
- A time is the timestamp extension (`-1`) of the wall time with millisecond precision, in any of its three layouts.
- Column bytes are little-endian whatever the platform; the number type of a column says the element size.
- A writer refuses a message outside its limits with `LIMIT_EXCEEDED` and sends nothing.

## 13. arena, the multiplayer game server (`0x0400` to `0x04FF`)

The arena case study owns the message types `0x0400` to `0x04FF`; [ARENA.md](ARENA.md) describes the system. Hot
messages (inputs and snapshots) are arrays with small integers, rare ones (joins, matches, reports) are maps whose
unknown keys a receiver ignores and whose missing keys make the message malformed. A map has at most 8 keys, so every
arena message fits the small limits of the test build. The field counts and the map keys are constants of
`apps/arena/include/ArenaDefinitions.h`, the arena version of this chapter is 1.

| Value | Name | Form | Channel |
|------:|------|------|---------|
| `0x0401` | `JOIN_REQUEST` | map | player to room node, session |
| `0x0402` | `JOIN_RESPONSE` | map | room node to player, session |
| `0x0403` | `INPUT` | array | player to room node, session |
| `0x0404` | `ROOM_KEYFRAME` | array | room topic |
| `0x0405` | `ROOM_DELTA` | array | room topic |
| `0x0406` | `PLAYER_KEYFRAME` | array | room node to player, session |
| `0x0407` | `PLAYER_DELTA` | array | room node to player, session |
| `0x0408` | `NACK` | array | player to room node, session |
| `0x0409` | `KICK` | map | room node to player, session |
| `0x040A` | `LEAVE` | array | player to room node, session |
| `0x040B` | `ROSTER` | map | room topic |
| `0x040C` | `SPECTATOR_KEYFRAME` | array | spectator topic, one frame |
| `0x0410` | `MATCH_REQUEST` | map | player to lobby |
| `0x0411` | `MATCH_RESPONSE` | map | lobby to player |
| `0x0412` | `NODE_REPORT` | map | room node to lobby |

A session also carries the generic `HEARTBEAT` of a player without input and the `ERROR_RESPONSE` of a message that
the room node can not use. A room node answers a `JOIN_REQUEST` of another arena version with a `JOIN_RESPONSE` whose
status is `UNSUPPORTED_VERSION`, never with silence.

### 13.1 Entity blocks

A keyframe carries its entities as one `bin` of 10 bytes per entity in rising id order, every field in network byte
order:

| Offset | Size | Field |
|------:|-----:|-------|
| 0 | 2 | entity id |
| 2 | 1 | kind: `1` player, `2` projectile, `3` pickup |
| 3 | 2 | x, quantised: world units divided by `POSITION_QUANTUM` |
| 5 | 2 | y, quantised |
| 7 | 1 | facing: `1` north to `8` north-west, clockwise |
| 8 | 1 | health, `0` for the kinds without health |
| 9 | 1 | flags: `0x01` alive or available, `0x02` fired in the tick, `0x04` hit in the tick |

A delta carries its changes as one `bin`: per changed entity its id (2 bytes) and a change mask (1 byte), then the
fields that the mask names in the order of the block: `0x01` kind, `0x02` x and y, `0x04` facing, `0x08` health, `0x10`
flags. A new entity has every bit, a gone entity only `0x80` and no field. The ids rise strictly; a block or a change
list that breaks a rule is malformed as a whole.

### 13.2 Arrays

| Message | Fields |
|---------|--------|
| `INPUT`, 3 fields | `sequence` (uint64, one more than the previous input of the session), `tick` (uint64, the tick the input is for), `flags` (uint8: `0x01` up, `0x02` down, `0x04` left, `0x08` right, `0x10` fire) |
| `ROOM_KEYFRAME`, `PLAYER_KEYFRAME`, `SPECTATOR_KEYFRAME`, 3 fields | `tick`, `acknowledgedSequence` (the last input of the player that the room applied, `0` on a topic), `entities` (`bin`, section 13.1) |
| `ROOM_DELTA`, `PLAYER_DELTA`, 4 fields | `tick`, `baseTick` (the keyframe the changes apply to), `acknowledgedSequence`, `changes` (`bin`, section 13.1) |
| `NACK`, 2 fields | `channel` (uint8: `1` room, `2` player), `lastTick` (the newest tick the player holds, `0` for none) |
| `LEAVE`, 0 fields | none |

### 13.3 Maps

| Message | Keys |
|---------|------|
| `JOIN_REQUEST` | `version` (uint8), `room` (uint32, `0` for any room of the node), `name` (str, 1 to 16 bytes), `ticket` (bin, empty for an open room), `session` (bin, the 16 random bytes of the session id, a secret that is never logged) |
| `JOIN_RESPONSE` | `status` (uint8, `ArenaStatusType`), `room`, `player` (uint16 entity id), `tick`, `tickPeriod` (uint32, milliseconds), `seed` (uint64), `snapshotEndpoint` (str), `resumed` (bool) |
| `KICK` | `reason` (uint8, `KickReasonType`), `text` (str) |
| `ROSTER` | `tick`, `players` (array of `[entity id, name, score]`) |
| `MATCH_REQUEST` | `version`, `name`, `previousRoom` (uint32, the room the player lost, `0` for none) |
| `MATCH_RESPONSE` | `status`, `room`, `node` (uint32), `commandEndpoint`, `snapshotEndpoint`, `serverKey` (Z85 text, empty without CURVE), `ticket` (bin), `replaced` (bool) |
| `NODE_REPORT` | `node`, `endpoints` (array of the command, snapshot and spectator endpoints), `serverKey`, `capacity` (uint32 free rooms), `playerCount` (uint32), `tickTime` (uint32 p99 in microseconds), `rooms` (array of `[room id, [names]]`), `token` (bin, empty without a ticket key) |

### 13.4 Topics and tickets

The room topic is `room.<id>.` and the spectator topic `spectate.<id>.` with the room id in decimal; the final dot keeps
`room.1.` from matching room 10. Room publications use the two-frame form of section 8.3 with the topic sequence as the
request id; spectator keyframes use its one-frame form, because the spectators conflate.

A join ticket is a token of `security/TokenAuthority` (subject: the player name, audience:
`arena.node.<node>.room.<room>`, binding: the bytes of the name). A room node accepts each nonce once until the ticket
expires. A node token has the subject `node.<node>`, the audience `arena.lobby` and the bytes of the command endpoint as
binding.

A reader of a topic refuses everything but `<prefix><digits>.`: another prefix, a sign, a space, a letter, a leading
zero (`room.09.`), more than 10 digits, a number above `4294967295`, a missing dot and text after the dot.

### 13.5 Rules of the readers

Every reader of this chapter follows the same rules; each rule has a test in `tests/test_ArenaMessages.cpp`.

| Rule | Meaning |
|------|---------|
| Exact field count | An array message has exactly the field count of section 13.2, a roster player 3 fields, a room of a node report 2 and the endpoints of a node report 3 strings. More or fewer is `MALFORMED_PAYLOAD`: the arena version of the join decides the layout, an arena message does not grow by appending. Maps are the extension point: a key that the reader does not know is ignored |
| Every key once | A key of a map that is missing or repeated, or whose value has another type, is `MALFORMED_PAYLOAD`. A key that is not a string is ignored like an unknown key |
| Integers by width | A number wider than its field (an entity id above 65535, a version above 255, a room above 4294967295) is `MALFORMED_PAYLOAD`, never truncated |
| Enums | A status, kick reason, channel, kind or facing that is `UNKNOWN` or outside its type is `MALFORMED_PAYLOAD`. A `NACK` names the channel `1` or `2` only: a spectator keyframe is conflated and never asked for again |
| Another arena version | `JOIN_REQUEST` and `MATCH_REQUEST` of another `version` are read, so the receiver answers `UNSUPPORTED_VERSION`; the answer does not name the versions that it serves |
| Names | The name of a join is read as sent and checked by the room (`NAME_INVALID`); the names of a roster and of a node report are 1 to 16 characters of `A-Z a-z 0-9 - _` or the message is malformed, so a terminal never prints an escape sequence of another player |
| Keys | `serverKey` is empty or 40 characters of the Z85 alphabet |
| Bounds | A block or a change list has at most `MAXIMUM_ENTITY_COUNT` entries (326), a roster at most 64 players, a node report at most 32 rooms of at most 64 names. The limits of section 6 apply as well: a text above the maximum string size is `LIMIT_EXCEEDED` for a writer and a reader, and the small-limit build refuses a 64 player roster and a full node report as `LIMIT_EXCEEDED` |
| All or nothing | A block or change list that breaks one rule (a size that is not a multiple of 10, an unknown kind, facing or flag, an undefined mask bit, `0x80` together with another bit, a truncated change, ids that do not rise) is malformed as a whole; the reader returns no entity of it. A writer refuses the same input and sends nothing |

Position quantisation: `x = round(world / POSITION_QUANTUM)` clamped to 0 to 65535, and a reader takes the centre
`x * POSITION_QUANTUM`. The error of a position inside the map (`MAP_COLUMN_COUNT * CELL_SIZE` by
`MAP_ROW_COUNT * CELL_SIZE`) is at most half a quantum, 8 world units.

A UDP datagram of a `RADIO` (draft API) fits when the payload is at most `DATAGRAM_PAYLOAD_SIZE` (1472) bytes, the group
at most `MAXIMUM_DATAGRAM_GROUP_SIZE` (127) bytes and `1 + group + payload` at most `MAXIMUM_DATAGRAM_SIZE` (8192).
libzmq 4.3.5 copies the group length, the group and the payload into one buffer without checking, and a `DISH` reads the
length byte as a `char`, which is signed on x86-64, so a longer group aborts it (docs/MULTICAST.md section 6).

### 13.6 Golden files and sizes

`tests/test_data/arena/*.msgpack` hold the bytes of one released body each, written with `tools/msgpack_reference.py`,
a second MessagePack implementation. Messages without a `bin` field come from the command line, for example

    python3 tools/msgpack_reference.py --encode '[7,1201,9]' --binary > tests/test_data/arena/input.msgpack
    python3 tools/msgpack_reference.py --encode '{"reason":1,"text":"too many rejected inputs"}' --binary

The JSON text has no `bin`, so the messages with a ticket, a token or an entity block (`join_request`, `room_keyframe`,
`player_keyframe`, `room_delta`, `match_response`, `node_report`) are written with the module of the same tool, whose
`encode()` turns Python `bytes` into `bin`. Key order of a map is the order of the tables of section 13.3. The test
compares the bytes of every message class with its file and decodes the file again. `join_request_version_2.msgpack` is
a request of version 2 with a key of the future and must still decode.

The size series of lecture L098 is printed by `tests/test_ArenaMessages.cpp` (`[testBudgetSeries]`, as `WARN` lines).
With a tick and an acknowledged sequence from 256 to 65535 (3 bytes each) a keyframe of N players and 6 pickups is
`1 + 3 + 3 + h + 10 * (N + 6)` bytes and a delta in which every player moved and turned `1 + 3 + 3 + 3 + h + 8 * N`
bytes, where `h` is the header of the `bin`: 2 bytes up to 255 bytes of content, 3 bytes above. An `INPUT` is 6 bytes.

## 14. RFC map

The ZeroMQ RFCs live at rfc.zeromq.org; the statuses below are those of github.com/zeromq/rfc at the commit 8416923
(2024-05-12). The documentation of libzmq 4.3.5 itself links 15, 23 to 32, 37, 38, 41 and 45 (`dep/libzmq/doc`, `NEWS`
and the fuzz tests). An RFC carries its status in its header (raw, draft, stable, deprecated or retired) and uses the
key words of RFC 2119 as this document does: a MUST is a rule for every peer, a SHOULD one that a peer may break with a
reason.

| RFC | Name | Status | What it specifies | Where netcom uses it |
|---|---|---|---|---|
| 7 | MDP 0.1 | stable | Majordomo: clients, a broker and workers that serve named services | the model of jobq, compared in section 14.1 |
| 15 | ZMTP 2.0 | deprecated | the wire protocol before 3.0: a 12-byte greeting with the socket type, an identity frame | `tools/zmtp_old_peer.py --version 2.0`, `tools/zmtp_dissect.py`, `tests/e2e/zmtp_versions_test.sh` (L130) |
| 18 | MDP 0.2 | draft | Majordomo without the empty frame, with several partial replies to a request | not used, compared in section 14.1 |
| 23 | ZMTP 3.0 | stable | the 64-byte greeting, frames and commands, the NULL mechanism | section 8, `tools/zmtp_dissect.py`, `tools/zmtp_old_peer.py --version 3.0` |
| 24 | ZMTP-PLAIN | stable | the PLAIN mechanism: user name and password in clear | `SocketOptions` PLAIN fields, `tools/zmtp_dissect.py` |
| 25 | ZMTP-CURVE | stable | CurveZMQ inside ZMTP | the CURVE options of every case study |
| 26 | CurveZMQ | stable | the handshake and the boxes of CURVE | `CurveKeyPair`, `tools/zmtp_dissect.py` (box lengths) |
| 27 | ZAP | stable | the authentication protocol between a socket and its handler | `ZapHandler` |
| 28 | REQREP | stable | REQ, REP, DEALER and ROUTER | the request patterns, jobq |
| 29 | PUBSUB | stable | PUB, SUB, XPUB and XSUB | `Publisher`, `Subscriber`, the caches of fleetscope |
| 30 | PIPELINE | stable | PUSH and PULL | the job pipeline example (40) |
| 31 | EXPAIR | stable | PAIR | the thread pipes of `GenericWorker` |
| 32 | Z85 | stable | the text encoding of CURVE keys | `CurveKeyPair`, `netcom_cli keygen` |
| 37 | ZMTP 3.1 | draft | 3.0 with PING, PONG, SUBSCRIBE and CANCEL as commands | heartbeats, `tools/zmtp_old_peer.py --version 3.1` |
| 38 | ZMTP-GSSAPI | draft | the GSSAPI mechanism (Kerberos) | not built by netcom, `tools/run_gssapi_test.sh` (L129) |
| 41 | CLIENTSERVER | draft | CLIENT and SERVER, thread-safe sockets of the draft API | the draft poller (L127) |
| 45 | ZWS 2.0 | draft | ZeroMQ over WebSocket | the WebSocket transports (L118 to L120), `tools/zmtp_dissect.py --websocket` |
| 48 | RADIO-DISH | draft | RADIO and DISH of the draft API: groups in the place of topics | examples 42 and 43, `tests/test_DraftApi.cpp` |
| 49 | SCATTERGATHER | draft | SCATTER and GATHER, the pipeline as thread-safe sockets | `tests/test_DraftApi.cpp` |
| 51 | P2P | draft | PEER, one socket that connects and is addressed by routing ids | `tests/test_DraftApi.cpp` |
| 52 | CHANNEL | draft | CHANNEL, PAIR as a thread-safe socket | `tests/test_DraftApi.cpp` |

Protocols of the ecosystem above ZMTP, none of them used by netcom:

| RFC | Name | Status | What it specifies |
|---|---|---|---|
| 21 | CLASS | stable | a style for scalable C libraries |
| 33 | ZHTTP | stable | HTTP requests and responses over ZeroMQ, with streaming and credit |
| 35 | FILEMQ 2 | draft | the delivery of files from a server to its clients |
| 36, 43 | ZRE | stable, draft | peers of a network that discover each other, form groups and send events; 43 is the newer text |
| 40 | XRAP | stable | work with remote resources in the manner of REST |
| 46 | DAFKA 1.0 | draft | a decentralized streaming platform of producers, stores and consumers |

A libzmq 4.3.5 peer greets with ZMTP 3.1 and talks the lower version of both greetings. Measured with
`tests/e2e/zmtp_versions_test.sh` against a netcom SUB that subscribes to `abc`:

| Peer | What the SUB sends after its greeting |
|---|---|
| ZMTP 3.1 | its READY, then the command SUBSCRIBE: flags `04`, body `09 53 55 42 53 43 52 49 42 45 61 62 63` |
| ZMTP 3.0 | its READY, then a message: flags `00`, body `01 61 62 63` |
| ZMTP 2.0 | `ff 00 00 00 00 00 00 00 01 7f 03 02` (signature, its major version 3, the type of a SUB), an empty identity frame, then the same message |

A peer older than 3.0 has no mechanism in its greeting, so it can use neither PLAIN nor CURVE, and before 3.1 it has no
PING and PONG commands. A socket with ZAP, which is one with another mechanism than NULL or with a ZAP domain,
disconnects a ZMTP 2.0 peer after its greeting: the monitor reports `DISCONNECTED` and no handshake event that names
the reason (measured by `[ApiMonitor][testOldPeer]`). libzmq refuses a ZMTP 1.0 peer in the same place of
`zmtp_engine.cpp`.

### 14.1 jobq against the Majordomo Protocol (RFC 7)

jobq (section 11) has the roles of Majordomo and its order of messages, but not its bytes: a peer of RFC 7 can not talk
to the jobq broker. Both sides below carry the job `hello` for the service `echo` and its result `hello`, every line is
one message with the flags and the size of its ZMTP frames:

| Hop | RFC 7, byte by byte | Bytes | jobq, measured | Bytes |
|---|---|---:|---|---:|
| worker to broker | READY: `01 00`, `01 06 4d4450573031` (`MDPW01`), `01 01 01`, `00 04 6563686f` | 19 | `READY`: `00 22`, envelope, body `94 02 a8776f726b65722d31 a46563686f 01` | 36 |
| client to broker | REQUEST: `01 00`, `01 06 4d4450433031` (`MDPC01`), `01 04 6563686f`, `00 05 68656c6c6f` | 23 | `SUBMIT`: `00 4a`, envelope, body of 57 bytes: job id, header map, payload `c405 68656c6c6f`, client name | 76 |
| broker to worker | REQUEST: `01 00`, `MDPW01`, `01 01 02`, `01 05` and the client address of 5 bytes, `01 00`, `00 05 68656c6c6f` | 29 | `JOB`: `00 43`, envelope, body of 50 bytes: dispatch id, header map with the attempt, payload | 69 |
| worker to broker | REPLY: as the REQUEST with `01 01 03` | 29 | `RESULT`: `00 2b`, envelope, body of 26 bytes: dispatch id, attempt, status, payload, chunk count, size, CRC32 | 45 |
| broker to client | REPLY: `01 00`, `MDPC01`, `01 04 6563686f`, `00 05 68656c6c6f` | 23 | `RESULT`: the same body with the job id of the client | 45 |
| both ways | HEARTBEAT: `01 00`, `MDPW01`, `00 01 04` | 13 | `HEARTBEAT`: `00 1a` from `worker-1`, `00 18` from `broker`, envelope, name and counter | 28, 26 |
| worker to broker | DISCONNECT: `01 00`, `MDPW01`, `00 01 05` | 13 | `DISCONNECT`: `00 21`, envelope, body `92 09 ad776f726b657220647261696e73` (`DRAINING`, `worker drains`) | 35 |

The jobq bytes come from the byte logs of two relays, one in front of each `ROUTER` of the broker:

```
python3 tools/hostile_relay.py --target 127.0.0.1:5520 --listen 127.0.0.1:5597 --bytes clients.log
python3 tools/hostile_relay.py --target 127.0.0.1:5521 --listen 127.0.0.1:5598 --bytes workers.log
./build/netcom_jobq_worker --service echo --name worker-1 --brokers tcp://127.0.0.1:5598
./build/netcom_jobq_client --brokers tcp://127.0.0.1:5597 --seed 1 submit echo FILE
python3 tools/zmtp_dissect.py workers.log --payload-limit 100
```

The rules of RFC 7 and what jobq does with them:

| Rule of RFC 7 | jobq | Why |
|---|---|---|
| Every message starts with an empty frame, so that a `REQ` can be a client | one frame, no empty one | a client is a `DEALER` (section 8.1); RFC 18 dropped the empty frame too |
| `MDPC01` or `MDPW01` and a command byte in every message | version and message type of the envelope, one `READY` negotiates the protocol version | one reader for every message of netcom; a broker accepts the workers of versions 1 and 2 |
| The service name is a frame of its own, the body is opaque | `service` is a key of the header map, the payload is an opaque `bin` | the header grows by keys: priority, deadline, trace and attempt |
| REQUEST and REPLY carry one client address and an empty frame | the dispatch id of the broker, no address | a worker never learns a routing id, and a job outlives the connection of its client |
| The client dialog is strictly synchronous, although a client MAY use a `DEALER` for an asynchronous pattern; a reply names only the service | any number of jobs in flight, each matched by its job id, `ACCEPTED` and `REJECTED` answer a `SUBMIT` | the client knows that a job is journaled, or why it was refused |
| A worker handles one request at a time | `credit` of `READY`, 1 to 64 jobs | a worker with several cores |
| One reply for a request | `CHUNK` frames under `CREDIT` before a `RESULT` | results above the maximum message size; the PARTIAL of RFC 18 has no credit |
| READY is not answered and is sent once | not answered; a second `READY` replaces the first and requeues its jobs | a worker registers again on the same socket after `UNKNOWN_WORKER` |
| A worker that gets DISCONNECT closes its socket and connects again | the status decides: register again, go to the next broker, or stop for good | a worker that is refused for its key or its version never comes back in a loop |
| The broker answers a valid but unexpected command with DISCONNECT | the same for a message of an unknown worker; an unexpected type of a known worker is counted as malformed | a fault of one message does not cost the running jobs of the worker |
| Any command counts as a heartbeat, a peer is lost after 3 to 5 silent periods | the same, 3 periods of 1 s | |
| No authentication | CURVE with ZAP, a policy per key | section 11 and `docs/SECURITY.md` |
