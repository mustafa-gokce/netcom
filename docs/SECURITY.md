# Security

This document describes what the security of netcom protects, how the keys are handled and how the ZAP handler decides
who may connect. It is the source of the lectures L052 to L054, L064, L065, L080, L092, L105 and L108. Sections 7 to 10
are the chapters of the four case studies, section 11 is the key rotation schedule of all of them.

## 1. Threat model

ZeroMQ 4.3.5 secures a connection between two sockets. It does not secure a system. The table lists the threats of a
message system, the layer of netcom that stops each one and what stays open.

| Threat | Stopped by | What stays open |
|---|---|---|
| Eavesdropping on the network | CURVE: every message after the handshake is encrypted with ephemeral keys, so a later theft of a key does not decrypt old traffic (forward secrecy) | Endpoints, the number of messages and their sizes stay visible. NULL and PLAIN send everything in clear text |
| Tampering with a message | CURVE: every message carries an authentication tag and a nonce that counts up | Everything on a NULL connection |
| Replay of a recorded message | CURVE: a repeated or reordered nonce closes the connection, and a recorded connection can not be played again because its keys were ephemeral | CURVE does not stop a client that sends the same request again on a new connection. The envelope carries a request id and the sent time, so the application can refuse a request id that it saw and a sent time outside its window; the ledger server of lecture L064 does so |
| Impersonation of the server | CURVE with server key pinning: the client knows the public key of its server in advance | A client that does not pin the key talks to whoever answers |
| Impersonation of a client | ZAP: the `ZapHandler` checks the public key of every client against an allow list | A stolen secret key is an allowed client until the key is revoked |
| Unknown peer | ZAP: a domain, an address or a key that the policy does not list is denied | Without a running handler libzmq 4.3.5 lets every CURVE client that knows the server key in, see section 5 |
| Denial of service | `maxmsgsize` (the maximum message size of the build), the maximum frame count, the handshake timeout, the heartbeat timeouts, the high water marks, the maximum socket count, the MessagePack limits of the decoder, the per-peer `RateLimiter` of the `RouterServer` | A client that is allowed may still send as many valid messages as its rate allows. A REP socket that receives a request above the maximum frame count answers it with an error, so that it does not stall |
| Key theft | Key files outside the repository, the permissions of the deploy scripts, no secret in a log, a constant or a test | Anybody who reads the secret key file is that client or that server |
| Metadata exposure | Nothing in ZeroMQ: addresses, ports, timing and sizes are visible to the network | A VPN hides the inner addresses and ports; timing and sizes stay visible. TLS is not part of stable ZeroMQ 4.3.5 |
| A subscription is not an authorisation | Nothing in ZeroMQ. ZAP decides who connects, never what a connected peer subscribes to. A proxy that must restrict the topics reads the subscription messages itself and checks the prefixes against the User-Id of the peer | A PUB socket sends to every peer whose subscription matches. Any allowed peer may subscribe to the empty prefix and receive everything |
| Remote code execution through input | Decoders with limits and no evaluation of received text. `eval()` of remote input is remote code execution | An application that runs a received command string |

### Mechanisms

| Mechanism | Credentials | Confidentiality | Use |
|---|---|---|---|
| NULL | none | none | an inproc link, a loopback link in a test, a link behind a VPN |
| PLAIN | user name and password in clear text | none | only on a link that another layer secures; the same ZAP handler serves it |
| CURVE | Curve25519 key pairs | yes, with forward secrecy | every link that leaves one computer |
| GSSAPI | Kerberos | optional | not used by netcom; the `ZapHandler` answers 500 to its requests |

CURVE does not authorise. A key that completes the handshake is a key that was able to start the handshake, and nothing
more until the ZAP handler has decided.

## 2. CURVE key handling

- A key pair is two keys of 32 bytes. libzmq writes them as texts of 40 characters in the Z85 encoding.
  `CurveKeys::generate()` creates a pair, `CurveKeys::getPublicKey()` derives the public key from a secret key, and
  `CurveKeys::getZ85Text()` and `getZ85Bytes()` convert. Every call of the C API is checked for `-1` and for a null
  pointer, because cppzmq has no key helpers.
- The server holds its own pair. The client holds its own pair and the public key of the server, which pins the server.
  A client that pins a wrong key or a swapped key, its own public key in the place of the key of the server, fails its
  handshake, and the server reports `HANDSHAKE_FAILED_PROTOCOL` on its monitor. A key with a trailing newline has 41
  characters and does not get that far: `CurveKeys::getKeyStatusType()` says `WRONG_SIZE` and the socket does not open,
  it reports `OPTION_FAILED`. `KeyStore` drops the line end when it reads its own files.
