#include <cstdint>

#include <catch2/catch_all.hpp>

#include "../core/include/Definitions.h"

using namespace netcom;

class TestDefinitions
{
public:
    /*
     * Definitions test fixture.
     */
    TestDefinitions() = default;
    ~TestDefinitions() = default;

    // delete copy and move operators
    TestDefinitions(const TestDefinitions &other) = delete;
    TestDefinitions &operator=(const TestDefinitions &other) = delete;
    TestDefinitions(TestDefinitions &&other) noexcept = delete;
    TestDefinitions &operator=(TestDefinitions &&other) noexcept = delete;
};

TEST_CASE_METHOD(TestDefinitions,
                 "Socket type can be converted to string",
                 "[Definitions][fromSocketType]")
{
    // check every value by its name
    REQUIRE(Definitions::fromSocketType(Definitions::SocketType::UNKNOWN) == "UNKNOWN");
    REQUIRE(Definitions::fromSocketType(Definitions::SocketType::PAIR) == "PAIR");
    REQUIRE(Definitions::fromSocketType(Definitions::SocketType::PUB) == "PUB");
    REQUIRE(Definitions::fromSocketType(Definitions::SocketType::SUB) == "SUB");
    REQUIRE(Definitions::fromSocketType(Definitions::SocketType::REQ) == "REQ");
    REQUIRE(Definitions::fromSocketType(Definitions::SocketType::REP) == "REP");
    REQUIRE(Definitions::fromSocketType(Definitions::SocketType::DEALER) == "DEALER");
    REQUIRE(Definitions::fromSocketType(Definitions::SocketType::ROUTER) == "ROUTER");
    REQUIRE(Definitions::fromSocketType(Definitions::SocketType::PULL) == "PULL");
    REQUIRE(Definitions::fromSocketType(Definitions::SocketType::PUSH) == "PUSH");
    REQUIRE(Definitions::fromSocketType(Definitions::SocketType::XPUB) == "XPUB");
    REQUIRE(Definitions::fromSocketType(Definitions::SocketType::XSUB) == "XSUB");
    REQUIRE(Definitions::fromSocketType(Definitions::SocketType::STREAM) == "STREAM");
    REQUIRE(Definitions::fromSocketType(Definitions::SocketType::RADIO) == "RADIO");
    REQUIRE(Definitions::fromSocketType(Definitions::SocketType::DISH) == "DISH");
    REQUIRE(Definitions::fromSocketType(Definitions::SocketType::DGRAM) == "DGRAM");

    // check a value outside the enum
    REQUIRE(Definitions::fromSocketType(static_cast<Definitions::SocketType>(0xFF)) == "UNKNOWN");
}

TEST_CASE_METHOD(TestDefinitions,
                 "Socket type can be converted from string",
                 "[Definitions][toSocketType]")
{
    // check every name
    REQUIRE(Definitions::toSocketType("UNKNOWN") == Definitions::SocketType::UNKNOWN);
    REQUIRE(Definitions::toSocketType("PAIR") == Definitions::SocketType::PAIR);
    REQUIRE(Definitions::toSocketType("PUB") == Definitions::SocketType::PUB);
    REQUIRE(Definitions::toSocketType("SUB") == Definitions::SocketType::SUB);
    REQUIRE(Definitions::toSocketType("REQ") == Definitions::SocketType::REQ);
    REQUIRE(Definitions::toSocketType("REP") == Definitions::SocketType::REP);
    REQUIRE(Definitions::toSocketType("DEALER") == Definitions::SocketType::DEALER);
    REQUIRE(Definitions::toSocketType("ROUTER") == Definitions::SocketType::ROUTER);
    REQUIRE(Definitions::toSocketType("PULL") == Definitions::SocketType::PULL);
    REQUIRE(Definitions::toSocketType("PUSH") == Definitions::SocketType::PUSH);
    REQUIRE(Definitions::toSocketType("XPUB") == Definitions::SocketType::XPUB);
    REQUIRE(Definitions::toSocketType("XSUB") == Definitions::SocketType::XSUB);
    REQUIRE(Definitions::toSocketType("STREAM") == Definitions::SocketType::STREAM);
    REQUIRE(Definitions::toSocketType("RADIO") == Definitions::SocketType::RADIO);
    REQUIRE(Definitions::toSocketType("DISH") == Definitions::SocketType::DISH);
    REQUIRE(Definitions::toSocketType("DGRAM") == Definitions::SocketType::DGRAM);

    // check texts that name no value
    REQUIRE(Definitions::toSocketType("") == Definitions::SocketType::UNKNOWN);
    REQUIRE(Definitions::toSocketType("pair") == Definitions::SocketType::UNKNOWN);
    REQUIRE(Definitions::toSocketType("PAIR ") == Definitions::SocketType::UNKNOWN);
}

