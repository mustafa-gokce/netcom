# Arena: a multiplayer game server, a terminal client and bots

The fourth case study of netcom is an authoritative real-time game server as such servers run in production: a fixed
tick, compact snapshots and deltas, sessions that survive a reconnect, a terminal player client with prediction and
interpolation, bots and golden replays, anti-cheat, a lobby that places rooms by load, spectators that only get what
somebody watches, a load day with a tick budget, and an optional lecture with UDP snapshots over the draft API. This
document is the design of `apps/arena`; it serves the lectures L096 to L108. The wire format
is chapter 13 of [PROTOCOL.md](PROTOCOL.md), the ports are in the port table of [OVERVIEW.md](OVERVIEW.md) and the
keys and tickets in [SECURITY.md](SECURITY.md).

## 1. What the seed lacked

The broadcaster seed of L096 publishes state on one `PUB` every 100 ms without topics or sequences and sleeps against
the slow joiner, its C++ server discards the result of every send, and the seed's calculator runs `eval()` on the fields
of a request. The arena replaces each of these: the server alone simulates (clients send intent, never positions), a
fixed tick drives the world, every channel has a sequence and a keyframe, a joiner gets a keyframe at once, every send
result is counted, and an input is three integers that the room checks before the world sees them.

### 1.1 Requirements

| Requirement | How the arena meets it | Checked by |
|---|---|---|
| The server alone decides the state | clients send intent (`INPUT`: sequence, tick, flags), never a position; the room simulates | `test_ArenaCheats` (speed hack walks no farther) |
| The same match gives the same result everywhere | integer world, ordered containers, raw `mt19937` output, CRC32 checksum per keyframe tick | `test_World`, the golden replay of `tests/e2e/arena_replay_test.sh` |
| A fixed tick that keeps its numbers when work runs late | `TickClock` accumulator, catch-up bounded by `MAXIMUM_CATCH_UP_TICKS` | `test_TickClock` |
| A joiner and a client that lost messages are in sync at once | keyframe on join and on `NACK`, deltas against the latest keyframe | `test_SnapshotBuilder`, the forced HWM drop of `test_RoomServer` |
| A reconnect keeps the seat | session id in every join, a join moves its session to the new connection, a lost seat waits `SESSION_EXPIRY_MSEC` | `test_RoomServer` (rejoin, full queue, expiry) |
| No client retries forever | `RetryPolicy` with `MAXIMUM_RETRY_COUNT`, backoff with jitter, a `RetryReport` at the give-up | `test_PlayerClient` (give-up cases) |
| No player sees what it must not see | per-player view through `InterestFilter` on the session; the room topic is public state only | `test_InterestFilter`, `test_ArenaCheats` (empty-prefix subscriber) |
| Only placed players join, each ticket once | `TokenAuthority` ticket bound to name, node and room; a nonce table | `test_ArenaCheats`, `test_Lobby` (real node) |
| A cheat is refused and kicked, an honest player never | input checks of `InputQueue`, rate limits, a kick score that late inputs do not raise | `test_Room`, `test_ArenaCheats`, the load day |
| A slow spectator never stalls a tick | spectator keyframes on a conflated `SUB`, published only while watched | `test_Spectators` |
| A dead node costs the players their match, not their place | the lobby re-places every player of a dead node into a new room | `test_Lobby`, the load day |
| The tick stays within its budget | tick p99 of the node against `TICK_BUDGET_MSEC` | the load day (`tick budget`) |
| A player that leaves frees its seat, also on a full `PAIR` | a `LEAVE` that the `PAIR` refuses is kept and sent again | `test_RoomServer` (the full `PAIR`), the load day (`no ghost seat`) |

### 1.2 Invariants

The load day prints each invariant as an `invariant,arena,NAME,ok|FAILED,DETAIL` line and fails on any `FAILED`; the
replay script prints a `passed` or `failed` line for each case. The `measured` lines of throughput and tick times are
printed as well, but they never fail a run.

- `tick budget`: the tick p99 of the surviving node is at most the budget (`--budget-ms`, default 8 ms).
- `players re-placed`: the players of the lobby lines `re-placed N players of room R on node M` add up to the players
  that the killed node had.
- `no bot gave up`: no bot gave up, was kicked or was refused, and every bots process printed its summary line.
- `memory flat`: the resident memory of node 1 at the end is at most a quarter above its reference. The reference is
  the first sample, from the node timeout after the kill on, that grew at most 2 % in 3 seconds and leaves at least 4
  seconds of the run, or else the sample of that second; a run too short for the window is not checked.
- `no ghost seat`: once every bot ended, node 1 seats no player within 40 seconds, the session expiry included.
- `programs ended`: room node 1 and the lobby end with exit code 0 after the stop through their control endpoints; a
  node that aborted during the run fails here.
- `live replay has no mismatch` (replay script): a recorded match replays to every recorded keyframe checksum.
- `golden replay is equal to golden` (replay script): the golden file replays to the checksum of
  `golden_match.checksum`.

## 2. Architecture

| Process | Threads | Sockets |
|---|---|---|
| `netcom_arena_lobby` | `Lobby` (one `GenericWorker`), `SpectatorProxy` (one `GenericWorker`) | `ROUTER` of players and room nodes; `PAIR` to the proxy; proxy `XSUB` to every node, `XPUB` of the spectators |
| `netcom_arena_room` | `RoomServer` (network), `RoomSimulation` (rooms and tick) | `ROUTER` of the sessions, `DEALER` to the lobby, `PAIR` between the two threads; snapshot `PUB`, spectator `XPUB` |
| `netcom_arena_player` | main thread, one `Reactor` | session `DEALER`, snapshot `SUB`, lobby `RequestClient` |
| `netcom_arena_bots` | main thread, one `Reactor` for each bot | the sockets of a player for each bot |
| `netcom_arena_replay` | main thread | none for a file, a conflated `SUB` with `--watch` |

A player asks the lobby for a room (`MATCH_REQUEST`), gets the endpoints of a room node, the CURVE key of the node and a
join ticket (`MATCH_RESPONSE`), connects a `DEALER` to the command `ROUTER` of the node and joins with its session id
(`JOIN_REQUEST`, `JOIN_RESPONSE`). From then on it sends one `INPUT` per tick and receives the public
state of its room on the snapshot `SUB` and its own view on the session. A player without a lobby joins a node directly
with `--room`, which serves open rooms when it has no ticket key.

### 2.1 Threads of a room node

The network thread (`RoomServer`) owns every session socket: it checks joins, tickets, bans and rate limits, keeps the
sessions and their heartbeats, and reports the node to the lobby. The simulation thread (`RoomSimulation`) owns the
rooms, the tick clock, the snapshot `PUB` and the spectator `XPUB`. The two threads talk over one inproc `PAIR` only;
the network thread starts and stops the simulation worker from its own thread. A session id never crosses into the
simulation thread, the simulation addresses a seat by room id and entity id.

