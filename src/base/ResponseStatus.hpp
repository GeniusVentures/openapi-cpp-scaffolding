/**
 * @file       ResponseStatus.hpp
 * @brief      HTTP wire-status resolution for routed plugin results
 * @date       2026-12-10
 * @author     GeniusVentures
 */

#ifndef GNUS_BASE_RESPONSESTATUS_HPP
#define GNUS_BASE_RESPONSESTATUS_HPP

#include <string>

namespace gnus::http
{

///
/// Detect the generator's error envelope shape: a JSON object whose
/// "error" member is an object with a string "code". Never throws.
/// @param  body  The routed handler result
/// @return true when body is an error envelope
///
bool IsErrorEnvelope(const std::string& body);

///
/// The wire shape a routed result produces.
///
struct WireResponse
{
    unsigned int status = 0; ///< HTTP status to send
    bool clearBody = false;  ///< true when the body must go out empty
    bool clearContentType = false; ///< true when Content-Type must go out
                                   ///< unset (a bodyless response carries
                                   ///< no content headers)
};

///
/// Resolve a routed result to its wire response. A handler's declared
/// success status applies only when the body is not an error envelope;
/// an envelope rides HTTP 200 with its body, and a final 204 clears
/// the body and its Content-Type.
/// @param  declaredStatus  The handler registration's declared status
/// @param  body            The routed handler result
/// @return The wire status and body disposition
///
WireResponse ResolveWireResponse(unsigned int declaredStatus,
                                 const std::string& body);

} // namespace gnus::http

#endif // GNUS_BASE_RESPONSESTATUS_HPP
