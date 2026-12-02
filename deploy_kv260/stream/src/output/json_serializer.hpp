#pragma once

// -----------------------------------------------------------------------------
// FrameResult -> JSON (internal helper, not a public header).
//
// The returned string is a single compact JSON object with no trailing newline;
// the NDJSON sink appends the line terminator. Masks are intentionally not
// serialised here because they are binary; the ZMQ sink sends them separately
// as PNG parts.
// -----------------------------------------------------------------------------

#include <string>

#include "kv260/stream/core.hpp"

namespace kv260::stream {

std::string to_json(const FrameResult& result);

}  // namespace kv260::stream
