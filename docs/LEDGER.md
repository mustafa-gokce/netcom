# Ledger

The banking ledger service of case study 1 (`apps/ledger`, lectures L058 to L070, release v1.1.0): accounts in
several currencies, deposits, withdrawals and transfers that are applied exactly once, an audit trail that a second
party can verify, and a shard layout that grows without moving money by hand. It runs as six programs on one host
or several; SQLite keeps the data of each shard.

## 1. Requirements

1. Money is exact. Amounts are signed 64-bit counts of minor units (cents) with an ISO 4217 currency code; nothing on
   the path of money is a floating point number. Every arithmetic step reports an overflow instead of wrapping.
2. Every change is double entry. An entry is a set of postings in one currency that sum to zero; the money of a shard
   is conserved, and money enters and leaves only through the external account of its currency.
3. A request is applied at most once, and a retry tells the client whether it was. Every mutating request carries a
   16-byte request key; the server stores the response of the request in the same transaction as its entry and
   answers a retry from it.
4. A customer account never goes below zero. Held money of an open cross-shard transfer is not available.
5. Only known peers connect, and only the owner of an account acts on it. CURVE with a ZAP allow-list admits the
   peers, a session token bound to the CURVE key of the connection names the user, roles separate clients, auditors
   and the clearing service.
6. The audit trail is complete and tamper evident. Every entry produces one record in a transactional outbox, chained
   by BLAKE2b-256 hashes; an auditor follows the feed of every shard, fills gaps from the outbox and stores only a
   verified chain.
7. A host can be lost. An online backup plus the audit store of the auditor restore every committed entry on a new
   host.
8. The service scales out by shards. Accounts are placed by a consistent-hash ring; a transfer between shards is a
   saga of the clearing service that never creates or loses money, whatever fails in between.
9. Failures are bounded and reported. Every retry has a limit with backoff and ends with a report; a full disk turns a
   shard read-only instead of corrupting it.

## 2. Invariants

| Invariant | Where it is checked |
|-----------|---------------------|
| The balances of every currency of a shard sum to zero | `AccountBook::getConserved`, `LedgerDatabase::getCurrencyTotals`, `netcom_ledger_admin check` |
| The clearing accounts of all shards sum to zero when no saga is open | `netcom_ledger_admin check` over every shard database and the saga log |
| No customer balance is below zero, no available balance below the held amount | `AccountBook` rules, a CHECK constraint of the accounts table |
| A pair of scope and request key posts at most one entry | `IdempotencyTable`, a UNIQUE constraint of the entries table, `getRepeatedRequestCount` |
| The audit chain of every shard has no gap and every hash chains | `AuditChain::verify`, `netcom_ledger_admin verify-audit`, the audit follower |
| Every saga ends as SETTLED, REVERSED or FAILED | `ClearingSaga`, the saga log, "no saga left open" |

The end-to-end and load scripts print them as the invariant lines that `tools/load_report.py` reads:

```
invariant,ledger,money conserved,ok,<detail>
invariant,ledger,no transfer applied twice,ok,<detail>
invariant,ledger,audit chain valid,ok,<detail>
invariant,ledger,no saga left open,ok,<detail>
```

## 3. Threat model

| Threat | Defence |
|--------|---------|
| A stranger connects | CURVE server sockets, the ZAP allow-list of `ledger.access`; no key, a wrong key and a revoked key are denied and counted |
| A client acts on an account of another user | The session token names the user; the owner of the account must match; a token is bound to the CURVE key of its connection |
| Password guessing | libsodium password hashes (`crypto_pwhash`), a lockout after the maximum number of failures, a per-peer rate limit of `RouterServer` |
| A captured request is sent again later | The replay window on the sent time of the envelope (`STALE_REQUEST`) and the idempotency table within the retention |
| A retry with other content under an old key | The fingerprint of the request content; a mismatch is `DUPLICATE_REQUEST` |
| Malformed or hostile bytes | Strict decoding with limits on every field, `ErrorResponse` instead of a crash, the fuzz target and the hostile tests |
| A changed or deleted audit record | The hash chain; the auditor stops following a broken shard and reports it |
| A full disk, a crash, a lost host | WAL with `synchronous=FULL` by default, `STORAGE_FULL` read-only mode, online backup, restore with replay |
| An operator mistake in the lab mode | `--insecure` is explicit on every program and named in its log line; it is never a default |