Every message on the `PAIR` is two frames: the command byte of `SimulationCommandType` and a MessagePack array.

| Command | Direction | Array |
|---|---|---|
| `JOIN` | network to simulation | join token (uint64), room id (0 for any room of the node), name |
| `JOINED` | simulation to network | join token, status (`ArenaStatusType`), room id, entity id, tick, seed |
| `INPUT` | network to simulation | room id, entity id, the bytes of the `INPUT` envelope |
| `NACK` | network to simulation | room id, entity id, channel, last tick; a `PLAYER` channel gets a keyframe on the session, a `ROOM` channel the next room keyframe on the `PUB` |
| `LEAVE` | network to simulation | room id, entity id |
| `LOST` | network to simulation | room id, entity id |
| `RESUME` | network to simulation | room id, entity id and, for a rejoin with a `JOIN_REQUEST`, the join token that `JOINED` answers with `RESUMED`; the next snapshots of the player and of the room are keyframes |
| `SEND` | simulation to network | room id, entity id, message type, envelope body |
| `KICK` | simulation to network | room id, entity id, `KickReasonType` |
| `REPORT` | simulation to network | capacity, player count, tick time p99 in microseconds, rooms with their player names |

Every send on the `PAIR` is non-blocking. Each end queues `pairQueueSize` commands of `RoomNodeConfiguration`
(`PAIR_QUEUE_SIZE`, four ticks of a full node, by default); a command that finds the queue full is dropped, warned about
and, on the network side, counted as `commands_dropped`. The sender undoes what a dropped command would have started:
the network thread refuses a join whose `JOIN` was dropped with `NODE_FULL`, the simulation frees a new seat whose
`JOINED` was dropped. A dropped `LEAVE` would leave the seat with the simulation until the node stops, a ghost player
that nobody plays, so the network thread keeps the seats of the dropped `LEAVE`s and sends them again at the start of
its next pass, before any new command. The kept seat can not go to another player meanwhile, the simulation holds it
until the `LEAVE` arrives; a `KICK` of the simulation for that seat ends the wait, the simulation freed the seat itself.
`[RoomServer][testLeave]` holds the simulation at a closed gate of the test clock, fills a `PAIR` of one command and
checks that the kept `LEAVE` frees the seat once the simulation reads again.

### 2.2 The tick

`TickClock` is a fixed-timestep accumulator on the injected clock: tick n is due at the start plus n periods of
`TICK_PERIOD_MSEC` (50 ms, 20 Hz). The simulation thread replaces the loop of its worker: it waits in the reactor until
the next tick is due and runs the due ticks from `maintain()`. In a quiet room the reactor alone wakes only every poll
period of 100 ms, which would run two ticks at once every time. A late wake-up runs at most `MAXIMUM_CATCH_UP_TICKS`
ticks and drops the rest of the periods with a count; the tick numbers stay consecutive, so inputs by tick stay valid.
The step of all rooms of a node is timed: its p50 and p99 are statistics, a step above `TICK_BUDGET_MSEC` is counted,
and the load day fails when the p99 exceeds the budget.

### 2.3 The world

`World` is deterministic: the same seed and the same inputs per tick give the same checksum on every compiler and
platform. Positions are integers in world units, 256 per map cell. The map (60 x 20 cells, a border and seeded wall
segments) and the spawn points come from the raw output of an `std::mt19937`; the std distributions differ between
standard libraries and are never used. Containers are ordered. One step applies the inputs in rising entity id order
(move, face, fire with a cooldown), moves the projectiles, applies hits and pickups and counts the timers down. An entity
id that is freed returns only after `ENTITY_ID_REUSE_TICKS`, so no client applies an old delta to a new entity. The
checksum is the CRC32 of the tick and every entity field in network byte order. `getMovedPlayer()` is the one movement
rule, used by the room and by the prediction of the client.

### 2.4 Snapshots

Every channel has a `SnapshotBuilder`: a keyframe on the first tick, every `KEYFRAME_INTERVAL_TICKS` ticks and after a
`NACK`, a delta on the other ticks. A delta is always against the latest keyframe, so a lost delta costs nothing and
only a missing keyframe is NACKed. A client that gets a delta whose keyframe tick it does not hold sends one `NACK` for
the channel and waits a keyframe interval before the next one. The `NACK` goes over the session. A `NACK` of the player
channel is answered with a keyframe on the session, the reliable path of the Clone pattern. A `NACK` of the room channel
makes the next room message a keyframe on the `PUB`: the room topic is public and shared, one keyframe brings every
subscriber of the room back at once, and it is small (pickups and the roster).

| Channel | Path | Content |
|---|---|---|
| room | snapshot `PUB`, topic `room.<id>.`, two frames with the topic sequence | pickups and the roster, what every player and spectator may see |
| player | session `ROUTER` to the player `DEALER` | the view of the player through `InterestFilter`, with its acknowledged input sequence |
| spectator | spectator `XPUB`, topic `spectate.<id>.`, one frame | the full state `SPECTATOR_DELAY_TICKS` old, keyframes only, only while subscribed |

A topic ends with a dot, so a subscription to `room.1.` never receives room 10. A subscription is no authorisation: a
client that subscribes to the empty prefix receives every room topic, which is why the room topic carries public state
only and the positions of players and projectiles go over the session (L105).

### 2.5 Sessions

A session id is 16 random bytes of libsodium, chosen by the client and carried by every `JOIN_REQUEST`. The `ROUTER`
keeps the routing ids that libzmq gives the connections, and the node maps every session to the connection of its latest
join. A client that reconnects joins again with the same session id: the session moves to the new connection and resumes
in its seat with a keyframe (`sessions_moved`), and the old connection is forgotten, a message on it gets `KICK`
`EXPIRED`, which makes a playing client join again. The session id is the only secret of a session: it is never logged,
published or sent to another session, and under the NULL mechanism it crosses the network in clear (CURVE closes this).

| State | Enters when | Leaves when |
|---|---|---|
| `JOINING` | a join passed the checks of the network thread | the simulation answers |
| `PLAYING` | the join was accepted | `SESSION_TIMEOUT_MSEC` without input or heartbeat, a leave, a kick |
| `LOST` | the session fell silent; the player stands still | a message on its connection, a join with its session id, `SESSION_EXPIRY_MSEC` |
| `REJOINED` | a lost session came back; it gets a keyframe | the next input |
| `LEFT` | a leave, a kick or the expiry; the seat is freed | never |

ZMTP heartbeats (`heartbeat_ivl`, `heartbeat_timeout`) close dead connections, but a `ROUTER` does not tell its owner,
so the room detects a lost player with a `HeartbeatTracker` fed by inputs and application heartbeats.