TEST_CASE_METHOD(TestDefinitions,
                 "Transport type can be converted to string",
                 "[Definitions][fromTransportType]")
{
    // check every value by its name
    REQUIRE(Definitions::fromTransportType(Definitions::TransportType::UNKNOWN) == "UNKNOWN");
    REQUIRE(Definitions::fromTransportType(Definitions::TransportType::INPROC) == "INPROC");
    REQUIRE(Definitions::fromTransportType(Definitions::TransportType::TCP) == "TCP");
    REQUIRE(Definitions::fromTransportType(Definitions::TransportType::IPC) == "IPC");
    REQUIRE(Definitions::fromTransportType(Definitions::TransportType::UDP) == "UDP");
    REQUIRE(Definitions::fromTransportType(Definitions::TransportType::PGM) == "PGM");
    REQUIRE(Definitions::fromTransportType(Definitions::TransportType::EPGM) == "EPGM");
    REQUIRE(Definitions::fromTransportType(Definitions::TransportType::NORM) == "NORM");
    REQUIRE(Definitions::fromTransportType(Definitions::TransportType::WS) == "WS");
    REQUIRE(Definitions::fromTransportType(Definitions::TransportType::WSS) == "WSS");
    REQUIRE(Definitions::fromTransportType(Definitions::TransportType::TIPC) == "TIPC");
    REQUIRE(Definitions::fromTransportType(Definitions::TransportType::VMCI) == "VMCI");

    // check a value outside the enum
    REQUIRE(Definitions::fromTransportType(static_cast<Definitions::TransportType>(0xFF))
            == "UNKNOWN");
}

TEST_CASE_METHOD(TestDefinitions,
                 "Transport type can be converted from string",
                 "[Definitions][toTransportType]")
{
    // check every name
    REQUIRE(Definitions::toTransportType("UNKNOWN") == Definitions::TransportType::UNKNOWN);
    REQUIRE(Definitions::toTransportType("INPROC") == Definitions::TransportType::INPROC);
    REQUIRE(Definitions::toTransportType("TCP") == Definitions::TransportType::TCP);
    REQUIRE(Definitions::toTransportType("IPC") == Definitions::TransportType::IPC);
    REQUIRE(Definitions::toTransportType("UDP") == Definitions::TransportType::UDP);
    REQUIRE(Definitions::toTransportType("PGM") == Definitions::TransportType::PGM);
    REQUIRE(Definitions::toTransportType("EPGM") == Definitions::TransportType::EPGM);
    REQUIRE(Definitions::toTransportType("NORM") == Definitions::TransportType::NORM);
    REQUIRE(Definitions::toTransportType("WS") == Definitions::TransportType::WS);
    REQUIRE(Definitions::toTransportType("WSS") == Definitions::TransportType::WSS);
    REQUIRE(Definitions::toTransportType("TIPC") == Definitions::TransportType::TIPC);
    REQUIRE(Definitions::toTransportType("VMCI") == Definitions::TransportType::VMCI);

    // check texts that name no value
    REQUIRE(Definitions::toTransportType("") == Definitions::TransportType::UNKNOWN);
    REQUIRE(Definitions::toTransportType("inproc") == Definitions::TransportType::UNKNOWN);
    REQUIRE(Definitions::toTransportType("INPROC ") == Definitions::TransportType::UNKNOWN);
}

TEST_CASE_METHOD(TestDefinitions,
                 "Transport types of every libzmq transport follow the first three in order",
                 "[Definitions][testTransportTypeValues]")
{
    // check that the values of the first three stay and the others follow them
    REQUIRE(static_cast<uint8_t>(Definitions::TransportType::IPC) == 3);
    REQUIRE(static_cast<uint8_t>(Definitions::TransportType::UDP) == 4);
    REQUIRE(static_cast<uint8_t>(Definitions::TransportType::PGM) == 5);
    REQUIRE(static_cast<uint8_t>(Definitions::TransportType::EPGM) == 6);
    REQUIRE(static_cast<uint8_t>(Definitions::TransportType::NORM) == 7);
    REQUIRE(static_cast<uint8_t>(Definitions::TransportType::WS) == 8);
    REQUIRE(static_cast<uint8_t>(Definitions::TransportType::WSS) == 9);
    REQUIRE(static_cast<uint8_t>(Definitions::TransportType::TIPC) == 10);
    REQUIRE(static_cast<uint8_t>(Definitions::TransportType::VMCI) == 11);
}

TEST_CASE_METHOD(TestDefinitions,
                 "Socket types of the draft sockets of udp follow the stable socket types in order",
                 "[Definitions][testSocketTypeValues]")
{
    // check that the last stable value stays and the draft sockets of udp follow it
    REQUIRE(static_cast<uint8_t>(Definitions::SocketType::STREAM) == 12);
    REQUIRE(static_cast<uint8_t>(Definitions::SocketType::RADIO) == 13);
    REQUIRE(static_cast<uint8_t>(Definitions::SocketType::DISH) == 14);
    REQUIRE(static_cast<uint8_t>(Definitions::SocketType::DGRAM) == 15);
}

