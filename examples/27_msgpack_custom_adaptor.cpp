#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <numeric>
#include <string>

#include <msgpack.hpp>

#include "../apps/common/include/CommandLine.h"
#include "../core/include/Utils.h"

/*
 * Strong id that wraps a number so that it cannot be mixed up with another number, it travels as a plain integer.
 */
struct UserId
{
    uint32_t value = 0; // number of the user
};

class Token final
{
public:
    /*
     * Text that must not be empty, a type without a default constructor needs an as<> adaptor.
     */
    explicit Token(const std::string &text)
        : text(text)
    {}
    ~Token() = default;

    // default copy constructor and copy assignment operator
    Token(const Token &) = default;
    Token &operator=(const Token &) = default;

    // default move constructor and move assignment operator
    Token(Token &&) = default;
    Token &operator=(Token &&) = default;

public:
    /*
     * Get the text of the token.
     */
    [[nodiscard]] std::string getText() const
    {
        // expose the text
        return this->text;
    }

private:
    std::string text; // text of the token, must not be empty
};

/*
 * Decimal amount with a three letter currency and the minor units, it travels as the extension type 1.
 */
struct Money
{
    std::string currency;   // three letters of the currency
    int64_t minorUnits = 0; // amount in the smallest unit of the currency
};

/*
 * Universally unique id of 16 bytes, it travels as a fixext 16 of the extension type 2.
 */
struct Uuid
{
    std::array<uint8_t, 16> bytes = {}; // bytes of the id in network order
};

/*
 * Mode of a device that travels as its number and is refused outside the known values.
 */
enum class ModeType : uint8_t {
    UNKNOWN = 0, // unknown mode
    IDLE = 1,    // device waits
    RUNNING = 2, // device works
    FAILED = 3,  // device stopped with a failure
};

/*
 * Tagged union that travels as the array [tag, payload], the tag 0 is a number and the tag 1 is a text.
 */
struct Command
{
    uint32_t tag = 0;   // tag that tells which payload is valid
    int32_t number = 0; // payload of the tag 0
    std::string text;   // payload of the tag 1
};

/*
 * Type that a rejection check converts the bytes to.
 */
enum class TargetType : uint8_t {
    UNKNOWN = 0, // unknown type
    TOKEN = 1,   // token
    MODE = 2,    // mode
    COMMAND = 3, // command
    MONEY = 4,   // money
};

