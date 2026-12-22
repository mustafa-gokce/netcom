# ZeroMQ API coverage

One row for each stable and deprecated item of `zmq.h` (libzmq 4.3.5) and of cppzmq 4.11.0 (`zmq.hpp`, `zmq_addon.hpp`).
Every stable row names the Catch2 tag of the tests that use the item, the lecture that teaches it and the example that shows it.
The checker `tools/check_api_coverage.py` reads this file; draft items are not covered here.
From L111 on, the section "Draft API" adds the draft items that Part IV teaches, each tested by a
`tests/test_Draft*.cpp` file that builds only with the draft API of libzmq.
From L143 on, it has a row for every name that `zmq.h` declares only with the draft API, the sockets and message
calls of L107 included (`tools/check_api_coverage.py --complete-draft`).

## Version, capabilities, errors, Z85, CURVE keys, atomic counters, stopwatch, threads

| Item | Status | Test tag | Lecture | Example |
|------|--------|----------|---------|---------|
| `EADDRINUSE` | stable | `[ApiUtilities]` | L010 | 03 |
| `EADDRNOTAVAIL` | stable | `[ApiUtilities]` | L010 | - |
| `EAFNOSUPPORT` | stable | `[ApiUtilities]` | L010 | 49 |
| `ECONNABORTED` | stable | `[ApiUtilities]` | L010 | - |
| `ECONNREFUSED` | stable | `[ApiUtilities]` | L010 | - |
| `ECONNRESET` | stable | `[ApiUtilities]` | L010 | - |
| `EFSM` | stable | `[ApiUtilities]` | L010 | 07 |
| `EHOSTUNREACH` | stable | `[ApiUtilities]` | L010 | 08 |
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
| `ENOTSUP` | stable | `[ApiUtilities]` | L010 | 54 |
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
| `zmq_has` | stable | `[ApiUtilities]` | L010 | 05 |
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
| `ZMQ_IPV6` | stable | `[ApiContext]`, `[ApiOptions]` | L011 | 03 |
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
| `zmq_bind` | stable | `[ApiContext]`, `[ApiTransport]` | L011 | 03 |
| `zmq_connect` | stable | `[ApiContext]`, `[ApiTransport]` | L011 | 03 |
| `zmq_disconnect` | stable | `[ApiTransport]` | L013 | 03 |
| `zmq_unbind` | stable | `[ApiContext]`, `[ApiTransport]` | L011 | 03 |

## Socket options

