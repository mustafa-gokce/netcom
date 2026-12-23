#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <fstream>
#include <memory>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

#include <catch2/catch_all.hpp>

#include "../apps/fleet/include/FleetSettings.h"
#include "../apps/fleet/include/RecordingIndex.h"
#include "../tests/TestSupport.h"

using namespace std::chrono_literals;
using namespace netcom;

class TestRecordingIndex
{
public:
    /*
     * Recording index test fixture: the directory that CMake creates for the recordings of the tests.
     */
    TestRecordingIndex()
        : directory(NETCOM_TEST_FLEET_DIRECTORY)
    {
        // start without the files of an earlier run
        this->removeRecording();
    }
    ~TestRecordingIndex()
    {
        // leave the directory as it was
        this->removeRecording();
    }

    /*
     * Remove the index, its temporary file and the journal files that a test can name.
     */
    void removeRecording() const
    {
        // iterate over the file numbers that the tests use
        RecordingIndex::RecordingIndex recordingIndex(this->directory);
        for (size_t fileNumber = 1; fileNumber <= MaximumFileNumber; ++fileNumber) {
            std::string digits = std::to_string(fileNumber);
            digits.insert(0, FileNumberDigitCount - digits.size(), '0');
            const std::string fileName = "fleet-" + digits + ".journal";
            [[maybe_unused]] const int removeResult = std::remove(
                recordingIndex.getPath(fileName).c_str());
        }
        [[maybe_unused]] const int indexResult = std::remove(
            recordingIndex.getPath("fleet.index").c_str());
        [[maybe_unused]] const int temporaryResult = std::remove(
            recordingIndex.getPath("fleet.index.tmp").c_str());
    }

    /*
     * Write a text file of the directory.
     */
    void writeText(const std::string &fileName, const std::string &text) const
    {
        // write the bytes
        const RecordingIndex::RecordingIndex recordingIndex(this->directory);
        std::ofstream stream(recordingIndex.getPath(fileName),
                             std::ios::out | std::ios::binary | std::ios::trunc);
        stream << text;
        stream.close();
        REQUIRE(stream.good());
    }

    /*
     * Get whether a file of the directory exists.
     */
    [[nodiscard]] bool getExists(const std::string &fileName) const
    {
        // expose whether the file opens
        const RecordingIndex::RecordingIndex recordingIndex(this->directory);
        std::ifstream stream(recordingIndex.getPath(fileName), std::ios::in | std::ios::binary);
        return stream.is_open();
    }

    // delete copy and move operators
    TestRecordingIndex(const TestRecordingIndex &other) = delete;
    TestRecordingIndex &operator=(const TestRecordingIndex &other) = delete;
    TestRecordingIndex(TestRecordingIndex &&other) noexcept = delete;
    TestRecordingIndex &operator=(TestRecordingIndex &&other) noexcept = delete;

protected:
    static constexpr size_t MaximumFileNumber = 16; // highest journal file number that a test uses
    static constexpr size_t FileNumberDigitCount = 6; // digits of a journal file number

protected:
    const std::string directory; // directory of the recording, it exists
};

TEST_CASE_METHOD(TestRecordingIndex,
                 "A saved index loads with the same files, counts and times",
                 "[RecordingIndex][testSaveAndLoad]")
{
    // build an index of two files with records
    RecordingIndex::RecordingIndex recordingIndex(directory);
    REQUIRE(recordingIndex.load());
    REQUIRE(recordingIndex.addFile() == "fleet-000001.journal");
    recordingIndex.addRecord(1000ms);
    recordingIndex.addRecord(1500ms);
    REQUIRE(recordingIndex.addFile() == "fleet-000002.journal");
    recordingIndex.addRecord(2000ms);
    REQUIRE(recordingIndex.save());
    REQUIRE(getExists("fleet.index"));
    REQUIRE_FALSE(getExists("fleet.index.tmp"));

    // load it again in another object
    RecordingIndex::RecordingIndex loadedIndex(directory);
    REQUIRE(loadedIndex.load());
    const std::vector<RecordingIndex::IndexEntry> &indexEntries = loadedIndex.getIndexEntries();
    REQUIRE(indexEntries.size() == static_cast<size_t>(2));
    REQUIRE(indexEntries.at(0).fileName == "fleet-000001.journal");
    REQUIRE(indexEntries.at(0).recordCount == static_cast<uint64_t>(2));
    REQUIRE(indexEntries.at(0).firstWallTime == 1000ms);
    REQUIRE(indexEntries.at(0).lastWallTime == 1500ms);
    REQUIRE(indexEntries.at(1).fileName == "fleet-000002.journal");
    REQUIRE(indexEntries.at(1).recordCount == static_cast<uint64_t>(1));
    REQUIRE(indexEntries.at(1).firstWallTime == 2000ms);
    REQUIRE(indexEntries.at(1).lastWallTime == 2000ms);

    // save again over the existing index
    recordingIndex.addRecord(2500ms);
    REQUIRE(recordingIndex.save());
    RecordingIndex::RecordingIndex reloadedIndex(directory);
    REQUIRE(reloadedIndex.load());
    REQUIRE(reloadedIndex.getIndexEntries().at(1).recordCount == static_cast<uint64_t>(2));
    REQUIRE(reloadedIndex.getIndexEntries().at(1).lastWallTime == 2500ms);
    REQUIRE_FALSE(getExists("fleet.index.tmp"));
}

