#include <algorithm>
#include <chrono>
#include <cstdint>
#include <fstream>
#include <memory>
#include <string>
#include <vector>

#include "../../../core/include/HostClock.h"
#include "../../../core/include/Settings.h"
#include "../../../core/include/Utils.h"
#include "../../../security/include/AccessPolicy.h"
#include "../../../security/include/Crypto.h"
#include "../../../security/include/CurveKeyPair.h"
#include "../../../security/include/CurveKeys.h"
#include "../../../security/include/KeyStore.h"
#include "../../../security/include/ZapHandler.h"
#include "../../../transport/include/Context.h"
#include "../../../transport/include/SocketOptions.h"
#include "../../common/include/CommandLine.h"
#include "../../common/include/CommonSettings.h"
#include "../../common/include/ProgramRunner.h"
#include "../include/FleetDefinitions.h"
#include "../include/FleetSecurity.h"
#include "../include/FleetSettings.h"
#include "../include/RolloutServer.h"

/*
 * Add the options of the program to its command line.
 */
void addOptions(netcom::CommandLine::CommandLine &commandLine);

/*
 * Run the program with its parsed command line and get its exit code.
 */
[[nodiscard]] int run(const netcom::CommandLine::CommandLine &commandLine);

/*
 * Enrol a device: its key pair, its allow-list line and the printed record without the secret key.
 */
[[nodiscard]] int runEnrol(const netcom::CommandLine::CommandLine &commandLine);

/*
 * Revoke a device: remove its lines, or the line of one key, from the allow-list.
 */
[[nodiscard]] int runRevoke(const netcom::CommandLine::CommandLine &commandLine);

/*
 * Serve the image to the waves of the plan, print a line per ended wave and exit with 1 after a halt.
 */
[[nodiscard]] int runRollout(const netcom::CommandLine::CommandLine &commandLine);

/*
 * Read a firmware image of at most the maximum image size.
 */
[[nodiscard]] bool readImage(const std::string &path,
                             std::vector<uint8_t> &image,
                             std::string &reason);

/*
 * Read a halt percent such as 5%, from 0% to 100%.
 */
[[nodiscard]] bool readHaltPercent(const std::string &text, uint32_t &haltPercent);

/*
 * Set the CURVE server options of the ROUTER with the proxy key pair, the devices know its public key.
 */
[[nodiscard]] bool setRolloutSecurity(const std::string &keyDirectory,
                                      netcom::SocketOptions::SocketOptions &socketOptions,
                                      std::string &reason);

/*
 * Get the hash of the image as one word of hex digits, the form of b2sum -l 256.
 */
[[nodiscard]] std::string getHashText(const std::vector<uint8_t> &hash);

/*
 * Get the line of an ended wave.
 */
[[nodiscard]] std::string getWaveReportLine(const netcom::RolloutServer::WaveReport &waveReport);

/*
 * Print the lines of the waves that ended since the last call, a wave ends when a later one opened or the rollout ended.
 */
void printEndedWaves(const netcom::RolloutServer::RolloutServer &rolloutServer,
                     size_t &printedCount);

/*
 * Main entry point of the executable.
 */
int main(int argc, char *argv[]);

int main(int argc, char *argv[])
{
    using namespace netcom;

    // command line must be valid, the usage text and the version answer on the standard output
    const std::string versionText = std::string(APP_VERSION_STRING) + " (" + APP_GIT_HASH + ")";
    CommandLine::CommandLine commandLine("netcom_fleet_admin", versionText);
    addOptions(commandLine);
    int exitCode = 0;
    if (!commandLine.parse(argc, argv, exitCode)) {
        return exitCode;
    }

    // run the program
    return run(commandLine);
}