| Item | Status | Test tag | Lecture | Example |
|------|--------|----------|---------|---------|
| `ZMQ_AFFINITY` | stable | `[ApiOptions]`, `[ApiContextTuning]` | L023 | 52 |
| `ZMQ_BACKLOG` | stable | `[ApiOptions]`, `[ApiTcpExtras]` | L023 | - |
| `ZMQ_BINDTODEVICE` | stable | `[ApiOptions]`, `[ApiTcpExtras]` | L013 | 50 |
| `ZMQ_CONFLATE` | stable | `[ApiOptions]` | L023 | 15 |
| `ZMQ_CONNECT_TIMEOUT` | stable | `[ApiOptions]` | L024 | 16 |
| `ZMQ_CURVE` | stable | `[ApiOptions]`, `[ApiCurve]` | L053 | - |
| `ZMQ_CURVE_PUBLICKEY` | stable | `[ApiOptions]` | L053 | - |
| `ZMQ_CURVE_SECRETKEY` | stable | `[ApiOptions]` | L053 | - |
| `ZMQ_CURVE_SERVER` | stable | `[ApiOptions]` | L053 | - |
| `ZMQ_CURVE_SERVERKEY` | stable | `[ApiOptions]` | L053 | - |
| `ZMQ_EVENTS` | stable | `[ApiOptions]` | L025 | - |
| `ZMQ_FD` | stable | `[ApiOptions]` | L025 | - |
| `ZMQ_GSSAPI` | stable | `[ApiOptions]` | L013 | - |
| `ZMQ_GSSAPI_NT_HOSTBASED` | stable | `[ApiOptions]` | L013 | - |
| `ZMQ_GSSAPI_NT_KRB5_PRINCIPAL` | stable | `[ApiOptions]` | L013 | - |
| `ZMQ_GSSAPI_NT_USER_NAME` | stable | `[ApiOptions]` | L013 | - |
| `ZMQ_GSSAPI_PLAINTEXT` | stable | `[ApiOptions]` | L013 | - |
| `ZMQ_GSSAPI_PRINCIPAL` | stable | `[ApiOptions]` | L013 | - |
| `ZMQ_GSSAPI_PRINCIPAL_NAMETYPE` | stable | `[ApiOptions]` | L013 | - |
| `ZMQ_GSSAPI_SERVER` | stable | `[ApiOptions]` | L013 | - |
| `ZMQ_GSSAPI_SERVICE_PRINCIPAL` | stable | `[ApiOptions]` | L013 | - |
| `ZMQ_GSSAPI_SERVICE_PRINCIPAL_NAMETYPE` | stable | `[ApiOptions]` | L013 | - |
| `ZMQ_HANDSHAKE_IVL` | stable | `[ApiOptions]` | L024 | 16 |
| `ZMQ_HEARTBEAT_IVL` | stable | `[ApiOptions]` | L024 | 16 |
| `ZMQ_HEARTBEAT_TIMEOUT` | stable | `[ApiOptions]` | L024 | 16 |
| `ZMQ_HEARTBEAT_TTL` | stable | `[ApiOptions]` | L024 | 16 |
| `ZMQ_IMMEDIATE` | stable | `[ApiOptions]` | L023 | 15 |
| `ZMQ_LAST_ENDPOINT` | stable | `[ApiContext]`, `[ApiOptions]` | L011 | 03 |
| `ZMQ_LINGER` | stable | `[ApiContext]`, `[ApiOptions]` | L011 | 03 |
| `ZMQ_MAXMSGSIZE` | stable | `[ApiOptions]` | L023 | 15 |
| `ZMQ_MECHANISM` | stable | `[ApiOptions]` | L013 | - |
| `ZMQ_MULTICAST_HOPS` | stable | `[ApiOptions]`, `[DraftMulticast]` | L023 | 43 |
| `ZMQ_MULTICAST_MAXTPDU` | stable | `[ApiOptions]`, `[TransportPgm]` | L023 | - |
| `ZMQ_NULL` | stable | `[ApiOptions]` | L013 | - |
| `ZMQ_PLAIN` | stable | `[ApiOptions]`, `[ApiZap]` | L054 | - |
| `ZMQ_PLAIN_PASSWORD` | stable | `[ApiOptions]` | L054 | - |
| `ZMQ_PLAIN_SERVER` | stable | `[ApiOptions]` | L054 | - |
| `ZMQ_PLAIN_USERNAME` | stable | `[ApiOptions]` | L054 | - |
| `ZMQ_RATE` | stable | `[ApiOptions]`, `[TransportPgm]` | L023 | 45 |
| `ZMQ_RCVBUF` | stable | `[ApiOptions]` | L023 | - |
| `ZMQ_RCVHWM` | stable | `[ApiOptions]` | L023 | 15 |
| `ZMQ_RCVMORE` | stable | `[ApiOptions]`, `[ApiMultipart]` | L014 | 06 |
| `ZMQ_RCVTIMEO` | stable | `[ApiOptions]`, `[ApiRequestReply]` | L015 | 07 |
| `ZMQ_RECONNECT_IVL` | stable | `[ApiOptions]` | L024 | 16 |
| `ZMQ_RECONNECT_IVL_MAX` | stable | `[ApiOptions]` | L024 | 16 |
| `ZMQ_RECOVERY_IVL` | stable | `[ApiOptions]`, `[TransportPgm]` | L023 | 45 |
| `ZMQ_SNDBUF` | stable | `[ApiOptions]` | L023 | - |
| `ZMQ_SNDHWM` | stable | `[ApiOptions]` | L023 | 15 |
| `ZMQ_SNDTIMEO` | stable | `[ApiOptions]` | L023 | - |
| `ZMQ_SOCKS_PROXY` | stable | `[ApiOptions]`, `[ApiTcpExtras]` | L013 | - |
| `ZMQ_TCP_KEEPALIVE` | stable | `[ApiOptions]` | L024 | 16 |
| `ZMQ_TCP_KEEPALIVE_CNT` | stable | `[ApiOptions]` | L024 | 16 |
| `ZMQ_TCP_KEEPALIVE_IDLE` | stable | `[ApiOptions]` | L024 | 16 |
| `ZMQ_TCP_KEEPALIVE_INTVL` | stable | `[ApiOptions]` | L024 | 16 |
| `ZMQ_TCP_MAXRT` | stable | `[ApiOptions]` | L024 | 16 |
| `ZMQ_THREAD_SAFE` | stable | `[ApiOptions]` | L013 | - |
| `ZMQ_TOS` | stable | `[ApiOptions]`, `[ApiTcpExtras]` | L023 | 50 |
| `ZMQ_TYPE` | stable | `[ApiOptions]` | L013 | - |
| `ZMQ_USE_FD` | stable | `[ApiOptions]`, `[ApiTcpExtras]` | L013 | 51 |
| `ZMQ_VMCI_BUFFER_MAX_SIZE` | stable | `[ApiOptions]`, `[TransportVm]` | L013 | - |
| `ZMQ_VMCI_BUFFER_MIN_SIZE` | stable | `[ApiOptions]`, `[TransportVm]` | L013 | - |
| `ZMQ_VMCI_BUFFER_SIZE` | stable | `[ApiOptions]`, `[TransportVm]` | L013 | - |
| `ZMQ_VMCI_CONNECT_TIMEOUT` | stable | `[ApiOptions]`, `[TransportVm]` | L013 | - |
| `ZMQ_ZAP_DOMAIN` | stable | `[ApiOptions]` | L054 | - |
| `zmq_getsockopt` | stable | `[ApiOptions]` | L013 | - |
| `zmq_setsockopt` | stable | `[ApiOptions]` | L013 | - |
| `sockopt::affinity` | stable | `[ApiOptions]`, `[ApiContextTuning]` | L023 | 52 |
| `sockopt::backlog` | stable | `[ApiOptions]`, `[ApiTcpExtras]` | L023 | - |
| `sockopt::bindtodevice` | stable | `[ApiOptions]`, `[ApiTcpExtras]` | L013 | 50 |
| `sockopt::conflate` | stable | `[ApiOptions]` | L023 | 15 |
| `sockopt::connect_timeout` | stable | `[ApiOptions]` | L024 | 16 |
| `sockopt::cppzmq_fd_t` | stable | `[ApiOptions]` | L025 | - |
| `sockopt::curve_publickey` | stable | `[ApiOptions]` | L053 | - |
| `sockopt::curve_secretkey` | stable | `[ApiOptions]` | L053 | - |
| `sockopt::curve_server` | stable | `[ApiOptions]` | L053 | - |
| `sockopt::curve_serverkey` | stable | `[ApiOptions]` | L053 | - |
| `sockopt::events` | stable | `[ApiOptions]` | L025 | - |
| `sockopt::fd` | stable | `[ApiOptions]` | L025 | - |
| `sockopt::gssapi_plaintext` | stable | `[ApiOptions]` | L013 | - |
| `sockopt::gssapi_principal` | stable | `[ApiOptions]` | L013 | - |
| `sockopt::gssapi_principal_nametype` | stable | `[ApiOptions]` | L013 | - |
| `sockopt::gssapi_server` | stable | `[ApiOptions]` | L013 | - |
| `sockopt::gssapi_service_principal` | stable | `[ApiOptions]` | L013 | - |
| `sockopt::gssapi_service_principal_nametype` | stable | `[ApiOptions]` | L013 | - |
| `sockopt::handshake_ivl` | stable | `[ApiOptions]` | L024 | 16 |
| `sockopt::heartbeat_ivl` | stable | `[ApiOptions]` | L024 | 16 |
| `sockopt::heartbeat_timeout` | stable | `[ApiOptions]` | L024 | 16 |
| `sockopt::heartbeat_ttl` | stable | `[ApiOptions]` | L024 | 16 |
| `sockopt::immediate` | stable | `[ApiOptions]` | L023 | 15 |
| `sockopt::ipv6` | stable | `[ApiOptions]` | L013 | 05 |
| `sockopt::last_endpoint` | stable | `[ApiOptions]`, `[ApiTransport]` | L013 | 03 |
| `sockopt::linger` | stable | `[ApiContext]`, `[ApiOptions]` | L011 | 03 |
| `sockopt::maxmsgsize` | stable | `[ApiOptions]` | L023 | 15 |
| `sockopt::mechanism` | stable | `[ApiOptions]` | L013 | - |
| `sockopt::multicast_hops` | stable | `[ApiOptions]` | L023 | - |
| `sockopt::multicast_maxtpdu` | stable | `[ApiOptions]` | L023 | - |
| `sockopt::plain_password` | stable | `[ApiOptions]` | L054 | - |
| `sockopt::plain_server` | stable | `[ApiOptions]` | L054 | - |
| `sockopt::plain_username` | stable | `[ApiOptions]` | L054 | - |
| `sockopt::rate` | stable | `[ApiOptions]` | L023 | - |
| `sockopt::rcvbuf` | stable | `[ApiOptions]` | L023 | - |
| `sockopt::rcvhwm` | stable | `[ApiOptions]` | L023 | 15 |
| `sockopt::rcvmore` | stable | `[ApiOptions]`, `[ApiMultipart]` | L014 | 06 |
| `sockopt::rcvtimeo` | stable | `[ApiOptions]`, `[ApiRequestReply]` | L015 | 07 |
| `sockopt::reconnect_ivl` | stable | `[ApiOptions]` | L024 | 16 |
| `sockopt::reconnect_ivl_max` | stable | `[ApiOptions]` | L024 | 16 |
| `sockopt::recovery_ivl` | stable | `[ApiOptions]` | L023 | - |
| `sockopt::sndbuf` | stable | `[ApiOptions]` | L023 | - |
| `sockopt::sndhwm` | stable | `[ApiOptions]` | L023 | 15 |
| `sockopt::sndtimeo` | stable | `[ApiOptions]` | L023 | - |
| `sockopt::socket_type` | stable | `[ApiOptions]` | L013 | - |
| `sockopt::socks_proxy` | stable | `[ApiOptions]`, `[ApiTcpExtras]` | L013 | - |
| `sockopt::tcp_keepalive` | stable | `[ApiOptions]` | L024 | 16 |
| `sockopt::tcp_keepalive_cnt` | stable | `[ApiOptions]` | L024 | 16 |
| `sockopt::tcp_keepalive_idle` | stable | `[ApiOptions]` | L024 | 16 |
| `sockopt::tcp_keepalive_intvl` | stable | `[ApiOptions]` | L024 | 16 |
| `sockopt::tcp_maxrt` | stable | `[ApiOptions]` | L024 | 16 |
| `sockopt::thread_safe` | stable | `[ApiOptions]` | L013 | - |
| `sockopt::tos` | stable | `[ApiOptions]`, `[ApiTcpExtras]` | L023 | 50 |
| `sockopt::type` | stable | `[ApiOptions]` | L013 | - |
| `sockopt::use_fd` | stable | `[ApiOptions]`, `[ApiTcpExtras]` | L013 | 51 |
| `sockopt::vmci_buffer_max_size` | stable | `[ApiOptions]` | L013 | - |
| `sockopt::vmci_buffer_min_size` | stable | `[ApiOptions]` | L013 | - |
| `sockopt::vmci_buffer_size` | stable | `[ApiOptions]` | L013 | - |
| `sockopt::vmci_connect_timeout` | stable | `[ApiOptions]` | L013 | - |
| `sockopt::zap_domain` | stable | `[ApiOptions]` | L054 | - |