TEST_CASE_METHOD(TestRecordingIndex,
                 "A missing index with its temporary file loads from the temporary file",
                 "[RecordingIndex][testTemporaryFallback]")
{
    // only the temporary file exists, as after a crash between the remove and the rename
    writeText("fleet.index.tmp", "fleet-000004.journal 7 100 900\n");
    RecordingIndex::RecordingIndex recordingIndex(directory);
    REQUIRE(recordingIndex.load());
    REQUIRE(recordingIndex.getIndexEntries().size() == static_cast<size_t>(1));
    REQUIRE(recordingIndex.getIndexEntries().at(0).fileName == "fleet-000004.journal");
    REQUIRE(recordingIndex.getIndexEntries().at(0).recordCount == static_cast<uint64_t>(7));
    REQUIRE(recordingIndex.addFile() == "fleet-000005.journal");

    // the index wins when both exist
    writeText("fleet.index", "fleet-000001.journal 1 1 1\nfleet-000002.journal 2 2 2\n");
    RecordingIndex::RecordingIndex bothIndex(directory);
    REQUIRE(bothIndex.load());
    REQUIRE(bothIndex.getIndexEntries().size() == static_cast<size_t>(2));

    // saving replaces the index and removes the temporary file
    REQUIRE(bothIndex.save());
    REQUIRE_FALSE(getExists("fleet.index.tmp"));
}

TEST_CASE_METHOD(TestRecordingIndex,
                 "A reader that has the index open for a moment does not stop a save",
                 "[RecordingIndex][testSaveWhileRead]")
{
    // the index of one file exists
    RecordingIndex::RecordingIndex recordingIndex(directory);
    const std::string fileName = recordingIndex.addFile();
    REQUIRE(recordingIndex.save());

    // NOTE: an open file is not replaced on Windows, the reader closes it well before the last try
    std::atomic<bool> opened(false);
    std::thread reader([&recordingIndex, &opened]() {
        std::ifstream stream(recordingIndex.getPath("fleet.index"), std::ios::in | std::ios::binary);
        opened = stream.is_open();
        std::this_thread::sleep_for(50ms);
    });
    const bool readerOpened = TestSupport::waitFor([&opened]() noexcept { return opened.load(); });

    // the save waits for the reader, the new index is there afterwards
    const std::string addedFileName = recordingIndex.addFile();
    const bool saved = recordingIndex.save();
    reader.join();
    REQUIRE(readerOpened);
    REQUIRE(saved);
    REQUIRE_FALSE(getExists("fleet.index.tmp"));
    RecordingIndex::RecordingIndex loadedIndex(directory);
    REQUIRE(loadedIndex.load());
    REQUIRE(loadedIndex.getIndexEntries().size() == static_cast<size_t>(2));
    REQUIRE(loadedIndex.getIndexEntries().at(0).fileName == fileName);
    REQUIRE(loadedIndex.getIndexEntries().at(1).fileName == addedFileName);
}

TEST_CASE_METHOD(TestRecordingIndex,
                 "A directory without either gives an empty index",
                 "[RecordingIndex][testEmptyDirectory]")
{
    // nothing to read is no error
    RecordingIndex::RecordingIndex recordingIndex(directory);
    REQUIRE(recordingIndex.load());
    REQUIRE(recordingIndex.getIndexEntries().empty());
    REQUIRE(recordingIndex.getDirectory() == directory);

    // the first file is number 1
    REQUIRE(recordingIndex.addFile() == "fleet-000001.journal");

    // a record without a file is ignored
    RecordingIndex::RecordingIndex emptyIndex(directory);
    emptyIndex.addRecord(5ms);
    REQUIRE(emptyIndex.getIndexEntries().empty());

    // a directory that does not exist can not take an index
    RecordingIndex::RecordingIndex missingIndex(directory + "/missing");
    REQUIRE(missingIndex.load());
    REQUIRE(missingIndex.addFile() == "fleet-000001.journal");
    REQUIRE_FALSE(missingIndex.save());
}

