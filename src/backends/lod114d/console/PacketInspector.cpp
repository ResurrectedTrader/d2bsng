#include "console/PacketInspector.h"

#include <imgui.h>
#include <spdlog/spdlog.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cctype>
#include <charconv>
#include <cstdint>
#include <deque>
#include <format>
#include <memory>
#include <mutex>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "packets/Packet.h"
#include "packets/Registry.h"
#include "utils/Strings.h"
#include "utils/utils.h"

namespace d2bs::lod114d::console::packet_inspector {

namespace {

spdlog::logger& Log() {
    static const auto LOGGER = utils::GetLogger("packets.inspector");
    return *LOGGER;
}

// One captured packet. It is decoded the first time something asks for its text; the caches are guarded by the
// packet log's mutex, like the entry.
struct Entry {
    bool fromServer = false;
    uint8_t id = 0;
    std::vector<uint8_t> bytes;

    mutable std::optional<bool> handled;
    mutable std::optional<std::string> description;
};

// The panel's controls, pushed into the packet log every frame the panel draws.
struct Settings {
    bool showServer = false;
    bool showClient = false;
    bool showHex = false;
    bool hideHandled = false;
    bool logToConsole = false;
    uint32_t history = DEFAULT_HISTORY;
    IdFilter excluded;
    IdFilter included;
};

IdFilter ParseIdFilter(std::string_view text) {
    IdFilter filter;
    for (const auto& token : utils::Split(text, " ,")) {
        std::string_view view = token;
        const char direction =
            view.empty() ? '\0' : static_cast<char>(std::toupper(static_cast<unsigned char>(view[0])));
        if (direction == 'S' || direction == 'C') {
            view.remove_prefix(1);
        }
        if (view.starts_with("0x") || view.starts_with("0X")) {
            view.remove_prefix(2);
        }
        uint32_t value = 0;
        const auto result = std::from_chars(view.data(), view.data() + view.size(), value, 16);
        if (result.ec != std::errc{} || result.ptr != view.data() + view.size() || value > UINT8_MAX) {
            continue;
        }
        const auto id = static_cast<uint8_t>(value);
        if (direction != 'C') {
            filter.server.set(id);
        }
        if (direction != 'S') {
            filter.client.set(id);
        }
    }
    return filter;
}
// Null when no class maps the id or the bytes do not decode.
std::unique_ptr<packets::Packet> Decode(const Entry& entry) {
    auto packet = entry.fromServer ? packets::PacketRegistry::MakeServerPacket(entry.id)
                                   : packets::PacketRegistry::MakeClientPacket(entry.id);
    if (!packet || !packet->FromBytes(entry.bytes)) {
        return nullptr;
    }
    return packet;
}

bool IsHandled(const Entry& entry) {
    if (!entry.handled.has_value()) {
        entry.handled = Decode(entry) != nullptr;
    }
    return *entry.handled;
}

std::string_view DirectionTag(const Entry& entry) {
    return entry.fromServer ? "[S->C]" : "[C->S]";
}

std::string HexBody(const Entry& entry) {
    return std::format("[{:#04x}, {:3}] {}", entry.id, entry.bytes.size(), packets::ToHexString(entry.bytes));
}

std::string HexLine(const Entry& entry) {
    return std::format("{} {}", DirectionTag(entry), HexBody(entry));
}

std::string Render(const Entry& entry) {
    const auto parsed = Decode(entry);
    entry.handled = parsed != nullptr;
    return std::format("{} {}", DirectionTag(entry), parsed != nullptr ? parsed->ToString() : HexBody(entry));
}

const std::string& Describe(const Entry& entry) {
    if (!entry.description.has_value()) {
        entry.description = Render(entry);
    }
    return *entry.description;
}

bool IsRelevant(const Settings& settings, const Entry& entry) {
    if (entry.fromServer ? !settings.showServer : !settings.showClient) {
        return false;
    }
    if (settings.excluded.Contains(entry.id, entry.fromServer)) {
        return false;
    }
    if (!settings.included.IsEmpty() && !settings.included.Contains(entry.id, entry.fromServer)) {
        return false;
    }
    return !settings.hideHandled || !IsHandled(entry);
}

// The capture buffer: written by the intercepts on the thread handling each packet, read by the panel on the console's
// render thread.
class PacketLog {
   public:
    // Holds the packet log's lock while the panel draws from the deque.
    class View {
       public:
        explicit View(PacketLog& log) : log_(log), guard_(log.mutex_) {}