- A key file has two lines at most: `<name>.key` holds the public key and `<name>.key_secret` holds both keys.
  `KeyStore` takes its directory at run time. A name may hold only letters, digits, minus and underscore, and no name of
  a Windows device, so no file outside the directory is touched. `loadKeyPair()` checks that the secret key gives the
  public key.
- A secret key is never printed, never logged and never a constant of a program or of a test. The tests generate their
  keys at run time. A program that must show a key shows the public key only.
- The library holds no platform code (rule R-259): no file under `security/` uses a platform macro or a call of one
  operating system. So `KeyStore` creates its files with the default permissions, on Linux those the umask gives, and
  it replaces a file of the same name. The permissions of a secret file are set by the deploy scripts of lecture L108, for example
  `chmod 600` on Linux and an access list for the user on Windows. A key directory must be readable by the service user
  only. A secret file must never be in a repository, in an image of a container or in a backup that other people read.
- Options beyond a file are an environment variable, a secret that the platform mounts and the key store of the
  operating system. An environment variable is often visible to other processes of the same user, to its children and
  to crash dumps. A mounted secret is a file and has the same permission question. The key store of the operating system
  is the best place and needs platform code, which belongs to the program and not to the library.
- A key is rotated by an overlap window: the server accepts the old and the new public key of a device for a time, the
  device switches, then the old key is removed from the policy and the policy is reloaded.

## 3. Hardening limits

Each limit stops one attack. The values come from `core/include/Settings.h` and from the build values of the
`CMakeLists.txt`.

| Limit | Attack |
|---|---|
| `ZMQ_MAXMSGSIZE`, the maximum message size of the build | a peer that announces a huge frame |
| The maximum frame count of the build | a peer that sends a message of thousands of empty frames |
| The handshake timeout | a peer that opens a connection and never finishes the handshake |
| The heartbeat period and timeout | a peer that vanishes and holds its resources |
| The high water marks | a slow or malicious peer that makes the sender queue without bound |
| The maximum socket count | a program that opens sockets without bound |
| The per-peer `RateLimiter` of the `RouterServer` | an allowed peer that sends valid requests as fast as it can |
| The MessagePack limits of the decoder | a small message that claims a huge array, map or string, or a deep nesting |
| Authentication before decoding | an unknown peer that makes the program decode its bytes |

## 4. The ZAP handler

`ZapHandler` is a worker with a thread of its own. It opens a REP socket in that thread and binds it to
`inproc://zeromq.zap.01` in the shared context. libzmq sends one request for every handshake of a socket that has a
security mechanism, and the handler answers it. The frames of a request, as RFC 27 gives them, are the version `1.0`, a
request id, the domain, the address of the peer, the identity, the mechanism and the credentials. The reply holds the
version, the request id, a status code, a status text, the user id and the metadata.

| Status | Meaning |
|---|---|
| 200 | the peer may connect, the user id becomes the `User-Id` property of every message of that connection |
| 400 | the peer is denied, the monitor reports `HANDSHAKE_FAILED_AUTH` with the code as its value |
| 500 | the handler could not decide, for example for a malformed request or a mechanism that it does not serve |

## 5. The ZAP policy

- The ZapHandler must start before any secured bind. Without a handler on the ZAP endpoint libzmq 4.3.5 does not fail:
  it lets every CURVE client that knows the server key in. `ZapHandler::start()` returns when its socket is bound, and
  only then may a secured socket bind. `tests/test_Pitfalls.cpp` shows a stranger that gets in before the handler runs
  and is refused after it started.
- One handler serves the whole context. A second handler fails to bind and `start()` reports it.
- `AccessPolicy` is a pure decision table, tested without a socket. It works per ZAP domain. A domain that it does not
  know is denied, and a domain without a rule is denied. The policy checks the domain itself because the option
  `ZMQ_ZAP_ENFORCE_DOMAIN` is a draft option in libzmq 4.3.5. A CURVE server that has no domain set asks the handler with
  an empty domain, which the policy denies like every domain it was not given.
- A denied address list wins over every allow rule. An allowed address list, when a domain has one, restricts the peers
  to those addresses. This replaces the deprecated `tcp_accept_filter`.