TEST_CASE_METHOD(TestDefinitions,
                 "Mechanism type can be converted to string",
                 "[Definitions][fromMechanismType]")
{
    // check every value by its name
    REQUIRE(Definitions::fromMechanismType(Definitions::MechanismType::UNKNOWN) == "UNKNOWN");
    REQUIRE(Definitions::fromMechanismType(Definitions::MechanismType::NONE) == "NONE");
    REQUIRE(Definitions::fromMechanismType(Definitions::MechanismType::PLAIN) == "PLAIN");
    REQUIRE(Definitions::fromMechanismType(Definitions::MechanismType::CURVE) == "CURVE");
    REQUIRE(Definitions::fromMechanismType(Definitions::MechanismType::GSSAPI) == "GSSAPI");

    // check a value outside the enum
    REQUIRE(Definitions::fromMechanismType(static_cast<Definitions::MechanismType>(0xFF))
            == "UNKNOWN");
}

TEST_CASE_METHOD(TestDefinitions,
                 "Mechanism type can be converted from string",
                 "[Definitions][toMechanismType]")
{
    // check every name
    REQUIRE(Definitions::toMechanismType("UNKNOWN") == Definitions::MechanismType::UNKNOWN);
    REQUIRE(Definitions::toMechanismType("NONE") == Definitions::MechanismType::NONE);
    REQUIRE(Definitions::toMechanismType("PLAIN") == Definitions::MechanismType::PLAIN);
    REQUIRE(Definitions::toMechanismType("CURVE") == Definitions::MechanismType::CURVE);
    REQUIRE(Definitions::toMechanismType("GSSAPI") == Definitions::MechanismType::GSSAPI);

    // check texts that name no value
    REQUIRE(Definitions::toMechanismType("") == Definitions::MechanismType::UNKNOWN);
    REQUIRE(Definitions::toMechanismType("none") == Definitions::MechanismType::UNKNOWN);
    REQUIRE(Definitions::toMechanismType("NONE ") == Definitions::MechanismType::UNKNOWN);
}

TEST_CASE_METHOD(TestDefinitions,
                 "Thread command type can be converted to integer",
                 "[Definitions][fromThreadCommandType]")
{
    // check every value by its number
    REQUIRE(Definitions::fromThreadCommandType(Definitions::ThreadCommandType::UNKNOWN) == 0);
    REQUIRE(Definitions::fromThreadCommandType(Definitions::ThreadCommandType::STOP) == 1);
    REQUIRE(Definitions::fromThreadCommandType(Definitions::ThreadCommandType::STATUS) == 2);
}

TEST_CASE_METHOD(TestDefinitions,
                 "Thread command type can be converted from integer",
                 "[Definitions][toThreadCommandType]")
{
    // check every number
    REQUIRE(Definitions::toThreadCommandType(0) == Definitions::ThreadCommandType::UNKNOWN);
    REQUIRE(Definitions::toThreadCommandType(1) == Definitions::ThreadCommandType::STOP);
    REQUIRE(Definitions::toThreadCommandType(2) == Definitions::ThreadCommandType::STATUS);

    // check numbers that name no value
    REQUIRE(Definitions::toThreadCommandType(3) == Definitions::ThreadCommandType::UNKNOWN);
    REQUIRE(Definitions::toThreadCommandType(4) == Definitions::ThreadCommandType::UNKNOWN);
    REQUIRE(Definitions::toThreadCommandType(255) == Definitions::ThreadCommandType::UNKNOWN);
}

TEST_CASE_METHOD(TestDefinitions,
                 "Socket status type can be converted to string",
                 "[Definitions][fromSocketStatusType]")
{
    // check every value by its name
    REQUIRE(Definitions::fromSocketStatusType(Definitions::SocketStatusType::UNKNOWN) == "UNKNOWN");
    REQUIRE(Definitions::fromSocketStatusType(Definitions::SocketStatusType::OPENED) == "OPENED");
    REQUIRE(Definitions::fromSocketStatusType(Definitions::SocketStatusType::BOUND) == "BOUND");
    REQUIRE(Definitions::fromSocketStatusType(Definitions::SocketStatusType::CONNECTED)
            == "CONNECTED");
    REQUIRE(Definitions::fromSocketStatusType(Definitions::SocketStatusType::SENT) == "SENT");
    REQUIRE(Definitions::fromSocketStatusType(Definitions::SocketStatusType::RECEIVED)
            == "RECEIVED");
    REQUIRE(Definitions::fromSocketStatusType(Definitions::SocketStatusType::CLOSED) == "CLOSED");
    REQUIRE(Definitions::fromSocketStatusType(Definitions::SocketStatusType::NOT_OPENED)
            == "NOT_OPENED");
    REQUIRE(Definitions::fromSocketStatusType(Definitions::SocketStatusType::WRONG_THREAD)
            == "WRONG_THREAD");
    REQUIRE(Definitions::fromSocketStatusType(Definitions::SocketStatusType::OPTION_FAILED)
            == "OPTION_FAILED");
    REQUIRE(Definitions::fromSocketStatusType(Definitions::SocketStatusType::BIND_FAILED)
            == "BIND_FAILED");
    REQUIRE(Definitions::fromSocketStatusType(Definitions::SocketStatusType::CONNECT_FAILED)
            == "CONNECT_FAILED");
    REQUIRE(Definitions::fromSocketStatusType(Definitions::SocketStatusType::SEND_FAILED)
            == "SEND_FAILED");
    REQUIRE(Definitions::fromSocketStatusType(Definitions::SocketStatusType::WOULD_BLOCK)
            == "WOULD_BLOCK");
    REQUIRE(Definitions::fromSocketStatusType(Definitions::SocketStatusType::UNROUTABLE)
            == "UNROUTABLE");
    REQUIRE(Definitions::fromSocketStatusType(Definitions::SocketStatusType::WRONG_STATE)
            == "WRONG_STATE");
    REQUIRE(Definitions::fromSocketStatusType(Definitions::SocketStatusType::TOO_MANY_FRAMES)
            == "TOO_MANY_FRAMES");
    REQUIRE(Definitions::fromSocketStatusType(Definitions::SocketStatusType::RECEIVE_FAILED)
            == "RECEIVE_FAILED");
    REQUIRE(Definitions::fromSocketStatusType(Definitions::SocketStatusType::TERMINATED)
            == "TERMINATED");

    // check a value outside the enum
    REQUIRE(Definitions::fromSocketStatusType(static_cast<Definitions::SocketStatusType>(0xFF))
            == "UNKNOWN");
}

