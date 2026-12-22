#include "../include/SocketOptions.h"

#include <zmq.h>

#include "../../core/include/Utils.h"

namespace netcom::SocketOptions {

namespace {

/*
 * Warn about a draft option that libzmq refused, with the field and the error text.
 */
void warnAboutDraftOption(const std::string &socketName, const std::string &fieldName)
{
    // warn the user
    const int errorNumber = zmq_errno();
    const std::string warningMessage = "Socket " + socketName + " can not apply " + fieldName + ": "
                                       + zmq_strerror(errorNumber);
    Utils::logWarning(warningMessage);
}

/*
 * Set a message option of the draft API when the message is not empty.
 * Get false when libzmq refuses it.
 */
[[nodiscard]] bool setMessageOption(void *socketHandle,
                                    const int option,
                                    const std::vector<uint8_t> &message)
{
    // an empty message keeps the default of libzmq
    if (message.empty()) {
        return true;
    }

    // set the bytes through the C API
    return zmq_setsockopt(socketHandle, option, message.data(), message.size()) == 0;
}

} // namespace

Definitions::SocketStatusType applyDraftOptions(void *socketHandle,
                                                const std::string &socketName,
                                                const SocketOptions &socketOptions)
{
    // multicast loop only when it is off, the C API reports a refusal as a result
    if (socketOptions.multicastLoop != Settings::MULTICAST_LOOP) {
        const int multicastLoopValue = socketOptions.multicastLoop ? 1 : 0;
        if (zmq_setsockopt(socketHandle,
                           ZMQ_MULTICAST_LOOP,
                           &multicastLoopValue,
                           sizeof(multicastLoopValue))
            != 0) {
            // warn the user
            warnAboutDraftOption(socketName, "multicastLoop");

            // do not proceed further
            return Definitions::SocketStatusType::OPTION_FAILED;
        }
    }

    // priority only when given, a value above 6 would abort the process in the I/O thread without CAP_NET_ADMIN
    if (socketOptions.priority != Settings::SOCKET_PRIORITY) {
        if (socketOptions.priority > Settings::MAXIMUM_UNPRIVILEGED_PRIORITY) {
            // warn the user
            const std::string warningMessage
                = "Socket " + socketName + " can not apply priority "
                  + std::to_string(socketOptions.priority)
                  + ", above 6 it needs CAP_NET_ADMIN and libzmq aborts the process without it";
            Utils::logWarning(warningMessage);

            // do not proceed further
            return Definitions::SocketStatusType::OPTION_FAILED;
        }
        if (zmq_setsockopt(socketHandle,
                           ZMQ_PRIORITY,
                           &socketOptions.priority,
                           sizeof(socketOptions.priority))
            != 0) {
            // warn the user
            warnAboutDraftOption(socketName, "priority");

            // do not proceed further
            return Definitions::SocketStatusType::OPTION_FAILED;
        }
    }

    // the login of the SOCKS5 proxy only when given
    if (!socketOptions.socksUserName.empty()
        && (zmq_setsockopt(socketHandle,
                           ZMQ_SOCKS_USERNAME,
                           socketOptions.socksUserName.data(),
                           socketOptions.socksUserName.size())
                != 0
            || zmq_setsockopt(socketHandle,
                              ZMQ_SOCKS_PASSWORD,
                              socketOptions.socksPassword.data(),
                              socketOptions.socksPassword.size())
                   != 0)) {
        // warn the user
        warnAboutDraftOption(socketName, "SOCKS user name and password");

        // do not proceed further
        return Definitions::SocketStatusType::OPTION_FAILED;
    }

    // presence notifications of a ROUTER only when given, other socket types refuse them
    if (socketOptions.routerNotify != 0
        && zmq_setsockopt(socketHandle,
                          ZMQ_ROUTER_NOTIFY,
                          &socketOptions.routerNotify,
                          sizeof(socketOptions.routerNotify))
               != 0) {
        // warn the user
        warnAboutDraftOption(socketName, "routerNotify");

        // do not proceed further
        return Definitions::SocketStatusType::OPTION_FAILED;
    }

    // presence messages only when given, a socket type without them stores and ignores them
    if (!setMessageOption(socketHandle, ZMQ_HELLO_MSG, socketOptions.helloMessage)
        || !setMessageOption(socketHandle, ZMQ_DISCONNECT_MSG, socketOptions.disconnectMessage)
        || !setMessageOption(socketHandle, ZMQ_HICCUP_MSG, socketOptions.hiccupMessage)) {
        // warn the user
        warnAboutDraftOption(socketName, "hello, disconnect and hiccup messages");

        // do not proceed further
        return Definitions::SocketStatusType::OPTION_FAILED;
    }

    // reconnect stop only when given
    if (socketOptions.reconnectStop != 0
        && zmq_setsockopt(socketHandle,
                          ZMQ_RECONNECT_STOP,
                          &socketOptions.reconnectStop,
                          sizeof(socketOptions.reconnectStop))
               != 0) {
        // warn the user
        warnAboutDraftOption(socketName, "reconnectStop");

        // do not proceed further
        return Definitions::SocketStatusType::OPTION_FAILED;
    }

    // the subscription options only when they are on
    const int onValue = 1;
    if ((socketOptions.xpubManualLastValue
         && zmq_setsockopt(socketHandle, ZMQ_XPUB_MANUAL_LAST_VALUE, &onValue, sizeof(onValue)) != 0)
        || (socketOptions.onlyFirstSubscribe
            && zmq_setsockopt(socketHandle, ZMQ_ONLY_FIRST_SUBSCRIBE, &onValue, sizeof(onValue))
                   != 0)
        || (socketOptions.xsubVerboseUnsubscribe
            && zmq_setsockopt(socketHandle, ZMQ_XSUB_VERBOSE_UNSUBSCRIBE, &onValue, sizeof(onValue))
                   != 0)) {
        // warn the user
        warnAboutDraftOption(socketName, "subscription options");

        // do not proceed further
        return Definitions::SocketStatusType::OPTION_FAILED;
    }

    // draft options applied successfully
    return Definitions::SocketStatusType::OPENED;
}

} // namespace netcom::SocketOptions