Not covered: a compromised server host (it holds the secret keys and the database), denial of service beyond the
per-peer limits, and the clock skew of a client beyond the replay window.

## 4. Architecture

```
netcom_ledger_client ──CURVE──▶ netcom_ledger_server (shard 0) ──PUB audit/shard-0──▶ netcom_ledger_audit
        │                         ZapHandler, WorkerPool of LedgerWorker,          ▲ range requests
        │                         AuditPublisher, SQLite (WAL)                     │
        │                     netcom_ledger_server (shard 1) ──PUB audit/shard-1───┘
        └──CURVE──▶ netcom_ledger_clearing ──hold / credit / settle / reverse──▶ shards 0 and 1
                      ClearingSaga, saga log (MessageJournal)
netcom_ledger_admin: keys, allow-list, users, backup, restore, verify-audit, check (no network)
```

- `LedgerServer` is one shard: a `ZapHandler`, a `WorkerPool` whose frontend is a CURVE `ROUTER` socket, and an
  `AuditPublisher`. Each worker thread handles a request in one `BEGIN IMMEDIATE` transaction on its own database
  connection; SQLite is the single writer of the shard, the workers overlap decoding, authorisation and reads.
- `LedgerClient` places an account on a shard with `ShardMap` (seed and virtual nodes of `LedgerSettings`), sends a
  transfer between shards to the clearing service and retries over the failover list of a shard.
- `AuditPublisher` polls the outbox table and publishes committed records; `AuditFollower` verifies and stores them.
- `ClearingService` runs one `ClearingSaga` per cross-shard transfer and logs every state change before the next
  step; the steps carry request keys derived from the hold key, so a step sent again is applied once.

The default endpoints are the port table of `docs/OVERVIEW.md`: shard N serves requests on 5570 + N, its audit feed on
5572 + N and its control endpoint on 5600 + N; the clearing service uses 5575 and 5605, the audit follower 5606.

## 5. Message flows

The layouts are section 10 of `docs/PROTOCOL.md`.

1. Login: `LoginRequest` → the worker checks the lockout, the password hash and issues a token bound to the ZAP user
   id → `LoginResponse` with the token and its expiry. The client keeps the token in its session file.
2. Transfer on one shard: `TransferRequest` with a request key → replay window → idempotency check → session and
   owner → `AccountBook::transfer` → entry, postings, balances, outbox record and stored response in one transaction
   → `EntryResponse`.
3. Retry: the same envelope again (same request id and sent time) or a new run with `--request-key` → the stored
   response; other content under the same key → `DUPLICATE_REQUEST`. After a timeout the client reopens its socket
   on the next endpoint of the failover list of the shard, a second server on the same WAL database for instance,
   and that server answers the retry from the stored response too.
4. Transfer between shards: `TransferRequest` to the clearing service → saga log → `HoldRequest` (shard of the source)
   → `CreditRequest` (shard of the target) → `SettleRequest` (shard of the source) → `EntryResponse` to the client.
   A refused credit sends `ReverseRequest` and the client gets the refusal.
5. Audit: commit → outbox → `AUDIT_RECORD` publication → follower verifies → store. A gap or a newer `AUDIT_HEAD`
   → `AuditRangeRequest` → `AuditRangeResponse` from the outbox.

## 6. Run book

The commands are the ones that `tests/e2e/ledger_curve_test.sh`, `ledger_faults_test.sh` and `ledger_day_test.sh` run
every day; the paths are examples. `KEYS` is the key directory, `/srv/ledger/keys`, which holds the key files, the
allow-list `ledger.access` and the session key `session.secret`.

### Start order