TEST_CASE_METHOD(TestDefinitions,
                 "Socket status type can be converted from string",
                 "[Definitions][toSocketStatusType]")
{
    // check every name
    REQUIRE(Definitions::toSocketStatusType("UNKNOWN") == Definitions::SocketStatusType::UNKNOWN);
    REQUIRE(Definitions::toSocketStatusType("OPENED") == Definitions::SocketStatusType::OPENED);
    REQUIRE(Definitions::toSocketStatusType("BOUND") == Definitions::SocketStatusType::BOUND);
    REQUIRE(Definitions::toSocketStatusType("CONNECTED")
            == Definitions::SocketStatusType::CONNECTED);
    REQUIRE(Definitions::toSocketStatusType("SENT") == Definitions::SocketStatusType::SENT);
    REQUIRE(Definitions::toSocketStatusType("RECEIVED") == Definitions::SocketStatusType::RECEIVED);
    REQUIRE(Definitions::toSocketStatusType("CLOSED") == Definitions::SocketStatusType::CLOSED);
    REQUIRE(Definitions::toSocketStatusType("NOT_OPENED")
            == Definitions::SocketStatusType::NOT_OPENED);
    REQUIRE(Definitions::toSocketStatusType("WRONG_THREAD")
            == Definitions::SocketStatusType::WRONG_THREAD);
    REQUIRE(Definitions::toSocketStatusType("OPTION_FAILED")
            == Definitions::SocketStatusType::OPTION_FAILED);
    REQUIRE(Definitions::toSocketStatusType("BIND_FAILED")
            == Definitions::SocketStatusType::BIND_FAILED);
    REQUIRE(Definitions::toSocketStatusType("CONNECT_FAILED")
            == Definitions::SocketStatusType::CONNECT_FAILED);
    REQUIRE(Definitions::toSocketStatusType("SEND_FAILED")
            == Definitions::SocketStatusType::SEND_FAILED);
    REQUIRE(Definitions::toSocketStatusType("WOULD_BLOCK")
            == Definitions::SocketStatusType::WOULD_BLOCK);
    REQUIRE(Definitions::toSocketStatusType("UNROUTABLE")
            == Definitions::SocketStatusType::UNROUTABLE);
    REQUIRE(Definitions::toSocketStatusType("WRONG_STATE")
            == Definitions::SocketStatusType::WRONG_STATE);
    REQUIRE(Definitions::toSocketStatusType("TOO_MANY_FRAMES")
            == Definitions::SocketStatusType::TOO_MANY_FRAMES);
    REQUIRE(Definitions::toSocketStatusType("RECEIVE_FAILED")
            == Definitions::SocketStatusType::RECEIVE_FAILED);
    REQUIRE(Definitions::toSocketStatusType("TERMINATED")
            == Definitions::SocketStatusType::TERMINATED);

    // check texts that name no value
    REQUIRE(Definitions::toSocketStatusType("") == Definitions::SocketStatusType::UNKNOWN);
    REQUIRE(Definitions::toSocketStatusType("opened") == Definitions::SocketStatusType::UNKNOWN);
    REQUIRE(Definitions::toSocketStatusType("OPENED ") == Definitions::SocketStatusType::UNKNOWN);
}

