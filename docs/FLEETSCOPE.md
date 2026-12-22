# fleetscope, the Telemetry Fan-out

fleetscope is the third case study of netcom: the telemetry path of a fleet of devices as IoT and monitoring systems run
it in production. Thousands of devices publish samples, an ingest tier counts, polices and fans them out, a last value
cache and a device registry serve the late joiners, a recorder keeps every durable batch on disk, a dashboard and an
alerter consume the live feed, raw-TCP legacy devices come in through a gateway, devices are enrolled and revoked with
CURVE keys, and a firmware rollout reaches them in waves with credit-based chunk transfer. The code lives in
`apps/fleet/`, the programs are `netcom_fleet_devices`, `netcom_fleet_proxy`, `netcom_fleet_cache`,
`netcom_fleet_recorder`, `netcom_fleet_dashboard`, `netcom_fleet_alerter`, `netcom_fleet_admin` and the load driver
`netcom_fleet_load`. Lectures L083 to L095 build it; release `v1.3.0` closes it.

## 1. Requirements

| Requirement | What it means for fleetscope |
|---|---|
| Two paths | The live path (PUB/SUB) may lose samples and says so; the durable path (PUSH/PULL) blocks instead of dropping and every batch reaches the recorder or a retry report |
| Loss is counted | Every live envelope carries the sequence of its topic as its request id; every subscriber turns a jump into a gap and counts it; the proxy counts what it drops |
| Slow consumers | A slow dashboard never slows the devices, the proxy or a fast consumer; it drops at its high water mark, and gives up and resynchronises past `MAXIMUM_SUBSCRIBER_LAG_COUNT` (Suicidal Snail) |
| Lossless alerter | The alerter has its own XPUB with `XPUB_NODROP` and a bounded queue in the proxy; only a full queue drops, and it counts |
| Late joiners | The last value cache answers a new subscription with the newest value of every matching topic, bounded in topics and age |
| Presence | Devices renew their presence before a time to live passes; the registry expires silent devices and publishes the change (Clone with ephemeral values) |
| Bounded memory | Every table, queue and cache has a maximum in `FleetSettings.h`; a full one refuses or evicts and counts, never grows |
| Bounded retries | A durable batch, a snapshot request, a resubscription and a chunk request retry with `RetryPolicy` (bounded, with backoff and jitter) and end with a `RetryReport` |
| Security | CURVE for every socket that leaves the computer, an allow-list of keys read again when it changes, a publish ACL per device and a subscribe ACL per consumer |
| Legacy devices | Raw TCP devices with the frame of course 1 come in through a STREAM socket; abusive connections are closed |
| Rollout | An image goes out in waves with a canary; a wave whose failures pass the halt percent stops the rollout; a dropout resumes from the first unconfirmed chunk |
| Scale | 100,000 devices in one simulator process, a ramp from 1,000 to 100,000 messages per second to the knee, a tree of regional proxies under a central one |

Not promised: delivery of every live sample. The live path is for the present; whoever needs every sample reads the
durable path or the recording.

## 2. Architecture

```
 devices (netcom_fleet_devices: a PUB and a PUSH per proxy node, per device with --keys; one PUSH of presence)
   |  live 5561 (+ local bind 5560)   |  durable 5563             |  presence 5559
   v                                  v                           v
 +---------------------------------------------+         +------------------------------+
 | proxy (netcom_fleet_proxy)                  |         | cache --mode registry        |
 |   ingest XSUB 5561 -> per-prefix counters   |         |   presence PULL 5559         |
 |   publish ACL by ZAP User-Id                |         |   snapshot ROUTER 5565       |
 |   public XPUB 5562 (drops at the HWM)       |         |   updates XPUB 5569          |
 |   alerter XPUB 5567 (NODROP + bounded queue)|         +------------------------------+
 |   durable PULL 5563 -> PUSH 5568 (blocks)   |              ^ snapshot   ^ updates
 |   legacy STREAM 5900 (--legacy)             |              |            |
 |   upstream XPUB -> central XSUB (--upstream)|         dashboard, cache --mode mirror
 +---------------------------------------------+
   | 5562            | 5567         | 5568
   v                 v              v
 cache --mode lvc  alerter        recorder (MessageJournal files + index)
   | 5564
   v
 dashboard, netcom_cli listen, tools/interop/fleet_subscriber.py

 netcom_fleet_admin rollout: ROUTER 5566 <- devices fetch chunks; manifests announced through the ingest XSUB 5561
```

Every server program has a control endpoint (`ProgramRunner`), the ports are in the port table of `docs/OVERVIEW.md` and
in `FleetSettings.h`. `--node N` moves every port of a proxy by 100 x N, so three proxy nodes and a central one run
on one computer.

## 3. Topics and names

| Item | Form | Example |
|---|---|---|
| Site | `site` and the number, without padding | `site1`, `site12` |
| Device | the site, `.`, `dev` and four digits | `site1.dev0042` |
| Topic of a sample | the device, `.`, the sensor name | `site1.dev0042.temp` |
| Device prefix | the device and `.` | `site1.dev0042.` |
| Registry topic | the device name; the heartbeat on `~registry` | `site1.dev0042` |
| Manifest topic | `rollout.` and the site | `rollout.site2` |
| Key name | the device with `_` for `.`, as the key store allows letters, digits, `-` and `_` | `site1_dev0042` |
| ZAP User-Id | the device name for a device, the line name for a gateway or a consumer | `site1.dev0042` |

A prefix check is byte by byte and a prefix ends with the separator, so `site1.` never matches `site12.dev0001.temp`.
The empty subscription is allowed only to a consumer whose line lists the empty prefix `""`.

## 4. Sensors

| Kind | Name | Unit | Number type | Scale | Range |
|---|---|---|---|---|---|
| TEMPERATURE | `temp` | °C | INT16 | 100 | -40 to 125 |
| HUMIDITY | `hum` | % | INT16 | 100 | 0 to 100 |
| PRESSURE | `pres` | hPa | FLOAT32 | 1 | 300 to 1100 |
| VOLTAGE | `volt` | V | INT16 | 1000 | 0 to 32 |
| ENERGY | `energy` | kWh | FLOAT64 | 1 | 0 to 10^9 |
| VIBRATION | `vib` | mm/s | FLOAT32 | 1 | 0 to 100 |
| BATTERY | `batt` | % | INT16 | 10 | 0 to 100 |
| SIGNAL | `rssi` | dBm | INT16 | 1 | -120 to 0 |

The quality flags are a bit set: `ESTIMATED` 1, `OUT_OF_RANGE` 2, `STALE` 4, `SENSOR_FAULT` 8, `CLOCK_UNSYNCED` 16. A
sample is stamped with the wall clock of the device; the legacy gateway stamps with its own and sets `CLOCK_UNSYNCED`.

## 5. Messages

Every message is an envelope of `docs/PROTOCOL.md` section 2 whose body is a MessagePack array. fleetscope owns the
message types `0x0300` to `0x03FF` (the library `0x0000` to `0x00FF`, ledger `0x01xx`, jobq `0x02xx`, arena `0x04xx`).
A time is the MessagePack timestamp extension (type -1) of the wall time in milliseconds. Decoding is tolerant where the
format grows: an unknown sensor kind, column or row is skipped and counted, a malformed one refuses the message with
`MALFORMED_PAYLOAD`; building a message outside its limits gives `LIMIT_EXCEEDED`.

