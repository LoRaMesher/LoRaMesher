/**
 * @file os/fiber_context.hpp
 * @brief Execution contexts and stacks of the fibers of the simulation RTOS
 * (os/rtos_sim.hpp)
 *
 * On x86-64 System V a context switch is a few instructions that save the
 * callee-saved registers, MXCSR and the x87 control word on the old stack and
 * restore them from the new one. Other architectures, or builds with
 * LORAMESHER_SIM_UCONTEXT defined, use POSIX ucontext.
 */
#pragma once

#include "config/system_config.hpp"

#if defined(LORAMESHER_BUILD_NATIVE) && defined(LORAMESHER_RTOS_SIM)

#include <sys/mman.h>
#include <unistd.h>

#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <map>
#include <vector>

#if defined(__x86_64__) && !defined(LORAMESHER_SIM_UCONTEXT)
#define LORAMESHER_SIM_X86_64_SWITCH 1
#else
#include <ucontext.h>
#endif

namespace loramesher {
namespace os {
namespace sim {

/**
 * @class FiberContext
 * @brief Saved execution state of a fiber, or of the code that resumes one
 */
class FiberContext {
   public:
    /// Function a fiber starts in; it must never return
    using Entry = void (*)(void* arg);

    /**
     * @brief Prepare the context to run @p entry(@p arg) on a stack
     *
     * The floating-point control state is copied from the caller.
     *
     * @param stack_low Lowest usable address of the stack
     * @param stack_size Usable bytes of the stack
     * @param entry Function the fiber starts in
     * @param arg Argument passed to @p entry
     */
    void Init(void* stack_low, size_t stack_size, Entry entry, void* arg);

    /**
     * @brief Save the running context into @p from and continue in @p to
     *
     * Returns when another Switch() names @p from as its target.
     */
    static void Switch(FiberContext& from, FiberContext& to);

   private:
#if defined(LORAMESHER_SIM_X86_64_SWITCH)
    /// Stack pointer of the suspended context; the saved registers are on
    /// that stack
    void* sp_ = nullptr;

    /**
     * @brief Push the callee-saved registers, MXCSR and the x87 control
     * word, store the stack pointer to *from_sp, then restore the same state
     * from @p to_sp and return on that stack
     */
    [[gnu::naked, gnu::noinline]] static void SwitchStacks(void** /*from_sp*/,
                                                           void* /*to_sp*/) {
        __asm__(
            "pushq %rbp\n\t"
            "pushq %rbx\n\t"
            "pushq %r12\n\t"
            "pushq %r13\n\t"
            "pushq %r14\n\t"
            "pushq %r15\n\t"
            "subq $16, %rsp\n\t"
            "stmxcsr 8(%rsp)\n\t"
            "fnstcw (%rsp)\n\t"
            "movq %rsp, (%rdi)\n\t"
            "movq %rsi, %rsp\n\t"
            "ldmxcsr 8(%rsp)\n\t"
            "fldcw (%rsp)\n\t"
            "addq $16, %rsp\n\t"
            "popq %r15\n\t"
            "popq %r14\n\t"
            "popq %r13\n\t"
            "popq %r12\n\t"
            "popq %rbx\n\t"
            "popq %rbp\n\t"
            "ret\n\t");
    }

    /**
     * @brief First code of a new fiber: calls the entry function (r12) with
     * its argument (r13)
     *
     * Entered by the `ret` of SwitchStacks() with a 16-byte aligned stack
     * whose top word is a null return address, which ends stack unwinding.
     */
    [[gnu::naked, gnu::noinline]] static void Start() {
        __asm__(
            "movq %r13, %rdi\n\t"
            "callq *%r12\n\t"
            "ud2\n\t");
    }
#else
    ucontext_t context_{};