The node never sets `router_handover`, the option that lets a new connection take over the routing id of an old one,
because it has one fault in libzmq 4.3.5, and the master branch of libzmq still has the same code: a `ROUTER` with
`router_handover` aborts with `Assertion failed: !it->second.active (src/socket_base.cpp:2089)` when a new connection
takes over the routing id of a connection whose queue had reached its high-water mark, while the `ROUTER` still reads a
message of the old connection, and the old connection then drains its queue. The takeover enters the old pipe into the
table as writable, and the write activation that the full pipe still owes then trips the assertion. The steps are a
`DEALER` that does not read, a message of it that a poll of the `ROUTER` has fetched, a second `DEALER` with the same
routing id, then the first one reads; without the fetched message, or without a full queue, nothing happens. A client
that stops reading on purpose could abort a node that lets the routing id of a session be taken over, so the session id
travels in the join and the routing ids stay those of libzmq. `[RoomServer][testHandoverFault]` keeps the fault as the
pitfall of L099: it runs the steps on the sockets of the node and passes, and with `NETCOM_TEST_HANDOVER_FAULT=1` it
runs them with a chosen routing id and `router_handover` and aborts, which a step of the CI expects of the pinned
libzmq. `[RoomServer][testRejoinFullQueue]` moves a session whose old connection stopped reading with a full queue. A
send to a full session queue is dropped and counted as `sends_blocked` (section 6.1).

### 2.6 The client

`PlayerClient` runs its sockets, its timers, the keys and the frames on one `Reactor`. The keys are read from
`maintain()` without blocking through `Terminal::readKey`, never as a poll item. `Terminal::readKey` reports no key
release, so a key counts as held for `KEY_HOLD_MSEC` after its last press. The own player is predicted from the
unacknowledged inputs with `World::getMovedPlayer()` and corrected when the acknowledged state differs by more than the
reconciliation tolerance; a snapshot older than the newest one updates nothing. The others are drawn
`INTERPOLATION_DELAY_MSEC` in the past between the two snapshots around that time, with a clock offset estimated from
the ticks of the snapshots. The client sends one input per tick for the tick after its estimate, but never beyond the
newest snapshot tick plus `MAXIMUM_INPUT_LEAD_TICKS`: when the room runs slow, the estimate of the client runs ahead of
it, and without this cap an honest client would send inputs that the room refuses as `TOO_EARLY`.

A session that stays silent for `SESSION_TIMEOUT_MSEC` makes the client rejoin with its `RetryPolicy`. Only the session
counts: the snapshot `PUB` of a node goes on after the session of the player is gone. A rejoin keeps the session id and
asks the same node first; from the second attempt on, a client with a lobby asks the lobby. It asks the lobby at once
when the room refuses its ticket, is full or closes (a `KICK` with `ROOM_CLOSED`), and it asks the busy room
(`RATE_LIMITED`) again after the delay of its policy. When the policy is exhausted the client gives up and shows its
`RetryReport`; no client retries forever.

The trace of `--trace FILE` is a CSV file with the header `time_ms,kind,entity,tick,x,y`: one `true` line for the
position of each entity in the newest snapshot at the time of its tick, one `received` line at the time the snapshot
arrived, one `predicted` line for the own player and one `rendered` line for each drawn entity per frame. The chart of
L102 plots the three kinds of one entity against the time.

### 2.7 Bots and replays

`BotClient` drives the client core of a player with a behaviour: `random` (a seeded walk that fires now and then),
`scripted`, `idle`, and the cheats `speed-hack` and `input-flood`. A script has one step per line, a tick count and the
keys `w`, `a`, `s`, `d` and `f` or `-` for none, such as `20 dw`; `#` starts a comment line and the script repeats.

`ReplayRecorder` writes one `MessageJournal` per match, `room-<id>-<seed>.replay`, and refuses a file that exists. Its
records are the header, every join and leave, the inputs of every tick and the checksum of every keyframe tick; the
payload of each record is a MessagePack array.

| Record type | Payload |
|---|---|
| `HEADER` | arena version, room id, seed, tick period in milliseconds |
| `PLAYER_JOINED` | tick, entity id, name |
| `PLAYER_LEFT` | tick, entity id |
| `TICK_INPUTS` | tick, an array of `[entity id, input sequence, input flags]` |
| `CHECKSUM` | tick, checksum |
| `END` | last tick |

`ReplayPlayer` rebuilds the world from the seed and feeds it the recorded inputs; it reads with the streaming reader, so
a match cut by a crash replays up to the torn record. The golden leg of `tests/e2e/arena_replay_test.sh` replays
`tests/test_data/arena/golden_match.replay` and compares its final checksum with `golden_match.checksum`. The golden
files are not recorded from a running room: the `[testGolden]` generator lets `Room` play three scripted players for 600
ticks with fixed wall times. Regenerate them with `NETCOM_TEST_REGENERATE_GOLDEN=1 ./netcom_test "[testRegenerateGolden]"`,
review the diff and commit both files with the reason.

### 2.8 Lobby, placement and failover

Room nodes report to the lobby every `NODE_REPORT_PERIOD_MSEC` with a `NODE_REPORT` (endpoints, CURVE key, free
capacity, player count, tick time p99 and the rooms with the names of their players) and a node token of the ticket key.
The lobby tracks the nodes with a `HeartbeatTracker`; a node silent for `NODE_TIMEOUT_MSEC` is dead. New rooms go to the
least loaded node through a `WorkerSelector` with `LEAST_LOADED`: one worker per node, one credit per free room, the
credit back when a room closes. A match fills the open rooms first and counts the tickets that the nodes have not
reported yet. When a node dies, the lobby gives every player of each of its rooms a reservation in a new room on a
living node and logs `re-placed N players of room R on node M (match state lost)`; the players rejoin through the lobby
with the room they lost. Their match state is lost by design: replicating it would take the Binary Star and Clone
designs of L049 and L050, as in most session-based games.

### 2.9 Spectators

The spectator `XPUB` of a node runs with `xpub_verbose`, so the simulation sees every subscription and publishes a
spectator topic only while somebody watches it. The `SpectatorProxy` of the lobby connects its `XSUB` to the spectator
endpoint of every living node and binds the spectator endpoint of the lobby. Spectator keyframes are single-frame
messages (the topic, the byte `00`, the envelope), so a spectator `SUB` with `conflate` keeps the newest one and a slow
spectator never stalls a tick; the proxy drops and counts a multipart message, which a conflated socket would tear.
A conflated pipe of libzmq 4.3.5 holds one message in each direction, its subscriptions too, and a subscription
written while the I/O thread reads the pipe can stay behind: a viewer subscribes its one room before it connects, and a
second room is a new socket. A keyframe on the way in can stay behind the same way, and the next one overwrites it
without freeing it: LeakSanitizer reports the receive buffer that it holds, so a viewer that runs for days restarts
now and then. ThreadSanitizer reports a race on the flag `reader_awake` of the same pipe, which is never set and so
harmless. The proxy forwards the first subscription of a room upstream and the unsubscription of its
last spectator, each room once, because the `XSUB` counts the subscriptions that pass it. The feed is
`SPECTATOR_DELAY_TICKS` old, so a player can not wallhack through it.

