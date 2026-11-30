#include "packets/ItemHeader.h"

#include <cstdint>
#include <format>
#include <span>
#include <string>

#include "game/Types.h"
#include "packets/Packet.h"

namespace d2bs::lod114d::packets {

namespace {

bool IsOnGround(game::ItemMode mode) {
    return mode == game::ItemMode::OnGround || mode == game::ItemMode::Dropping;
}

}  // namespace

ItemHeader ItemHeader::Parse(std::span<const uint8_t> bitstream) {
    BitReader bits{bitstream};
    ItemHeader header;
    header.flags = static_cast<game::ItemFlag>(bits.ReadBits(32));
    header.format = bits.ReadBits(10);
    header.mode = static_cast<game::ItemMode>(bits.ReadBits(3));
    if (IsOnGround(header.mode)) {
        header.position.x = static_cast<uint16_t>(bits.ReadBits(16));
        header.position.y = static_cast<uint16_t>(bits.ReadBits(16));
    } else {
        header.bodyLocation = static_cast<game::BodyLocation>(bits.ReadBits(4));
        header.position.x = static_cast<uint16_t>(bits.ReadBits(4));
        header.position.y = static_cast<uint16_t>(bits.ReadBits(4));
        header.page = static_cast<uint8_t>(bits.ReadBits(3));
    }
    if (HasFlag(header.flags, game::ItemFlag::IsEar)) {
        return header;
    }
    const uint32_t code = bits.ReadBits(32);
    for (uint32_t shift = 0; shift < 32; shift += 8) {
        const auto c = static_cast<char>((code >> shift) & 0xFFU);
        if (c != ' ' && c != '\0') {
            header.code.push_back(c);
        }
    }
    return header;
}

std::string ItemHeader::ToString() const {
    if (IsOnGround(mode)) {
        return std::format("flags={}, format={}, mode={}, position=({}, {}), code={}", flags, format, mode, position.x,
                           position.y, code);
    }
    return std::format("flags={}, format={}, mode={}, bodyLocation={}, grid=({}, {}), page={}, code={}", flags, format,
                       mode, bodyLocation, position.x, position.y, page, code);
}

}  // namespace d2bs::lod114d::packets