void addOptions(netcom::CommandLine::CommandLine &commandLine)
{
    using namespace netcom;

    // the command and its device stand outside the options
    commandLine.setArguments("enrol|revoke|rollout [DEVICE]", 1, 2);

    // enrol and revoke
    commandLine.addTextOption("--keys",
                              "DIR",
                              "directory of the key files, it must exist",
                              "build/keys");
    commandLine.addTextOption("--allow-list",
                              "FILE",
                              "allow-list file of the fleet",
                              "build/keys/allow-list.txt");
    commandLine.addTextOption(
        "--public-key",
        "KEY",
        "public key of the line that revoke removes, empty for every line of the device",
        "");
    commandLine.addTextOption("--proxy",
                              "ENDPOINT",
                              "ingest endpoint of the proxy for the enrolment record",
                              "tcp://127.0.0.1:" + std::to_string(FleetSettings::PROXY_INGEST_PORT));

    // rollout
    commandLine.addTextOption("--image", "FILE", "firmware image of the rollout", "");
    commandLine.addTextOption("--firmware", "VERSION", "firmware version of the image", "2.1.0");
    commandLine.addTextOption("--plan",
                              "PLAN",
                              "waves of the rollout",
                              "canary:site1,waves:site2..site4");
    commandLine.addTextOption("--halt-at",
                              "PERCENT",
                              "failed devices of a wave that halt the rollout, such as 5%",
                              "5%");
    commandLine.addNumberOption("--rollout-id", "N", "id of the rollout", 1, 1, UINT32_MAX);
    commandLine.addNumberOption("--concurrency",
                                "N",
                                "devices that download at once",
                                FleetSettings::MAXIMUM_CONCURRENT_TRANSFERS,
                                1,
                                1000);
    commandLine.addTextOption("--rollout",
                              "ENDPOINT",
                              "ROUTER that the devices fetch from",
                              "tcp://127.0.0.1:"
                                  + std::to_string(FleetSettings::ADMIN_ROLLOUT_PORT));
    commandLine.addTextOption("--announce",
                              "ENDPOINT",
                              "ingest XSUB of the proxy for the manifests, empty for none",
                              "tcp://127.0.0.1:" + std::to_string(FleetSettings::PROXY_INGEST_PORT));
    static constexpr uint64_t secondMilliseconds = 1000;
    static constexpr uint64_t mostWaveTimeoutSeconds = 24 * 60 * 60;
    commandLine.addNumberOption("--wave-timeout",
                                "SECONDS",
                                "time after which the silent devices of a wave count as failed",
                                static_cast<uint64_t>(FleetSettings::WAVE_TIMEOUT_MSEC.count())
                                    / secondMilliseconds,
                                1,
                                mostWaveTimeoutSeconds);
    commandLine.addFlag(
        "--secure",
        "serve the rollout with CURVE: the key pair fleet-proxy of --keys and the allow-list");
    ProgramRunner::addControlOption(commandLine,
                                    "tcp://127.0.0.1:"
                                        + std::to_string(FleetSettings::ADMIN_CONTROL_PORT));
    commandLine.addNote("commands:");
    commandLine.addNote(
        "  enrol DEVICE    write a key pair, add it to the allow-list, print the record");
    commandLine.addNote("  revoke DEVICE   remove the lines of a device from the allow-list");
    commandLine.addNote(
        "  rollout         serve the image to the waves of the plan and report them");
    commandLine.addNote(
        "enrol needs the public key fleet-proxy in --keys: netcom_cli keygen --name fleet-proxy.");
    commandLine.addNote("rollout exits with 1 when a wave halted it or it stopped before its end.");
}

int run(const netcom::CommandLine::CommandLine &commandLine)
{
    using namespace netcom;

    // the command decides the work, enrol and revoke name a device
    const std::vector<std::string> &arguments = commandLine.getArguments();
    const std::string &command = arguments.front();
    if (command == "rollout") {
        if (arguments.size() != 1) {
            return commandLine.refuse("rollout takes no device");
        }
        return runRollout(commandLine);
    }
    if (command != "enrol" && command != "revoke") {
        return commandLine.refuse("the command " + command + " is not enrol, revoke or rollout");
    }
    if (arguments.size() != 2) {
        return commandLine.refuse(command + " needs a device such as site1.dev0042");
    }
    return command == "enrol" ? runEnrol(commandLine) : runRevoke(commandLine);
}

