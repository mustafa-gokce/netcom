# jobq, the Job Broker

jobq is the second case study of netcom: a Majordomo-style job broker as background job systems run in production.
Clients submit jobs to named services, workers register for one service each, and the broker queues, balances,
retries, quarantines and reports. The code lives in `apps/jobq/`, the programs are `netcom_jobq_broker`,
`netcom_jobq_worker`, `netcom_jobq_client` and `netcom_jobq_monitor`, and the wire format is the jobq chapter of
`docs/PROTOCOL.md`. Lectures L071 to L082 build it; release `v1.2.0` closes it.

## 1. Requirements

| Requirement | What it means for jobq |
|---|---|
| Services | A job names a service such as `checksum`; a worker serves exactly one service; the broker answers `mmi.service` with `200` or `404` |
| At-least-once | A job id chosen by the client names a job across retries, restarts and failovers; a job may run twice, the client sees its result once |
| Priorities | `high`, `normal` and `low` lanes picked by weight 4:2:1, so a low job still runs while high jobs wait |
| Deadlines | A job with a deadline that passes before a worker finishes it ends with `DEADLINE_EXPIRED`; a deadline that passed before submission is refused |
| Fairness | Inside a lane the clients take turns, so a client with 1000 queued jobs does not starve one with 10 |
| Bounded retries | A job whose worker is lost is requeued with attempt + 1, at most `MAXIMUM_ATTEMPT_COUNT` (3) attempts |
| Dead letters | A job that used its attempts is quarantined in a bounded list that an operator reads with `dead-letters SERVICE` |
| Quotas | A client is limited by a token bucket (`CLIENT_BURST_COUNT` 200, one more per 5 ms) and by its unfinished jobs (1000) |
| Bounded memory | Every queue, table and list has a maximum in `JobqSettings.h`; a full queue refuses with `QUEUE_FULL`, never grows |
| Persistence | With `--journal`, an accepted job is handed to the system before its `ACCEPTED` goes out; a restarted broker replays it (a crash of the broker loses nothing, a power cut may, `docs/PROTOCOL.md` section 11.6) |
| Liveness | Heartbeats go both ways; a worker silent for 3 periods is expired and its jobs requeued |
| Rendered results | A render result travels in chunks under a credit window that the client grants |
| Security | CURVE per role (client, worker, monitor, operator), service permissions per key, results only to the submitter |
| Observability | A statistics feed every second, trace events of traced jobs, a control endpoint, a tap for captures |
| Drain | `STOP` or Ctrl-C: refuse new jobs with `DRAINING`, finish the running ones, flush, exit |
| Failover | A Binary Star pair: the backup takes over when the primary is silent and a client asks |

Not promised: exactly-once execution. A worker that finishes a job and dies before its `RESULT` arrives makes the job
run again; the client deduplicates by job id, the service must be idempotent or tolerate a repeat.

## 2. Queue theory in short

With an arrival rate λ jobs per second, a service time S seconds and c workers, the utilisation is ρ = λS / c.
Little's law, L = λW, ties the jobs in the system to their time in the system. As ρ approaches 1 the waiting time
grows without bound, and its tail (p99) grows first: a broker run near full utilisation has a short median and a long
tail. The queue depth per service is therefore the autoscaling signal of the monitor, and the bounded queue with
`QUEUE_FULL` is the backpressure that keeps the broker alive when the workers can not keep up.

## 3. Architecture

```
 clients (DEALER, RequestClient)          monitor (SUB)
        |  5520                                 |  5522
        v                                       |
 +----------------------------------------------+-----------------+
 | broker: one thread, one reactor                                |
 |   client ROUTER  -> SUBMIT, CREDIT, HEARTBEAT                  |
 |   ServiceQueue per service (lanes 4:2:1, client turns, bound)  |
 |   JobTable (state machine), BrokerJournal (MessageJournal)     |
 |   WorkerSelector per service, HeartbeatTracker                 |
 |   BrokerSecurity (policy, quotas), BrokerStatistics (PUB)      |
 |   worker ROUTER  -> READY, RESULT, CHUNK, HEARTBEAT, DISCONNECT|
 |   BrokerPair: peer state PUB 5523, SUB of the peer             |
 +-------------------------------+--------------------------------+
        ^  5521                  ^ 5533 / 5523
        |                        |
 workers (DEALER)          backup broker (ports + 10)
```

- The broker is single-threaded. Every socket belongs to the reactor thread; the program loop calls
  `Reactor::runOnce` and `ProgramRunner::serve` in turn.
- Job bodies are opaque. The broker reads the envelope and the job header and forwards the payload as `bin` without
  decoding it.
- A job is identified at the broker by the client identity and the job id. The client identity is the client name
  that its `SUBMIT` and `HEARTBEAT` carry, the routing id of a client that sends none, and with CURVE also the ZAP user
  id of its key. Two clients may choose the same job id, so the broker names a job to its workers by a dispatch id of
  its own.
- Both `ROUTER`s keep the routing ids of libzmq and never set `ROUTER_HANDOVER`, which aborts libzmq 4.3.5 when a
  takeover meets a full queue (`docs/ARENA.md` section 2.5). A reconnected client names itself in its next message, a
  reconnected worker registers again with `READY`, and the broker sends to the latest connection of each.
- The tap (`--tap ENDPOINT`) puts a steerable `Proxy` with a capture `PUB` in front of the client endpoint. The proxy
  has no CURVE, so `--tap` and `--keys` exclude each other.

