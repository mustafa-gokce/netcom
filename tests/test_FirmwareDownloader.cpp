#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

#include <catch2/catch_all.hpp>

#include "../apps/fleet/include/FirmwareDownloader.h"
#include "../apps/fleet/include/FleetDefinitions.h"
#include "../apps/fleet/include/FleetMessages.h"
#include "../apps/fleet/include/FleetSettings.h"
#include "../security/include/Crypto.h"

using namespace netcom;

class TestFirmwareDownloader
{
public:
    /*
     * Firmware downloader test fixture: an image of several chunks with a short last one, its hash and its chunks.
     */
    TestFirmwareDownloader()
        : image()
        , imageHash()
        , chunkCount(0)
        , creditWindow(3)
        , firmwareDownloader("site1.dev0001", "1.0.0", 3)
    {
        // seven full chunks and a short last one
        static constexpr size_t fullChunkCount = 7;
        static constexpr size_t lastChunkSize = 100;
        this->image.resize(fullChunkCount * FleetSettings::CHUNK_SIZE + lastChunkSize);
        for (size_t byteIndex = 0; byteIndex < this->image.size(); ++byteIndex) {
            this->image.at(byteIndex) = static_cast<uint8_t>((byteIndex * 7 + byteIndex / 251)
                                                             & 0xFF);
        }
        this->chunkCount = static_cast<uint32_t>(fullChunkCount + 1);
        [[maybe_unused]] const bool hashed = Crypto::getHash(this->image.data(),
                                                             this->image.size(),
                                                             this->imageHash);
    }
    ~TestFirmwareDownloader() = default;

    // delete copy and move operators
    TestFirmwareDownloader(const TestFirmwareDownloader &other) = delete;
    TestFirmwareDownloader &operator=(const TestFirmwareDownloader &other) = delete;
    TestFirmwareDownloader(TestFirmwareDownloader &&other) noexcept = delete;
    TestFirmwareDownloader &operator=(TestFirmwareDownloader &&other) noexcept = delete;

protected:
    /*
     * Get the manifest of a rollout of the image with a version.
     */
    [[nodiscard]] FleetMessages::Manifest getManifest(const uint64_t rolloutId,
                                                      const std::string &version) const
    {
        // manifest of the image of the fixture
        return FleetMessages::Manifest(rolloutId,
                                       version,
                                       this->image.size(),
                                       static_cast<uint32_t>(FleetSettings::CHUNK_SIZE),
                                       this->imageHash);
    }

    /*
     * Get a chunk of the image of a rollout.
     */
    [[nodiscard]] FleetMessages::Chunk getChunk(const uint64_t rolloutId,
                                                const uint32_t chunkIndex) const
    {
        // bytes of the chunk at its place, the last one holds the rest
        const size_t chunkStart = chunkIndex * FleetSettings::CHUNK_SIZE;
        const size_t chunkEnd = std::min(chunkStart + FleetSettings::CHUNK_SIZE, this->image.size());
        const std::vector<uint8_t> chunkData(this->image.begin()
                                                 + static_cast<std::ptrdiff_t>(chunkStart),
                                             this->image.begin()
                                                 + static_cast<std::ptrdiff_t>(chunkEnd));
        return FleetMessages::Chunk(rolloutId, chunkIndex, chunkData);
    }

    /*
     * Answer the chunks that the test requested and left in flight with their chunks.
     * Then answer every further chunk request of the downloader until it asks for nothing more.
     */
    void deliverAllChunks(const uint64_t rolloutId,
                          const std::vector<uint32_t> &inFlightIndexes = std::vector<uint32_t>())
    {
        // a bounded number of request rounds, the first one answers the requests of the test
        std::vector<uint32_t> chunkIndexes = inFlightIndexes;
        for (uint32_t roundIndex = 0; roundIndex <= this->chunkCount + 1; ++roundIndex) {
            if (roundIndex > 0 || chunkIndexes.empty()) {
                chunkIndexes = this->firmwareDownloader.getChunkRequests();
            }
            if (chunkIndexes.empty()) {
                return;
            }
            for (size_t requestIndex = 0; requestIndex < chunkIndexes.size(); ++requestIndex) {
                this->firmwareDownloader.onReceivedChunk(
                    this->getChunk(rolloutId, chunkIndexes.at(requestIndex)));
            }
        }
    }

protected:
    std::vector<uint8_t> image;                                // image of the rollout
    std::vector<uint8_t> imageHash;                            // hash of the image
    uint32_t chunkCount;                                       // chunks of the image
    size_t creditWindow;                                       // chunks in flight of the downloader
    FirmwareDownloader::FirmwareDownloader firmwareDownloader; // downloader of the device
};

