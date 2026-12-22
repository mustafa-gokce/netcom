#ifndef NETCOM_SOCKET_OPTIONS_H
#define NETCOM_SOCKET_OPTIONS_H

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

#include "../../core/include/Definitions.h"
#include "../../core/include/Settings.h"

namespace netcom::SocketOptions {

/*
 * Every stable option that netcom sets on a socket, named after its zmq::sockopt option.
 * The defaults come from Settings.
 * Socket applies them in open() before the socket binds or connects.
 * The security fields apply only to their mechanism.
 * The keepalive periods are rounded up to whole seconds, because libzmq counts them in seconds.
 * NOTE: a heartbeat timeout drops a reader whose receive queue stays full, its own timeout when it sends heartbeats.
 * The messages in the buffers of the connection are lost with it.
 * libzmq 4.3.5 aborts the reader if it reads on before a message arrives on its next connection.
 * A path that blocks instead of dropping turns the heartbeats off and the TCP keepalive on.
 * NOTE: libzmq 4.3.5 aborts the process when a socket is closed between two attempts at a SOCKS proxy that fails.
 * Socket sets a multicast or a draft option only when it differs from its default.
 */
struct SocketOptions
{
    std::chrono::milliseconds lingerTimeout
        = Settings::SOCKET_LINGER_TIMEOUT_MSEC; // wait for unsent messages on close, never infinite
    int sendHighWaterMark = Settings::SEND_HIGH_WATER_MARK;       // queued messages to a peer
    int receiveHighWaterMark = Settings::RECEIVE_HIGH_WATER_MARK; // queued messages from a peer
    size_t maximumMessageSize = Settings::MaximumMessageSize;     // largest incoming frame

    std::vector<uint8_t> routingId; // routing id of the socket, empty for a generated one
    bool immediate = false;         // queue messages only on completed connections
    bool routerMandatory = false;   // unknown id: UNROUTABLE, full peer: WOULD_BLOCK or a wait
    bool routerHandover = false;    // let a new connection take over the routing id of an old one
    bool probeRouter = false;       // send an empty message on connect for the routing id

    bool xpubVerbose = false;                // pass every subscription upstream, repeated ones too
    bool xpubManual = false;                 // let the publisher apply the subscriptions itself
    bool xpubNodrop = false;                 // wait or WOULD_BLOCK at the high water mark, no drop
    std::vector<uint8_t> xpubWelcomeMessage; // message sent to every new connection, empty for none
    bool conflate = false;                   // keep only the newest one-frame message of a peer
    bool invertMatching = false;             // deliver the messages that match no subscription
    bool xpubManualLastValue
        = false; // manual XPUB that sends the next message to the last subscriber, draft API
    bool onlyFirstSubscribe = false;     // read only a first frame as a subscription, draft API
    bool xsubVerboseUnsubscribe = false; // pass every cancel of an XSUB upstream, draft API

    std::chrono::milliseconds heartbeatPeriod
        = Settings::HEARTBEAT_PERIOD_MSEC; // period of the ZMTP heartbeats, zero for none
    std::chrono::milliseconds heartbeatTimeout
        = Settings::HEARTBEAT_TIMEOUT_MSEC; // silence after a heartbeat that drops the connection
    std::chrono::milliseconds heartbeatTimeToLive
        = Settings::HEARTBEAT_TIMEOUT_MSEC; // silence before the peer disconnects, at most 65,500 ms
    std::chrono::milliseconds handshakeTimeout
        = Settings::HANDSHAKE_TIMEOUT_MSEC; // wait for the handshake of a new connection
    std::chrono::milliseconds reconnectPeriod
        = Settings::RECONNECT_PERIOD_MSEC; // first wait before a reconnect
    std::chrono::milliseconds reconnectMaximumPeriod
        = Settings::RECONNECT_MAXIMUM_PERIOD_MSEC; // longest wait before a reconnect