- A CURVE rule allows a public key under a name. The name is the user id and reaches the receiver as the `User-Id`
  message property. Where a ZAP handler runs, a receiver that needs to know the sender checks that it is not empty.
- A PLAIN rule holds the hash of the password of a user, never the password. `AccessPolicy` checks a password with
  `Crypto::getPasswordValid()`, which is `crypto_pwhash_str_verify()` of libsodium: it hashes the password again with
  the salt and the cost of the stored hash and compares in constant time. `Crypto::getEqual()` is the constant-time
  comparison of bytes, which the ledger uses for request fingerprints and audit hashes. The hash costs time on purpose,
  and it runs in the thread of the handler, so a burst of PLAIN handshakes waits in line there. Passwords are never
  constants of a program or of a test; the examples and the tests generate them at run time.
- Every denial is logged once by the handler thread with the mechanism, the domain, the address, the status and, for
  CURVE, the public key of the client or, for PLAIN, the user name. The password is never logged. A counter of the denials
  and a counter of the allowed requests are atomic, so any thread may read them.
- The policy is replaced while the handler runs: `reloadAccessPolicy()` assigns the new table under a lock, and the next
  request is decided by the new one. A connection that was open before the reload stays open, because ZAP decides at the
  handshake. A program that must end the connections of a revoked key closes them itself.
- The handler never holds its lock across a socket call. It decides under the lock, leaves the lock and then sends the
  reply.
- A REP socket must always answer, or its next receive stalls. A malformed request, a wrong version, a wrong number of
  frames, a key that is not 32 bytes or a mechanism that the handler does not serve gets the answer 500 with the request
  id that the handler read, and the handler counts it as malformed. A request of more frames than the maximum frame
  count of the build is dropped by the socket and answered with 500, without a request id, if the reply of six frames
  fits. A request of NULL has six frames, of CURVE seven and of PLAIN eight. The small-limit build of the tests has a
  frame count of 4, so it can not send this reply either, and the handler warns about it when it starts.
- A subscription is not an authorisation. ZAP knows the peer at the handshake and is never asked about the topics. The
  fleet proxy of lecture L092 reads each subscription message on its XPUB side, checks the prefix against the allowed
  prefixes of the User-Id and neither applies nor forwards a refused subscription. The XPUB of libzmq 4.3.5 passes
  a subscription up with the User-Id of its peer, but by default it applies it first and passes up no repeated one,
  so the proxy sets `ZMQ_XPUB_MANUAL`. One XPUB port per consumer class with its own ZAP domain is the alternative.

## 6. Checklist

1. Generate a key pair for every server and every client. Keep the secret files outside the repository.
2. Set the permissions of every secret file in the deploy script.
3. Give every client the public key of its server.
4. Start the `ZapHandler` before the first secured bind and check that `start()` succeeded.
5. Give every secured socket a ZAP domain, and give every domain its rules.
6. Restrict the topics in the application, never through a subscription.
7. Read the denial log after every deployment.
8. Reload the policy to revoke a key, and close the connections of the revoked key.

## 7. ledger, the banking ledger

The threat model of the banking ledger is section 3 of `docs/LEDGER.md`; this chapter lists the keys and the rules.

- Key directory (`--keys`, default `build/keys`): `server.key` and `server.key_secret` of the shards, `clearing.*` of
  the clearing service, `auditor.*` of the audit follower, one public key per client, the allow-list `ledger.access`
  and the session key `session.secret`. `netcom_ledger_admin keygen` writes a key pair and, when it is missing, the
  session key, with the permissions of the secret key files; it never overwrites a file.
- The allow-list has one line per peer, `<role> <name>`, with the roles `client`, `auditor` and `clearing`, and
  `NAME.key` holds the public key of the name. `add-client-key` checks the key before it adds the line, `revoke`
  removes it; the file is written to a temporary file and renamed. The servers read it at the start, so a revoked key
  is refused from the next start on.
- The shard servers and the clearing service serve the ZAP domain `ledger` to every role; the audit feed is the domain
  `ledger-audit` and admits auditors only. A secured program starts its ZapHandler before its first bind, one per
  context. The ZAP user id is the name of the key and is the idempotency scope of every request.
- Users and passwords: `add-user` stores the `crypto_pwhash` hash of a password read from a file or the standard input,
  never from the command line. A login of an unknown user verifies a dummy hash, so the time of the answer does not
  tell which users exist. After five failed logins within ten minutes the user is locked for fifteen minutes; the lock
  is checked before the hash, so a locked user costs no hash time.