TEST_CASE_METHOD(TestFirmwareDownloader,
                 "A newer manifest starts a download, an older or equal one is ignored",
                 "[FirmwareDownloader][testManifest]")
{
    // check the state before a rollout
    REQUIRE(firmwareDownloader.getRolloutStateType() == FleetDefinitions::RolloutStateType::IDLE);
    REQUIRE(firmwareDownloader.getFirmwareVersion() == "1.0.0");
    REQUIRE(firmwareDownloader.getRolloutId() == static_cast<uint64_t>(0));

    // check that an image of the running or an older version is ignored
    REQUIRE_FALSE(firmwareDownloader.onReceivedManifest(getManifest(1, "1.0.0")));
    REQUIRE_FALSE(firmwareDownloader.onReceivedManifest(getManifest(1, "0.9.9")));
    REQUIRE_FALSE(firmwareDownloader.onReceivedManifest(getManifest(1, "1.0")));
    REQUIRE(firmwareDownloader.getRolloutStateType() == FleetDefinitions::RolloutStateType::IDLE);

    // check that the parts compare as numbers, so 1.0.10 is newer than 1.0.9
    REQUIRE(firmwareDownloader.onReceivedManifest(getManifest(1, "1.0.10")));
    REQUIRE(firmwareDownloader.getRolloutStateType()
            == FleetDefinitions::RolloutStateType::ANNOUNCED);
    REQUIRE(firmwareDownloader.getRolloutId() == static_cast<uint64_t>(1));

    // check that the same or an older rollout is ignored
    REQUIRE_FALSE(firmwareDownloader.onReceivedManifest(getManifest(1, "1.0.11")));
    REQUIRE_FALSE(firmwareDownloader.onReceivedManifest(getManifest(0, "2.0.0")));
    REQUIRE(firmwareDownloader.getRolloutId() == static_cast<uint64_t>(1));

    // check that an invalid manifest is ignored
    const FleetMessages::Manifest invalidManifest(2, "2.0.0", 0, 1, imageHash);
    REQUIRE_FALSE(invalidManifest.getValid());
    REQUIRE_FALSE(firmwareDownloader.onReceivedManifest(invalidManifest));

    // check the status of the announced rollout
    const FleetMessages::RolloutStatus rolloutStatus = firmwareDownloader.getRolloutStatus();
    REQUIRE(rolloutStatus.getValid());
    REQUIRE(rolloutStatus.getRolloutId() == static_cast<uint64_t>(1));
    REQUIRE(rolloutStatus.getDeviceName() == "site1.dev0001");
    REQUIRE(rolloutStatus.getRolloutStateType() == FleetDefinitions::RolloutStateType::ANNOUNCED);
    REQUIRE(rolloutStatus.getVersion() == "1.0.0");
    REQUIRE(rolloutStatus.getConfirmedChunkCount() == static_cast<uint32_t>(0));
}