    static void Start(uint32_t entry_high, uint32_t entry_low,
                      uint32_t arg_high, uint32_t arg_low) {
        const auto entry = reinterpret_cast<Entry>(
            (static_cast<uintptr_t>(entry_high) << 32) | entry_low);
        entry(reinterpret_cast<void*>((static_cast<uintptr_t>(arg_high) << 32) |
                                      arg_low));
        std::abort();
    }
#endif
};

#if defined(LORAMESHER_SIM_X86_64_SWITCH)

inline void FiberContext::Init(void* stack_low, size_t stack_size, Entry entry,
                               void* arg) {
    // Frame read by SwitchStacks(), from the saved stack pointer upwards
    struct InitialFrame {
        uint16_t fpu_control;
        uint16_t pad0[3];
        uint32_t mxcsr;
        uint32_t pad1;
        uint64_t r15, r14, r13, r12, rbx, rbp;
        uint64_t return_address;
        uint64_t start_return_address;  // null: end of the stack
        uint64_t pad2;
    };

    // Start() is entered with the stack pointer at start_return_address,
    // which is 16-byte aligned
    static_assert(sizeof(InitialFrame) == 88);

    auto top = reinterpret_cast<uintptr_t>(stack_low) + stack_size;
    top &= ~static_cast<uintptr_t>(15);
    auto* frame = reinterpret_cast<InitialFrame*>(top - sizeof(InitialFrame));
    *frame = InitialFrame{};
    __asm__ volatile("fnstcw %0" : "=m"(frame->fpu_control));
    __asm__ volatile("stmxcsr %0" : "=m"(frame->mxcsr));
    frame->r12 = reinterpret_cast<uint64_t>(entry);
    frame->r13 = reinterpret_cast<uint64_t>(arg);
    frame->return_address = reinterpret_cast<uint64_t>(&Start);
    sp_ = frame;
}

inline void FiberContext::Switch(FiberContext& from, FiberContext& to) {
    SwitchStacks(&from.sp_, to.sp_);
}

#else

inline void FiberContext::Init(void* stack_low, size_t stack_size, Entry entry,
                               void* arg) {
    getcontext(&context_);
    context_.uc_stack.ss_sp = stack_low;
    context_.uc_stack.ss_size = stack_size;
    context_.uc_link = nullptr;
    const auto entry_bits = reinterpret_cast<uintptr_t>(entry);
    const auto arg_bits = reinterpret_cast<uintptr_t>(arg);
    makecontext(&context_, reinterpret_cast<void (*)()>(&Start), 4,
                static_cast<uint32_t>(entry_bits >> 32),
                static_cast<uint32_t>(entry_bits & 0xFFFFFFFFu),
                static_cast<uint32_t>(arg_bits >> 32),
                static_cast<uint32_t>(arg_bits & 0xFFFFFFFFu));
}

inline void FiberContext::Switch(FiberContext& from, FiberContext& to) {
    swapcontext(&from.context_, &to.context_);
}

#endif

/**
 * @class FiberStackPool
 * @brief Fiber stacks with a guard page below each, kept for reuse once
 * their fiber has finished
 */
class FiberStackPool {
   public:
    /// A stack: the mapping, whose lowest page is the guard page
    struct Stack {
        void* memory = nullptr;
        size_t total_bytes = 0;  ///< Usable bytes plus the guard page
        void* usable_low = nullptr;
        size_t usable_bytes = 0;
    };

    /// Free stacks kept at most, over all sizes
    static constexpr size_t kMaxFreeStacks = 256;

    FiberStackPool() = default;
    FiberStackPool(const FiberStackPool&) = delete;
    FiberStackPool& operator=(const FiberStackPool&) = delete;

    ~FiberStackPool() {
        for (auto& [bytes, stacks] : free_) {
            for (void* memory : stacks) {
                munmap(memory, bytes);
            }
        }
    }

    /**
     * @brief A stack of at least @p min_usable_bytes, reused if one is free
     * @return The stack, with a null memory if mapping failed
     */
    Stack Acquire(size_t min_usable_bytes) {
        const size_t page = PageSize();
        const size_t usable = (min_usable_bytes + page - 1) / page * page;
        const size_t total = usable + page;
        void* memory = nullptr;
        auto it = free_.find(total);
        if (it != free_.end() && !it->second.empty()) {
            memory = it->second.back();
            it->second.pop_back();
            --free_count_;
        } else {
            memory = mmap(nullptr, total, PROT_READ | PROT_WRITE,
                          MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE, -1, 0);
            if (memory == MAP_FAILED) {
                return Stack{};
            }
            mprotect(memory, page, PROT_NONE);
        }
        return Stack{memory, total, static_cast<char*>(memory) + page, usable};
    }

    /**
     * @brief Give back a stack no fiber runs on any more
     */
    void Release(const Stack& stack) {
        if (!stack.memory) {
            return;
        }
        if (free_count_ >= kMaxFreeStacks) {
            munmap(stack.memory, stack.total_bytes);
            return;
        }
        free_[stack.total_bytes].push_back(stack.memory);
        ++free_count_;
    }

   private:
    static size_t PageSize() {
        static const size_t page = static_cast<size_t>(sysconf(_SC_PAGESIZE));
        return page;
    }

    /// Free stacks by total size
    std::map<size_t, std::vector<void*>> free_;
    size_t free_count_ = 0;
};

}  // namespace sim
}  // namespace os
}  // namespace loramesher

#endif  // LORAMESHER_BUILD_NATIVE && LORAMESHER_RTOS_SIM