## Multipart messages

| Item | Status | Test tag | Lecture | Example |
|------|--------|----------|---------|---------|
| `decode` | stable | `[ApiMultipart]` | L014 | 06 |
| `encode` | stable | `[ApiMultipart]` | L014 | 06 |
| `multipart_t` | stable | `[ApiMultipart]` | L014 | 06 |
| `recv_multipart` | stable | `[ApiMultipart]` | L014 | 06 |
| `recv_multipart_n` | stable | `[ApiMultipart]` | L014 | 06 |
| `send_multipart` | stable | `[ApiMultipart]` | L014 | 06 |

## Request and reply

| Item | Status | Test tag | Lecture | Example |
|------|--------|----------|---------|---------|
| `ZMQ_REP` | stable | `[ApiRequestReply]`, `[ApiOptions]` | L015 | 07 |
| `ZMQ_REQ` | stable | `[ApiRequestReply]`, `[ApiOptions]` | L015 | 07 |
| `ZMQ_REQ_CORRELATE` | stable | `[ApiRequestReply]`, `[ApiOptions]` | L015 | 07 |
| `ZMQ_REQ_RELAXED` | stable | `[ApiRequestReply]`, `[ApiOptions]` | L015 | 07 |
| `sockopt::req_correlate` | stable | `[ApiRequestReply]`, `[ApiOptions]` | L015 | 07 |
| `sockopt::req_relaxed` | stable | `[ApiRequestReply]`, `[ApiOptions]` | L015 | 07 |