TEST_CASE_METHOD(TestDefinitions,
                 "Message status type can be converted to integer",
                 "[Definitions][fromMessageStatusType]")
{
    // check every value by its number
    REQUIRE(Definitions::fromMessageStatusType(Definitions::MessageStatusType::UNKNOWN) == 0);
    REQUIRE(Definitions::fromMessageStatusType(Definitions::MessageStatusType::DECODED) == 1);
    REQUIRE(Definitions::fromMessageStatusType(Definitions::MessageStatusType::TOO_LARGE) == 2);
    REQUIRE(Definitions::fromMessageStatusType(Definitions::MessageStatusType::TRUNCATED) == 3);
    REQUIRE(Definitions::fromMessageStatusType(Definitions::MessageStatusType::MALFORMED_PAYLOAD)
            == 4);
    REQUIRE(Definitions::fromMessageStatusType(Definitions::MessageStatusType::LIMIT_EXCEEDED) == 5);
    REQUIRE(Definitions::fromMessageStatusType(Definitions::MessageStatusType::TRAILING_BYTES) == 6);
    REQUIRE(Definitions::fromMessageStatusType(Definitions::MessageStatusType::OUT_OF_MEMORY) == 7);
    REQUIRE(Definitions::fromMessageStatusType(Definitions::MessageStatusType::UNSUPPORTED_VERSION)
            == 8);
    REQUIRE(
        Definitions::fromMessageStatusType(Definitions::MessageStatusType::UNSUPPORTED_MESSAGE_TYPE)
        == 9);
    REQUIRE(Definitions::fromMessageStatusType(Definitions::MessageStatusType::BUSY) == 10);
}

TEST_CASE_METHOD(TestDefinitions,
                 "Message status type can be converted from integer",
                 "[Definitions][toMessageStatusType]")
{
    // check every number
    REQUIRE(Definitions::toMessageStatusType(0) == Definitions::MessageStatusType::UNKNOWN);
    REQUIRE(Definitions::toMessageStatusType(1) == Definitions::MessageStatusType::DECODED);
    REQUIRE(Definitions::toMessageStatusType(2) == Definitions::MessageStatusType::TOO_LARGE);
    REQUIRE(Definitions::toMessageStatusType(3) == Definitions::MessageStatusType::TRUNCATED);
    REQUIRE(Definitions::toMessageStatusType(4)
            == Definitions::MessageStatusType::MALFORMED_PAYLOAD);
    REQUIRE(Definitions::toMessageStatusType(5) == Definitions::MessageStatusType::LIMIT_EXCEEDED);
    REQUIRE(Definitions::toMessageStatusType(6) == Definitions::MessageStatusType::TRAILING_BYTES);
    REQUIRE(Definitions::toMessageStatusType(7) == Definitions::MessageStatusType::OUT_OF_MEMORY);
    REQUIRE(Definitions::toMessageStatusType(8)
            == Definitions::MessageStatusType::UNSUPPORTED_VERSION);
    REQUIRE(Definitions::toMessageStatusType(9)
            == Definitions::MessageStatusType::UNSUPPORTED_MESSAGE_TYPE);
    REQUIRE(Definitions::toMessageStatusType(10) == Definitions::MessageStatusType::BUSY);

    // check numbers that name no value
    REQUIRE(Definitions::toMessageStatusType(11) == Definitions::MessageStatusType::UNKNOWN);
    REQUIRE(Definitions::toMessageStatusType(12) == Definitions::MessageStatusType::UNKNOWN);
    REQUIRE(Definitions::toMessageStatusType(255) == Definitions::MessageStatusType::UNKNOWN);
}

TEST_CASE_METHOD(TestDefinitions,
                 "Message status type can be shown as text",
                 "[Definitions][getMessageStatusTypeText]")
{
    // check every value by its name
    REQUIRE(Definitions::getMessageStatusTypeText(Definitions::MessageStatusType::UNKNOWN)
            == "UNKNOWN");
    REQUIRE(Definitions::getMessageStatusTypeText(Definitions::MessageStatusType::DECODED)
            == "DECODED");
    REQUIRE(Definitions::getMessageStatusTypeText(Definitions::MessageStatusType::TOO_LARGE)
            == "TOO_LARGE");
    REQUIRE(Definitions::getMessageStatusTypeText(Definitions::MessageStatusType::TRUNCATED)
            == "TRUNCATED");
    REQUIRE(Definitions::getMessageStatusTypeText(Definitions::MessageStatusType::MALFORMED_PAYLOAD)
            == "MALFORMED_PAYLOAD");
    REQUIRE(Definitions::getMessageStatusTypeText(Definitions::MessageStatusType::LIMIT_EXCEEDED)
            == "LIMIT_EXCEEDED");
    REQUIRE(Definitions::getMessageStatusTypeText(Definitions::MessageStatusType::TRAILING_BYTES)
            == "TRAILING_BYTES");
    REQUIRE(Definitions::getMessageStatusTypeText(Definitions::MessageStatusType::OUT_OF_MEMORY)
            == "OUT_OF_MEMORY");
    REQUIRE(
        Definitions::getMessageStatusTypeText(Definitions::MessageStatusType::UNSUPPORTED_VERSION)
        == "UNSUPPORTED_VERSION");
    REQUIRE(Definitions::getMessageStatusTypeText(
                Definitions::MessageStatusType::UNSUPPORTED_MESSAGE_TYPE)
            == "UNSUPPORTED_MESSAGE_TYPE");
    REQUIRE(Definitions::getMessageStatusTypeText(Definitions::MessageStatusType::BUSY) == "BUSY");

    // check a number outside the enum
    REQUIRE(Definitions::getMessageStatusTypeText(Definitions::toMessageStatusType(0xFF))
            == "UNKNOWN");
}