int runEnrol(const netcom::CommandLine::CommandLine &commandLine)
{
    using namespace netcom;

    // the record needs the public key of the proxy, so nothing is written without it
    const std::string deviceName = commandLine.getArguments().back();
    const std::string keyDirectory = commandLine.getText("--keys");
    const KeyStore::KeyStore keyStore(keyDirectory);
    std::string proxyPublicKey;
    if (keyStore.loadPublicKey(std::string(FleetSettings::PROXY_KEY_NAME), proxyPublicKey)
        != CurveKeys::KeyStatusType::VALID) {
        Utils::printErrorLine("netcom_fleet_admin: the public key "
                              + std::string(FleetSettings::PROXY_KEY_NAME)
                              + " can not be read from " + keyDirectory
                              + ", write it with netcom_cli keygen --directory " + keyDirectory
                              + " --name " + std::string(FleetSettings::PROXY_KEY_NAME));
        return CommonSettings::FAILED_EXIT_CODE;
    }

    // key pair and allow-list line
    const std::string allowListPath = commandLine.getText("--allow-list");
    std::string publicKey;
    std::string errorText;
    if (!FleetSecurity::enrolDevice(keyStore, allowListPath, deviceName, publicKey, errorText)) {
        Utils::printErrorLine("netcom_fleet_admin: " + errorText);
        return CommonSettings::FAILED_EXIT_CODE;
    }

    // the one-time record, the secret key stays in its file
    HostClock::HostClock hostClock;
    Utils::printLine("enrolled " + deviceName + " in " + allowListPath + ", key files "
                     + keyStore.getPublicKeyPath(FleetDefinitions::getKeyName(deviceName)) + " and "
                     + keyStore.getSecretKeyPath(FleetDefinitions::getKeyName(deviceName)));
    std::string recordText = FleetSecurity::getEnrolmentRecordText(deviceName,
                                                                   publicKey,
                                                                   proxyPublicKey,
                                                                   commandLine.getText("--proxy"),
                                                                   hostClock.getWallTime());
    if (!recordText.empty() && recordText.back() == '\n') {
        recordText.pop_back();
    }
    Utils::printLine(recordText);
    return CommonSettings::SUCCEEDED_EXIT_CODE;
}

int runRevoke(const netcom::CommandLine::CommandLine &commandLine)
{
    using namespace netcom;

    // remove the lines through a temporary file
    const std::string deviceName = commandLine.getArguments().back();
    const std::string allowListPath = commandLine.getText("--allow-list");
    const std::string publicKey = commandLine.getText("--public-key");
    size_t removedCount = 0;
    std::string errorText;
    if (!FleetSecurity::revokeDevice(allowListPath, deviceName, publicKey, removedCount, errorText)) {
        Utils::printErrorLine("netcom_fleet_admin: " + errorText);
        return CommonSettings::FAILED_EXIT_CODE;
    }

    // a revoke that removed nothing names a device or key that the list does not hold
    if (removedCount == 0) {
        Utils::printErrorLine("netcom_fleet_admin: " + allowListPath + " holds no line of "
                              + deviceName + (publicKey.empty() ? std::string() : " with that key"));
        return CommonSettings::FAILED_EXIT_CODE;
    }
    Utils::printLine("revoked " + std::to_string(removedCount) + " line(s) of " + deviceName
                     + " in " + allowListPath + ", the proxy refuses their next handshake");
    return CommonSettings::SUCCEEDED_EXIT_CODE;
}