1. `netcom_ledger_admin keygen --directory KEYS --name server` writes the key pair of the servers and the session key.
   It never overwrites a key pair or the session key, so a second run for another name keeps the clients logged in.
   The directory must exist; the admin does not create it, and the secret files are the ones to protect with the
   permissions of the host (owner only, no backup of the secrets to the same place as the data). The files get the
   permissions of the umask, so generate them under `umask 077` in a staging directory and install them with
   `tools/deploy_keys.sh STAGING KEYS --ticket-key STAGING/session.secret`: the key directory gets 700, every secret
   600 and every public key 644, and a secret of the staging directory that others can read is refused.
2. One key pair for every client program: `keygen --name alice`, `--name auditor`, `--name clearing`. The owner of a
   key sends its public file `NAME.key`; the operator allows it with
   `add-client-key --directory KEYS --role client|auditor|clearing NAME NAME.key`. The command checks that the file
   holds a valid public key and refuses a name that holds another key or another role.
3. `add-user --database shard-0.db --password-file FILE alice` stores the hash of the password in the database of
   shard 0, the shard of the login. The password comes from the file or from the standard input, never from the
   command line or a log; it needs 8 to 128 bytes.
4. The shards: `netcom_ledger_server --shard N --shards 2 --keys KEYS --database shard-N.db`. Every shard creates its
   database and checks the shard name of an existing one, so a file under the wrong `--shard` is refused at the start.
5. The clearing service, `netcom_ledger_clearing --shards 2 --keys KEYS --journal saga.journal`, then the audit
   follower, `netcom_ledger_audit --shards 2 --keys KEYS --store audit.journal`, then the clients.
   The follower and the clearing service start in any order after the shards; both retry their requests.

The programs print `Started <Class> on <endpoint>` when they are ready. Stop in the opposite order: clients, clearing
service, follower, shards. A stop through `netcom_cli control ENDPOINT stop` or SIGTERM is clean; a kill is safe too,
because every commit is durable (`--synchronous full`) and the clearing service resumes its sagas from the saga log.

### Lab mode on one host

`--insecure` runs every program without CURVE, ZAP and sessions on the default ports, for a demonstration or a test
and never for real money; the server names the mode in its start line. Two shards, the clearing service and the
audit follower, then the clients:

```
netcom_ledger_server --insecure --shard 0 --shards 2 --database build/shard-0.db &
netcom_ledger_server --insecure --shard 1 --shards 2 --database build/shard-1.db &
netcom_ledger_clearing --insecure --journal build/clearing.journal &
netcom_ledger_audit --insecure --shards 2 --store build/audit.journal &
netcom_ledger_client --insecure --shards 2 open bob 10000
netcom_ledger_client --insecure --shards 2 open carol 0
netcom_ledger_client --insecure --shards 2 transfer bob carol 500
netcom_ledger_admin check --database build/shard-0.db,build/shard-1.db --journal build/clearing.journal
```

Amounts are minor units, so `10000` is 100.00 EUR. The ring of `LedgerSettings` places bob on shard 0 and carol and
alice on shard 1, so the transfer from bob to carol is a saga of the clearing service (`Saga 1 ended as settled` in
its log) and the client prints `shard: clearing`. One server without `--shards` is the single shard of the lab.

### Metrics and alerts

Every program answers `netcom_cli control ENDPOINT statistics` with a table of counters: shard N on
`tcp://127.0.0.1:5600` plus N, the clearing service on `5605`, the audit follower on `5606`, as `docs/OVERVIEW.md`
lists. Every counter starts at 0 with the process, so the rise between two polls is the thing to watch.

A shard:

| Counter | Meaning | Alert |
|---|---|---|
| `requests` | requests that the workers handled | the rate is the load of the shard; flat at 0 while clients run: the clients do not reach it, see "A dead shard" |
| `posted` | requests that posted an entry | falls behind `requests` while the rate stays: clients get refusals, read their `status:` lines |
| `replayed` | answers from a stored response | a burst after a restart is the retries working; a steady share: a client that sends again before its timeout |
| `stale` | requests whose sent time is more than 120 s off the clock of the shard | any rise: the clock of a client host is wrong, or someone replays recorded traffic |
| `unauthorised` | requests refused for their session or their role | a steady rise: see "Failing authentication" |
| `zap_allowed`, `zap_denied`, `zap_malformed` | CURVE handshakes that the allow-list let in or refused, ZAP requests that the handler cannot serve | any rise of `zap_denied`: see "Failing authentication" |
| `malformed` | bodies that did not decode | a steady rise: a client of another version or a scanner |
| `storage_full` | 1 while the database refuses writes | 1: page, see "Full disk" |
| `answered` | responses that the worker pool sent | rises with `requests` |
| `audit_published` | records of the audit feed | flat while `posted` rises: the feed is stuck and the follower falls behind |