## Dealer and router

| Item | Status | Test tag | Lecture | Example |
|------|--------|----------|---------|---------|
| `ZMQ_CONNECT_ROUTING_ID` | stable | `[ApiDealerRouter]`, `[ApiOptions]` | L016 | - |
| `ZMQ_DEALER` | stable | `[ApiDealerRouter]`, `[ApiOptions]` | L016 | 08 |
| `ZMQ_PROBE_ROUTER` | stable | `[ApiDealerRouter]`, `[ApiOptions]` | L016 | - |
| `ZMQ_ROUTER` | stable | `[ApiDealerRouter]`, `[ApiOptions]` | L016 | 08 |
| `ZMQ_ROUTER_HANDOVER` | stable | `[ApiDealerRouter]`, `[ApiOptions]`, `[RoomServer]` | L016 | - |
| `ZMQ_ROUTER_MANDATORY` | stable | `[ApiDealerRouter]`, `[ApiOptions]` | L016 | 08 |
| `ZMQ_ROUTER_RAW` | stable | `[ApiDealerRouter]`, `[ApiOptions]` | L016 | - |
| `ZMQ_ROUTING_ID` | stable | `[ApiDealerRouter]`, `[ApiOptions]` | L016 | 08 |
| `sockopt::connect_routing_id` | stable | `[ApiDealerRouter]`, `[ApiOptions]` | L016 | - |
| `sockopt::probe_router` | stable | `[ApiDealerRouter]`, `[ApiOptions]` | L016 | - |
| `sockopt::router_handover` | stable | `[ApiDealerRouter]`, `[ApiOptions]`, `[RoomServer]` | L016 | - |
| `sockopt::router_mandatory` | stable | `[ApiDealerRouter]`, `[ApiOptions]` | L016 | 08 |
| `sockopt::router_raw` | stable | `[ApiDealerRouter]`, `[ApiOptions]` | L016 | - |
| `sockopt::routing_id` | stable | `[ApiDealerRouter]`, `[ApiOptions]` | L016 | 08 |

## Publish and subscribe

| Item | Status | Test tag | Lecture | Example |
|------|--------|----------|---------|---------|
| `ZMQ_INVERT_MATCHING` | stable | `[ApiPubSub]`, `[ApiOptions]` | L017 | - |
| `ZMQ_PUB` | stable | `[ApiPubSub]`, `[ApiOptions]` | L017 | 09 |
| `ZMQ_SUB` | stable | `[ApiPubSub]`, `[ApiOptions]` | L017 | 09 |
| `ZMQ_SUBSCRIBE` | stable | `[ApiPubSub]`, `[ApiOptions]` | L017 | 09 |
| `ZMQ_UNSUBSCRIBE` | stable | `[ApiPubSub]`, `[ApiOptions]` | L017 | 10 |
| `ZMQ_XPUB` | stable | `[ApiPubSub]`, `[ApiOptions]` | L017 | 10 |
| `ZMQ_XPUB_MANUAL` | stable | `[ApiPubSub]`, `[ApiOptions]` | L017 | - |
| `ZMQ_XPUB_NODROP` | stable | `[ApiPubSub]`, `[ApiOptions]` | L017 | - |
| `ZMQ_XPUB_VERBOSE` | stable | `[ApiPubSub]`, `[ApiOptions]` | L017 | - |
| `ZMQ_XPUB_VERBOSER` | stable | `[ApiPubSub]`, `[ApiOptions]` | L017 | 10 |
| `ZMQ_XPUB_WELCOME_MSG` | stable | `[ApiPubSub]`, `[ApiOptions]` | L017 | - |
| `ZMQ_XSUB` | stable | `[ApiPubSub]`, `[ApiOptions]` | L017 | 32 |
| `sockopt::invert_matching` | stable | `[ApiPubSub]`, `[ApiOptions]` | L017 | - |
| `sockopt::subscribe` | stable | `[ApiPubSub]`, `[ApiOptions]` | L017 | 09 |
| `sockopt::unsubscribe` | stable | `[ApiPubSub]`, `[ApiOptions]` | L017 | 10 |
| `sockopt::xpub_manual` | stable | `[ApiPubSub]`, `[ApiOptions]` | L017 | - |
| `sockopt::xpub_nodrop` | stable | `[ApiPubSub]`, `[ApiOptions]` | L017 | - |
| `sockopt::xpub_verbose` | stable | `[ApiPubSub]`, `[ApiOptions]` | L017 | - |
| `sockopt::xpub_verboser` | stable | `[ApiPubSub]`, `[ApiOptions]` | L017 | 10 |
| `sockopt::xpub_welcome_msg` | stable | `[ApiPubSub]`, `[ApiOptions]` | L017 | - |

## Pipeline and pair

| Item | Status | Test tag | Lecture | Example |
|------|--------|----------|---------|---------|
| `ZMQ_PAIR` | stable | `[ApiPipeline]` | L018 | 12 |
| `ZMQ_PULL` | stable | `[ApiPipeline]` | L018 | 11 |
| `ZMQ_PUSH` | stable | `[ApiPipeline]` | L018 | 11 |

## Stream sockets

| Item | Status | Test tag | Lecture | Example |
|------|--------|----------|---------|---------|
| `ZMQ_STREAM` | stable | `[ApiStream]`, `[ApiOptions]` | L019 | 14 |
| `ZMQ_STREAM_NOTIFY` | stable | `[ApiStream]`, `[ApiOptions]` | L019 | 14 |
| `sockopt::stream_notify` | stable | `[ApiStream]`, `[ApiOptions]` | L019 | 14 |

## Polling and timers