namespace msgpack {
MSGPACK_API_VERSION_NAMESPACE(v1)
{
    namespace adaptor {

    template<>
    struct convert<UserId>
    {
        /*
         * Read a strong id from an unsigned integer.
         */
        const msgpack::object &operator()(const msgpack::object &object, UserId &userId) const
        {
            // object must be a positive integer that fits 32 bits
            if (object.type != msgpack::type::POSITIVE_INTEGER || object.via.u64 > UINT32_MAX) {
                throw msgpack::type_error();
            }

            // keep the number
            userId.value = static_cast<uint32_t>(object.via.u64);
            return object;
        }
    };

    template<>
    struct pack<UserId>
    {
        /*
         * Write a strong id as its integer.
         */
        template<typename Stream>
        msgpack::packer<Stream> &operator()(msgpack::packer<Stream> &packer,
                                            const UserId &userId) const
        {
            // write the number
            packer.pack_uint32(userId.value);
            return packer;
        }
    };

    template<>
    struct object_with_zone<UserId>
    {
        /*
         * Build the object of a strong id in a zone, the form that an object tree keeps.
         */
        void operator()(msgpack::object::with_zone &object, const UserId &userId) const
        {
            // the id is an integer
            object.type = msgpack::type::POSITIVE_INTEGER;
            object.via.u64 = userId.value;
        }
    };

    template<>
    struct as<Token>
    {
        /*
         * Read a non-empty str, as<T>() cannot default-construct a Token to convert into.
         */
        [[nodiscard]] Token operator()(const msgpack::object &object) const
        {
            // object must be a str with at least one byte
            if (object.type != msgpack::type::STR || object.via.str.size == 0) {
                throw msgpack::type_error();
            }

            // build the token
            return Token(std::string(object.via.str.ptr, object.via.str.size));
        }
    };

    template<>
    struct pack<Token>
    {
        /*
         * Write a token as a str.
         */
        template<typename Stream>
        msgpack::packer<Stream> &operator()(msgpack::packer<Stream> &packer,
                                            const Token &token) const
        {
            // write the header and the body
            const std::string text = token.getText();
            packer.pack_str(static_cast<uint32_t>(text.size()));
            packer.pack_str_body(text.data(), static_cast<uint32_t>(text.size()));
            return packer;
        }
    };

    template<>
    struct convert<Money>
    {
        /*
         * Read money from the extension type 1 with three bytes of currency and eight bytes of minor units.
         */
        const msgpack::object &operator()(const msgpack::object &object, Money &money) const
        {
            // object must be the extension type 1 of eleven bytes
            static constexpr int8_t moneyType = 1;
            static constexpr size_t currencySize = 3;
            static constexpr size_t moneySize = 11;
            if (object.type != msgpack::type::EXT || object.via.ext.type() != moneyType
                || object.via.ext.size != moneySize) {
                throw msgpack::type_error();
            }

            // read the currency and the big endian minor units
            const uint8_t *bytes = reinterpret_cast<const uint8_t *>(object.via.ext.data());
            money.currency = std::string(object.via.ext.data(), currencySize);
            const uint64_t units = std::accumulate(bytes + currencySize,
                                                   bytes + moneySize,
                                                   static_cast<uint64_t>(0),
                                                   [](const uint64_t value, const uint8_t byte) {
                                                       return (value << 8) | byte;
                                                   });
            money.minorUnits = static_cast<int64_t>(units);
            return object;
        }
    };

    template<>
    struct pack<Money>
    {
        /*
         * Write money as the extension type 1.
         */
        template<typename Stream>
        msgpack::packer<Stream> &operator()(msgpack::packer<Stream> &packer,
                                            const Money &money) const
        {
            // write the header and the currency
            static constexpr int8_t moneyType = 1;
            static constexpr size_t currencySize = 3;
            static constexpr size_t unitsSize = 8;
            packer.pack_ext(currencySize + unitsSize, moneyType);
            packer.pack_ext_body(money.currency.data(), currencySize);

            // write the minor units big endian, the highest byte first
            const uint64_t units = static_cast<uint64_t>(money.minorUnits);
            std::string bytes(unitsSize, 0);
            for (size_t index = 0; index < unitsSize; ++index) {
                bytes[index] = static_cast<char>((units >> (8 * (unitsSize - 1 - index))) & 0xFF);
            }
            packer.pack_ext_body(bytes.data(), unitsSize);
            return packer;
        }
    };

    template<>
    struct convert<Uuid>
    {
        /*
         * Read a universally unique id from a fixext 16 of the extension type 2.
         */
        const msgpack::object &operator()(const msgpack::object &object, Uuid &uuid) const
        {
            // object must be the extension type 2 of sixteen bytes
            static constexpr int8_t uuidType = 2;
            if (object.type != msgpack::type::EXT || object.via.ext.type() != uuidType
                || object.via.ext.size != uuid.bytes.size()) {
                throw msgpack::type_error();
            }

            // copy the bytes
            const uint8_t *bytes = reinterpret_cast<const uint8_t *>(object.via.ext.data());
            std::copy(bytes, bytes + uuid.bytes.size(), uuid.bytes.begin());
            return object;
        }
    };

    template<>
    struct pack<Uuid>
    {
        /*
         * Write a universally unique id as a fixext 16 of the extension type 2.
         */
        template<typename Stream>
        msgpack::packer<Stream> &operator()(msgpack::packer<Stream> &packer, const Uuid &uuid) const
        {
            // write the header and the bytes
            static constexpr int8_t uuidType = 2;
            static constexpr uint32_t uuidSize = 16;
            packer.pack_ext(uuidSize, uuidType);
            packer.pack_ext_body(reinterpret_cast<const char *>(uuid.bytes.data()), uuidSize);
            return packer;
        }
    };

    template<>
    struct convert<ModeType>
    {
        /*
         * Read a mode from an integer and refuse a number that no known mode has.
         */
        const msgpack::object &operator()(const msgpack::object &object, ModeType &mode) const
        {
            // object must be the number of a known mode
            if (object.type != msgpack::type::POSITIVE_INTEGER
                || object.via.u64 < static_cast<uint64_t>(ModeType::IDLE)
                || object.via.u64 > static_cast<uint64_t>(ModeType::FAILED)) {
                throw msgpack::type_error();
            }

            // keep the mode
            mode = static_cast<ModeType>(object.via.u64);
            return object;
        }
    };

    template<>
    struct pack<ModeType>
    {
        /*
         * Write a mode as its integer.
         */
        template<typename Stream>
        msgpack::packer<Stream> &operator()(msgpack::packer<Stream> &packer,
                                            const ModeType &mode) const
        {
            // write the number
            packer.pack_uint8(static_cast<uint8_t>(mode));
            return packer;
        }
    };

    template<>
    struct convert<Command>
    {
        /*
         * Read a command from [tag, payload] and refuse a tag that is not known.
         */
        const msgpack::object &operator()(const msgpack::object &object, Command &command) const
        {
            // object must be an array of a tag and a payload
            if (object.type != msgpack::type::ARRAY || object.via.array.size != 2
                || object.via.array.ptr[0].type != msgpack::type::POSITIVE_INTEGER) {
                throw msgpack::type_error();
            }

            // the tag 0 carries a number
            command.tag = object.via.array.ptr[0].as<uint32_t>();
            if (command.tag == 0) {
                command.number = object.via.array.ptr[1].as<int32_t>();
                return object;
            }

            // the tag 1 carries a text
            if (command.tag == 1) {
                command.text = object.via.array.ptr[1].as<std::string>();
                return object;
            }

            // any other tag is refused
            throw msgpack::type_error();
        }
    };

    template<>
    struct pack<Command>
    {
        /*
         * Write a command as [tag, payload].
         */
        template<typename Stream>
        msgpack::packer<Stream> &operator()(msgpack::packer<Stream> &packer,
                                            const Command &command) const
        {
            // write the tag and the payload of the tag
            packer.pack_array(2);
            packer.pack_uint32(command.tag);
            if (command.tag == 0) {
                packer.pack_int32(command.number);
            } else {
                packer.pack(command.text);
            }
            return packer;
        }
    };

    } // namespace adaptor
}
} // namespace msgpack

