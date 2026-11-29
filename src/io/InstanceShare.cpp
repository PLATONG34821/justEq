#include "InstanceShare.h"

#include <cstring>

namespace justeq
{
namespace
{
template <typename T>
T loadRelaxed (const T& v) { return std::atomic_ref<T> (const_cast<T&> (v)).load (std::memory_order_relaxed); }

template <typename T>
void storeRelaxed (T& v, T x) { std::atomic_ref<T> (v).store (x, std::memory_order_relaxed); }
} // namespace

juce::File InstanceShare::defaultFile()
{
    auto dir = juce::File::getSpecialLocation (juce::File::userApplicationDataDirectory);
#if JUCE_MAC
    dir = dir.getChildFile ("Application Support");
#endif
    return dir.getChildFile ("justEq").getChildFile ("instances.shm");
}

InstanceShare::InstanceShare (juce::File file)
{
    const auto needed = (juce::int64) (sizeof (Header) + sizeof (Slot) * (std::size_t) kSlots);
    if (! file.getParentDirectory().createDirectory())
        return;
    if (file.getSize() < needed)
    {
        // Only ever grow the file: another process may have it mapped.
        juce::FileOutputStream out (file);
        if (! out.openedOk())
            return;
        const auto missing = needed - out.getPosition();
        std::vector<char> zeros ((std::size_t) std::max<juce::int64> (0, missing), 0);
        out.write (zeros.data(), zeros.size());
        out.flush();
    }

    mapped = std::make_unique<juce::MemoryMappedFile> (file, juce::Range<juce::int64> (0, needed),
                                                       juce::MemoryMappedFile::readWrite, false);
    if (mapped->getData() == nullptr || mapped->getSize() < (std::size_t) needed)
    {
        mapped.reset();
        return;
    }

    auto* header = static_cast<Header*> (mapped->getData());
    if (loadRelaxed (header->magic) != kMagic)
    {
        storeRelaxed (header->version, 1u);
        storeRelaxed (header->magic, kMagic);
    }

    juce::Random rng;
    while (selfId == 0)
        selfId = (std::uint32_t) rng.nextInt64();
}

InstanceShare::~InstanceShare()
{
    const int s = selfSlot.load();
    if (mapped != nullptr && s >= 0)
    {
        auto expected = selfId;
        std::atomic_ref<std::uint32_t> (slots()[s].id).compare_exchange_strong (expected, 0u);
    }
}

InstanceShare::Slot* InstanceShare::slots() const
{
    return reinterpret_cast<Slot*> (static_cast<char*> (mapped->getData()) + sizeof (Header));
}

int InstanceShare::claimSlot (std::int64_t nowMs)
{
    for (int i = 0; i < kSlots; ++i)
    {
        auto& slot = slots()[i];
        auto owner = loadRelaxed (slot.id);
        const bool stale = owner == 0 || nowMs - loadRelaxed (slot.heartbeatMs) > kStaleMs;
        if (stale && std::atomic_ref<std::uint32_t> (slot.id).compare_exchange_strong (owner, selfId))
            return i;
    }
    return -1;
}

void InstanceShare::publish (const juce::String& name, const std::array<float, kBands>& bandDb, bool active)
{
    if (mapped == nullptr)
        return;
    const auto nowMs = (std::int64_t) juce::Time::currentTimeMillis();

    int s = selfSlot.load (std::memory_order_relaxed);
    if (s >= 0 && loadRelaxed (slots()[s].id) != selfId) // taken over after we stalled > 2 s
        s = -1;
    if (s < 0)
    {
        s = claimSlot (nowMs);
        selfSlot.store (s, std::memory_order_relaxed);
        if (s < 0)
            return;
    }

    auto& slot = slots()[s];
    std::atomic_ref<std::uint32_t> seq (slot.seq);
    const auto start = seq.load (std::memory_order_relaxed) | 1u;
    seq.store (start, std::memory_order_relaxed);
    std::atomic_thread_fence (std::memory_order_release);

    std::uint32_t words[kNameWords] {};
    const auto utf8 = name.toRawUTF8();
    std::memcpy (words, utf8, std::min<std::size_t> (std::strlen (utf8), sizeof (words) - 1));
    for (int w = 0; w < kNameWords; ++w) storeRelaxed (slot.nameWords[w], words[w]);
    for (int b = 0; b < kBands; ++b) storeRelaxed (slot.bandDb[b], bandDb[(std::size_t) b]);
    storeRelaxed (slot.active, active ? 1u : 0u);
    storeRelaxed (slot.heartbeatMs, nowMs);

    seq.store (start + 1u, std::memory_order_release);
}

bool InstanceShare::readSlot (int index, Peer& out, std::int64_t nowMs) const
{
    const auto& slot = slots()[index];
    std::atomic_ref<std::uint32_t> seq (const_cast<std::uint32_t&> (slot.seq));
    for (int attempt = 0; attempt < 4; ++attempt)
    {
        const auto before = seq.load (std::memory_order_acquire);
        if ((before & 1u) != 0u)
            continue;
        out.id = loadRelaxed (slot.id);
        const auto hb = loadRelaxed (slot.heartbeatMs);
        std::uint32_t words[kNameWords + 1] {};
        for (int w = 0; w < kNameWords; ++w) words[w] = loadRelaxed (slot.nameWords[w]);
        for (int b = 0; b < kBands; ++b) out.bandDb[(std::size_t) b] = loadRelaxed (slot.bandDb[b]);
        out.active = loadRelaxed (slot.active) != 0u;
        std::atomic_thread_fence (std::memory_order_acquire);
        if (seq.load (std::memory_order_relaxed) != before)
            continue;
        if (out.id == 0 || nowMs - hb > kStaleMs)
            return false;
        reinterpret_cast<char*> (words)[sizeof (std::uint32_t) * kNameWords - 1] = 0;
        out.name = juce::String::fromUTF8 (reinterpret_cast<const char*> (words));
        return true;
    }
    return false;
}

std::vector<InstanceShare::Peer> InstanceShare::peers() const
{
    std::vector<Peer> result;
    if (mapped == nullptr)
        return result;
    const auto nowMs = (std::int64_t) juce::Time::currentTimeMillis();
    const int self = selfSlot.load (std::memory_order_relaxed);
    for (int i = 0; i < kSlots; ++i)
    {
        Peer p;
        if (i != self && readSlot (i, p, nowMs) && p.id != selfId)
            result.push_back (std::move (p));
    }
    return result;
}

bool InstanceShare::findPeer (const juce::String& name, Peer& out) const
{
    for (auto& p : peers())
        if (p.name == name)
        {
            out = std::move (p);
            return true;
        }
    return false;
}
} // namespace justeq
