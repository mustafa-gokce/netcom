#ifndef NETCOM_FLEET_SETTINGS_H
#define NETCOM_FLEET_SETTINGS_H

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <string_view>

#include "../../../core/include/Settings.h"

namespace netcom::FleetSettings {

using namespace std::chrono_literals;

constexpr uint16_t DEVICES_LIVE_PORT = 5560;         // live PUB of the devices without a proxy
constexpr uint16_t DEVICES_COMMAND_PORT = 5641;      // command ROUTER of the devices
constexpr uint16_t DEVICES_CONTROL_PORT = 5640;      // control endpoint of the devices
constexpr uint16_t PROXY_INGEST_PORT = 5561;         // XSUB that the devices publish to
constexpr uint16_t PROXY_PUBLIC_PORT = 5562;         // XPUB of the dashboards and the cache
constexpr uint16_t PROXY_DURABLE_INGEST_PORT = 5563; // PULL that the devices push batches to
constexpr uint16_t PROXY_ALERTER_PORT = 5567;        // lossless XPUB of the alerter
constexpr uint16_t PROXY_DURABLE_OUTPUT_PORT = 5568; // PUSH that the recorders pull batches from
constexpr uint16_t PROXY_CAPTURE_PORT = 5557;        // capture PUB of the steerable proxy
constexpr uint16_t PROXY_LEGACY_PORT = 5900;         // STREAM of the legacy gateway
constexpr uint16_t PROXY_CONTROL_PORT = 5591;        // control endpoint of the proxy
constexpr uint16_t PROXY_NODE_PORT_OFFSET = 100;     // port offset of every proxy node
constexpr uint16_t MAXIMUM_PROXY_NODE = 3;           // highest proxy node number
constexpr uint16_t CACHE_LAST_VALUE_PORT = 5564;     // XPUB of the last value cache
constexpr uint16_t CACHE_SNAPSHOT_PORT = 5565;       // ROUTER of the registry snapshots
constexpr uint16_t CACHE_UPDATE_PORT = 5569;         // XPUB of the registry updates
constexpr uint16_t CACHE_PRESENCE_PORT = 5559;       // PULL of the device presence updates
constexpr uint16_t CACHE_CONTROL_PORT = 5642;        // control endpoint of the cache
constexpr uint16_t RECORDER_CONTROL_PORT = 5643;     // control endpoint of the recorder
constexpr uint16_t ALERTER_CONTROL_PORT = 5644;      // control endpoint of the alerter
constexpr uint16_t ADMIN_ROLLOUT_PORT = 5566;        // ROUTER of the firmware rollout
constexpr uint16_t ADMIN_CONTROL_PORT = 5645;        // control endpoint of the rollout

constexpr size_t DEFAULT_DEVICE_COUNT = 100;     // simulated devices of a process
constexpr size_t MAXIMUM_DEVICE_COUNT = 100000;  // most simulated devices of a process
constexpr size_t DEFAULT_SENSOR_COUNT = 4;       // sensors of a simulated device
constexpr size_t MAXIMUM_SENSOR_COUNT = 8;       // sensor kinds that a device can have
constexpr size_t DEFAULT_SITE_COUNT = 4;         // sites that the devices spread over
constexpr size_t MAXIMUM_SITE_COUNT = 999;       // most sites of a fleet
constexpr size_t MAXIMUM_DEVICE_NUMBER = 9999;   // highest device number of a site
constexpr uint32_t DEFAULT_SAMPLE_RATE = 1;      // samples per second of a sensor
constexpr uint32_t MAXIMUM_SAMPLE_RATE = 1000;   // most samples per second of a sensor
constexpr uint32_t BURST_RATE_FACTOR = 10;       // rate factor of a device during a burst
constexpr uint32_t JITTER_PERCENT = 20;          // spread of the sample period in percent
constexpr uint32_t BURST_CHANCE_PER_MILLE = 2;   // chance of a burst per device and second
constexpr uint32_t DROPOUT_CHANCE_PER_MILLE = 1; // chance of a dropout per device and second
constexpr std::chrono::milliseconds BURST_DURATION_MSEC = 3 * 1000ms;    // length of a burst
constexpr std::chrono::milliseconds DROPOUT_DURATION_MSEC = 20 * 1000ms; // length of a dropout
constexpr size_t MAXIMUM_SECURED_DEVICES = 200; // devices of a process with a socket and key each

constexpr size_t MAXIMUM_BATCH_SAMPLE_COUNT
    = std::min(static_cast<size_t>(256), Settings::MaximumArraySize); // samples of one batch
constexpr std::chrono::milliseconds BATCH_PERIOD_MSEC = 1000ms; // time between two durable batches
constexpr size_t MAXIMUM_PENDING_BATCH_COUNT = 8; // batches of a device that wait for the durable path

constexpr int PUBLIC_SEND_HIGH_WATER_MARK = 10000;      // queued live messages of a dashboard
constexpr int ALERTER_SEND_HIGH_WATER_MARK = 100000;    // queued live messages of the alerter
constexpr int DURABLE_HIGH_WATER_MARK = 1000;           // queued batches of the durable path
constexpr int DASHBOARD_RECEIVE_HIGH_WATER_MARK = 1000; // received live messages of a dashboard
constexpr int ALERTER_RECEIVE_HIGH_WATER_MARK = 100000; // received live messages of the alerter
constexpr int RECORDER_RECEIVE_HIGH_WATER_MARK = 1000;  // received batches of a recorder
constexpr size_t MAXIMUM_ALERTER_PENDING_COUNT = 10000; // live messages that wait for the alerter
constexpr uint64_t MAXIMUM_SUBSCRIBER_LAG_COUNT
    = 10000; // missed messages after which a consumer gives up
constexpr size_t MAXIMUM_PREFIX_COUNTER_COUNT = 1024; // topic prefixes that the proxy counts
constexpr size_t DEFAULT_PREFIX_DEPTH = 1;            // topic levels of a counted prefix
constexpr size_t SHARD_VIRTUAL_NODE_COUNT = 64; // virtual nodes of every proxy node on the shard ring

constexpr size_t MAXIMUM_CACHED_TOPIC_COUNT = 100000; // topics of the last value cache
constexpr std::chrono::milliseconds CACHED_TOPIC_MAXIMUM_AGE_MSEC
    = 60 * 1000ms; // age that forgets a cached topic

constexpr std::chrono::milliseconds PRESENCE_TIME_TO_LIVE_MSEC
    = 10 * 1000ms; // silence after which the registry removes a device
constexpr std::chrono::milliseconds PRESENCE_RENEW_PERIOD_MSEC
    = 3 * 1000ms; // time between two presence updates of a device
constexpr size_t MAXIMUM_REGISTRY_ENTRY_COUNT = 100000; // devices of the registry
constexpr size_t SNAPSHOT_PAGE_ENTRY_COUNT
    = std::min(static_cast<size_t>(256),
               Settings::MaximumMessageSize / 128); // entries of a snapshot page within one frame
constexpr std::chrono::milliseconds REGISTRY_HEARTBEAT_PERIOD_MSEC
    = 1000ms; // time between two heartbeats of the registry
constexpr std::string_view REGISTRY_HEARTBEAT_TOPIC = "~registry"; // topic of the registry heartbeat

constexpr uint64_t DEFAULT_ROTATE_SIZE = 10 * 1024 * 1024; // bytes of a journal file
constexpr uint64_t MINIMUM_ROTATE_SIZE = 64 * 1024;        // smallest bytes of a journal file
constexpr size_t MAXIMUM_JOURNAL_FILE_COUNT
    = std::min(static_cast<size_t>(1024), Settings::MaximumArraySize); // journal files of an index
constexpr std::chrono::milliseconds RECORDER_FLUSH_PERIOD_MSEC
    = 1000ms; // time between two flushes of the journal
constexpr std::string_view INDEX_FILE_NAME = "fleet.index";               // name of the index file
constexpr std::string_view INDEX_TEMPORARY_FILE_NAME = "fleet.index.tmp"; // name of the new index
constexpr size_t INDEX_REPLACE_ATTEMPTS = 20; // tries to replace the index
constexpr std::chrono::milliseconds INDEX_REPLACE_DELAY_MSEC
    = 10ms; // wait for a reader of the index between two tries
constexpr std::string_view JOURNAL_FILE_PREFIX = "fleet-";   // start of a journal file name
constexpr std::string_view JOURNAL_FILE_SUFFIX = ".journal"; // end of a journal file name
constexpr uint32_t MAXIMUM_REPLAY_SPEED = 1000;              // fastest replay factor

constexpr size_t SPARKLINE_LENGTH = 20;               // values of a sparkline
constexpr size_t MAXIMUM_DASHBOARD_ROW_COUNT = 10000; // topics of the dashboard
constexpr std::chrono::milliseconds DASHBOARD_REFRESH_PERIOD_MSEC = 250ms; // time between two frames
constexpr std::chrono::milliseconds LIVE_SILENCE_MSEC
    = 5 * 1000ms; // silence of the live feed that starts a resynchronisation
constexpr std::chrono::milliseconds DEFAULT_DEVICE_SILENCE_MSEC
    = 5 * 1000ms;                                // silence after which a device is offline
constexpr size_t MAXIMUM_ALERT_RULE_COUNT = 256; // rules of an alerter

constexpr size_t WEB_MAXIMUM_FRAME_SIZE = 1024; // bytes of a relayed publication, topic and envelope
constexpr size_t WEB_MAXIMUM_SUBSCRIPTION_SIZE = 256; // bytes of a message from a browser
constexpr size_t WEB_MAXIMUM_CONNECTION_COUNT = 64;   // browsers of a web relay
constexpr int WEB_SEND_HIGH_WATER_MARK = 1000;        // queued live messages of a browser

constexpr int FLOOR_RATE = 1000; // kilobits per second of the epgm feed of the plant floor, ZMQ_RATE
constexpr int MINIMUM_FLOOR_RATE = 12;            // kilobits per second, below it OpenPGM aborts
constexpr size_t MAXIMUM_FLOOR_PANEL_COUNT = 100; // panels of one floor process

constexpr size_t MAXIMUM_LEGACY_PAYLOAD_SIZE = 64;       // payload bytes of a legacy frame
constexpr size_t MAXIMUM_LEGACY_CONNECTION_COUNT = 1000; // legacy devices of a gateway
constexpr size_t MAXIMUM_LEGACY_BUFFER_SIZE = 4096;      // unframed bytes of a legacy connection
constexpr size_t LEGACY_FRAME_BURST_COUNT = 50;          // frames of a legacy device in one burst
constexpr std::chrono::milliseconds LEGACY_FRAME_REFILL_PERIOD_MSEC
    = 20ms; // time that allows one more frame of a legacy device
constexpr std::chrono::milliseconds LEGACY_IDLE_TIMEOUT_MSEC
    = 60 * 1000ms; // silence after which a legacy connection is closed

constexpr size_t CHUNK_SIZE = std::min(static_cast<size_t>(16384),
                                       Settings::MaximumBinarySize / 2); // bytes of an image chunk
constexpr size_t CREDIT_WINDOW
    = std::min(static_cast<size_t>(4),
               Settings::MaximumPendingRequests);         // chunks of a device in flight
constexpr size_t MAXIMUM_CONCURRENT_TRANSFERS = 16;       // devices that download at once
constexpr uint64_t MAXIMUM_IMAGE_SIZE = 64 * 1024 * 1024; // bytes of a firmware image
constexpr uint32_t DEFAULT_HALT_PERCENT = 5; // failed devices of a wave that halt the rollout
constexpr std::chrono::milliseconds TRANSFER_IDLE_TIMEOUT_MSEC
    = 30 * 1000ms; // silence after which a transfer gives up its slot
constexpr std::chrono::milliseconds ROLLOUT_STATUS_PERIOD_MSEC
    = 5 * 1000ms; // time between two status reports of an idle device
constexpr std::chrono::milliseconds WAVE_TIMEOUT_MSEC
    = 10 * 60 * 1000ms; // time after which a wave counts its silent devices as failed
constexpr std::string_view ROLLOUT_TOPIC_PREFIX = "rollout."; // topic start of a manifest

constexpr std::chrono::milliseconds ALLOW_LIST_RELOAD_PERIOD_MSEC
    = 1000ms; // time between two checks of the allow-list file
constexpr size_t MAXIMUM_ALLOW_LIST_SIZE = 1024 * 1024;          // bytes of the allow-list file
constexpr std::string_view DEVICES_ZAP_DOMAIN = "fleet-devices"; // ZAP domain of the device sockets
constexpr std::string_view LIVE_ZAP_DOMAIN = "fleet-live";       // ZAP domain of the public XPUB
constexpr std::string_view ALERTER_ZAP_DOMAIN = "fleet-alerter"; // ZAP domain of the alerter XPUB
constexpr std::string_view RECORDER_ZAP_DOMAIN = "fleet-recorder"; // ZAP domain of the durable output
constexpr std::string_view ROLLOUT_ZAP_DOMAIN = "fleet-rollout"; // ZAP domain of the rollout server
constexpr std::string_view PROXY_KEY_NAME = "fleet-proxy";       // key file name of the proxy

constexpr uint64_t LOAD_START_RATE
    = 1000; // first rate of the smoke and the full load in messages per second
constexpr uint64_t SMOKE_LOAD_END_RATE = 10000; // last rate of the smoke load in messages per second
constexpr uint64_t FULL_LOAD_END_RATE = 100000; // last rate of the full load in messages per second
constexpr size_t LOAD_STEP_COUNT = 10;          // rate steps of a ramp
constexpr std::chrono::milliseconds LOAD_STEP_DURATION_MSEC = 2 * 1000ms;  // length of a ramp step
constexpr std::chrono::milliseconds SOAK_DURATION_MSEC = 10 * 60 * 1000ms; // length of a soak run

} // namespace netcom::FleetSettings