        View(const View&) = delete;
        View& operator=(const View&) = delete;
        View(View&&) = delete;
        View& operator=(View&&) = delete;
        ~View() = default;

        [[nodiscard]] const std::deque<Entry>& Entries() const { return log_.entries_; }
        void Clear() { log_.entries_.clear(); }

       private:
        PacketLog& log_;
        std::lock_guard<std::mutex> guard_;
    };

    void Apply(const Settings& settings) {
        const std::lock_guard guard(mutex_);
        settings_ = settings;
        Trim();
    }

    void OnPacket(std::span<const uint8_t> packet, bool fromServer) {
        const std::lock_guard guard(mutex_);

        entries_.push_back(Entry{
            .fromServer = fromServer,
            .id = packet[0],
            .bytes = std::vector(packet.begin(), packet.end()),
        });
        const Entry& entry = entries_.back();
        if (settings_.logToConsole && IsRelevant(settings_, entry)) {
            Log().info("[inspector] {}", settings_.showHex ? HexLine(entry) : Describe(entry));
        }
        Trim();
    }

   private:
    // Callers hold mutex_.
    void Trim() {
        while (entries_.size() > settings_.history) {
            entries_.pop_front();
        }
    }

    std::mutex mutex_;
    std::deque<Entry> entries_;
    Settings settings_;
};

PacketLog& Packets() {
    static PacketLog packets;
    return packets;
}

// NOLINTNEXTLINE(cppcoreguidelines-avoid-non-const-global-variables) - set by Install / Remove, read per packet
std::atomic<bool> isEnabled{false};

}  // namespace

bool IdFilter::Contains(uint8_t id, bool fromServer) const {
    return (fromServer ? server : client).test(id);
}

bool IdFilter::IsEmpty() const {
    return server.none() && client.none();
}

void Install() {
    isEnabled.store(true, std::memory_order_release);
}

void Remove() {
    isEnabled.store(false, std::memory_order_release);
}

void Capture(std::span<const uint8_t> packet, bool isReceive) {
    if (packet.empty() || !isEnabled.load(std::memory_order_acquire)) {
        return;
    }
    Packets().OnPacket(packet, isReceive);
}

Panel::Panel() {
    // The most frequent packets of a 1.14d game that say little: server keepalives, monster movement and modes, vitals,
    // walk verify and pong; client run, walk and ping.
    constexpr std::string_view DEFAULT_EXCLUDE =
        "S0x00 S0x0c S0x18 S0x67 S0x68 S0x69 S0x6c S0x6d S0x8f S0x95 S0x96 C0x01 C0x03 C0x6d";
    std::ranges::copy(DEFAULT_EXCLUDE, excludeText_.begin());
    excluded_ = ParseIdFilter(DEFAULT_EXCLUDE);
}

std::string Panel::Title() const {
    return "Packets";
}

void Panel::DrawToolbar() {
    ImGui::Checkbox("Server##inspectorServer", &showServer_);
    ImGui::SameLine();
    ImGui::Checkbox("Client##inspectorClient", &showClient_);
    ImGui::SameLine();
    ImGui::Checkbox("Hex##inspectorHex", &showHex_);
    ImGui::SameLine();
    ImGui::Checkbox("Hide handled##inspectorHideHandled", &hideHandled_);
    ImGui::SameLine();
    ImGui::Checkbox("Log to console##inspectorLog", &logToConsole_);

    ImGui::SameLine();
    ImGui::SetNextItemWidth(100.0F);
    auto history = static_cast<int32_t>(history_);
    if (ImGui::InputInt("History##inspectorHistory", &history)) {
        history_ = static_cast<uint32_t>(std::max(1, history));
    }
}

void Panel::DrawFilters() {
    constexpr const char* FILTER_HELP = "Hex ids separated by spaces or commas: 0x67 matches both directions,\n"
                                        "S0x67 only server->client, C0x6d only client->server.";
    const float half = ImGui::GetContentRegionAvail().x / 2.0F;

    ImGui::SetNextItemWidth(half);
    if (ImGui::InputText("##inspectorExclude", excludeText_.data(), excludeText_.size())) {
        excluded_ = ParseIdFilter(excludeText_.data());
    }
    ImGui::SetItemTooltip("Packet ids to hide. %s", FILTER_HELP);

    ImGui::SameLine();
    ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x);
    if (ImGui::InputText("##inspectorInclude", includeText_.data(), includeText_.size())) {
        included_ = ParseIdFilter(includeText_.data());
    }
    ImGui::SetItemTooltip("Packet ids to show only (empty: all). %s", FILTER_HELP);
}

