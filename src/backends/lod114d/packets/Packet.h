#pragma once

// Base of every 1.14d game packet the packet log decodes, and the readers the classes parse with. Field layouts come
// from D2MOO's D2PacketDef.h, which each fixed-size class checks its size against.

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstring>
#include <format>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <type_traits>

// ReSharper disable once CppUnusedIncludeDirective - the D2MOO layouts every packet header static_asserts against
#include <D2PacketDef.h>

#include "game/Types.h"

namespace d2bs::lod114d::packets {

struct Point16 {
    uint16_t x = 0;
    uint16_t y = 0;
};

struct Point32 {
    uint32_t x = 0;
    uint32_t y = 0;
};

// A read past the end of the packet.
class IoException : public std::runtime_error {
   public:
    IoException() : std::runtime_error("read past the end of the packet") {}
};

// Little-endian cursor over a packet's bytes.
class BinaryReader {
   public:
    explicit BinaryReader(std::span<const uint8_t> data) : data_(data) {}

    bool ReadBoolean() { return ReadByte() != 0; }
    uint8_t ReadByte() { return Read<uint8_t>(); }
    int16_t ReadInt16() { return Read<int16_t>(); }
    uint16_t ReadUInt16() { return Read<uint16_t>(); }
    int32_t ReadInt32() { return Read<int32_t>(); }
    uint32_t ReadUInt32() { return Read<uint32_t>(); }

    // NUL-terminated; a non-zero `size` is a fixed-width field the cursor moves past whole.
    std::string ReadString(uint32_t size = 0);

    // The next `count` bytes, as a view into the packet.
    std::span<const uint8_t> ReadSpan(size_t count);

    template <typename T>
    T Read() {
        static_assert(std::is_trivially_copyable_v<T>);
        T value;
        std::memcpy(&value, ReadSpan(sizeof(T)).data(), sizeof(T));
        return value;
    }

    template <typename T, size_t N>
    void ReadInto(std::array<T, N>& value) {
        std::memcpy(value.data(), ReadSpan(N * sizeof(T)).data(), N * sizeof(T));
    }

    [[nodiscard]] size_t Position() const { return position_; }

   private:
    std::span<const uint8_t> data_;
    size_t position_ = 0;
};

// Bit cursor, least significant bit first within each byte, as the game's bit buffers write.
class BitReader {
   public:
    explicit BitReader(std::span<const uint8_t> data) : data_(data) {}

    // Up to 32 bits.
    uint32_t ReadBits(uint32_t count);

   private:
    std::span<const uint8_t> data_;
    size_t position_ = 0;
};

// "01 02 ...".
std::string ToHexString(std::span<const uint8_t> bytes);

class Packet {
   public:
    Packet() = default;
    Packet(const Packet&) = default;
    Packet(Packet&&) = default;
    Packet& operator=(const Packet&) = default;
    Packet& operator=(Packet&&) = default;
    virtual ~Packet() = default;

    [[nodiscard]] virtual uint8_t Id() const = 0;
    [[nodiscard]] virtual std::string_view Name() const = 0;

    // Wire size including the id byte; for a variable-size packet, known once deserialized.
    [[nodiscard]] virtual uint32_t Size() const = 0;

    // Reads the fields after the id byte.
    virtual void Deserialize(BinaryReader& reader) = 0;

    [[nodiscard]] virtual std::string ToString() const = 0;

    // Parses `bytes` from the id byte. False when the packet is short, or its parse did not consume exactly Size().
    bool FromBytes(std::span<const uint8_t> bytes);
};

}  // namespace d2bs::lod114d::packets
