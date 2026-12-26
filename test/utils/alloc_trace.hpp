/**
 * @file alloc_trace.hpp
 * @brief Records every heap allocation of a test binary with its call stack
 *        and attributes it to the library or to the test harness.
 *
 * Including this header replaces the global operator new and operator delete
 * of the test binary, so it must be included from exactly one source file of
 * a test suite. Every block carries a small header, which gives the live and
 * peak byte counts. While a trace window is open each allocation also stores
 * its call stack in a fixed table, without allocating.
 *
 * An allocation belongs to the innermost function of namespace loramesher on
 * its call stack. It is counted as a library allocation unless that function
 * is part of the host-only harness: the test namespace, the mock RTOS, the
 * mock radio or the file log handler. Function names come from the symbol
 * table of the running program, so the attribution works on Linux with an
 * unstripped binary and reports itself as unavailable elsewhere.
 */
#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <new>

#if defined(__linux__)
#include <cxxabi.h>
#include <elf.h>
#include <execinfo.h>
#include <link.h>
#endif

namespace loramesher {
namespace test {
namespace alloc_trace {

inline constexpr int kMaxFrames = 24;
/// Frames at the top of every recorded stack that are left out. They belong
/// to the tracer.
inline constexpr int kSkippedFrames = 2;
inline constexpr size_t kTableSize = size_t{1} << 15;

/// One distinct call stack that allocated inside a trace window
struct Site {
    std::atomic<uint64_t> key{0};
    int frame_count = 0;
    void* frames[kMaxFrames] = {};
    std::atomic<uint64_t> count{0};
    std::atomic<uint64_t> bytes{0};
};

struct BlockHeader {
    uint64_t size;
    uint64_t padding;  ///< Keeps the user block aligned to 16 bytes
};

struct State {
    Site sites[kTableSize];
    std::atomic<bool> recording{false};
    std::atomic<uint64_t> lost{0};
    std::atomic<int64_t> live_bytes{0};
    std::atomic<int64_t> live_blocks{0};
    std::atomic<int64_t> peak_bytes{0};
    std::atomic<uint64_t> total_allocations{0};
    std::atomic_flag insert_lock = ATOMIC_FLAG_INIT;
};

inline State& GetState() {
    static State state;
    return state;
}

inline thread_local bool t_inside_hook = false;

inline void Record(size_t size) {
#if defined(__linux__)
    if (t_inside_hook) {
        return;
    }
    t_inside_hook = true;
    State& state = GetState();
    void* raw[kMaxFrames + kSkippedFrames];
    const int captured = backtrace(raw, kMaxFrames + kSkippedFrames);
    const int frame_count =
        captured > kSkippedFrames ? captured - kSkippedFrames : 0;
    uint64_t hash = 1469598103934665603ull;
    for (int i = 0; i < frame_count; i++) {
        hash ^= reinterpret_cast<uint64_t>(raw[i + kSkippedFrames]);
        hash *= 1099511628211ull;
    }
    if (hash == 0) {
        hash = 1;
    }
    Site* site = nullptr;
    for (size_t probe = 0; probe < kTableSize && site == nullptr; probe++) {
        Site& candidate = state.sites[(hash + probe) & (kTableSize - 1)];
        uint64_t key = candidate.key.load(std::memory_order_acquire);
        if (key == 0) {
            while (state.insert_lock.test_and_set(std::memory_order_acquire)) {}
            key = candidate.key.load(std::memory_order_relaxed);
            if (key == 0) {
                candidate.frame_count = frame_count;
                std::memcpy(candidate.frames, raw + kSkippedFrames,
                            sizeof(void*) * static_cast<size_t>(frame_count));
                candidate.key.store(hash, std::memory_order_release);
                key = hash;
            }
            state.insert_lock.clear(std::memory_order_release);
        }
        if (key == hash) {
            site = &candidate;
        }
    }
    if (site == nullptr) {
        state.lost.fetch_add(1, std::memory_order_relaxed);
    } else {
        site->count.fetch_add(1, std::memory_order_relaxed);
        site->bytes.fetch_add(size, std::memory_order_relaxed);
    }
    t_inside_hook = false;
#else
    (void)size;
#endif
}

inline void* Allocate(size_t size) {
    auto* header =
        static_cast<BlockHeader*>(std::malloc(size + sizeof(BlockHeader)));
    if (header == nullptr) {
        return nullptr;
    }
    header->size = size;
    State& state = GetState();
    const int64_t signed_size = static_cast<int64_t>(size);
    const int64_t live =
        state.live_bytes.fetch_add(signed_size, std::memory_order_relaxed) +
        signed_size;
    state.live_blocks.fetch_add(1, std::memory_order_relaxed);
    state.total_allocations.fetch_add(1, std::memory_order_relaxed);
    int64_t peak = state.peak_bytes.load(std::memory_order_relaxed);
    while (live > peak && !state.peak_bytes.compare_exchange_weak(
                              peak, live, std::memory_order_relaxed)) {}
    if (state.recording.load(std::memory_order_relaxed)) {
        Record(size);
    }
    return header + 1;
}

inline void Free(void* block) {
    if (block == nullptr) {
        return;
    }
    BlockHeader* header = static_cast<BlockHeader*>(block) - 1;
    State& state = GetState();
    state.live_bytes.fetch_sub(static_cast<int64_t>(header->size),
                               std::memory_order_relaxed);
    state.live_blocks.fetch_sub(1, std::memory_order_relaxed);
    std::free(header);
}

/// Heap figures of the whole test binary at one instant
struct HeapSample {
    int64_t live_bytes;
    int64_t live_blocks;
    int64_t peak_bytes;
    uint64_t total_allocations;
};

inline HeapSample Sample() {
    State& state = GetState();
    return HeapSample{state.live_bytes.load(), state.live_blocks.load(),
                      state.peak_bytes.load(), state.total_allocations.load()};
}

/// Makes the peak start again from the bytes that are live now.
inline void ResetPeak() {
    State& state = GetState();
    state.peak_bytes.store(state.live_bytes.load());
}

/// Forgets the recorded call stacks and starts a trace window.
inline void StartWindow() {
    State& state = GetState();
    state.recording.store(false);
    for (Site& site : state.sites) {
        site.key.store(0);
        site.count.store(0);
        site.bytes.store(0);
    }
    state.lost.store(0);
    state.recording.store(true);
}

inline void StopWindow() {
    GetState().recording.store(false);
}

#if defined(__linux__)

/// Function symbols of the running program, sorted by address
class SymbolTable {
   public:
    SymbolTable() { Load(); }

