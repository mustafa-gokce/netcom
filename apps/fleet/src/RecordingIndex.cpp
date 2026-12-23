#include "../include/RecordingIndex.h"

#include <algorithm>
#include <cstdio>
#include <fstream>
#include <iterator>
#include <sstream>
#include <thread>

#include "../../../core/include/Utils.h"
#include "../include/FleetSettings.h"

namespace netcom::RecordingIndex {

namespace {

/*
 * Read the whole text of a file and tell through the opened flag whether the file exists.
 */
[[nodiscard]] bool readTextFile(const std::string &path, std::string &text, bool &opened)
{
    // file must open
    std::ifstream stream(path, std::ios::in | std::ios::binary);
    opened = stream.is_open();
    if (!opened) {
        return false;
    }

    // read every byte
    const std::string fileText((std::istreambuf_iterator<char>(stream)),
                               std::istreambuf_iterator<char>());
    if (stream.bad()) {
        return false;
    }

    // text read successfully
    text = fileText;
    return true;
}

/*
 * Get the number of a journal file name, false for a name that is not the prefix, digits and the suffix.
 */
[[nodiscard]] bool readFileNumber(const std::string &fileName, uint64_t &fileNumber)
{
    // name must hold at least one digit between its start and its end
    const std::string prefix(FleetSettings::JOURNAL_FILE_PREFIX);
    const std::string suffix(FleetSettings::JOURNAL_FILE_SUFFIX);
    if (fileName.size() <= prefix.size() + suffix.size()) {
        return false;
    }

    // name must start with the prefix and end with the suffix
    if (fileName.compare(0, prefix.size(), prefix) != 0
        || fileName.compare(fileName.size() - suffix.size(), suffix.size(), suffix) != 0) {
        return false;
    }

    // the middle must be a number
    const std::string digits = fileName.substr(prefix.size(),
                                               fileName.size() - prefix.size() - suffix.size());
    const bool allDigits = std::all_of(digits.cbegin(), digits.cend(), [](const char digit) {
        return digit >= '0' && digit <= '9';
    });
    return allDigits && Utils::parseUint64(digits, fileNumber);
}

/*
 * Read one line of the index into an entry, false for a line that is not an index line.
 */
[[nodiscard]] bool readIndexLine(const std::string &line, IndexEntry &indexEntry)
{
    // line holds four words
    std::istringstream words(line);
    std::string fileName;
    std::string recordCountText;
    std::string firstTimeText;
    std::string lastTimeText;
    std::string extraText;
    if (!(words >> fileName >> recordCountText >> firstTimeText >> lastTimeText)
        || (words >> extraText)) {
        return false;
    }

    // name must be a journal file name and the rest numbers
    uint64_t fileNumber = 0;
    uint64_t recordCount = 0;
    uint64_t firstTime = 0;
    uint64_t lastTime = 0;
    if (!readFileNumber(fileName, fileNumber) || !Utils::parseUint64(recordCountText, recordCount)
        || !Utils::parseUint64(firstTimeText, firstTime)
        || !Utils::parseUint64(lastTimeText, lastTime)) {
        return false;
    }

    // keep the fields
    indexEntry.fileName = fileName;
    indexEntry.recordCount = recordCount;
    indexEntry.firstWallTime = std::chrono::milliseconds(static_cast<int64_t>(firstTime));
    indexEntry.lastWallTime = std::chrono::milliseconds(static_cast<int64_t>(lastTime));
    return true;
}

} // namespace

RecordingIndex::RecordingIndex(const std::string &directory)
    : directory(directory)
    , indexEntries()
    , nextFileNumber(1)
{}

bool RecordingIndex::load()
{
    // read the index, or its temporary file when the index is missing
    std::string indexText;
    bool opened = false;
    bool read = readTextFile(this->getPath(std::string(FleetSettings::INDEX_FILE_NAME)),
                             indexText,
                             opened);
    if (!opened) {
        read = readTextFile(this->getPath(std::string(FleetSettings::INDEX_TEMPORARY_FILE_NAME)),
                            indexText,
                            opened);
    }

    // a directory without either has an empty index
    if (!opened) {
        this->indexEntries.clear();
        this->nextFileNumber = 1;
        return true;
    }

    // index must be readable
    if (!read) {
        // warn the user
        const std::string warningMessage = "The index of " + this->directory + " can not be read";
        Utils::logWarning(warningMessage);

        // do not proceed further
        return false;
    }

    // iterate over the lines, all of them must be index lines
    std::vector<IndexEntry> readEntries;
    std::istringstream lines(indexText);
    std::string line;
    uint64_t lastFileNumber = 0;
    while (std::getline(lines, line)) {
        // a carriage return of a text mode file is no part of the line
        if (!line.empty() && line.back() == '\r') {
            line.pop_back();
        }

        // line must be an index line
        IndexEntry indexEntry;
        uint64_t fileNumber = 0;
        if (!readIndexLine(line, indexEntry) || !readFileNumber(indexEntry.fileName, fileNumber)) {
            // warn the user
            const std::string warningMessage = "The index of " + this->directory + " holds line "
                                               + std::to_string(readEntries.size() + 1)
                                               + " that is not an index line";
            Utils::logWarning(warningMessage);

            // do not proceed further
            return false;
        }

        // index must not name more files than a writer keeps
        if (readEntries.size() >= FleetSettings::MAXIMUM_JOURNAL_FILE_COUNT) {
            // warn the user
            const std::string warningMessage = "The index of " + this->directory
                                               + " names more than "
                                               + std::to_string(
                                                   FleetSettings::MAXIMUM_JOURNAL_FILE_COUNT)
                                               + " files";
            Utils::logWarning(warningMessage);

            // do not proceed further
            return false;
        }

        // keep track of the entries and the highest file number
        readEntries.push_back(indexEntry);
        lastFileNumber = std::max(lastFileNumber, fileNumber);
    }

    // take the index
    this->indexEntries = readEntries;
    this->nextFileNumber = lastFileNumber + 1;

    // index loaded successfully
    return true;
}

bool RecordingIndex::save() const
{
    // write the line of every file
    std::string indexText;
    std::for_each(this->indexEntries.cbegin(),
                  this->indexEntries.cend(),
                  [&indexText](const IndexEntry &indexEntry) {
                      indexText += indexEntry.fileName + " "
                                   + std::to_string(indexEntry.recordCount) + " "
                                   + std::to_string(indexEntry.firstWallTime.count()) + " "
                                   + std::to_string(indexEntry.lastWallTime.count()) + "\n";
                  });

    // the new text goes to the temporary file
    const std::string indexPath = this->getPath(std::string(FleetSettings::INDEX_FILE_NAME));
    const std::string temporaryPath = this->getPath(
        std::string(FleetSettings::INDEX_TEMPORARY_FILE_NAME));
    {
        std::ofstream stream(temporaryPath, std::ios::out | std::ios::binary | std::ios::trunc);
        stream.write(indexText.data(), static_cast<std::streamsize>(indexText.size()));
        stream.close();
        if (!stream.good()) {
            // warn the user
            const std::string warningMessage = "The index of " + this->directory
                                               + " can not be written";
            Utils::logWarning(warningMessage);

            // do not proceed further
            return false;
        }
    }

    // the rename replaces the index in one step where the system allows it
    if (std::rename(temporaryPath.c_str(), indexPath.c_str()) == 0) {
        return true;
    }

    // NOTE: the rename of Windows needs the old index gone, and both fail while a reader has it open
    for (size_t attempt = 1; attempt <= FleetSettings::INDEX_REPLACE_ATTEMPTS; ++attempt) {
        [[maybe_unused]] const int removeResult = std::remove(indexPath.c_str());
        if (std::rename(temporaryPath.c_str(), indexPath.c_str()) == 0) {
            return true;
        }
        std::this_thread::sleep_for(FleetSettings::INDEX_REPLACE_DELAY_MSEC);
    }

    // warn the user
    const std::string warningMessage = "The index of " + this->directory
                                       + " stays in its temporary file";
    Utils::logWarning(warningMessage);

    // the index was not replaced
    return false;
}

std::string RecordingIndex::addFile()
{
    // name the file after the next number
    static constexpr size_t digitCount = 6;
    std::string digits = std::to_string(this->nextFileNumber);
    if (digits.size() < digitCount) {
        digits.insert(0, digitCount - digits.size(), '0');
    }
    IndexEntry indexEntry;
    indexEntry.fileName = std::string(FleetSettings::JOURNAL_FILE_PREFIX) + digits
                          + std::string(FleetSettings::JOURNAL_FILE_SUFFIX);

    // keep track of the file
    this->indexEntries.push_back(indexEntry);
    ++this->nextFileNumber;

    // expose the name
    return indexEntry.fileName;
}

void RecordingIndex::addRecord(const std::chrono::milliseconds wallTime)
{
    // index must hold a file
    if (this->indexEntries.empty()) {
        return;
    }

    // count the record in the last file
    IndexEntry &indexEntry = this->indexEntries.back();
    if (indexEntry.recordCount == 0) {
        indexEntry.firstWallTime = wallTime;
    }
    ++indexEntry.recordCount;
    indexEntry.lastWallTime = wallTime;
}

size_t RecordingIndex::removeOldFiles(const size_t maximumFileCount)
{
    // remove the oldest files while the index is above the maximum
    size_t removedCount = 0;
    while (this->indexEntries.size() > maximumFileCount) {
        // file leaves the disk first, a missing file is no problem
        const std::string path = this->getPath(this->indexEntries.front().fileName);
        if (std::remove(path.c_str()) != 0) {
            // warn the user
            const std::string warningMessage = "The journal file " + path
                                               + " was not removed from the disk";
            Utils::logWarning(warningMessage);
        }

        // then it leaves the index
        this->indexEntries.erase(this->indexEntries.begin());
        ++removedCount;
    }

    // expose the number of removed files
    return removedCount;
}

const std::vector<IndexEntry> &RecordingIndex::getIndexEntries() const
{
    // expose the files
    return this->indexEntries;
}

std::string RecordingIndex::getPath(const std::string &fileName) const
{
    // a directory without a name is the current one
    if (this->directory.empty()) {
        return fileName;
    }

    // a separator at the end of the directory is not doubled
    const char last = this->directory.back();
    if (last == '/' || last == '\\') {
        return this->directory + fileName;
    }

    // expose the path
    return this->directory + "/" + fileName;
}

std::string RecordingIndex::getDirectory() const
{
    // expose the directory
    return this->directory;
}

} // namespace netcom::RecordingIndex