    bool tcpKeepalive = false; // send TCP keepalive probes on idle connections
    bool ipv6 = false;         // let TCP endpoints use IPv6 addresses
    std::chrono::milliseconds tcpKeepaliveIdlePeriod
        = Settings::TCP_KEEPALIVE_IDLE_PERIOD_MSEC; // idle time before the first keepalive probe
    std::chrono::milliseconds tcpKeepaliveIntervalPeriod
        = Settings::TCP_KEEPALIVE_INTERVAL_PERIOD_MSEC; // time between two keepalive probes
    int tcpKeepaliveCount
        = Settings::TCP_KEEPALIVE_COUNT; // unanswered keepalive probes that drop a connection

    Definitions::MechanismType mechanismType
        = Definitions::MechanismType::NONE; // security mechanism of the socket
    bool curveServer = false;               // socket is the CURVE server of its connections
    std::string curvePublicKey;             // Z85 public key of the socket
    std::string curveSecretKey;             // Z85 secret key of the socket, never logged
    std::string curveServerKey;             // Z85 public key of the server of a CURVE client
    bool plainServer = false;               // socket is the PLAIN server of its connections
    std::string plainUserName;              // user name of a PLAIN client
    std::string plainPassword;              // password of a PLAIN client, never logged
    std::string zapDomain;                  // ZAP domain of a server socket, empty for none

    int multicastHops = Settings::MULTICAST_HOPS; // TTL of a multicast datagram, 1 stays on its link
    bool multicastLoop
        = Settings::MULTICAST_LOOP; // datagrams of udp reach this host, draft API, NORM always loops
    int rate = Settings::MULTICAST_RATE; // kilobits per second of pgm, epgm and fixed NORM, ZMQ_RATE
    int recoveryInterval
        = Settings::MULTICAST_RECOVERY_INTERVAL_MSEC; // PGM window that repairs a NAK, ZMQ_RECOVERY_IVL
    int multicastMaximumTpdu
        = Settings::MULTICAST_MAXIMUM_TPDU; // largest PGM packet, ZMQ_MULTICAST_MAXTPDU

    int typeOfService = Settings::TYPE_OF_SERVICE; // IP type of service byte of the packets, ZMQ_TOS
    std::string bindToDevice;                      // device of the connections, empty for any
    int priority = Settings::SOCKET_PRIORITY;      // SO_PRIORITY of the connections, draft API

    int useFd = Definitions::NO_FILE_DESCRIPTOR; // listening descriptor that a bind adopts, ZMQ_USE_FD
    int backlog = Settings::LISTEN_BACKLOG;      // connections that wait for an accept, ZMQ_BACKLOG
    std::string socksProxy;    // HOST:PORT of a SOCKS5 proxy of the connects, ZMQ_SOCKS_PROXY
    std::string socksUserName; // user name of RFC 1929 for the proxy, draft API
    std::string socksPassword; // password of RFC 1929 for the proxy, draft API, never logged

    int routerNotify = 0;                   // ZMQ_NOTIFY_* mask of a ROUTER, draft API
    int reconnectStop = 0;                  // ZMQ_RECONNECT_STOP_* mask, draft API
    std::vector<uint8_t> helloMessage;      // sent on every new connection, draft API
    std::vector<uint8_t> disconnectMessage; // read when an accepted peer leaves, draft API
    std::vector<uint8_t> hiccupMessage;     // read when a connected peer is lost, draft API
};

/*
 * Apply the options of the draft API of libzmq to the handle of an open socket.
 * A draft API build sets every draft option that differs from its default, the log names the field that fails.
 * A stable build refuses a draft option that differs from its default, it can not set it.
 * Get OPENED when every option applied, OPTION_FAILED with a warning otherwise.
 */
[[nodiscard]] Definitions::SocketStatusType applyDraftOptions(void *socketHandle,
                                                              const std::string &socketName,
                                                              const SocketOptions &socketOptions);

} // namespace netcom::SocketOptions

#endif // NETCOM_SOCKET_OPTIONS_H
