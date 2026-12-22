#include "../include/Socket.h"

#include <cerrno>
#include <limits>

#include <zmq.h>

#include "../../core/include/Settings.h"
#include "../../core/include/Utils.h"

namespace netcom::Socket {

namespace {

/*
 * Get the cppzmq socket type of a socket type.
 * Get false when the socket type is unknown.
 */
[[nodiscard]] bool getZmqSocketType(const Definitions::SocketType socketType,
                                    zmq::socket_type &zmqSocketType)
{
    // values of the draft sockets of udp in zmq.h, whose stable build hides them
    static constexpr int radioSocketType = 14;
    static constexpr int dishSocketType = 15;
    static constexpr int datagramSocketType = 18;
    switch (socketType) {
    case Definitions::SocketType::PAIR: {
        zmqSocketType = zmq::socket_type::pair;
        break;
    }
    case Definitions::SocketType::PUB: {
        zmqSocketType = zmq::socket_type::pub;
        break;
    }
    case Definitions::SocketType::SUB: {
        zmqSocketType = zmq::socket_type::sub;
        break;
    }
    case Definitions::SocketType::REQ: {
        zmqSocketType = zmq::socket_type::req;
        break;
    }
    case Definitions::SocketType::REP: {
        zmqSocketType = zmq::socket_type::rep;
        break;
    }
    case Definitions::SocketType::DEALER: {
        zmqSocketType = zmq::socket_type::dealer;
        break;
    }
    case Definitions::SocketType::ROUTER: {
        zmqSocketType = zmq::socket_type::router;
        break;
    }
    case Definitions::SocketType::PULL: {
        zmqSocketType = zmq::socket_type::pull;
        break;
    }
    case Definitions::SocketType::PUSH: {
        zmqSocketType = zmq::socket_type::push;
        break;
    }
    case Definitions::SocketType::XPUB: {
        zmqSocketType = zmq::socket_type::xpub;
        break;
    }
    case Definitions::SocketType::XSUB: {
        zmqSocketType = zmq::socket_type::xsub;
        break;
    }
    case Definitions::SocketType::STREAM: {
        zmqSocketType = zmq::socket_type::stream;
        break;
    }
    case Definitions::SocketType::RADIO: {
        zmqSocketType = static_cast<zmq::socket_type>(radioSocketType);
        break;
    }
    case Definitions::SocketType::DISH: {
        zmqSocketType = static_cast<zmq::socket_type>(dishSocketType);
        break;
    }
    case Definitions::SocketType::DGRAM: {
        zmqSocketType = static_cast<zmq::socket_type>(datagramSocketType);
        break;
    }
    case Definitions::SocketType::UNKNOWN:
    default: {
        return false;
    }
    }

    // socket type converted successfully
    return true;
}

/*
 * Check whether a socket type is one of the draft sockets of udp.
 */
[[nodiscard]] bool getDraftSocketType(const Definitions::SocketType socketType)
{
    // expose whether the socket type is RADIO, DISH or DGRAM
    return socketType == Definitions::SocketType::RADIO
           || socketType == Definitions::SocketType::DISH
           || socketType == Definitions::SocketType::DGRAM;
}

/*
 * Get the socket status of an error number of libzmq, any other error number gets the other status.
 */
[[nodiscard]] Definitions::SocketStatusType getFailedStatus(
    const int errorNumber, const Definitions::SocketStatusType otherSocketStatusType)
{
    switch (errorNumber) {
    case ETERM: {
        return Definitions::SocketStatusType::TERMINATED;
    }
    case EAGAIN: {
        return Definitions::SocketStatusType::WOULD_BLOCK;
    }
    case EHOSTUNREACH: {
        return Definitions::SocketStatusType::UNROUTABLE;
    }
    case EFSM: {
        return Definitions::SocketStatusType::WRONG_STATE;
    }
    default: {
        return otherSocketStatusType;
    }
    }
}

/*
 * Get the text that names a socket in the log lines, with its endpoint when it has one.
 */
[[nodiscard]] std::string getSocketText(const std::string &name, const std::string &endpoint)
{
    // socket must have an endpoint to show
    if (endpoint.empty()) {
        return "socket " + name;
    }

    // expose the name with the endpoint
    return "socket " + name + " on " + endpoint;
}

/*
 * Warn the user that an operation of a socket failed, the error text of libzmq holds no secret.
 */
void warnAboutError(const std::string &name,
                    const std::string_view operation,
                    const zmq::error_t &error)
{
    // warn the user
    const std::string warningMessage = "Socket " + name + " can not " + std::string(operation)
                                       + " (" + std::string(error.what()) + ")";
    Utils::logWarning(warningMessage);
}

/*
 * Get a duration as a count of milliseconds that fits into an integer option.
 * Get false when the duration is negative or too long.
 */
[[nodiscard]] bool getMillisecondCount(const std::chrono::milliseconds duration, int &count)
{
    // duration must fit the option
    if (duration < std::chrono::milliseconds::zero()
        || duration > std::chrono::milliseconds(std::numeric_limits<int>::max())) {
        return false;
    }

    // duration converted successfully
    count = static_cast<int>(duration.count());
    return true;
}

/*
 * Get a duration as a count of seconds for an option that libzmq counts in seconds.
 * A part of a second counts as a whole one, so that a short period does not become zero.
 * Get false when the duration is not positive or too long, Linux refuses zero seconds.
 */
[[nodiscard]] bool getSecondCount(const std::chrono::milliseconds duration, int &count)
{
    // duration must be positive and fit the option
    int millisecondCount = 0;
    if (duration <= std::chrono::milliseconds::zero()
        || !getMillisecondCount(duration, millisecondCount)) {
        return false;
    }

    // round up to whole seconds
    static constexpr int millisecondsPerSecond = 1000;
    const int remainderCount = millisecondCount % millisecondsPerSecond == 0 ? 0 : 1;
    count = millisecondCount / millisecondsPerSecond + remainderCount;

    // duration converted successfully
    return true;
}

/*
 * Get the endpoint that a socket was last bound or connected to, empty when it has none.
 */
[[nodiscard]] std::string getEndpointText(zmq::socket_t &socket)
{
    // try to read the last endpoint
    try {
        return socket.get(zmq::sockopt::last_endpoint);
    }

    // socket of a shut down context has no readable endpoint
    catch ([[maybe_unused]] const zmq::error_t &error) {
        return {};
    }
}

} // namespace

std::string getMessageProperty(const zmq::message_t &frame, const std::string_view property)
{
    // property must have a name
    if (property.empty()) {
        return {};
    }

    // connection must have the property, libzmq answers null otherwise
    const std::string propertyName(property);
    const char *propertyValue = zmq_msg_gets(frame.handle(), propertyName.c_str());
    if (propertyValue == nullptr) {
        return {};
    }

    // expose the property
    return std::string(propertyValue);
}

Socket::Socket(Context::Context &context,
               const Definitions::SocketType socketType,
               const std::string_view name)
    : context(context)
    , socketType(socketType)
    , name(name)
    , socket(nullptr)
    , ownerThreadId()
    , opened(false)
    , incomingMessageCounter(0)
    , outgoingMessageCounter(0)
{}

Socket::~Socket()
{
    // invoke clean up procedure
    this->cleanUp();
}

Definitions::SocketStatusType Socket::open(const SocketOptions::SocketOptions &socketOptions)
{
    // open socket must belong to the calling thread
    if (this->socket != nullptr && !this->getCalledInOwnerThread()) {
        return Definitions::SocketStatusType::WRONG_THREAD;
    }

    // close the open socket, so that a client can open a fresh one
    this->cleanUp();

    // socket type must be known
    zmq::socket_type zmqSocketType = zmq::socket_type::pair;
    if (!getZmqSocketType(this->socketType, zmqSocketType)) {
        // warn the user
        const std::string warningMessage = "Socket " + this->name
                                           + " can not open with an unknown socket type";
        Utils::logWarning(warningMessage);

        // do not proceed further
        return Definitions::SocketStatusType::UNKNOWN;
    }

    // draft socket type needs the draft API, a stable libzmq 4.3.5 would create it all the same
    if (getDraftSocketType(this->socketType) && zmq_has("draft") == 0) {
        // warn the user
        const std::string warningMessage
            = "Socket " + this->name
              + " can not open a draft socket type without the draft API of libzmq";
        Utils::logWarning(warningMessage);

        // do not proceed further
        return Definitions::SocketStatusType::UNKNOWN;
    }

    // try to create the socket in the calling thread
    try {
        this->socket.reset(new zmq::socket_t(this->context.getContext(), zmqSocketType));
    }

    // socket can not be created
    catch (const zmq::error_t &error) {
        // warn the user
        warnAboutError(this->name, "open", error);

        // do not proceed further
        this->socket.reset(nullptr);
        return getFailedStatus(error.num(), Definitions::SocketStatusType::OPTION_FAILED);
    }

    // calling thread becomes the owner
    this->ownerThreadId = std::this_thread::get_id();
    this->opened = true;

    // options must apply before the socket binds or connects
    const Definitions::SocketStatusType optionStatusType = this->applyOptions(socketOptions);
    if (optionStatusType != Definitions::SocketStatusType::OPENED) {
        this->cleanUp();
        return optionStatusType;
    }

    // socket opened successfully
    return Definitions::SocketStatusType::OPENED;
}

Definitions::SocketStatusType Socket::bind(const std::string &endpoint)
{
    // socket must be open
    if (this->socket == nullptr) {
        return Definitions::SocketStatusType::NOT_OPENED;
    }

    // calling thread must own the socket
    if (!this->getCalledInOwnerThread()) {
        return Definitions::SocketStatusType::WRONG_THREAD;
    }

    // notify the user
    const std::string startingDebugMessage = "Starting the " + getSocketText(this->name, endpoint);
    Utils::logDebug(startingDebugMessage);

    // try to bind the socket
    try {
        this->socket->bind(endpoint);
    }

    // socket can not be bound
    catch (const zmq::error_t &error) {
        // warn the user
        warnAboutError(this->name, "bind " + endpoint, error);

        // do not proceed further
        return getFailedStatus(error.num(), Definitions::SocketStatusType::BIND_FAILED);
    }

    // notify the user with the port that the system picked
    const std::string startedDebugMessage = "Started the "
                                            + getSocketText(this->name,
                                                            getEndpointText(*this->socket));
    Utils::logDebug(startedDebugMessage);

    // socket bound successfully
    return Definitions::SocketStatusType::BOUND;
}

Definitions::SocketStatusType Socket::connect(const std::string &endpoint)
{
    // socket must be open
    if (this->socket == nullptr) {
        return Definitions::SocketStatusType::NOT_OPENED;
    }

    // calling thread must own the socket
    if (!this->getCalledInOwnerThread()) {
        return Definitions::SocketStatusType::WRONG_THREAD;
    }

    // notify the user
    const std::string startingDebugMessage = "Starting the " + getSocketText(this->name, endpoint);
    Utils::logDebug(startingDebugMessage);

    // try to connect the socket
    try {
        this->socket->connect(endpoint);
    }

    // socket can not be connected
    catch (const zmq::error_t &error) {
        // warn the user
        warnAboutError(this->name, "connect to " + endpoint, error);

        // do not proceed further
        return getFailedStatus(error.num(), Definitions::SocketStatusType::CONNECT_FAILED);
    }

    // notify the user, libzmq makes the connection in the background
    const std::string startedDebugMessage = "Started the " + getSocketText(this->name, endpoint);
    Utils::logDebug(startedDebugMessage);

    // socket connected successfully
    return Definitions::SocketStatusType::CONNECTED;
}

Definitions::SocketStatusType Socket::unbind(const std::string &endpoint)
{
    // socket must be open
    if (this->socket == nullptr) {
        return Definitions::SocketStatusType::NOT_OPENED;
    }

    // calling thread must own the socket
    if (!this->getCalledInOwnerThread()) {
        return Definitions::SocketStatusType::WRONG_THREAD;
    }

    // try to unbind the socket
    try {
        this->socket->unbind(endpoint);
    }

    // socket can not be unbound
    catch (const zmq::error_t &error) {
        // warn the user
        warnAboutError(this->name, "unbind " + endpoint, error);

        // do not proceed further
        return getFailedStatus(error.num(), Definitions::SocketStatusType::BIND_FAILED);
    }

    // notify the user
    const std::string debugMessage = "Unbound the " + getSocketText(this->name, endpoint);
    Utils::logDebug(debugMessage);

    // socket unbound successfully
    return Definitions::SocketStatusType::OPENED;
}

Definitions::SocketStatusType Socket::disconnect(const std::string &endpoint)
{
    // socket must be open
    if (this->socket == nullptr) {
        return Definitions::SocketStatusType::NOT_OPENED;
    }

    // calling thread must own the socket
    if (!this->getCalledInOwnerThread()) {
        return Definitions::SocketStatusType::WRONG_THREAD;
    }

    // try to disconnect the socket
    try {
        this->socket->disconnect(endpoint);
    }

    // socket can not be disconnected
    catch (const zmq::error_t &error) {
        // warn the user
        warnAboutError(this->name, "disconnect from " + endpoint, error);

        // do not proceed further
        return getFailedStatus(error.num(), Definitions::SocketStatusType::CONNECT_FAILED);
    }

    // notify the user
    const std::string debugMessage = "Disconnected the " + getSocketText(this->name, endpoint);
    Utils::logDebug(debugMessage);

    // socket disconnected successfully
    return Definitions::SocketStatusType::OPENED;
}

Definitions::SocketStatusType Socket::subscribe(const std::string_view prefix)
{
    // socket must be open
    if (this->socket == nullptr) {
        return Definitions::SocketStatusType::NOT_OPENED;
    }

    // calling thread must own the socket
    if (!this->getCalledInOwnerThread()) {
        return Definitions::SocketStatusType::WRONG_THREAD;
    }

    // try to subscribe to the prefix, the copy gives an empty prefix a valid pointer
    const std::string prefixBytes(prefix);
    try {
        this->socket->set(zmq::sockopt::subscribe,
                          zmq::const_buffer(prefixBytes.data(), prefixBytes.size()));
    }

    // socket can not subscribe, it is no subscriber
    catch (const zmq::error_t &error) {
        // warn the user
        warnAboutError(this->name, "subscribe", error);

        // do not proceed further
        return getFailedStatus(error.num(), Definitions::SocketStatusType::OPTION_FAILED);
    }

    // socket subscribed successfully
    return Definitions::SocketStatusType::OPENED;
}

Definitions::SocketStatusType Socket::unsubscribe(const std::string_view prefix)
{
    // socket must be open
    if (this->socket == nullptr) {
        return Definitions::SocketStatusType::NOT_OPENED;
    }

    // calling thread must own the socket
    if (!this->getCalledInOwnerThread()) {
        return Definitions::SocketStatusType::WRONG_THREAD;
    }

    // try to unsubscribe from the prefix, the copy gives an empty prefix a valid pointer
    const std::string prefixBytes(prefix);
    try {
        this->socket->set(zmq::sockopt::unsubscribe,
                          zmq::const_buffer(prefixBytes.data(), prefixBytes.size()));
    }

    // socket can not unsubscribe, it is no subscriber
    catch (const zmq::error_t &error) {
        // warn the user
        warnAboutError(this->name, "unsubscribe", error);

        // do not proceed further
        return getFailedStatus(error.num(), Definitions::SocketStatusType::OPTION_FAILED);
    }

    // socket unsubscribed successfully
    return Definitions::SocketStatusType::OPENED;
}

Definitions::SocketStatusType Socket::send(std::vector<zmq::message_t> &frames,
                                           const bool nonBlocking)
{
    // socket must be open
    if (this->socket == nullptr) {
        return Definitions::SocketStatusType::NOT_OPENED;
    }

    // calling thread must own the socket
    if (!this->getCalledInOwnerThread()) {
        return Definitions::SocketStatusType::WRONG_THREAD;
    }

    // message must have a frame
    if (frames.empty()) {
        // warn the user
        const std::string warningMessage = "Socket " + this->name
                                           + " can not send a message without a frame";
        Utils::logWarning(warningMessage);

        // do not proceed further
        return Definitions::SocketStatusType::SEND_FAILED;
    }

    // message must be within the frame count, nothing is sent otherwise
    if (frames.size() > Settings::MaximumFrameCount) {
        // warn the user
        const std::string warningMessage = "Socket " + this->name + " can not send a message of "
                                           + std::to_string(frames.size())
                                           + " frames, the maximum frame count is "
                                           + std::to_string(Settings::MaximumFrameCount);
        Utils::logWarning(warningMessage);

        // do not proceed further
        return Definitions::SocketStatusType::TOO_MANY_FRAMES;
    }

    // body of a datagram must fit the cap, the UDP engine of libzmq 4.3.5 copies a larger one past its buffer
    if (getDraftSocketType(this->socketType)
        && frames.back().size() > Settings::MAXIMUM_DATAGRAM_PAYLOAD_SIZE) {
        // warn the user
        const std::string warningMessage = "Socket " + this->name
                                           + " can not send a datagram body of "
                                           + std::to_string(frames.back().size())
                                           + " bytes, the maximum datagram payload size is "
                                           + std::to_string(Settings::MAXIMUM_DATAGRAM_PAYLOAD_SIZE);
        Utils::logWarning(warningMessage);

        // do not proceed further
        return Definitions::SocketStatusType::SEND_FAILED;
    }

    // send every frame, also after a break-off, so that libzmq ends a broken message at its end
    const zmq::send_flags waitFlag = nonBlocking ? zmq::send_flags::dontwait
                                                 : zmq::send_flags::none;
    bool messageBrokeOff = false;
    size_t frameIndex = 0;
    while (frameIndex < frames.size()) {
        // every frame but the last one announces another frame
        const bool lastFrame = frameIndex + 1 == frames.size();
        const zmq::send_flags frameFlags = lastFrame ? waitFlag
                                                     : (waitFlag | zmq::send_flags::sndmore);

        // try to send the frame
        try {
            const zmq::send_result_t sentSize = this->socket->send(frames.at(frameIndex),
                                                                   frameFlags);

            // first frame must not block, the whole message stays with the caller then
            if (!sentSize.has_value() && frameIndex == 0) {
                return Definitions::SocketStatusType::WOULD_BLOCK;
            }

            // NOTE: a later frame blocks only when the peer left, libzmq drops the frames after it
            if (!sentSize.has_value()) {
                messageBrokeOff = true;
            }
        }

        // frame can not be sent, a shut down context is the ordered stop and no failure
        catch (const zmq::error_t &error) {
            // warn the user
            if (error.num() != ETERM) {
                warnAboutError(this->name, "send", error);
            }

            // do not proceed further
            return getFailedStatus(error.num(), Definitions::SocketStatusType::SEND_FAILED);
        }
        ++frameIndex;
    }

    // a message that broke off is a failure, libzmq may also drop the rest of one without telling
    if (messageBrokeOff) {
        // warn the user
        const std::string warningMessage = "Socket " + this->name
                                           + " lost the peer in the middle of a message";
        Utils::logWarning(warningMessage);

        // do not proceed further
        return Definitions::SocketStatusType::SEND_FAILED;
    }

    // keep track of messages
    ++this->outgoingMessageCounter;

    // message sent successfully
    return Definitions::SocketStatusType::SENT;
}

Definitions::SocketStatusType Socket::receive(std::vector<zmq::message_t> &frames,
                                              const bool nonBlocking)
{
    // start with no frame
    frames.clear();

    // socket must be open
    if (this->socket == nullptr) {
        return Definitions::SocketStatusType::NOT_OPENED;
    }

    // calling thread must own the socket
    if (!this->getCalledInOwnerThread()) {
        return Definitions::SocketStatusType::WRONG_THREAD;
    }

    // receive every frame of the message, libzmq delivers the frames of a message together
    const zmq::recv_flags waitFlag = nonBlocking ? zmq::recv_flags::dontwait
                                                 : zmq::recv_flags::none;
    bool moreFrames = true;
    size_t receivedFrameCount = 0;
    while (moreFrames) {
        // keep the frames within the frame count, the frames above it are read and dropped
        const bool keptFrame = receivedFrameCount < Settings::MaximumFrameCount;
        if (keptFrame) {
            frames.emplace_back();
        }
        zmq::message_t droppedFrame;
        zmq::message_t &frame = keptFrame ? frames.back() : droppedFrame;
        const zmq::recv_flags frameFlags = receivedFrameCount == 0 ? waitFlag
                                                                   : zmq::recv_flags::dontwait;

        // try to receive the frame
        try {
            const zmq::recv_result_t receivedSize = this->socket->recv(frame, frameFlags);

            // a message must be waiting
            if (!receivedSize.has_value() && receivedFrameCount == 0) {
                frames.clear();
                return Definitions::SocketStatusType::WOULD_BLOCK;
            }

            // next frame of the message must be there
            if (!receivedSize.has_value()) {
                // warn the user
                const std::string warningMessage = "Socket " + this->name
                                                   + " received a message that broke off";
                Utils::logWarning(warningMessage);

                // do not proceed further
                frames.clear();
                return Definitions::SocketStatusType::RECEIVE_FAILED;
            }
        }

        // frame can not be received, a shut down context is the ordered stop and no failure
        catch (const zmq::error_t &error) {
            // warn the user
            if (error.num() != ETERM) {
                warnAboutError(this->name, "receive", error);
            }

            // do not proceed further
            frames.clear();
            return getFailedStatus(error.num(), Definitions::SocketStatusType::RECEIVE_FAILED);
        }

        // go on with the next frame of the message
        moreFrames = frame.more();
        ++receivedFrameCount;
    }

    // message must be within the frame count, it is dropped whole otherwise
    if (receivedFrameCount > Settings::MaximumFrameCount) {
        // warn the user
        const std::string warningMessage = "Socket " + this->name + " dropped a message of "
                                           + std::to_string(receivedFrameCount)
                                           + " frames, the maximum frame count is "
                                           + std::to_string(Settings::MaximumFrameCount);
        Utils::logWarning(warningMessage);

        // do not proceed further
        frames.clear();
        return Definitions::SocketStatusType::TOO_MANY_FRAMES;
    }

    // keep track of messages
    ++this->incomingMessageCounter;

    // message received successfully
    return Definitions::SocketStatusType::RECEIVED;
}

void Socket::close()
{
    // socket must be open
    if (this->socket == nullptr) {
        return;
    }

    // calling thread must own the socket
    if (!this->getCalledInOwnerThread()) {
        return;
    }

    // invoke clean up procedure
    this->cleanUp();
}

bool Socket::getOpened() const
{
    // expose whether the socket is open
    return this->opened;
}

Definitions::SocketType Socket::getSocketType() const
{
    // expose the socket type
    return this->socketType;
}

std::string Socket::getName() const
{
    // expose the name
    return this->name;
}

std::string Socket::getLastEndpoint() const
{
    // socket must be open
    if (this->socket == nullptr) {
        return {};
    }

    // calling thread must own the socket
    if (!this->getCalledInOwnerThread()) {
        return {};
    }

    // expose the last endpoint
    return getEndpointText(*this->socket);
}

void *Socket::getHandle() const
{
    // socket must be open
    if (this->socket == nullptr) {
        return nullptr;
    }

    // calling thread must own the socket
    if (!this->getCalledInOwnerThread()) {
        return nullptr;
    }

    // expose the handle
    return this->socket->handle();
}

uint64_t Socket::getIncomingMessageCounter() const
{
    // expose the received messages
    return this->incomingMessageCounter;
}

uint64_t Socket::getOutgoingMessageCounter() const
{
    // expose the sent messages
    return this->outgoingMessageCounter;
}

bool Socket::getCalledInOwnerThread() const
{
    // calling thread must be the owner
    if (this->ownerThreadId != std::this_thread::get_id()) {
        // warn the user
        const std::string warningMessage = "Socket " + this->name
                                           + " refused a call from a thread that does not own it";
        Utils::logWarning(warningMessage);

        // do not proceed further
        return false;
    }

    // calling thread checked successfully
    return true;
}

Definitions::SocketStatusType Socket::applyOptions(const SocketOptions::SocketOptions &socketOptions)
{
    // durations must fit the integer options, so the linger timeout is never infinite
    int lingerCount = 0;
    int heartbeatPeriodCount = 0;
    int heartbeatTimeoutCount = 0;
    int heartbeatTimeToLiveCount = 0;
    int handshakeTimeoutCount = 0;
    int reconnectPeriodCount = 0;
    int reconnectMaximumPeriodCount = 0;
    if (!getMillisecondCount(socketOptions.lingerTimeout, lingerCount)
        || !getMillisecondCount(socketOptions.heartbeatPeriod, heartbeatPeriodCount)
        || !getMillisecondCount(socketOptions.heartbeatTimeout, heartbeatTimeoutCount)
        || !getMillisecondCount(socketOptions.heartbeatTimeToLive, heartbeatTimeToLiveCount)
        || !getMillisecondCount(socketOptions.handshakeTimeout, handshakeTimeoutCount)
        || !getMillisecondCount(socketOptions.reconnectPeriod, reconnectPeriodCount)
        || !getMillisecondCount(socketOptions.reconnectMaximumPeriod, reconnectMaximumPeriodCount)) {
        // warn the user
        const std::string warningMessage = "Socket " + this->name
                                           + " can not take a negative or too long timeout";
        Utils::logWarning(warningMessage);

        // do not proceed further
        return Definitions::SocketStatusType::OPTION_FAILED;
    }

    // keepalive values must be positive while the keepalive is on, Linux refuses zero
    int tcpKeepaliveIdlePeriodCount = 0;
    int tcpKeepaliveIntervalPeriodCount = 0;
    if (socketOptions.tcpKeepalive
        && (!getSecondCount(socketOptions.tcpKeepaliveIdlePeriod, tcpKeepaliveIdlePeriodCount)
            || !getSecondCount(socketOptions.tcpKeepaliveIntervalPeriod,
                               tcpKeepaliveIntervalPeriodCount)
            || socketOptions.tcpKeepaliveCount < 1)) {
        // warn the user
        const std::string warningMessage = "Socket " + this->name
                                           + " can not take a keepalive value that is not positive";
        Utils::logWarning(warningMessage);

        // do not proceed further
        return Definitions::SocketStatusType::OPTION_FAILED;
    }

    // maximum message size must fit the option
    if (socketOptions.maximumMessageSize
        > static_cast<size_t>(std::numeric_limits<int64_t>::max())) {
        // warn the user
        const std::string warningMessage = "Socket " + this->name
                                           + " can not take a maximum message size of "
                                           + std::to_string(socketOptions.maximumMessageSize);
        Utils::logWarning(warningMessage);

        // do not proceed further
        return Definitions::SocketStatusType::OPTION_FAILED;
    }

    // try to apply the options
    try {
        this->socket->set(zmq::sockopt::linger, lingerCount);
        this->socket->set(zmq::sockopt::sndhwm, socketOptions.sendHighWaterMark);
        this->socket->set(zmq::sockopt::rcvhwm, socketOptions.receiveHighWaterMark);
        this->socket->set(zmq::sockopt::maxmsgsize,
                          static_cast<int64_t>(socketOptions.maximumMessageSize));
        this->socket->set(zmq::sockopt::heartbeat_ivl, heartbeatPeriodCount);
        this->socket->set(zmq::sockopt::heartbeat_timeout, heartbeatTimeoutCount);
        this->socket->set(zmq::sockopt::heartbeat_ttl, heartbeatTimeToLiveCount);
        this->socket->set(zmq::sockopt::handshake_ivl, handshakeTimeoutCount);
        this->socket->set(zmq::sockopt::reconnect_ivl, reconnectPeriodCount);
        this->socket->set(zmq::sockopt::reconnect_ivl_max, reconnectMaximumPeriodCount);
        this->socket->set(zmq::sockopt::immediate, socketOptions.immediate);
        this->socket->set(zmq::sockopt::ipv6, socketOptions.ipv6);

        // routing id only when the socket has its own, libzmq generates one otherwise
        if (!socketOptions.routingId.empty()) {
            this->socket->set(zmq::sockopt::routing_id,
                              zmq::const_buffer(socketOptions.routingId.data(),
                                                socketOptions.routingId.size()));
        }

        // options of a socket type only when they are on, the other types may refuse them or ignore them
        if (socketOptions.routerMandatory) {
            this->socket->set(zmq::sockopt::router_mandatory, true);
        }
        if (socketOptions.routerHandover) {
            this->socket->set(zmq::sockopt::router_handover, true);
        }
        if (socketOptions.probeRouter) {
            this->socket->set(zmq::sockopt::probe_router, true);
        }
        if (socketOptions.xpubVerbose) {
            this->socket->set(zmq::sockopt::xpub_verbose, true);
        }
        if (socketOptions.xpubManual) {
            this->socket->set(zmq::sockopt::xpub_manual, true);
        }
        if (socketOptions.xpubNodrop) {
            this->socket->set(zmq::sockopt::xpub_nodrop, true);
        }
        if (!socketOptions.xpubWelcomeMessage.empty()) {
            this->socket->set(zmq::sockopt::xpub_welcome_msg,
                              zmq::const_buffer(socketOptions.xpubWelcomeMessage.data(),
                                                socketOptions.xpubWelcomeMessage.size()));
        }
        if (socketOptions.conflate) {
            this->socket->set(zmq::sockopt::conflate, true);
        }
        if (socketOptions.invertMatching) {
            this->socket->set(zmq::sockopt::invert_matching, true);
        }

        // keepalive group only when the keepalive is on, the system decides otherwise
        if (socketOptions.tcpKeepalive) {
            this->socket->set(zmq::sockopt::tcp_keepalive, 1);
            this->socket->set(zmq::sockopt::tcp_keepalive_idle, tcpKeepaliveIdlePeriodCount);
            this->socket->set(zmq::sockopt::tcp_keepalive_intvl, tcpKeepaliveIntervalPeriodCount);
            this->socket->set(zmq::sockopt::tcp_keepalive_cnt, socketOptions.tcpKeepaliveCount);
        }

        // multicast options only when they differ from the defaults of libzmq
        if (socketOptions.multicastHops != Settings::MULTICAST_HOPS) {
            this->socket->set(zmq::sockopt::multicast_hops, socketOptions.multicastHops);
        }
        if (socketOptions.rate != Settings::MULTICAST_RATE) {
            this->socket->set(zmq::sockopt::rate, socketOptions.rate);
        }
        if (socketOptions.recoveryInterval != Settings::MULTICAST_RECOVERY_INTERVAL_MSEC) {
            this->socket->set(zmq::sockopt::recovery_ivl, socketOptions.recoveryInterval);
        }
        if (socketOptions.multicastMaximumTpdu != Settings::MULTICAST_MAXIMUM_TPDU) {
            this->socket->set(zmq::sockopt::multicast_maxtpdu, socketOptions.multicastMaximumTpdu);
        }

        // type of service and device only when given, a device needs SO_BINDTODEVICE in libzmq
        if (socketOptions.typeOfService != Settings::TYPE_OF_SERVICE) {
            this->socket->set(zmq::sockopt::tos, socketOptions.typeOfService);
        }
        if (!socketOptions.bindToDevice.empty()) {
            this->socket->set(zmq::sockopt::bindtodevice, socketOptions.bindToDevice);
        }

        // an inherited listener, a backlog and a proxy only when given
        if (socketOptions.useFd != Definitions::NO_FILE_DESCRIPTOR) {
            this->socket->set(zmq::sockopt::use_fd, socketOptions.useFd);
        }
        if (socketOptions.backlog != Settings::LISTEN_BACKLOG) {
            this->socket->set(zmq::sockopt::backlog, socketOptions.backlog);
        }
        if (!socketOptions.socksProxy.empty()) {
            this->socket->set(zmq::sockopt::socks_proxy, socketOptions.socksProxy);
        }
    }

    // option can not be applied, the socket type does not know it or libzmq refuses the value
    catch (const zmq::error_t &error) {
        // warn the user
        warnAboutError(this->name, "apply an option", error);

        // do not proceed further
        return getFailedStatus(error.num(), Definitions::SocketStatusType::OPTION_FAILED);
    }

    // draft options through the C API, a stable build refuses them
    const Definitions::SocketStatusType draftStatusType
        = SocketOptions::applyDraftOptions(this->socket->handle(), this->name, socketOptions);
    if (draftStatusType != Definitions::SocketStatusType::OPENED) {
        return draftStatusType;
    }

    // apply the security options
    return this->applySecurityOptions(socketOptions);
}

Definitions::SocketStatusType Socket::applySecurityOptions(
    const SocketOptions::SocketOptions &socketOptions)
{
    // mechanism must be one that netcom builds
    if (socketOptions.mechanismType != Definitions::MechanismType::NONE
        && socketOptions.mechanismType != Definitions::MechanismType::PLAIN
        && socketOptions.mechanismType != Definitions::MechanismType::CURVE) {
        // warn the user
        const std::string warningMessage = "Socket " + this->name
                                           + " can not use the security mechanism "
                                           + std::string(Definitions::fromMechanismType(
                                               socketOptions.mechanismType));
        Utils::logWarning(warningMessage);

        // do not proceed further
        return Definitions::SocketStatusType::OPTION_FAILED;
    }

    // CURVE server needs its secret key, a client its key pair and the public key of the server
    const bool curveClientKeysGiven = !socketOptions.curvePublicKey.empty()
                                      && !socketOptions.curveSecretKey.empty()
                                      && !socketOptions.curveServerKey.empty();
    if (socketOptions.mechanismType == Definitions::MechanismType::CURVE
        && ((socketOptions.curveServer && socketOptions.curveSecretKey.empty())
            || (!socketOptions.curveServer && !curveClientKeysGiven))) {
        // warn the user
        const std::string warningMessage = "Socket " + this->name
                                           + " can not use incomplete CURVE keys";
        Utils::logWarning(warningMessage);

        // do not proceed further
        return Definitions::SocketStatusType::OPTION_FAILED;
    }

    // PLAIN client needs a user name and a password
    const bool plainClientCredentialsGiven = !socketOptions.plainUserName.empty()
                                             && !socketOptions.plainPassword.empty();
    if (socketOptions.mechanismType == Definitions::MechanismType::PLAIN
        && !socketOptions.plainServer && !plainClientCredentialsGiven) {
        // warn the user
        const std::string warningMessage = "Socket " + this->name
                                           + " can not use incomplete PLAIN credentials";
        Utils::logWarning(warningMessage);

        // do not proceed further
        return Definitions::SocketStatusType::OPTION_FAILED;
    }

    // try to apply the options of the mechanism
    try {
        // CURVE server takes only its secret key, a server key would turn it into a client
        if (socketOptions.mechanismType == Definitions::MechanismType::CURVE
            && socketOptions.curveServer) {
            this->socket->set(zmq::sockopt::curve_server, true);
            this->socket->set(zmq::sockopt::curve_secretkey, socketOptions.curveSecretKey);
        }

        // CURVE client sends its key pair to the server whose public key it knows
        else if (socketOptions.mechanismType == Definitions::MechanismType::CURVE) {
            this->socket->set(zmq::sockopt::curve_publickey, socketOptions.curvePublicKey);
            this->socket->set(zmq::sockopt::curve_secretkey, socketOptions.curveSecretKey);
            this->socket->set(zmq::sockopt::curve_serverkey, socketOptions.curveServerKey);
        }

        // PLAIN server checks the credentials of its clients
        else if (socketOptions.mechanismType == Definitions::MechanismType::PLAIN
                 && socketOptions.plainServer) {
            this->socket->set(zmq::sockopt::plain_server, true);
        }

        // PLAIN client sends its own credentials
        else if (socketOptions.mechanismType == Definitions::MechanismType::PLAIN) {
            this->socket->set(zmq::sockopt::plain_username, socketOptions.plainUserName);
            this->socket->set(zmq::sockopt::plain_password, socketOptions.plainPassword);
        }

        // ZAP domain belongs to the server of any mechanism, the NULL mechanism included
        if (!socketOptions.zapDomain.empty()) {
            this->socket->set(zmq::sockopt::zap_domain, socketOptions.zapDomain);
        }
    }

    // security option can not be applied, libzmq refuses a key that is no Z85 text
    catch (const zmq::error_t &error) {
        // warn the user
        warnAboutError(this->name, "apply a security option", error);

        // do not proceed further
        return getFailedStatus(error.num(), Definitions::SocketStatusType::OPTION_FAILED);
    }

    // options applied successfully
    return Definitions::SocketStatusType::OPENED;
}

void Socket::cleanUp()
{
    // socket must be open
    if (this->socket == nullptr) {
        return;
    }

    // notify the user
    const std::string socketText = getSocketText(this->name, getEndpointText(*this->socket));
    const std::string closingDebugMessage = "Closing the " + socketText;
    Utils::logDebug(closingDebugMessage);

    // close the socket, its linger timeout decides what happens to unsent messages
    this->socket.reset(nullptr);
    this->opened = false;

    // notify the user
    const std::string closedDebugMessage = "Closed the " + socketText;
    Utils::logDebug(closedDebugMessage);
}

} // namespace netcom::Socket