/*
 * Get the bytes of the buffer as upper case hex text.
 */
[[nodiscard]] std::string getPackedHex(const msgpack::sbuffer &buffer);

/*
 * Get the name of the exception that the conversion of the bytes to the target type throws, "none" without one.
 */
[[nodiscard]] std::string getRejection(const std::string &bytes, TargetType targetType);

/*
 * Print a PASS or FAIL line with the group and the bytes and count a failure.
 */
void printCheck(const std::string &group,
                bool correct,
                const std::string &hexText,
                size_t &mismatchCount);

/*
 * Main entry point of the executable.
 */
int main(int argc, char *argv[]);

int main(int argc, char *argv[])
{
    using namespace netcom;

    // the command line answers --help and a wrong command line by itself
    CommandLine::CommandLine commandLine("netcom_example_27_msgpack_custom_adaptor", "");
    int commandLineExitCode = 0;
    if (!commandLine.parse(argc, argv, commandLineExitCode)) {
        return commandLineExitCode;
    }

    // a strong id is an integer on the wire
    size_t mismatchCount = 0;
    msgpack::sbuffer buffer;
    UserId userId;
    userId.value = 300;
    msgpack::pack(buffer, userId);
    msgpack::object_handle handle = msgpack::unpack(buffer.data(), buffer.size());
    printCheck("UserId 300",
               getPackedHex(buffer) == "CD 01 2C" && handle.get().as<UserId>().value == 300,
               getPackedHex(buffer),
               mismatchCount);
    buffer.clear();

    // a type without a default constructor comes back through as<>
    msgpack::pack(buffer, Token("abc"));
    handle = msgpack::unpack(buffer.data(), buffer.size());
    printCheck("Token abc",
               getPackedHex(buffer) == "A3 61 62 63" && handle.get().as<Token>().getText() == "abc",
               getPackedHex(buffer),
               mismatchCount);
    buffer.clear();
    printCheck("Token empty is refused",
               getRejection(std::string("\xA0", 1), TargetType::TOKEN) == "type_error",
               "A0",
               mismatchCount);

    // money is the extension type 1: currency, then the minor units big endian
    Money euros;
    euros.currency = "EUR";
    euros.minorUnits = 1234;
    msgpack::pack(buffer, euros);
    handle = msgpack::unpack(buffer.data(), buffer.size());
    const Money eurosBack = handle.get().as<Money>();
    printCheck("Money EUR 1234 as ext 1",
               getPackedHex(buffer) == "C7 0B 01 45 55 52 00 00 00 00 00 00 04 D2"
                   && eurosBack.currency == "EUR" && eurosBack.minorUnits == 1234,
               getPackedHex(buffer),
               mismatchCount);
    buffer.clear();
    Money dollars;
    dollars.currency = "USD";
    dollars.minorUnits = -5;
    msgpack::pack(buffer, dollars);
    handle = msgpack::unpack(buffer.data(), buffer.size());
    printCheck("Money USD -5",
               getPackedHex(buffer) == "C7 0B 01 55 53 44 FF FF FF FF FF FF FF FB"
                   && handle.get().as<Money>().minorUnits == -5,
               getPackedHex(buffer),
               mismatchCount);
    buffer.clear();
    printCheck("Money of 2 bytes is refused",
               getRejection(std::string("\xD5\x01\x45\x55", 4), TargetType::MONEY) == "type_error",
               "D5 01 45 55",
               mismatchCount);

    // a uuid is a fixext 16 of the extension type 2: the header D8 02 and the sixteen bytes
    Uuid uuid;
    std::iota(uuid.bytes.begin(), uuid.bytes.end(), static_cast<uint8_t>(0));
    msgpack::pack(buffer, uuid);
    handle = msgpack::unpack(buffer.data(), buffer.size());
    printCheck("Uuid as fixext 16 type 2",
               getPackedHex(buffer) == "D8 02 00 01 02 03 04 05 06 07 08 09 0A 0B 0C 0D 0E 0F"
                   && handle.get().as<Uuid>().bytes == uuid.bytes,
               getPackedHex(buffer),
               mismatchCount);
    buffer.clear();

    // an enum that checks its range refuses the number 4, which MSGPACK_ADD_ENUM would accept
    msgpack::pack(buffer, ModeType::RUNNING);
    handle = msgpack::unpack(buffer.data(), buffer.size());
    printCheck("ModeType RUNNING",
               getPackedHex(buffer) == "02" && handle.get().as<ModeType>() == ModeType::RUNNING,
               getPackedHex(buffer),
               mismatchCount);
    buffer.clear();
    printCheck("ModeType 4 is refused",
               getRejection(std::string("\x04", 1), TargetType::MODE) == "type_error",
               "04",
               mismatchCount);

    // a tagged union is [tag, payload] and an unknown tag is refused
    Command numberCommand;
    numberCommand.tag = 0;
    numberCommand.number = -7;
    msgpack::pack(buffer, numberCommand);
    handle = msgpack::unpack(buffer.data(), buffer.size());
    printCheck("Command tag 0 number -7",
               getPackedHex(buffer) == "92 00 F9" && handle.get().as<Command>().number == -7,
               getPackedHex(buffer),
               mismatchCount);
    buffer.clear();
    Command textCommand;
    textCommand.tag = 1;
    textCommand.text = "go";
    msgpack::pack(buffer, textCommand);
    handle = msgpack::unpack(buffer.data(), buffer.size());
    printCheck("Command tag 1 text go",
               getPackedHex(buffer) == "92 01 A2 67 6F" && handle.get().as<Command>().text == "go",
               getPackedHex(buffer),
               mismatchCount);
    buffer.clear();
    printCheck("Command tag 2 is refused",
               getRejection(std::string("\x92\x02\x01", 3), TargetType::COMMAND) == "type_error",
               "92 02 01",
               mismatchCount);

    // the object of an adaptor can be built in a zone as well
    msgpack::zone zone;
    UserId zoneUserId;
    zoneUserId.value = 7;
    const msgpack::object object(zoneUserId, zone);
    printCheck("object_with_zone UserId 7",
               object.type == msgpack::type::POSITIVE_INTEGER && object.via.u64 == 7,
               "positive integer 7",
               mismatchCount);

    // the library checks the bytes itself
    Utils::printLine(
        "netcom reads its messages with MessageReader, which returns a status instead of "
        "throwing");

    // every round trip must match
    if (mismatchCount != 0) {
        Utils::logWarning("Some round trips differ");
        return 1;
    }

    // report that every round trip matched
    Utils::printLine("every round trip matched");

    // example finished successfully
    return 0;
}

