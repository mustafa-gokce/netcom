#ifndef NETCOM_LEDGER_SETTINGS_H
#define NETCOM_LEDGER_SETTINGS_H

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <string_view>

#include "../../../core/include/Settings.h"

namespace netcom::LedgerSettings {

using namespace std::chrono_literals;

constexpr std::string_view ENDPOINT_PREFIX = "tcp://127.0.0.1:"; // start of every default endpoint
constexpr uint16_t SERVER_PORT = 5570;                           // port of the requests of shard 0
constexpr uint16_t AUDIT_PORT = 5572;          // port of the audit feed of shard 0
constexpr uint16_t SERVER_CONTROL_PORT = 5600; // port of the control endpoint of shard 0
constexpr uint16_t CLEARING_PORT = 5575;       // port of the requests of the clearing service
constexpr uint16_t CLEARING_CONTROL_PORT
    = 5605; // port of the control endpoint of the clearing service
constexpr uint16_t AUDIT_CONTROL_PORT = 5606; // port of the control endpoint of the audit follower

constexpr size_t MAXIMUM_SHARD_COUNT = 2;       // shards of the default port table
constexpr uint32_t SHARD_MAP_SEED = 1;          // seed of the shard ring, the same in every program
constexpr size_t SHARD_VIRTUAL_NODE_COUNT = 64; // virtual nodes of every shard on the ring
constexpr std::string_view SHARD_NAME_PREFIX = "shard-"; // start of a shard name, the index follows

constexpr std::string_view DEFAULT_DATABASE_PATH = "build/ledger.db"; // database of a server
constexpr std::string_view DEFAULT_KEY_DIRECTORY = "build/keys";      // directory of the key files
constexpr std::string_view DEFAULT_AUDIT_STORE_PATH = "build/audit.journal"; // store of the auditor
constexpr std::string_view DEFAULT_CLEARING_JOURNAL_PATH = "build/clearing.journal"; // saga log
constexpr std::string_view DEFAULT_CURRENCY_CODE = "EUR"; // currency of the client commands

constexpr std::string_view SERVER_KEY_NAME = "server";     // key pair of a ledger server
constexpr std::string_view CLEARING_KEY_NAME = "clearing"; // key pair of the clearing service
constexpr std::string_view AUDITOR_KEY_NAME = "auditor";   // key pair of the audit follower
constexpr std::string_view ACCESS_LIST_FILE_NAME = "ledger.access"; // allow-list in the key directory
constexpr std::string_view SESSION_KEY_FILE_NAME
    = "session.secret";                                       // session key in the key directory
constexpr std::string_view SESSION_FILE_SUFFIX = ".session";  // end of the session file of a client
constexpr std::string_view LEDGER_ZAP_DOMAIN = "ledger";      // ZAP domain of the request sockets
constexpr std::string_view AUDIT_ZAP_DOMAIN = "ledger-audit"; // ZAP domain of the audit feed
constexpr std::string_view TOKEN_AUDIENCE = "ledger";         // audience of the session tokens

constexpr size_t DEFAULT_WORKER_COUNT = 4;  // worker threads of a server
constexpr size_t MAXIMUM_WORKER_COUNT = 16; // most worker threads of a server
constexpr int64_t SCHEMA_VERSION = 1;       // version of the database schema
constexpr std::chrono::milliseconds DATABASE_BUSY_TIMEOUT_MSEC
    = 5 * 1000ms; // wait of a connection for the write lock in milliseconds
constexpr std::chrono::milliseconds STORAGE_PROBE_PERIOD_MSEC
    = 5 * 1000ms; // period of the write probes of a full database in milliseconds
constexpr std::chrono::milliseconds MAINTENANCE_PERIOD_MSEC
    = 60 * 1000ms; // period of the idempotency pruning in milliseconds

constexpr int64_t MAXIMUM_AMOUNT = 1000000000000000; // largest amount of one request in minor units
constexpr size_t MAXIMUM_ACCOUNT_NAME_LENGTH = 32;   // characters of a customer account name
constexpr size_t MAXIMUM_USER_NAME_LENGTH = 32;      // characters of a user name
constexpr size_t MINIMUM_PASSWORD_LENGTH = 8;        // bytes of the shortest password
constexpr size_t MAXIMUM_PASSWORD_LENGTH = 128;      // bytes of the longest password
constexpr size_t MAXIMUM_TOKEN_SIZE = 512;           // bytes of a session token on the wire
constexpr size_t MAXIMUM_STATEMENT_LINE_COUNT = 100; // lines of one statement page
constexpr size_t MAXIMUM_AUDIT_RANGE_COUNT = 64;     // records of one audit range response

constexpr std::chrono::milliseconds REPLAY_WINDOW_MSEC
    = 120 * 1000ms; // largest age or lead of the sent time of a request in milliseconds
constexpr std::chrono::milliseconds IDEMPOTENCY_RETENTION_MSEC
    = 24 * 60 * 60 * 1000ms; // time that a stored response is kept in milliseconds

constexpr std::chrono::milliseconds SESSION_LIFETIME_MSEC
    = 15 * 60 * 1000ms;                             // lifetime of a session token in milliseconds
constexpr uint32_t MAXIMUM_LOGIN_FAILURE_COUNT = 5; // failed logins of a user before the lockout
constexpr std::chrono::milliseconds LOGIN_FAILURE_PERIOD_MSEC
    = 10 * 60 * 1000ms; // window in which the failed logins of a user count in milliseconds
constexpr std::chrono::milliseconds LOGIN_LOCKOUT_PERIOD_MSEC
    = 15 * 60 * 1000ms; // lockout of a user after too many failed logins in milliseconds
constexpr size_t MAXIMUM_LOGIN_FAILURE_USER_COUNT = 10000; // users that the lockout table tracks

constexpr std::chrono::milliseconds AUDIT_POLL_PERIOD_MSEC
    = 50ms; // period of the outbox polls of the audit publisher in milliseconds
constexpr std::chrono::milliseconds AUDIT_HEAD_PERIOD_MSEC
    = 1000ms; // period of the audit head publications in milliseconds
constexpr size_t MAXIMUM_BUFFERED_AUDIT_RECORD_COUNT = 1024; // records that wait for a gap fill

constexpr uint32_t SAGA_MAXIMUM_STEP_ATTEMPTS = 10; // attempts of a saga step before the report
constexpr std::chrono::milliseconds SAGA_RETRY_PERIOD_MSEC
    = 1000ms; // first wait before a saga step is sent again in milliseconds
constexpr std::chrono::milliseconds SAGA_MAXIMUM_RETRY_PERIOD_MSEC
    = 30 * 1000ms; // longest wait before a saga step is sent again in milliseconds
constexpr size_t MAXIMUM_OPEN_SAGA_COUNT = 10000; // open sagas of the clearing service

constexpr size_t LOAD_ACCOUNT_COUNT = 100;       // accounts of a load run
constexpr int64_t LOAD_OPENING_AMOUNT = 1000000; // opening deposit of a load account in minor units
constexpr size_t SMOKE_CLIENT_COUNT = 4;         // clients of a smoke load run
constexpr size_t SMOKE_TRANSFER_COUNT = 200;     // transfers of a smoke load run
constexpr size_t FULL_CLIENT_COUNT = 16;         // clients of a full load run
constexpr size_t FULL_TRANSFER_COUNT = 20000;    // transfers of a full load run
constexpr std::chrono::milliseconds SOAK_DURATION_MSEC
    = 10 * 60 * 1000ms; // run time of a soak load run in milliseconds

constexpr std::string_view DEFAULT_FORWARD_STORE_PATH
    = "build/audit-forward.journal"; // verified audit records of the forwarder
constexpr std::string_view DEFAULT_FORWARD_CHECKPOINT_PATH
    = "build/audit-forward.checkpoint";                  // acknowledged sequences of the forwarder
constexpr std::string_view FORWARD_TAG = "ledger.audit"; // tag of the shipped audit records in Fluentd
constexpr size_t FORWARD_BATCH_COUNT = 100;              // most records of one chunk
constexpr size_t FORWARD_PENDING_COUNT = 1000; // most records read from the store ahead of the chunks
constexpr size_t FORWARD_CHUNK_SIZE
    = 49152; // most bytes of the entries of one chunk, below the binary limit
constexpr size_t FORWARD_ACK_BUFFER_SIZE
    = 4096; // most bytes of acknowledgements that wait for their end
constexpr std::chrono::milliseconds FORWARD_ACK_TIMEOUT_MSEC
    = 2 * 1000ms; // wait for the acknowledgement of a chunk before its resend in milliseconds
constexpr std::chrono::milliseconds FORWARD_TAIL_PERIOD_MSEC
    = 100ms; // period of the reads of new records of the store in milliseconds

} // namespace netcom::LedgerSettings

