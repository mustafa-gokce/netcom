#include "../include/SocketOptions.h"

#include "../../core/include/Utils.h"

namespace netcom::SocketOptions {

namespace {

/*
 * Warn about a draft option that a stable build can not set.
 */
void warnAboutDraftOption(const std::string &socketName, const std::string &fieldName)
{
    // warn the user
    const std::string warningMessage = "Socket " + socketName + " can not apply " + fieldName
                                       + ", it needs the draft API of libzmq";
    Utils::logWarning(warningMessage);
}

} // namespace

Definitions::SocketStatusType applyDraftOptions([[maybe_unused]] void *socketHandle,
                                                const std::string &socketName,
                                                const SocketOptions &socketOptions)
{
    // multicast loop keeps its default only
    if (socketOptions.multicastLoop != Settings::MULTICAST_LOOP) {
        // warn the user
        warnAboutDraftOption(socketName, "multicastLoop");

        // do not proceed further
        return Definitions::SocketStatusType::OPTION_FAILED;
    }

    // priority keeps its default only
    if (socketOptions.priority != Settings::SOCKET_PRIORITY) {
        // warn the user
        warnAboutDraftOption(socketName, "priority");

        // do not proceed further
        return Definitions::SocketStatusType::OPTION_FAILED;
    }

    // the login of a SOCKS5 proxy keeps its default only
    if (!socketOptions.socksUserName.empty() || !socketOptions.socksPassword.empty()) {
        // warn the user
        warnAboutDraftOption(socketName, "SOCKS user name and password");

        // do not proceed further
        return Definitions::SocketStatusType::OPTION_FAILED;
    }

    // presence options keep their defaults only
    if (socketOptions.routerNotify != 0 || !socketOptions.helloMessage.empty()
        || !socketOptions.disconnectMessage.empty() || !socketOptions.hiccupMessage.empty()
        || socketOptions.reconnectStop != 0) {
        // warn the user
        warnAboutDraftOption(socketName, "presence options");

        // do not proceed further
        return Definitions::SocketStatusType::OPTION_FAILED;
    }

    // subscription options keep their defaults only
    if (socketOptions.xpubManualLastValue || socketOptions.onlyFirstSubscribe
        || socketOptions.xsubVerboseUnsubscribe) {
        // warn the user
        warnAboutDraftOption(socketName, "subscription options");

        // do not proceed further
        return Definitions::SocketStatusType::OPTION_FAILED;
    }

    // draft options kept their defaults successfully
    return Definitions::SocketStatusType::OPENED;
}

} // namespace netcom::SocketOptions