| Value | Name | Path | Body |
|------:|------|------|------|
| `0x0301` | `SAMPLE` | live PUB, topic of the sample | [sensor kind, sample time, value, quality flags]; the value is a float 64 for a float sensor and the scaled integer otherwise, both decode |
| `0x0302` | `ROW_BATCH` | durable PUSH | [device name, batch sequence, rows], every row the array of a sample |
| `0x0303` | `COLUMN_BATCH` | durable PUSH | [device name, batch sequence, columns], a column [sensor kind, number type, base time, deltas, values, qualities] |
| `0x0304` | `PRESENCE_UPDATE` | presence PUSH | [device name, presence state, firmware version, sample rate, time to live ms] |
| `0x0305` | `REGISTRY_UPDATE` | registry XPUB, topic of the device | [device name, sequence, presence state, firmware version, sample rate, time to live ms, last seen time] |
| `0x0306` | `SNAPSHOT_REQUEST` | DEALER to the registry ROUTER | [prefix, after key, maximum count] |
| `0x0307` | `SNAPSHOT_RESPONSE` | answer | [sequence, entries, complete], at most `SNAPSHOT_PAGE_ENTRY_COUNT` entries |
| `0x0308` | `DEVICE_COMMAND_REQUEST` | DEALER to the devices ROUTER | [device name, command, value]; `SET_RATE` or `GET_RATE` |
| `0x0309` | `DEVICE_COMMAND_RESPONSE` | answer | [device name, command, accepted, value afterwards] |
| `0x030A` | `MANIFEST` | live topic `rollout.<site>` and answers | [rollout id, version, image size, chunk size, chunk count, hash]; the hash is BLAKE2b of 32 bytes over the image |
| `0x030B` | `CHUNK_REQUEST` | DEALER to the rollout ROUTER | [rollout id, device name, chunk index, confirmed chunk count] |
| `0x030C` | `CHUNK` | answer | [rollout id, chunk index, data] |
| `0x030D` | `ROLLOUT_STATUS` | DEALER to the rollout ROUTER | [rollout id, device name, state, version, confirmed chunks, resumes, detail] |
| `0x030E` | `REGISTRY_HEARTBEAT` | registry XPUB, topic `~registry` | [sequence, entry count] |

Column bytes are little-endian: the deltas are unsigned 32-bit milliseconds after the base time, the values elements of
the number type (IEEE 754 for the floats), the qualities one byte per sample. `netcom_fleet_devices --print-sizes`
prints the bytes per sample of the row and column layouts in every number type beside the map form and JSON, then runs
the fleet as without the flag. The golden
files of every message are under `tests/test_data/fleet`, written by `tools/msgpack_reference.py --fleet`.

### Legacy frame

The raw-TCP device of course 1 sends the frame
`A5 C3 | VERSION | FLAGS | COUNTER (2) | TYPE (2) | LENGTH (1) | PAYLOAD | CRC32 (4)`, the numbers little-endian, the
CRC32 over version to payload. The sample payload of type `0x0010` is 8 bytes: site number (1), device number (2),
sensor kind (1), value x 100 as a signed 32-bit integer. A connection may send the samples of one device only, the
device of its first sample.

`LegacyGateway` runs in the proxy with `--legacy ENDPOINT` (port 5900 by convention). It is a STREAM socket, so it
speaks plain TCP only: every read arrives as the routing id of its connection and the bytes, a zero-length frame
announces a new connection or the end of one, and the gateway closes a connection by sending its routing id and an empty
frame. `LegacyFrameDecoder` reassembles a frame split over reads and several frames in one read, skips garbage and
frames with a wrong CRC32 to the next `A5 C3` and counts them. A frame of another version or type and a sample of an
unknown sensor, site 0, a device number above 9999 or a value that the number type of its sensor can not hold is counted
as invalid and dropped, the connection stays. The gateway closes a connection and counts the reason when it sends the
samples of a second device (impostor), a payload length above `MAXIMUM_LEGACY_PAYLOAD_SIZE` or more than
`MAXIMUM_LEGACY_BUFFER_SIZE` unframed bytes (abusive), more frames than its `RateLimiter` allows, a burst of
`LEGACY_FRAME_BURST_COUNT` and one more every 20 ms (abusive), or no whole frame for `LEGACY_IDLE_TIMEOUT_MSEC` (idle,
garbage does not count); a connection beyond `MAXIMUM_LEGACY_CONNECTION_COUNT` is closed at once (refused). A sample is
stamped with the wall time of its arrival, flagged `CLOCK_UNSYNCED` (and `OUT_OF_RANGE` outside the range of its
sensor), published on the live path with the sequence of its topic and added to the row batch of its device on the
durable path. A batch that the proxy refuses is retried with `RetryPolicy`; an exhausted one is given up with a
`RetryReport` in the log and counted. A reconnecting device starts its topic and batch sequences at 1 again, which a
subscriber reads as a restart, not as a gap.

## 6. Loss policy per consumer class

| Class | Socket | High water marks | On overload |
|---|---|---|---|
| Dashboard and analytics | public XPUB | send 10,000, receive 1,000 | the XPUB drops for that subscriber only; the subscriber counts the gap from the sequence and gives up past 10,000 missed messages, then resynchronises from the cache |
| Last value cache | public XPUB | as above | drops like a dashboard; the next value of a topic repairs it |
| Alerter | alerter XPUB with `XPUB_NODROP` | send 100,000, receive 100,000 | a refused send waits in a queue of the proxy of at most 10,000 messages; a full queue drops and counts |
| Recorder | durable PUSH with `ZMQ_IMMEDIATE` | 1,000 each way | the proxy stops reading the durable PULL, the device sends are refused, their `RetryPolicy` retries and reports |

A high water mark is sized as rate x tolerated delay: a dashboard that may lag one second behind a site of 10,000
messages per second needs 10,000; above that, the delay grows without a bound and the data is stale anyway.

Every socket of the durable path (the device and gateway PUSH, both sockets of `DurableIngest`, the recorder PULL and
those of the load driver) and both ends of the alerter feed take `DurableIngest::getDurableSocketOptions`: no ZMTP
heartbeats and the TCP keepalive on. A path that blocks has readers that stall on purpose, and a peer with heartbeats
drops a reader that does not answer its PING within the heartbeat timeout, with the batches in the pipe and the TCP
buffers; libzmq 4.3.5 also aborts a reader whose own heartbeat times out while its input is stopped
(`stream_engine_base.cpp:396`). The alerter is at risk with its queue of 100,000: libzmq reads the connection again only
after about half of a full queue is taken, which a slow alerter does not do within 3 seconds. The keepalive of
`Settings` finds a lost host within 90 seconds instead. `netcom_cli listen --delay` turns its own heartbeats off for the
same reason. Measured on the stall of section 16: before the change a recorder stopped for 15 seconds lost 1,029 of
7,574 batches without a report, after it none.