TEST_CASE_METHOD(TestDefinitions,
                 "Request status type can be converted to string",
                 "[Definitions][fromRequestStatusType]")
{
    // check every value by its name
    REQUIRE(Definitions::fromRequestStatusType(Definitions::RequestStatusType::UNKNOWN)
            == "UNKNOWN");
    REQUIRE(Definitions::fromRequestStatusType(Definitions::RequestStatusType::ANSWERED)
            == "ANSWERED");
    REQUIRE(Definitions::fromRequestStatusType(Definitions::RequestStatusType::TIMED_OUT)
            == "TIMED_OUT");
    REQUIRE(Definitions::fromRequestStatusType(Definitions::RequestStatusType::EXHAUSTED)
            == "EXHAUSTED");
    REQUIRE(Definitions::fromRequestStatusType(Definitions::RequestStatusType::REJECTED)
            == "REJECTED");
    REQUIRE(Definitions::fromRequestStatusType(Definitions::RequestStatusType::CANCELLED)
            == "CANCELLED");

    // check a value outside the enum
    REQUIRE(Definitions::fromRequestStatusType(static_cast<Definitions::RequestStatusType>(0xFF))
            == "UNKNOWN");
}

TEST_CASE_METHOD(TestDefinitions,
                 "Request status type can be converted from string",
                 "[Definitions][toRequestStatusType]")
{
    // check every name
    REQUIRE(Definitions::toRequestStatusType("UNKNOWN") == Definitions::RequestStatusType::UNKNOWN);
    REQUIRE(Definitions::toRequestStatusType("ANSWERED")
            == Definitions::RequestStatusType::ANSWERED);
    REQUIRE(Definitions::toRequestStatusType("TIMED_OUT")
            == Definitions::RequestStatusType::TIMED_OUT);
    REQUIRE(Definitions::toRequestStatusType("EXHAUSTED")
            == Definitions::RequestStatusType::EXHAUSTED);
    REQUIRE(Definitions::toRequestStatusType("REJECTED")
            == Definitions::RequestStatusType::REJECTED);
    REQUIRE(Definitions::toRequestStatusType("CANCELLED")
            == Definitions::RequestStatusType::CANCELLED);

    // check texts that name no value
    REQUIRE(Definitions::toRequestStatusType("") == Definitions::RequestStatusType::UNKNOWN);
    REQUIRE(Definitions::toRequestStatusType("answered") == Definitions::RequestStatusType::UNKNOWN);
    REQUIRE(Definitions::toRequestStatusType("ANSWERED ")
            == Definitions::RequestStatusType::UNKNOWN);
}

TEST_CASE_METHOD(TestDefinitions,
                 "Socket event type can be converted to integer",
                 "[Definitions][fromSocketEventType]")
{
    // check every value by its number
    REQUIRE(Definitions::fromSocketEventType(Definitions::SocketEventType::UNKNOWN) == 0x0000);
    REQUIRE(Definitions::fromSocketEventType(Definitions::SocketEventType::CONNECTED) == 0x0001);
    REQUIRE(Definitions::fromSocketEventType(Definitions::SocketEventType::CONNECT_DELAYED)
            == 0x0002);
    REQUIRE(Definitions::fromSocketEventType(Definitions::SocketEventType::CONNECT_RETRIED)
            == 0x0004);
    REQUIRE(Definitions::fromSocketEventType(Definitions::SocketEventType::LISTENING) == 0x0008);
    REQUIRE(Definitions::fromSocketEventType(Definitions::SocketEventType::BIND_FAILED) == 0x0010);
    REQUIRE(Definitions::fromSocketEventType(Definitions::SocketEventType::ACCEPTED) == 0x0020);
    REQUIRE(Definitions::fromSocketEventType(Definitions::SocketEventType::ACCEPT_FAILED) == 0x0040);
    REQUIRE(Definitions::fromSocketEventType(Definitions::SocketEventType::CLOSED) == 0x0080);
    REQUIRE(Definitions::fromSocketEventType(Definitions::SocketEventType::CLOSE_FAILED) == 0x0100);
    REQUIRE(Definitions::fromSocketEventType(Definitions::SocketEventType::DISCONNECTED) == 0x0200);
    REQUIRE(Definitions::fromSocketEventType(Definitions::SocketEventType::MONITOR_STOPPED)
            == 0x0400);
    REQUIRE(
        Definitions::fromSocketEventType(Definitions::SocketEventType::HANDSHAKE_FAILED_NO_DETAIL)
        == 0x0800);
    REQUIRE(Definitions::fromSocketEventType(Definitions::SocketEventType::HANDSHAKE_SUCCEEDED)
            == 0x1000);
    REQUIRE(Definitions::fromSocketEventType(Definitions::SocketEventType::HANDSHAKE_FAILED_PROTOCOL)
            == 0x2000);
    REQUIRE(Definitions::fromSocketEventType(Definitions::SocketEventType::HANDSHAKE_FAILED_AUTH)
            == 0x4000);
}

