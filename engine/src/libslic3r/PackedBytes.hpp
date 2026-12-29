#ifndef slic3r_PackedBytes_hpp_
#define slic3r_PackedBytes_hpp_

#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <new>

namespace Slic3r {

struct FreePackedBytes
{
    void operator()(uint8_t *bytes) const { std::free(bytes); }
};
using PackedBytes = std::unique_ptr<uint8_t[], FreePackedBytes>;

inline PackedBytes pack_bytes(const uint8_t *data, size_t size)
{
    PackedBytes bytes(static_cast<uint8_t *>(std::malloc(size > 0 ? size : 1)));
    if (!bytes)
        throw std::bad_alloc();
    std::memcpy(bytes.get(), data, size);
    return bytes;
}

}

#endif
