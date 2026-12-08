#ifndef NETCOM_ENDPOINT_H
#define NETCOM_ENDPOINT_H

#include <cstdint>
#include <string>
#include <string_view>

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

} // namespace netcom::Endpoint

#endif // NETCOM_ENDPOINT_H