// check settings
static_assert(netcom::FleetSettings::MAXIMUM_BATCH_SAMPLE_COUNT >= 1,
              "Maximum batch sample count must be at least 1 sample");
static_assert(netcom::FleetSettings::SNAPSHOT_PAGE_ENTRY_COUNT >= 1,
              "Snapshot page entry count must be at least 1 entry");
static_assert(netcom::FleetSettings::MAXIMUM_JOURNAL_FILE_COUNT >= 2,
              "Maximum journal file count must be at least 2 files");
static_assert(netcom::FleetSettings::CHUNK_SIZE >= 256, "Chunk size must be at least 256 bytes");
static_assert(netcom::FleetSettings::CREDIT_WINDOW >= 1, "Credit window must be at least 1 chunk");
static_assert(netcom::FleetSettings::PRESENCE_TIME_TO_LIVE_MSEC
                  > netcom::FleetSettings::PRESENCE_RENEW_PERIOD_MSEC,
              "Presence time to live must be above the presence renew period");
static_assert(netcom::FleetSettings::MAXIMUM_SECURED_DEVICES * 4
                  < static_cast<size_t>(netcom::Settings::MAXIMUM_SOCKET_COUNT),
              "Secured devices must leave sockets of the context free");
static_assert(netcom::FleetSettings::MAXIMUM_DEVICE_NUMBER < 10000,
              "Maximum device number must fit four digits");
static_assert(netcom::FleetSettings::WEB_MAXIMUM_FRAME_SIZE <= netcom::Settings::MaximumMessageSize,
              "Web maximum frame size must be at most the maximum message size");
static_assert(netcom::FleetSettings::DEFAULT_ROTATE_SIZE
                  >= netcom::FleetSettings::MINIMUM_ROTATE_SIZE,
              "Default rotate size must be at least the minimum rotate size");

#endif // NETCOM_FLEET_SETTINGS_H
