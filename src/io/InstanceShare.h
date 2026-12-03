#pragma once

#include <juce_core/juce_core.h>

#include <array>
#include <atomic>
#include <cstdint>
#include <memory>
#include <vector>

namespace justeq
{
/** Lets every justEq instance on this computer see every other one's live 1/3-octave spectrum, so Smart
    Unmask can carve against another track without routing a sidechain bus.

    A small memory-mapped file (`<support dir>/justEq/instances.shm`) holds 32 slots. Each instance owns one
    slot, writes it ~10 times a second from its analysis thread under a per-slot sequence lock, and keeps a
    heartbeat so slots of closed or crashed instances expire after 2 s. This works across processes and
    plug-in formats (juce::SharedResourcePointer only works inside one process), and the audio thread never
    touches it. Hosts whose sandbox gives each plug-in process its own folder simply see no other instances. */
class InstanceShare
{
public:
    static constexpr int kSlots = 32;
    static constexpr int kBands = 31;
    static constexpr int kNameWords = 12; // 48 UTF-8 bytes

    struct Peer
    {
        std::uint32_t id = 0;
        juce::String name;
        std::array<float, kBands> bandDb{}; // 1/3-octave band energy (dBFS), as justeq::analyzeSpectrum
        bool active = false;                // false while that track is silent
    };

    explicit InstanceShare (juce::File file = defaultFile());
    ~InstanceShare();

    static juce::File defaultFile();
    bool isAvailable() const { return mapped != nullptr; }

    /** Publish this instance's spectrum and heartbeat (call from one thread only, never the audio thread). */
    void publish (const juce::String& name, const std::array<float, kBands>& bandDb, bool active);

    /** Fresh peers other than this instance (any thread). */
    std::vector<Peer> peers() const;
    bool findPeer (const juce::String& name, Peer& out) const;

private:
    struct Slot
    {
        std::uint32_t seq; // odd while being written / claimed
        std::uint32_t id;  // owner (0 = free)
        std::int64_t heartbeatMs;
        std::uint32_t nameWords[kNameWords];
        std::uint32_t active;
        float bandDb[kBands];
    };
    struct Header
    {
        std::uint32_t magic;
        std::uint32_t version;
        std::uint32_t reserved[14];
    };
    static_assert (sizeof (Header) == 64);
    static_assert (sizeof (Slot) == 192);
    static_assert (std::atomic_ref<std::uint32_t>::is_always_lock_free);
    static_assert (std::atomic_ref<std::int64_t>::is_always_lock_free);
    static_assert (std::atomic_ref<float>::is_always_lock_free);
    static_assert (offsetof (Slot, heartbeatMs) % std::atomic_ref<std::int64_t>::required_alignment == 0);
    static_assert (offsetof (Slot, bandDb) % std::atomic_ref<float>::required_alignment == 0);

    static constexpr std::uint32_t kMagic = 0x6a455131; // "jEQ1"
    static constexpr std::uint32_t kVersion = 1u;
    static constexpr std::int64_t kStaleMs = 2000;

    Slot* slots() const;
    static bool isStale (std::int64_t nowMs, std::int64_t heartbeatMs);
    static void writeSlotPayload (Slot& slot, const juce::String& name, const std::array<float, kBands>& bandDb,
                                  bool active, std::int64_t nowMs);
    bool readSlot (int index, Peer& out, std::int64_t nowMs) const;
    int claimAndPublish (const juce::String& name, const std::array<float, kBands>& bandDb, bool active,
                         std::int64_t nowMs);

    std::unique_ptr<juce::MemoryMappedFile> mapped;
    std::uint32_t selfId = 0;
    std::atomic<int> selfSlot{ -1 };
};
} // namespace justeq