### 2.10 Message flows

A player through the lobby, from the match to the first delta:

```
player                         lobby                        room node (RoomServer | RoomSimulation)
  | MATCH_REQUEST name ------->  |                              |
  |                              | least loaded node, ticket    |
  | <------- MATCH_RESPONSE      |                              |
  |   node, room, endpoints, serverKey, ticket                  |
  | SUB subscribe room.<id>., then connect to the snapshot PUB  |
  | DEALER (routing id of libzmq, CURVE with serverKey)         |
  | JOIN_REQUEST room, name, ticket, session id -------------->  | ticket, nonce, ban, rate limit
  |                                                             | JOIN over the PAIR -> seat
  | <-------------------------------------------- JOIN_RESPONSE | JOINED <- entity id, tick, seed
  | <------------------------------------------ PLAYER_KEYFRAME | session
  | <======================================== ROOM_KEYFRAME    | PUB room.<id>.
  | INPUT sequence, tick, flags (one per tick) -------------->  | INPUT over the PAIR -> InputQueue
  | <---------------------------- PLAYER_DELTA acknowledged seq | every tick
```

A lost delta, a dropped session and a closed room:

```
player                                                        room node
  | PLAYER_DELTA keyframe tick it does not hold                  |
  | NACK channel 2, last tick ---------------------------------> | NACK -> keyframe requested
  | <--------------------------------------------- PLAYER_KEYFRAME | session
  | (session silent for SESSION_TIMEOUT_MSEC)                    | LOST: the player stands still
  | JOIN_REQUEST with the same session id --------------------> | session moves to the connection, RESUME
  | <------------------------------------ JOIN_RESPONSE RESUMED | keyframes of the player and the room
  | <----------------------------------------- KICK ROOM_CLOSED | node stops (control stop)
  | MATCH_REQUEST to the lobby, a new room as above              |
```

A room node and the lobby:

```
room node                                    lobby
  | NODE_REPORT every NODE_REPORT_PERIOD_MSEC: |
  |   endpoints, serverKey, free rooms,        |
  |   players, tick p99, rooms with names,     |
  |   node token --------------------------->  | HeartbeatTracker, WorkerSelector credits
  | (silent for NODE_TIMEOUT_MSEC)             | dead: re-place its players, reservations
  |                                            | log "re-placed N players of room R on node M"
```

A spectator: `netcom_arena_replay --watch` subscribes `spectate.<id>.` on a conflated `SUB` of the lobby proxy; the
proxy forwards the first subscription of the room to the `XSUB` of every node; the node `XPUB` sees it
(`xpub_verbose`), its room sends a `SPECTATOR_KEYFRAME` at once and then every `SPECTATOR_INTERVAL_TICKS`, until the
last spectator of the room leaves.

## 3. Anti-cheat and abuse

| Threat | Defence | Counter |
|---|---|---|
| speed hack, inputs for future ticks | one input per tick, inputs more than `MAXIMUM_INPUT_LEAD_TICKS` ahead refused | refused inputs, kick after `KICK_REJECTED_INPUT_COUNT` |
| input flood | rate limit per session, a long flood kicks with `FLOODING`; more than one input for a tick refused | rate limited, kicks |
| replayed or forged input | rising sequence per session, flags limited to the defined bits | refused inputs |
| wallhack | per-player view through `InterestFilter` on the session, delayed spectator feed | none needed |
| forged join ticket | HMAC of `TokenAuthority`, audience node and room, bound to the name | refused tickets |
| replayed join ticket | nonce table until the expiry of the ticket | reused tickets |
| rogue room node | node token of the ticket key on every report | refused reports |
| spoofed snapshots | CURVE on the command channel with the key pinned from the lobby answer | handshake failures |
| session hijack | unguessable session id, never published; CURVE hides it on the wire | none |

A session kicked for cheating bans its name for `BAN_PERIOD_MSEC`. A ZeroMQ subscription is not an authorisation: ZAP
checks the key of a connection, never its subscriptions.

The kick for cheating counts the refused inputs that a client of this version never sends: an input beyond the lead
window, a second input for a tick, a sequence that does not rise, an undefined flag or a full queue. A late input
(`TOO_LATE`: behind the lag window, or moved to the current tick when that tick has an input already) is refused and
counted in `inputs_refused`, but it does not count towards the kick: it comes from a slow network or an overloaded
room and gives its sender nothing. An overloaded simulation reads the inputs of several ticks at once between two
steps, so the late inputs of an honest player arrive in a row; an input on time therefore takes its tick over from a
late input that was moved there, and a late input that finds the current tick taken is `TOO_LATE`. The client caps
its input tick at the newest snapshot tick plus the lead window, so a room that runs slow never sees an honest input as
too early. Before this rule every refusal counted, and the load day of section 5 kicked honest bots on an overloaded
node.

## 4. Budgets

The bandwidth budget of L098 is bytes per tick x players x tick rate. An entity costs 10 bytes in a keyframe; in a
delta a changed entity costs 3 to 11 bytes and an unchanged one nothing. A room runs `1000 / TICK_PERIOD_MSEC` = 20
ticks per second with a keyframe every `KEYFRAME_INTERVAL_TICKS` = 20 ticks, so one second of a channel is one keyframe
and 19 deltas.

The numbers below are measured with the codecs of this repository (`KeyframeMessage`, `DeltaMessage` and
`SnapshotBuilder::getEntityChanges()`), for rooms of players only, each player at its own position, in the message body
without the envelope. A "moving" player changes its position every tick; the delta of the first row of each pair is the
worst case of a room where everybody runs, the second one a quarter of the room running. "Bytes per second per player"
is what one player receives on its own channel: the whole room, because the interest filter of a small map keeps
everybody in view. Divide a delta by the players to get the cost of one entity. This is not the size series of
`[testBudgetSeries]` ([PROTOCOL.md](PROTOCOL.md) 13.6), which adds 6 pickups, turns every player and takes ticks of 3
bytes.

| Players per room | Keyframe bytes per player | Delta bytes per player (all moving) | Bytes per second per player (all moving) | Delta bytes per player (a quarter moving) | Bytes per second per player (a quarter moving) |
|---|---|---|---|---|---|
| 8 | 10.6 (85 per room) | 7.8 (62 per room) | 1263 | 2.5 (20 per room) | 465 |
| 32 | 10.2 (326 per room) | 7.2 (230 per room) | 4696 | 1.9 (62 per room) | 1504 |
| 64 | 10.1 (646 per room) | 7.1 (455 per room) | 9291 | 1.8 (118 per room) | 2888 |