The clearing service:

| Counter | Meaning | Alert |
|---|---|---|
| `open_sagas` | sagas that have not ended | above 0 for a minute without new transfers: see "Stuck sagas" |
| `stuck_sagas` | sagas whose step failed its maximum attempts | any rise: page; a shard is away, the service retries the step at its maximum period and never drops it |
| `settled_sagas`, `failed_sagas` | sagas that settled, sagas that were reversed or failed | a rise of `failed_sagas` without refusals at the clients: read the reasons in the log |
| `resumed_sagas` | sagas that the start took from the saga log | above 0 after a restart: that is the resume |

The audit follower:

| Counter | Meaning | Alert |
|---|---|---|
| `stored` | verified records in the store | flat while `audit_published` of the shards rises: see "A slow audit follower" |
| `filled` | records fetched by range requests after a gap | a burst after a restart is normal; a steady rise: the follower is too slow for the feed |
| `broken` | shards whose chain failed | any rise: page, see "A broken audit chain" |
| `head.shard-N` | sequence of the last stored record of shard N | far below the head of the shard for longer than a head period: the follower lags |

### Deploy a new version and restart a shard

A shard is restarted in place, one at a time, with the same database, keys and ports:

1. `netcom_cli control tcp://127.0.0.1:5600 stop` (or SIGTERM). Every commit is durable, so a request that the shard
   applied before it stopped is answered from its stored response when the client sends it again, and one that it did
   not apply is applied then, once.
2. Start the new version with the command line of the old one. It prints `Started LedgerServer on ...` when it serves.
3. Wait until `requests` rises again, then go on with the next shard, then the clearing service, then the follower.
   The clearing service resumes its open sagas from the saga log; the follower starts at the head of its store and
   fetches what it missed by range requests.

A client retries a request without an answer with the same request key, with backoff: 5 attempts in about 15 s. A
restart within that time is invisible to it. On the machine of section 7 with the Debug build a shard was stopped
with eight transfers running one after another and started 3 s later: all eight ended with exit code 0, one of them
needed its second attempt after 2.7 s, and `check` printed `no transfer applied twice` as ok. A restart that takes
longer ends the client with `OUTCOME_UNKNOWN`, its retry report (`request 1 EXHAUSTED after 5 attempts in 15322 ms,
endpoints: ...`) and its request key; the request is sent again with `--request-key KEY` and is applied at most once.

A shard that may not be away for 15 s gets a second process on the same database, as in the key rotation below: start
it with its own `--endpoint`, `--control` and `--audit-endpoint none`, give the clients both endpoints of the shard in
the failover list (`--server 0=OLD,0=NEW,1=...`), stop the old process, start the new version on the old endpoint
with its audit feed and stop the second process. A client that times out on one endpoint sends the retry to the next
one, and that server answers it from the stored response (`tests/e2e/ledger_retry_test.sh`).

### Key rotation

A key pair is replaced without a stop of the service:

1. `keygen --directory KEYS --name server-next` writes the successor.
2. Start a second server on the same database with `--key-name server-next` on another endpoint. SQLite in WAL mode
   lets two processes share the file, and the session key is shared, so the sessions of the clients stay valid.
3. Move the clients one by one with `--server-key server-next` and the new endpoint. A client that still trusts the old
   key does not reach the new server, and one that trusts the new key does not reach the old one.
4. Stop the old server. Restart the new one without a second process when the endpoint should go back; the name of the
   key pair stays `server-next` until the next rotation, or the files are renamed while the server is stopped.