| Class | Job |
|---|---|
| `JobqSettings`, `JobqDefinitions` | Limits, ports, periods; message types `0x0200` to `0x02FF`, statuses, states, converters |
| `JobqMessages` | The message catalogue of `docs/PROTOCOL.md` section 11 |
| `JobTable` | Jobs by client identity and job id, the job state machine, retention of finished jobs against duplicates |
| `ServiceQueue` | Bounded queue of one service with priority lanes, client turns, deadline expiry and dead letters |
| `BrokerJournal` | Store and forward journal over `MessageJournal`, replay, torn tail, compaction |
| `BrokerSecurity` | Policy file, access policy of the ZAP domains, service checks, quotas |
| `BrokerStatistics` | Counters, waiting time percentiles, the statistics message |
| `BrokerPair` | Binary Star state machine, peer state publisher and subscriber |
| `Broker` | The broker itself |
| `Worker` | DEALER worker of one service: checksum, burn, render, echo |
| `JobClient`, `JobClientHandler` | Asynchronous client with job ids, resubmission after a failover, deduplication, credit |
| `JobqApplication` | The four programs and their option tables |

## 4. Job states

```
            dispatch              result
  QUEUED -------------> RUNNING ---------> DONE
    ^  \                  |  \
    |   \ deadline,       |   \ deadline, WORKER_FAILED
    |    \ late result     |    \
    |     +--> DONE        |     +--> FAILED
    |                      |
    +---- worker lost -----+  (attempt < maximum)
                           |
                           +--> DEAD_LETTERED  (attempt = maximum)
```

`QUEUED` goes to `RUNNING`, `DONE` (a late result of an earlier attempt), `FAILED` (deadline) or `DEAD_LETTERED`
(recovered with its attempts used). `RUNNING` goes to `QUEUED` (worker lost), `DONE`, `FAILED` or `DEAD_LETTERED`.
`DONE`, `FAILED` and `DEAD_LETTERED` are final: a finished job stays for `RESULT_RETENTION_PERIOD_MSEC` to answer a
duplicate submission, at most `MAXIMUM_RETAINED_JOB_COUNT` of them. `isTransitionAllowed` in `JobTable.h` is the table.

Worker states: `CONNECTING` (connected, no `READY` yet), `READY` (credit left), `BUSY` (no credit), `SUSPECT` (silent
for one heartbeat period), `EXPIRED` (silent for `WORKER_LIVENESS_COUNT` periods, forgotten, its jobs requeued).

Pair states (Binary Star): `PRIMARY` and `BACKUP` at the start, `ACTIVE` and `PASSIVE` after the first peer state. A
passive broker becomes active only when its peer was silent for `PEER_SILENCE_TIMEOUT_MSEC` *and* a client asks; two
active brokers are a fatal error: the broker that hears the other stops, and the other too when it heard the first in
time. No job state is replicated: the backup starts with an empty queue, and the clients resubmit their unfinished jobs
by job id.

## 5. Message flows

Submission and result:

```
client                     broker                              worker
  | SUBMIT(id, header, payload) ->|                                |
  |                               | journal, flush                 |
  |<- ACCEPTED(id, queued) -------|                                |
  |                               |<- READY(version, name, svc, credit)
  |                               |-- JOB(dispatch id, header+attempt, payload) ->|
  |                               |<- RESULT(dispatch id, attempt, DONE, payload) |
  |<- RESULT ---------------------|                                |
```

Refusals: `REJECTED(id, status, limit)` with `QUEUE_FULL`, `QUOTA_EXCEEDED`, `PAYLOAD_TOO_LARGE`, `NOT_AUTHORISED`,
`DRAINING`, `INVALID_HEADER` or `DEADLINE_EXPIRED`. A job that ends without a result gets `FAILED(id, status, attempts,
reason)`. A worker that the broker refuses gets `DISCONNECT(status, reason)` with `UNSUPPORTED_VERSION`,
`NOT_AUTHORISED`, `TOO_MANY_SERVICES` or `NOT_ACTIVE`.

Rendered result: the worker sends `CHUNK` messages, each an envelope and a data frame, at most as many as the credit
allows (the first `CHUNK_CREDIT_WINDOW` (8) are granted by the submission); the client grants `CHUNK_CREDIT_STEP` (4)
more with `CREDIT` after every 4 chunks; the trailing `RESULT` carries the chunk count, the size and the CRC32 that the
client checks.

Liveness: broker and worker exchange `HEARTBEAT` every `WORKER_HEARTBEAT_PERIOD_MSEC`. A client with unfinished jobs
sends a `HEARTBEAT` request when it heard nothing for `CLIENT_PING_PERIOD_MSEC`; its timeout makes the
`RequestClient` fail over to the next broker, and the client resubmits every unfinished job there.

## 6. Invariants

These hold in every test and are the invariant lines of the end-to-end scripts:

1. Every submitted job ends at the client exactly once: one `onReceivedResult` or one `onFailedJob`.
2. No accepted job is lost: a job accepted by a broker with a journal survives a hard kill of that broker.
3. After a failover, the jobs unfinished at the kill equal the jobs completed after it (the failover test).
4. A result reaches only the client identity that submitted the job.
5. Every queue, table and list stays within its bound; the resident memory of a soak run stays within its band.
6. A job runs at most `MAXIMUM_ATTEMPT_COUNT` times at one broker before it is dead-lettered.
7. Every retry is bounded and ends with a report; no loop waits without a deadline.

## 7. Threat model

The broker serves three kinds of peers over TCP. The assets are the jobs and their results, the availability of the
broker and the integrity of the dead-letter list.