TEST_CASE_METHOD(TestFirmwareDownloader,
                 "Chunk requests follow the order of the image and never pass the credit window",
                 "[FirmwareDownloader][testCreditWindow]")
{
    // check that nothing is requested before a manifest
    REQUIRE(firmwareDownloader.getChunkRequests().empty());

    // check that the first requests fill the credit window in the order of the image
    REQUIRE(firmwareDownloader.onReceivedManifest(getManifest(1, "1.1.0")));
    const std::vector<uint32_t> firstIndexes = firmwareDownloader.getChunkRequests();
    REQUIRE(firstIndexes == std::vector<uint32_t>({0, 1, 2}));
    REQUIRE(firmwareDownloader.getInFlightCount() == creditWindow);
    REQUIRE(firmwareDownloader.getRolloutStateType()
            == FleetDefinitions::RolloutStateType::DOWNLOADING);
    REQUIRE(firmwareDownloader.getChunkRequests().empty());

    // check that a chunk out of order frees its place but not the window after the confirmed chunks
    firmwareDownloader.onReceivedChunk(getChunk(1, 1));
    REQUIRE(firmwareDownloader.getConfirmedChunkCount() == static_cast<uint32_t>(0));
    REQUIRE(firmwareDownloader.getInFlightCount() == static_cast<size_t>(2));
    REQUIRE(firmwareDownloader.getChunkRequests().empty());

    // check that the first chunk confirms both and moves the window by two
    firmwareDownloader.onReceivedChunk(getChunk(1, 0));
    REQUIRE(firmwareDownloader.getConfirmedChunkCount() == static_cast<uint32_t>(2));
    REQUIRE(firmwareDownloader.getChunkRequests() == std::vector<uint32_t>({3, 4}));
    REQUIRE(firmwareDownloader.getInFlightCount() == creditWindow);

    // check that a chunk that was not asked for is ignored
    firmwareDownloader.onReceivedChunk(getChunk(1, 6));
    REQUIRE(firmwareDownloader.getInFlightCount() == creditWindow);
    REQUIRE(firmwareDownloader.getConfirmedChunkCount() == static_cast<uint32_t>(2));

    // check that every request stays inside the window up to the last chunk
    for (uint32_t roundIndex = 0;
         roundIndex < chunkCount && firmwareDownloader.getConfirmedChunkCount() < chunkCount;
         ++roundIndex) {
        const std::vector<uint32_t> chunkIndexes = firmwareDownloader.getChunkRequests();
        for (size_t requestIndex = 0; requestIndex < chunkIndexes.size(); ++requestIndex) {
            REQUIRE(chunkIndexes.at(requestIndex)
                    < firmwareDownloader.getConfirmedChunkCount() + creditWindow);
            REQUIRE(chunkIndexes.at(requestIndex) < chunkCount);
        }
        REQUIRE(firmwareDownloader.getInFlightCount() <= creditWindow);
        firmwareDownloader.onReceivedChunk(getChunk(1, firmwareDownloader.getConfirmedChunkCount()));
    }
    REQUIRE(firmwareDownloader.getRolloutStateType()
            == FleetDefinitions::RolloutStateType::ACTIVATED);
}

TEST_CASE_METHOD(TestFirmwareDownloader,
                 "Chunks are confirmed in a row and the hash of the whole image activates it",
                 "[FirmwareDownloader][testActivation]")
{
    // download every chunk
    REQUIRE(firmwareDownloader.onReceivedManifest(getManifest(4, "1.2.0")));
    deliverAllChunks(4);

    // check the activated image
    REQUIRE(firmwareDownloader.getRolloutStateType()
            == FleetDefinitions::RolloutStateType::ACTIVATED);
    REQUIRE(firmwareDownloader.getFirmwareVersion() == "1.2.0");
    REQUIRE(firmwareDownloader.getConfirmedChunkCount() == chunkCount);
    REQUIRE(firmwareDownloader.getInFlightCount() == static_cast<size_t>(0));
    REQUIRE(firmwareDownloader.getDetail().empty());
    REQUIRE(firmwareDownloader.getChunkRequests().empty());

    // check the status that the device reports
    const FleetMessages::RolloutStatus rolloutStatus = firmwareDownloader.getRolloutStatus();
    REQUIRE(rolloutStatus.getRolloutId() == static_cast<uint64_t>(4));
    REQUIRE(rolloutStatus.getRolloutStateType() == FleetDefinitions::RolloutStateType::ACTIVATED);
    REQUIRE(rolloutStatus.getVersion() == "1.2.0");
    REQUIRE(rolloutStatus.getConfirmedChunkCount() == chunkCount);

    // check that the same version is not taken again with a newer rollout
    REQUIRE_FALSE(firmwareDownloader.onReceivedManifest(getManifest(5, "1.2.0")));
}

