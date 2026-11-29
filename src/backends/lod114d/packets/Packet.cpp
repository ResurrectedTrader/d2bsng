#include "packets/Packet.h"

#include <algorithm>
#include <cstdint>
#include <format>
#include <iterator>
#include <span>
#include <string>

namespace d2bs::lod114d::packets {

std::span<const uint8_t> BinaryReader::ReadSpan(size_t count) {
    if (count > data_.size() - position_) {
        throw IoException();
    }
    const auto bytes = data_.subspan(position_, count);
    position_ += count;
    return bytes;
}

std::string BinaryReader::ReadString(uint32_t size) {
    if (size != 0) {
        const auto field = ReadSpan(size);
        return {field.begin(), std::ranges::find(field, uint8_t{0})};
    }
    std::string text;
    for (uint8_t c = ReadByte(); c != 0; c = ReadByte()) {
        text.push_back(static_cast<char>(c));
    }
    return text;
}

uint32_t BitReader::ReadBits(uint32_t count) {
    if (count > 32 || position_ + count > data_.size() * 8) {
        throw IoException();
    }
    uint32_t value = 0;
    for (uint32_t i = 0; i < count; ++i, ++position_) {
        value |= static_cast<uint32_t>((data_[position_ / 8] >> (position_ % 8)) & 1U) << i;
    }
    return value;
}

std::string ToHexString(std::span<const uint8_t> bytes) {
    std::string text;
    for (const uint8_t byte : bytes) {
        std::format_to(std::back_inserter(text), "{}{:02x}", text.empty() ? "" : " ", byte);
    }
    return text;
}

bool Packet::FromBytes(std::span<const uint8_t> bytes) {
    if (bytes.empty() || bytes[0] != Id()) {
        return false;
    }
    try {
        BinaryReader reader{bytes.subspan(1)};
        Deserialize(reader);
        return reader.Position() + 1 == Size() && bytes.size() == Size();
    } catch (const IoException&) {
        return false;
    }
}

}  // namespace d2bs::lod114d::packets
