#ifndef NETCOM_CURVE_KEY_PAIR_H
#define NETCOM_CURVE_KEY_PAIR_H

#include <string>

namespace netcom::CurveKeyPair {

/*
 * CURVE key pair as Z85 text of 40 characters each.
 */
struct CurveKeyPair
{
    std::string publicKey; // public key that peers pin
    std::string secretKey; // secret key, never logged
};

} // namespace netcom::CurveKeyPair

#endif // NETCOM_CURVE_KEY_PAIR_H