## 7. Registry and cache

The registry is Clone with ephemeral values. A presence update creates or renews an entry and increments the global
sequence, which travels in the body; the request id of the envelope is the sequence of the device topic, so a mirror
sees a gap per topic. A mirror subscribes first, keeps the updates, takes the snapshot pages of its prefix, applies the
kept updates whose sequence is above the snapshot sequence and every later one whose sequence is above that of its
entry. A gap, a heartbeat whose entry count differs from the replica, or a silent registry starts a new snapshot with
backoff. A mirror also removes an entry whose time to live passed without an update, the safety net for a lost removal.
The last value cache is `LastValueCache` of the library, bounded by `MAXIMUM_CACHED_TOPIC_COUNT` (the topic updated
longest ago is evicted) and `CACHED_TOPIC_MAXIMUM_AGE_MSEC` (a topic without a value for that long is forgotten).

## 8. Recording

The recorder pulls batches from the durable output of every proxy node and writes them with `MessageJournal` in the
thread of a `RecordWriter`, fed over inproc so the receiving never waits for the disk. A journal file rotates at
`--rotate` bytes. The index `fleet.index` names every file with its number, record count and first and last time; it is
written to `fleet.index.tmp` and renamed, and a reader that finds only the temporary file reads that. The replayer reads
the files of the index only, never a directory listing, paces them by `--speed`, and skips a corrupt record or a torn
tail with a report of its offset.

## 9. Security

The allow-list is a text file, one key per line. A line whose first character that is not a space is `#` is a
comment; a comment never follows an entry on its line, because a Z85 key may hold `#`.

```
device site1.dev0042 KEY
gateway gateway-1 KEY site1. site2.
gateway fleet-proxy KEY rollout. site9.
consumer dashboard-a dashboard KEY site1. site2.
consumer alerter-1 alerter KEY ""
consumer recorder-1 recorder KEY
```

A gateway lists at least one prefix it may publish, a consumer the prefixes it may subscribe to; `""` is the empty
prefix, which allows every topic. The proxy stores the prefixes of an alerter line but does not enforce them on the
alerter socket. The classes are `dashboard`, `analytics`, `alerter` and `recorder`. The whole file parses or none of it
is used: an unknown kind or class, a wrong device name, a key that is not a valid Z85 key, a key on two lines or a name
with two kinds refuses it with the number of the line, and the last good configuration stays.
The key pair `fleet-proxy` is the client key of the legacy gateway and of the rollout announcements on the ingest XSUB,
so a secured fleet names it in a gateway line with `rollout.` and the prefixes of its legacy sites.

`netcom_fleet_admin enrol DEVICE` writes the key pair `site1_dev0042.key` and `.key_secret`, appends the line and prints
the enrolment record without the secret key. Enrolling an enrolled device adds a second line, so both keys work during
a rotation; `revoke DEVICE --public-key KEY` ends the overlap, `revoke DEVICE` removes every line and exits with 1 when
the device has none. Every rewrite goes to `FILE.tmp` first and is renamed over the file. The proxy and the admin read
the file every second and take it when its text changed; a text that does not parse is reported once. ZAP decides only
at the handshake, so the proxy also checks every publication and subscription against the current table: a revoked
device loses its rights on its open connection with the next table. ZAP domains: `fleet-devices` (ingest XSUB, durable
PULL), `fleet-live` (public XPUB), `fleet-alerter`, `fleet-recorder` (durable PUSH) and `fleet-rollout` (the rollout
ROUTER of `netcom_fleet_admin rollout --secure`). `docs/SECURITY.md` section 9 has the rights of every line.

## 10. Rollout

A plan such as `canary:site1,waves:site2..site4` gives a canary wave and one wave per site, `canary:site1+site2` puts
two sites into the canary; a site in two waves, a reversed range or an unknown word refuses the plan. The server is a
ROUTER of its own, not a `RouterServer`, because one devices process shares one DEALER and a per-peer rate limit would
refuse its devices; the slots and the credit window bound the work instead. It announces the manifest of the open wave
on `rollout.<site>` once per `ROLLOUT_STATUS_PERIOD_MSEC` with a sequence per topic, and answers an `IDLE` status of a
device of the open wave with the manifest, so a device that missed the announcement still takes part; a device that
already runs the version counts as updated. A device requests chunks in their order, at most `CREDIT_WINDOW` in flight
beyond its confirmed count; a chunk outside that window is refused with `LIMIT_EXCEEDED` and counted. A transfer holds
one of `MAXIMUM_CONCURRENT_TRANSFERS` slots from its first chunk to its final status, the others get `BUSY` and retry
with backoff, and a slot silent for `TRANSFER_IDLE_TIMEOUT_MSEC` is freed. A request below the highest chunk served, or
a final status with resumes, marks the device as resumed. A status or a request of another rollout, of a closed wave or
of a device that ended is answered with the state that the server holds (`HALTED` behind a halt) and counted as stale.
With `--secure` the ZAP User-Id of a request must be the device that it names. A device verifies the hash of the whole
image before it activates the version. A wave ends when every device of its sites that reported is updated or failed,
but not before two status periods, so every running device reported once; at `--wave-timeout` (default
`WAVE_TIMEOUT_MSEC`) it ends anyway and its silent devices count as failed. A wave whose failed share is above
`--halt-at` (`5%` by default, a share on the limit does not halt) halts the rollout and the next waves never open.
`netcom_fleet_admin rollout` prints the manifest with the hash as one hex word (what `b2sum -l 256` prints), one line
per ended wave (`wave 1: devices 10, updated 9, resumed 2, failed 1, bytes 41943040, time 31.5 s`, with `, timed out`
and `, halted` when they apply) and exits with 0 after `rollout complete`, with 1 after `halted at WAVE` or a stop
before the end.

## 11. Alert rules

`apps/fleet/rules.txt` holds one rule per line: `threshold PREFIX SENSOR above|below WARNING ALARM`,
`rate PREFIX SENSOR CHANGE SECONDS` and `silence PREFIX SECONDS`. A threshold leaves WARNING or ALARM only when the
value is back inside the warning limit by one percent of the limit, so a value on the limit does not flap.

## 12. Tests

