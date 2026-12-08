#include <algorithm>
#include <cstddef>
#include <string>
#include <vector>

#include <catch2/catch_all.hpp>

#include "../apps/common/include/TextTable.h"

using namespace netcom;

class TestTextTable
{
public:
    /*
     * Text table test fixture.
     */
    TestTextTable()
        : textTable()
    {
        // initialize the columns
        REQUIRE(textTable.addColumn("counter", TextTable::AlignmentType::LEFT));
        REQUIRE(textTable.addColumn("value", TextTable::AlignmentType::RIGHT));
    }
    ~TestTextTable() = default;

    // delete copy and move operators
    TestTextTable(const TestTextTable &other) = delete;
    TestTextTable &operator=(const TestTextTable &other) = delete;
    TestTextTable(TestTextTable &&other) noexcept = delete;
    TestTextTable &operator=(TestTextTable &&other) noexcept = delete;

protected:
    TextTable::TextTable textTable; // table under test
};

TEST_CASE_METHOD(TestTextTable,
                 "Table without rows shows its headers and a line of dashes",
                 "[TextTable][testHeaders]")
{
    // check the lines of the empty table
    REQUIRE(textTable.getColumnCount() == static_cast<size_t>(2));
    REQUIRE(textTable.getRowCount() == static_cast<size_t>(0));
    REQUIRE(textTable.getLines() == std::vector<std::string>({"counter  value", "-------  -----"}));
}

TEST_CASE_METHOD(TestTextTable,
                 "Columns are as wide as their longest cell and aligned as asked",
                 "[TextTable][testAlignment]")
{
    // add rows with cells of different widths
    REQUIRE(textTable.addRow({"requests", "12"}));
    REQUIRE(textTable.addRow({"stops", "123456"}));

    // check the text, the left column pads on the right and the right column on the left
    REQUIRE(textTable.getRowCount() == static_cast<size_t>(2));
    REQUIRE(textTable.getText()
            == "counter    value\n"
               "--------  ------\n"
               "requests      12\n"
               "stops     123456");
}

TEST_CASE_METHOD(TestTextTable,
                 "Lines end at their last character",
                 "[TextTable][testTrailingSpaces]")
{
    // add a row with an empty last cell
    REQUIRE(textTable.addRow({"idle", ""}));

    // check that no line ends with a space
    const std::vector<std::string> lines = textTable.getLines();
    REQUIRE(lines.size() == static_cast<size_t>(3));
    REQUIRE(lines.at(2) == "idle");
    std::for_each(lines.cbegin(), lines.cend(), [](const std::string &line) {
        // a line has no trailing space
        REQUIRE(line.back() == line.at(line.find_last_not_of(' ')));
    });
}

TEST_CASE_METHOD(TestTextTable,
                 "Rows need one cell per column and columns come first",
                 "[TextTable][testRefusals]")
{
    // a row with too few or too many cells is refused
    REQUIRE_FALSE(textTable.addRow({"one"}));
    REQUIRE_FALSE(textTable.addRow({"one", "two", "three"}));
    REQUIRE(textTable.getRowCount() == static_cast<size_t>(0));

    // a column after the first row is refused
    REQUIRE(textTable.addRow({"one", "1"}));
    REQUIRE_FALSE(textTable.addColumn("late", TextTable::AlignmentType::LEFT));
    REQUIRE(textTable.getColumnCount() == static_cast<size_t>(2));
}

TEST_CASE_METHOD(TestTextTable, "Table without columns has no text", "[TextTable][testEmpty]")
{
    // build a table without columns
    TextTable::TextTable emptyTable;
    REQUIRE(emptyTable.getLines().empty());
    REQUIRE(emptyTable.getText().empty());
    REQUIRE(emptyTable.addRow(std::vector<std::string>()));
}

TEST_CASE_METHOD(TestTextTable, "Alignment converters round trip", "[TextTable][testConverters]")
{
    // convert every alignment
    REQUIRE(TextTable::toAlignmentType(TextTable::fromAlignmentType(TextTable::AlignmentType::LEFT))
            == TextTable::AlignmentType::LEFT);
    REQUIRE(TextTable::toAlignmentType(TextTable::fromAlignmentType(TextTable::AlignmentType::RIGHT))
            == TextTable::AlignmentType::RIGHT);
    REQUIRE(TextTable::toAlignmentType("bogus") == TextTable::AlignmentType::UNKNOWN);
    REQUIRE(TextTable::fromAlignmentType(TextTable::AlignmentType::UNKNOWN) == "UNKNOWN");
}