int runRollout(const netcom::CommandLine::CommandLine &commandLine)
{
    using namespace netcom;

    // the image and the halt percent must be valid before anything starts
    std::vector<uint8_t> image;
    std::string reason;
    if (!readImage(commandLine.getText("--image"), image, reason)) {
        return commandLine.refuse(reason);
    }
    RolloutServer::RolloutConfiguration rolloutConfiguration;
    if (!readHaltPercent(commandLine.getText("--halt-at"), rolloutConfiguration.haltPercent)) {
        return commandLine.refuse("--halt-at must be a percent from 0% to 100%, such as 5%");
    }

    // the plan must parse here, so its error reaches the user at once
    RolloutPlan::RolloutPlan rolloutPlan(rolloutConfiguration.haltPercent);
    if (!rolloutPlan.parse(commandLine.getText("--plan"), reason)) {
        return commandLine.refuse("--plan " + reason);
    }

    // choices of the rollout
    static constexpr int64_t secondMilliseconds = 1000;
    rolloutConfiguration.rolloutEndpoint = commandLine.getText("--rollout");
    rolloutConfiguration.announceEndpoint = commandLine.getText("--announce");
    rolloutConfiguration.rolloutId = commandLine.getNumber("--rollout-id");
    rolloutConfiguration.version = commandLine.getText("--firmware");
    rolloutConfiguration.planText = commandLine.getText("--plan");
    rolloutConfiguration.maximumConcurrentTransfers = static_cast<size_t>(
        commandLine.getNumber("--concurrency"));
    rolloutConfiguration.waveTimeout = std::chrono::milliseconds(
        static_cast<int64_t>(commandLine.getNumber("--wave-timeout")) * secondMilliseconds);

    // the secured rollout is a CURVE server under the allow-list, which the loop reads again when it changes
    const bool secured = commandLine.getFlag("--secure");
    FleetSecurity::FleetSecurity fleetSecurity(commandLine.getText("--allow-list"));
    if (secured) {
        bool changed = false;
        if (!setRolloutSecurity(commandLine.getText("--keys"),
                                rolloutConfiguration.rolloutSocketOptions,
                                reason)
            || !fleetSecurity.reload(changed, reason)) {
            return commandLine.refuse(reason);
        }
    }

    // the ZAP handler starts before the ROUTER binds, the server runs in its thread while this one reports
    HostClock::HostClock hostClock;
    Context::Context context;
    ProgramRunner::ProgramRunner programRunner(context, hostClock, "netcom_fleet_admin");
    std::unique_ptr<ZapHandler::ZapHandler> zapHandler(nullptr);
    if (secured) {
        zapHandler.reset(
            new ZapHandler::ZapHandler(context, hostClock, fleetSecurity.getAccessPolicy()));
        if (!zapHandler->start()) {
            Utils::printErrorLine("netcom_fleet_admin: the ZAP handler did not start");
            return CommonSettings::FAILED_EXIT_CODE;
        }
    }
    RolloutServer::RolloutServer rolloutServer(context,
                                               hostClock,
                                               "rollout",
                                               rolloutConfiguration,
                                               image);
    if (!programRunner.start(commandLine.getText(std::string(CommonSettings::CONTROL_OPTION)))) {
        return CommonSettings::FAILED_EXIT_CODE;
    }
    Utils::logDebug("Starting the RolloutServer on " + rolloutConfiguration.rolloutEndpoint);
    if (!rolloutServer.start()) {
        Utils::printErrorLine("netcom_fleet_admin: the rollout server did not start");
        return CommonSettings::FAILED_EXIT_CODE;
    }
    ProgramRunner::printStarted("RolloutServer", rolloutServer.getRolloutEndpoint());

    // the manifest that the devices check the image against
    std::vector<uint8_t> hash;
    [[maybe_unused]] const bool hashed = Crypto::getHash(image.data(), image.size(), hash);
    const uint64_t chunkCount = (image.size() + FleetSettings::CHUNK_SIZE - 1)
                                / FleetSettings::CHUNK_SIZE;
    Utils::printLine("manifest: rollout " + std::to_string(rolloutConfiguration.rolloutId)
                     + ", version " + rolloutConfiguration.version + ", "
                     + std::to_string(image.size()) + " bytes, " + std::to_string(chunkCount)
                     + " chunks of " + std::to_string(FleetSettings::CHUNK_SIZE) + " bytes, hash "
                     + getHashText(hash));

    // serve the control endpoint and print every wave that ended until the rollout ends or a stop
    size_t printedCount = 0;
    std::chrono::milliseconds nextReloadTime = hostClock.getTime()
                                               + FleetSettings::ALLOW_LIST_RELOAD_PERIOD_MSEC;
    while (programRunner.serve(Settings::POLL_PERIOD_MSEC)) {
        // report the waves and the counters
        printEndedWaves(rolloutServer, printedCount);
        const RolloutServer::RolloutStatistics rolloutStatistics = rolloutServer
                                                                       .getRolloutStatistics();
        programRunner.setStatistic("transfers", rolloutStatistics.transferCount);
        programRunner.setStatistic("chunks", rolloutStatistics.chunkCount);
        programRunner.setStatistic("bytes", rolloutStatistics.byteCount);
        programRunner.setStatistic("busy", rolloutStatistics.busyCount);
        programRunner.setStatistic("credit", rolloutStatistics.creditCount);
        programRunner.setStatistic("stale", rolloutStatistics.staleCount);
        programRunner.setStatistic("released", rolloutStatistics.releasedCount);
        programRunner.setStatistic("manifests", rolloutStatistics.manifestCount);

        // a revoked or a new key counts from the next handshake
        const std::chrono::milliseconds currentTime = hostClock.getTime();
        if (zapHandler != nullptr && currentTime >= nextReloadTime) {
            nextReloadTime = currentTime + FleetSettings::ALLOW_LIST_RELOAD_PERIOD_MSEC;
            bool changed = false;
            std::string reloadReason;
            if (!fleetSecurity.reload(changed, reloadReason)) {
                Utils::logWarning("netcom_fleet_admin: " + reloadReason);
            } else if (changed) {
                zapHandler->reloadAccessPolicy(fleetSecurity.getAccessPolicy());
            }
        }

        // the rollout ends with its last wave or a halt, a server that stopped on its own is a failure
        if (rolloutServer.getComplete() || rolloutServer.getHalted()
            || !rolloutServer.getRunning()) {
            break;
        }
    }

    // the last waves and the end of the rollout
    Utils::logDebug("Closing the RolloutServer");
    rolloutServer.stop();
    printEndedWaves(rolloutServer, printedCount);
    const std::vector<RolloutServer::WaveReport> waveReports = rolloutServer.getWaveReports();
    int exitCode = CommonSettings::FAILED_EXIT_CODE;
    if (rolloutServer.getHalted() && !waveReports.empty()) {
        Utils::printLine("halted at " + waveReports.back().name);
    } else if (rolloutServer.getComplete()) {
        Utils::printLine("rollout complete");
        exitCode = CommonSettings::SUCCEEDED_EXIT_CODE;
    } else {
        Utils::printLine("rollout stopped before its end");
    }
    Utils::printLine("Closed RolloutServer");
    if (zapHandler != nullptr) {
        zapHandler->stop();
    }
    programRunner.close();
    return exitCode;
}