| Item | Status | Test tag | Lecture | Example |
|------|--------|----------|---------|---------|
| `ZMQ_HAVE_TIMERS` | stable | `[ApiPoll]` | L025 | 17 |
| `ZMQ_POLLERR` | stable | `[ApiPoll]` | L025 | 17 |
| `ZMQ_POLLIN` | stable | `[ApiPoll]` | L025 | 17 |
| `ZMQ_POLLITEMS_DFLT` | stable | `[ApiPoll]` | L025 | 17 |
| `ZMQ_POLLOUT` | stable | `[ApiPoll]` | L025 | 17 |
| `ZMQ_POLLPRI` | stable | `[ApiPoll]` | L025 | 17 |
| `zmq_poll` | stable | `[ApiPoll]` | L025 | 17 |
| `zmq_pollitem_t` | stable | `[ApiPoll]` | L025 | 17 |
| `zmq_timer_fn` | stable | `[ApiPoll]` | L025 | 17 |
| `zmq_timers_add` | stable | `[ApiPoll]` | L025 | 17 |
| `zmq_timers_cancel` | stable | `[ApiPoll]` | L025 | 17 |
| `zmq_timers_destroy` | stable | `[ApiPoll]` | L025 | 17 |
| `zmq_timers_execute` | stable | `[ApiPoll]` | L025 | 17 |
| `zmq_timers_new` | stable | `[ApiPoll]` | L025 | 17 |
| `zmq_timers_reset` | stable | `[ApiPoll]` | L025 | 17 |
| `zmq_timers_set_interval` | stable | `[ApiPoll]` | L025 | 17 |
| `zmq_timers_timeout` | stable | `[ApiPoll]` | L025 | 17 |
| `poll` | stable | `[ApiPoll]` | L025 | 17 |
| `pollitem_t` | stable | `[ApiPoll]` | L025 | 17 |
| `timers` | stable | `[ApiPoll]` | L025 | 17 |

## Socket monitor and protocol errors

| Item | Status | Test tag | Lecture | Example |
|------|--------|----------|---------|---------|
| `ZMQ_EVENT_ACCEPTED` | stable | `[ApiMonitor]` | L027 | 19 |
| `ZMQ_EVENT_ACCEPT_FAILED` | stable | `[ApiMonitor]` | L027 | 19 |
| `ZMQ_EVENT_ALL` | stable | `[ApiMonitor]` | L027 | 19 |
| `ZMQ_EVENT_BIND_FAILED` | stable | `[ApiMonitor]` | L027 | 19 |
| `ZMQ_EVENT_CLOSED` | stable | `[ApiMonitor]` | L027 | 19 |
| `ZMQ_EVENT_CLOSE_FAILED` | stable | `[ApiMonitor]` | L027 | 19 |
| `ZMQ_EVENT_CONNECTED` | stable | `[ApiMonitor]` | L027 | 19 |
| `ZMQ_EVENT_CONNECT_DELAYED` | stable | `[ApiMonitor]` | L027 | 19 |
| `ZMQ_EVENT_CONNECT_RETRIED` | stable | `[ApiMonitor]` | L027 | 19 |
| `ZMQ_EVENT_DISCONNECTED` | stable | `[ApiMonitor]` | L027 | 19 |
| `ZMQ_EVENT_HANDSHAKE_FAILED_AUTH` | stable | `[ApiMonitor]` | L027 | 19 |
| `ZMQ_EVENT_HANDSHAKE_FAILED_NO_DETAIL` | stable | `[ApiMonitor]` | L027 | 19 |
| `ZMQ_EVENT_HANDSHAKE_FAILED_PROTOCOL` | stable | `[ApiMonitor]` | L027 | 19 |
| `ZMQ_EVENT_HANDSHAKE_SUCCEEDED` | stable | `[ApiMonitor]` | L027 | 19 |
| `ZMQ_EVENT_LISTENING` | stable | `[ApiMonitor]` | L027 | 19 |
| `ZMQ_EVENT_MONITOR_STOPPED` | stable | `[ApiMonitor]` | L027 | 19 |
| `ZMQ_PROTOCOL_ERROR_WS_UNSPECIFIED` | stable | `[ApiMonitor]`, `[TransportWebSocket]` | L027 | 19 |
| `ZMQ_PROTOCOL_ERROR_ZMTP_CRYPTOGRAPHIC` | stable | `[ApiMonitor]` | L027 | 19 |
| `ZMQ_PROTOCOL_ERROR_ZMTP_INVALID_METADATA` | stable | `[ApiMonitor]` | L027 | 19 |
| `ZMQ_PROTOCOL_ERROR_ZMTP_INVALID_SEQUENCE` | stable | `[ApiMonitor]` | L027 | 19 |
| `ZMQ_PROTOCOL_ERROR_ZMTP_KEY_EXCHANGE` | stable | `[ApiMonitor]` | L027 | 19 |
| `ZMQ_PROTOCOL_ERROR_ZMTP_MALFORMED_COMMAND_ERROR` | stable | `[ApiMonitor]` | L027 | 19 |
| `ZMQ_PROTOCOL_ERROR_ZMTP_MALFORMED_COMMAND_HELLO` | stable | `[ApiMonitor]` | L027 | 19 |
| `ZMQ_PROTOCOL_ERROR_ZMTP_MALFORMED_COMMAND_INITIATE` | stable | `[ApiMonitor]` | L027 | 19 |
| `ZMQ_PROTOCOL_ERROR_ZMTP_MALFORMED_COMMAND_MESSAGE` | stable | `[ApiMonitor]` | L027 | 19 |
| `ZMQ_PROTOCOL_ERROR_ZMTP_MALFORMED_COMMAND_READY` | stable | `[ApiMonitor]` | L027 | 19 |
| `ZMQ_PROTOCOL_ERROR_ZMTP_MALFORMED_COMMAND_UNSPECIFIED` | stable | `[ApiMonitor]` | L027 | 19 |
| `ZMQ_PROTOCOL_ERROR_ZMTP_MALFORMED_COMMAND_WELCOME` | stable | `[ApiMonitor]` | L027 | 19 |
| `ZMQ_PROTOCOL_ERROR_ZMTP_MECHANISM_MISMATCH` | stable | `[ApiMonitor]` | L027 | 19 |
| `ZMQ_PROTOCOL_ERROR_ZMTP_UNEXPECTED_COMMAND` | stable | `[ApiMonitor]` | L027 | 19 |
| `ZMQ_PROTOCOL_ERROR_ZMTP_UNSPECIFIED` | stable | `[ApiMonitor]` | L027 | 19 |
| `zmq_socket_monitor` | stable | `[ApiMonitor]` | L027 | 19 |
| `monitor_t` | stable | `[ApiMonitor]` | L027 | 19 |