A room of 64 players on the full-speed worst case sends 9291 bytes per second to each of its 64 players, 595 KB per
second and 4.8 Mbit per second for the room, before the headers of ZeroMQ and TCP (about 30 bytes per message). That is
the reason for the interest filter of L105 and for the snapshot cap of example 42: one full keyframe of 326 entities in
its envelope is 3284 bytes there and does not fit one datagram of 1472 bytes. The load day adds the numbers of a whole
run to this table in the lines `measured,arena,...`: `tick_p50` and `tick_p99` of the room node in microseconds and the
`bytes_per_second_per_player` of node 1 over the second half of the run, which counts the bodies of the keyframes and
deltas, without the envelope and the roster messages.

Every map-form message has at most 8 keys and every test sizes its rooms to the limits of the build, so the arena passes
the small-limit build of `tools/run_small_limit_test.sh` as well.

## 5. Load day

`tests/e2e/arena_load_test.sh` (and `.ps1`) runs a lobby, two room nodes and processes of bots, kills room node 2
halfway and prints the invariant lines: the tick p99 of node 1 within the budget, every player of the dead node
re-placed (the players of the `re-placed N players` lines of the lobby add up to the players that node 2 had), no bot
given up, kicked or refused (the counts of the summary line of every bots process, which the script prints), the
resident memory of node 1 flat after the re-placed players settled in, no seat left on node 1 once the bots ended, and
room node 1 and the lobby ended with 0. Without `--processes` a bots process takes 250 bots at most, so the 1000 bots of
L106 run in 4 processes; the bots play 5 seconds longer than the run, so the numbers at its end are read while every bot
still plays. `--relay PROFILE` sends a quarter of the bots through `tools/hostile_relay.py`: the relay sits in front of
the lobby, where the bots ask for their room, because the room nodes check tickets and take no join without the lobby.
The script is also the driver of `tools/run_load_test.sh arena`: `--size smoke` is the size of every push of CI (32 bots
for 36 seconds, the shortest run in which the re-placed players settle and the memory check keeps its seconds),
`--size full` the size of the nightly load job (100 bots in 4 rooms for 60 seconds, section 5.1), `--size soak` 200 bots
in 4 rooms for 30 minutes; the 1000 bots of L106 are given as options. The lobby writes a new ticket key for the run and
`netcom_cli keygen` the `arena_room` key pair of both nodes, so the bots play on CURVE with the key that the lobby
answer pins. The lobby of the script runs without a key pair, so the nodes report to it over a NULL `DEALER` and the
node token of every report keeps a stranger out. A lobby with `--keys` is a CURVE server for its players and its nodes:
a node whose `--keys` directory holds `arena_lobby.key` pins it on its `DEALER` (`[Lobby][testCurveNode]`), and a node
without that file reports over NULL with a warning at its start. The lobby and the nodes get `--seconds` of the run plus
`TIMEOUT_SECONDS`, so a killed script leaves no program behind for long, and every wait of the script is bounded. The
programs run inside the work directory with the core size limit raised to the hard limit, and a run that fails keeps the
work directory with the output of every program and the memory samples of node 1 (`memory.csv`); `KEEP_WORK_DIRECTORY=1`
keeps it after a run that passed as well.

The lines `measured,arena,bots=B;rooms=R,tick_p50|tick_p99|bytes_per_second_per_player,VALUE,UNIT` are numbers of the
machine that ran them, never limits. The runs of the table were made on one Linux host with 20 cores that was busy
with other work (load average 6 to 22), with the Debug build of g++ 7 (`-O0`), node 1 and node 2 on `tcp://127.0.0.1`,
seed 1, 250 bots per process at most:

| Bots | Rooms | Seconds | Tick p50 | Tick p99 | Bytes per second per player | Players of node 2 re-placed | Bots gave up, kicked | Memory of node 1 over its reference |
|---|---|---|---|---|---|---|---|---|
| 32 | 4 | 24 | 0.3 to 0.5 ms | 0.6 to 0.9 ms | 783 to 888 | 16 of 16 | 0, 0 | +7 % |
| 200 | 8 | 30 | 2.6 ms | 5.0 ms | 1621 | 100 of 100 | 0, 0 | +18 % |
| 500 | 16 | 30 | 5.8 ms | 12.2 ms (over the budget) | 1863 | 244 of 244 | 0, 0 | +20 % |
| 1000 | 16 | 60 | 18.4 ms | 28.4 ms (over the budget) | 2837 | 496 of 496 | 0, 0 | +32 % (over the quarter) |

The memory column of this table was taken with the reference of the first version of the script, 9 seconds after the
kill.

The smoke rows include the runs with a quarter of the bots behind the relay profiles `wan`, `flaky` and `partition`.
The tick time grows with the players of a node, and this Debug build breaks the 8 ms budget from 500 players on node 1
(all of them after the kill), at 200 players already when the host is busier (p99 19.4 ms at a load average of 13); an
optimised build on a quiet host is the run of the lecture, so these numbers show the shape and the failure mode, not
the capacity. The lobby re-placed every seat of node 2 in every run, and no bot gave up, was kicked or was refused at
any size, also on a node far over its budget: a node takes a session for every seat of its rooms
(`MAXIMUM_SESSION_COUNT`), the client caps the tick of its inputs at the newest snapshot plus the lead window, and the
late inputs of an overloaded node are refused but never counted towards a kick (section 3). The memory of node 1
stays flat while its players stay: in a run of 200 bots for 240 seconds node 1 held 19.5 MB from second 25 to the kill
at second 120 (56 KiB more in 95 seconds) and 34.0 MB from second 150 to the end.
After the kill it grows with the re-placed players, and a node over its budget takes much longer to get there: in a
run of 1000 bots for 120 seconds node 1 held 77.3 MB until the kill at second 60, grew to 148.2 MB by second 90 and
stayed there to the end. A reference at a fixed second, 9 seconds after the kill, came before that plateau, so
`memory flat` failed there with 32 % while the 120-second run passed it. The reference now follows the samples: it is
the first sample from the node timeout after the kill on that grew at most 2 % in 3 seconds. The Release node settles 17
to 18 seconds after the kill and passes (section 5.1); the Debug node of 1000 bots, far over its budget, settles late,
or not before the last 4 seconds of the run. A node that has not settled by then takes its sample of that second as the
reference, so the quarter still bounds its growth to the end, and the detail of the line says that it did not settle.
The smoke needs that: its node of about 9 MB grows in steps of its allocator of about 260 KiB, 3 % each, and on the
hosted runners of CI the Debug node of the smoke grew more than 2 % in every 3 seconds up to second 32, so the first
version of the reference failed the smoke in the Debug and coverage jobs. The soak within the budget is the check for a
leak; `tick budget` fails in the overloaded runs, which is what it is for.
The bytes per second per player count no envelope and no roster message and are an average over the second half
of the run, read while every bot still plays, so they sit below the full-motion line of section 4.

### 5.1 The Release build and the nightly size