void Panel::Draw() {
    DrawToolbar();

    const Settings settings{
        .showServer = showServer_,
        .showClient = showClient_,
        .showHex = showHex_,
        .hideHandled = hideHandled_,
        .logToConsole = logToConsole_,
        .history = history_,
        .excluded = excluded_,
        .included = included_,
    };
    Packets().Apply(settings);

    PacketLog::View view{Packets()};

    std::vector<const Entry*> visible;
    if (showServer_ || showClient_) {
        visible.reserve(view.Entries().size());
        for (const auto& entry : view.Entries()) {
            if (IsRelevant(settings, entry)) {
                visible.push_back(&entry);
            }
        }
    }

    ImGui::SameLine();
    if (ImGui::Button("Copy##inspectorCopy")) {
        std::string text;
        for (const auto* entry : visible) {
            text += showHex_ ? HexLine(*entry) : Describe(*entry);
            text += '\n';
        }
        ImGui::SetClipboardText(text.c_str());
    }
    ImGui::SameLine();
    if (ImGui::Button("Clear##inspectorClear")) {
        view.Clear();
        visible.clear();
    }

    DrawFilters();
    ImGui::Separator();

    constexpr ImGuiWindowFlags SCROLL_FLAGS = ImGuiWindowFlags_HorizontalScrollbar |
                                              ImGuiWindowFlags_AlwaysVerticalScrollbar |
                                              ImGuiWindowFlags_AlwaysHorizontalScrollbar;
    if (!ImGui::BeginChild("##inspectorScroll", ImVec2(0.0F, 0.0F), false, SCROLL_FLAGS)) {
        ImGui::EndChild();
        return;
    }

    const float scrollMax = ImGui::GetScrollMaxY();
    const bool atBottom = scrollMax <= 1.0F || ImGui::GetScrollY() >= scrollMax - ImGui::GetTextLineHeightWithSpacing();

    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(0.0F, 0.0F));
    ImGuiListClipper clipper;
    clipper.Begin(static_cast<int>(visible.size()));
    while (clipper.Step()) {
        for (int row = clipper.DisplayStart; row < clipper.DisplayEnd; row++) {
            const auto* entry = visible[static_cast<size_t>(row)];
            ImGui::TextUnformatted(showHex_ ? HexLine(*entry).c_str() : Describe(*entry).c_str());
        }
    }
    clipper.End();
    ImGui::PopStyleVar();

    if (atBottom) {
        ImGui::SetScrollHereY(1.0F);
    }

    ImGui::EndChild();
}

}  // namespace d2bs::lod114d::console::packet_inspector