    bool IsLoaded() const { return count_ > 0; }

    /// Mangled name of the function that holds the address, or nullptr.
    const char* Find(const void* address) const {
        const uint64_t target =
            reinterpret_cast<uint64_t>(address) - load_bias_;
        size_t low = 0;
        size_t high = count_;
        while (low < high) {
            const size_t middle = (low + high) / 2;
            if (symbols_[middle].start <= target) {
                low = middle + 1;
            } else {
                high = middle;
            }
        }
        if (low == 0) {
            return nullptr;
        }
        const Symbol& symbol = symbols_[low - 1];
        if (target >= symbol.start + symbol.size) {
            return nullptr;
        }
        return names_ + symbol.name_offset;
    }

    ~SymbolTable() {
        std::free(symbols_);
        std::free(names_);
    }

   private:
    struct Symbol {
        uint64_t start;
        uint64_t size;
        uint32_t name_offset;
    };

    static int FindLoadBias(struct dl_phdr_info* info, size_t, void* data) {
        // The first entry is the program itself
        *static_cast<uint64_t*>(data) = info->dlpi_addr;
        return 1;
    }

    void Load() {
        dl_iterate_phdr(FindLoadBias, &load_bias_);
        FILE* file = std::fopen("/proc/self/exe", "rb");
        if (file == nullptr) {
            return;
        }
        Elf64_Ehdr elf_header;
        if (std::fread(&elf_header, sizeof(elf_header), 1, file) != 1 ||
            std::memcmp(elf_header.e_ident, ELFMAG, SELFMAG) != 0 ||
            elf_header.e_ident[EI_CLASS] != ELFCLASS64) {
            std::fclose(file);
            return;
        }
        for (int i = 0; i < elf_header.e_shnum; i++) {
            Elf64_Shdr section;
            std::fseek(file,
                       static_cast<long>(elf_header.e_shoff +
                                         static_cast<uint64_t>(i) *
                                             elf_header.e_shentsize),
                       SEEK_SET);
            if (std::fread(&section, sizeof(section), 1, file) != 1) {
                break;
            }
            if (section.sh_type != SHT_SYMTAB) {
                continue;
            }
            Elf64_Shdr strings;
            std::fseek(
                file,
                static_cast<long>(elf_header.e_shoff +
                                  static_cast<uint64_t>(section.sh_link) *
                                      elf_header.e_shentsize),
                SEEK_SET);
            if (std::fread(&strings, sizeof(strings), 1, file) != 1) {
                break;
            }
            names_ = static_cast<char*>(std::malloc(strings.sh_size + 1));
            std::fseek(file, static_cast<long>(strings.sh_offset), SEEK_SET);
            if (names_ == nullptr || std::fread(names_, 1, strings.sh_size,
                                                file) != strings.sh_size) {
                break;
            }
            names_[strings.sh_size] = '\0';
            const size_t entries = section.sh_size / sizeof(Elf64_Sym);
            auto* raw = static_cast<Elf64_Sym*>(std::malloc(section.sh_size));
            symbols_ =
                static_cast<Symbol*>(std::malloc(entries * sizeof(Symbol)));
            std::fseek(file, static_cast<long>(section.sh_offset), SEEK_SET);
            if (raw != nullptr && symbols_ != nullptr &&
                std::fread(raw, sizeof(Elf64_Sym), entries, file) == entries) {
                for (size_t k = 0; k < entries; k++) {
                    if (ELF64_ST_TYPE(raw[k].st_info) != STT_FUNC ||
                        raw[k].st_size == 0 ||
                        raw[k].st_name >= strings.sh_size) {
                        continue;
                    }
                    symbols_[count_++] =
                        Symbol{raw[k].st_value, raw[k].st_size, raw[k].st_name};
                }
                std::qsort(
                    symbols_, count_, sizeof(Symbol),
                    [](const void* a, const void* b) {
                        const auto* left = static_cast<const Symbol*>(a);
                        const auto* right = static_cast<const Symbol*>(b);
                        return left->start < right->start
                                   ? -1
                                   : (left->start > right->start ? 1 : 0);
                    });
            }
            std::free(raw);
            break;
        }
        std::fclose(file);
    }

