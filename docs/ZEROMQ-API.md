# ZeroMQ API coverage

One row for each stable and deprecated item of `zmq.h` (libzmq 4.3.5) and of cppzmq 4.11.0 (`zmq.hpp`, `zmq_addon.hpp`).
Every stable row names the Catch2 tag of the tests that use the item, the lecture that teaches it and the example that shows it.
The checker `tools/check_api_coverage.py` reads this file; draft items are not covered here.

## Version, capabilities, errors, Z85, CURVE keys, atomic counters, stopwatch, threads

| Item | Status | Test tag | Lecture | Example |
|------|--------|----------|---------|---------|
| `EADDRINUSE` | stable | `[ApiUtilities]` | L010 | 03 |
| `EADDRNOTAVAIL` | stable | `[ApiUtilities]` | L010 | - |
| `EAFNOSUPPORT` | stable | `[ApiUtilities]` | L010 | - |
| `ECONNABORTED` | stable | `[ApiUtilities]` | L010 | - |
| `ECONNREFUSED` | stable | `[ApiUtilities]` | L010 | - |
| `ECONNRESET` | stable | `[ApiUtilities]` | L010 | - |
| `EFSM` | stable | `[ApiUtilities]` | L010 | - |
| `EHOSTUNREACH` | stable | `[ApiUtilities]` | L010 | - |
| `EINPROGRESS` | stable | `[ApiUtilities]` | L010 | - |
| `EMSGSIZE` | stable | `[ApiUtilities]` | L010 | - |
| `EMTHREAD` | stable | `[ApiUtilities]` | L010 | - |
| `ENETDOWN` | stable | `[ApiUtilities]` | L010 | - |
| `ENETRESET` | stable | `[ApiUtilities]` | L010 | - |
| `ENETUNREACH` | stable | `[ApiUtilities]` | L010 | - |
| `ENOBUFS` | stable | `[ApiUtilities]` | L010 | - |
| `ENOCOMPATPROTO` | stable | `[ApiUtilities]` | L010 | - |
| `ENOTCONN` | stable | `[ApiUtilities]` | L010 | - |
| `ENOTSOCK` | stable | `[ApiUtilities]` | L010 | - |
| `ENOTSUP` | stable | `[ApiUtilities]` | L010 | - |
| `EPROTONOSUPPORT` | stable | `[ApiUtilities]` | L010 | 02 |
| `ETERM` | stable | `[ApiUtilities]` | L010 | 03 |
| `ETIMEDOUT` | stable | `[ApiUtilities]` | L010 | - |
| `ZMQ_HAS_CAPABILITIES` | stable | `[ApiUtilities]` | L010 | - |
| `ZMQ_MAKE_VERSION` | stable | `[ApiUtilities]` | L010 | - |
| `ZMQ_VERSION` | stable | `[ApiUtilities]` | L010 | - |
| `ZMQ_VERSION_MAJOR` | stable | `[ApiUtilities]` | L010 | - |
| `ZMQ_VERSION_MINOR` | stable | `[ApiUtilities]` | L010 | - |
| `ZMQ_VERSION_PATCH` | stable | `[ApiUtilities]` | L010 | - |
| `zmq_atomic_counter_dec` | stable | `[ApiUtilities]` | L010 | - |
| `zmq_atomic_counter_destroy` | stable | `[ApiUtilities]` | L010 | - |
| `zmq_atomic_counter_inc` | stable | `[ApiUtilities]` | L010 | - |
| `zmq_atomic_counter_new` | stable | `[ApiUtilities]` | L010 | - |
| `zmq_atomic_counter_set` | stable | `[ApiUtilities]` | L010 | - |
| `zmq_atomic_counter_value` | stable | `[ApiUtilities]` | L010 | - |
| `zmq_curve_keypair` | stable | `[ApiUtilities]` | L010 | - |
| `zmq_curve_public` | stable | `[ApiUtilities]` | L010 | - |
| `zmq_errno` | stable | `[ApiUtilities]` | L010 | 01 |
| `zmq_has` | stable | `[ApiUtilities]` | L010 | - |
| `zmq_sleep` | stable | `[ApiUtilities]` | L010 | - |
| `zmq_stopwatch_intermediate` | stable | `[ApiUtilities]` | L010 | - |
| `zmq_stopwatch_start` | stable | `[ApiUtilities]` | L010 | - |
| `zmq_stopwatch_stop` | stable | `[ApiUtilities]` | L010 | - |
| `zmq_strerror` | stable | `[ApiUtilities]` | L010 | 01 |
| `zmq_thread_fn` | stable | `[ApiUtilities]` | L010 | - |
| `zmq_threadclose` | stable | `[ApiUtilities]` | L010 | - |
| `zmq_threadstart` | stable | `[ApiUtilities]` | L010 | - |
| `zmq_version` | stable | `[ApiUtilities]` | L010 | - |
| `zmq_z85_decode` | stable | `[ApiUtilities]` | L010 | - |
| `zmq_z85_encode` | stable | `[ApiUtilities]` | L010 | - |
| `CPPZMQ_VERSION` | stable | `[ApiUtilities]` | L010 | - |
| `CPPZMQ_VERSION_MAJOR` | stable | `[ApiUtilities]` | L010 | - |
| `CPPZMQ_VERSION_MINOR` | stable | `[ApiUtilities]` | L010 | - |
| `CPPZMQ_VERSION_PATCH` | stable | `[ApiUtilities]` | L010 | - |
| `error_t` | stable | `[ApiUtilities]` | L010 | 02 |
| `version` | stable | `[ApiUtilities]` | L010 | - |

