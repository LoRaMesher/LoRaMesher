/**
 * @file alloc_counter.hpp
 * @brief Counts heap allocations made through operator new in a test binary.
 *
 * Including this header replaces the global operator new and operator delete
 * of the test binary, so it must be included from exactly one source file of
 * a test suite. The count is kept per thread.
 */
#pragma once

#include <cstddef>
#include <cstdlib>
#include <new>

namespace loramesher {
namespace test {

/// Allocations made by the calling thread since it started.
inline thread_local std::size_t t_allocation_count = 0;

/**
 * @brief Number of operator new calls made by the calling thread while the
 *        object is alive.
 */
class AllocationCounter {
   public:
    AllocationCounter() : start_(t_allocation_count) {}

    std::size_t Count() const { return t_allocation_count - start_; }

   private:
    std::size_t start_;
};

inline void* CountedAllocate(std::size_t size) {
    ++t_allocation_count;
    void* block = std::malloc(size == 0 ? 1 : size);
    if (block == nullptr) {
#if defined(__cpp_exceptions)
        throw std::bad_alloc();
#else
        std::abort();
#endif
    }
    return block;
}

}  // namespace test
}  // namespace loramesher

void* operator new(std::size_t size) {
    return loramesher::test::CountedAllocate(size);
}

void* operator new[](std::size_t size) {
    return loramesher::test::CountedAllocate(size);
}

void operator delete(void* block) noexcept {
    std::free(block);
}

void operator delete[](void* block) noexcept {
    std::free(block);
}

void operator delete(void* block, std::size_t) noexcept {
    std::free(block);
}

void operator delete[](void* block, std::size_t) noexcept {
    std::free(block);
}