| Threat | Defence |
|---|---|
| A stranger connects | CURVE with ZAP: only the keys of the policy file reach a socket, per domain and role |
| A worker key registers for a service it should not serve | `checkWorker` at `READY` against the services of its key, refused with `DISCONNECT NOT_AUTHORISED` |
| A client floods the queue | Token bucket per client identity, cap of its unfinished jobs, bounded service queues, `REJECTED` with the limit |
| A huge payload | Envelope limits of the library, `MaximumPayloadSize`, `PAYLOAD_TOO_LARGE` before anything is stored |
| A client reads the results of another | Results go to the client identity that submitted the job, and only while it carries the same ZAP user id |
| A client claims the name of another | The broker binds an identity to its user id and drops a claim with another one; the connection of the owner keeps its results |
| Many names to evade quotas | With CURVE the quota is keyed by the user id; without CURVE the broker is for trusted networks only |
| A poison job crashes workers | Bounded attempts, then the dead-letter list; the failure is reported to the client |
| A malformed message | The library reader with its limits; an error response or a drop, never a crash; counted as `MALFORMED` |
| A monitor reads job payloads | The statistics feed carries counters and trace events, never payloads; the tap is refused with `--keys` |

`docs/SECURITY.md` section 8 has the key layout, the policy file and the checklist of a secured broker.

## 8. Operating the broker

The numbers of this section come from one machine: an Intel Core i7-12700H with 20 hardware threads, Linux 5.15,
g++ 7 with `-O0 -g` (the Debug build), every program on 127.0.0.1, other jobs running on the same computer. A Release
build and another computer give other numbers; run `tools/run_load_test.sh jobq` on your own machine and read the
numbers of that report.

### 8.1 Start, drain and stop

```
netcom_jobq_broker --journal broker.journal                 # single broker, ports 5520 to 5523 and control 5620
netcom_jobq_worker --service checksum                       # connects to 5521, then to 5531 when 5521 is silent
netcom_jobq_client submit-batch checksum 1000               # prints one summary line
netcom_jobq_monitor --count 3                               # statistics table, three publications
```

- Every program prints `Started <Class> on <endpoint>`; use `tcp://127.0.0.1:*` for a free port and read the line.
- A broker stops on Ctrl-C, SIGTERM or a control `STOP` (`netcom_cli control tcp://127.0.0.1:5620 stop`). It first
  drains: it refuses new submissions, finishes the jobs that run and ends with exit code 0 after at most
  `DRAIN_TIMEOUT_MSEC` (30 s). A job that was queued and not started stays in the journal and runs after the restart.
- A worker drains the same way: it finishes the jobs it runs and exits with 0.
- A drain that has not ended after `DRAIN_TIMEOUT_MSEC` plus one request timeout (2.5 s) stops anyway with a warning
  and exit code 1; the broker runs the jobs of such a worker again, and the journal of such a broker is replayed at
  its restart.
- Exit codes of all four programs: 0 success, 1 failure (a fatal pair, a job that failed, reconnects that ran out,
  a drain that did not end, a monitor that heard nothing), 64 wrong command line.

### 8.2 Restart

A broker with `--journal FILE` writes every accepted job before it answers `ACCEPTED` (`--flush record`, the default)
or once per batch (`--flush batch`, faster, and a hard kill may lose the last batch). After a restart it replays the
journal: the jobs that were not finished are queued again, the finished ones are not kept and a duplicate of one runs
again. A torn last record is cut off and counted. Workers and clients reconnect by themselves, with bounded retries and
the report of `RetryReport` when they give up: a worker ends with exit code 1 and prints the attempts, the endpoints and
the time it waited.

```
tests/e2e/jobq_once_test.sh build --restart-broker            # kill -9 the broker once and start it again
tests/e2e/jobq_restart_test.sh build                          # the restart test with its two invariant lines
```

The jobs of a client come back in the order in which the broker accepted them. A result or a failure that the
broker could not send because the client was not connected at that moment (the counter `unroutable`) stays with its
job in the table: the broker sends it at the next message of that client, a `HEARTBEAT` or a `SUBMIT`, as long as
the job is retained (`RESULT_RETENTION_PERIOD_MSEC`, 60 s). A chunked result is not kept; its job runs again when
the client submits it again. On the machine above the restart test printed:

```
invariant,jobq,restart lost none,ok,72 open at the kill of 100 accepted, 28 finished and 0 failed, 72 recovered, 0 queued and 0 running at the end
invariant,jobq,restart done once,ok,client exit 0, submitted=100 done=100 failed=0 wrong=0, 0 second results dropped, 0 resubmitted, 6 unroutable at the restarted broker
measured,jobq,restart,flush=record,jobs=100,milliseconds=3518,client_ms=3460,p50_ms=2152,p99_ms=3447,recovered=72
```

The cost of a flush per record against a flush per batch is measured by the test case `[testFlushCost]`, which
appends 5000 submissions of 33 bytes to a journal on the host clock and prints the time per record:

```
./build/netcom_test "[testFlushCost]"
flush per record 16 us per record, flush per batch 10 us per record, 5000 records of 33 bytes
```

A flush hands the bytes to the system and does not call `fsync`, which is why it costs microseconds and not the
milliseconds of a write to the device.

### 8.3 Binary Star pair and failover

```
netcom_jobq_broker --primary --journal primary.journal        # 5520 to 5523
netcom_jobq_broker --backup  --journal backup.journal         # every default port plus 10: 5530 to 5533, control 5630
netcom_jobq_worker --brokers tcp://127.0.0.1:5521,tcp://127.0.0.1:5531
netcom_jobq_client --brokers tcp://127.0.0.1:5520,tcp://127.0.0.1:5530 submit-batch checksum 1000
```