std::string getPackedHex(const msgpack::sbuffer &buffer)
{
    using namespace netcom;

    // expose the bytes as hex text
    return Utils::getHexText(reinterpret_cast<const uint8_t *>(buffer.data()), buffer.size());
}

std::string getRejection(const std::string &bytes, const TargetType targetType)
{
    // convert the bytes to the target type, only the exception matters
    const msgpack::object_handle handle = msgpack::unpack(bytes.data(), bytes.size());
    try {
        if (targetType == TargetType::TOKEN) {
            [[maybe_unused]] const Token token = handle.get().as<Token>();
        } else if (targetType == TargetType::MODE) {
            [[maybe_unused]] const ModeType mode = handle.get().as<ModeType>();
        } else if (targetType == TargetType::COMMAND) {
            [[maybe_unused]] const Command command = handle.get().as<Command>();
        } else if (targetType == TargetType::MONEY) {
            [[maybe_unused]] const Money money = handle.get().as<Money>();
        }
    }

    // object is refused by the adaptor
    catch ([[maybe_unused]] const msgpack::type_error &error) {
        return "type_error";
    }

    // no exception
    return "none";
}

void printCheck(const std::string &group,
                const bool correct,
                const std::string &hexText,
                size_t &mismatchCount)
{
    using namespace netcom;

    // print the line with the group padded to its column
    static constexpr size_t groupWidth = 32;
    const std::string padding(groupWidth - std::min(group.size(), groupWidth), ' ');
    Utils::printLine(std::string(correct ? "PASS " : "FAIL ") + group + padding + hexText);

    // count a failure
    if (!correct) {
        ++mismatchCount;
    }
}