- A session token is a `TokenAuthority` token for the audience `ledger`, signed with the session key, valid for fifteen
  minutes and bound to the ZAP user id of the connection that logged in: the same token from another key is
  NOT_AUTHENTICATED. Tokens and passwords are never logged and never part of an audit entry or a stored response.
- Roles: a client acts on the accounts that its user owns; the clearing service sends holds, credits, settlements and
  reversals and may name the owner in a hold; an auditor asks for audit ranges. Any other combination is
  NOT_AUTHORISED and counted.
- `--insecure` turns CURVE, ZAP and the sessions off for the lab; the scope is then `insecure` for every peer, the
  accounts have no owner and every peer may send every request. Every program names the lab mode on the standard
  error when it starts, `netcom_ledger_server` in its `Starting the LedgerServer` line, because the `Started` line ends
  with the endpoint for the scripts. It is never a default and never used by the CI fault scripts.
- Order of the checks of a write: the envelope and the body decode (else MALFORMED_PAYLOAD, counted), the sent time
  lies in the replay window, the role of the key allows the request type, then in one transaction the idempotency
  check, the session, the shard of the accounts, the owner and the book. A retry of a stored request therefore gets its
  stored answer even after its session expired, and a refusal of the role, the session, the shard or the owner is
  never stored, so the retry after a new login works. Only the refusals of the book are final and stored.
- Replay window: a request whose sent time lies more than two minutes before or after the wall clock of the server is
  STALE_REQUEST, never stored and counted as `stale`. It bounds how long the idempotency records must stay against a
  replay; the records stay 24 hours. The window is computed without an overflow for any sent time a peer can send.
  Clients and servers need clocks that agree within the window (NTP); a server clock that jumps by more than the
  window refuses every request until the clocks agree again, which is loud and not silent. The lockout uses the steady
  clock, so a clock jump neither ends nor stretches a lock; a session token carries its expiry as wall time, so a jump
  forward ends the sessions early and the users log in again.
- WRONG_SHARD: a shard answers a request for an account that the ring of `--shards` places on another shard with
  WRONG_SHARD and stores nothing. A given `--shards` must be above `--shard`, the server refuses a shard outside the
  ring with exit code 64; every shard and client of a service needs the same `--shards`.
- STORAGE_FULL: when SQLite reports a full disk or the page limit, the transaction rolls back and the worker turns
  read-only. Writes are refused with STORAGE_FULL at once without touching SQLite, reads go on, the `storage_full`
  statistic is 1, and `maintain()` probes every five seconds whether a write fits again. BUSY, STORAGE_FULL and
  STORAGE_FAILED are transient: they are never stored, so the same request key works after the cause is gone.
- Hardening: the request socket and the audit feed have the socket limits of section 3: the maximum message size
  drops the connection of a peer that sends a larger frame, and the handshake timeout and the heartbeats drop a silent
  peer. The request socket also has the per-peer `RateLimiter` and the pending limit of a peer, whose excess requests
  are answered BUSY. The ledger does not change these values; they come from `core/include/Settings.h` and the build
  values. A peer that ZAP
  denies, or that does not speak CURVE at all, never gets past the handshake, so no byte of it reaches the decoder:
  the first is counted as `zap_denied`, the second fails at the mechanism before ZAP is asked and is visible only as a
  failed handshake in a monitor of the peer.
- Lockout and denial of service: anybody who knows a user name and holds an allowed key can lock that user for fifteen
  minutes with five wrong passwords. This is the price of a lockout against guessing; the lock is bound to the user,
  not to the key, so a stolen key can not guess around it. The failure table is bounded (10000 users, oldest unlocked
  entry evicted first), so many user names can not grow the memory of a server. Parallel logins do not widen the
  budget: the lockout is checked again under the lock after the hash, so a login that started before the lockout and
  ends after it gets ACCOUNT_LOCKED for the right password too, and at most five answers per lockout tell a guess apart.
- Logins cost time: the hash of a login runs outside any transaction but on a worker thread, so a flood of logins from
  allowed keys occupies the workers. The per-peer `RateLimiter` bounds a single key; more workers (`--workers`, up to
  sixteen) or fewer allowed keys bound the rest.

## 8. jobq, the job broker