    uint64_t load_bias_ = 0;
    Symbol* symbols_ = nullptr;
    char* names_ = nullptr;
    size_t count_ = 0;
};

/// True when the mangled name is a function, or a local entity of a
/// function, of namespace loramesher. The functions of the tracer itself
/// do not count.
inline bool IsLoramesherFunction(const char* mangled) {
    if (mangled == nullptr || mangled[0] != '_' || mangled[1] != 'Z' ||
        std::strstr(mangled, "11alloc_trace") != nullptr) {
        return false;
    }
    const char* cursor = mangled + 2;
    while (*cursor == 'Z') {
        cursor++;
    }
    if (*cursor != 'N') {
        return false;
    }
    cursor++;
    while (*cursor == 'K' || *cursor == 'V' || *cursor == 'r' ||
           *cursor == 'R' || *cursor == 'O') {
        cursor++;
    }
    return std::strncmp(cursor, "10loramesher", 12) == 0;
}

/// True when a function of namespace loramesher exists only on the host.
inline bool IsHarnessFunction(const char* mangled) {
    static const char* const kHarnessNames[] = {"10loramesher4test",
                                                "8RTOSMock", "9MockRadio",
                                                "14FileLogHandler", "4test"};
    for (const char* name : kHarnessNames) {
        if (std::strstr(mangled, name) != nullptr) {
            return true;
        }
    }
    return false;
}

/// One library call stack that allocated inside the trace window
struct LibrarySite {
    uint64_t count;
    uint64_t bytes;
    const Site* site;
    const char* owner;  ///< Mangled name of the library function
};

/// Result of a trace window
struct WindowReport {
    bool attribution_available = false;
    uint64_t library_allocations = 0;
    uint64_t library_bytes = 0;
    uint64_t harness_allocations = 0;
    uint64_t lost = 0;
    size_t site_count = 0;
    LibrarySite sites[256];
};

/**
 * @brief Attributes the call stacks of the closed trace window.
 *
 * @param table Symbol table of the running program
 * @param report Filled with the totals and the library call stacks
 */
inline void BuildReport(const SymbolTable& table, WindowReport& report) {
    State& state = GetState();
    report = WindowReport{};
    report.attribution_available = table.IsLoaded();
    report.lost = state.lost.load();
    for (const Site& site : state.sites) {
        if (site.key.load() == 0) {
            continue;
        }
        const uint64_t count = site.count.load();
        const char* owner = nullptr;
        for (int i = 0; i < site.frame_count && owner == nullptr; i++) {
            // A return address points after the call instruction
            const char* name =
                table.Find(static_cast<const char*>(site.frames[i]) - 1);
            if (IsLoramesherFunction(name)) {
                owner = name;
            }
        }
        if (owner == nullptr || IsHarnessFunction(owner)) {
            report.harness_allocations += count;
            continue;
        }
        report.library_allocations += count;
        report.library_bytes += site.bytes.load();
        if (report.site_count < 256) {
            report.sites[report.site_count++] =
                LibrarySite{count, site.bytes.load(), &site, owner};
        }
    }
    std::qsort(report.sites, report.site_count, sizeof(LibrarySite),
               [](const void* a, const void* b) {
                   const auto* left = static_cast<const LibrarySite*>(a);
                   const auto* right = static_cast<const LibrarySite*>(b);
                   return left->count > right->count
                              ? -1
                              : (left->count < right->count ? 1 : 0);
               });
}

/// Prints the library call stacks of a report, the most frequent first.
inline void PrintReport(const SymbolTable& table, const WindowReport& report,
                        size_t max_sites = 60, int max_frames = 7) {
    for (size_t i = 0; i < report.site_count && i < max_sites; i++) {
        const LibrarySite& entry = report.sites[i];
        std::printf("  %7llu allocations %9llu bytes\n",
                    static_cast<unsigned long long>(entry.count),
                    static_cast<unsigned long long>(entry.bytes));
        int printed = 0;
        bool reached_owner = false;
        for (int k = 0; k < entry.site->frame_count && printed < max_frames;
             k++) {
            const char* name =
                table.Find(static_cast<const char*>(entry.site->frames[k]) - 1);
            if (name == nullptr) {
                continue;
            }
            reached_owner = reached_owner || name == entry.owner;
            if (!reached_owner) {
                continue;
            }
            int status = 0;
            char* readable =
                abi::__cxa_demangle(name, nullptr, nullptr, &status);
            std::printf("      %.150s\n", status == 0 ? readable : name);
            std::free(readable);
            printed++;
        }
    }
}

#endif  // __linux__

}  // namespace alloc_trace
}  // namespace test
}  // namespace loramesher