TEST_CASE_METHOD(TestFirmwareDownloader,
                 "A wrong hash or a chunk of the wrong size fails the download with a detail",
                 "[FirmwareDownloader][testFailure]")
{
    SECTION("a wrong hash")
    {
        // flip a byte of the image after its hash
        const size_t flippedIndex = image.size() / 2;
        image.at(flippedIndex) = static_cast<uint8_t>(image.at(flippedIndex) ^ 0xFF);
        REQUIRE(firmwareDownloader.onReceivedManifest(getManifest(1, "1.1.0")));
        deliverAllChunks(1);

        // check the failed download
        REQUIRE(firmwareDownloader.getRolloutStateType()
                == FleetDefinitions::RolloutStateType::FAILED);
        REQUIRE(firmwareDownloader.getFirmwareVersion() == "1.0.0");
        REQUIRE(firmwareDownloader.getDetail() == "hash of the image does not match the manifest");
        REQUIRE(firmwareDownloader.getRolloutStatus().getDetail() == firmwareDownloader.getDetail());
    }

    SECTION("a chunk of the wrong size")
    {
        // answer the first request with a short chunk
        REQUIRE(firmwareDownloader.onReceivedManifest(getManifest(1, "1.1.0")));
        REQUIRE_FALSE(firmwareDownloader.getChunkRequests().empty());
        firmwareDownloader.onReceivedChunk(
            FleetMessages::Chunk(1, 0, std::vector<uint8_t>(FleetSettings::CHUNK_SIZE - 1, 0x55)));

        // check the failed download and its detail
        REQUIRE(firmwareDownloader.getRolloutStateType()
                == FleetDefinitions::RolloutStateType::FAILED);
        REQUIRE(firmwareDownloader.getDetail()
                == "chunk 0 has " + std::to_string(FleetSettings::CHUNK_SIZE - 1)
                       + " bytes instead of " + std::to_string(FleetSettings::CHUNK_SIZE));
        REQUIRE(firmwareDownloader.getInFlightCount() == static_cast<size_t>(0));
        REQUIRE(firmwareDownloader.getChunkRequests().empty());
    }

    SECTION("a chunk of another rollout")
    {
        // answer the first request with a chunk of another rollout
        REQUIRE(firmwareDownloader.onReceivedManifest(getManifest(2, "1.1.0")));
        REQUIRE_FALSE(firmwareDownloader.getChunkRequests().empty());
        firmwareDownloader.onReceivedChunk(getChunk(1, 0));

        // check that the chunk is ignored
        REQUIRE(firmwareDownloader.getRolloutStateType()
                == FleetDefinitions::RolloutStateType::DOWNLOADING);
        REQUIRE(firmwareDownloader.getConfirmedChunkCount() == static_cast<uint32_t>(0));
        REQUIRE(firmwareDownloader.getInFlightCount() == creditWindow);
    }
}

TEST_CASE_METHOD(TestFirmwareDownloader,
                 "A dropout forgets the chunks in flight and resumes at the first unconfirmed",
                 "[FirmwareDownloader][testResume]")
{
    // confirm the first chunk and receive the third one out of order
    REQUIRE(firmwareDownloader.onReceivedManifest(getManifest(1, "1.1.0")));
    REQUIRE(firmwareDownloader.getChunkRequests() == std::vector<uint32_t>({0, 1, 2}));
    firmwareDownloader.onReceivedChunk(getChunk(1, 0));
    firmwareDownloader.onReceivedChunk(getChunk(1, 2));
    REQUIRE(firmwareDownloader.getConfirmedChunkCount() == static_cast<uint32_t>(1));

    // check that a dropout forgets the chunk in flight
    firmwareDownloader.onDropout();
    REQUIRE(firmwareDownloader.getInFlightCount() == static_cast<size_t>(0));
    REQUIRE(firmwareDownloader.getResumeCount() == static_cast<uint32_t>(1));
    REQUIRE(firmwareDownloader.getRolloutStatus().getResumeCount() == static_cast<uint32_t>(1));

    // check that a late chunk of the lost request is ignored
    firmwareDownloader.onReceivedChunk(getChunk(1, 1));
    REQUIRE(firmwareDownloader.getConfirmedChunkCount() == static_cast<uint32_t>(1));

    // check that the requests start at the first unconfirmed chunk and skip the kept one
    REQUIRE(firmwareDownloader.getChunkRequests() == std::vector<uint32_t>({1, 3}));
    firmwareDownloader.onReceivedChunk(getChunk(1, 1));
    REQUIRE(firmwareDownloader.getConfirmedChunkCount() == static_cast<uint32_t>(3));

    // check that the download completes after the resume, the third chunk is still in flight
    deliverAllChunks(1, std::vector<uint32_t>({3}));
    REQUIRE(firmwareDownloader.getRolloutStateType()
            == FleetDefinitions::RolloutStateType::ACTIVATED);
    REQUIRE(firmwareDownloader.getResumeCount() == static_cast<uint32_t>(1));

    // check that a dropout outside a download changes nothing
    firmwareDownloader.onDropout();
    REQUIRE(firmwareDownloader.getResumeCount() == static_cast<uint32_t>(1));
}

