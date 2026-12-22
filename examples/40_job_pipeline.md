# 40 Job Pipeline

This example is the baseline of the job broker: a job farm on PUSH and PULL in one process. A ventilator pushes jobs to worker threads, optionally through a PULL to PUSH streamer, and the workers push their results to a sink. The same jobs then run again behind a ready queue on ROUTER and DEALER sockets, the broker of the case study in miniature. The program prints the makespan, the time from the first job to the last result, and the jobs of every worker, so you can see what blind round robin does with skewed jobs and a slow worker. It also hangs one worker on purpose, to show what a farm without failure detection loses, and it shows what a full queue does to a PUSH and to a PUB. The program checks itself: every `PASS` line is a step that behaved as expected, a `FAIL` line is one that did not, and the exit code is `1` when there is at least one `FAIL`. `tools/run_examples.sh` runs it in every CI build, so it is also the test of this topic.

## What you will learn

- How PUSH deals jobs in turn to its peers without knowing whether a worker is busy, and why a slow worker then holds jobs that idle workers could run.
- How skewed job durations stretch the makespan of a round-robin farm.
- Why a PUSH socket blocks at its high-water mark where a PUB socket would drop.
- What the baseline lacks: feedback from the workers, failure detection and retries, the reasons for the broker of the case study.

## Before you start

1. Watch lecture L072 "Baseline: a PUSH/PULL job farm, and why blind round-robin fails" (section S016).
2. Install the build tools once: `sudo apt install build-essential cmake ninja-build python3 git`. The steps of README.md, section "Building the project", also cover Windows with MinGW.
3. Open a terminal and go to the source directory of netcom, the directory that holds `CMakeLists.txt`.
4. If you cloned the repository just now, fetch its submodules once: `git submodule update --init --recursive`
5. Configure the build: `cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Debug`
6. Build every program: `cmake --build build`
7. The program of this example is `build/netcom_example_40_job_pipeline`.

To build only this example, run `cmake --build build --target netcom_example_40_job_pipeline`.

## Run it

```
./build/netcom_example_40_job_pipeline --workers 4 --jobs 400 --skew 0.2
./build/netcom_example_40_job_pipeline --workers 4 --jobs 400 --slow-worker
```

## Step 1: Read the plan

Open `examples/40_job_pipeline.cpp` and find `// the plan: the busy time of every job`. The program turns the options into a `MockFarmPlan`: one busy time per job, in milliseconds. `--ms` is the busy time of a normal job. `--skew 0.2` makes every fifth job take ten times as long, spread evenly over the job numbers by `getLongJob()`, so a run is the same every time. `--slow-worker` makes the first worker ten times slower than the others. The sleep in a worker stands for the work, a worker is never really busy, so the program runs the same on a loaded computer.

## Step 2: Read the round robin farm

Find `// the streamer is a proxy from a PULL to a PUSH` and `// open the ventilator, the sink and the controller`. The ventilator is a PUSH socket that binds. Every worker thread opens a PULL socket and connects, a second PUSH socket that connects to the sink, and a SUB socket that connects to the controller, a PUB socket of the sink. Each thread opens its own sockets, because a socket belongs to the thread that opened it. With `--streamer` the jobs pass a `Proxy` from a PULL to a PUSH, the streamer of lecture L018, and the ventilator and the workers connect to its two sides.

Find `// wait until every worker reported that it is connected`. A worker sends `READY` to the sink when its sockets are connected. PUSH deals the jobs in turn to the connections that it has, so the program waits for all of them before it sends the first job, or the first workers would take more than their share.

Find `// the sink sends KILL`. When the last result arrived, the sink publishes `KILL` on the controller, and every worker polls its job socket and the kill signal together and ends when `KILL` arrives, the kill signal of the task farm in the guide. The worker subscribes before it sends `READY`, so the subscription is in place when the sink sends. The line `PASS the KILL of the sink stopped every worker` counts the workers that ended on it.

Find `// push the jobs that the queues take`. This is the loop of the ventilator. `trySendTexts()` sends without waiting, and `WOULD_BLOCK` says that the queue of every worker is full, which is the high-water mark at work. The program counts these blocked sends and prints them, then it polls the sink for results until the queues have room. The ventilator never stops collecting results, or the workers would block on their result queues while it blocks on its job queue.

PUSH knows nothing of its workers. It does not ask whether a worker is busy, it only looks at the queue of the next connection in turn. With the default high-water mark of 1000 every queue takes every job of a small run, so each of 4 workers gets exactly a quarter of the jobs, a slow worker included.

## Step 3: Run the slow worker

Run `build/netcom_example_40_job_pipeline --workers 4 --jobs 400 --slow-worker 2>/dev/null`. In the round robin run all 4 workers get 100 jobs. The slow worker needs 100 times 50 ms, so the farm needs 5 seconds, 10 times the 0.5 seconds of the other three, while three workers idle. The makespan is the time of the slowest queue, not the average. The line `PASS round robin dealt every worker the same share, a slow one included` is the proof that nothing in the farm looked at the speed of a worker.

## Step 4: Read the ready queue

Find `// the broker binds a ROUTER where the workers connect their DEALERs`. The broker is a ROUTER, every worker a DEALER with a routing id of its own. A worker sends `READY` first and `RESULT` after every job. Find `// hand a job to the worker that waited longest`: the broker keeps a queue of the workers that asked and gives the next job to the one at the front, so a result puts its worker at the back. This is the least recently used queue of lecture L044 and of the broker core of L073, and a job goes only to a worker that is free. A slow worker asks less often and gets fewer jobs: in the run above the slow worker ran 14 jobs and the others 128 or 129, and the makespan fell from 5 seconds to 0.7 seconds. The ready queue is feedback from the workers, which PUSH lacks.