| Test | What it proves |
|---|---|
| `test_Fleet*`, `test_<Class>` | every class alone with the `MockClock` or the `SharedMockClock`, on inproc endpoints |
| `tests/e2e/fleet_fanout_test.sh` and `.ps1` | devices x seconds through two regional proxies and a central one: the replayed recording equals the generated stream minus the gaps, the gaps equal the reported drops, a proxy killed and restarted; `--relay wan` puts the hostile relay on the regional-to-central link |
| `tests/e2e/fleet_rollout_test.sh` and `.ps1` | enrol and revoke through `netcom_fleet_admin`; the device in C with its enrolled key publishes through a proxy with keys to an alerter; a 4 MB image in two waves through the flaky relay profile: every device updated or reported failed, the hash of the manifest is that of the file; a forced halt through the slow profile with a short wave timeout |
| `tests/e2e/fleet_lvc_draft_test.sh` | draft API build only (section 17): the stable cache and `netcom_fleet_lvc` on one feed replay the same topics with the same sequence numbers; the first replay of a new subscriber reaches it alone; `ZMQ_TOPICS_COUNT` counts the prefixes; a stable build skips it |
| `tests/e2e/fleet_web_test.sh` and `.ps1` | WebSocket test build only (section 18): browsers of `tools/zws_client.py` behind `netcom_fleet_web` see the public prefix only, every sample decoded without a gap past the heartbeat period; a third browser is shut down at the connection limit (on Windows it stays, `refused` is 0), a subscription above the size limit ends its connection, a relay with a small frame size relays nothing; another build skips it |
| `tests/e2e/fleet_floor_test.sh` | PGM test build only (section 19): the relay signs every public publication, every panel of 1, 10 and 50 over epgm and over TCP shows every topic of the public prefix, the panels of the floor drop the records of a relay with another key, the bytes of the proxy stay flat over epgm and grow with the panels over TCP; a proxy with CURVE lets the relay in by its consumer line and refuses the prefix outside it; another build skips it |
| `netcom_fleet_load --size smoke\|full\|soak` | the ramp to the knee and the ten-minute soak; prints `invariant,fleet,NAME,ok\|FAILED,DETAIL` and `measured,fleet,NAME,VALUE,UNIT` lines for `tools/run_load_test.sh` |

## 13. Message flows

The frames of every path and the decoding rules are in `docs/PROTOCOL.md` section 12; these are the flows in their
order.

```
live sample      device PUB --[topic, SAMPLE]--> ingest XSUB 5561 --(publish ACL, prefix counters)--+
                   +--> public XPUB 5562 --> cache --mode lvc 5564 --> dashboard, netcom_cli, fleet_subscriber.py
                   +--> alerter XPUB 5567 (XPUB_NODROP, queue of the proxy) --> alerter
                   +--> upstream XPUB --> ingest XSUB of the central proxy (--upstream)
subscription     consumer SUB "site1." --> XPUB --> XSUB --> device PUB: a device sends only what someone subscribes
durable batch    device PUSH --[device name, COLUMN_BATCH]--> durable PULL 5563 --(ACL by User-Id)-->
                   durable PUSH 5568 (immediate) --> recorder PULL --inproc--> RecordWriter --> MessageJournal files
blocked batch    no recorder --> the ingest holds one batch and stops reading --> the device sends are refused -->
                   RetryPolicy with backoff --> RetryReport "given up" and the counter of the device
presence         device PUSH --[PRESENCE_UPDATE]--> registry PULL 5559 --> entry, sequence + 1 -->
                   updates XPUB 5569 [device name, REGISTRY_UPDATE], every second [~registry, REGISTRY_HEARTBEAT]
mirror           SUB 5569 first, keep the updates --> DEALER: SNAPSHOT_REQUEST [prefix, after key, count] -->
                   ROUTER 5565 --> SNAPSHOT_RESPONSE pages until complete --> apply the kept updates above the sequence
late joiner      dashboard SUB "site1." --> LVC XPUB 5564 sees the subscription --> the newest value of every
                   cached topic of the prefix at once --> then the live stream
device command   netcom_fleet_devices control site1.dev0007 rate 10: DEALER --[DEVICE_COMMAND_REQUEST]-->
                   command ROUTER 5641 --> [DEVICE_COMMAND_RESPONSE site1.dev0007 SET_RATE accepted 10]
legacy device    raw TCP --> STREAM 5900 [routing id, bytes] --> LegacyFrameDecoder --> SAMPLE on the live path and
                   ROW_BATCH on the durable path, connected like a device with the key pair fleet-proxy
rollout          admin --[rollout.site1, MANIFEST]--> ingest XSUB 5561 --> devices of the wave;
                   device DEALER --[CHUNK_REQUEST]--> rollout ROUTER 5566 --[CHUNK]--> device, at most CREDIT_WINDOW
                   in flight; hash check, activation, [ROLLOUT_STATUS ACTIVATED]; the wave ends, the next opens or halts
enrolment        netcom_fleet_admin enrol --> key pair files, a device line in the allow-list (FILE.tmp, rename) -->
                   the proxy reads the file within a second --> ZAP admits the key, the ACL its prefix
```

## 14. Invariants

The end-to-end scripts and the load driver print `invariant,fleet,NAME,ok|FAILED,DETAIL`; the `.ps1` twins print the
same names. A run fails when one line is `FAILED`.

| Run | Invariant | What it holds |
|---|---|---|
| `fleet_fanout_test` | recording replays | every recorded batch decodes, nothing skipped, repeated or failed |
| | recording equals generated minus gaps | the batches replayed equal the batches generated minus the batch gaps |
| | gaps equal reported drops | every batch gap is a batch that a device gave up with a report, one dropped by a proxy, or one lost in the killed proxy |
| | alerter gaps within reported drops and upstream loss | the alerter gaps are the drops of the proxy queue plus the samples lost upstream while the proxy was down |
| | killed proxy restarted and delivered again | after `kill -9` of the regional proxy and its restart the recording grows again |
| | dashboard printed its summary | the dashboard in `--plain` mode ran and printed |
| | resident memory within band | every program stays below the band, sampled by the script from `/proc/PID/status` |
| `fleet_rollout_test` | enrol and revoke | enrol exits 0 without printing the secret key; revoke removes the line, a second revoke exits 1 |
| | device in C with keys | `netcom_fleet_cdevice` sends every sample, the alerter gets its four topics without a gap; a wrong device name exits 64 |
| | rollout completed both waves, every device updated or failed, hash verified | the image reaches every device of both waves through the flaky relay or the device reports its failure; the hash of the manifest is that of the file |
| | flaky link reset, forced halt | the relay reset connections and the devices resumed; a forced failure limit halts the rollout with exit 1 |
| `netcom_fleet_load` | durable loss 0 | every batch pushed is recorded, the waits counted |
| | gaps equal drops | on the public path the sent messages equal the received ones plus the gaps, without duplicates |
| | alerter loss 0 below its queue | the alerter receives every sample of its prefix that the proxy counted, or the queue drop counts it |
| | knee found | the first step that drops, or the line that the knee lies above the end rate |

## 15. Run book

Start order on one computer, every program in its own terminal, from the repository root:

```
$ ./build/netcom_fleet_proxy                                         # ingest, public, alerter, durable, control 5591
$ ./build/netcom_fleet_cache --mode registry --control ""           # presence 5559, snapshot 5565, updates 5569
$ ./build/netcom_fleet_cache                                         # last value cache 5564, control 5642
$ mkdir -p build/rec && ./build/netcom_fleet_recorder record --directory build/rec
$ ./build/netcom_fleet_alerter --rules apps/fleet/rules.txt
$ ./build/netcom_fleet_devices --devices 1000 --rate 1
$ ./build/netcom_fleet_dashboard site1.
```

A consumer may start before or after the devices; the devices send a live topic only once a subscription reached them,
so the per-prefix rates of the proxy stay empty until a consumer runs. Every server answers
`./build/netcom_cli control tcp://127.0.0.1:PORT status|statistics|stop` on its control port of `docs/OVERVIEW.md`.