TEST_CASE_METHOD(TestRecordingIndex,
                 "A line that is not an index line refuses the index",
                 "[RecordingIndex][testCorruptIndex]")
{
    // every text has a line that is not an index line
    static const std::vector<std::string> corruptTexts({
        std::string("garbage\n"),
        std::string("fleet-000001.journal 1 2\n"),
        std::string("fleet-000001.journal x 2 3\n"),
        std::string("fleet-000001.journal 1 2 -3\n"),
        std::string("other.txt 1 2 3\n"),
        std::string("fleet-.journal 1 2 3\n"),
        std::string("fleet-00a001.journal 1 2 3\n"),
        std::string("fleet-000001.journal 1 2 3 4\n"),
        std::string("fleet-000001.journal 1 2 3\n\nfleet-000002.journal 1 2 3\n"),
        std::string("fleet-000001.journal 1 2 3\nfleet-000002.journal 1 2\n"),
    });
    for (size_t index = 0; index < corruptTexts.size(); ++index) {
        CAPTURE(index);
        writeText("fleet.index", corruptTexts.at(index));
        RecordingIndex::RecordingIndex recordingIndex(directory);
        REQUIRE_FALSE(recordingIndex.load());
        REQUIRE(recordingIndex.getIndexEntries().empty());
    }

    // a good index loaded before stays when the next load fails
    writeText("fleet.index", "fleet-000001.journal 1 2 3\n");
    RecordingIndex::RecordingIndex recordingIndex(directory);
    REQUIRE(recordingIndex.load());
    writeText("fleet.index", "garbage\n");
    REQUIRE_FALSE(recordingIndex.load());
    REQUIRE(recordingIndex.getIndexEntries().size() == static_cast<size_t>(1));

    // carriage returns of a text mode file are no part of the lines
    writeText("fleet.index", "fleet-000001.journal 1 2 3\r\n");
    RecordingIndex::RecordingIndex windowsIndex(directory);
    REQUIRE(windowsIndex.load());
    REQUIRE(windowsIndex.getIndexEntries().size() == static_cast<size_t>(1));
}

TEST_CASE_METHOD(TestRecordingIndex,
                 "The oldest files beyond the maximum are removed from the disk and the index",
                 "[RecordingIndex][testRetention]")
{
    // five files that exist on the disk
    RecordingIndex::RecordingIndex recordingIndex(directory);
    REQUIRE(recordingIndex.load());
    for (size_t fileIndex = 0; fileIndex < 5; ++fileIndex) {
        const std::string fileName = recordingIndex.addFile();
        writeText(fileName, "journal bytes");
        recordingIndex.addRecord(std::chrono::milliseconds(100 * static_cast<int64_t>(fileIndex)));
    }
    REQUIRE(recordingIndex.getIndexEntries().size() == static_cast<size_t>(5));

    // a maximum above the count removes nothing
    REQUIRE(recordingIndex.removeOldFiles(5) == static_cast<size_t>(0));
    REQUIRE(recordingIndex.removeOldFiles(10) == static_cast<size_t>(0));

    // a maximum of three removes the two oldest files
    REQUIRE(recordingIndex.removeOldFiles(3) == static_cast<size_t>(2));
    REQUIRE(recordingIndex.getIndexEntries().size() == static_cast<size_t>(3));
    REQUIRE(recordingIndex.getIndexEntries().at(0).fileName == "fleet-000003.journal");
    REQUIRE_FALSE(getExists("fleet-000001.journal"));
    REQUIRE_FALSE(getExists("fleet-000002.journal"));
    REQUIRE(getExists("fleet-000003.journal"));
    REQUIRE(getExists("fleet-000005.journal"));

    // the removed files stay out of the saved index and the numbers go on
    REQUIRE(recordingIndex.save());
    RecordingIndex::RecordingIndex loadedIndex(directory);
    REQUIRE(loadedIndex.load());
    REQUIRE(loadedIndex.getIndexEntries().size() == static_cast<size_t>(3));
    REQUIRE(loadedIndex.addFile() == "fleet-000006.journal");

    // a file that is gone already leaves the index all the same
    REQUIRE(loadedIndex.removeOldFiles(0) == static_cast<size_t>(4));
    REQUIRE(loadedIndex.getIndexEntries().empty());
}

TEST_CASE_METHOD(TestRecordingIndex,
                 "File names grow with the file number and continue after a load",
                 "[RecordingIndex][testFileNames]")
{
    // names count up
    RecordingIndex::RecordingIndex recordingIndex(directory);
    REQUIRE(recordingIndex.load());
    REQUIRE(recordingIndex.addFile() == "fleet-000001.journal");
    REQUIRE(recordingIndex.addFile() == "fleet-000002.journal");
    REQUIRE(recordingIndex.addFile() == "fleet-000003.journal");
    REQUIRE(recordingIndex.save());

    // a new run continues the numbers
    RecordingIndex::RecordingIndex nextIndex(directory);
    REQUIRE(nextIndex.load());
    REQUIRE(nextIndex.addFile() == "fleet-000004.journal");
    REQUIRE(nextIndex.getIndexEntries().size() == static_cast<size_t>(4));

    // numbers beyond six digits grow the name
    writeText("fleet.index", "fleet-999999.journal 1 1 1\n");
    RecordingIndex::RecordingIndex largeIndex(directory);
    REQUIRE(largeIndex.load());
    REQUIRE(largeIndex.addFile() == "fleet-1000000.journal");

    // the path joins the directory and the name once
    REQUIRE(recordingIndex.getPath("a.journal") == directory + "/a.journal");
    RecordingIndex::RecordingIndex slashIndex(directory + "/");
    REQUIRE(slashIndex.getPath("a.journal") == directory + "/a.journal");
    RecordingIndex::RecordingIndex currentIndex((std::string()));
    REQUIRE(currentIndex.getPath("a.journal") == "a.journal");
}
