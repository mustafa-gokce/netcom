#ifndef NETCOM_ENDPOINT_H
#define NETCOM_ENDPOINT_H

#include <cstdint>
#include <string>
#include <string_view>

#include "../include/Definitions.h"

namespace netcom::Endpoint {

/*
 * Get the TCP endpoint of an address and a port.
 * An IPv6 address stands in brackets.
 */
[[nodiscard]] std::string getTcpEndpoint(std::string_view address, uint16_t port);

/*
 * Get the TCP endpoint of an address with the wildcard port, which the system picks on bind.
 */
[[nodiscard]] std::string getTcpWildcardEndpoint(std::string_view address);

/*
 * Get the in-process endpoint of a name.
 */
[[nodiscard]] std::string getInprocEndpoint(std::string_view name);

/*
 * Get the inter-process endpoint of a socket file path.
 */
[[nodiscard]] std::string getIpcEndpoint(std::string_view path);

/*
 * Check whether a text is a TCP endpoint with a host and a port from 1 to 65535 or the wildcard port.
 * An IPv6 host must stand in brackets.
 */
[[nodiscard]] bool isTcpEndpoint(std::string_view text);

/*
 * Check whether a text is an in-process endpoint with a name.
 */
[[nodiscard]] bool isInprocEndpoint(std::string_view text);

/*
 * Get the UDP endpoint of an address and a port, a DISH or a DGRAM binds it and a RADIO connects to it.
 * The wildcard address * binds every interface.
 * The number of a star port of udp:// cannot be read back in libzmq 4.3.5.
 */
[[nodiscard]] std::string getUdpEndpoint(std::string_view address, uint16_t port);

/*
 * Get the multicast endpoint of a UDP, PGM or EPGM transport: the interface, a semicolon, the group and the port.
 * An empty interface leaves the interface out, which UDP accepts and which follows the multicast route of the system.
 * PGM and EPGM take an IPv4 address only: by name OpenPGM skips lo, and without an interface it picks one itself.
 * Get an empty text for another PGM interface and for every other transport.
 */
[[nodiscard]] std::string getMulticastEndpoint(Definitions::TransportType transportType,
                                               std::string_view interface,
                                               std::string_view group,
                                               uint16_t port);

/*
 * Get the NORM endpoint of a node id, an interface, a group and a port.
 * The node id comes first with a comma, node id zero leaves it out and lets NORM pick one.
 * An empty interface leaves the interface out.
 */
[[nodiscard]] std::string getNormEndpoint(uint32_t nodeId,
                                          std::string_view interface,
                                          std::string_view group,
                                          uint16_t port);

/*
 * Check whether a text is a UDP, PGM, EPGM or NORM endpoint with an IPv4 multicast group from 224.0.0.0/4 and a port.
 */
[[nodiscard]] bool isMulticastEndpoint(std::string_view text);

/*
 * Get the transport of an endpoint by its scheme, UNKNOWN for a scheme that libzmq 4.3.5 does not know.
 */
[[nodiscard]] Definitions::TransportType getTransportType(std::string_view text);

/*
 * Get the WebSocket endpoint of an address, a port and a path, a browser asks for the path in its upgrade request.
 * An IPv6 address stands in brackets, an empty path leaves the path out and libzmq reports it as /.
 * Get an empty text for a path that does not start with a slash.
 */
[[nodiscard]] std::string getWebSocketEndpoint(std::string_view address,
                                               uint16_t port,
                                               std::string_view path);

/*
 * Get the WebSocket endpoint over TLS of a host, a port and a path.
 * The client checks the certificate of the server against the host, so a client names the host as the certificate does.
 * Get an empty text for a path that does not start with a slash.
 */
[[nodiscard]] std::string getSecureWebSocketEndpoint(std::string_view host,
                                                     uint16_t port,
                                                     std::string_view path);

/*
 * Get the TCP endpoint that connects from a source address and port to an address and port.
 * The source port 0 lets the system pick it, libzmq writes source and target separated by a semicolon.
 */
[[nodiscard]] std::string getSourceTcpEndpoint(std::string_view sourceAddress,
                                               uint16_t sourcePort,
                                               std::string_view address,
                                               uint16_t port);

/*
 * Get the ipc endpoint of a name in the abstract namespace of Linux, which no file stands for.
 */
[[nodiscard]] std::string getAbstractIpcEndpoint(std::string_view name);

/*
 * Get the VMCI endpoint of a context id and a port, VMCI_ANY_CONTEXT_ID is written * for a bind on every context.
 * On Linux libzmq opens an AF_VSOCK socket, the context id 1 is the local host and 2 the host of a guest.
 */
[[nodiscard]] std::string getVmciEndpoint(uint32_t contextId, uint32_t port);

/*
 * Get the TIPC endpoint of a service range, which a server binds: tipc://{type,lower,upper}.
 * Get an empty text for a reserved service type or a range whose upper bound is below its lower one.
 */
[[nodiscard]] std::string getTipcEndpoint(uint32_t serviceType, uint32_t lower, uint32_t upper);

/*
 * Get the TIPC endpoint of a service instance, which a client connects: tipc://{type,instance}@0.0.0.
 * The domain 0.0.0 looks the name up on any node, libzmq 4.3.5 looks it up in 1.0.0 without it and finds nothing.
 * Get an empty text for a reserved service type.
 */
[[nodiscard]] std::string getTipcEndpoint(uint32_t serviceType, uint32_t instance);

/*
 * Check whether a text is a ws or wss endpoint with a host, a port from 1 to 65535 or the wildcard port and a path.
 * The path is optional and starts with a slash.
 */
[[nodiscard]] bool isWebSocketEndpoint(std::string_view text);

} // namespace netcom::Endpoint

#endif // NETCOM_ENDPOINT_H
