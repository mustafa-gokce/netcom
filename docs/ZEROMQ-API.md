# ZeroMQ API coverage

One row for each stable and deprecated item of `zmq.h` (libzmq 4.3.5) and of cppzmq 4.11.0 (`zmq.hpp`, `zmq_addon.hpp`).
Every stable row names the Catch2 tag of the tests that use the item, the lecture that teaches it and the example that shows it.
The checker `tools/check_api_coverage.py` reads this file; draft items are not covered here.

## Version, capabilities, errors, Z85, CURVE keys, atomic counters, stopwatch, threads

| Item | Status | Test tag | Lecture | Example |
|------|--------|----------|---------|---------|
| `EADDRINUSE` | stable | `[ApiUtilities]` | L010 | - |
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
| `ETERM` | stable | `[ApiUtilities]` | L010 | - |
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

## Messages and buffers

| Item | Status | Test tag | Lecture | Example |
|------|--------|----------|---------|---------|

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
