#ifndef NETCOM_JOBQ_SETTINGS_H
#define NETCOM_JOBQ_SETTINGS_H

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <string_view>

#include "../../../core/include/Settings.h"

namespace netcom::JobqSettings {

using namespace std::chrono_literals;

constexpr uint16_t BROKER_CLIENT_PORT = 5520;     // port of the client ROUTER of the broker
constexpr uint16_t BROKER_WORKER_PORT = 5521;     // port of the worker ROUTER of the broker
constexpr uint16_t BROKER_STATISTICS_PORT = 5522; // port of the statistics PUB of the broker
constexpr uint16_t BROKER_PEER_STATE_PORT = 5523; // port of the Binary Star state PUB of the broker
constexpr uint16_t BROKER_TAP_PORT = 5524;     // port of the capture PUB of the tap of the broker
constexpr uint16_t BROKER_CONTROL_PORT = 5620; // port of the control endpoint of the broker
constexpr uint16_t WORKER_CONTROL_PORT = 5621; // port of the control endpoint of a worker
constexpr uint16_t BACKUP_PORT_OFFSET = 10;    // offset of every port of the backup broker

constexpr std::string_view CLIENT_ZAP_DOMAIN = "jobq-clients";   // ZAP domain of the client ROUTER
constexpr std::string_view WORKER_ZAP_DOMAIN = "jobq-workers";   // ZAP domain of the worker ROUTER
constexpr std::string_view MONITOR_ZAP_DOMAIN = "jobq-monitors"; // ZAP domain of the statistics PUB
constexpr std::string_view PEER_ZAP_DOMAIN = "jobq-peers";       // ZAP domain of the peer state PUB
constexpr std::string_view BROKER_KEY_NAME = "broker"; // name of the key pair of the brokers
constexpr std::string_view POLICY_FILE_NAME = "jobq-policy.txt"; // roles and services of the key names

constexpr size_t MAXIMUM_SERVICE_NAME_SIZE = 32; // bytes of a service name
constexpr size_t MAXIMUM_PEER_NAME_SIZE = 32;    // bytes of a client or worker name
constexpr size_t MAXIMUM_HEADER_KEY_COUNT = 8;   // keys of a job header map
constexpr size_t JOB_HEADER_RESERVE_SIZE = 512;  // bytes of a job message besides its payload
constexpr size_t MaximumPayloadSize
    = Settings::MaximumBinarySize - JOB_HEADER_RESERVE_SIZE; // bytes of a payload or inline result
constexpr size_t ResultChunkSize = Settings::MaximumMessageSize; // bytes of one chunk frame

constexpr size_t MAXIMUM_SERVICE_COUNT = 64;             // services of one broker
constexpr size_t MAXIMUM_WORKER_COUNT = 1024;            // workers of one broker
constexpr size_t MAXIMUM_QUEUED_JOB_COUNT = 10000;       // queued jobs of one service
constexpr size_t MAXIMUM_CLIENT_QUEUED_JOB_COUNT = 1000; // unfinished jobs of one client
constexpr size_t MAXIMUM_DEAD_LETTER_COUNT = 1000;       // dead letters kept for one service
constexpr size_t MAXIMUM_RETAINED_JOB_COUNT = 10000;     // finished jobs kept against duplicates
constexpr size_t MAXIMUM_LISTED_DEAD_LETTER_COUNT = 100; // dead letters in one listing
constexpr uint32_t MAXIMUM_ATTEMPT_COUNT = 3;  // attempts of a job before it is quarantined
constexpr uint32_t DEFAULT_WORKER_CREDIT = 1;  // jobs that a worker runs at once by default
constexpr uint32_t MAXIMUM_WORKER_CREDIT = 64; // jobs that a worker may run at once

constexpr uint32_t HIGH_PRIORITY_WEIGHT = 4;   // picks of the high priority lane in one round
constexpr uint32_t NORMAL_PRIORITY_WEIGHT = 2; // picks of the normal priority lane in one round
constexpr uint32_t LOW_PRIORITY_WEIGHT = 1;    // picks of the low priority lane in one round

constexpr size_t CLIENT_BURST_COUNT = 200; // submissions of a client in one burst
constexpr std::chrono::milliseconds CLIENT_REFILL_PERIOD_MSEC
    = 5ms; // time that allows one more submission of a client

constexpr uint32_t CHUNK_CREDIT_WINDOW = 8; // chunks that a client grants first
constexpr uint32_t CHUNK_CREDIT_STEP = 4;   // chunks that a client grants again after as many

constexpr uint32_t WORKER_LIVENESS_COUNT = 3; // silent heartbeat periods that expire a worker
constexpr std::chrono::milliseconds WORKER_HEARTBEAT_PERIOD_MSEC
    = Settings::HEARTBEAT_PERIOD_MSEC; // heartbeats between broker and worker
constexpr std::chrono::milliseconds WORKER_EXPIRY_TIMEOUT_MSEC
    = WORKER_HEARTBEAT_PERIOD_MSEC * WORKER_LIVENESS_COUNT; // silence that expires a worker
constexpr std::chrono::milliseconds QUEUE_PROBE_PERIOD_MSEC
    = 100ms; // period of the pipe depth requests of the queue probe in milliseconds
constexpr std::chrono::milliseconds BROKER_SILENCE_TIMEOUT_MSEC
    = WORKER_EXPIRY_TIMEOUT_MSEC; // silence of the broker that makes a worker reconnect
constexpr std::chrono::milliseconds CLIENT_PING_PERIOD_MSEC
    = Settings::HEARTBEAT_PERIOD_MSEC; // quiet time after which a client with open jobs asks
constexpr std::chrono::milliseconds DEFAULT_JOB_TIMEOUT_MSEC
    = 60 * 1000ms; // wait of a client for a job without a deadline
constexpr std::chrono::milliseconds RESULT_RETENTION_PERIOD_MSEC
    = 60 * 1000ms; // time that a finished job answers duplicates
constexpr std::chrono::milliseconds STATISTICS_PERIOD_MSEC
    = 1000ms; // period of the statistics publication
constexpr std::chrono::milliseconds PEER_STATE_PERIOD_MSEC
    = 1000ms; // period of the Binary Star state publication
constexpr std::chrono::milliseconds PEER_SILENCE_TIMEOUT_MSEC
    = 2 * PEER_STATE_PERIOD_MSEC; // silence after which the passive broker may take over
constexpr std::chrono::milliseconds DRAIN_TIMEOUT_MSEC
    = 30 * 1000ms; // longest drain of a broker or a worker
constexpr std::chrono::milliseconds JOURNAL_FLUSH_PERIOD_MSEC
    = 10ms; // longest wait of a batch of journal records

constexpr size_t JOURNAL_COMPACTION_RECORD_COUNT = 100000; // records that start a compaction
constexpr std::string_view JOURNAL_COMPACTION_SUFFIX = ".compact"; // suffix of a compacted journal
constexpr size_t WAIT_SAMPLE_COUNT = 1024; // waiting times kept per service for percentiles

constexpr uint32_t MAXIMUM_BATCH_COUNT = 1000000;                    // jobs of one submit-batch
constexpr uint64_t MAXIMUM_RESULT_SIZE = 1024 * 1024 * 1024;         // bytes of a rendered result
constexpr std::chrono::milliseconds DEFAULT_BURN_PERIOD_MSEC = 20ms; // busy time of a burn job
constexpr std::chrono::milliseconds MAXIMUM_BURN_PERIOD_MSEC
    = 60 * 60 * 1000ms; // longest busy time of a burn job

} // namespace netcom::JobqSettings