The job broker of `apps/jobq` (`docs/JOBQ.md`, lecture L080) secures its sockets with one key pair per role and one ZAP
domain per socket. `netcom_jobq_broker --keys DIR` turns CURVE on for every socket of the broker; the other programs
take `--keys DIR/NAME`, which loads their own pair `NAME` and the public key `DIR/broker.key`.

| Socket | Port | ZAP domain | Roles that the policy lets in |
|--------|-----:|------------|-------------------------------|
| client `ROUTER` | 5520 | `jobq-clients` | `client`, `operator` |
| worker `ROUTER` | 5521 | `jobq-workers` | `worker` |
| statistics `PUB` | 5522 | `jobq-monitors` | `monitor`, `operator` |
| peer state `PUB` | 5523 | `jobq-peers` | the other broker, whose key is `broker` as well |

The key directory of a broker holds `broker.key`, `broker.key_secret`, the public key `<name>.key` of every peer and the
policy file `jobq-policy.txt`. Every line of the policy names a key, its role and, for clients, workers and operators,
the services that it may use, comma-separated, `*` for every service; a monitor takes none; `#` starts a comment:

```
# name         role      services
client-a       client    checksum,burn
worker-echo    worker    echo
worker-all     worker    *
monitor        monitor
ops            operator  *
```

A line that the broker does not understand, a role it does not know, a service name of the `mmi.` namespace, a key name
twice, two names with one public key, a name without its `.key` file, an empty policy or a directory without
`broker.key` makes the broker refuse to start, so a typo never opens the broker wider than intended. The whole file is
read before any of it counts, so a reload that fails keeps the policy that was loaded.

- A worker registers for one service. The broker checks the service of `READY` against the services of the ZAP user id
  of the worker and refuses with `DISCONNECT NOT_AUTHORISED`; the key set `worker-echo` of the demo may only serve
  `echo`. A worker name that a worker of another key holds is refused the same way; a new connection of the same key
  takes the name over, which is how a restarted worker comes back, and the jobs of the old connection run again.
- A client may submit to the services of its key. `mmi.service` is open to every client, `mmi.deadletters` only to an
  operator, because the listing names the clients of other keys.
- The identity of a client is the client name of its `SUBMIT` and `HEARTBEAT`, as `JobClient` sends it: printable
  ASCII that does not start with `#`. A client that sends no name is named by its routing id: the text of a routing id
  of printable ASCII, or `#` and two hex digits per byte for any other one, such as the binary routing id that ZeroMQ
  generates. Every other message of a connection speaks for the client that the latest named message of the connection
  named. The identity names the client in the job table, the journal, the dead letters and the logs, and must fit the
  32 bytes of a peer name; a longer one, and a claimed name that is not its own identity, is dropped and counted as
  malformed.
- A result goes only to the client identity that submitted the job, over the latest connection of that identity. The
  broker binds an identity to the ZAP user id of its first message and drops a message that claims the identity with
  another user id (counted as rejected), so a client takes its own name to its new connection after a reconnect but
  never the name of another key, and the connection of the owner keeps its results. A result that can not be sent
  stays with its job in the table and goes to the owner at the next message of the owner (`docs/PROTOCOL.md` section
  11.1). The broker keeps the routing ids of libzmq and never sets `ROUTER_HANDOVER`, which has the handover fault of
  libzmq 4.3.5 ([ARENA.md](ARENA.md) section 2.5).
- A payload above `MaximumPayloadSize` does not decode and is answered with an error; the quota check names the same
  limit as a second line of defence.
- Quotas count per user id, so every connection of a key shares them: a token bucket of `CLIENT_BURST_COUNT`
  submissions refilled every `CLIENT_REFILL_PERIOD_MSEC`, and at most `MAXIMUM_CLIENT_QUEUED_JOB_COUNT` unfinished jobs.
  A refusal is `REJECTED` with the limit, so a well-behaved client backs off. The quotas of idle clients are forgotten,
  and the broker keeps at most 65,536 clients and 65,536 quotas, so their number stays bounded.
- The tap of `--tap` is a `Proxy` without CURVE, so the broker refuses `--tap` together with `--keys` (exit code 64).
- Without `--keys` every peer is allowed and only the quotas and the limits apply: a broker without keys belongs on
  a trusted network, and a quota keyed by the client identity does not stop a client that changes its name.
- Revoking a key: remove its line and its `.key` file and restart the broker. ZAP decides at the handshake, so only a
  restart ends the open connections of the revoked key.

