#include "../include/Endpoint.h"

#include "../include/Definitions.h"
#include "../include/Utils.h"

namespace netcom::Endpoint {

namespace {

/*
 * Check whether a text starts with a prefix.
 */
[[nodiscard]] bool isPrefixed(const std::string_view text, const std::string_view prefix)
{
    // expose whether the text starts with the prefix
    return text.size() >= prefix.size() && text.substr(0, prefix.size()) == prefix;
}

/*
 * Check whether a host of a TCP endpoint is a name, an IPv4 address or an IPv6 address in brackets.
 */
[[nodiscard]] bool isTcpHost(const std::string_view host)
{
    // host must not be empty
    if (host.empty()) {
        return false;
    }

    // check an IPv6 address in brackets
    static constexpr size_t bracketCount = 2;
    static constexpr std::string_view ipv6Characters = "0123456789ABCDEFabcdef:.";
    if (host.front() == '[') {
        // address must close its bracket
        if (host.size() < bracketCount || host.back() != ']') {
            return false;
        }

        // expose whether the address holds only IPv6 characters with a colon
        const std::string_view address = host.substr(1, host.size() - bracketCount);
        return address.find(':') != std::string_view::npos
               && address.find_first_not_of(ipv6Characters) == std::string_view::npos;
    }

    // expose whether a name or an IPv4 address holds only its characters
    static constexpr std::string_view nameCharacters
        = "0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz.-_*";
    return host.find_first_not_of(nameCharacters) == std::string_view::npos;
}

/*
 * Get the host text of an address, an IPv6 address stands in brackets.
 */
[[nodiscard]] std::string getHostText(const std::string_view address)
{
    // put an IPv6 address in brackets
    if (address.find(':') != std::string_view::npos) {
        return "[" + std::string(address) + "]";
    }

    // expose a name or an IPv4 address as it is
    return std::string(address);
}

} // namespace

std::string getTcpEndpoint(const std::string_view address, const uint16_t port)
{
    // expose the endpoint of the host and the port
    return std::string(Definitions::TCP_ENDPOINT_PREFIX) + getHostText(address) + ":"
           + std::to_string(port);
}

std::string getTcpWildcardEndpoint(const std::string_view address)
{
    // expose the endpoint of the host and the wildcard port
    return std::string(Definitions::TCP_ENDPOINT_PREFIX) + getHostText(address) + ":"
           + std::string(Definitions::WILDCARD_PORT);
}

std::string getInprocEndpoint(const std::string_view name)
{
    // expose the endpoint of the name
    return std::string(Definitions::INPROC_ENDPOINT_PREFIX) + std::string(name);
}

std::string getIpcEndpoint(const std::string_view path)
{
    // expose the endpoint of the path
    return std::string(Definitions::IPC_ENDPOINT_PREFIX) + std::string(path);
}

bool isTcpEndpoint(const std::string_view text)
{
    // text must start with the TCP scheme
    if (!isPrefixed(text, Definitions::TCP_ENDPOINT_PREFIX)) {
        return false;
    }

    // address must end with a port behind a colon
    const std::string_view address = text.substr(Definitions::TCP_ENDPOINT_PREFIX.size());
    const size_t portSeparatorIndex = address.rfind(':');
    if (portSeparatorIndex == std::string_view::npos) {
        return false;
    }

    // host must be a name, an IPv4 address or an IPv6 address in brackets
    if (!isTcpHost(address.substr(0, portSeparatorIndex))) {
        return false;
    }

    // accept the wildcard port
    const std::string_view port = address.substr(portSeparatorIndex + 1);
    if (port == Definitions::WILDCARD_PORT) {
        return true;
    }

    // port must be a decimal number of 16 bits
    static constexpr std::string_view decimalDigits = "0123456789";
    uint16_t portAsNumber = 0;
    if (port.find_first_not_of(decimalDigits) != std::string_view::npos
        || !Utils::parseUint16(port, portAsNumber)) {
        return false;
    }

    // expose whether the port is not zero
    return portAsNumber > 0;
}

bool isInprocEndpoint(const std::string_view text)
{
    // expose whether the text holds a name behind the in-process scheme
    return isPrefixed(text, Definitions::INPROC_ENDPOINT_PREFIX)
           && text.size() > Definitions::INPROC_ENDPOINT_PREFIX.size();
}

} // namespace netcom::Endpoint