A secured fleet: `netcom_cli keygen --directory build/keys --name fleet-proxy` once,
`netcom_fleet_admin enrol site1.dev0042 --keys build/keys` per device, a consumer line per consumer key (section 9),
then the proxy with `--keys build/keys --allow-list build/keys/allow-list.txt` and the devices and consumers with
`--keys build/keys`.
A key rotation is a second `enrol` and, once the device runs on the new key, `revoke DEVICE --public-key OLD`.

A tree: the central proxy as above, regional proxies with `--node 1` and `--node 2` and
`--upstream tcp://127.0.0.1:5561`, the devices with `--live tcp://127.0.0.1:5661,tcp://127.0.0.1:5761` and
`--durable tcp://127.0.0.1:5663,tcp://127.0.0.1:5763`, a recorder with `--source` of every regional durable output.

| Symptom | Look at | Cause and action |
|---|---|---|
| the dashboard says `values silent for N s, subscription K sent` | `status` of the proxy and the cache | the cache or the proxy is down; it subscribes again with backoff and reports when it gives up, libzmq reconnects |
| the proxy prints no rate lines | a consumer | the devices send no live topic nobody subscribes to: start a consumer |
| `durable_blocked` rises, devices print `given up` with a `RetryReport` | the recorder and its disk | no recorder or one that stalls; start it or free the disk, the blocked batch goes first |
| a consumer counts gaps, a fast one does not | the slow consumer | it is too slow for its high water mark, or over TCP the proxy cut it off after a missed heartbeat (section 6); past `MAXIMUM_SUBSCRIBER_LAG_COUNT` it resynchronises from the cache |
| `alerter_dropped` above zero | the alerter | the queue of the proxy was full: the alerter is too slow or was down |
| `forged`, `durable_forged` or `refused_subscriptions` rise | the allow-list | a device publishes outside its prefix or a consumer subscribes outside its lines |
| `legacy_abusive`, `legacy_impostors` or `legacy_crc_errors` rise | the legacy devices | a device floods, sends another device or a broken line; the gateway closes or skips and counts |
| the recorder counts `failed` records | the disk | a full disk: the writer counts every record it can not write, warns and tries the next file; free space, the replayer skips a torn tail with a report |
| a rollout prints `halted at wave N` and exits 1 | the wave lines and the failed devices | the failed share passed `--halt-at`; fix the cause and run a new `--rollout-id` |

### Metrics and alerts

Every program answers `netcom_cli control ENDPOINT statistics` on its control port: the proxy on `5591` (node N adds
the node port offset times N), the cache on `5642`, the recorder on `5643`, the alerter on `5644` and a device
process on `5640`. Every counter starts at 0 with the process, so the rise between two polls is the thing to watch.

| Program | Counter | Meaning | Alert |
|---|---|---|---|
| proxy | `ingest_messages`, `forwarded` | live messages from the devices, messages sent to the public side | the ingest rate below the rate of the fleet for 5 minutes: devices or a regional proxy are down |
| proxy | `subscriptions`, `unsubscriptions` | subscribe and unsubscribe messages that reached the proxy | no rate lines and no subscriptions: no consumer runs |
| proxy | `alerter_pending`, `alerter_dropped` | messages that wait for the alerter, messages dropped at the full queue of 10,000 | any rise of `alerter_dropped`: page, the alerter missed samples; `alerter_pending` above 5,000: it is about to |
| proxy | `durable_received`, `durable_sent` | batches from the devices, batches to the recorders | `durable_sent` flat while `durable_received` rises: no recorder takes them |
| proxy | `durable_blocked` | times that no recorder took a batch and the ingest stopped reading | any rise: see "A dead recorder or proxy" |
| proxy | `forged`, `durable_forged`, `refused_subscriptions` | publications outside the prefix of their key, subscriptions outside the lines of a consumer | any rise: see "Failing authentication" |
| proxy | `zap_allowed`, `zap_denied`, `zap_malformed` | CURVE handshakes that the allow-list let in or refused, ZAP requests that the handler cannot serve (only a proxy with `--keys`) | any rise of `zap_denied`: see "Failing authentication" |
| proxy | `malformed`, `durable_malformed` | messages that are not a topic and an envelope, or not a device frame and an envelope | a steady rise: a device of another firmware or a scanner |
| proxy | `legacy_crc_errors`, `legacy_impostors`, `legacy_abusive`, `legacy_skipped_bytes` | broken lines, a device that sends another device, floods, bytes that the gateway skipped | a rise from one address: that device, see the symptom table |
| cache | `topics`, `replays` | topics that the last value cache holds, cached values sent to new subscribers | a burst of `replays`: consumers that resynchronise, see "A slow consumer" |
| cache | `resyncs`, `stale` | resynchronisations of the replica of the registry after a gap or a silence, updates older than the entry | `resyncs` rising steadily: the replica reads the registry too slowly |
| recorder | `records`, `failed`, `malformed` | records written, records that could not be written, batches that did not decode | any rise of `failed`: page, the disk of the recordings is full |
| alerter | `gaps`, `resubscribes`, `dropped_events` | publications missed by sequence, subscriptions sent again after a silence, events dropped at the bound | any rise of `gaps` or `dropped_events`: the alert path lost data |
| devices | `given_up`, `dropouts` | batches given up after their retries or at the 8 pending batches of a device, devices in a dropout | any rise of `given_up`: the durable path was away for longer than a batch could wait (its retries end after about 4 s at the latest by default) |

### Deploy a new version

The live path forgives a restart. The durable path gives up a batch after its retries, at the latest after about 4 s of
refusals with the default `RetryPolicy` and often sooner, so replace a proxy or a recorder quickly:

1. A regional proxy: restart it on the same ports and with the same `--node`. The devices and the recorder reconnect
   to it by themselves; `tests/e2e/fleet_fanout_test.sh` kills a regional proxy with SIGKILL and starts it again, and
   checks `killed proxy restarted and delivered again` and that every gap is a reported drop or a message of the
   queues of the killed node. The subscribers reconnect and libzmq sends their subscriptions again.
2. The central proxy after the regional ones, the same way; the regional proxies reconnect upstream.
3. A recorder: start the new one with another `--directory` next to the old one; both pull from the durable output and
   each batch goes to one of them. Stop the old one, it writes what its queue holds and ends; replay both directories.
4. The cache, the alerter and the dashboards: restart. A dashboard resynchronises from the cache; the alerter misses
   the samples of its restart and its rules go on with the next values.

A firmware of the devices goes out as a rollout in waves (section 10), never by a restart of the fleet.

### A slow consumer, a dead recorder or proxy, failing authentication

**A slow consumer.** The public `XPUB` drops for that subscriber only (section 6): the proxy and the other consumers
are not affected. The consumer counts the gap from the sequence and resynchronises from the cache past
`MAXIMUM_SUBSCRIBER_LAG_COUNT`; the cache counts the values that it sends as `replays`. Move the consumer to a host
with time to read, give it fewer prefixes, or put it behind its own regional proxy. The alerter is the exception: its
`XPUB_NODROP` path waits in a queue of 10,000 and only then drops (`alerter_dropped`).