void* operator new(std::size_t size) {
    void* block = loramesher::test::alloc_trace::Allocate(size);
    if (block == nullptr) {
#if defined(__cpp_exceptions)
        throw std::bad_alloc();
#else
        std::abort();
#endif
    }
    return block;
}

void* operator new[](std::size_t size) {
    void* block = loramesher::test::alloc_trace::Allocate(size);
    if (block == nullptr) {
#if defined(__cpp_exceptions)
        throw std::bad_alloc();
#else
        std::abort();
#endif
    }
    return block;
}

void* operator new(std::size_t size, const std::nothrow_t&) noexcept {
    return loramesher::test::alloc_trace::Allocate(size);
}

void* operator new[](std::size_t size, const std::nothrow_t&) noexcept {
    return loramesher::test::alloc_trace::Allocate(size);
}

void operator delete(void* block) noexcept {
    loramesher::test::alloc_trace::Free(block);
}

void operator delete[](void* block) noexcept {
    loramesher::test::alloc_trace::Free(block);
}

void operator delete(void* block, std::size_t) noexcept {
    loramesher::test::alloc_trace::Free(block);
}

void operator delete[](void* block, std::size_t) noexcept {
    loramesher::test::alloc_trace::Free(block);
}

void operator delete(void* block, const std::nothrow_t&) noexcept {
    loramesher::test::alloc_trace::Free(block);
}

void operator delete[](void* block, const std::nothrow_t&) noexcept {
    loramesher::test::alloc_trace::Free(block);
}
