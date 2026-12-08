#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <map>
#include <sstream>
#include <string>
#include <vector>

#include <msgpack.hpp>

#include "../apps/common/include/CommandLine.h"
#include "../core/include/Utils.h"

/*
 * Get the bytes of the buffer as upper case hex text.
 */
[[nodiscard]] std::string getPackedHex(const msgpack::sbuffer &buffer);

/*
 * Get a short text of any object, written by walking its type at run time.
 */
[[nodiscard]] std::string getObjectText(const msgpack::object &object);

/*
 * Get the value that a map holds for a str key, nullptr when the object is no map or has no such key.
 */
[[nodiscard]] const msgpack::object *getMapValue(const msgpack::object &object,
                                                 const std::string &key);

/*
 * Print a PASS or FAIL line with the group and the text and count a failure.
 */
void printCheck(const std::string &group,
                bool correct,
                const std::string &text,
                size_t &mismatchCount);

/*
 * Main entry point of the executable.
 */
int main(int argc, char *argv[]);

int main(int argc, char *argv[])
{
    using namespace netcom;

    // the command line answers --help and a wrong command line by itself
    CommandLine::CommandLine commandLine("netcom_example_28_msgpack_dynamic", "");
    int commandLineExitCode = 0;
    if (!commandLine.parse(argc, argv, commandLineExitCode)) {
        return commandLineExitCode;
    }

    // pack a document whose layout the reader does not know: a map of mixed values
    size_t mismatchCount = 0;
    msgpack::sbuffer buffer;
    msgpack::packer<msgpack::sbuffer> packer(buffer);
    packer.pack_map(4);
    packer.pack(std::string("id"));
    packer.pack(7);
    packer.pack(std::string("tags"));
    packer.pack(std::vector<std::string>{"a", "b"});
    packer.pack(std::string("ratio"));
    packer.pack(2.5);
    packer.pack(std::string("nested"));
    packer.pack_map(2);
    packer.pack(std::string("ok"));
    packer.pack_true();
    packer.pack(std::string("none"));
    packer.pack_nil();
    const std::string original(buffer.data(), buffer.size());

    // walk it by type
    const msgpack::object_handle handle = msgpack::unpack(original.data(), original.size());
    const msgpack::object &root = handle.get();
    const std::string walked = getObjectText(root);
    printCheck("walk by type",
               walked == "{id:7,tags:[a,b],ratio:2.50,nested:{ok:true,none:nil}}",
               walked,
               mismatchCount);

    // the stream operator prints the same tree as JSON text, the form for a log line
    std::ostringstream logged;
    logged << root;
    printCheck("print for a log",
               logged.str()
                   == "{\"id\":7,\"tags\":[\"a\",\"b\"],\"ratio\":2.5,\"nested\":{\"ok\":true,"
                      "\"none\":null}}",
               logged.str(),
               mismatchCount);

    // route by a key and the type of its value
    const msgpack::object *id = getMapValue(root, "id");
    const msgpack::object *missing = getMapValue(root, "missing");
    const msgpack::object *tags = getMapValue(root, "tags");
    printCheck("route by key",
               id != nullptr && id->as<int32_t>() == 7 && missing == nullptr && tags != nullptr
                   && tags->type == msgpack::type::ARRAY && tags->via.array.size == 2,
               "id 7, missing key found nothing, tags is an array of 2",
               mismatchCount);

    // the object packs again to the bytes it came from
    msgpack::sbuffer repacked;
    msgpack::pack(repacked, root);
    printCheck("pack the object again",
               std::string(repacked.data(), repacked.size()) == original,
               getPackedHex(repacked).substr(0, 23) + " ...",
               mismatchCount);

    // an object can be built in a zone from a C++ value, and the zone owns its memory
    msgpack::zone zone;
    const msgpack::object built(std::vector<int32_t>{1, 2, 3}, zone);
    msgpack::sbuffer builtBuffer;
    msgpack::pack(builtBuffer, built);
    printCheck("object built in a zone",
               getPackedHex(builtBuffer) == "93 01 02 03" && getObjectText(built) == "[1,2,3]",
               getPackedHex(builtBuffer),
               mismatchCount);

    // a map can be built the same way, the order of a std::map is the order of the keys
    std::map<std::string, int32_t> map;
    map.emplace("y", 2);
    map.emplace("x", 1);
    const msgpack::object builtMap(map, zone);
    printCheck("map built in a zone",
               getObjectText(builtMap) == "{x:1,y:2}",
               getObjectText(builtMap),
               mismatchCount);

    // two objects compare by value, and a clone owns a copy of the tree
    const msgpack::object_handle cloned = msgpack::clone(root);
    printCheck("compare and clone",
               cloned.get() == root && !(builtMap == root) && getObjectText(cloned.get()) == walked,
               "the clone equals the original",
               mismatchCount);

    // the library walks its messages with MessageReader and its own readers
    Utils::printLine(
        "netcom reads its messages with MessageReader, and uses neither the x3 parser nor "
        "the Boost adaptors, both need Boost");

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

std::string getObjectText(const msgpack::object &object)
{
    using namespace netcom;

    // name the scalar families
    switch (object.type) {
    case msgpack::type::NIL:
        return "nil";
    case msgpack::type::BOOLEAN:
        return object.via.boolean ? "true" : "false";
    case msgpack::type::POSITIVE_INTEGER:
        return std::to_string(object.via.u64);
    case msgpack::type::NEGATIVE_INTEGER:
        return std::to_string(object.via.i64);
    case msgpack::type::FLOAT32:
    case msgpack::type::FLOAT64:
        return Utils::getDecimalText(object.via.f64, 2);
    case msgpack::type::STR:
        return std::string(object.via.str.ptr, object.via.str.size);
    case msgpack::type::BIN:
        return "bin(" + std::to_string(object.via.bin.size) + ")";
    case msgpack::type::EXT:
        return "ext(" + std::to_string(object.via.ext.type()) + ")";
    case msgpack::type::ARRAY: {
        // walk the elements
        std::string text = "[";
        for (uint32_t index = 0; index < object.via.array.size; ++index) {
            text += (index == 0 ? "" : ",") + getObjectText(object.via.array.ptr[index]);
        }
        return text + "]";
    }
    case msgpack::type::MAP: {
        // walk the pairs
        std::string text = "{";
        for (uint32_t index = 0; index < object.via.map.size; ++index) {
            text += (index == 0 ? "" : ",") + getObjectText(object.via.map.ptr[index].key) + ":"
                    + getObjectText(object.via.map.ptr[index].val);
        }
        return text + "}";
    }
    default:
        return "unknown";
    }
}

const msgpack::object *getMapValue(const msgpack::object &object, const std::string &key)
{
    // only a map has keys
    if (object.type != msgpack::type::MAP) {
        return nullptr;
    }

    // find the pair with the str key
    const msgpack::object_kv *pairsBegin = object.via.map.ptr;
    const msgpack::object_kv *pairsEnd = pairsBegin + object.via.map.size;
    const msgpack::object_kv *pair
        = std::find_if(pairsBegin, pairsEnd, [&key](const msgpack::object_kv &candidate) {
              return candidate.key.type == msgpack::type::STR
                     && std::string(candidate.key.via.str.ptr, candidate.key.via.str.size) == key;
          });

    // a missing key has no value
    if (pair == pairsEnd) {
        return nullptr;
    }

    // expose the value of the key
    return &pair->val;
}

void printCheck(const std::string &group,
                const bool correct,
                const std::string &text,
                size_t &mismatchCount)
{
    using namespace netcom;

    // print the line with the group padded to its column
    static constexpr size_t groupWidth = 30;
    const std::string padding(groupWidth - std::min(group.size(), groupWidth), ' ');
    Utils::printLine(std::string(correct ? "PASS " : "FAIL ") + group + padding + text);

    // count a failure
    if (!correct) {
        ++mismatchCount;
    }
}