TEST_CASE_METHOD(TestFirmwareDownloader,
                 "A retry report fails the download and frees the image",
                 "[FirmwareDownloader][testRetryExhausted]")
{
    // start a download
    REQUIRE(firmwareDownloader.onReceivedManifest(getManifest(1, "1.1.0")));
    REQUIRE(firmwareDownloader.getChunkRequests() == std::vector<uint32_t>({0, 1, 2}));
    firmwareDownloader.onReceivedChunk(getChunk(1, 0));

    // check that the report fails the download with its detail
    firmwareDownloader.onRetryExhausted("chunk 1 unanswered after 5 attempts");
    REQUIRE(firmwareDownloader.getRolloutStateType() == FleetDefinitions::RolloutStateType::FAILED);
    REQUIRE(firmwareDownloader.getDetail() == "chunk 1 unanswered after 5 attempts");
    REQUIRE(firmwareDownloader.getInFlightCount() == static_cast<size_t>(0));
    REQUIRE(firmwareDownloader.getFirmwareVersion() == "1.0.0");

    // check that the image is gone: no request and no chunk is taken any more
    REQUIRE(firmwareDownloader.getChunkRequests().empty());
    firmwareDownloader.onReceivedChunk(getChunk(1, 1));
    REQUIRE(firmwareDownloader.getConfirmedChunkCount() == static_cast<uint32_t>(1));

    // check that a long detail is cut to the size of a rollout status
    REQUIRE(firmwareDownloader.onReceivedManifest(getManifest(2, "1.1.0")));
    firmwareDownloader.onRetryExhausted(
        std::string(FleetDefinitions::MAXIMUM_DETAIL_SIZE + 10, 'x'));
    REQUIRE(firmwareDownloader.getDetail().size() == FleetDefinitions::MAXIMUM_DETAIL_SIZE);
    REQUIRE(firmwareDownloader.getRolloutStatus().getValid());

    // check that a report after the end changes nothing
    firmwareDownloader.onRetryExhausted("late report");
    REQUIRE(firmwareDownloader.getDetail().size() == FleetDefinitions::MAXIMUM_DETAIL_SIZE);
}

TEST_CASE_METHOD(TestFirmwareDownloader,
                 "A newer rollout replaces the one in progress",
                 "[FirmwareDownloader][testNewerRollout]")
{
    // start the first rollout and confirm two chunks
    REQUIRE(firmwareDownloader.onReceivedManifest(getManifest(1, "1.1.0")));
    REQUIRE(firmwareDownloader.getChunkRequests() == std::vector<uint32_t>({0, 1, 2}));
    firmwareDownloader.onReceivedChunk(getChunk(1, 0));
    firmwareDownloader.onReceivedChunk(getChunk(1, 1));
    REQUIRE(firmwareDownloader.getConfirmedChunkCount() == static_cast<uint32_t>(2));

    // check that a newer rollout starts from the first chunk
    REQUIRE(firmwareDownloader.onReceivedManifest(getManifest(2, "1.2.0")));
    REQUIRE(firmwareDownloader.getRolloutId() == static_cast<uint64_t>(2));
    REQUIRE(firmwareDownloader.getRolloutStateType()
            == FleetDefinitions::RolloutStateType::ANNOUNCED);
    REQUIRE(firmwareDownloader.getConfirmedChunkCount() == static_cast<uint32_t>(0));
    REQUIRE(firmwareDownloader.getInFlightCount() == static_cast<size_t>(0));
    REQUIRE(firmwareDownloader.getChunkRequests() == std::vector<uint32_t>({0, 1, 2}));

    // check that a chunk of the old rollout is ignored
    firmwareDownloader.onReceivedChunk(getChunk(1, 2));
    REQUIRE(firmwareDownloader.getConfirmedChunkCount() == static_cast<uint32_t>(0));

    // check that the newer rollout activates its version, its first requests are still in flight
    deliverAllChunks(2, std::vector<uint32_t>({0, 1, 2}));
    REQUIRE(firmwareDownloader.getRolloutStateType()
            == FleetDefinitions::RolloutStateType::ACTIVATED);
    REQUIRE(firmwareDownloader.getFirmwareVersion() == "1.2.0");

    // check that a failed rollout can be replaced by a newer one
    REQUIRE(firmwareDownloader.onReceivedManifest(getManifest(3, "1.3.0")));
    firmwareDownloader.onRetryExhausted("gave up");
    REQUIRE(firmwareDownloader.onReceivedManifest(getManifest(4, "1.3.0")));
    REQUIRE(firmwareDownloader.getDetail().empty());
}
