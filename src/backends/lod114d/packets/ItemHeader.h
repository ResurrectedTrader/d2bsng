#pragma once

// The head of the item bitstream in 0x9C / 0x9D, as ITEMS_SerializeItem (Game.exe 0x6312B0) writes it: flags, format,
// mode, where the item is, then its code. The stats after it are not decoded.

#include <cstdint>
#include <span>
#include <string>

#include "game/Types.h"
#include "packets/Packet.h"

namespace d2bs::lod114d::packets {

struct ItemHeader {
    game::ItemFlag flags = {};
    uint32_t format = 0;
    game::ItemMode mode = {};
    // On the ground (or dropping): the map position. Otherwise the body location, grid cell and page + 1.
    Point16 position = {};
    game::BodyLocation bodyLocation = {};
    uint8_t page = 0;
    // Empty for an ear.
    std::string code;

    // Throws IoException on a stream shorter than the header.
    static ItemHeader Parse(std::span<const uint8_t> bitstream);

    [[nodiscard]] std::string ToString() const;
};

}  // namespace d2bs::lod114d::packets
