#include "../include/FleetSecurity.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <cerrno>
#include <cstdio>
#include <fstream>
#include <map>
#include <utility>

#include "../../../core/include/Definitions.h"
#include "../../../security/include/CurveKeyPair.h"
#include "../../../security/include/CurveKeys.h"
#include "../include/FleetSettings.h"

namespace netcom::FleetSecurity {

namespace {

/*
 * Get the kind word of a device line.
 */
[[nodiscard]] std::string getDeviceKind()
{
    // expose the word
    return "device";
}

/*
 * Get the kind word of a gateway line.
 */
[[nodiscard]] std::string getGatewayKind()
{
    // expose the word
    return "gateway";
}

/*
 * Get the kind word of a consumer line.
 */
[[nodiscard]] std::string getConsumerKind()
{
    // expose the word
    return "consumer";
}

/*
 * Get the token that stands for the empty prefix, which a line can not hold as an empty word.
 */
[[nodiscard]] std::string getEmptyPrefixToken()
{
    // expose the token
    return "\"\"";
}

/*
 * Get the words of a line, separated by spaces and tabs.
 */
[[nodiscard]] std::vector<std::string> getWords(const std::string_view line)
{
    // cut the line at every run of spaces and tabs
    static constexpr std::string_view spaceCharacters = " \t";
    std::vector<std::string> words;
    size_t wordStart = line.find_first_not_of(spaceCharacters);
    while (wordStart != std::string_view::npos) {
        const size_t wordEnd = line.find_first_of(spaceCharacters, wordStart);
        words.emplace_back(line.substr(wordStart, wordEnd - wordStart));
        wordStart = line.find_first_not_of(spaceCharacters, wordEnd);
    }
    return words;
}

/*
 * Get the lines of a text without their line feeds and the carriage returns of Windows line ends.
 */
[[nodiscard]] std::vector<std::string> getLines(const std::string &text)
{
    // cut the text at every line feed, a last line without one counts too
    std::vector<std::string> lines;
    size_t lineStart = 0;
    while (lineStart < text.size()) {
        const size_t lineEnd = std::min(text.find('\n', lineStart), text.size());
        std::string line = text.substr(lineStart, lineEnd - lineStart);
        if (!line.empty() && line.back() == '\r') {
            line.pop_back();
        }
        lines.push_back(line);
        lineStart = lineEnd + 1;
    }
    return lines;
}

/*
 * Get the lines of a text with their line feeds and carriage returns, so a rewrite keeps them byte for byte.
 */
[[nodiscard]] std::vector<std::string> getLinesWithEnds(const std::string &text)
{
    // cut the text behind every line feed, a last line without one counts too
    std::vector<std::string> linesWithEnds;
    size_t lineStart = 0;
    while (lineStart < text.size()) {
        const size_t lineEnd = std::min(text.find('\n', lineStart), text.size() - 1);
        linesWithEnds.push_back(text.substr(lineStart, lineEnd + 1 - lineStart));
        lineStart = lineEnd + 1;
    }
    return linesWithEnds;
}

/*
 * Get whether a line holds no entry: it is empty, only spaces or a comment.
 */
[[nodiscard]] bool getLineWithoutEntry(const std::string_view line)
{
    // first character that is not a space decides
    const size_t firstCharacter = line.find_first_not_of(" \t");
    return firstCharacter == std::string_view::npos || line.at(firstCharacter) == '#';
}

/*
 * Get whether a key name holds only letters, digits, minus and underscore, the names of the key store.
 */
[[nodiscard]] bool getKeyNameValid(const std::string &keyName)
{
    // name must not be empty and must fit a topic level
    if (keyName.empty() || keyName.size() > FleetDefinitions::MAXIMUM_TOPIC_SIZE) {
        return false;
    }

    // every character must be allowed
    return std::all_of(keyName.cbegin(), keyName.cend(), [](const char character) {
        // letters, digits, minus and underscore
        return std::isalnum(static_cast<uint8_t>(character)) != 0 || character == '-'
               || character == '_';
    });
}

/*
 * Get a text in lower case.
 */
[[nodiscard]] std::string getLowerCaseText(const std::string_view text)
{
    // change every letter
    std::string lowerCaseText(text);
    std::transform(lowerCaseText.begin(),
                   lowerCaseText.end(),
                   lowerCaseText.begin(),
                   [](const char character) {
                       // lower case of the character
                       return static_cast<char>(std::tolower(static_cast<uint8_t>(character)));
                   });
    return lowerCaseText;
}

/*
 * Get a text in upper case.
 */
[[nodiscard]] std::string getUpperCaseText(const std::string_view text)
{
    // change every letter
    std::string upperCaseText(text);
    std::transform(upperCaseText.begin(),
                   upperCaseText.end(),
                   upperCaseText.begin(),
                   [](const char character) {
                       // upper case of the character
                       return static_cast<char>(std::toupper(static_cast<uint8_t>(character)));
                   });
    return upperCaseText;
}

/*
 * Read the prefixes of a line from a word on, false with a reason for a prefix that is too long.
 */
[[nodiscard]] bool readPrefixes(const std::vector<std::string> &words,
                                const size_t firstWord,
                                std::vector<std::string> &prefixes,
                                std::string &errorText)
{
    // every word from the first prefix on is a prefix, the token "" is the empty prefix
    const std::vector<std::string>::const_iterator longPrefix
        = std::find_if(words.cbegin() + static_cast<std::ptrdiff_t>(firstWord),
                       words.cend(),
                       [&prefixes](const std::string &word) {
                           // prefix must fit a topic
                           if (word.size() > FleetDefinitions::MAXIMUM_TOPIC_SIZE) {
                               return true;
                           }
                           prefixes.push_back(word == getEmptyPrefixToken() ? std::string() : word);
                           return false;
                       });
    if (longPrefix != words.cend()) {
        errorText = "the prefix " + *longPrefix + " is longer than a topic";
        return false;
    }

    // prefixes read successfully
    return true;
}

/*
 * Read an entry from the words of a line, false with a reason.
 */
[[nodiscard]] bool readEntry(const std::vector<std::string> &words,
                             AllowListEntry &allowListEntry,
                             std::string &errorText)
{
    // device: kind, device name and key
    static constexpr size_t deviceWordCount = 3;
    static constexpr size_t gatewayPrefixWord = 3;
    static constexpr size_t consumerKeyWord = 3;
    static constexpr size_t consumerPrefixWord = 4;
    allowListEntry.kind = words.front();
    if (allowListEntry.kind == getDeviceKind()) {
        if (words.size() != deviceWordCount) {
            errorText = "a device line has a device name and a key only";
            return false;
        }
        allowListEntry.name = words.at(1);
        allowListEntry.publicKey = words.at(2);
        if (!FleetDefinitions::getDeviceNameValid(allowListEntry.name)) {
            errorText = "the device name " + allowListEntry.name + " is not like site1.dev0042";
            return false;
        }
    }

    // gateway: kind, key name, key and at least one prefix
    else if (allowListEntry.kind == getGatewayKind()) {
        if (words.size() <= gatewayPrefixWord) {
            errorText = "a gateway line has a name, a key and at least one prefix";
            return false;
        }
        allowListEntry.name = words.at(1);
        allowListEntry.publicKey = words.at(2);
        if (!readPrefixes(words, gatewayPrefixWord, allowListEntry.prefixes, errorText)) {
            return false;
        }
    }

    // consumer: kind, key name, class, key and its prefixes
    else if (allowListEntry.kind == getConsumerKind()) {
        if (words.size() <= consumerKeyWord) {
            errorText = "a consumer line has a name, a class, a key and its prefixes";
            return false;
        }
        allowListEntry.name = words.at(1);
        allowListEntry.consumerClassType = FleetDefinitions::toConsumerClassType(
            getUpperCaseText(words.at(2)));
        allowListEntry.publicKey = words.at(consumerKeyWord);
        if (allowListEntry.consumerClassType == FleetDefinitions::ConsumerClassType::UNKNOWN) {
            errorText = "the consumer class " + words.at(2)
                        + " is not dashboard, alerter, recorder or analytics";
            return false;
        }
        if (!readPrefixes(words, consumerPrefixWord, allowListEntry.prefixes, errorText)) {
            return false;
        }
    }

    // no other kind exists
    else {
        errorText = "the kind " + allowListEntry.kind + " is not device, gateway or consumer";
        return false;
    }

    // name of a gateway or a consumer must be a key name
    if (allowListEntry.kind != getDeviceKind() && !getKeyNameValid(allowListEntry.name)) {
        errorText = "the name " + allowListEntry.name
                    + " is not made of letters, digits, minus and underscore";
        return false;
    }

    // key must be a Z85 CURVE key
    if (CurveKeys::getKeyStatusType(allowListEntry.publicKey) != CurveKeys::KeyStatusType::VALID) {
        errorText = "the key of " + allowListEntry.name + " is not a Z85 CURVE key";
        return false;
    }

    // entry read successfully
    return true;
}

/*
 * Get the name and the key of a line, false for a line without an entry.
 */
[[nodiscard]] bool getLineNameAndKey(const std::string &line,
                                     std::string &name,
                                     std::string &publicKey)
{
    // line must hold an entry of a known kind
    if (getLineWithoutEntry(line)) {
        return false;
    }
    const std::vector<std::string> words = getWords(line);
    static constexpr size_t consumerKeyWord = 3;
    const size_t keyWord = words.front() == getConsumerKind() ? consumerKeyWord : 2;
    if (words.size() <= keyWord) {
        return false;
    }

    // name and key of the line
    name = words.at(1);
    publicKey = words.at(keyWord);
    return true;
}

/*
 * Read the allow-list file up to its maximum size, found is false for a file that does not exist.
 */
[[nodiscard]] bool readAllowListFile(const std::string &allowListPath,
                                     bool &found,
                                     std::string &allowListText,
                                     std::string &errorText)
{
    // file must open, a missing file is told apart
    errno = 0;
    std::ifstream stream(allowListPath, std::ios::in | std::ios::binary);
    if (!stream.is_open()) {
        found = errno != ENOENT;
        errorText = "the allow-list " + allowListPath + " can not be opened";
        return false;
    }
    found = true;

    // read one byte more than the maximum, so a larger file is noticed without reading all of it
    std::string text(FleetSettings::MAXIMUM_ALLOW_LIST_SIZE + 1, '\0');
    stream.read(&text.at(0), static_cast<std::streamsize>(text.size()));
    if (stream.bad()) {
        errorText = "the allow-list " + allowListPath + " can not be read";
        return false;
    }
    text.resize(static_cast<size_t>(stream.gcount()));
    if (text.size() > FleetSettings::MAXIMUM_ALLOW_LIST_SIZE) {
        errorText = "the allow-list " + allowListPath + " is larger than "
                    + std::to_string(FleetSettings::MAXIMUM_ALLOW_LIST_SIZE) + " bytes";
        return false;
    }

    // file read successfully
    allowListText = text;
    return true;
}

/*
 * Write the allow-list file through a temporary file and std::rename, so a reader sees the old or the new text.
 */
[[nodiscard]] bool writeAllowListFile(const std::string &allowListPath,
                                      const std::string &allowListText,
                                      std::string &errorText)
{
    // the new text goes to the temporary file
    const std::string temporaryPath = allowListPath + ".tmp";
    {
        std::ofstream stream(temporaryPath, std::ios::out | std::ios::binary | std::ios::trunc);
        stream.write(allowListText.data(), static_cast<std::streamsize>(allowListText.size()));
        stream.close();
        if (!stream.good()) {
            [[maybe_unused]] const int removeResult = std::remove(temporaryPath.c_str());
            errorText = "the temporary file " + temporaryPath + " can not be written";
            return false;
        }
    }

    // NOTE: the rename of Windows refuses an existing target, so the old file goes only when the rename failed
    if (std::rename(temporaryPath.c_str(), allowListPath.c_str()) != 0) {
        [[maybe_unused]] const int removeResult = std::remove(allowListPath.c_str());
        if (std::rename(temporaryPath.c_str(), allowListPath.c_str()) != 0) {
            errorText = "the allow-list " + allowListPath + " stays in " + temporaryPath;
            return false;
        }
    }

    // file written successfully
    return true;
}

/*
 * Get the text of the line feed that a text needs before a new line is appended.
 */
[[nodiscard]] std::string getAppendSeparator(const std::string &text)
{
    // a last line without its line feed gets one
    return text.empty() || text.back() == '\n' ? std::string() : std::string("\n");
}

} // namespace

std::string_view getZapDomain(const FleetDefinitions::ConsumerClassType consumerClassType)
{
    // dashboards and analytics read the public XPUB, the others have their own socket
    switch (consumerClassType) {
    case FleetDefinitions::ConsumerClassType::DASHBOARD:
    case FleetDefinitions::ConsumerClassType::ANALYTICS: {
        return FleetSettings::LIVE_ZAP_DOMAIN;
    }
    case FleetDefinitions::ConsumerClassType::ALERTER: {
        return FleetSettings::ALERTER_ZAP_DOMAIN;
    }
    case FleetDefinitions::ConsumerClassType::RECORDER: {
        return FleetSettings::RECORDER_ZAP_DOMAIN;
    }
    case FleetDefinitions::ConsumerClassType::UNKNOWN:
    default: {
        return {};
    }
    }
}

std::string getAllowListLine(const AllowListEntry &allowListEntry)
{
    // kind and name, the class of a consumer, the key and the prefixes
    std::string line = allowListEntry.kind + " " + allowListEntry.name;
    if (allowListEntry.kind == getConsumerKind()) {
        line += " "
                + getLowerCaseText(
                    FleetDefinitions::fromConsumerClassType(allowListEntry.consumerClassType));
    }
    line += " " + allowListEntry.publicKey;
    std::for_each(allowListEntry.prefixes.cbegin(),
                  allowListEntry.prefixes.cend(),
                  [&line](const std::string &prefix) {
                      // the empty prefix needs its token
                      line += " " + (prefix.empty() ? getEmptyPrefixToken() : prefix);
                  });
    return line;
}

std::string getEnrolmentRecordText(const std::string &deviceName,
                                   const std::string &publicKey,
                                   const std::string &proxyPublicKey,
                                   const std::string &proxyEndpoint,
                                   const std::chrono::milliseconds wallTime)
{
    // one line per field, the secret key stays in the key file
    return "device: " + deviceName + "\n" + "key name: " + FleetDefinitions::getKeyName(deviceName)
           + "\n" + "public key: " + publicKey + "\n" + "proxy public key: " + proxyPublicKey + "\n"
           + "proxy endpoint: " + proxyEndpoint + "\n"
           + "enrolled at: " + std::to_string(wallTime.count()) + " ms since 1970\n";
}

bool enrolDevice(const KeyStore::KeyStore &keyStore,
                 const std::string &allowListPath,
                 const std::string &deviceName,
                 std::string &publicKey,
                 std::string &errorText)
{
    // name must be a device name
    if (!FleetDefinitions::getDeviceNameValid(deviceName)) {
        errorText = "the device name " + deviceName + " is not like site1.dev0042";
        return false;
    }

    // allow-list must parse before a line is added, a missing file is an empty list
    bool found = false;
    std::string allowListText;
    if (!readAllowListFile(allowListPath, found, allowListText, errorText) && found) {
        return false;
    }
    FleetSecurity fleetSecurity(allowListPath);
    std::string parseErrorText;
    if (!fleetSecurity.parse(allowListText, parseErrorText)) {
        errorText = "the allow-list " + allowListPath + " does not parse: " + parseErrorText;
        return false;
    }

    // new key pair of the device
    CurveKeyPair::CurveKeyPair curveKeyPair;
    const CurveKeys::KeyStatusType generateStatus = CurveKeys::generate(curveKeyPair);
    if (generateStatus != CurveKeys::KeyStatusType::VALID) {
        errorText = "a key pair can not be generated: "
                    + std::string(CurveKeys::fromKeyStatusType(generateStatus));
        return false;
    }

    // the new line must keep the list valid, so the file never holds a list that the proxy refuses
    AllowListEntry allowListEntry;
    allowListEntry.kind = getDeviceKind();
    allowListEntry.name = deviceName;
    allowListEntry.publicKey = curveKeyPair.publicKey;
    const std::string newText = allowListText + getAppendSeparator(allowListText)
                                + getAllowListLine(allowListEntry) + "\n";
    if (newText.size() > FleetSettings::MAXIMUM_ALLOW_LIST_SIZE
        || !fleetSecurity.parse(newText, parseErrorText)) {
        errorText = "the allow-list " + allowListPath + " can not take the line of " + deviceName;
        return false;
    }

    // key files first, so a line never names a key whose secret was not written
    const CurveKeys::KeyStatusType saveStatus = keyStore.saveKeyPair(FleetDefinitions::getKeyName(
                                                                         deviceName),
                                                                     curveKeyPair);
    if (saveStatus != CurveKeys::KeyStatusType::VALID) {
        errorText = "the key files of " + deviceName + " can not be written: "
                    + std::string(CurveKeys::fromKeyStatusType(saveStatus));
        return false;
    }

    // then the line
    if (!writeAllowListFile(allowListPath, newText, errorText)) {
        return false;
    }

    // device enrolled successfully
    publicKey = curveKeyPair.publicKey;
    return true;
}

bool revokeDevice(const std::string &allowListPath,
                  const std::string &deviceName,
                  const std::string &publicKey,
                  size_t &removedCount,
                  std::string &errorText)
{
    // allow-list must be read whole
    bool found = false;
    std::string allowListText;
    if (!readAllowListFile(allowListPath, found, allowListText, errorText)) {
        return false;
    }

    // keep every line that is not of the device, or not of its key when a key is given, byte for byte
    std::string newText;
    size_t lineRemovedCount = 0;
    const std::vector<std::string> linesWithEnds = getLinesWithEnds(allowListText);
    std::for_each(linesWithEnds.cbegin(),
                  linesWithEnds.cend(),
                  [&deviceName, &publicKey, &newText, &lineRemovedCount](
                      const std::string &lineWithEnd) {
                      // a line of the device and of the key goes, its line end is not a word
                      const std::vector<std::string> lines = getLines(lineWithEnd);
                      std::string lineName;
                      std::string lineKey;
                      if (!lines.empty() && getLineNameAndKey(lines.front(), lineName, lineKey)
                          && lineName == deviceName
                          && (publicKey.empty() || lineKey == publicKey)) {
                          ++lineRemovedCount;
                          return;
                      }
                      newText += lineWithEnd;
                  });

    // file changes only when a line went
    if (lineRemovedCount > 0 && !writeAllowListFile(allowListPath, newText, errorText)) {
        return false;
    }

    // device revoked successfully
    removedCount = lineRemovedCount;
    return true;
}

bool setConsumerSecurity(const std::string &keyDirectory,
                         const std::string &keyName,
                         const FleetDefinitions::ConsumerClassType consumerClassType,
                         SocketOptions::SocketOptions &socketOptions,
                         std::string &errorText)
{
    // the key pair of the consumer and the public key of the proxy come from the directory
    const KeyStore::KeyStore keyStore(keyDirectory);
    CurveKeyPair::CurveKeyPair curveKeyPair;
    std::string proxyPublicKey;
    if (keyStore.loadKeyPair(keyName, curveKeyPair) != CurveKeys::KeyStatusType::VALID) {
        errorText = "the key pair " + keyName + " can not be read from " + keyDirectory;
        return false;
    }
    if (keyStore.loadPublicKey(std::string(FleetSettings::PROXY_KEY_NAME), proxyPublicKey)
        != CurveKeys::KeyStatusType::VALID) {
        errorText = "the public key " + std::string(FleetSettings::PROXY_KEY_NAME)
                    + " can not be read from " + keyDirectory;
        return false;
    }

    // the consumer is a CURVE client of the socket of its class
    socketOptions.mechanismType = Definitions::MechanismType::CURVE;
    socketOptions.curveServer = false;
    socketOptions.curvePublicKey = curveKeyPair.publicKey;
    socketOptions.curveSecretKey = curveKeyPair.secretKey;
    socketOptions.curveServerKey = proxyPublicKey;
    socketOptions.zapDomain = std::string(getZapDomain(consumerClassType));

    // security set successfully
    return true;
}

FleetSecurity::FleetSecurity(const std::string &allowListPath)
    : allowListPath(allowListPath)
    , allowListText()
    , readText()
    , accessPolicy()
    , allowListEntries()
    , topicAccessTable(nullptr)
{
    // start with the empty configuration: every domain exists and allows nobody
    std::string errorText;
    [[maybe_unused]] const bool parsed = this->parse(std::string(), errorText);
}

bool FleetSecurity::parse(const std::string &allowListText, std::string &errorText)
{
    // every domain exists, so a socket of a domain without keys denies instead of failing
    AccessPolicy::AccessPolicy newAccessPolicy;
    static constexpr std::array<std::string_view, 5> zapDomains
        = {FleetSettings::DEVICES_ZAP_DOMAIN,
           FleetSettings::LIVE_ZAP_DOMAIN,
           FleetSettings::ALERTER_ZAP_DOMAIN,
           FleetSettings::RECORDER_ZAP_DOMAIN,
           FleetSettings::ROLLOUT_ZAP_DOMAIN};
    std::for_each(zapDomains.cbegin(),
                  zapDomains.cend(),
                  [&newAccessPolicy](const std::string_view domain) {
                      // add the domain without keys
                      newAccessPolicy.addDomain(std::string(domain));
                  });

    // read every line, the first error refuses the whole text
    std::shared_ptr<TopicAccessTable::TopicAccessTable> newTopicAccessTable;
    newTopicAccessTable.reset(new TopicAccessTable::TopicAccessTable());
    std::vector<AllowListEntry> newEntries;
    std::map<std::string, std::string> keyNames;
    std::map<std::string, std::string> nameKinds;
    std::string lineErrorText;
    size_t lineNumber = 0;
    const std::vector<std::string> lines = getLines(allowListText);
    const std::vector<std::string>::const_iterator invalidLine = std::find_if(
        lines.cbegin(),
        lines.cend(),
        [&lineNumber, &newEntries, &keyNames, &nameKinds, &lineErrorText](const std::string &line) {
            // a line without an entry is skipped
            ++lineNumber;
            if (getLineWithoutEntry(line)) {
                return false;
            }

            // line must be an entry
            AllowListEntry allowListEntry;
            allowListEntry.lineNumber = lineNumber;
            if (!readEntry(getWords(line), allowListEntry, lineErrorText)) {
                return true;
            }

            // a key may be in one line only, so its User-Id is never in doubt
            const std::pair<std::map<std::string, std::string>::iterator, bool> keyName
                = keyNames.emplace(allowListEntry.publicKey, allowListEntry.name);
            if (!keyName.second) {
                lineErrorText = "the key of " + allowListEntry.name + " is the key of "
                                + keyName.first->second + " already";
                return true;
            }

            // a name keeps its kind and class over its lines, so a rotation can not change its rights
            const std::string nameKind = allowListEntry.kind + " "
                                         + std::string(FleetDefinitions::fromConsumerClassType(
                                             allowListEntry.consumerClassType));
            const std::pair<std::map<std::string, std::string>::iterator, bool> kindOfName
                = nameKinds.emplace(allowListEntry.name, nameKind);
            if (kindOfName.first->second != nameKind) {
                lineErrorText = "the name " + allowListEntry.name
                                + " has another kind or class above";
                return true;
            }

            // keep the entry
            newEntries.push_back(allowListEntry);
            return false;
        });
    if (invalidLine != lines.cend()) {
        errorText = "line " + std::to_string(lineNumber) + ": " + lineErrorText;
        return false;
    }

    // keys and prefixes of every entry
    std::for_each(
        newEntries.cbegin(),
        newEntries.cend(),
        [&newAccessPolicy, &newTopicAccessTable](const AllowListEntry &allowListEntry) {
            // a device publishes its own prefix, fetches the firmware and reads its rollout topic
            if (allowListEntry.kind == getDeviceKind()) {
                static constexpr std::array<std::string_view, 3> deviceDomains
                    = {FleetSettings::DEVICES_ZAP_DOMAIN,
                       FleetSettings::LIVE_ZAP_DOMAIN,
                       FleetSettings::ROLLOUT_ZAP_DOMAIN};
                std::for_each(deviceDomains.cbegin(),
                              deviceDomains.cend(),
                              [&newAccessPolicy, &allowListEntry](const std::string_view domain) {
                                  // allow the key under the device name
                                  newAccessPolicy.allowCurveKey(std::string(domain),
                                                                allowListEntry.name,
                                                                allowListEntry.publicKey);
                              });
                newTopicAccessTable->allowPublish(allowListEntry.name,
                                                  FleetDefinitions::getDevicePrefix(
                                                      allowListEntry.name));
                newTopicAccessTable->allowSubscribe(allowListEntry.name,
                                                    FleetDefinitions::getRolloutTopic(
                                                        FleetDefinitions::getSiteNameOfDeviceName(
                                                            allowListEntry.name)));
                return;
            }

            // a gateway publishes the prefixes of its line on the device socket
            if (allowListEntry.kind == getGatewayKind()) {
                newAccessPolicy.allowCurveKey(std::string(FleetSettings::DEVICES_ZAP_DOMAIN),
                                              allowListEntry.name,
                                              allowListEntry.publicKey);
                std::for_each(allowListEntry.prefixes.cbegin(),
                              allowListEntry.prefixes.cend(),
                              [&newTopicAccessTable, &allowListEntry](const std::string &prefix) {
                                  // allow the prefix
                                  newTopicAccessTable->allowPublish(allowListEntry.name, prefix);
                              });
                return;
            }

            // a consumer subscribes to the prefixes of its line on the socket of its class
            newAccessPolicy.allowCurveKey(std::string(
                                              getZapDomain(allowListEntry.consumerClassType)),
                                          allowListEntry.name,
                                          allowListEntry.publicKey);
            std::for_each(allowListEntry.prefixes.cbegin(),
                          allowListEntry.prefixes.cend(),
                          [&newTopicAccessTable, &allowListEntry](const std::string &prefix) {
                              // allow the prefix
                              newTopicAccessTable->allowSubscribe(allowListEntry.name, prefix);
                          });
        });

    // configuration parsed successfully
    this->allowListText = allowListText;
    this->readText = allowListText;
    this->accessPolicy = newAccessPolicy;
    this->allowListEntries = newEntries;
    this->topicAccessTable = newTopicAccessTable;
    errorText.clear();
    return true;
}

bool FleetSecurity::reload(bool &changed, std::string &errorText)
{
    // file must be read whole
    changed = false;
    bool found = false;
    std::string text;
    if (!readAllowListFile(this->allowListPath, found, text, errorText)) {
        return false;
    }

    // a text that was read before, taken or refused, changes nothing
    if (text == this->readText) {
        return true;
    }
    this->readText = text;

    // the new text must parse, or the last configuration stays
    std::string parseErrorText;
    if (!this->parse(text, parseErrorText)) {
        errorText = "the allow-list " + this->allowListPath + " keeps its last configuration, "
                    + parseErrorText;
        return false;
    }

    // configuration reloaded successfully
    changed = true;
    return true;
}

AccessPolicy::AccessPolicy FleetSecurity::getAccessPolicy() const
{
    // expose a copy of the policy
    return this->accessPolicy;
}

std::shared_ptr<const TopicAccessTable::TopicAccessTable> FleetSecurity::getTopicAccessTable() const
{
    // expose the table
    return this->topicAccessTable;
}

const std::vector<AllowListEntry> &FleetSecurity::getAllowListEntries() const
{
    // expose the entries
    return this->allowListEntries;
}

std::string FleetSecurity::getAllowListPath() const
{
    // expose the path
    return this->allowListPath;
}

} // namespace netcom::FleetSecurity