**A dead recorder or proxy.** `durable_blocked` rises at the proxy, `durable_sent` stops, the devices retry up to
8 batches each and then print `given up` with a `RetryReport` per batch. Start the recorder (or the proxy) again; the
blocked batch goes first. A dead regional proxy shows as an ingest rate that falls by its share at the central proxy;
the devices of that node print nothing for the live path, which has no acknowledgement.

**Failing authentication.**

| Symptom | Cause | Action |
|---|---|---|
| `zap_denied` rises, the device or consumer gets nothing through | its key is not in the allow-list or was revoked | `netcom_fleet_admin enrol DEVICE`, or the consumer line of section 9; the proxy reads the changed allow-list by itself |
| the same, and `zap_denied` stays flat | the peer holds another `fleet-proxy.key` than the proxy: the CURVE handshake fails before ZAP | give it the public key of the proxy node |
| `forged` or `durable_forged` rises | a device publishes outside its prefix | a misconfigured device name, or a stolen key: revoke it |
| `refused_subscriptions` rises | a consumer subscribes outside its lines | the lines of the consumer in the allow-list |

## 16. Measured numbers

One computer: Intel Core i7-12700H (20 logical processors), 31 GiB, Linux 5.15, everything on loopback; g++-7 Debug
unless a line says otherwise, so the numbers are a floor. They are what the lectures show, never a gate.

| What | Run | Result |
|---|---|---|
| Message sizes | `netcom_fleet_devices --print-sizes`, 4 samples of 4 sensors | per sample: live 52.25 bytes, row 21.75, row as map 51.75, row as JSON 74.75, column 30.25 (int16) to 36.25 (float64), column auto 30.75 |
| Traffic table | `fleet_sizing.py --devices 5000 --sensors 8 --rate 1` (L083 asset) | 40,000 samples/s: live in 2.41 MB/s, out 7.71 MB/s to 3 full consumers and 4 site dashboards; durable 1.41 MB/s (35.2 bytes per sample against 60.2 live); presence 78 kB/s |
| Simulator | 100,000 devices, presence only, clang 18 Release | about 33,000 presence updates/s at a third of one core, 75 MB resident |
| Simulator | 10,000 devices x 2 sensors at 10 Hz, clang 18 Release | about 206,000 samples/s at half of one core |
| Registry | 100,000 devices | about 32,700 updates/s; a late mirror took 390 snapshot pages in about 3 s |
| Ingest load | `run_load_test.sh fleet --size smoke` | 82,736 sent = 82,736 delivered, 0 gaps; alerter 20,684 of 20,684; 2,114 batches recorded; p99 1 ms; 6.5 MiB peak; 22 s |
| Ingest load | `--size full` | no drop up to 100,000 messages/s, so the knee lies above; p99 591 ms at the top step; the soak stayed in 5,828 to 6,888 KiB |
| Slow subscriber | 8,000 messages/s on `site1.`, `listen --delay 5` beside a fast listener, 90 s | fast: 7,400 to 8,700/s, 0 missed; slow: about 194/s, gaps of 303,771 at second 41 and 281,655 at second 78 once its backlog of about 7,000 messages was read |
| Durable stall | 200 devices at 10 Hz, the recorder stopped (SIGSTOP) for 15 s | after: 7,569 batches sent = received = recorded; before the durable options of section 6: 7,574 sent, 6,899 received, 6,545 recorded, no report |
| Recorder | 100 devices at 10 Hz for 10 s | 886 batches, 38,228 samples in 405,926 bytes (10.6 bytes per sample); replay at `--speed 10` in about 1 s; one flipped byte skipped one record of 465 bytes and resumed |
| Recorder | the rotation test | 10,000 batches into 13 files |
| Legacy gateway | `legacy_device.py` in every mode | split and merged frames reassembled; 95 bytes of garbage skipped and counted with all 30 frames decoded; oversize and flood closed as abusive, a second device as impostor |
| Proxy tree | 2 regional proxies and a central one, 40 devices | `control site1.dev0007 rate 10` raised the topic from 1 to 10 per second in the next second |
| Fan-out e2e | `fleet_fanout_test.sh`, 30 s | 3,932 batches generated, 3,792 replayed, 140 gaps = 140 given up; alerter 117,824 samples, 13,504 lost upstream while the proxy was down; 4 to 11 MiB per program |
| Fan-out e2e | `--relay wan` | 3,967 generated, 3,662 replayed, 305 gaps = 305 given up |
| Fan-out e2e | `--ramp 1000:50000 --kill-proxy-at 30 --seed 3` | 11,902 generated, 11,570 replayed, 332 gaps = 332 given up; 50,000 offered and delivered at the last step, no knee; alerter 1,736,824 samples, 80 MiB; 71 s |
| Rollout e2e | `fleet_rollout_test.sh`, 20 devices | 20 updated, 18 resumed, 7 resets through the flaky relay; forced halt with exit 1; 41 s |
| Rollout e2e | `--devices 200 --seed 4` | 200 updated, 184 resumed, 76 resets, 872,923,136 bytes served for a 4 MiB image; forced halt after 32 failed; 3 min 46 s |
| Draft cache e2e | `fleet_lvc_draft_test.sh`, 50 devices x 2 sensors for 10 s, g++ 9 Debug | 100 topics, the same sequence in both replays; 150 replays of which 2 went to their subscriber alone; 2 subscribed prefixes; 14 s with 200 devices (400 topics, 600 replays) |

## 17. Draft cache

`netcom_fleet_lvc` (L126) is the last value cache of section 7 written for the draft API of libzmq; it exists only in
a draft API build. `ManualLastValueCache` of the library keeps the cache of `LastValueCache` (the same bounds, the same
eviction and age) but its downstream XPUB sets `ZMQ_XPUB_MANUAL_LAST_VALUE` instead of `ZMQ_XPUB_VERBOSE` and
`ZMQ_XPUB_MANUAL`: after the cache reads a subscription, libzmq sends the next message to the pipe of that subscription
only, so the first replay of a topic reaches the new subscriber and never a subscriber that already had the value. Its
upstream XSUB leaves `ZMQ_XSUB_VERBOSE_UNSUBSCRIBE` off, so of several cancels of a prefix only the last one reaches the
proxy. Neither cache forwards a cancel of everything: without a subscription before it, it would end the one that the
cache itself holds at the proxy, and the live feed would stop. The draft cache reads `ZMQ_TOPICS_COUNT` of its XPUB for
the statistic `subscribed`.

The option has two traps, both measured with libzmq 4.3.5 and both covered by `[DraftSubscriptions]`:

| Trap | What happens | What the cache does |
|---|---|---|
| Only the first message | `_last_pipe` is cleared after one send, so the second replay of a prefix that covers two topics goes to every subscriber of the topic again | counts the first replay of every read in `exclusive`, the others in `replays` only; a subscriber may see a value twice, as with the stable cache |
| A read without a replay arms it | a read of a subscription without a replay, or of a cancel that a connected subscriber sent, sends the next live message to that pipe only, or to nobody when its prefix does not match: a subscriber of `a` lost live values after another subscribed to `x`; the cancel of a disconnect has no pipe and arms nothing | turns `ZMQ_XPUB_MANUAL_LAST_VALUE` on just before a first replay and off (then `ZMQ_XPUB_MANUAL` on again) after a read without one |

