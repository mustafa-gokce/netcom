# The load driver of the ledger

`netcom_ledger_load` is the load driver of case study 1. It runs the ledger servers in its own process, drives them
with client threads that each own a `LedgerClient`, checks the invariants of the study at the end of every case and
prints the lines that `tools/load_report.py` reads. `tools/run_load_test.sh ledger --size smoke|full|soak` starts it,
adds the machine lines and the resident memory of the process and prints the summary. Lecture L067 builds it.

## Run it

```
tools/run_load_test.sh ledger --size smoke --build-dir build
build/netcom_ledger_load --size full --shards 1,2 --workers 1,2,4,8 --synchronous full,normal --seed 7
```

`tools/run_load_test.sh` takes the study, the size and the seed only; the lists of shards, workers and synchronous
modes go to the driver itself, as in the second line, and the `full` size already holds the lists of that line.

The servers are `LedgerServer` objects, each with a `Context` of its own because every context has one ZAP handler.
They bind `tcp://127.0.0.1:*`, so the driver needs no port and two runs never meet. The load is not secured: CURVE and
the password login are measured by `tests/e2e/ledger_curve_test.sh`, the load driver is the lab mode of the study.
Every shard has a database file `ledger-load-caseN-shardM.db` in the scratch directory, which is `--directory` or, by
default, the directory of the driver, so the files of a run land in the build directory; they are removed after the
case. The directory must exist. When it is not writable the driver warns and uses the working directory.

## The sizes

| size  | shards | workers   | synchronous | clients | transfers or time    | for                      |
|-------|--------|-----------|-------------|---------|----------------------|--------------------------|
| smoke | 1, 2   | 2         | full        | 4       | 200 per case         | a quick check by hand    |
| full  | 1, 2   | 1, 2, 4, 8| full, normal| 16      | 20000 per case       | the nightly run          |
| soak  | 1      | 4         | full        | 16      | 10 minutes           | memory and leaks         |

A case is one combination of the three lists. `--shards`, `--workers` and `--synchronous` replace a list, `--clients`
and `--transfers` replace the counts of the size. The accounts are `load-1000` and up, 100 of them, each opened with
the same deposit. Every client thread sends transfers between two accounts of one shard, with a request key of its
own, and repeats a request whose outcome is unknown with the same key up to three times, so a transfer is applied
once. The clearing service is not part of the driver; cross-shard transfers belong to the fault day.
`--seed` fixes the accounts and the amounts, so two runs send the same transfers.

## The lines

Every case ends with the four invariant lines of the study, the same words as in `docs/LEDGER.md`, and one line of the
driver:

```
invariant,ledger,money conserved,ok,2 shards, every currency sums to zero, clearing accounts sum to zero
invariant,ledger,no transfer applied twice,ok,0 requests posted more than one entry
invariant,ledger,audit chain valid,ok,2 shards, every outbox chains from the first record
invariant,ledger,no saga left open,ok,0 open sagas, 0 open holds
invariant,ledger,every transfer answered,ok,shards=2;workers=2;synchronous=full: 200 accepted, 0 refused, 0 without an answer
```

The first four come from `netcom_ledger_admin check` over the databases of the case, the last one from the clients: a
transfer without an answer after its retries fails the case. A failed line prints `FAILED` in the fourth column and
the exit code of the driver is 1.

The measurements of a case have the case as its key, `shards=S;workers=W;synchronous=M`:

```
measured,ledger,shards=2;workers=2;synchronous=full,throughput,609.6,transfers/s
measured,ledger,shards=2;workers=2;synchronous=full,p50_latency,2.148,ms
measured,ledger,shards=2;workers=2;synchronous=full,p99_latency,56.317,ms
```

Throughput is the answered transfers, accepted or refused for want of funds, divided by the time from the start of the
client threads to the end of the last one. The latencies are the time from sending a transfer to its answer, including
the retries. The injected clock of the library counts whole milliseconds, too coarse for a transfer, so the driver
measures both on `std::chrono::steady_clock` in microseconds and prints milliseconds with three decimals, like the
benchmarks of example 36. Every client thread keeps a reservoir sample of at most 10000 latencies, so a soak does not
grow its memory with every transfer. `tools/run_load_test.sh` adds the lines `machine,KEY,VALUE` and the resident memory
`measured,ledger,size=SIZE,rss_first|rss_last|rss_peak,VALUE,KiB`, and `tools/load_report.py` reads all of them.

## The report

`tools/load_report.py` prints the machine first, the invariants next and the median of every metric per case. Numbers
are never compared across machines, and a report with two machines is refused. The summary of one run is in
`load_ledger_<size>_<seed>.txt` in the build directory, and `--chart FILE` writes one row per case with the column
`study`, the case keys (`shards`, `workers`, `synchronous`, and `size` of the memory lines) and the metrics, and one row
for the memory lines, for the charts of lecture L067. A build with `-DCMAKE_BUILD_TYPE=Debug` and the sanitizers is
measured for its invariants only: its throughput says nothing about the library.

## libzmq perf tools

`tools/run_libzmq_perf.sh` (L124) measures the baseline of a host with libzmq's own tools before netcom or a tuning
knob is blamed: `local_lat` and `remote_lat`, `local_thr` and `remote_thr` in two processes for tcp and ipc, and
`inproc_lat` and `inproc_thr` in one process for inproc. It prints one CSV line per run with the host and the load
average, then the medians. The latency is half a round trip, as libzmq prints it. One host measured, 64 bytes, 10,000
round trips and 1,000,000 messages, three runs each:

| transport | ENDPOINT | load average | median latency | median throughput |
|-----------|----------|--------------|----------------|-------------------|
| tcp | `tcp://127.0.0.1:5555` | 1.37 | 17.789 us | 5,800,968 msg/s |
| ipc | `ipc://BUILD/netcom-perf.ipc` | 1.26 | 9.004 us | 5,456,698 msg/s |
| inproc | `inproc://netcom-perf` | 1.24 | 2.546 us | 5,602,931 msg/s |

Example 36 (L055) measures whole round trips of netcom's sockets in one process; its Debug build on the same host
printed a p50 of 19.8 us for tcp, 18.3 us for ipc and 7.0 us for inproc with 64 bytes and 10,000 round trips. Compare
a Release build of the example with these medians, and only numbers of one host at a similar load.
