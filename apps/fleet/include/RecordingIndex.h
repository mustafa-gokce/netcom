#ifndef NETCOM_RECORDING_INDEX_H
#define NETCOM_RECORDING_INDEX_H

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace netcom::RecordingIndex {

/*
 * Line of the index: one journal file of a recording.
 */
struct IndexEntry
{
    std::string fileName;     // name of the journal file inside the directory
    uint64_t recordCount = 0; // records written to the file
    std::chrono::milliseconds firstWallTime
        = std::chrono::milliseconds::zero(); // wall time of the first record of the file
    std::chrono::milliseconds lastWallTime
        = std::chrono::milliseconds::zero(); // wall time of the last record of the file
};

class RecordingIndex final
{
public:
    /*
     * Index of a recording: the journal files of a directory in their order, one text line per file.
     * The recorder never creates or lists directories, because GCC 7 has no <filesystem>.
     * The directory must exist and the index names every file, so a reader needs nothing else.
     * The index is replaced whole: the new text goes to the temporary file, which std::rename moves over the index.
     * Windows refuses to rename over an existing file, so when the rename fails the old index is removed first.
     * A reader that finds no index takes the temporary file.
     * An index that names more than the maximum journal file count is refused like a corrupt one.
     * Beyond the maximum journal file count the oldest file is removed with std::remove and leaves the index.
     */
    explicit RecordingIndex(const std::string &directory);
    ~RecordingIndex() = default;

    // delete copy constructor and copy assignment operator
    RecordingIndex(const RecordingIndex &) = delete;
    RecordingIndex &operator=(const RecordingIndex &) = delete;

    // delete move constructor and move assignment operator
    RecordingIndex(RecordingIndex &&) = delete;
    RecordingIndex &operator=(RecordingIndex &&) = delete;

public:
    /*
     * Read the index of the directory, or its temporary file when the index is missing.
     * Get true for a directory without either, the index is empty then.
     * Get false for an index that cannot be read or holds a line that is not an index line.
     */
    [[nodiscard]] bool load();

    /*
     * Write the index through its temporary file and get whether it was replaced.
     */
    [[nodiscard]] bool save() const;

    /*
     * Add the next journal file at the end of the index and get its name.
     */
    [[nodiscard]] std::string addFile();

    /*
     * Count a record of the last journal file with its wall time.
     */
    void addRecord(std::chrono::milliseconds wallTime);

    /*
     * Remove the oldest journal files beyond the maximum count, from the disk and from the index.
     * Get the number of files removed.
     */
    [[nodiscard]] size_t removeOldFiles(size_t maximumFileCount);

    /*
     * Get the files of the index in their order.
     */
    [[nodiscard]] const std::vector<IndexEntry> &getIndexEntries() const;

    /*
     * Get the path of a file of the directory.
     */
    [[nodiscard]] std::string getPath(const std::string &fileName) const;

    /*
     * Get the directory of the recording.
     */
    [[nodiscard]] std::string getDirectory() const;

private:
    const std::string directory;          // directory of the recording, it must exist
    std::vector<IndexEntry> indexEntries; // files in their order
    uint64_t nextFileNumber;              // number of the next journal file name
};

} // namespace netcom::RecordingIndex

#endif // NETCOM_RECORDING_INDEX_H