## Proxy

| Item | Status | Test tag | Lecture | Example |
|------|--------|----------|---------|---------|
| `zmq_proxy` | stable | `[ApiProxy]` | L045 | 13 |
| `zmq_proxy_steerable` | stable | `[ApiProxy]` | L045 | - |
| `proxy` | stable | `[ApiProxy]` | L045 | - |
| `proxy_steerable` | stable | `[ApiProxy]` | L045 | - |

## Authentication errors

| Item | Status | Test tag | Lecture | Example |
|------|--------|----------|---------|---------|
| `ZMQ_PROTOCOL_ERROR_ZAP_BAD_REQUEST_ID` | stable | `[ApiZap]` | L054 | - |
| `ZMQ_PROTOCOL_ERROR_ZAP_BAD_VERSION` | stable | `[ApiZap]` | L054 | - |
| `ZMQ_PROTOCOL_ERROR_ZAP_INVALID_METADATA` | stable | `[ApiZap]` | L054 | - |
| `ZMQ_PROTOCOL_ERROR_ZAP_INVALID_STATUS_CODE` | stable | `[ApiZap]` | L054 | - |
| `ZMQ_PROTOCOL_ERROR_ZAP_MALFORMED_REPLY` | stable | `[ApiZap]` | L054 | - |
| `ZMQ_PROTOCOL_ERROR_ZAP_UNSPECIFIED` | stable | `[ApiZap]` | L054 | - |

## Draft API