## Context and sockets

| Item | Status | Test tag | Lecture | Example |
|------|--------|----------|---------|---------|
| `ZMQ_BLOCKY` | stable | `[ApiContext]` | L011 | 03 |
| `ZMQ_IO_THREADS` | stable | `[ApiContext]` | L011 | 03 |
| `ZMQ_IO_THREADS_DFLT` | stable | `[ApiContext]` | L011 | 03 |
| `ZMQ_MAX_MSGSZ` | stable | `[ApiContext]` | L011 | 03 |
| `ZMQ_MAX_SOCKETS` | stable | `[ApiContext]` | L011 | 03 |
| `ZMQ_MAX_SOCKETS_DFLT` | stable | `[ApiContext]` | L011 | 03 |
| `ZMQ_MSG_T_SIZE` | stable | `[ApiContext]` | L011 | 03 |
| `ZMQ_SOCKET_LIMIT` | stable | `[ApiContext]` | L011 | 03 |
| `ZMQ_THREAD_AFFINITY_CPU_ADD` | stable | `[ApiContext]` | L011 | 03 |
| `ZMQ_THREAD_AFFINITY_CPU_REMOVE` | stable | `[ApiContext]` | L011 | 03 |
| `ZMQ_THREAD_NAME_PREFIX` | stable | `[ApiContext]` | L011 | 03 |
| `ZMQ_THREAD_PRIORITY` | stable | `[ApiContext]` | L011 | 03 |
| `ZMQ_THREAD_PRIORITY_DFLT` | stable | `[ApiContext]` | L011 | 03 |
| `ZMQ_THREAD_SCHED_POLICY` | stable | `[ApiContext]` | L011 | 03 |
| `ZMQ_THREAD_SCHED_POLICY_DFLT` | stable | `[ApiContext]` | L011 | 03 |
| `zmq_close` | stable | `[ApiContext]` | L011 | 03 |
| `zmq_ctx_get` | stable | `[ApiContext]` | L011 | 03 |
| `zmq_ctx_new` | stable | `[ApiContext]` | L011 | 03 |
| `zmq_ctx_set` | stable | `[ApiContext]` | L011 | 03 |
| `zmq_ctx_shutdown` | stable | `[ApiContext]` | L011 | 03 |
| `zmq_ctx_term` | stable | `[ApiContext]` | L011 | 03 |
| `zmq_socket` | stable | `[ApiContext]` | L011 | 03 |
| `context_t` | stable | `[ApiContext]` | L011 | 03 |
| `ctxopt` | stable | `[ApiContext]` | L011 | 03 |
| `socket_t` | stable | `[ApiContext]` | L011 | 03 |
| `socket_type` | stable | `[ApiContext]` | L011 | 03 |

## Messages and buffers