## 9. fleetscope, the telemetry fan-out

The fleet of lecture L092 runs every device under its own CURVE key. `FleetSecurity` turns one allow-list file into the
`AccessPolicy` of the `ZapHandler` and the `TopicAccessTable` of the proxy, and `netcom_fleet_admin` enrols, rotates
and revokes the keys. The grammar of the file is in `docs/FLEETSCOPE.md` section 9.

| Line | ZAP domains of its key | Topics |
|---|---|---|
| `device NAME KEY` | `fleet-devices`, `fleet-live`, `fleet-rollout` | publishes its own prefix `siteN.devNNNN.` only, subscribes to `rollout.siteN` of its site only |
| `gateway NAME KEY PREFIX...` | `fleet-devices` | publishes its prefixes |
| `consumer NAME dashboard\|analytics KEY [PREFIX...]` | `fleet-live` | subscribes to its prefixes, `""` is every topic |
| `consumer NAME alerter KEY [PREFIX...]` | `fleet-alerter` | its prefixes are stored but not enforced on the alerter socket |
| `consumer NAME recorder KEY` | `fleet-recorder` | pulls the durable batches |

- The name of a line is the ZAP User-Id of its key. A device name is the key name with `.` in the place of `_`, so
  `site1.dev0042` holds the key files `site1_dev0042.key` and `site1_dev0042.key_secret`.
- One key belongs to one line, one name to one kind and class. A key on two lines, a key that is not valid Z85, an
  unknown class or a device name of the wrong form refuses the whole file, and the last good configuration stays. A file
  above `MAXIMUM_ALLOW_LIST_SIZE` is refused before it is parsed. A refused text is reported once, and again only when
  the file changes.
- `netcom_fleet_admin enrol DEVICE` needs the public key of the proxy, `netcom_cli keygen --name fleet-proxy` in the
  key directory. It writes the key pair of the device first and the allow-list line after it, so the file never names
  a key whose files are missing. The printed record holds the device, the key name, the public keys of the device and
  of the proxy, the proxy endpoint and the time; the secret file goes to the device by the deploy path, never in the
  record or a log.
- A rotation enrols the device again. Its second line keeps the old key valid until `revoke DEVICE --public-key OLD`
  removes it. `revoke DEVICE` removes every line of the device and keeps the other lines byte for byte.
- Every rewrite of the file writes `FILE.tmp` and renames it over the file with `std::rename`, so a reader sees the old
  or the new text and never a half. Windows does not rename over an existing file, so there the old file is removed
  first; a crash between the two steps leaves the whole new text in `FILE.tmp`.
- The proxy and the admin check the file every `ALLOW_LIST_RELOAD_PERIOD_MSEC` and hand a changed policy to
  `reloadAccessPolicy()`. A revoked key fails its next handshake, `tests/test_FleetSecurity.cpp` proves it with real
  CURVE sockets. Its open connection to the proxy loses its topics with the next table. Its open connection to the
  rollout ROUTER stays until it closes: the image is not secret, and the User-Id check below still binds it to its own
  device.
- The rollout server compares the User-Id of every status and chunk request with the device that the request names. A
  device can not fetch, report or fail for another one; such a request is refused with `MALFORMED_PAYLOAD`, logged and
  counted as stale.
- The key pair `fleet-proxy` is the server key of the proxy and of the secured rollout ROUTER, and the client key with
  which the legacy gateway and the rollout announcements publish into the ingest XSUB. A secured fleet gives it a line
  such as `gateway fleet-proxy KEY rollout. site9.`, with the prefixes of its legacy sites.
- The legacy gateway speaks plain TCP and has no mechanism of its own. Its STREAM endpoint belongs on a private
  interface or behind a VPN. Its limits are its defence: one device per connection, a frame rate, an idle timeout, a
  frame and buffer size and a connection count, see `docs/FLEETSCOPE.md` section 5. Its samples carry `CLOCK_UNSYNCED`
  and the gateway line limits the topics that it may publish.

## 10. arena, the multiplayer game server

The arena is a real-time system: players on the Internet send inputs to a room node, the room publishes what everybody
may see and answers each player with what that player may see. [ARENA.md](ARENA.md) section 3 lists the cheats; this
chapter holds the parts that belong to keys, tickets and sessions.