`ZMQ_TOPICS_COUNT` counts prefixes, not subscribers (three subscribers of `a`, `b` and `a` give 2). A plain XPUB counts
a subscription once it has processed its pipes, which a read of `ZMQ_EVENTS` does; this manual XPUB counts it once the
cache has read it and applied it with `ZMQ_SUBSCRIBE`. libzmq 4.3.5 does not lower the count when the last subscriber of
a prefix disconnects without a cancel and counts the prefix again for the next one, so `subscribed` can drift upward.
The stable cache stays the one that the fleet runs: it needs only the stable API, the draft one shows what the draft
options change.

## 18. Browser dashboard

`netcom_fleet_web` (L119) shows the public part of the fleet in a browser without a web backend. It exists only in the
WebSocket test build of `tools/run_websocket_test.sh --build-dir build-ws`, whose libzmq has the `ws` transport.
`WebRelay` is a consumer of the public `XPUB` of the proxy in the dashboard class, a CURVE client with `--keys` and
`--name` like the recorder and the alerter (`FleetSecurity::setConsumerSecurity`), and an `XPUB` on
`ws://127.0.0.1:5550/fleet` for the browsers; its control endpoint is 5652. The page `apps/fleet/web/dashboard.html`
and its script `dashboard.js` need no npm and no web server: a browser opens the file, the build copies both into
`BUILD/fleet-web`, and `?endpoint=ws://HOST:PORT/PATH&prefix=PREFIX` changes the endpoint and the subscription.

| Part | What the page does |
|---|---|
| Subprotocol | offers the bare `ZWS2.0`: each side sends one routing-id frame and runs no mechanism; the page skips the empty routing id of the relay as its one skipped message |
| Frame | one ZeroMQ frame per binary WebSocket message, its first byte a flag: `0x00` the last frame, `0x01` more frames follow, `0x02` a command |
| Subscription | a message whose body is `0x01` and the prefix, `0x00` and the prefix cancels; the `ws` encoder of libzmq 4.3.5 has no SUBSCRIBE command (`ws_encoder.cpp`) |
| Decoder | a MessagePack reader of about 140 lines: integers of 64 bits as `BigInt`, the timestamp extension -1 in its 4, 8 and 12 byte forms, at most 8 levels and 4096 elements or bytes per length |
| Rows | a publication is the topic and the envelope `[version, type, sequence, sent time, body]`; a `SAMPLE` body is `[kind, time, value, flags]` and an integer value is divided by the scale of its kind (section 4); the newest sample of each topic is one row, a jump of the sequence counts as a gap |

The relay keeps the browsers to the public topics and bounds what one browser costs:

| Bound | Setting | What happens |
|---|---|---|
| Public prefixes | `--public site1.`, comma separated; an empty list is refused | the `SUB` subscribes upstream to these prefixes only, so libzmq drops every other topic before the relay reads it; a browser that subscribes to everything still sees `site1.` only |
| Frame size | `--max-frame 1024` (`WEB_MAXIMUM_FRAME_SIZE`) | a publication whose topic and envelope are larger is counted in `oversize` and not relayed |
| Message of a browser | `ZMQ_MAXMSGSIZE` 256 on the `XPUB` (`WEB_MAXIMUM_SUBSCRIPTION_SIZE`) | a subscription of 257 bytes ends the connection in libzmq; the relay never reads it |
| Connections | `--max-connections 64` (`WEB_MAXIMUM_CONNECTION_COUNT`) | the monitor of the `XPUB` counts `ACCEPTED` and `DISCONNECTED`; libzmq has no call that closes one connection of a socket, so `AcceptedConnection` shuts down the descriptor of an `ACCEPTED` above the limit, after a check that it is still a socket of the port, and libzmq closes it; the shutdown races the upgrade reply of libzmq, so the browser sees its connection end before or after the reply (measured: both under load); on Windows the connection stays open with a warning (docs/PLATFORMS.md) |
| Send queue | `ZMQ_SNDHWM` 1000 per browser | a browser that does not read loses its own messages inside the `XPUB`; the others do not wait for it, and its page counts the gaps |
| Heartbeats | none on the `XPUB` | a bare `ZWS2.0` peer has no mechanism: libzmq 4.3.5 aborts at the first heartbeat towards it (assertion `_mechanism != NULL`, `stream_engine_base.cpp:603`) |
| Encryption | none on `ws` | a browser has no CURVE; TLS comes from `wss` (L120) or from a terminator in front of the relay |

`netcom_cli control tcp://127.0.0.1:5652 statistics` reads `received`, `relayed`, `oversize`, `dropped` (a send that
the `XPUB` refused), `subscriptions` and `unsubscriptions` (libzmq passes a prefix once while a browser holds it),
`accepted`, `refused` and `connections`. `tests/e2e/fleet_web_test.sh` plays the browsers with `tools/zws_client.py`,
which speaks bare `ZWS2.0` and decodes the publications with its own MessagePack reader, as the page does.

Measured on the computer of section 16 with the build of `tools/run_websocket_test.sh`:

| What | Run | Result |
|---|---|---|
| Relay e2e | `fleet_web_test.sh build-ws --seconds 20 --seed 1`, 20 devices x 2 sensors on 2 sites | the browser of every topic decoded 338 samples of 20 topics, all of `site1.`, no gap, and stayed 17 s; the browser of `site1.dev0001.` got 6 samples of that device only; a third browser was shut down at 2 open; a subscription of 257 bytes closed its connection; a relay with a frame size of 32 relayed none of 130 publications; received 398 = relayed 398; 20 s |
| The page | Firefox 136 headless through Marionette, `dashboard.html` without parameters, 20 devices x 8 sensors on 2 sites, read after 8 s | 80 topics, 617 messages, 616 samples, 1 skipped (the routing id), 0 gaps; one row per topic with its value, unit, time, sequence and flags |
| Heartbeats | a libzmq `XPUB` on `ws://` that publishes every 100 ms with `ZMQ_HEARTBEAT_IVL` 1000, and `zws_client.py --subscribe abc --seconds 4` | the client received 11 messages, then `Assertion failed: _mechanism != NULL (stream_engine_base.cpp:603)` aborted the server; with 0 the client received 41 messages in its 4 s and the server ran on |

## 19. Plant floor

`netcom_fleet_floor` (L117) shows the public telemetry on the wall panels of a factory hall. Two hundred panels that
subscribe to the public `XPUB` of the proxy over TCP cost the proxy two hundred queues and two hundred copies of every
publication; one relay that sends every publication once to an epgm group costs it one consumer, however many panels
join. The program exists only in the PGM test build of `tools/run_pgm_test.sh --build-dir build-pgm`, whose libzmq
has OpenPGM; its control endpoint is 5651.