TEST_CASE_METHOD(TestDefinitions,
                 "Socket event type can be converted from integer",
                 "[Definitions][toSocketEventType]")
{
    // check every number
    REQUIRE(Definitions::toSocketEventType(0x0000) == Definitions::SocketEventType::UNKNOWN);
    REQUIRE(Definitions::toSocketEventType(0x0001) == Definitions::SocketEventType::CONNECTED);
    REQUIRE(Definitions::toSocketEventType(0x0002) == Definitions::SocketEventType::CONNECT_DELAYED);
    REQUIRE(Definitions::toSocketEventType(0x0004) == Definitions::SocketEventType::CONNECT_RETRIED);
    REQUIRE(Definitions::toSocketEventType(0x0008) == Definitions::SocketEventType::LISTENING);
    REQUIRE(Definitions::toSocketEventType(0x0010) == Definitions::SocketEventType::BIND_FAILED);
    REQUIRE(Definitions::toSocketEventType(0x0020) == Definitions::SocketEventType::ACCEPTED);
    REQUIRE(Definitions::toSocketEventType(0x0040) == Definitions::SocketEventType::ACCEPT_FAILED);
    REQUIRE(Definitions::toSocketEventType(0x0080) == Definitions::SocketEventType::CLOSED);
    REQUIRE(Definitions::toSocketEventType(0x0100) == Definitions::SocketEventType::CLOSE_FAILED);
    REQUIRE(Definitions::toSocketEventType(0x0200) == Definitions::SocketEventType::DISCONNECTED);
    REQUIRE(Definitions::toSocketEventType(0x0400) == Definitions::SocketEventType::MONITOR_STOPPED);
    REQUIRE(Definitions::toSocketEventType(0x0800)
            == Definitions::SocketEventType::HANDSHAKE_FAILED_NO_DETAIL);
    REQUIRE(Definitions::toSocketEventType(0x1000)
            == Definitions::SocketEventType::HANDSHAKE_SUCCEEDED);
    REQUIRE(Definitions::toSocketEventType(0x2000)
            == Definitions::SocketEventType::HANDSHAKE_FAILED_PROTOCOL);
    REQUIRE(Definitions::toSocketEventType(0x4000)
            == Definitions::SocketEventType::HANDSHAKE_FAILED_AUTH);

    // check numbers that name no value
    REQUIRE(Definitions::toSocketEventType(0x0003) == Definitions::SocketEventType::UNKNOWN);
    REQUIRE(Definitions::toSocketEventType(0x0005) == Definitions::SocketEventType::UNKNOWN);
    REQUIRE(Definitions::toSocketEventType(0xFFFF) == Definitions::SocketEventType::UNKNOWN);
}

TEST_CASE_METHOD(TestDefinitions,
                 "Socket event type can be shown as text",
                 "[Definitions][getSocketEventTypeText]")
{
    // check every value by its name
    REQUIRE(Definitions::getSocketEventTypeText(Definitions::SocketEventType::UNKNOWN) == "UNKNOWN");
    REQUIRE(Definitions::getSocketEventTypeText(Definitions::SocketEventType::CONNECTED)
            == "CONNECTED");
    REQUIRE(Definitions::getSocketEventTypeText(Definitions::SocketEventType::CONNECT_DELAYED)
            == "CONNECT_DELAYED");
    REQUIRE(Definitions::getSocketEventTypeText(Definitions::SocketEventType::CONNECT_RETRIED)
            == "CONNECT_RETRIED");
    REQUIRE(Definitions::getSocketEventTypeText(Definitions::SocketEventType::LISTENING)
            == "LISTENING");
    REQUIRE(Definitions::getSocketEventTypeText(Definitions::SocketEventType::BIND_FAILED)
            == "BIND_FAILED");
    REQUIRE(Definitions::getSocketEventTypeText(Definitions::SocketEventType::ACCEPTED)
            == "ACCEPTED");
    REQUIRE(Definitions::getSocketEventTypeText(Definitions::SocketEventType::ACCEPT_FAILED)
            == "ACCEPT_FAILED");
    REQUIRE(Definitions::getSocketEventTypeText(Definitions::SocketEventType::CLOSED) == "CLOSED");
    REQUIRE(Definitions::getSocketEventTypeText(Definitions::SocketEventType::CLOSE_FAILED)
            == "CLOSE_FAILED");
    REQUIRE(Definitions::getSocketEventTypeText(Definitions::SocketEventType::DISCONNECTED)
            == "DISCONNECTED");
    REQUIRE(Definitions::getSocketEventTypeText(Definitions::SocketEventType::MONITOR_STOPPED)
            == "MONITOR_STOPPED");
    REQUIRE(Definitions::getSocketEventTypeText(
                Definitions::SocketEventType::HANDSHAKE_FAILED_NO_DETAIL)
            == "HANDSHAKE_FAILED_NO_DETAIL");
    REQUIRE(Definitions::getSocketEventTypeText(Definitions::SocketEventType::HANDSHAKE_SUCCEEDED)
            == "HANDSHAKE_SUCCEEDED");
    REQUIRE(
        Definitions::getSocketEventTypeText(Definitions::SocketEventType::HANDSHAKE_FAILED_PROTOCOL)
        == "HANDSHAKE_FAILED_PROTOCOL");
    REQUIRE(Definitions::getSocketEventTypeText(Definitions::SocketEventType::HANDSHAKE_FAILED_AUTH)
            == "HANDSHAKE_FAILED_AUTH");

    // check a number outside the enum
    REQUIRE(Definitions::getSocketEventTypeText(Definitions::toSocketEventType(0xFFFF))
            == "UNKNOWN");
}