The brokers publish their state on the peer state endpoint every second (`PEER_STATE_PERIOD_MSEC`) and print
`<broker>: <state>` at every change. Read the states like this: the primary starts as `PRIMARY` and the backup as
`BACKUP`; when each has heard the other, the primary is `ACTIVE` and the backup is `PASSIVE`. The passive broker drops
client requests without an answer, so the client fails over after its own silence timeout and tries the other
endpoint; when the peer was silent for `PEER_SILENCE_TIMEOUT_MSEC` (2 s) the passive broker becomes `ACTIVE` at the
first client request. A restarted primary comes back as `PASSIVE`: it stays `PRIMARY` until it hears the backup, a
backup that is `ACTIVE` makes it `PASSIVE` at once, and a backup that is still `PASSIVE` turns `ACTIVE` when it hears a
primary, whose next state then makes the primary `PASSIVE`, as in `bstar.c` of the guide. A backup that never heard its
primary never takes over: it refuses every client request, as the Binary Star of the guide does. Two brokers started
with the same role (two `--primary` or two `--backup`) are a wrong configuration: a broker that hears a state of
its own role logs the warning `<broker>: FATAL` and stops with exit code 1. The other one stops the same way when a
state of the first reached it before the first stopped; otherwise it keeps running alone.

What the pair guarantees and what it does not:

- **No job state is replicated.** The backup knows nothing of the jobs of the primary. After the failover the client
  resubmits every unfinished job under the same job id, and the backup runs it. The jobs that the primary had finished
  were answered before the kill. That is why a job id is chosen by the client and why jobs must be safe to run twice:
  a job that was running on a worker at the kill runs again at the backup.
- **A partition with clients on both sides can produce two active brokers.** When the link between the brokers breaks
  and some clients still reach the primary while others reach the backup, the backup becomes `ACTIVE` after the
  silence timeout and both accept jobs. They stay split until they see each other again: the first state that arrives
  makes `ACTIVE` meet `ACTIVE`, and the broker that hears it logs the warning `<broker>: FATAL` and stops with exit
  code 1; the other one stops too when a state of the first reached it in time, otherwise it serves alone. This is
  the rule of the Binary Star and it is deliberate: a stopped broker is better than two brokers that answer
  differently. Jobs that each side accepted in the meantime are in its journal; resubmit them to the restarted pair
  by their job ids.
- A gap in the peer state publication is harmless: the next state replaces it and a silent peer is the very case that
  the timeout handles.

The failover test measures the jobs that were unfinished at the kill and the jobs that the backup completed:

```
tests/e2e/jobq_failover_test.sh build --jobs 150 --seed 3
jobs queued at the failover: 90; completed after: 90
invariant,jobq,failover completed,ok,90 queued at the kill of 150 jobs, 90 completed by the backup, ...
```

The two counts change from run to run (89 and 91 in two later runs of the same command), they are equal in every
run that passes.

The script freezes the workers, waits until the results in flight arrived, reads the `finished` counter of the
primary, kills the primary with `kill -9` (`Stop-Process -Force` in the PowerShell twin) and lets the workers go on.
On the machine above the client took about 6 s to finish 100 jobs of 40 ms with two workers after the kill at
a fifth to three fifths of the batch; most of that time is the 2 s silence timeout, the 3 s silence of the workers
and their retry delays.

### 8.4 Chaos

```
tests/e2e/jobq_once_test.sh build --jobs 200 --kill-workers 2 --relay wan          # the CI smoke
tests/e2e/jobq_once_test.sh build --failover 2 --kill-workers 3 --relay lan --seed 7
tests/e2e/jobq_once_test.sh build --restart-broker --jobs 300
```

The script kills workers at random times of the seed (and starts others in their place), fails the pair over and
restarts brokers with their journals, and puts `tools/hostile_relay.py` with the profile between the client and the
brokers. Its invariant lines are `done once` (every job has one result that matches its payload), `none lost` (nothing
failed) and `memory flat` (every process with three samples stays within 25 percent plus 8 MiB of its second sample).
When a script fails, `KEEP_WORK_DIRECTORY=1` keeps the logs of every program. The scripts ask the system for free
ports; when another program takes one before a broker binds it, the broker ends at once and the script starts the
brokers again on other ports, at most three times, and a failure prints every attempt.

A broker that restarts while it is `PRIMARY` or `BACKUP` accepts workers until it has heard its peer, and keeps them
silent when it then turns `PASSIVE`; the script therefore starts the dead broker again only after the workers have
registered at the one that is active. It also waits until the restarted broker printed `PASSIVE` before the next
kill: a broker that never heard its peer never takes over, so a kill of the active broker before that moment leaves
the pair without an active broker. Do the same in a real operation: bring the failed broker back when the pair is
quiet, and kill or stop the active one only when the other one is `PASSIVE`.

### 8.5 Load and soak

```
tools/run_load_test.sh jobq --size smoke --build-dir build-release
tools/run_load_test.sh jobq --size full --strategy all --workers 1,2,4,8 --skew 5
tools/run_load_test.sh jobq --size soak --build-dir build-release       # 10 minutes
tools/run_load_test.sh jobq --size smoke --large-result 200M
```