A client key is rotated the same way: allow the new public key, move the client, `revoke` the old name. A revoke is
effective at the next start of the servers, because the allow-list is read once; restart the shards after it, one at a
time. After the restart the refusal is counted as `zap_denied` in the STATISTICS answer of the control endpoint.

### Backup schedule

`netcom_ledger_admin backup --database shard-N.db --to backups/shard-N-<time>.db` copies a shard online, while the
server writes: the copy is a consistent snapshot, and the command verifies its audit chain and prints
`chain valid: N records`. It never overwrites a file. Take one backup per shard every hour and keep the last day, the
last week of the day-end backups and the last month of the week-end ones, on another disk or host. The audit store of
the follower, `audit.journal`, is the other half of every backup: it holds the records after the last backup, so
copy it with the backups. Back up `KEYS` once after every key change.

### Restore on a new host

1. Install the programs, copy `KEYS`, the newest backup of every shard and `audit.journal`.
2. `netcom_ledger_admin restore --from backup.db --to shard-N.db --replay audit.journal` copies the backup and applies
   the records of the store after the head of the backup, in order, each one verified against the chain from the hash
   of the backup head. It prints `records replayed: N`, `chain valid: M records` and `money conserved: yes`. Records
   at or below the head of the backup are never applied twice, and a store that disagrees with the backup at its head
   is refused. On a failed copy or replay the target file is removed; a failed final check leaves it and exits with 1.
3. `netcom_ledger_admin check --database shard-0.db,shard-1.db --journal saga.journal` prints the four invariant lines.
   The list names every shard once, in any order; a list that names one shard twice, a backup next to its shard for
   instance, fails all four lines, because it would count the money of that shard twice. A restored shard has the
   money of the store; sagas that were open at the loss are in the saga log, which the clearing service reads at its
   start.
4. Start the programs in the start order. The audit follower starts at the head of its store and fills the rest.

Without `--replay` the restore is the backup as it was, and the transfers since then are lost: that is the recovery
point of a host without a follower. The fault day runs this procedure at the end of every run.

### Full disk

A shard whose database can not grow answers writes with `STORAGE_FULL` and keeps answering reads, statements and
balances; a request that failed that way is never stored as a response, so the client repeats it with its request key
when there is room again. The counter `storage_full` of the control endpoint is 1 while it lasts, and the shard probes
for room every few seconds and takes writes again by itself. Free the disk (old backups first), do not delete the WAL
files, and do not restart the shard in the hope that it helps: the restart does not make room.

### Stuck sagas

`check --journal saga.journal` reports `no saga left open` as FAILED with the number of open sagas and open holds. A
saga is open when its last record is not SETTLED, REVERSED or FAILED. The clearing service resumes every open saga at
its start, so the first step is to start it, or to restart it, and to run the check again after a minute. Every step
carries a request key derived from the hold key, so a step that is sent again is applied once. A hold that stays open
without a saga means a lost saga log: stop the clearing service, restore the log from its backup and start again;
never delete or edit the log, and never release a hold by hand in the database.

### A broken audit chain

The follower counts a shard whose chain fails as `broken`, prints a warning that names the shard and the reason, never
stores the record that broke it and stops following that shard; the other shards go on. A store that can not be
written is a different case: the follower warns, closes the store, drops what arrives and opens the store again after
a head period, then fetches the missed records by range requests. A write that failed after its bytes reached the disk
leaves a copy of the last record in the store; `verify-audit`, `restore --replay` and the follower skip a copy of the
head, and a record older than the head breaks the chain. Run
`verify-audit --database shard-N.db` and `verify-audit --journal audit.journal`. A store that verifies and a database
that breaks means the database was changed: stop the shard, keep the file as evidence and restore the last backup with
`--replay`. A database that verifies and a store that breaks means damage at the follower: move the store away and
start the follower again, it fetches the whole chain by range requests. Both breaking at the same record means a fork
of the publisher, a case for the security procedure of the owner and not for a restart.

### A slow audit follower

