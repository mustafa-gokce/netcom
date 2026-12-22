# 54 Draft Poller

This example puts ZeroMQ sockets into an event loop that is not its own, the way a program with asio, libuv or Qt has
to. It uses the draft poller of the libzmq C API: `zmq_poller_new`, `zmq_poller_add`, `zmq_poller_wait` and
`zmq_poller_wait_all` for sockets, `zmq_poller_add_fd` for a raw descriptor beside them, and `zmq_poller_fd`, the one
descriptor for the thread-safe sockets. It also waits with `zmq_ppoll` and a signal mask, and copies a buffer into a
message with `zmq_msg_init_buffer`. Every call is a draft call of libzmq 4.3.5, so the example is built only with the
draft API. Like example 01 it calls the C API from C++. The program checks itself: every `PASS` line is a step that
behaved as expected, a `FAIL` line is one that did not, and the exit code is `1` when there is at least one `FAIL`.

## What you will learn

- How the draft poller differs from `zmq_poll` (L025): items are added once instead of passed on every call, each
  carries its user data, and a wait returns one event or fills an array with `zmq_poller_wait_all`.
- How a raw descriptor, here a listening TCP socket, is watched beside the sockets.
- Why `zmq_poller_fd` exists only for a poller with a thread-safe socket (`CLIENT`, `SERVER`, `RADIO`, `DISH`), and why
  its descriptor is a wake-up hint that a drain with `zmq_poller_wait(0)` must follow.
- What `zmq_ppoll` adds to `zmq_poll`: a signal mask for the time of the wait, and why Windows refuses it.

## Before you start

1. Watch lecture L127 "The draft poller in C: wait, the poller fd, raw descriptors and ppoll" (section S024).
2. Install the build tools once: `sudo apt install build-essential cmake ninja-build python3 git curl`.
3. Open a terminal and go to the source directory of netcom, the directory that holds `CMakeLists.txt`.
4. If you cloned the repository just now, fetch its submodules once: `git submodule update --init --recursive`
5. Build the draft API build once: `tools/run_draft_api_test.sh --build-dir build-drafts`. The script sets
   `NETCOM_TEST_DRAFT_API=ON` for CMake; a later `cmake --build build-drafts` needs the same variable in its
   environment, because CMake reads it again whenever it configures.
6. The program of this example is `build-drafts/netcom_example_54_draft_poller`.

## Step 1: Run the example

Run `build-drafts/netcom_example_54_draft_poller`:

```
PASS zmq_poller_add and zmq_poller_add_fd: size 2
PASS zmq_poller_wait_all: 2 ready (server, listening socket)
PASS zmq_poller_modify_fd 0, zmq_poller_wait: the server alone, it reads job
PASS zmq_poller_remove and zmq_poller_remove_fd: size 0, a wait gives Resource temporarily unavailable
PASS zmq_poller_fd with a DEALER only: Invalid argument
PASS zmq_poller_fd with a SERVER: a descriptor
PASS message 1: the outer wait gave 0 (revents 0), the drain read 1
PASS message 2: the outer wait gave 1 (revents 1), the drain read 1
PASS message 3: the outer wait gave 1 (revents 1), the drain read 1
PASS zmq_ppoll with SIGUSR1 pending: -1 Interrupted system call, the handler ran: yes
PASS zmq_msg_init_buffer: the message holds abc after the buffer became xbc
every step behaved as expected
```

## Step 2: Add, wait and remove

Open `examples/54_draft_poller.cpp` and find `// the poller watches the server and the raw descriptor`. A
`SERVER` and a listening TCP socket of `ListeningSocket` go into one poller, each with a pointer to its name as user
data. A message from the `CLIENT` makes the server ready; a `DEALER` that connects to the listening port puts a
connection into its backlog and makes the descriptor readable. `zmq_poller_wait_all` reports both in one call, and the
user data tells the loop which is which without a search. The TCP connection needs a moment, so the step waits again
until both are ready.

`zmq_poller_modify_fd` with the events `0` keeps the descriptor in the poller but stops its events: the next
`zmq_poller_wait` reports the server alone. After `zmq_poller_remove` and `zmq_poller_remove_fd` the poller is empty
and a wait with a timeout of `0` gives `EAGAIN`.

## Step 3: Wait in an outer loop

Find `// the outer loop waits on the descriptor`. An event loop of another library waits on descriptors, not on
sockets. `zmq_poller_fd` gives it one descriptor for the thread-safe sockets of the poller; watch the `ZMQ_FD` of a
classic socket and a raw descriptor yourself. With a `DEALER` alone the call fails with `EINVAL`, with the `SERVER` it
succeeds.

The descriptor is a hint, not a count. The first message of a new pipe did not make it readable: the outer wait gave
`0` after its timeout, and only `zmq_poller_wait` with a timeout of `0` found the message. After that drain every new
message woke the outer wait with `revents 1`. The rule of the loop is therefore: after every wake-up, and once before
the first wait, call `zmq_poller_wait(poller, &event, 0)` until it gives `EAGAIN`. The outer wait of the example is
`zmq_poll` with a raw descriptor item, which works on Linux and on Windows alike; asio, libuv or Qt would watch the
same descriptor.

## Step 4: Wait with a signal mask

Find `// the mask unblocks the signal during the wait`. `PendingSignal` of `apps/common` installs a handler of
`SIGUSR1`, blocks the signal and raises it, so it stays pending. Its `wait()` calls `zmq_ppoll` with an empty mask:
for the time of the wait the signal is unblocked, the handler runs and the wait ends with `-1` and `EINTR`. A plain
`zmq_poll` could not do that without a race between the unblock and the wait. Windows has no signal masks:
there `zmq_ppoll` gives `-1` with `ENOTSUP`, and the step prints that line instead.

## Step 5: Copy a buffer into a message

Find `// the message copies the bytes`. `zmq_msg_init_buffer` creates a message of the size of the buffer and copies
the bytes, in one call instead of `zmq_msg_init_size` and `memcpy`. A later change of the buffer stays outside the
message.

## Step 6: Ask for the usage

Run `build-drafts/netcom_example_54_draft_poller --help`. It prints the usage on the standard output and ends with
the exit code `0`:

```
usage: netcom_example_54_draft_poller [options]
  --help        print this usage text and exit
  --messages N  messages that wake the outer loop, one at a time (1 to 100, default 3)
```

An unknown option or argument prints its reason and the same usage on the standard error and ends with the exit code
`64`.

## Try it yourself

1. Run the example with `--messages 10`: does any message after the first one miss its wake-up?
2. Send two messages before the outer wait: how many does one drain read?
3. Remove the drain loop and keep only the outer wait: which message is the loop late for?

## Where this is used

- `tests/test_DraftPoller.cpp`: every `zmq_poller_*` call and its errors, the hint rule of `zmq_poller_fd`,
  `zmq_ppoll` with a pending signal, `poller_t` and `active_poller_t` of cppzmq with the event flags, and
  `zmq_msg_init_buffer`.
- `apps/common/src/posix/PendingSignal.cpp`: the pending signal and the wait of `zmq_ppoll`, a draft API source.
- Lecture: L127 (the draft poller in C).