| Item | Status | Test tag | Lecture | Example |
|------|--------|----------|---------|---------|
| `ZMQ_SERVER` | draft | `[DraftApi]` | L107 | 54 |
| `ZMQ_CLIENT` | draft | `[DraftApi]` | L107 | 54 |
| `ZMQ_RADIO` | draft | `[DraftApi]` | L107 | 42 |
| `ZMQ_DISH` | draft | `[DraftApi]` | L107 | 42 |
| `ZMQ_GATHER` | draft | `[DraftApi]` | L107 | - |
| `ZMQ_SCATTER` | draft | `[DraftApi]` | L107 | - |
| `ZMQ_PEER` | draft | `[DraftApi]` | L107 | - |
| `ZMQ_CHANNEL` | draft | `[DraftApi]` | L107 | - |
| `zmq_join` | draft | `[DraftApi]` | L107 | 42 |
| `zmq_leave` | draft | `[DraftApi]` | L107 | 42 |
| `zmq_msg_set_group` | draft | `[DraftApi]` | L107 | 42 |
| `zmq_msg_group` | draft | `[DraftApi]` | L107 | - |
| `zmq_msg_set_routing_id` | draft | `[DraftApi]` | L107 | - |
| `zmq_msg_routing_id` | draft | `[DraftApi]` | L107 | - |
| `zmq_connect_peer` | draft | `[DraftApi]` | L107 | - |
| `ZMQ_HAVE_POLLER` | draft | `[DraftApi]` | L107 | - |
| `ZMQ_MULTICAST_LOOP` | draft | `[DraftMulticast]` | L111 | 43 |
| `sockopt::multicast_loop` | draft | `[DraftMulticast]` | L111 | 43 |
| `ZMQ_DGRAM` | draft | `[DraftDgram]` | L112 | 44 |
| `socket_type::dgram` | draft | `[DraftDgram]` | L112 | 44 |
| `ZMQ_NORM_MODE` | draft | `[DraftNorm]` | L116 | 46 |
| `ZMQ_NORM_UNICAST_NACK` | draft | `[DraftNorm]` | L116 | - |
| `ZMQ_NORM_BUFFER_SIZE` | draft | `[DraftNorm]` | L116 | - |
| `ZMQ_NORM_SEGMENT_SIZE` | draft | `[DraftNorm]` | L116 | - |
| `ZMQ_NORM_BLOCK_SIZE` | draft | `[DraftNorm]` | L116 | - |
| `ZMQ_NORM_NUM_PARITY` | draft | `[DraftNorm]` | L116 | 46 |
| `ZMQ_NORM_NUM_AUTOPARITY` | draft | `[DraftNorm]` | L116 | 46 |
| `ZMQ_NORM_PUSH` | draft | `[DraftNorm]` | L116 | - |
| `ZMQ_NORM_FIXED` | draft | `[DraftNorm]` | L116 | 46 |
| `ZMQ_NORM_CC` | draft | `[DraftNorm]` | L116 | 46 |
| `ZMQ_NORM_CCL` | draft | `[DraftNorm]` | L116 | 46 |
| `ZMQ_NORM_CCE` | draft | `[DraftNorm]` | L116 | 46 |
| `ZMQ_NORM_CCE_ECNONLY` | draft | `[DraftNorm]` | L116 | 46 |
| `ZMQ_WSS_KEY_PEM` | draft | `[DraftSecureWebSocket]` | L120 | 48 |
| `ZMQ_WSS_CERT_PEM` | draft | `[DraftSecureWebSocket]` | L120 | 48 |
| `ZMQ_WSS_TRUST_PEM` | draft | `[DraftSecureWebSocket]` | L120 | 48 |
| `ZMQ_WSS_TRUST_SYSTEM` | draft | `[DraftSecureWebSocket]` | L120 | 48 |
| `ZMQ_WSS_HOSTNAME` | draft | `[DraftSecureWebSocket]` | L120 | 48 |
| `ZMQ_PRIORITY` | draft | `[DraftOptions]` | L122 | 50 |
| `sockopt::priority` | draft | `[DraftOptions]` | L122 | - |
| `ZMQ_SOCKS_USERNAME` | draft | `[DraftOptions]` | L123 | 51 |
| `ZMQ_SOCKS_PASSWORD` | draft | `[DraftOptions]` | L123 | 51 |
| `sockopt::socks_username` | draft | `[DraftOptions]` | L123 | - |
| `sockopt::socks_password` | draft | `[DraftOptions]` | L123 | - |
| `ZMQ_IN_BATCH_SIZE` | draft | `[DraftTuning]` | L124 | 52 |
| `ZMQ_OUT_BATCH_SIZE` | draft | `[DraftTuning]` | L124 | 52 |
| `ZMQ_BUSY_POLL` | draft | `[DraftTuning]` | L124 | 52 |
| `sockopt::busy_poll` | draft | `[DraftTuning]` | L124 | - |
| `ZMQ_ZERO_COPY_RECV` | draft | `[DraftTuning]` | L124 | - |
| `ctxopt::zero_copy_recv` | draft | `[DraftTuning]` | L124 | 52 |
| `ZMQ_LOOPBACK_FASTPATH` | draft | `[DraftTuning]` | L124 | - |
| `zmq_ctx_set_ext` | draft | `[DraftTuning]` | L124 | 52 |
| `zmq_ctx_get_ext` | draft | `[DraftTuning]` | L124 | 52 |
| `ZMQ_ROUTER_NOTIFY` | draft | `[DraftPresence]` | L125 | 53 |
| `ZMQ_NOTIFY_CONNECT` | draft | `[DraftPresence]` | L125 | 53 |
| `ZMQ_NOTIFY_DISCONNECT` | draft | `[DraftPresence]` | L125 | 53 |
| `sockopt::router_notify` | draft | `[DraftPresence]` | L125 | - |
| `ZMQ_HELLO_MSG` | draft | `[DraftPresence]` | L125 | 53 |
| `ZMQ_DISCONNECT_MSG` | draft | `[DraftPresence]` | L125 | 53 |
| `ZMQ_HICCUP_MSG` | draft | `[DraftPresence]` | L125 | 53 |
| `ZMQ_RECONNECT_STOP` | draft | `[DraftPresence]` | L125 | 53 |
| `sockopt::reconnect_stop` | draft | `[DraftPresence]` | L125 | - |
| `ZMQ_RECONNECT_STOP_CONN_REFUSED` | draft | `[DraftPresence]` | L125 | 53 |
| `ZMQ_RECONNECT_STOP_HANDSHAKE_FAILED` | draft | `[DraftPresence]` | L125 | - |
| `ZMQ_RECONNECT_STOP_AFTER_DISCONNECT` | draft | `[DraftPresence]` | L125 | - |
| `ZMQ_MSG_PROPERTY_ROUTING_ID` | draft | `[DraftPresence]` | L125 | 53 |
| `ZMQ_MSG_PROPERTY_SOCKET_TYPE` | draft | `[DraftPresence]` | L125 | 53 |
| `ZMQ_MSG_PROPERTY_PEER_ADDRESS` | draft | `[DraftPresence]` | L125 | 53 |
| `ZMQ_MSG_PROPERTY_USER_ID` | draft | `[DraftPresence]` | L125 | - |
| `ZMQ_XPUB_MANUAL_LAST_VALUE` | draft | `[DraftSubscriptions]` | L126 | - |
| `sockopt::xpub_manual_last_value` | draft | `[DraftSubscriptions]` | L126 | - |
| `ZMQ_ONLY_FIRST_SUBSCRIBE` | draft | `[DraftSubscriptions]` | L126 | - |
| `sockopt::only_first_subscribe` | draft | `[DraftSubscriptions]` | L126 | - |
| `ZMQ_XSUB_VERBOSE_UNSUBSCRIBE` | draft | `[DraftSubscriptions]` | L126 | - |
| `ZMQ_TOPICS_COUNT` | draft | `[DraftSubscriptions]` | L126 | - |
| `zmq_poller_new` | draft | `[DraftPoller]` | L127 | 54 |
| `zmq_poller_destroy` | draft | `[DraftPoller]` | L127 | 54 |
| `zmq_poller_size` | draft | `[DraftPoller]` | L127 | 54 |
| `zmq_poller_add` | draft | `[DraftPoller]` | L127 | 54 |
| `zmq_poller_modify` | draft | `[DraftPoller]` | L127 | 54 |
| `zmq_poller_remove` | draft | `[DraftPoller]` | L127 | 54 |
| `zmq_poller_wait` | draft | `[DraftPoller]` | L127 | 54 |
| `zmq_poller_wait_all` | draft | `[DraftPoller]` | L127 | 54 |
| `zmq_poller_fd` | draft | `[DraftPoller]` | L127 | 54 |
| `zmq_poller_add_fd` | draft | `[DraftPoller]` | L127 | 54 |
| `zmq_poller_modify_fd` | draft | `[DraftPoller]` | L127 | 54 |
| `zmq_poller_remove_fd` | draft | `[DraftPoller]` | L127 | 54 |
| `zmq_poller_event_t` | draft | `[DraftPoller]` | L127 | 54 |
| `zmq_ppoll` | draft | `[DraftPoller]` | L127 | 54 |
| `zmq_msg_init_buffer` | draft | `[DraftPoller]` | L127 | 54 |
| `poller_t` | draft | `[DraftPoller]` | L127 | - |
| `poller_t::add` | draft | `[DraftPoller]` | L127 | - |
| `poller_t::modify` | draft | `[DraftPoller]` | L127 | - |
| `poller_t::remove` | draft | `[DraftPoller]` | L127 | - |
| `poller_t::wait_all` | draft | `[DraftPoller]` | L127 | - |
| `poller_t::size` | draft | `[DraftPoller]` | L127 | - |
| `poller_event` | draft | `[DraftPoller]` | L127 | - |
| `event_flags` | draft | `[DraftPoller]` | L127 | - |
| `event_flags::none` | draft | `[DraftPoller]` | L127 | - |
| `event_flags::pollin` | draft | `[DraftPoller]` | L127 | - |
| `event_flags::pollout` | draft | `[DraftPoller]` | L127 | - |
| `event_flags::pollerr` | draft | `[DraftPoller]` | L127 | - |
| `event_flags::pollpri` | draft | `[DraftPoller]` | L127 | - |
| `active_poller_t` | draft | `[DraftPoller]` | L127 | - |
| `active_poller_t::add` | draft | `[DraftPoller]` | L127 | - |
| `active_poller_t::modify` | draft | `[DraftPoller]` | L127 | - |
| `active_poller_t::remove` | draft | `[DraftPoller]` | L127 | - |
| `active_poller_t::wait` | draft | `[DraftPoller]` | L127 | - |
| `active_poller_t::empty` | draft | `[DraftPoller]` | L127 | - |
| `active_poller_t::size` | draft | `[DraftPoller]` | L127 | - |
| `zmq_socket_monitor_versioned` | draft | `[DraftIntrospection]` | L128 | - |
| `zmq_socket_monitor_pipes_stats` | draft | `[DraftIntrospection]` | L128 | - |
| `ZMQ_EVENT_PIPES_STATS` | draft | `[DraftIntrospection]` | L128 | - |
| `ZMQ_EVENT_ALL_V1` | draft | `[DraftIntrospection]` | L128 | - |
| `ZMQ_EVENT_ALL_V2` | draft | `[DraftIntrospection]` | L128 | - |
| `zmq_socket_get_peer_state` | draft | `[DraftIntrospection]` | L128 | - |
| `ZMQ_CURRENT_EVENT_VERSION` | draft | `[DraftIntrospection]` | L128 | - |
| `ZMQ_CURRENT_EVENT_VERSION_DRAFT` | draft | `[DraftIntrospection]` | L128 | - |
| `ZMQ_METADATA` | draft | `[DraftIntrospection]` | L128 | - |
| `sockopt::metadata` | draft | `[DraftIntrospection]` | L128 | - |
| `ZMQ_ZAP_ENFORCE_DOMAIN` | draft | `[DraftIntrospection]` | L128 | - |
| `sockopt::zap_enforce_domain` | draft | `[DraftIntrospection]` | L128 | - |

