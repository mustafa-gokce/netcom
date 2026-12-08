#ifndef NETCOM_TEXT_TABLE_H
#define NETCOM_TEXT_TABLE_H

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace netcom::TextTable {

/*
 * Alignment type.
 */
enum class AlignmentType : uint8_t {
    UNKNOWN = 0, // unknown alignment
    LEFT = 1,    // text starts at the left edge of the column
    RIGHT = 2,   // text ends at the right edge of the column
};

/*
 * Alignment type to string.
 */
std::string_view fromAlignmentType(AlignmentType alignmentType);

/*
 * String to alignment type.
 */
AlignmentType toAlignmentType(std::string_view alignmentType);

/*
 * Column of a text table with its header and its alignment.
 */
struct TableColumn
{
    std::string header;                                   // header of the column
    AlignmentType alignmentType = AlignmentType::UNKNOWN; // alignment of the cells
};

class TextTable final
{
public:
    /*
     * Text table with aligned columns for the reports of the programs, such as the statistics of a program.
     * Its text has the headers, a line of dashes and one line per row, without a trailing line end.
     */
    TextTable();
    ~TextTable();

    // delete copy constructor and copy assignment operator
    TextTable(const TextTable &) = delete;
    TextTable &operator=(const TextTable &) = delete;

    // delete move constructor and move assignment operator
    TextTable(TextTable &&) = delete;
    TextTable &operator=(TextTable &&) = delete;

public:
    /*
     * Add a column, the columns must be added before the first row.
     * Get false when a row exists already.
     */
    [[nodiscard]] bool addColumn(std::string_view header, AlignmentType alignmentType);

    /*
     * Add a row with one cell for every column.
     * Get false when the number of cells is not the number of columns.
     */
    [[nodiscard]] bool addRow(const std::vector<std::string> &cells);

public:
    /*
     * Get the table as text.
     */
    [[nodiscard]] std::string getText() const;

    /*
     * Get the table as lines of text.
     */
    [[nodiscard]] std::vector<std::string> getLines() const;

    /*
     * Get the number of columns.
     */
    [[nodiscard]] size_t getColumnCount() const;

    /*
     * Get the number of rows.
     */
    [[nodiscard]] size_t getRowCount() const;

private:
    /*
     * Get the widths of the columns, each as wide as its longest cell or header.
     */
    [[nodiscard]] std::vector<size_t> getColumnWidths() const;

    /*
     * Get one line of the table from the cells of a row, the header row included.
     */
    [[nodiscard]] std::string getLine(const std::vector<std::string> &cells,
                                      const std::vector<size_t> &columnWidths) const;

private:
    std::vector<TableColumn> tableColumns;           // columns in their order
    std::vector<std::vector<std::string>> tableRows; // rows with one cell per column
};

} // namespace netcom::TextTable

#endif // NETCOM_TEXT_TABLE_H