The driver (`tests/e2e/jobq_load_test.sh`) starts a broker, workers that burn 20 ms per job and four clients that
submit batches under their own seeds, and prints the lines
`measured,jobq,strategy=S;workers=W;skew=K,throughput|wait_p50|wait_p99`. The wait is the time from the submission to
the result at the client, so it includes the queue. Numbers of the smoke size (400 jobs per case, four clients, Debug
build, the machine above):

| Workers | Throughput | p99 wait | Strategy |
|---|---|---|---|
| 1 | 48 jobs/s | 8.2 s | all five, the same within 1 percent |
| 2 | 95 jobs/s | 4.1 s | all five, the same within 2 percent |
| 4 | 190 jobs/s | 2.1 s | all but `STICKY_KEY` |
| 4 | 92 jobs/s | 4.2 s | `STICKY_KEY`, which kept the work on two of the four workers in this run |

Throughput is the number of workers times 50 jobs/s, as 20 ms per job allows: the broker is not the limit at this
size. With one worker slower by a factor 5 (`--skew 5`, 4 workers) `ROUND_ROBIN`, `LEAST_RECENTLY_USED`, `LEAST_LOADED`
and `POWER_OF_TWO_CHOICES` all give 145 to 149 jobs/s: a worker takes a job only when it has credit, so a slow worker
asks less often and no strategy has to avoid it. `STICKY_KEY` gave 38 jobs/s there: its key is the FNV-1a hash of
the client identity modulo the active workers, so every job of a client goes to one worker and waits for it even when
another is free. The four clients of the driver use at most four workers, two clients whose hashes meet share one
worker while another idles, and a client that lands on the slow worker finishes last. A client waits for a job as
long as the slow worker would need for every job of a case, so such a run ends late but loses nothing.

The comparison of lecture L078, `tools/run_load_test.sh jobq --size full --strategy all --workers 2,4,8 --skew 10`
(4000 jobs per case, the last worker ten times slower, credit 1), took 25 minutes and finished 60000 of 60000 jobs:

| Strategy | 2 workers | 4 workers | 8 workers | p99 wait with 8 workers |
|---|---|---|---|---|
| `ROUND_ROBIN` | 52.9 jobs/s | 147.6 jobs/s | 324.0 jobs/s | 12.1 s |
| `LEAST_RECENTLY_USED` | 52.8 jobs/s | 148.1 jobs/s | 331.8 jobs/s | 11.7 s |
| `LEAST_LOADED` | 52.4 jobs/s | 143.8 jobs/s | 337.8 jobs/s | 11.6 s |
| `POWER_OF_TWO_CHOICES` | 53.1 jobs/s | 147.7 jobs/s | 338.4 jobs/s | 11.6 s |
| `STICKY_KEY` | 9.8 jobs/s | 9.7 jobs/s | 19.1 jobs/s | 207 s |

The fast workers give 50 jobs/s each and the slow one 5, so 55, 155 and 355 jobs/s are the ceilings. With credit 1 the
four strategies without a key stay within 5 percent of each other. `STICKY_KEY` depends on whether a client hash lands
on the slow worker, and that depends on the order in which the workers registered: an earlier run of the same command
gave 169 jobs/s with 8 workers, where no client landed on it.

The strategies differ when the workers have more credit than one job. `--capacity N` gives every worker N credits;
with `--size full --strategy all --workers 4 --skew 10 --capacity 4` the run gave:

| Strategy | Throughput | p99 wait |
|---|---|---|
| `ROUND_ROBIN` | 536 jobs/s | 7.2 s |
| `LEAST_RECENTLY_USED` | 555 jobs/s | 7.0 s |
| `LEAST_LOADED` | 570 jobs/s | 6.9 s |
| `POWER_OF_TWO_CHOICES` | 559 jobs/s | 6.9 s |
| `STICKY_KEY` | 39 jobs/s | 101 s |

`ROUND_ROBIN` fills the four credits of the slow worker as often as those of a fast one, `LEAST_LOADED` and
`POWER_OF_TWO_CHOICES` send fewer jobs to a worker that still runs some, and the credit keeps every strategy within
about 6 percent of the best: a slow worker never holds more jobs than its credit. Only a strategy that ignores the
load, as `STICKY_KEY` does by design, loses an order of magnitude.

A rendered result of 200 MiB streams to the output file of the client under chunk credit: the resident memory peak was
6.6 MiB for the client and 6.2 MiB for the worker (`measured,jobq,process=client,rss_peak`), which is the point of the
credit window.

The soak size runs batches against one broker for 10 minutes (`SOAK_SECONDS`) and samples the resident memory of the
broker and the workers after every round. The broker keeps the last 10000 finished jobs against duplicates, so its
memory grows until that many are done and is flat after it; the warm-up therefore ends after 12000 jobs or half of the
time. A run of 300 s on the machine above finished 56000 jobs without a failure and the memory stayed at its value
after the warm-up (`invariant,jobq,memory flat,ok`). The band is `SOAK_BAND_PERCENT` (25).

### 8.6 Where to look when something fails

| Symptom | Look at |
|---|---|
| A client waits for a long time without a result | `netcom_jobq_monitor` (queued, running and workers of the service), then `netcom_jobq_client dead-letters SERVICE` |
| Jobs queue and no worker takes them | The workers print `DISCONNECT NOT_ACTIVE` when they reach a passive broker; give them both brokers in `--brokers` |
| One job fails again and again | The dead-letter list shows its attempts; the worker that crashes has `--crash-on` in the test, a real one shows in its log |
| A broker logs `<broker>: FATAL` | A partition healed with two active brokers, or both were started with the same role, see 8.3; stop both, start the primary, then the backup |
| A tap shows nothing | `--tap` needs the capture endpoint that `netcom_jobq_monitor --tap` reads, and it excludes `--keys` |