- **Tickets.** With a ticket key the lobby answers a match with a ticket, a token of `security/TokenAuthority`: subject
  the player name, audience `arena.node.<node>.room.<room>`, binding the bytes of the name, lifetime
  `TICKET_LIFETIME_MSEC` (30 s). A room node checks the HMAC, the audience of its own node and room, the name, the
  expiry, and takes the nonce once: a second use is `TICKET_REUSED`, an old one `TICKET_EXPIRED`, a forged or foreign
  one `TICKET_INVALID`, a missing one `TICKET_REQUIRED`. The node keeps at most `maximumUsedTicketCount` nonces of its
  configuration (`MAXIMUM_USED_TICKET_COUNT` by default) and drops a nonce when its ticket has expired; a full table
  answers a ticket with `NODE_FULL` until the oldest nonce expires, because a forgotten nonce would let its ticket in a
  second time (`[ArenaCheats][testTicket]`). So the table is bounded and a ticket never works twice. A ticket is not a
  secret of the player: it is useless to a thief after one use and after 30 seconds, and useless for another name, node
  or room.
- **Node tokens.** Every `NODE_REPORT` carries a token with the subject `node.<node>`, the audience `arena.lobby` and
  the bytes of the command endpoint as binding. The lobby refuses a report whose token does not verify. A host that does
  not hold the ticket key can not register a rogue node, so it can not get players sent to it, and a token of one node
  can not announce another endpoint. A lobby with a key pair is a CURVE server for its nodes too: a node whose key
  directory holds `arena_lobby.key` pins it on its report DEALER, so the reports are encrypted and go to the real
  lobby only; a node without that file reports over NULL and warns at its start. What stays open: the ticket key is
  shared by the lobby and every node, so a stolen node holds the key of all of them. Rotate it (section 11) and keep the
  nodes on their own hosts.
- **CURVE key pinning from the lobby answer.** A player knows the public key of the lobby from its configuration and
  pins it. The `MATCH_RESPONSE` carries the public key of the chosen room node (`serverKey`, 40 Z85 characters or empty
  for an open room); the player pins that key for the command ROUTER and the snapshot SUB of this room. The node
  announced the key in its authenticated report, so the chain is: configured lobby key, lobby answer, node key. A
  `serverKey` that is not Z85 text is refused when the message is read. A room node that is not in the lobby's list is
  not reachable with a pinned key at all.
- **The session id is a secret.** The 16 random bytes of the session id travel in every `JOIN_REQUEST` of the
  player, and a join with the same session id and name over another connection moves the session there. Whoever learns
  the id can join as that player and push it out of its session. The id is never published, never put in a snapshot, a
  roster or a log, and the room never sends it to anybody. Under CURVE it travels encrypted inside the join.
  The room ROUTER keeps the routing ids of libzmq and never sets `router_handover`, because of the handover fault of
  libzmq 4.3.5: with the handover, a client that stops reading its session until the queue of the node to it is full,
  connects a second time with the same routing id and then reads on the first connection again aborts the room node
  ([ARENA.md](ARENA.md) section 2.5). The counter `sends_blocked` of the node shows a session queue that filled up.
  **Under NULL it is visible to every machine on the path**: a NULL arena is for a loopback test or a trusted network
  only.
- **Bans.** A name that is kicked for cheating or flooding, and its session, is banned for `BAN_PERIOD_MSEC` (10 min).
  The table holds at most `MAXIMUM_BAN_COUNT` entries, so an attacker that makes thousands of names can not grow the
  node. A banned join gets `BANNED` before a seat is looked at. A ban is not a replacement for revoking a key.
- **What a player may name.** Names are 1 to 16 characters of letters, digits, minus and underscore; the room answers
  anything else with `NAME_INVALID`, and readers of a roster or a node report refuse a name outside the alphabet, so a
  name is never an escape sequence on the terminal of another player.
- **A subscription is not an authorisation.** ZAP admits a connection and is never asked about topics. The public room
  topic `room.<id>.` and the delayed spectator topic `spectate.<id>.` carry public state only, what every player of the
  room may see, so a subscriber of any prefix, the empty one included, learns nothing a player does not know. Private
  data, the view of one player and its acknowledged input, travels on the player's session on the command ROUTER and
  never on a PUB socket. The spectator feed is `SPECTATOR_DELAY_TICKS` old, so it is no wallhack.