The follower is the consumer of the system: a `SUB` of every audit feed. A follower that reads too slowly loses
publications above the high-water mark of the feed, never blocks the shard and never stores a gap: it sees the jump in
the sequence, asks the shard for the missing range and verifies every fetched record against the chain, so `filled`
rises and `head.shard-N` catches up. When `head.shard-N` stays behind:

1. Compare it with `audit_published` of the shard. A head that moves slower than the feed is a follower that is too
   slow: the disk of its store, its host, or a store on a network file system.
2. A head that does not move at all with a rising feed is a follower that does not reach the shard: its keys (an
   `auditor` key that the allow-list of the shard names), the endpoints of `--follow` and `--server`.
3. Restart it when in doubt; it starts at the head of its store and fills the rest by range requests. The store is
   never edited by hand.

### A dead shard or clearing service

Symptom: `requests` of a shard is flat while clients run, the clients end with `OUTCOME_UNKNOWN` and a retry report
that names every attempt and endpoint, the clearing service counts `stuck_sagas`.

1. Look for the process and its log; a shard that refused to start names the reason (a database of another shard, keys
   that do not load, a port in use).
2. Start it with its command line. The clients repeat their unknown requests with `--request-key`; the clearing service
   retries its steps by itself and its sagas go on from the step that waited.
3. A clearing service that died is started again; it reads the saga log and resumes every open saga (`resumed_sagas`).
   Never release a hold by hand while it is away, see "Stuck sagas".

### Failing authentication

| Symptom | Cause | Action |
|---|---|---|
| `zap_denied` rises, the client ends with `OUTCOME_UNKNOWN` and every attempt in its report | the client key is not in `ledger.access` of the shard, was revoked, or the shard runs an allow-list from before the key was added | `add-client-key` and restart the shards one at a time: the allow-list is read at the start |
| the same, and `zap_denied` stays flat | the client trusts another server key (`--server-key`) or the wrong endpoint: the CURVE handshake fails before ZAP | give the client the `server.key` of the shard, or `server-next` during a rotation |
| `unauthorised` rises, the client prints `SESSION_EXPIRED` | the session token is older than 15 minutes | `login` again; a client that runs for long logs in before its token expires |
| the client prints `NOT_AUTHORISED` | the key has another role than the request needs, an auditor that transfers for instance | the right key for the program, roles of `add-client-key --role` |
| the login prints `ACCOUNT_LOCKED` | 5 failed logins of the user in 10 minutes | wait 15 minutes; many locked users at once: someone guesses passwords, block the address |
| `stale` rises | the clock of the client host is more than 120 s off | fix the time service of that host |

## 7. Measured numbers

The numbers come from `tools/run_load_test.sh ledger --size full --seed 1`, which runs
`netcom_ledger_load --size full --seed 1` and adds the machine lines. All 16 cases passed their five invariant lines
(80 of 80), 20000 transfers each, 16 client threads, one process with the servers and the clients.

Machine: Intel Core i7-12700H, 20 logical cores, 31 GB of memory, NVMe disk with ext4, Linux 5.15, g++ 7.5 with
`-DCMAKE_BUILD_TYPE=Release`, loopback TCP, SQLite in WAL mode. The machine was busy with other builds and tests
during the run (a load average of about 40 on 20 cores), so the numbers show the shape and not the best case, and a
single case can stand out; run the program on your own host, and never compare numbers across machines. The driver
measures on the steady clock in microseconds and prints the latencies in milliseconds with three decimals.