### 8.7 The demos of the lectures

Every command below ran on the machine above with the Debug build in `build`; the quoted lines are the output of
that run. Ports are the defaults of section 8.1 unless the command names others.

| Lecture | Command | What it shows |
|---|---|---|
| L071 | `./build/netcom_test "[JobTable]"` | `All tests passed (447 assertions in 34 test cases)`: the job states and their transitions |
| L072 | `./build/netcom_example_40_job_pipeline --workers 4 --jobs 400 --skew 0.2` | `round robin, PUSH to PULL: makespan 1415 ms`, 100 jobs per worker; the ready queue about 100 per worker; a hung worker loses 100 jobs under round robin and 1 under the ready queue |
| L073 | `./build/netcom_jobq_broker &`, `./build/netcom_jobq_worker --service checksum &`, `./build/netcom_jobq_client submit checksum README.md` | `result of job ...: 2893617101`, the CRC32 of the file |
| L074 | `./build/netcom_test "[JobqMessages]"`, `./build/netcom_jobq_client discover checksum` | `All tests passed (2881 assertions in 50 test cases)`; `service checksum: served (200)`, and `not served (404)` with exit code 1 for `render` |
| L075 | a worker `w2` with `--capacity 3` behind `python3 tools/hostile_relay.py --target 127.0.0.1:5521 --profile blackhole --after 5`, a second worker direct, `submit-batch burn 150` | broker log `Broker broker expired the worker w2, requeued 3 jobs`; client `summary submitted=150 done=150 failed=0` |
| L076 | three workers `--service checksum --crash-on 7 --control tcp://127.0.0.1:*`, then `submit-batch checksum 20` and `dead-letters checksum` | `job 7 failed: DEAD_LETTERED, the job failed every attempt`, `summary submitted=20 done=19 failed=1`; the broker quarantines the job after 3 attempts, each crashing worker exits with 70 |
| L077 | `netcom_jobq_broker --journal build/jobq.journal &`, a `burn` worker, `submit-batch burn 500 &`, `kill -9` of the broker after 3 s and a restart with the same journal | `Broker broker recovered 355 jobs from its journal`; client `summary submitted=500 done=500 failed=0 duplicates=0` |
| L078 | `tools/run_load_test.sh jobq --size full --strategy all --workers 2,4,8 --skew 10 > build/strategies.txt` | the table of section 8.5 |
| L079 | `tools/run_load_test.sh jobq --size smoke --large-result 200M`, `./build/netcom_example_41_zero_copy_decode` | `rss_peak` 6412 KiB of the client and 6136 KiB of the worker for 200 MiB; `most chunks outstanding 8, buffers allocated 8` |
| L080 | keys of `netcom_cli keygen` and a policy file, `netcom_jobq_worker --keys build/keys/worker-echo --service render` | `got DISCONNECT NOT_AUTHORISED from the broker: the key may not serve the service render`, exit code 1; a burst of 400 jobs logs `got QUOTA_EXCEEDED with the limit 200 for the job ...` and still ends with `done=400` |
| L081 | `tests/e2e/jobq_failover_test.sh build` | `jobs queued at the failover: 71; completed after: 71`, the backup prints `backup: ACTIVE` |
| L082 | `./build/netcom_jobq_monitor --count 2`, `tests/e2e/jobq_once_test.sh build --jobs 10000 --kill-workers 2 --restart-broker --failover 1 --seed 5` | the counters and the service table (`burn 261 queued, 1 running, 1 worker`); `invariant,jobq,done once,ok,10000 done of 10000, 0 wrong, 143 duplicate answers dropped by the client, ...` in 115 s |
| L108 | the rolling drain of section 8.9: three `burn` workers of 50 ms, `netcom_jobq_monitor` open, `submit-batch burn 600`, every 3 s one worker stopped through its control endpoint and a new one started | `Worker w1 drains with 1 running jobs`, `The worker w1 is drained and stopped`; client `summary submitted=600 done=600 failed=0 duplicates=0` in 10.3 s |

The poison demo needs more than one worker: a worker that crashes on job 7 exits, so a single one would leave the
other jobs without a worker. The quota demo resubmits every refused job after the delay of `RetryPolicy`, which is
why a client that submits faster than its bucket allows reports `resubmitted` above zero and still finishes every job.

### 8.8 Metrics and alerts

The broker answers `netcom_cli control tcp://127.0.0.1:5620 statistics` (the backup of a pair on `5630`) and
publishes the same counters with a row per service on its statistics endpoint, which `netcom_jobq_monitor` prints;
a worker answers on `5621` with `finished`, `running` and `reconnects`. Every counter starts at 0 with the process, so
the rise between two polls is the thing to watch; `queued_jobs`, `running_jobs`, `workers`, `suspect_workers`,
`services` and `clients` are the values of the moment.

