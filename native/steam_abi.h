#pragma once
#include <cstddef>
#include <cstdint>

namespace ac8 {
// Opaque SteamNetworkingIdentity storage. Use Steam's exported accessors only.
// SDK v1.57 / ISteamNetworkingMessages v002: 136-byte identity, message prefix below.
struct alignas(8) Identity { uint8_t bytes[136]{}; };
struct MessagePrefix {
    void* data;
    int32_t size;
    uint32_t connection;
    Identity peer;
};
static_assert(sizeof(Identity)==136 && offsetof(MessagePrefix,peer)==16);
}
