#pragma once

// The dev console's Packets tab: the game packets the intercepts see, decoded or as bytes. See docs/packet_log.md.

#include <array>
#include <bitset>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string>

#include "game/Console.h"

namespace d2bs::lod114d::console::packet_inspector {

inline constexpr uint32_t DEFAULT_HISTORY = 10000;

inline constexpr size_t FILTER_CAPACITY = 1024;

// An id list from a filter box: `S0x67` server->client only, `C0x6d` client->server only, a bare id both.
struct IdFilter {
    std::bitset<256> server;
    std::bitset<256> client;

    [[nodiscard]] bool Contains(uint8_t id, bool fromServer) const;
    [[nodiscard]] bool IsEmpty() const;
};

// Start / stop capturing (HookManager, unless -nopacketlog).
void Install();
void Remove();

// Every game packet the client receives (P3) or sends (P4), from the intercepts, before any callback sees it: on the
// game thread for a receive, the sending thread for a send. Returns at once while capture is off.
void Capture(std::span<const uint8_t> packet, bool isReceive);

class Panel final : public game::console::BackendPanel {
   public:
    Panel();

    [[nodiscard]] std::string Title() const override;
    void Draw() override;

   private:
    void DrawToolbar();
    void DrawFilters();

    bool showServer_ = false;
    bool showClient_ = false;
    bool showHex_ = false;
    bool hideHandled_ = false;
    bool logToConsole_ = false;
    uint32_t history_ = DEFAULT_HISTORY;

    std::array<char, FILTER_CAPACITY> excludeText_{};
    std::array<char, FILTER_CAPACITY> includeText_{};
    IdFilter excluded_;
    IdFilter included_;
};

}  // namespace d2bs::lod114d::console::packet_inspector
