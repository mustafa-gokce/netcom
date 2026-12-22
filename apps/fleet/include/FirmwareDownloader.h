#ifndef NETCOM_FIRMWARE_DOWNLOADER_H
#define NETCOM_FIRMWARE_DOWNLOADER_H

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <set>
#include <string>
#include <string_view>
#include <vector>

#include "../include/FleetDefinitions.h"
#include "../include/FleetMessages.h"

namespace netcom::FirmwareDownloader {

class FirmwareDownloader final
{
public:
    /*
     * Download of a firmware image by one device, without sockets: the device asks it what to request next.
     * A manifest starts the download, chunks are requested in their order and at most the credit window at once.
     * Chunks are confirmed in a row from the first one, so a dropout resumes from the first unconfirmed chunk.
     * The image is held only while it downloads; the hash of the whole image is checked before activation.
     * A wrong hash, a chunk of the wrong size or a retry report fails the download with a detail.
     * A manifest of an older or the same version as the running firmware is ignored.
     */
    explicit FirmwareDownloader(std::string_view deviceName,
                                std::string_view firmwareVersion,
                                size_t creditWindow);
    ~FirmwareDownloader() = default;

    // delete copy constructor and copy assignment operator
    FirmwareDownloader(const FirmwareDownloader &) = delete;
    FirmwareDownloader &operator=(const FirmwareDownloader &) = delete;

    // delete move constructor and move assignment operator
    FirmwareDownloader(FirmwareDownloader &&) = delete;
    FirmwareDownloader &operator=(FirmwareDownloader &&) = delete;

public:
    /*
     * Start a download from a manifest, get whether the manifest was taken.
     * A manifest of the rollout in progress is ignored, a newer rollout replaces it.
     */
    [[nodiscard]] bool onReceivedManifest(const FleetMessages::Manifest &manifest);

    /*
     * Get the indexes of the chunks to request now, within the credit window, and count them as in flight.
     */
    [[nodiscard]] std::vector<uint32_t> getChunkRequests();

    /*
     * Take a chunk: keep its bytes, confirm the chunks in a row and check the hash after the last one.
     * A chunk of another rollout or one that is not in flight is ignored.
     */
    void onReceivedChunk(const FleetMessages::Chunk &chunk);

    /*
     * Forget the chunks in flight after a dropout or a lost connection and count the resume.
     * The next requests resume from the first unconfirmed chunk.
     */
    void onDropout();

    /*
     * Fail the download after the retries of a request were exhausted.
     */
    void onRetryExhausted(std::string_view exhaustedDetail);

    /*
     * Get the status of the device for the rollout server.
     */
    [[nodiscard]] FleetMessages::RolloutStatus getRolloutStatus() const;

    /*
     * Get the state of the download.
     */
    [[nodiscard]] FleetDefinitions::RolloutStateType getRolloutStateType() const;

    /*
     * Get the firmware version that the device runs, the new one after activation.
     */
    [[nodiscard]] std::string getFirmwareVersion() const;

    /*
     * Get the id of the rollout in progress, 0 for none.
     */
    [[nodiscard]] uint64_t getRolloutId() const;

    /*
     * Get the number of chunks confirmed in a row from the first one.
     */
    [[nodiscard]] uint32_t getConfirmedChunkCount() const;

    /*
     * Get the number of chunks in flight.
     */
    [[nodiscard]] size_t getInFlightCount() const;

    /*
     * Get the number of resumes after a dropout.
     */
    [[nodiscard]] uint32_t getResumeCount() const;

    /*
     * Get the detail of a failure, empty otherwise.
     */
    [[nodiscard]] std::string getDetail() const;

private:
    /*
     * Check the hash of the whole image, activate it or fail, and free the image.
     */
    void verifyImage();

    /*
     * Fail the download with a detail that fits a rollout status and free the image.
     */
    void failDownload(std::string_view failureDetail);

    /*
     * Free the image and the chunk tables of a download that ended.
     */
    void releaseImage();

private:
    const std::string deviceName;                        // name of the device
    const size_t creditWindow;                           // most chunks in flight
    std::string firmwareVersion;                         // firmware that the device runs
    FleetDefinitions::RolloutStateType rolloutStateType; // state of the download
    uint64_t rolloutId;                                  // rollout in progress, 0 for none
    std::string imageVersion;                            // version of the image of the rollout
    uint64_t imageSize;                                  // bytes of the image
    uint32_t chunkSize;                                  // bytes of a full chunk
    uint32_t chunkCount;                                 // chunks of the image
    std::vector<uint8_t> imageHash;                      // hash of the manifest
    std::vector<uint8_t> image;                          // image while it downloads
    std::vector<bool> receivedChunks;                    // chunks that arrived
    std::set<uint32_t> inFlightChunks;                   // chunks requested and not received
    uint32_t nextChunkIndex;                             // next chunk to request
    uint32_t confirmedChunkCount;                        // chunks confirmed in a row
    uint32_t resumeCount;                                // resumes after a dropout
    std::string detail;                                  // detail of a failure
};

} // namespace netcom::FirmwareDownloader

#endif // NETCOM_FIRMWARE_DOWNLOADER_H
