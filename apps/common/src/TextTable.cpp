#include "../include/TextTable.h"

#include <algorithm>
#include <iterator>
#include <numeric>

#include "../include/CommonSettings.h"

namespace netcom::TextTable {

std::string_view fromAlignmentType(const AlignmentType alignmentType)
{
    switch (alignmentType) {
    case AlignmentType::LEFT: {
        return {"LEFT"};
    }
    case AlignmentType::RIGHT: {
        return {"RIGHT"};
    }
    case AlignmentType::UNKNOWN:
    default: {
        return {"UNKNOWN"};
    }
    }
}

AlignmentType toAlignmentType(const std::string_view alignmentType)
{
    if (alignmentType == std::string_view("LEFT")) {
        return AlignmentType::LEFT;
    }
    if (alignmentType == std::string_view("RIGHT")) {
        return AlignmentType::RIGHT;
    }
    return AlignmentType::UNKNOWN;
}

TextTable::TextTable()
    : tableColumns()
    , tableRows()
{}

TextTable::~TextTable() {}

bool TextTable::addColumn(const std::string_view header, const AlignmentType alignmentType)
{
    // a column can not join a table that has rows
    if (!this->tableRows.empty()) {
        return false;
    }

    // add the column
    TableColumn tableColumn;
    tableColumn.header = std::string(header);
    tableColumn.alignmentType = alignmentType;
    this->tableColumns.push_back(tableColumn);

    // column added successfully
    return true;
}

bool TextTable::addRow(const std::vector<std::string> &cells)
{
    // the row must have a cell for every column
    if (cells.size() != this->tableColumns.size()) {
        return false;
    }

    // add the row
    this->tableRows.push_back(cells);

    // row added successfully
    return true;
}

std::string TextTable::getText() const
{
    // join the lines
    const std::vector<std::string> lines = this->getLines();
    return std::accumulate(lines.cbegin(),
                           lines.cend(),
                           std::string(),
                           [](const std::string &text, const std::string &line) {
                               // separate the lines with line ends
                               return text.empty() ? line : text + "\n" + line;
                           });
}

std::vector<std::string> TextTable::getLines() const
{
    // a table without columns has no lines
    if (this->tableColumns.empty()) {
        return {};
    }

    // the header row comes first
    const std::vector<size_t> columnWidths = this->getColumnWidths();
    std::vector<std::string> headers;
    std::transform(this->tableColumns.cbegin(),
                   this->tableColumns.cend(),
                   std::back_inserter(headers),
                   [](const TableColumn &tableColumn) {
                       // take the header
                       return tableColumn.header;
                   });
    std::vector<std::string> lines;
    lines.push_back(this->getLine(headers, columnWidths));

    // a line of dashes separates the headers from the rows
    std::vector<std::string> dashes;
    std::transform(columnWidths.cbegin(),
                   columnWidths.cend(),
                   std::back_inserter(dashes),
                   [](const size_t columnWidth) {
                       // draw as many dashes as the column is wide
                       return std::string(columnWidth, '-');
                   });
    lines.push_back(this->getLine(dashes, columnWidths));

    // one line per row
    std::for_each(this->tableRows.cbegin(),
                  this->tableRows.cend(),
                  [this, &lines, &columnWidths](const std::vector<std::string> &cells) {
                      // lay out the row
                      lines.push_back(this->getLine(cells, columnWidths));
                  });

    // expose the lines
    return lines;
}

size_t TextTable::getColumnCount() const
{
    // expose the column count
    return this->tableColumns.size();
}

size_t TextTable::getRowCount() const
{
    // expose the row count
    return this->tableRows.size();
}

std::vector<size_t> TextTable::getColumnWidths() const
{
    // start with the widths of the headers
    std::vector<size_t> columnWidths;
    std::transform(this->tableColumns.cbegin(),
                   this->tableColumns.cend(),
                   std::back_inserter(columnWidths),
                   [](const TableColumn &tableColumn) {
                       // a column is as wide as its header
                       return tableColumn.header.size();
                   });

    // widen them to the longest cell
    std::for_each(this->tableRows.cbegin(),
                  this->tableRows.cend(),
                  [&columnWidths](const std::vector<std::string> &cells) {
                      // compare the cells of the row with the widths
                      for (size_t columnIndex = 0; columnIndex < cells.size(); ++columnIndex) {
                          columnWidths[columnIndex] = std::max(columnWidths[columnIndex],
                                                               cells[columnIndex].size());
                      }
                  });

    // expose the widths
    return columnWidths;
}

std::string TextTable::getLine(const std::vector<std::string> &cells,
                               const std::vector<size_t> &columnWidths) const
{
    // lay out the cells one by one
    std::string line;
    for (size_t columnIndex = 0; columnIndex < cells.size(); ++columnIndex) {
        // the cell is padded to the width of its column on the side that its alignment names
        const std::string paddingText(columnWidths[columnIndex] - cells[columnIndex].size(), ' ');
        const bool rightAligned = this->tableColumns[columnIndex].alignmentType
                                  == AlignmentType::RIGHT;
        line += rightAligned ? paddingText + cells[columnIndex] : cells[columnIndex] + paddingText;

        // the columns are apart by the gap
        if (columnIndex + 1 < cells.size()) {
            line += std::string(CommonSettings::TABLE_GAP_SIZE, ' ');
        }
    }

    // the line ends at its last character
    const std::string::size_type lastCharacter = line.find_last_not_of(' ');
    if (lastCharacter == std::string::npos) {
        return {};
    }

    // expose the line without its trailing spaces
    return line.substr(0, lastCharacter + 1);
}

} // namespace netcom::TextTable