| shards | workers | synchronous | throughput (transfers/s) | p50 latency (ms) | p99 latency (ms) |
|--------|---------|-------------|--------------------------|------------------|------------------|
| 1 | 1 | full | 270.3 | 58.887 | 95.699 |
| 1 | 1 | normal | 1627.1 | 7.007 | 41.903 |
| 1 | 2 | full | 368.2 | 48.131 | 95.168 |
| 1 | 2 | normal | 1703.8 | 4.155 | 201.348 |
| 1 | 4 | full | 431.5 | 16.634 | 92.017 |
| 1 | 4 | normal | 1672.2 | 1.579 | 203.579 |
| 1 | 8 | full | 330.7 | 27.700 | 636.971 |
| 1 | 8 | normal | 1670.6 | 0.780 | 204.924 |
| 2 | 1 | full | 1552.7 | 7.347 | 80.755 |
| 2 | 1 | normal | 3398.2 | 1.442 | 21.820 |
| 2 | 2 | full | 559.7 | 10.655 | 89.287 |
| 2 | 2 | normal | 3449.5 | 1.833 | 30.472 |
| 2 | 4 | full | 572.9 | 7.516 | 140.579 |
| 2 | 4 | normal | 3410.6 | 1.217 | 86.330 |
| 2 | 8 | full | 518.9 | 5.053 | 569.972 |
| 2 | 8 | normal | 2981.4 | 1.389 | 57.114 |

What the table shows:

- `synchronous=full` is bound by the commit: every transfer waits for the disk, so one shard stays between 270 and
  430 transfers per second whatever the number of workers. More workers do not help one writer, because SQLite has
  one writer per database; the extra workers only queue behind its lock and raise the 99th percentile.
- `synchronous=normal` is four to six times faster, because a commit no longer waits for the disk. It may lose the
  last commits of a power loss, so the run book uses `full` for money.
- Two shards are two databases with two writers, but the `normal` rows (about 3400 against 1700 transfers per second)
  do not show what the second writer adds. The rate limiter of a shard gives each client a burst of 100 requests and
  then one every 10 ms, so with 16 clients one shard stays at about that limit and two shards have twice the limit. To
  compare the writers, run the load with `--clients 64`. At `full` the two writers share one disk and gain less, about
  520 to 570 transfers per second; the case of one worker per shard at 1552.7 is an outlier of the busy machine and
  not a property of one worker, so run a case like that again before reading anything into it.
- The tail of the latency (p99) grows with the workers at `full` (637 ms and 570 ms at eight workers), the queue
  behind the write lock; four workers per shard is the setting of the default.
- The driver ends the 16 cases with 31 MB resident and a peak of 31.5 MB (`rss_last`, `rss_peak` in the report);
  the soak size watches for ten minutes that the memory stays flat.

## 8. Audit shipping

The security team reads the audit trail in its own log pipeline. `netcom_ledger_forwarder` ships every sealed audit
record to Fluentd (or Fluent Bit) over the Forward protocol v1: at least once, in order per shard, across restarts of
the pipeline and of the forwarder, and with the hash of every record, so the receiver checks the chain of section 2
itself.

```
netcom_ledger_server ──PUB audit/shard-N──▶ netcom_ledger_forwarder ──TCP 24224, Forward protocol──▶ Fluentd
                     ◀──range requests────  AuditFollower ─▶ store ─▶ AuditForwarder  ◀──{"ack": chunk}──
```

- The forwarder follows the feeds like `netcom_ledger_audit`: it runs the same `AuditFollower` with the same options
  (`--follow`, `--server`, `--shards`, `--keys`, `--name`, `--server-key`, `--insecure`, `--seed`), so only records
  that passed the chain check leave the host. Its store (`--store`, default `build/audit-forward.journal`) is the
  durable queue between the follower and the shipping.
- `AuditForwarder` reads the store as it grows with `MessageStreamReader`, batches the records (`--batch`, default
  100, at most 48 KiB of entries) into one chunk and sends it through a `ZMQ_STREAM` socket to `--fluentd` (default
  `tcp://127.0.0.1:24224`). One chunk is in flight; the next one waits for its ack.
- Every event is `[time, record]`: the time is the EventTime extension 0 (seconds and nanoseconds, big-endian 32-bit
  numbers) of the wall time of the entry, the record is `{"shard", "sequence", "entry", "hash"}` with the entry bytes
  and the record hash as `bin`. The tag is `--tag` (default `ledger.audit`).
- `--mode` picks the form; all four carry the option `{"size": n, "chunk": id}` (a Message only the chunk):