The load day of L106 is measured on the Release build (g++ 9.4, `-O3`) of the same host, busy with other work at a load
average of 5 to 7:

```
tests/e2e/arena_load_test.sh build-release --bots 1000 --rooms 16 --seconds 60 --budget-ms 8 --seed 1
```

| Run | Tick p50 | Tick p99 | Bytes per second per player | Players of node 2 re-placed | Bots gave up, kicked | Memory of node 1 at the end, over its reference | Invariants |
|---|---|---|---|---|---|---|---|
| 1 | 4.7 ms | 8.5 ms (over the budget) | 2869 | 496 of 496 | 0, 0 | 146,700 KiB, +13 % (reference at second 48) | `tick budget` failed, the other five ok |
| 2 | 4.6 ms | 7.4 ms | 2888 | 496 of 496 | 0, 0 | 146,588 KiB, +12 % (reference at second 48) | all six ok |

One simulation thread steps every room of a node, so the 1000 players that node 1 holds after the kill take it to the
edge of the 8 ms budget on this host: one run of the two passed. The answer of a deployment is more nodes with fewer
players each, not a thread per room. Both runs freed every seat at once when the bots ended, and node 1 dropped no
command and blocked no send.

The nightly load job of CI runs `tools/run_load_test.sh arena --size full --build-dir build-release` on a hosted runner
of 4 cores, and CI runs 100 bots. What 4 cores carry was measured on this host with the whole load day bound to 4 cores
(`taskset -c 0-3`), the Release build, seed 1 and 60 seconds:

| Bots | Rooms | Tick p50 | Tick p99 | Bytes per second per player | Result |
|---|---|---|---|---|---|
| 100 | 4 | 0.5 ms | 0.9 and 0.9 ms | 1529 and 1587 | passed twice |
| 200 | 8 | 0.9 ms | 2.5 and 4.7 ms | 1438 and 1517 | passed twice |
| 300 | 8 | 1.2 and 1.6 ms | 2.0 and 7.5 ms | 1986 and 2028 | passed twice, once 0.5 ms below the budget |
| 500 | 8 | 2.8 ms | 16.3 ms | 2874 | `tick budget` failed |
| 1000 | 16 | 7.9 ms | 41.8 ms | 2861 | `tick budget` failed |

`--size full` is therefore 100 bots in 4 rooms for 60 seconds, 25 players in a room as in the 200-bot row: its p99 of
0.9 ms, measured while the host ran at a load average of 20 to 28, leaves almost all of the budget to a runner that is
slower or shares its cores, where 300 bots came within 7 % once. Every other invariant held at every size, also in the
runs whose tick failed. The 1000-bot day stays the local measurement of the lecture with the numbers above.

The soak, `tests/e2e/arena_load_test.sh build-release --size soak --seed 1` (200 bots in 4 rooms for 30 minutes, node 2
killed at second 900), is the leak check of the arena; it runs by hand, the nightly job soaks the job queue and the
fleet only. Its run on the Release build of this host passed all six invariants: tick p50 1.1 ms and p99 3.7 ms, 100 of
100 players re-placed, no bot gave up, every seat freed 1 second after the bots ended, 2397 bytes per second per player.
Node 1 held 18,868 to 19,128 KiB from second 60 to the kill and 33,308 to 34,128 KiB from second 1000 to the end, with
34,104 KiB at second 1200 and 34,108 KiB at second 1800: the memory follows the players and does not grow while they
stay. A first run of the soak found a fault of the script: its loop slept one second per sample, took 6 seconds longer
than the 1800 seconds and so read the end numbers of node 1 after the bots, which play 5 seconds longer than the run,
had left (0 players and too many bytes per player). The loop now sleeps until the second of the run on the wall clock.

### 5.2 Ghost seats and the lost node

Two faults showed in the 1000-bot days of the first version. A node too slow to read its `PAIR` lost `LEAVE`s: under
ThreadSanitizer, which runs the node several times slower, node 1 still seated 34 to 504 players 40 seconds after the
bots ended, in 4 runs of 4. `no ghost seat` catches it, and the kept `LEAVE`s of section 2.1 fix it: with them, the
same ThreadSanitizer node dropped 137,097 and 144,505 commands in two runs and still freed every seat 27 and 33 seconds
after the bots ended. Its tick and many of its bots fail there, the node is far over its budget.

One run in about 14 lost room node 1 to `Aborted (core dumped)` after the re-placement, and its logs went with the work
directory. The script now keeps the work directory of a failed run, with the core where the system writes cores into the
working directory, and `programs ended` fails a run whose node did not end with 0. In 26 further days of 1000 bots (5
under gdb, 5 under AddressSanitizer with UndefinedBehaviorSanitizer, 4 under ThreadSanitizer, 12 on the plain Debug
build) and in the 15 days of 200 to 1000 bots after the fixes (2 under ThreadSanitizer, 2 under AddressSanitizer, 2
soaks of 30 minutes), the abort did not come back, and the sanitizers reported nothing, so its cause is not proven.
netcom calls no `abort` and no `assert`; the one abort found on the paths of the node was the handover fault of libzmq
in section 2.5, and the node no longer sets `router_handover`. Its precondition, a full session queue, is counted as
`sends_blocked`, and that counter stayed at 0 in every run since it exists.

## 6. Run book

Every command below talks to a control endpoint with `netcom_cli control ENDPOINT COMMAND` (`status`, `statistics`,
`stop`). The lobby listens on `tcp://127.0.0.1:5610`, room node N on `5611 + N - 1`, as `docs/OVERVIEW.md` lists. A
counter that rises is the thing to watch, a number alone says little. Every counter below starts at 0 with the process.

### 6.1 Metrics and alerts

The lobby (`netcom_cli control tcp://127.0.0.1:5610 statistics`):

| Counter | Meaning | Alert |
|---|---|---|
| `nodes` | room nodes alive | below the number you deployed for 10 seconds: page |
| `dead_nodes` | nodes that missed `NODE_TIMEOUT_MSEC` (3 s) | any rise: page, then 6.4 |
| `replaced_players` | players that got a seat in a new room after a death | rises with `dead_nodes`, a rise without it is a fault |
| `unplaced_players` | players of a dead node that found no node with space | any rise: add a room node at once, see 6.4 |
| `reservations` | seats that wait for a re-placed player (30 s) | above 0 for longer than 30 s: a player never came back, no action needed |
| `no_node` | match requests with no free capacity | any rise: add a room node |
| `matches_refused` | match requests that got an error | rise with `unsupported`: a client of another version |
| `reports_refused` | node reports with a bad node token | any rise: a node with the wrong ticket key or a forgery, see 6.5 |
| `rate_limited` | requests dropped by the limit of a peer | steady rise from one address: a client that loops |
| `spectator_nodes` | nodes that the proxy is connected to | not equal to `nodes`: the proxy has not caught up, wait one report period |
| `spectator_multipart_refused` | multipart messages that the proxy dropped | any rise: a node that publishes the wrong frames |
| `spectator_subscriptions`, `spectator_unsubscriptions` | topics that the proxy subscribed and unsubscribed upstream, each topic once | the difference is the rooms watched now; a difference that only grows: viewers that never leave |
| `spectator_subscriptions_refused` | subscriptions dropped because 1024 topics are subscribed | any rise: a client that subscribes to made-up topics, block its address |
| `malformed`, `unsupported` | requests that the lobby could not read or of another protocol version | a steady rise: an old client or a scanner, look at the address in the log |

