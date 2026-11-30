#pragma once

#include "packets/Packet.h"

namespace d2bs::lod114d::packets {

// A game event notice - a player joined, left or was slain (D2GAME_PACKETS_SendPacket0x5A); `type` is D2MOO's
// D2C_SRV2CLT5A_TYPES. Types from 0x13 lay the bytes after `type` out differently.
class EventMessagePacket : public Packet {
   public:
    static constexpr uint8_t ID = 0x5A;
    static constexpr std::string_view NAME = "EventMessage";
    static constexpr uint32_t SIZE = 40;

    uint8_t Id() const override { return ID; }
    std::string_view Name() const override { return NAME; }
    uint32_t Size() const override { return SIZE; }

    uint8_t type = 0;
    uint8_t color = 0;
    uint32_t param = 0;
    uint8_t param2 = 0;
    std::string name1;
    std::string name2;

    void Deserialize(BinaryReader& reader) override {
        type = reader.ReadByte();
        color = reader.ReadByte();
        param = reader.ReadUInt32();
        param2 = reader.ReadByte();
        name1 = reader.ReadString(16);
        name2 = reader.ReadString(16);
    }

    std::string ToString() const override {
        return std::format("{}[{:#x}, {}](type={:#x}, color={}, param={:#x}, param2={}, name1={}, name2={})", Name(),
                           Id(), Size(), type, color, param, param2, name1, name2);
    }
};

static_assert(sizeof(D2GSPacketSrv5A) == EventMessagePacket::SIZE);

}  // namespace d2bs::lod114d::packets