// check settings
static_assert(netcom::JobqSettings::MaximumPayloadSize >= 128,
              "Maximum payload size must be at least 128 bytes");
static_assert(netcom::JobqSettings::MAXIMUM_HEADER_KEY_COUNT <= netcom::Settings::MaximumMapSize,
              "Maximum header key count must be at most the maximum map size");
static_assert(netcom::JobqSettings::MAXIMUM_SERVICE_NAME_SIZE
                      + netcom::JobqSettings::MAXIMUM_PEER_NAME_SIZE * 3
                  < netcom::JobqSettings::JOB_HEADER_RESERVE_SIZE,
              "Job header reserve size must be above the names of a journal record");
static_assert(netcom::JobqSettings::WORKER_EXPIRY_TIMEOUT_MSEC
                  > netcom::JobqSettings::WORKER_HEARTBEAT_PERIOD_MSEC,
              "Worker expiry timeout must be above the worker heartbeat period");
static_assert(netcom::JobqSettings::PEER_SILENCE_TIMEOUT_MSEC
                  > netcom::JobqSettings::PEER_STATE_PERIOD_MSEC,
              "Peer silence timeout must be above the peer state period");
static_assert(netcom::JobqSettings::CHUNK_CREDIT_STEP <= netcom::JobqSettings::CHUNK_CREDIT_WINDOW,
              "Chunk credit step must be at most the chunk credit window");
static_assert(netcom::JobqSettings::MAXIMUM_ATTEMPT_COUNT >= 1,
              "Maximum attempt count must be at least 1 attempt");

#endif // NETCOM_JOBQ_SETTINGS_H
