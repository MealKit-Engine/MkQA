#pragma once

#include <cstddef>
#include <cstdint>

namespace mkqa {

// Unpacks raw deflate data (a zip entry of method 8) of a known size. False when the data is broken or gives another size
bool inflate(const uint8_t* data, size_t bytes, uint8_t* out, size_t outBytes);

} // namespace mkqa