TEST_CASE_METHOD(TestDefinitions,
                 "Message type can be converted to integer",
                 "[Definitions][fromMessageType]")
{
    // check every value by its number
    REQUIRE(Definitions::fromMessageType(Definitions::MessageType::UNKNOWN) == 0x0000);
    REQUIRE(Definitions::fromMessageType(Definitions::MessageType::HEARTBEAT) == 0x0001);
    REQUIRE(Definitions::fromMessageType(Definitions::MessageType::ERROR_RESPONSE) == 0x0002);
    REQUIRE(Definitions::fromMessageType(Definitions::MessageType::CONTROL_REQUEST) == 0x0003);
    REQUIRE(Definitions::fromMessageType(Definitions::MessageType::CONTROL_RESPONSE) == 0x0004);
}

TEST_CASE_METHOD(TestDefinitions,
                 "Message type can be converted from integer",
                 "[Definitions][toMessageType]")
{
    // check every number
    REQUIRE(Definitions::toMessageType(0x0000) == Definitions::MessageType::UNKNOWN);
    REQUIRE(Definitions::toMessageType(0x0001) == Definitions::MessageType::HEARTBEAT);
    REQUIRE(Definitions::toMessageType(0x0002) == Definitions::MessageType::ERROR_RESPONSE);
    REQUIRE(Definitions::toMessageType(0x0003) == Definitions::MessageType::CONTROL_REQUEST);
    REQUIRE(Definitions::toMessageType(0x0004) == Definitions::MessageType::CONTROL_RESPONSE);

    // check numbers that name no value
    REQUIRE(Definitions::toMessageType(0x0005) == Definitions::MessageType::UNKNOWN);
    REQUIRE(Definitions::toMessageType(0x0006) == Definitions::MessageType::UNKNOWN);
    REQUIRE(Definitions::toMessageType(0xFFFF) == Definitions::MessageType::UNKNOWN);
}

TEST_CASE_METHOD(TestDefinitions,
                 "Message type can be shown as text",
                 "[Definitions][getMessageTypeText]")
{
    // check every value by its name
    REQUIRE(Definitions::getMessageTypeText(Definitions::MessageType::UNKNOWN) == "UNKNOWN");
    REQUIRE(Definitions::getMessageTypeText(Definitions::MessageType::HEARTBEAT) == "HEARTBEAT");
    REQUIRE(Definitions::getMessageTypeText(Definitions::MessageType::ERROR_RESPONSE)
            == "ERROR_RESPONSE");
    REQUIRE(Definitions::getMessageTypeText(Definitions::MessageType::CONTROL_REQUEST)
            == "CONTROL_REQUEST");
    REQUIRE(Definitions::getMessageTypeText(Definitions::MessageType::CONTROL_RESPONSE)
            == "CONTROL_RESPONSE");

    // check a number outside the enum
    REQUIRE(Definitions::getMessageTypeText(Definitions::toMessageType(0xFFFF)) == "UNKNOWN");
}

TEST_CASE_METHOD(TestDefinitions,
                 "Generic message types stay in the range of the library",
                 "[Definitions][testGenericMessageTypeRange]")
{
    // check the highest generic message type against the range
    REQUIRE(Definitions::fromMessageType(Definitions::MessageType::CONTROL_RESPONSE)
            <= Definitions::MAXIMUM_GENERIC_MESSAGE_TYPE);
}

TEST_CASE_METHOD(TestDefinitions,
                 "Endpoint prefixes name their transports",
                 "[Definitions][testEndpointPrefixes]")
{
    // check the prefix of every transport against its name
    REQUIRE(Definitions::TCP_ENDPOINT_PREFIX == "tcp://");
    REQUIRE(Definitions::INPROC_ENDPOINT_PREFIX == "inproc://");
    REQUIRE(Definitions::IPC_ENDPOINT_PREFIX == "ipc://");
    REQUIRE(Definitions::WILDCARD_PORT == "*");
}