- **Limits.** The `RateLimiter` per session, the input window (`MAXIMUM_INPUT_LEAD_TICKS`, `MAXIMUM_INPUT_LAG_TICKS`),
  the kick after `KICK_REJECTED_INPUT_COUNT` refused inputs (late inputs refused but not counted towards it, ARENA.md 3),
  `MAXIMUM_SESSION_COUNT` and the limits of section 3 bound
  what one host can cost a node. Every arena message is checked by its reader (PROTOCOL.md 13.5) before a field is used.

## 11. Key rotation schedule

A secret that is never rotated is a secret that is eventually known. The intervals are a default for an operator who has
no better reason; a suspicion of a leak rotates at once. The methods are the overlap windows of the lectures L064, L092
and L108: the new key is accepted before the old one is removed, nothing restarts all peers at the same moment, and the
old secret stays as `NAME.key_secret.previous` (`tools/deploy_keys.sh --replace`) until the rotation is over. A secret
that every peer shares, the session key of the ledger and the ticket key of the arena, has no overlap: its row says what
stops working during the change and for how long.

| System | Key | Held by | Interval | How |
|--------|-----|---------|----------|-----|
| ledger | server pair (`server`) | the shards | 12 months | `keygen --name server-next`, a second server with `--key-name server-next` on another endpoint, the clients move one by one, the old server stops (LEDGER.md section 6) |
| ledger | client pairs (one name per client, `clearing`, `auditor`) | one per program | 12 months, at once when a host is lost | `add-client-key` for the new name, the client moves to it, `revoke` the old name, the shards restart one at a time because the allow-list is read at the start |
| ledger | session key (`session.secret`) | the shards | 12 months, at once on a leak | `keygen --directory NEWDIR --name rotation` writes a new `session.secret` (keygen never overwrites one), delete the throwaway pair `rotation.key*` of NEWDIR, stop the shards, `tools/deploy_keys.sh NEWDIR KEYS --ticket-key NEWDIR/session.secret --replace` (the option installs any one secret file with 600), start them; the session tokens that it signed die with it (they live 15 minutes anyway) and the users log in again |
| jobq | peer pairs (the names of `jobq-policy.txt`) | one per client, worker, monitor and operator | 12 months, at once when a host is lost | add the line and the `.key` file of the new name and restart the broker, which reads the policy only at its start (a pair: the passive broker first, JOBQ.md 8.9); the peer moves to the new name; remove the old line and file and restart again. ZAP decides at the handshake, so a connection of the old key lives until it reconnects |
| jobq | broker pair (`broker`) | both brokers | 12 months | no overlap: the name `broker` is fixed, and both brokers of a pair and every peer hold its public key. In one window `netcom_cli keygen --name broker` into a new directory, install the pair on both brokers and `broker.key` on every peer with `--replace`, restart both brokers with their journals (JOBQ.md 8.2), then the peers; a peer that still holds the old public key fails its handshake and a worker gives up with its retry report |
| fleet | device pairs (`site1_dev0042`) | one per device | 12 months, at once on theft | `netcom_fleet_admin enrol DEVICE` adds a second line, the device moves to the new key, `revoke DEVICE --public-key KEY` ends the overlap; the proxy reads the changed allow-list by itself (FLEETSCOPE.md section 9) |
| fleet | gateway and consumer pairs | gateways, dashboards, alerter, recorder | 6 months | the same overlap of two allow-list lines, one consumer class at a time |
| fleet | proxy pair (`fleet-proxy`) | the proxy nodes | 12 months | a proxy node (`--node N`) with the new pair, devices and consumers move to it by configuration, the old node stops |
| arena | lobby pair (`arena_lobby`) | lobby | 12 months | a second lobby with the new pair and its own room nodes; players move to it by configuration, the old lobby stops when its last room has ended |
| arena | room pair (`arena_room`) | room node | 6 months | restart a drained node with the new pair; its report carries the new public key and the lobby hands that key to the players |
| arena | ticket key | lobby and every node | 90 days, at once when a node host is lost | `netcom_arena_lobby --generate-ticket-key FILE`, installed with `--replace`; the programs read it at their start, so restart the lobby, then drain and restart the nodes one at a time. While a node holds the old key the lobby refuses its reports and places nobody there; a ticket of the old key is dead after 30 seconds |

Rules for all of them: install secrets with `tools/deploy_keys.sh` or `tools/deploy_keys.ps1` (directory 700, secret
files 600, public files 644; a secret in the source readable by others is refused because it may already have leaked);
keep `.previous` files for the length of the overlap and delete them after it; never print a key; record the rotation
in the operator's log with the date and the public key, never the secret.