A room node (`netcom_cli control tcp://127.0.0.1:5611 statistics`):

| Counter | Meaning | Alert |
|---|---|---|
| `tick_time_p99_us` | 99th percentile of a tick in microseconds | above the budget, 8000 for 3 minutes: page |
| `over_budget` | ticks above `TICK_BUDGET_MSEC` | rate above 1 in 100 ticks: move rooms, see 6.4 |
| `dropped_periods` | ticks that were skipped to catch up | any rise: the host is overloaded |
| `players`, `rooms` | load of the node | above 90 percent of `--rooms` times `--room-size` for 10 minutes: add a node |
| `tickets_refused` | joins with a bad, expired or foreign ticket | rate above 5 percent of the joins: see 6.5 |
| `tickets_reused` | tickets that came twice | any rise: a replay or a client that sends twice |
| `sessions_lost`, `sessions_expired` | players that went silent | a burst: network trouble, not the node |
| `sessions_moved` | joins that moved a session to a new connection | a burst: clients reconnect, network trouble |
| `inputs_refused`, `kicks`, `joins_banned` | anti-cheat counters | a rise of `kicks` is the system working; `inputs_refused` rising with `tick_time_p99_us` far above the budget is an overloaded node whose players' inputs come late, which never kicks (section 3): move rooms |
| `nacks` | keyframe requests from clients | a burst: a lossy network, a quiet rise per room is normal |
| `rate_limited` | requests dropped by the limit of a peer | as in the lobby |
| `commands_dropped` | commands that found the `PAIR` to the simulation full, a dropped `LEAVE` is sent again | any rise: the simulation does not keep up, move rooms, see 6.4 |
| `sends_blocked` | messages to a session whose queue was full, dropped | any rise: a client that does not read its session, section 2.5 |

The load day prints the same numbers: `tick_p99` of the `measured` line is `tick_time_p99_us` of node 1.

### 6.2 Deploy a new version and drain a node

This version has no drain command. A drain is done by order, one node at a time:

1. Start the new node on spare ports, for example `netcom_arena_room --node 3 ...` with the same `--ticket-key` and
   `--keys`. Wait until `nodes` of the lobby counts it (one report period, 1 s).
2. Stop opening rooms on the old node: nothing needs to be done, the lobby fills the open rooms of every node first and
   places new rooms on the least loaded node, which is the new one while it is empty. Watch `players` of the old node
   fall as matches end.
3. When `players` of the old node is 0, run `netcom_cli control tcp://127.0.0.1:5611 stop`. The node ends after its
   response, the replay files get their `END` records and the lobby counts one dead node after 3 s with no players to
   re-place.
4. Old node with players that you can not wait for: stop it anyway. This is a planned death: the node kicks its
   players with `ROOM_CLOSED`, and a client that came through the lobby asks the lobby at once for a new room. The
   lobby holds a seat for each of them in a new room as in 6.4 for 30 s once the node is dead, so a player asks again
   within its retry budget until it is placed; the match state is lost. A client started with `--room` and no lobby
   ends (`kicked: ROOM_CLOSED the room node stops`). Do this off peak and tell the players first.

The same order applies to a new ticket key. `netcom_arena_lobby --generate-ticket-key NEWDIR/ticket.key` writes the key
to a new file only, owner-only, and refuses a file that exists, so a typo never overwrites the key in use;
`tools/deploy_keys.sh NEWDIR KEYDIR --ticket-key NEWDIR/ticket.key --replace` then installs it on every host with 600
and keeps the old file as `ticket.key.previous`. The lobby and the nodes read the key at their next start. Restart the
lobby and the nodes in one window: tickets live 30 s, so a player whose ticket is refused during the window asks the
lobby again within its retry budget, and a node with the old key counts `reports_refused` at the lobby until its
restart. Never run the lobby and a node with different keys for longer than that.

### 6.3 A slow spectator

Symptom: a spectator sees its world seconds late, or the room node counts `spectator_frames` without a gap while the
viewer lags. A spectator is a conflated `SUB` of the proxy: when it reads slowly, the newest keyframe replaces the older
ones and it only gets older state, never a stalled tick, and the room node never blocks on it. The proxy `XPUB` drops
the messages of a peer above its high-water mark. So:

1. Do nothing to the room node: its `tick_time_p99_us` does not depend on spectators.
2. Check that the viewer conflates (`netcom_arena_replay --watch` does). A viewer that does not conflate gets a queue
   and shows old state; fix the viewer.
3. If many viewers slow the proxy, run a second lobby on another host with its own `--spectator-endpoint` and send
   the viewers there; `spectator_subscriptions` minus `spectator_unsubscriptions` of the lobby is the number of rooms
   that are watched now. The proxy sends each topic upstream once and its unsubscription when the last viewer of the
   room leaves, so a room nobody watches costs the node nothing.
4. The feed is `SPECTATOR_DELAY_TICKS` (60 ticks, 3 s) old by design; that is not lag.

### 6.4 A dead room node

Symptom: `dead_nodes` rose, the lobby logs `re-placed N players of room R on node M (match state lost)` for every room,
players see their match restart in a new room.

1. Confirm with `grep re-placed lobby.log`: the players of the lines add up to the players that the node had. The load
   day checks this as the invariant `players re-placed`.
2. The reservations (`reservations` counter) hold a seat for 30 s per player. A player that comes back through the lobby
   with its name gets the seat; a player that does not frees it after 30 s. When no living node has a free room, the
   lobby logs `found no node with space for the N players of room R` and counts `unplaced_players`: add a node (6.2
   step 1) at once; those players get `NO_NODE` until it reports.
3. Find the cause on the node host: its log (`journalctl` or the file of your service manager), an out of memory kill,
   the disk (6.6). A node that comes back with the same node number is a new node to the lobby and gets rooms again; the
   old players do not move back.
4. A host that is slow and not dead (p99 above the budget, `dropped_periods` rising): stop the node as in 6.2 step 4
   rather than letting every room stutter.

### 6.5 Failing tickets

Symptom: `tickets_refused` of a room node or `reports_refused` of the lobby rises, players get stuck in the join retries
and give up with a retry report.