// check settings
static_assert(netcom::LedgerSettings::REPLAY_WINDOW_MSEC
                  > (netcom::Settings::MAXIMUM_RETRY_COUNT + 1)
                        * (netcom::Settings::REQUEST_TIMEOUT_MSEC
                           + netcom::Settings::RETRY_MAXIMUM_DELAY_MSEC),
              "Replay window must be above the whole retry span of a request");
static_assert(netcom::LedgerSettings::IDEMPOTENCY_RETENTION_MSEC
                  >= netcom::LedgerSettings::REPLAY_WINDOW_MSEC,
              "Idempotency retention must be at least the replay window");
static_assert(netcom::LedgerSettings::MAXIMUM_WORKER_COUNT
                  >= netcom::LedgerSettings::DEFAULT_WORKER_COUNT,
              "Maximum worker count must be at least the default worker count");
static_assert(netcom::LedgerSettings::MAXIMUM_PASSWORD_LENGTH
                  > netcom::LedgerSettings::MINIMUM_PASSWORD_LENGTH,
              "Maximum password length must be above the minimum password length");
static_assert(netcom::LedgerSettings::SAGA_MAXIMUM_RETRY_PERIOD_MSEC
                  >= netcom::LedgerSettings::SAGA_RETRY_PERIOD_MSEC,
              "Saga maximum retry period must be at least the saga retry period");
static_assert(netcom::LedgerSettings::MAXIMUM_SHARD_COUNT
                  <= netcom::LedgerSettings::AUDIT_PORT - netcom::LedgerSettings::SERVER_PORT,
              "Maximum shard count must keep the server ports below the audit ports");

#endif // NETCOM_LEDGER_SETTINGS_H
