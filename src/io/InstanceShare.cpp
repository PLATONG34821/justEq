#include "InstanceShare.h"

#include "SupportPaths.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <thread>

#if defined(_WIN32)
    #ifndef NOMINMAX
        #define NOMINMAX
    #endif
    #define WIN32_LEAN_AND_MEAN
    #include <windows.h>
#else
    #include <fcntl.h>
    #include <sys/file.h>
    #include <sys/stat.h>
    #include <unistd.h>
#endif

namespace justeq
{
namespace
{
template <typename T>
T loadRelaxed (const T& v)
{
    return std::atomic_ref<T> (const_cast<T&> (v)).load (std::memory_order_relaxed);
}

template <typename T>
void storeRelaxed (T& v, T x)
{
    std::atomic_ref<T> (v).store (x, std::memory_order_relaxed);
}

std::size_t utf8TruncatedLen (const char* s, std::size_t maxBytes)
{
    if (s == nullptr || maxBytes == 0) return 0;
    const std::size_t raw = std::strlen (s);
    if (raw <= maxBytes) return raw;
    std::size_t len = maxBytes;
    while (len > 0 && (static_cast<unsigned char> (s[len]) & 0xC0u) == 0x80u)
        --len;
    return len;
}

juce::String sanitizeUtf8 (const char* raw, std::size_t maxBytes)
{
    std::string out;
    out.reserve (maxBytes);
    for (std::size_t i = 0; i < maxBytes && raw[i] != '\0';)
    {
        const unsigned char b0 = static_cast<unsigned char> (raw[i]);
        if (b0 < 0x80u)
        {
            out.push_back (static_cast<char> (b0));
            ++i;
            continue;
        }
        std::size_t seqLen = 0;
        if ((b0 & 0xE0u) == 0xC0u && b0 >= 0xC2u)
            seqLen = 2;
        else if ((b0 & 0xF0u) == 0xE0u)
            seqLen = 3;
        else if ((b0 & 0xF8u) == 0xF0u && b0 <= 0xF4u)
            seqLen = 4;

        bool valid = seqLen >= 2 && (i + seqLen) <= maxBytes;
        for (std::size_t k = 1; valid && k < seqLen; ++k)
            if ((static_cast<unsigned char> (raw[i + k]) & 0xC0u) != 0x80u) valid = false;

        if (valid && seqLen == 3)
        {
            const unsigned char b1 = static_cast<unsigned char> (raw[i + 1]);
            if ((b0 == 0xE0u && b1 < 0xA0u) || (b0 == 0xEDu && b1 >= 0xA0u)) valid = false;
        }
        else if (valid && seqLen == 4)
        {
            const unsigned char b1 = static_cast<unsigned char> (raw[i + 1]);
            if ((b0 == 0xF0u && b1 < 0x90u) || (b0 == 0xF4u && b1 > 0x8Fu)) valid = false;
        }

        if (valid)
        {
            out.append (raw + i, seqLen);
            i += seqLen;
        }
        else
        {
            out.push_back ('?');
            ++i;
        }
    }
    return juce::String::fromUTF8 (out.data(), (int) out.size());
}
} // namespace

void InstanceShare::writeSlotPayload (Slot& slot, const juce::String& name,
                                      const std::array<float, kBands>& bandDb, bool active, std::int64_t nowMs)
{
    std::uint32_t words[kNameWords]{};
    const auto utf8 = name.toRawUTF8();
    const auto copyBytes = utf8TruncatedLen (utf8, sizeof (words) - 1);
    if (copyBytes > 0) std::memcpy (words, utf8, copyBytes);
    for (int w = 0; w < kNameWords; ++w)
        storeRelaxed (slot.nameWords[w], words[w]);
    for (int b = 0; b < kBands; ++b)
    {
        const float v = bandDb[(std::size_t) b];
        storeRelaxed (slot.bandDb[b], std::isfinite (v) ? std::clamp (v, -120.0f, 24.0f) : -120.0f);
    }
    storeRelaxed (slot.active, active ? 1u : 0u);
    storeRelaxed (slot.heartbeatMs, nowMs);
}

juce::File InstanceShare::defaultFile() { return paths::supportRoot().getChildFile ("instances.shm"); }

InstanceShare::InstanceShare (juce::File file)
{
    const auto needed = (juce::int64) (sizeof (Header) + sizeof (Slot) * (std::size_t) kSlots);
    if (!file.getParentDirectory().createDirectory()) return;

#if defined(_WIN32)
    std::uint64_t pathHash = 14695981039346656037ull;
    const auto utf8Path = file.getFullPathName().toStdString();
    for (unsigned char ch : utf8Path)
    {
        pathHash ^= ch;
        pathHash *= 1099511628211ull;
    }
    const auto mutexName = juce::String::formatted ("Local\\justEqInstanceShareInit_%016llx",
                                                    (unsigned long long) pathHash);
    HANDLE initMutex = ::CreateMutexW (nullptr, FALSE, mutexName.toWideCharPointer());
    if (initMutex == nullptr) return;
    struct MutexGuard
    {
        HANDLE h;
        bool locked = false;
        ~MutexGuard()
        {
            if (locked) ::ReleaseMutex (h);
            ::CloseHandle (h);
        }
    } mGuard{ initMutex };
    const DWORD wait = ::WaitForSingleObject (initMutex, 2000);
    if (wait != WAIT_OBJECT_0 && wait != WAIT_ABANDONED) return;
    mGuard.locked = true;

    HANDLE fh = ::CreateFileW (file.getFullPathName().toWideCharPointer(), GENERIC_READ | GENERIC_WRITE,
                               FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_ALWAYS,
                               FILE_ATTRIBUTE_NORMAL, nullptr);
    if (fh == INVALID_HANDLE_VALUE) return;
    LARGE_INTEGER sz{};
    const bool sizeOk = ::GetFileSizeEx (fh, &sz) != 0;
    bool extendOk = sizeOk;
    if (sizeOk && sz.QuadPart < needed)
    {
        LARGE_INTEGER target{};
        target.QuadPart = needed;
        extendOk = ::SetFilePointerEx (fh, target, nullptr, FILE_BEGIN) != 0 && ::SetEndOfFile (fh) != 0;
    }
    ::CloseHandle (fh);
    if (!extendOk) return;
#else
    if (file.isSymbolicLink()) return;
    const int fd = ::open (file.getFullPathName().toRawUTF8(), O_RDWR | O_CREAT | O_NOFOLLOW, 0600);
    if (fd < 0) return;
    struct FdGuard
    {
        int d;
        bool locked = false;
        ~FdGuard()
        {
            if (locked) ::flock (d, LOCK_UN);
            ::close (d);
        }
    } fdGuard{ fd };
    if (::flock (fd, LOCK_EX) != 0) return;
    fdGuard.locked = true;
    struct stat st{};
    if (::fstat (fd, &st) != 0 || !S_ISREG (st.st_mode) || st.st_uid != ::geteuid()) return;
    if (st.st_size < (off_t) needed && ::ftruncate (fd, (off_t) needed) != 0) return;
#endif

    mapped = std::make_unique<juce::MemoryMappedFile> (file, juce::Range<juce::int64> (0, needed),
                                                       juce::MemoryMappedFile::readWrite, false);
    if (mapped->getData() == nullptr || mapped->getSize() < (std::size_t) needed)
    {
        mapped.reset();
        return;
    }

    auto* header = static_cast<Header*> (mapped->getData());
    const auto magic = std::atomic_ref<std::uint32_t> (header->magic).load (std::memory_order_acquire);
    if (magic == 0u)
    {
        std::memset (mapped->getData(), 0, (std::size_t) needed);
        storeRelaxed (header->version, kVersion);
        std::atomic_ref<std::uint32_t> (header->magic).store (kMagic, std::memory_order_release);
    }
    else if (magic != kMagic || loadRelaxed (header->version) != kVersion)
    {
        mapped.reset();
        return;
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
        auto& slot = slots()[s];
        std::atomic_ref<std::uint32_t> seq (slot.seq);
        auto seqVal = seq.load (std::memory_order_acquire);
        if ((seqVal & 1u) == 0u && seq.compare_exchange_strong (seqVal, seqVal + 1u))
        {
            auto expected = selfId;
            if (std::atomic_ref<std::uint32_t> (slot.id).compare_exchange_strong (expected, 0u))
                storeRelaxed (slot.heartbeatMs, (std::int64_t) 0);
            seq.store (seqVal + 2u, std::memory_order_release);
        }
    }
}

InstanceShare::Slot* InstanceShare::slots() const
{
    return reinterpret_cast<Slot*> (static_cast<char*> (mapped->getData()) + sizeof (Header));
}

bool InstanceShare::isStale (std::int64_t nowMs, std::int64_t heartbeatMs)
{
    return heartbeatMs <= 0 || heartbeatMs > nowMs + 5000 || (nowMs - heartbeatMs) > kStaleMs;
}

int InstanceShare::claimAndPublish (const juce::String& name, const std::array<float, kBands>& bandDb, bool active,
                                    std::int64_t nowMs)
{
    for (int i = 0; i < kSlots; ++i)
    {
        auto& slot = slots()[i];
        std::atomic_ref<std::uint32_t> seq (slot.seq);
        auto seqVal = seq.load (std::memory_order_acquire);
        const auto owner = loadRelaxed (slot.id);
        const auto hb = loadRelaxed (slot.heartbeatMs);
        const bool stale = owner == 0u || isStale (nowMs, hb);
        if (!stale) continue;

        std::uint32_t lockedSeq = 0u;
        if ((seqVal & 1u) == 0u)
        {
            if (!seq.compare_exchange_strong (seqVal, seqVal + 1u)) continue;
            lockedSeq = seqVal + 1u;
        }
        else if (isStale (nowMs, hb))
        {
            // Recover a slot orphaned mid-write by a crashed process without losing odd lock Parity.
            if (!seq.compare_exchange_strong (seqVal, seqVal + 2u)) continue;
            lockedSeq = seqVal + 2u;
        }
        else
        {
            continue;
        }

        const auto ownerNow = loadRelaxed (slot.id);
        const auto hbNow = loadRelaxed (slot.heartbeatMs);
        if (ownerNow == 0u || isStale (nowMs, hbNow))
        {
            storeRelaxed (slot.id, selfId);
            writeSlotPayload (slot, name, bandDb, active, nowMs);
            seq.store (lockedSeq + 1u, std::memory_order_release);
            return i;
        }
        seq.store (lockedSeq + 1u, std::memory_order_release);
    }
    return -1;
}

void InstanceShare::publish (const juce::String& name, const std::array<float, kBands>& bandDb, bool active)
{
    if (mapped == nullptr) return;
    const auto nowMs = (std::int64_t) juce::Time::currentTimeMillis();

    int s = selfSlot.load (std::memory_order_relaxed);
    if (s >= 0)
    {
        auto& slot = slots()[s];
        std::atomic_ref<std::uint32_t> seq (slot.seq);
        auto seqVal = seq.load (std::memory_order_acquire);
        if ((seqVal & 1u) == 0u && loadRelaxed (slot.id) == selfId &&
            seq.compare_exchange_strong (seqVal, seqVal + 1u))
        {
            const std::uint32_t lockedSeq = seqVal + 1u;
            if (loadRelaxed (slot.id) == selfId)
            {
                writeSlotPayload (slot, name, bandDb, active, nowMs);
                seq.store (lockedSeq + 1u, std::memory_order_release);
                return;
            }
            seq.store (lockedSeq + 1u, std::memory_order_release);
        }
        s = -1;
    }

    s = claimAndPublish (name, bandDb, active, nowMs);
    selfSlot.store (s, std::memory_order_relaxed);
}

bool InstanceShare::readSlot (int index, Peer& out, std::int64_t nowMs) const
{
    const auto& slot = slots()[index];
    std::atomic_ref<std::uint32_t> seq (const_cast<std::uint32_t&> (slot.seq));
    for (int attempt = 0; attempt < 12; ++attempt)
    {
        const auto before = seq.load (std::memory_order_acquire);
        if ((before & 1u) != 0u)
        {
            std::this_thread::yield();
            continue;
        }
        out.id = loadRelaxed (slot.id);
        const auto hb = loadRelaxed (slot.heartbeatMs);
        std::uint32_t words[kNameWords + 1]{};
        for (int w = 0; w < kNameWords; ++w)
            words[w] = loadRelaxed (slot.nameWords[w]);
        for (int b = 0; b < kBands; ++b)
        {
            const float v = loadRelaxed (slot.bandDb[b]);
            out.bandDb[(std::size_t) b] = std::isfinite (v) ? std::clamp (v, -120.0f, 24.0f) : -120.0f;
        }
        out.active = loadRelaxed (slot.active) != 0u;
        std::atomic_thread_fence (std::memory_order_acquire);
        if (seq.load (std::memory_order_relaxed) != before)
        {
            std::this_thread::yield();
            continue;
        }
        if (out.id == 0 || isStale (nowMs, hb)) return false;
        const auto* raw = reinterpret_cast<const char*> (words);
        out.name = sanitizeUtf8 (raw, sizeof (std::uint32_t) * kNameWords - 1);
        return true;
    }
    return false;
}

std::vector<InstanceShare::Peer> InstanceShare::peers() const
{
    std::vector<Peer> result;
    if (mapped == nullptr) return result;
    const auto nowMs = (std::int64_t) juce::Time::currentTimeMillis();
    const int self = selfSlot.load (std::memory_order_relaxed);
    for (int i = 0; i < kSlots; ++i)
    {
        Peer p;
        if (i != self && readSlot (i, p, nowMs) && p.id != selfId) result.push_back (std::move (p));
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