| Part | What it does |
|---|---|
| `--relay` | `FloorRelay`: a consumer of the public `XPUB` of the proxy (5562) in the dashboard class, a CURVE client with `--keys` and `--name` (`FleetSecurity::setConsumerSecurity`); its `SUB` subscribes to the `--public` prefixes only, as the browser relay does, and its `PUB` connects to `epgm://127.0.0.1;239.192.20.5:5548` with `ZMQ_RATE` `--rate` (1000 kbit/s, `FLOOR_RATE`) and the send queue of the public `XPUB` |
| Record | the topic, the envelope and a tag of 32 bytes: the authenticator of Crypto (L065, HMAC-SHA-512-256) under the floor key over the topic size in two bytes, the topic and the envelope, so no byte can move from the topic to the envelope |
| `--panel` | `FloorPanel`: `--panels N` panels (at most 100, `MAXIMUM_FLOOR_PANEL_COUNT`), each with its own `SUB` on the group and its own `Subscriber`; a record that is not three frames or whose tag the floor key does not verify counts in `bad_tags` and goes no further, the others go through the sequence tracker of their topic into the table of the terminal dashboard (`Dashboard`) |
| `--panel --tcp` | the same panel as a plain consumer of the public `XPUB` over TCP, without a tag: the comparison that the floor replaces |
| Floor key | a file of exactly 32 bytes, `head -c 32 /dev/urandom > floor.key && chmod 600 floor.key`, the same file on the relay and on every panel |

epgm has no handshake, no CURVE and no ZAP: every host of the hall can join the group and send to it. The tag shows a
panel that a record comes from a holder of the floor key and is unchanged. It does not stop a replay: the sequence
tracker of a panel drops an older record sent again, but a record of sequence 1 looks like a restarted device to it,
and a panel that joins late takes a replayed record as new. The tag hides nothing, so the relay carries the public
prefixes only, which every host of the hall may read. The key is shared, so a panel whose key leaks can sign records
too: the key of a hall is changed with its panels, and a hall that needs more keeps its panels on TCP with CURVE. pgm
turns the multicast loop off on a real interface, so a panel on the host of the relay reads the group of `lo`
(`127.0.0.1`) only (docs/MULTICAST.md).

`netcom_cli control tcp://127.0.0.1:5651 statistics` reads `received`, `relayed` and `dropped` of a relay, and `panels`,
`served_panels` (panels that showed a sample), `received`, `accepted`, `bad_tags`, `gaps`, `skipped` and `topics` (the
fewest that a panel shows) of a panel process. `dropped` counts a publication of another form or one that the send
refused. A feed above `--rate` fills the queue of the `PUB`, which drops without an error: `relayed` still counts those
records. A panel counts a gap only when a later record of the topic arrives, so compare its `received` with `relayed`
too. `--rate` starts at 12 kbit/s, below one packet of 1500 bytes a second OpenPGM aborts the process.

`tests/e2e/fleet_floor_test.sh` runs the proxy, 20 devices x 2 sensors on 2 sites, the relay of `site1.` and a forger: a
second relay of every site under another key on the same group. For 1, 10 and 50 panels up to `--panels` it runs a panel
process on the floor and then one over TCP, and sums `bytes_acked` of `ss` over the connections of the public port of
the proxy from the start to the end of every phase. At the end it runs a proxy with `--keys` and `--allow-list`: the
line `consumer floor-relay dashboard KEY site1.` lets the relay in and refuses its second prefix `site2.`, so the panel
shows the topics of `site1.` only.

Measured on the computer of section 16 with the build of `tools/run_pgm_test.sh` (g++ 9.4 Debug), everything on `lo`:

| What | Run | Result |
|---|---|---|
| Floor e2e | `fleet_floor_test.sh build-pgm --panels 50 --seconds 30 --seed 1`, phases of 5 s | the relay received 656 and relayed 656 signed records; every panel of every phase showed the 20 topics of `site1.`; the panels of the floor counted the records of the forger in `bad_tags` and showed none of them |
| Bytes of the proxy | the same run, bytes per second on the public port | over epgm 3337, 3294 and 3294 with 1, 10 and 50 panels (the relay and the forger); over TCP 4500, 13997 and 60476 |

## 20. A device in C

`netcom_fleet_cdevice` (L139) is a fleet device written the way firmware teams write it: C99, libzmq's C API and the C
library of msgpack-c (`dep/msgpack-c-c`, c-7.0.2), every buffer fixed at the start and nothing allocated by the device
code afterwards (libzmq still copies every frame into a message of its own). It publishes temperature, humidity,
pressure and voltage under `site9.dev0001.temp` and the other topics, beside `netcom_fleet_devices`, to the ingest XSUB
of the proxy; with `--keys DIR` it is a CURVE client with the enrolled key pair `site9_dev0001` and the public key
`fleet-proxy` of section 9. The name must be a fleet device name, the proxy and the dashboard accept no other topic.

`apps/fleet/c/FleetRecord.h` and `FleetRecord.c` pack the sample body and the envelope through a packer whose write
callback fills a buffer of the caller and refuses a byte beyond it. `[FleetRecord]` compiles them into `netcom_test`:

| What | Result |
|---|---|
| Sample body | equal to `tests/test_data/fleet/sample-int.msgpack` and `sample-float.msgpack` byte for byte, and to the C++ `Sample` of every sensor kind with a time before 1970 |
| Envelope | equal to the C++ `Envelope` of the same fields; the C++ fleet decodes it |
| The C library alone | `{"a": 1, "b": [1, 2.5, nil]}` equals `tests/test_data/format/map_mixed.msgpack`; `msgpack_pack_timestamp` of 1577836800 s gives `D6 FF 5E 0B E1 00` |
| Sensor table | the C table equals `FleetDefinitions::getSensorProperties` for kinds 1 to 8 |

The C unpacker answers with return codes where the C++ one throws, and it takes no limits, only the nesting is bounded
by the constant of 32 levels `MSGPACK_EMBED_STACK_SIZE`:

| Bytes | `msgpack_unpack_next` | `msgpack::unpack` |
|---|---|---|
| `C1` | `MSGPACK_UNPACK_PARSE_ERROR` | `msgpack::parse_error` |
| `92 01` | `MSGPACK_UNPACK_CONTINUE`, every byte read | `msgpack::insufficient_bytes` |
| `01 02` | `MSGPACK_UNPACK_SUCCESS` after one byte, the caller loops | one object |
| `DD FF FF FF FF` | `MSGPACK_UNPACK_NOMEM_ERROR`: it asks for four billion objects at once | `std::bad_alloc` without limits, `array_size_overflow` with them |

The last row runs only without a sanitizer, as `[testHugeCountWithoutLimits]` does: a sanitizer stops the process on
such an allocation instead of failing it. A device that reads MessagePack with the C library caps every size itself.

Measured on this host with the default ports: `netcom_fleet_proxy`, `netcom_fleet_devices --devices 2` and
`netcom_fleet_cdevice --count 6` gave `netcom_fleet_dashboard --plain --values tcp://127.0.0.1:5562` 12 rows (8 of the
C++ devices, 4 of the C device) and no gap; with keys, the enrolled C device published and a device with a key that is
not on the allow-list was denied by ZAP.