## Deprecated names

| Item | Status | Test tag | Lecture | Example |
|------|--------|----------|---------|---------|
| `ZMQ_CONNECT_RID` | deprecated | `[ApiOptions]` | L016 | - |
| `ZMQ_DELAY_ATTACH_ON_CONNECT` | deprecated | `[ApiOptions]` | L013 | - |
| `ZMQ_FAIL_UNROUTABLE` | deprecated | `[ApiOptions]` | L016 | - |
| `ZMQ_FORWARDER` | deprecated | `[ApiDeprecated]` | L131 | 55 |
| `ZMQ_IDENTITY` | deprecated | `[ApiOptions]` | L016 | - |
| `ZMQ_IPC_FILTER_GID` | deprecated | `[ApiOptions]` | L013 | - |
| `ZMQ_IPC_FILTER_PID` | deprecated | `[ApiOptions]`, `[ApiTcpExtras]` | L013 | - |
| `ZMQ_IPC_FILTER_UID` | deprecated | `[ApiOptions]`, `[ApiTcpExtras]` | L013 | - |
| `ZMQ_IPV4ONLY` | deprecated | `[ApiOptions]`, `[ApiTcpExtras]` | L013 | - |
| `ZMQ_NOBLOCK` | deprecated | `[ApiOptions]` | L013 | - |
| `ZMQ_QUEUE` | deprecated | `[ApiDeprecated]` | L131 | 55 |
| `ZMQ_ROUTER_BEHAVIOR` | deprecated | `[ApiOptions]` | L016 | - |
| `ZMQ_SRCFD` | deprecated | `[ApiDeprecated]` | L131 | 55 |
| `ZMQ_STREAMER` | deprecated | `[ApiDeprecated]` | L131 | 55 |
| `ZMQ_TCP_ACCEPT_FILTER` | deprecated | `[ApiOptions]`, `[ApiTcpExtras]` | L054 | - |
| `ZMQ_XREP` | deprecated | `[ApiOptions]` | L016 | - |
| `ZMQ_XREQ` | deprecated | `[ApiOptions]` | L016 | - |
| `zmq_ctx_destroy` | deprecated | `[ApiDeprecated]` | L131 | 55 |
| `zmq_device` | deprecated | `[ApiDeprecated]` | L131 | 55 |
| `zmq_init` | deprecated | `[ApiDeprecated]` | L131 | 55 |
| `zmq_recviov` | deprecated | `[ApiDeprecated]` | L131 | 55 |
| `zmq_recvmsg` | deprecated | `[ApiDeprecated]` | L131 | 55 |
| `zmq_sendiov` | deprecated | `[ApiDeprecated]` | L131 | 55 |
| `zmq_sendmsg` | deprecated | `[ApiDeprecated]` | L131 | 55 |
| `zmq_term` | deprecated | `[ApiDeprecated]` | L131 | 55 |