| Counter | Meaning | Alert |
|---|---|---|
| `submitted`, `accepted` | submissions that arrived, jobs that the broker took | the rate of `accepted` is the load |
| `rejected` | submissions refused, for the burst of the key (200, then one per 5 ms), the 1000 unfinished jobs of a client, the 10000 queued jobs of a service or the payload limit | a steady share of `submitted`: clients submit faster than the workers finish, the clients resubmit after their `RetryPolicy` delay; add workers |
| `queued_jobs` | jobs that wait for a worker | grows for 5 minutes: too few workers, see 8.10 |
| p99 wait ms of the monitor | 99th percentile of the wait from the submission to the dispatch, per service | above the time that the clients allow: add workers to that service |
| `workers`, `suspect_workers` | registered workers, workers silent for more than one heartbeat (1 s) | `workers` below the deployed count of a service for a minute: page; `suspect_workers` above 0: a worker expires within about 2 s unless it is heard again |
| `expired_workers` | workers silent for 3 heartbeats, their jobs run again | any rise: see "A dead worker" in 8.10 |
| `requeued` | jobs that went back to their queue after a lost or drained worker | rises with `expired_workers` and with planned drains; alone and steady: workers that crash, read their logs |
| `failed`, `dead_lettered` | jobs that failed, jobs quarantined after 3 attempts | any rise of `dead_lettered`: `netcom_jobq_client dead-letters SERVICE`, see the poison demo of L076 |
| `expired_jobs` | jobs whose deadline passed before they ended | a rise: the queue waits longer than the deadlines of the clients |
| `unroutable` | messages that could not be delivered: to an unknown client, or to a client or a worker that is gone or whose queue is full | a burst after a restart is normal; a steady rise: clients that end before their jobs |
| `refused_workers` | registrations refused for the policy or the name | any rise: see "Failing authentication" in 8.10 |
| `zap_allowed`, `zap_denied`, `zap_malformed` | CURVE handshakes that the policy let in or refused, ZAP requests that the handler cannot serve (only a broker with `--keys`) | any rise of `zap_denied`: see "Failing authentication" in 8.10 |
| `malformed` | messages that did not decode | a steady rise: a peer of another version or a scanner |
| `recovered` | jobs that the start took from the journal | above 0 after a restart: that is the recovery of 8.2 |

### 8.9 Deploy a new version with rolling drains

Workers are replaced one at a time, so the service never runs without a worker:

1. Start the new worker next to the old one with the same `--service` and another `--name` and `--control`. Wait until
   `workers` of the broker counts it.
2. Stop the old worker: `netcom_cli control tcp://127.0.0.1:5621 stop` or SIGTERM. It finishes the jobs it runs and
   exits with 0. A job that the broker dispatched to it in the same moment comes back to the queue: the broker logs
   `lost the worker w1, requeued 1 jobs` and counts `requeued`, and the job runs once on another worker.
3. Go on with the next worker when the old one has ended.

The demo of L108 runs this with the monitor open: three `burn` workers of 50 ms, `submit-batch burn 600`, every 3 s
one worker stopped and a new one started. On the machine above the three workers printed `drains with 1 running jobs`,
`drains with 0 running jobs` and `drains with 1 running jobs`, the broker counted `requeued 3` and `finished 600`, the
monitor never showed fewer than 3 workers (4 while a new one had registered and the old one had not ended yet), and the
client ended with `summary submitted=600 done=600 failed=0 duplicates=0` after 10.3 s.

A single broker is replaced by a restart with its journal (8.2): stop it (it drains, see 8.1), start the new version
with the same `--journal`; the unfinished jobs are queued again and the workers and clients reconnect by themselves.
A pair is replaced without a pause of the service: restart the passive broker with the new version and wait for its
`PASSIVE` line, stop the active one, which drains and ends; the passive one becomes `ACTIVE` at the first client
request, the clients resubmit their unfinished jobs under the same job ids (8.3) and the workers fail over by their
`--brokers` lists; then start the stopped one with the new version, it comes back as `PASSIVE` (8.3).

### 8.10 A slow client, a dead worker, failing authentication and a full disk

**A slow client.** A client that reads its results slowly never stalls the broker: a result that it can not take
(`unroutable`) stays with its job for `RESULT_RETENTION_PERIOD_MSEC` (60 s) and goes out at the next message of that
client, and a chunked result moves under the credit of the client (8 chunks first, 4 more per 4 taken), so a slow
reader holds at most its window in memory. A client that is away for longer than the retention gets its job again only
by submitting it again.

**A dead worker.** `suspect_workers` rises after one silent heartbeat, `expired_workers` after three (3 s), and the log
says `Broker broker expired the worker w2, requeued 3 jobs`. The jobs run again on the other workers; nothing needs to
be done for them. Start a worker for the service; one that crashes again and again on one job leaves that job in the
dead letters after 3 attempts (L076). A worker that loses the broker reconnects with bounded retries and ends with exit
code 1 and its `RetryReport` when they run out.

**Failing authentication.**

| Symptom | Cause | Action |
|---|---|---|
| `zap_denied` rises, the peer gets no answer, a worker ends with its retry report | the key of the peer is not in `jobq-policy.txt`, or the broker runs a policy from before the line was added | add the line and the `.key` file and restart the broker: it reads the policy at its start |
| the same, and `zap_denied` stays flat | the peer holds a `broker.key` that is not the key of the broker: the CURVE handshake fails before ZAP | give the peer the current `broker.key` |
| the worker gets `DISCONNECT NOT_AUTHORISED` and exits with 1, `refused_workers` rises | the key may not serve the service of `--service`, or another key holds the worker name | the services of its policy line; another `--name` |
| the client gets `NOT_AUTHORISED` for a job | the key may not use the service | the services of its policy line |

**A full disk.** The broker writes every accepted job to its journal before it answers. A write or a flush that fails
stops the broker with the warning `Broker broker can not write its journal and stops` (or `can not flush`) and exit code
1, so a job is never answered `ACCEPTED` without its record. The clients get no answer; they fail over to the backup of
a pair after their silence timeout and resubmit under the same job ids, and a single broker gets the resubmissions when
it is back within the timeout of the client. Free the disk, start the broker with the same journal: it replays the
records and cuts a torn last record. The journal compacts itself after `JOURNAL_COMPACTION_RECORD_COUNT` (100000)
records; keep it on a file system with room for that many. A compaction that leaves the journal closed stops the broker.