| Cause | How to see it | Fix |
|---|---|---|
| node and lobby have different ticket keys | `reports_refused` of the lobby rises right after a deploy and `nodes` is lower than expected | install the same key file on both, restart the node |
| clocks differ by more than the 30 s lifetime | refused tickets with the right key, `chronyc tracking` shows the offset | fix the time service, the node expires tickets by its own clock |
| the player asks a node that is not its ticket node | refused only on one node or one room | none, the ticket binds node and room, the client asks the lobby again |
| a ticket is replayed | `tickets_reused` rises | none, the node refuses the second use; look for the address in the log |
| a node report is forged | `reports_refused` of the lobby with an address that is not a node | block the address at the firewall: the ROUTER of the lobby is the only public port of the control plane |

A warning at the start of the lobby says that it accepts reports without a ticket key. A production lobby never runs
without one.

### 6.6 A full disk of the replays

Symptom: the node log has `Replay recorder closes ROOMDIR/room-R-S.replay after a failed write of a TICK_INPUTS record`,
or `records no replay, the file ... can not be created`.

1. The room goes on without its replay: the match is not affected, only the recording stops, once per file. The file
   that was cut is valid up to its last whole record and `netcom_arena_replay` replays up to the torn record.
2. Free the disk: delete old `.replay` files of finished matches (`find REPLAYDIR -name '*.replay' -mtime +7 -delete`)
   or move them to cheaper storage. Never delete the files of a room that is running.
3. New rooms record again as soon as the file can be created. A room that stopped recording does not start again, its
   next match does.
4. Prevent it: keep the replay directory on its own file system, alert at 80 percent used, and delete by age as above.

## 7. LAN spectator feed

`netcom_arena_lanfeed` and `netcom_arena_lanview` (L113) bring the rooms of a node to the screens of a venue: the
feed of a node sends to one multicast address, every room is a ZeroMQ group on it, and every screen joins the group of
its room. The feed sends each snapshot once, and no screen waits for another.
`RADIO` and `DISH` are draft sockets, so both programs exist only in the draft API build of
`tools/run_draft_api_test.sh --build-dir build-draft-api`. It is the feed of market data scaled down: a datagram feed
with sequence numbers, and a TCP service that hands out the full state after a loss (the Clone pattern of the Guide).

| Part | What it does |
|---|---|
| `LanFeed` | a `SUB` of the snapshot `PUB` of a room node (5592, node N adds N - 1) on the prefix `room.`; it keeps the newest keyframe of every room, the newest delta against that keyframe and the roster, and sends the envelope of every snapshot by `RADIO` to the group of its topic on `udp://127.0.0.1;239.192.20.2:5542` |
| Recovery | a `ROUTER` of the feed on `tcp://127.0.0.1:5542`, the same port number over TCP; a request is the room topic, the answer is the topic and the kept keyframe, delta and roster, the topic alone for a room without state; a request above 64 bytes ends the connection in libzmq (`ZMQ_MAXMSGSIZE`) |
| `LanViewer` | a `DISH` that joins the room topic, such as `room.1.`, and binds the feed endpoint; it applies keyframes and the deltas against them with `SnapshotBuilder::applyEntityChanges`, and prints one screen line a second: tick, pickups, gaps, recoveries and the scores of the roster |
| Gaps | the envelope sequence of the room topic counts every message of the topic, keyframes, deltas and rosters alike, so the `SequenceTracker` of the viewer finds a lost datagram of any kind; a tick number would miss a lost roster |
| Recovery of a viewer | at the start, after a gap, after a restart of the room and after a delta whose keyframe the viewer does not hold; a restarted room counts from 1 again, and when that datagram is lost the later sent time of a lower sequence shows the restart; once more after 500 ms of silence of the feed (`FEED_SILENCE_MSEC`), which catches a lost last datagram; a request without an answer is asked again after 1 s (`RECOVERY_TIMEOUT_MSEC`) |

The viewer does not ask the spectator `XPUB` of the room node for the state. Its keyframes are `SPECTATOR_DELAY_TICKS`
old (section 2.9), so a delta of the live feed never applies to them; the feed itself holds the live keyframe that its
own deltas need. A datagram carries one envelope of at most the 1472 bytes of `DATAGRAM_PAYLOAD_SIZE`; its group and the
length byte of the group come on top (`ArenaMessages::getDatagramSizeAllowed`). The feed counts a larger keyframe in
`oversize` and does not send it, and the viewers find the hole by its sequence and recover the state over TCP, where no
datagram limit applies.

udp has no handshake, no CURVE and no ZAP: every host of the LAN can join the group and send to it. One datagram whose
first byte is 128 to 255 aborts every viewer of the group in libzmq 4.3.5 on x86-64 (docs/MULTICAST.md, section 6), so
the feed belongs on a network of trusted hosts, and a screen runs its viewer under a supervisor that starts it again.
The feed carries the room topic only, which is public state (section 1.1); the view of a player stays on its session
and the spectator topics stay on the delayed `XPUB`. The recovery `ROUTER` belongs on the venue network only, as the
snapshot `PUB` of the node does. `--hops 1` (the default, `Settings::MULTICAST_HOPS`) keeps the datagrams on the local
network.

`netcom_cli control tcp://127.0.0.1:5650 statistics` reads the feed: `received`, `sent`, `oversize`, `dropped` (a send
that the `RADIO` refused), `malformed`, `recoveries`, `unknown_rooms`, `refused_requests`, `rooms` and `newest_tick`.
Its control port does not move with `--node`, a second feed on one host needs `--control`. A viewer has no control
endpoint unless `--control` is given; it reads `received`, `malformed`, `gaps`, `missing`, `stale`, `requests`,
`recoveries` and `shown_tick`. `tests/e2e/arena_lanfeed_test.sh` runs a room node without a lobby, bots, the feed and
viewers of room 1, the last one late; it stops the room node at the end, so every viewer recovers once after the
silence, and checks the invariant lines `snapshots_sent`, `received`, `gaps`, `recoveries` and `newest_tick`. With
`--loss PERCENT` it runs again inside the multicast lab, whose netem drops that share of the packets of `lo`.

Measured on the host of section 5.1 with the draft API build (g++ 9.4 Debug), 3 bots in room 1. Under loss the counts
differ from run to run (a second run of the same line: 636 sent, 54 gaps of the early viewers), the invariant lines do
not:

| Run | Result |
|---|---|
| `arena_lanfeed_test.sh build-draft-api` (12 s, no loss) | 252 snapshots sent; viewers 1 and 2 received 252, the late one 126; 0 gaps; 2 recoveries each (the start and the silence); every viewer showed tick 240, the newest tick of the feed |
| `arena_lanfeed_test.sh build-draft-api --viewers 3 --loss 10 --seconds 30 --seed 1` | 628 snapshots sent; viewers 1 and 2 received 543, found 74 gaps with 85 missing and recovered 74 times; the late viewer received 270 with 40 gaps, 45 missing and 37 recoveries; every viewer showed tick 596, the newest tick of the feed |