bool readImage(const std::string &path, std::vector<uint8_t> &image, std::string &reason)
{
    using namespace netcom;

    // file must open
    std::ifstream stream(path, std::ios::in | std::ios::binary);
    if (path.empty() || !stream.is_open()) {
        reason = "--image " + path + " can not be opened";
        return false;
    }

    // size must fit a manifest before the image is read
    stream.seekg(0, std::ios::end);
    const std::streamoff fileSize = stream.tellg();
    stream.seekg(0, std::ios::beg);
    if (fileSize < 1 || static_cast<uint64_t>(fileSize) > FleetSettings::MAXIMUM_IMAGE_SIZE) {
        reason = "--image " + path + " must hold 1 to "
                 + std::to_string(FleetSettings::MAXIMUM_IMAGE_SIZE) + " bytes";
        return false;
    }

    // read the whole image
    std::vector<uint8_t> imageBytes(static_cast<size_t>(fileSize));
    stream.read(reinterpret_cast<char *>(imageBytes.data()), static_cast<std::streamsize>(fileSize));
    if (stream.gcount() != static_cast<std::streamsize>(fileSize)) {
        reason = "--image " + path + " can not be read";
        return false;
    }

    // image read successfully
    image = imageBytes;
    return true;
}

bool readHaltPercent(const std::string &text, uint32_t &haltPercent)
{
    using namespace netcom;

    // text must be a number and the percent sign
    if (text.size() < 2 || text.back() != '%') {
        return false;
    }
    uint32_t percent = 0;
    static constexpr uint32_t mostPercent = 100;
    if (!Utils::parseUint32(std::string_view(text).substr(0, text.size() - 1), percent)
        || percent > mostPercent) {
        return false;
    }

    // percent read successfully
    haltPercent = percent;
    return true;
}