| Item | Status | Test tag | Lecture | Example |
|------|--------|----------|---------|---------|
| `ZMQ_DONTWAIT` | stable | `[ApiMessage]` | L012 | 04 |
| `ZMQ_GROUP_MAX_LENGTH` | stable | `[ApiMessage]` | L012 | 04 |
| `ZMQ_MORE` | stable | `[ApiMessage]` | L012 | 04 |
| `ZMQ_SHARED` | stable | `[ApiMessage]` | L012 | 04 |
| `ZMQ_SNDMORE` | stable | `[ApiMessage]` | L012 | 04 |
| `zmq_fd_t` | stable | `[ApiMessage]` | L012 | 04 |
| `zmq_free_fn` | stable | `[ApiMessage]` | L012 | 04 |
| `zmq_msg_close` | stable | `[ApiMessage]` | L012 | 04 |
| `zmq_msg_copy` | stable | `[ApiMessage]` | L012 | 04 |
| `zmq_msg_data` | stable | `[ApiMessage]` | L012 | 04 |
| `zmq_msg_get` | stable | `[ApiMessage]` | L012 | 04 |
| `zmq_msg_gets` | stable | `[ApiMessage]` | L012 | 04 |
| `zmq_msg_init` | stable | `[ApiMessage]` | L012 | 04 |
| `zmq_msg_init_data` | stable | `[ApiMessage]` | L012 | 04 |
| `zmq_msg_init_size` | stable | `[ApiMessage]` | L012 | 04 |
| `zmq_msg_more` | stable | `[ApiMessage]` | L012 | 04 |
| `zmq_msg_move` | stable | `[ApiMessage]` | L012 | 04 |
| `zmq_msg_recv` | stable | `[ApiMessage]` | L012 | 04 |
| `zmq_msg_send` | stable | `[ApiMessage]` | L012 | 04 |
| `zmq_msg_set` | stable | `[ApiMessage]` | L012 | 04 |
| `zmq_msg_size` | stable | `[ApiMessage]` | L012 | 04 |
| `zmq_msg_t` | stable | `[ApiMessage]` | L012 | 04 |
| `zmq_recv` | stable | `[ApiMessage]` | L012 | 04 |
| `zmq_send` | stable | `[ApiMessage]` | L012 | 04 |
| `zmq_send_const` | stable | `[ApiMessage]` | L012 | 04 |
| `buffer` | stable | `[ApiMessage]` | L012 | 04 |
| `const_buffer` | stable | `[ApiMessage]` | L012 | 04 |
| `fd_t` | stable | `[ApiMessage]` | L012 | 04 |
| `free_fn` | stable | `[ApiMessage]` | L012 | 04 |
| `from_handle` | stable | `[ApiMessage]` | L012 | 04 |
| `literals::operator""_zbuf` | stable | `[ApiMessage]` | L012 | 04 |
| `message_t` | stable | `[ApiMessage]` | L012 | 04 |
| `mutable_buffer` | stable | `[ApiMessage]` | L012 | 04 |
| `recv_buffer_result_t` | stable | `[ApiMessage]` | L012 | 04 |
| `recv_buffer_size` | stable | `[ApiMessage]` | L012 | 04 |
| `recv_flags` | stable | `[ApiMessage]` | L012 | 04 |
| `recv_result_t` | stable | `[ApiMessage]` | L012 | 04 |
| `send_flags` | stable | `[ApiMessage]` | L012 | 04 |
| `send_result_t` | stable | `[ApiMessage]` | L012 | 04 |
| `socket_ref` | stable | `[ApiMessage]` | L012 | 04 |
| `str_buffer` | stable | `[ApiMessage]` | L012 | 04 |
| `swap` | stable | `[ApiMessage]` | L012 | 04 |

## Transports and endpoints

| Item | Status | Test tag | Lecture | Example |
|------|--------|----------|---------|---------|

## Socket options

| Item | Status | Test tag | Lecture | Example |
|------|--------|----------|---------|---------|

## Multipart messages

| Item | Status | Test tag | Lecture | Example |
|------|--------|----------|---------|---------|

## Request and reply

| Item | Status | Test tag | Lecture | Example |
|------|--------|----------|---------|---------|

## Dealer and router

| Item | Status | Test tag | Lecture | Example |
|------|--------|----------|---------|---------|

## Publish and subscribe

| Item | Status | Test tag | Lecture | Example |
|------|--------|----------|---------|---------|

## Pipeline and pair

| Item | Status | Test tag | Lecture | Example |
|------|--------|----------|---------|---------|

## Stream sockets

| Item | Status | Test tag | Lecture | Example |
|------|--------|----------|---------|---------|

## Polling and timers

| Item | Status | Test tag | Lecture | Example |
|------|--------|----------|---------|---------|

## Socket monitor and protocol errors

| Item | Status | Test tag | Lecture | Example |
|------|--------|----------|---------|---------|

## Proxy

| Item | Status | Test tag | Lecture | Example |
|------|--------|----------|---------|---------|

## Authentication errors

| Item | Status | Test tag | Lecture | Example |
|------|--------|----------|---------|---------|

## Deprecated names

| Item | Status | Test tag | Lecture | Example |
|------|--------|----------|---------|---------|
| `ZMQ_FORWARDER` | deprecated | - | L131 | - |
| `ZMQ_QUEUE` | deprecated | - | L131 | - |
| `ZMQ_SRCFD` | deprecated | - | L131 | - |
| `ZMQ_STREAMER` | deprecated | - | L131 | - |
| `zmq_ctx_destroy` | deprecated | - | L131 | - |
| `zmq_device` | deprecated | - | L131 | - |
| `zmq_init` | deprecated | - | L131 | - |
| `zmq_recviov` | deprecated | - | L131 | - |
| `zmq_recvmsg` | deprecated | - | L131 | - |
| `zmq_sendiov` | deprecated | - | L131 | - |
| `zmq_sendmsg` | deprecated | - | L131 | - |
| `zmq_term` | deprecated | - | L131 | - |
