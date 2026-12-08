#ifndef NETCOM_TEST_SUPPORT_H
#define NETCOM_TEST_SUPPORT_H

#include <functional>
#include <string>
#include <string_view>

namespace netcom::TestSupport {

/*
 * Wait until the condition holds, a check that fails is repeated after a pause of at least one millisecond.
 * Get false when the condition still fails at the test wait timeout of Settings.
 */
[[nodiscard]] bool waitFor(const std::function<bool()> &condition);

/*
 * Get an in-process endpoint that no other test of this process uses, named after the feature.
 */
[[nodiscard]] std::string getUniqueInprocEndpoint(std::string_view feature);

/*
 * Get the TCP endpoint of the loopback address with the wildcard port, so the system picks a free port on bind.
 */
[[nodiscard]] std::string getWildcardEndpoint();

} // namespace netcom::TestSupport

#endif // NETCOM_TEST_SUPPORT_H