### 8.11 Queue depth

A draft API build (`tools/run_draft_api_test.sh --build-dir build-drafts`) gives the broker a probe of its worker
queues (L128). `netcom_jobq_broker --queue-probe` hands the broker a `WorkerQueueProbe`, and
`netcom_jobq_monitor --queues` prints its rows as two tables under the counters. A stable build has neither option and
refuses them as unknown options; without them the output of both programs is the same as before.

The probe reads two things that the draft API of libzmq has and cppzmq 4.11.0 does not wrap:

- `zmq_socket_get_peer_state` on the worker ROUTER gives, per routing id, `ZMQ_POLLOUT` while the pipe of the worker
  takes one more message. Before every job that it sends, the broker asks the probe; it passes a worker without
  `ZMQ_POLLOUT` over and takes the next one with credit. Column `skipped` counts these times, not jobs: one job can pass
  a worker over once per credit. An unknown routing id counts as writable, so the send reports it as before.
- A versioned monitor (`transport/PipeStatsMonitor`, version 2, a PAIR on `inproc://<name>.pipes`) answers
  `zmq_socket_monitor_pipes_stats` with one `ZMQ_EVENT_PIPES_STATS` per pipe: the messages queued out and in, named by
  the endpoint of the peer. The answers are commands that the socket handles only when it is used, so the probe reads
  `ZMQ_EVENTS` of the worker socket before it reads the monitor, and asks again every `QUEUE_PROBE_PERIOD_MSEC` (100
  ms).

cppzmq 4.11.0 wraps the draft sockets, groups and poller, but neither of these two calls, so the probe uses the C API.

Asking has a trap in libzmq 4.3.5: `zmq_socket_monitor_pipes_stats` writes to the other end of every pipe, also of a
pipe that is ending and whose other end the I/O thread freed already. A broker that asked every 100 ms without care
crashed after 69 to 295 workers had connected and left. libzmq reports `ZMQ_EVENT_DISCONNECTED` before it ends the pipe,
so the probe reads the events first and waits one period after a disconnect before it asks again; while workers leave
more often than every 100 ms the pipe table stands still. Two cases stay open: a pipe whose last messages the broker
reads later than that period ends later too, and a peer on inproc reports no disconnect. Use the probe to look at a
broker with workers of your own over TCP, not on an endpoint that strangers reach.

Two more parts of the draft API that touch a worker connection are not in jobq, the tests show them at the API:
`ZMQ_METADATA` sends a property such as `X-Capacity` in the handshake (`[testMetadata]` of
`tests/test_DraftIntrospection.cpp`; a jobq worker announces its credit in `READY`), and `ZMQ_ZAP_ENFORCE_DOMAIN` makes
a socket with a ZAP domain refuse every peer while no ZAP handler runs (`[testZapEnforceDomain]`).

libzmq names a peer of a ROUTER by its routing id in the peer state and by its endpoint in the monitor, never by
both, so the worker table and the pipe table are apart. The broker itself adds the jobs in flight of every worker, the
credit that the worker holds. One publication of the run below:

```
worker   in flight  writable  skipped
-------  ---------  --------  -------
depth-1          4         1        0
depth-2          4         1        0
depth-3          0         1        0
depth-4          1         1        0
pipe             queued out  queued in
---------------  ----------  ---------
127.0.0.1:49848         252        252
127.0.0.1:49852         253        250
127.0.0.1:49864         251        252
127.0.0.1:49874           7          4
```

The pipe counts are not the messages that wait in the pipe: they are the accounting of the high water mark, the
messages written minus the reads that the reader last reported, and the reader reports its reads every low water mark,
(HWM + 1) / 2 = 500 messages at the default `ZMQ_SNDHWM` of 1000. They climb to about 500 and fall back, while the
worker behind the pipe never holds more than its credit. The peer state is the same accounting against the high water
mark, so a worker that reads keeps `ZMQ_POLLOUT` at the default mark.

`tests/e2e/jobq_queue_depth_test.sh build-drafts --workers 4 --slow 1 --jobs 2000 --seed 1` runs four `burn` workers
with a credit of 4, of which the first burns every job for 30 s and the others for 20 ms, and checks that the slow
worker holds its whole credit in publications where the fast ones hold none and that the broker ends with 0 at the end;
`--csv FILE` writes the depth per worker of every publication. On the machine above (Debug, g++ 7) the run took 33 s:
2000 jobs done, the slow worker at 4 in flight in 29 of the 32 publications, 19 publications with the slow worker full
and the fast ones idle, the pipe counts at most 466 queued out, and 0 skips. Over TCP with credit the peer state stays
writable: the skip guards a worker whose pipe fills, for example a credit above a small `ZMQ_SNDHWM`. Two tests show the
skip: `[getWorkerWritable]` of `tests/test_WorkerQueueProbe.cpp` on inproc at `ZMQ_SNDHWM` 2 with a peer that reads
nothing, where the third job is the last one that the peer state lets out, and `[testFullWorker]` of
`tests/test_Broker.cpp`, where the free worker gets every job past a full one.

The rows of the probe travel in the statistics message, five per worker over TCP. The 65536 bytes of a message hold them
for about 500 workers with names of 6 characters. Beyond that the broker warns once and publishes the counters and the
services without the rows.