| Mode | Message | Note |
|---|---|---|
| `message` | `[tag, time, record, option]` | one record per chunk |
| `forward` | `[tag, [[time, record], ...], option]` | the entries as an array |
| `packed` (default) | `[tag, bin, option]` | the entries one after the other in one `bin` |
| `compressed` | `[tag, bin, option]` | the same `bin` as one gzip member, the option adds `"compressed": "gzip"` |

- The chunk id is the hex text of the first 16 bytes of the BLAKE2b-256 of the record hashes of the chunk, so a
  chunk that is sent again keeps its id. A forwarder after a restart forms its chunks anew from the records that are
  not acknowledged, which may give another id; the receiver therefore drops duplicates by sequence, not by chunk id.
- Fluentd answers `{"ack": id}`. `FluentForward::readAck` frames the answer with `MessageInspector`, so an ack that
  arrives in parts waits, and a stale ack of an earlier send is dropped. Bytes that are no ack close the connection
  and the forwarder connects again.
- An ack that does not come within `--ack-timeout` (default 2000 ms) sends the chunk again after the jittered delay of
  a `RetryPolicy`. After its last retry the forwarder logs a `RetryReport` ("stays unacknowledged, it is kept") and
  starts the policy again: an audit record is never given up. A connection that ends or comes back sends the chunk
  again at once.
- An ack appends the highest sequence of every shard of the chunk to the checkpoint (`--checkpoint`, a
  `MessageJournal` with records of the type `FORWARD_ACKNOWLEDGED`) and flushes it. After a restart the forwarder
  skips the records up to these sequences and ships the rest; a chunk that was received but not acknowledged comes
  again, so the receiver drops a record whose sequence it already has.
- Records that can not form a chunk, for example because the tag is longer than a string may be, stop the shipping with
  a warning: a later chunk would move the checkpoint past them. They stay in the store for a run with other settings.
- The control endpoint (default 5654) answers STATISTICS with `stored`, `broken`, `read`, `sent`, `resent`,
  `acknowledged`, `exhausted` and `connected`; a stop prints the line `summary stored=... read=... sent=...
  resent=... acknowledged=... exhausted=...`.

`tools/fluent_forward_server.py` is a receiver in the standard library of Python: it decodes the four forms,
gunzips, checks the chain of every shard, keeps every record once in `--output` (JSON lines that a restarted run reads
again), acks or leaves `--drop-acks N` acks unanswered, and `--check FILE` computes the hashes again and tells whether a
file holds the sequences 1..n once with an intact chain. A chunk with a record behind a gap or with a wrong hash gets no
ack and counts in `refused`: an ack would move the checkpoint of the forwarder past a record that nobody holds.
`--golden` writes `tests/test_data/fluent/`, which `tests/test_FluentForward.cpp`
compares with the bytes of `FluentForward`; the compressed form is compared after the inflate, because the gzip
header of zlib names the operating system.

```
$ python3 tools/fluent_forward_server.py --output build/received.jsonl
$ build/netcom_ledger_forwarder --insecure --checkpoint build/audit-forward.checkpoint
$ python3 tools/msgpack_reference.py --dump tests/test_data/fluent/packed_forward.msgpack
```

`tests/e2e/ledger_forward_test.sh` (and its PowerShell twin) posts records through a client shell while it restarts
the receiver and then the forwarder, every forwarder run with the next form; every receiver run drops its first acks.
`tests/e2e/ledger_forward_test.sh build --records 5000 --drop-acks 5 --restarts 2 --seed 1` ran in 51 s on the
machine of section 7 (busy, load average about 17): 234 chunks sent, 14 resent, 15 acks dropped, 552 duplicates
dropped by the receiver, two exhausted policies reported, the third forwarder run read 1659 of the 5000 records, and
the receiver held the 5000 records once by sequence with an intact chain. The counts of resends and duplicates depend
on the timing of the restarts; the received records are the same on every run. With `fluent-bit` on the `PATH` the
script also ships the records to its `stdout` output, else it prints "skipped: fluent-bit not found".

The checkpoint grows by one record per shard per acknowledged chunk; a million records in chunks of 100 add 10000
records to it. Its reader keeps the highest sequence of every shard, so the file may be replaced by one that holds
only the last record of every shard while the forwarder is stopped.