bool setRolloutSecurity(const std::string &keyDirectory,
                        netcom::SocketOptions::SocketOptions &socketOptions,
                        std::string &reason)
{
    using namespace netcom;

    // the key pair of the proxy, whose public key every enrolment record carries
    const KeyStore::KeyStore keyStore(keyDirectory);
    CurveKeyPair::CurveKeyPair curveKeyPair;
    if (keyStore.loadKeyPair(std::string(FleetSettings::PROXY_KEY_NAME), curveKeyPair)
        != CurveKeys::KeyStatusType::VALID) {
        reason = "the key pair " + std::string(FleetSettings::PROXY_KEY_NAME)
                 + " can not be read from " + keyDirectory;
        return false;
    }

    // the ROUTER is the CURVE server of the rollout domain
    socketOptions.mechanismType = Definitions::MechanismType::CURVE;
    socketOptions.curveServer = true;
    socketOptions.curvePublicKey = curveKeyPair.publicKey;
    socketOptions.curveSecretKey = curveKeyPair.secretKey;
    socketOptions.zapDomain = std::string(FleetSettings::ROLLOUT_ZAP_DOMAIN);

    // security set successfully
    return true;
}

std::string getHashText(const std::vector<uint8_t> &hash)
{
    using namespace netcom;

    // two digits per byte without a separator
    static constexpr size_t byteDigitCount = 2;
    std::string hashText;
    std::for_each(hash.cbegin(), hash.cend(), [&hashText](const uint8_t byte) {
        // add the digits of the byte
        hashText += Utils::getHexText(byte, byteDigitCount);
    });
    return hashText;
}

std::string getWaveReportLine(const netcom::RolloutServer::WaveReport &waveReport)
{
    using namespace netcom;

    // counts, bytes and time of the wave in seconds with one decimal
    static constexpr double secondMilliseconds = 1000.0;
    static constexpr int decimalCount = 1;
    return waveReport.name + ": devices " + std::to_string(waveReport.deviceCount) + ", updated "
           + std::to_string(waveReport.updatedCount) + ", resumed "
           + std::to_string(waveReport.resumedCount) + ", failed "
           + std::to_string(waveReport.failedCount) + ", bytes "
           + std::to_string(waveReport.byteCount) + ", time "
           + Utils::getDecimalText(static_cast<double>(waveReport.duration.count())
                                       / secondMilliseconds,
                                   decimalCount)
           + " s" + (waveReport.complete ? std::string() : std::string(", timed out"))
           + (waveReport.halted ? std::string(", halted") : std::string());
}

void printEndedWaves(const netcom::RolloutServer::RolloutServer &rolloutServer, size_t &printedCount)
{
    using namespace netcom;

    // every wave before the open one ended, the last one too when the rollout ended before the reports were read
    const bool rolloutEnded = rolloutServer.getComplete() || rolloutServer.getHalted();
    const std::vector<RolloutServer::WaveReport> waveReports = rolloutServer.getWaveReports();
    const size_t endedCount = rolloutEnded || waveReports.empty() ? waveReports.size()
                                                                  : waveReports.size() - 1;
    while (printedCount < endedCount) {
        Utils::printLine(getWaveReportLine(waveReports.at(printedCount)));
        ++printedCount;
    }
}
