#pragma once

#include "packets/ItemHeader.h"
#include "packets/Packet.h"

namespace d2bs::lod114d::packets {

// An item the player does not hold changes (D2GAME_SendPacket0x9C); `action` is D2MOO's D2C_SRV2CLT9C_9D_PARAMS.
class ItemActionPacket : public Packet {
   public:
    static constexpr uint8_t ID = 0x9C;
    static constexpr std::string_view NAME = "ItemAction";
    static constexpr uint32_t HEADER_SIZE = 8;

    uint8_t Id() const override { return ID; }
    std::string_view Name() const override { return NAME; }
    uint32_t Size() const override { return packetSize; }

    uint8_t action = 0;
    uint8_t packetSize = 0;
    uint8_t component = 0;
    uint32_t itemId = 0;
    ItemHeader item;

    void Deserialize(BinaryReader& reader) override {
        action = reader.ReadByte();
        packetSize = reader.ReadByte();
        component = reader.ReadByte();
        itemId = reader.ReadUInt32();
        item = ItemHeader::Parse(reader.ReadSpan(packetSize - std::min<uint32_t>(packetSize, HEADER_SIZE)));
    }

    std::string ToString() const override {
        return std::format("{}[{:#x}, {}](action={}, component={}, itemId={:#x}, {})", Name(), Id(), Size(), action,
                           component, itemId, item.ToString());
    }
};

}  // namespace d2bs::lod114d::packets