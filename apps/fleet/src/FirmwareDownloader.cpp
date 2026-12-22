#include "../include/FirmwareDownloader.h"

#include <algorithm>
#include <cstddef>

#include "../../../security/include/Crypto.h"

namespace netcom::FirmwareDownloader {

namespace {

/*
 * Get the parts of a version between its dots, a version without a dot is one part.
 */
[[nodiscard]] std::vector<std::string> getVersionParts(const std::string_view version)
{
    // cut the text at every dot
    std::vector<std::string> versionParts;
    size_t partStart = 0;
    while (true) {
        const size_t dotIndex = version.find(FleetDefinitions::TOPIC_SEPARATOR, partStart);
        if (dotIndex == std::string_view::npos) {
            versionParts.emplace_back(version.substr(partStart));
            return versionParts;
        }
        versionParts.emplace_back(version.substr(partStart, dotIndex - partStart));
        partStart = dotIndex + 1;
    }
}

/*
 * Get whether a version part holds only decimal digits.
 */
[[nodiscard]] bool getNumberPart(const std::string &versionPart)
{
    // part must be digits only
    return !versionPart.empty()
           && std::all_of(versionPart.cbegin(), versionPart.cend(), [](const char character) {
                  // compare with the digit range
                  return character >= '0' && character <= '9';
              });
}

/*
 * Get the order of two version parts: below zero, zero or above zero.
 * Two parts of digits compare as numbers of any length, other parts as text.
 */
[[nodiscard]] int getPartOrder(const std::string &versionPart, const std::string &otherVersionPart)
{
    // parts that are not both numbers compare as text
    if (!getNumberPart(versionPart) || !getNumberPart(otherVersionPart)) {
        return versionPart.compare(otherVersionPart);
    }

    // numbers without their leading zeros compare by length first
    const std::string number = versionPart.substr(
        std::min(versionPart.find_first_not_of('0'), versionPart.size()));
    const std::string otherNumber = otherVersionPart.substr(
        std::min(otherVersionPart.find_first_not_of('0'), otherVersionPart.size()));
    if (number.size() != otherNumber.size()) {
        return number.size() < otherNumber.size() ? -1 : 1;
    }
    return number.compare(otherNumber);
}

/*
 * Get whether a version is newer than another one, compared part by part from the left.
 * A version with more parts is newer when the parts of the shorter one are equal, so 2.1.1 is newer than 2.1.
 */
[[nodiscard]] bool getNewerVersion(const std::string_view version,
                                   const std::string_view otherVersion)
{
    // compare the parts that both versions have
    const std::vector<std::string> versionParts = getVersionParts(version);
    const std::vector<std::string> otherVersionParts = getVersionParts(otherVersion);
    const size_t commonCount = std::min(versionParts.size(), otherVersionParts.size());
    for (size_t partIndex = 0; partIndex < commonCount; ++partIndex) {
        const int partOrder = getPartOrder(versionParts.at(partIndex),
                                           otherVersionParts.at(partIndex));
        if (partOrder != 0) {
            return partOrder > 0;
        }
    }

    // equal common parts, the longer version is the newer one
    return versionParts.size() > otherVersionParts.size();
}

} // namespace

FirmwareDownloader::FirmwareDownloader(const std::string_view deviceName,
                                       const std::string_view firmwareVersion,
                                       const size_t creditWindow)
    : deviceName(deviceName)
    , creditWindow(std::max(creditWindow, static_cast<size_t>(1)))
    , firmwareVersion(firmwareVersion)
    , rolloutStateType(FleetDefinitions::RolloutStateType::IDLE)
    , rolloutId(0)
    , imageVersion()
    , imageSize(0)
    , chunkSize(0)
    , chunkCount(0)
    , imageHash()
    , image()
    , receivedChunks()
    , inFlightChunks()
    , nextChunkIndex(0)
    , confirmedChunkCount(0)
    , resumeCount(0)
    , detail()
{}

bool FirmwareDownloader::onReceivedManifest(const FleetMessages::Manifest &manifest)
{
    // manifest must be valid and belong to a newer rollout than the one in progress
    if (!manifest.getValid() || manifest.getRolloutId() <= this->rolloutId) {
        return false;
    }

    // image must be newer than the running firmware
    if (!getNewerVersion(manifest.getVersion(), this->firmwareVersion)) {
        return false;
    }

    // forget an earlier rollout and keep the manifest, the image is reserved with its first chunk
    this->releaseImage();
    this->rolloutStateType = FleetDefinitions::RolloutStateType::ANNOUNCED;
    this->rolloutId = manifest.getRolloutId();
    this->imageVersion = manifest.getVersion();
    this->imageSize = manifest.getImageSize();
    this->chunkSize = manifest.getChunkSize();
    this->chunkCount = manifest.getChunkCount();
    this->imageHash = manifest.getHash();
    this->receivedChunks.assign(this->chunkCount, false);
    this->nextChunkIndex = 0;
    this->confirmedChunkCount = 0;
    this->resumeCount = 0;
    this->detail.clear();

    // manifest taken successfully
    return true;
}

std::vector<uint32_t> FirmwareDownloader::getChunkRequests()
{
    // download must be announced or running
    if (this->rolloutStateType != FleetDefinitions::RolloutStateType::ANNOUNCED
        && this->rolloutStateType != FleetDefinitions::RolloutStateType::DOWNLOADING) {
        return {};
    }

    // request the chunks in their order inside the credit window after the confirmed ones
    const uint32_t windowEnd = static_cast<uint32_t>(
        std::min(static_cast<uint64_t>(this->confirmedChunkCount) + this->creditWindow,
                 static_cast<uint64_t>(this->chunkCount)));
    std::vector<uint32_t> chunkIndexes;
    while (this->inFlightChunks.size() < this->creditWindow && this->nextChunkIndex < windowEnd) {
        // a chunk that arrived before a dropout is not requested again
        const uint32_t chunkIndex = this->nextChunkIndex;
        ++this->nextChunkIndex;
        if (!this->receivedChunks.at(chunkIndex)) {
            this->inFlightChunks.insert(chunkIndex);
            chunkIndexes.push_back(chunkIndex);
        }
    }

    // the first request starts the download
    if (!chunkIndexes.empty()) {
        this->rolloutStateType = FleetDefinitions::RolloutStateType::DOWNLOADING;
    }

    // expose the requests
    return chunkIndexes;
}

void FirmwareDownloader::onReceivedChunk(const FleetMessages::Chunk &chunk)
{
    // chunk must belong to the download and be in flight
    const uint32_t chunkIndex = chunk.getChunkIndex();
    if (!chunk.getValid()
        || this->rolloutStateType != FleetDefinitions::RolloutStateType::DOWNLOADING
        || chunk.getRolloutId() != this->rolloutId || this->inFlightChunks.count(chunkIndex) == 0) {
        return;
    }
    this->inFlightChunks.erase(chunkIndex);

    // chunk must have the size of its place in the image, the last one holds the rest
    const uint64_t chunkOffset = static_cast<uint64_t>(chunkIndex) * this->chunkSize;
    const uint64_t expectedSize = std::min(static_cast<uint64_t>(this->chunkSize),
                                           this->imageSize - chunkOffset);
    const std::vector<uint8_t> &chunkData = chunk.getChunkData();
    if (chunkData.size() != expectedSize) {
        this->failDownload("chunk " + std::to_string(chunkIndex) + " has "
                           + std::to_string(chunkData.size()) + " bytes instead of "
                           + std::to_string(expectedSize));
        return;
    }

    // keep the bytes at their place, the first chunk reserves the image
    if (this->image.empty()) {
        this->image.resize(static_cast<size_t>(this->imageSize));
    }
    std::copy(chunkData.cbegin(),
              chunkData.cend(),
              this->image.begin() + static_cast<std::ptrdiff_t>(chunkOffset));
    this->receivedChunks.at(chunkIndex) = true;

    // confirm the chunks in a row from the first one
    while (this->confirmedChunkCount < this->chunkCount
           && this->receivedChunks.at(this->confirmedChunkCount)) {
        ++this->confirmedChunkCount;
    }

    // the last confirmed chunk completes the image
    if (this->confirmedChunkCount == this->chunkCount) {
        this->verifyImage();
    }
}

void FirmwareDownloader::onDropout()
{
    // only a running download resumes
    if (this->rolloutStateType != FleetDefinitions::RolloutStateType::DOWNLOADING) {
        return;
    }

    // forget the chunks in flight, the next requests start at the first unconfirmed chunk
    this->inFlightChunks.clear();
    this->nextChunkIndex = this->confirmedChunkCount;
    ++this->resumeCount;
}

void FirmwareDownloader::onRetryExhausted(const std::string_view exhaustedDetail)
{
    // only an announced or running download fails
    if (this->rolloutStateType != FleetDefinitions::RolloutStateType::ANNOUNCED
        && this->rolloutStateType != FleetDefinitions::RolloutStateType::DOWNLOADING) {
        return;
    }

    // fail the download
    this->failDownload(exhaustedDetail);
}

FleetMessages::RolloutStatus FirmwareDownloader::getRolloutStatus() const
{
    // expose the status of the device
    return FleetMessages::RolloutStatus(this->rolloutId,
                                        this->deviceName,
                                        this->rolloutStateType,
                                        this->firmwareVersion,
                                        this->confirmedChunkCount,
                                        this->resumeCount,
                                        this->detail);
}

FleetDefinitions::RolloutStateType FirmwareDownloader::getRolloutStateType() const
{
    // expose the state
    return this->rolloutStateType;
}

std::string FirmwareDownloader::getFirmwareVersion() const
{
    // expose the firmware version
    return this->firmwareVersion;
}

uint64_t FirmwareDownloader::getRolloutId() const
{
    // expose the rollout id
    return this->rolloutId;
}

uint32_t FirmwareDownloader::getConfirmedChunkCount() const
{
    // expose the confirmed chunk count
    return this->confirmedChunkCount;
}

size_t FirmwareDownloader::getInFlightCount() const
{
    // expose the chunks in flight
    return this->inFlightChunks.size();
}

uint32_t FirmwareDownloader::getResumeCount() const
{
    // expose the resume count
    return this->resumeCount;
}

std::string FirmwareDownloader::getDetail() const
{
    // expose the detail
    return this->detail;
}

void FirmwareDownloader::verifyImage()
{
    // hash the whole image
    this->rolloutStateType = FleetDefinitions::RolloutStateType::VERIFYING;
    std::vector<uint8_t> hash;
    const bool hashed = Crypto::getHash(this->image.data(), this->image.size(), hash);

    // image must have the hash of the manifest
    if (!hashed || hash != this->imageHash) {
        this->failDownload("hash of the image does not match the manifest");
        return;
    }

    // run the new image and free the downloaded copy
    this->firmwareVersion = this->imageVersion;
    this->rolloutStateType = FleetDefinitions::RolloutStateType::ACTIVATED;
    this->releaseImage();
}

void FirmwareDownloader::failDownload(const std::string_view failureDetail)
{
    // keep the detail within the size of a rollout status
    this->detail = std::string(
        failureDetail.substr(0,
                             std::min(failureDetail.size(), FleetDefinitions::MAXIMUM_DETAIL_SIZE)));
    this->rolloutStateType = FleetDefinitions::RolloutStateType::FAILED;
    this->releaseImage();
}

void FirmwareDownloader::releaseImage()
{
    // free the memory of the image and the chunk tables
    this->image.clear();
    this->image.shrink_to_fit();
    this->receivedChunks.clear();
    this->receivedChunks.shrink_to_fit();
    this->inFlightChunks.clear();
}

} // namespace netcom::FirmwareDownloader