## Step 5: Read the hung worker

Find `// a worker that hangs`. The last worker connects and then does nothing, like a process that hangs or a computer that lost its network. Round robin goes on dealing it jobs: a quarter of all jobs wait in its queue and never come back. Nobody notices. The farm only stops waiting, because the program waits for the longest job plus half a second without a result and then gives up. The `KILL` of the sink stops the other workers, but not the hung one, which reads nothing: the program ends it with a flag that the thread checks, and a real farm needs the operating system to kill such a process. The ready queue loses exactly one job, the one it handed to the hung worker, because it never gives a second job to a worker that did not ask. The case study does better than either: its broker sends heartbeats, expires the worker after three silent periods and queues its job again (lecture L075).

## Step 6: Read the full queue

Find `// a full queue blocks a PUSH and makes a PUB drop`. Two sockets with a queue of ten messages on both sides face a peer that never reads. The PUSH takes about twenty messages, ten from its own queue and ten from the queue of the peer, and then `send` would block: the sender finds out and nothing is lost. When the worker reads at last, `getDrainedCount()` finds every message that the PUSH took, which is what the check counts. The PUB takes all fifty messages and the subscriber holds about twenty: the rest was dropped without a word. The first is backpressure, the second is the contract of publish and subscribe. A job farm needs the first.

## Step 7: Run the program

Run `build/netcom_example_40_job_pipeline --workers 4 --jobs 400 --slow-worker 2>/dev/null`. The lines that the program prints to standard output on the computer of the author (Intel Core i7-12700H, Linux 5.15, a Debug build) are:

```
farm of 4 workers and 400 jobs of 5 ms, skew 0, slow worker yes, streamer no, high-water mark 1000
round robin, PUSH to PULL: makespan 5012 ms
  worker 0 ran 100 jobs
  worker 1 ran 100 jobs
  worker 2 ran 100 jobs
  worker 3 ran 100 jobs
PASS round robin ran every job once
PASS the KILL of the sink stopped every worker
PASS round robin dealt every worker the same share, a slow one included
ready queue, ROUTER and DEALER: makespan 702 ms
  worker 0 ran 14 jobs
  worker 1 ran 129 jobs
  worker 2 ran 128 jobs
  worker 3 ran 129 jobs
PASS the ready queue ran every job once
PASS the ready queue gave the slow worker fewer jobs than a fast one
PASS the ready queue finished before round robin

now the last worker hangs after it connected, nobody tells the farm
  round robin lost 100 of 400 jobs in the queue of the hung worker
  ready queue lost 1 of 400 jobs, the one it had handed over
PASS round robin stalled with the whole share of the hung worker lost
PASS the KILL of the sink stopped every worker but the hung one
PASS the ready queue stalled with the one job of the hung worker lost

a PUSH to a worker that does not read took 20 jobs and then blocked, the worker got 20 when it read at last
a PUB to a subscriber that does not read sent 50 messages and the subscriber got 19
PASS PUSH blocked at the high-water mark and lost nothing
PASS PUB never blocked and dropped what the subscriber could not hold
every step behaved as expected
```

The makespans are measurements, they differ from run to run by a few milliseconds, and so do the counts of the ready queue. The log lines of the sockets go to standard error, so `2>/dev/null` leaves only these lines. Then run `echo $?`. It prints `0`.

## Step 8: Ask for the usage

Run `build/netcom_example_40_job_pipeline --help`. It prints the usage on the standard output and ends with the exit code `0`. A value outside its range, an unknown option or a skew that is not a number from 0 to 1 prints its reason and the usage on the standard error and ends with the exit code `64`.

## Try it yourself

1. Run `--workers 4 --jobs 400 --skew 0.2`. Every fifth job takes 50 ms. The two farms are about equally fast (1.4 seconds each): the long jobs fall on different workers in turn, and the skew alone does not hurt a round robin farm as much as a slow worker does. Change it to `--workers 5`: every long job now falls on the same worker, because 5 workers and a long job in every 5th place agree. Round robin needs 4.0 seconds and the ready queue 1.2 seconds.
2. Run `--workers 2 --jobs 60 --hwm 3 --slow-worker --ms 3`. The queues are small now and the ventilator prints how often it found a full queue. Round robin gets help from the full queue of the slow worker: PUSH skips a connection whose queue is full and gives the job to the next one, so the makespan is 272 ms where equal shares would need about 900 ms. The high-water mark is feedback by accident, and it costs the ventilator its freedom: it blocks. The ready queue still wins with 182 ms.
3. Add `--streamer`. The jobs pass one more hop, and the check about equal shares leaves the output, because the queues of the streamer take part in the dealing. A slow worker still holds its half of the jobs: the makespan of round robin stays near 1 second where the ready queue needs about 0.2 seconds.
4. Run `--jobs 4 --workers 4`. With one job per worker the hung worker still gets one, and the lost counts stay `1` and `1`.

## Where this is used

- `apps/jobq/include/Broker.h`: the ready queue of this program is the `WorkerSelector` of the broker, with credit, heartbeats and retries added.
- `tests/test_Broker.cpp` and `tests/test_Worker.cpp`: the same READY, JOB and RESULT exchange as tests.
- `tools/run_load_test.sh jobq`: measures the strategies on the real broker with skewed jobs, lecture L078.
- Lectures: L072 (this example), L073 (the broker core), L075 (liveness) and L078.
