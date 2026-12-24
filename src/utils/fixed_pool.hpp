/**
 * @file fixed_pool.hpp
 * @brief Fixed-capacity object pool with move-only owning pointers
 */

#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <new>
#include <utility>

#if defined(__SANITIZE_ADDRESS__)
#define LORAMESHER_POOL_ASAN 1
#elif defined(__has_feature)
#if __has_feature(address_sanitizer)
#define LORAMESHER_POOL_ASAN 1
#endif
#endif

#ifdef LORAMESHER_POOL_ASAN
#include <sanitizer/asan_interface.h>
#define LORAMESHER_POOL_POISON(address, size) \
    ASAN_POISON_MEMORY_REGION(address, size)
#define LORAMESHER_POOL_UNPOISON(address, size) \
    ASAN_UNPOISON_MEMORY_REGION(address, size)
#else
#define LORAMESHER_POOL_POISON(address, size) ((void)(address), (void)(size))
#define LORAMESHER_POOL_UNPOISON(address, size) ((void)(address), (void)(size))
#endif

namespace loramesher {
namespace utils {

template <typename T>
class FixedPool;

/**
 * @brief Deleter that returns an object to the pool it came from
 *
 * A deleter without a pool deletes the object from the heap, so a pointer
 * made with std::make_unique converts to a pool pointer.
 */
template <typename T>
class PoolDeleter {
   public:
    constexpr PoolDeleter() noexcept = default;

    // NOLINTNEXTLINE(google-explicit-constructor)
    constexpr PoolDeleter(std::default_delete<T> /*heap_deleter*/) noexcept {}

    explicit constexpr PoolDeleter(FixedPool<T>* pool) noexcept : pool_(pool) {}

    void operator()(T* object) const noexcept {
        if (pool_ != nullptr) {
            pool_->Release(object);
        } else {
            delete object;
        }
    }

    /**
     * @brief Pool the object returns to
     *
     * @return FixedPool<T>* The pool, nullptr for an object of the heap
     */
    FixedPool<T>* GetPool() const noexcept { return pool_; }

   private:
    FixedPool<T>* pool_ = nullptr;
};

/**
 * @brief Owning pointer to an object of a pool or of the heap
 *
 * The pointer cannot be copied, so an object has one owner and is released
 * once, when its owner goes out of scope or is reset.
 */
template <typename T>
using PoolPtr = std::unique_ptr<T, PoolDeleter<T>>;

/**
 * @brief Pool pointer taken apart so it can cross an RTOS queue by copy
 *
 * Detach() gives up the ownership and Attach() takes it back. Every detached
 * pointer must be attached again exactly once.
 */
template <typename T>
struct DetachedPoolPtr {
    T* object = nullptr;
    FixedPool<T>* pool = nullptr;
};

template <typename T>
DetachedPoolPtr<T> Detach(PoolPtr<T>&& owner) noexcept {
    DetachedPoolPtr<T> detached;
    detached.pool = owner.get_deleter().GetPool();
    detached.object = owner.release();
    return detached;
}

template <typename T>
PoolPtr<T> Attach(const DetachedPoolPtr<T>& detached) noexcept {
    return PoolPtr<T>(detached.object, PoolDeleter<T>(detached.pool));
}

/**
 * @brief Counters of a pool
 */
struct PoolStats {
    size_t capacity = 0;         ///< Objects the pool can hold
    size_t in_use = 0;           ///< Objects alive now
    size_t high_water_mark = 0;  ///< Most objects alive at the same time
    uint32_t exhausted_count =
        0;  ///< Requests refused because every block was in use
    uint32_t invalid_release_count =
        0;  ///< Releases of a pointer that was not a live object of the pool
};

/**
 * @brief Pool of a fixed number of objects of one type
 *
 * The storage is allocated once, in the constructor. Make() and the release
 * of an object allocate nothing, never wait, and may run in several tasks at
 * the same time. A request made while every block is in use returns an empty
 * pointer and is counted. A release of a pointer that is not a live object of
 * the pool is counted and changes nothing.
 *
 * The pool must outlive every object made from it.
 */
template <typename T>
class FixedPool {
   public:
    /**
     * @brief Construct a pool
     *
     * @param capacity Number of objects the pool can hold
     */
    explicit FixedPool(size_t capacity)
        : capacity_(capacity),
          slots_(capacity > 0 ? new Slot[capacity] : nullptr),
          states_(capacity > 0 ? new std::atomic<uint8_t>[capacity] : nullptr) {
        for (size_t i = 0; i < capacity_; i++) {
            states_[i].store(kFree, std::memory_order_relaxed);
        }
        if (capacity_ > 0) {
            LORAMESHER_POOL_POISON(slots_.get(), capacity_ * sizeof(Slot));
        }
    }

    ~FixedPool() {
        if (capacity_ > 0) {
            LORAMESHER_POOL_UNPOISON(slots_.get(), capacity_ * sizeof(Slot));
        }
    }

    FixedPool(const FixedPool&) = delete;
    FixedPool& operator=(const FixedPool&) = delete;

    /**
     * @brief Construct an object in a free block
     *
     * @param args Constructor arguments of the object
     * @return PoolPtr<T> Owner of the object, empty when no block is free
     */
    template <typename... Args>
    PoolPtr<T> Make(Args&&... args) {
        const size_t start =
            next_hint_.load(std::memory_order_relaxed) % (capacity_ + 1);
        for (size_t step = 0; step < capacity_; step++) {
            const size_t index = (start + step) % capacity_;
            uint8_t expected = kFree;
            if (!states_[index].compare_exchange_strong(
                    expected, kLive, std::memory_order_acq_rel)) {
                continue;
            }
            next_hint_.store(index + 1, std::memory_order_relaxed);
            void* block = &slots_[index];
            LORAMESHER_POOL_UNPOISON(block, sizeof(Slot));
            T* object = new (block) T(std::forward<Args>(args)...);
            const size_t in_use =
                in_use_.fetch_add(1, std::memory_order_relaxed) + 1;
            size_t high = high_water_mark_.load(std::memory_order_relaxed);
            while (in_use > high &&
                   !high_water_mark_.compare_exchange_weak(
                       high, in_use, std::memory_order_relaxed)) {}
            return PoolPtr<T>(object, PoolDeleter<T>(this));
        }
        exhausted_count_.fetch_add(1, std::memory_order_relaxed);
        return PoolPtr<T>();
    }

    /**
     * @brief Whether the pointer is a block of this pool
     *
     * @param object Pointer to check
     * @return bool True for the address of a block, live or free
     */
    bool Owns(const T* object) const noexcept {
        return IndexOf(object) < capacity_;
    }

    /**
     * @brief Counters of the pool
     *
     * @return PoolStats Capacity, use and refused requests
     */
    PoolStats GetStats() const noexcept {
        PoolStats stats;
        stats.capacity = capacity_;
        stats.in_use = in_use_.load(std::memory_order_relaxed);
        stats.high_water_mark =
            high_water_mark_.load(std::memory_order_relaxed);
        stats.exhausted_count =
            exhausted_count_.load(std::memory_order_relaxed);
        stats.invalid_release_count =
            invalid_release_count_.load(std::memory_order_relaxed);
        return stats;
    }

    /**
     * @brief Bytes of storage the pool allocated in its constructor
     *
     * @return size_t Bytes of the blocks and of their state
     */
    size_t GetStorageBytes() const noexcept {
        return capacity_ * (sizeof(Slot) + sizeof(std::atomic<uint8_t>));
    }

   private:
    friend class PoolDeleter<T>;

    static constexpr uint8_t kFree = 0;
    static constexpr uint8_t kLive = 1;
    static constexpr uint8_t kReleasing = 2;

    struct Slot {
        alignas(T) unsigned char bytes[sizeof(T)];
    };

    /// Index of the block at this address, capacity_ when it is not a block
    size_t IndexOf(const T* object) const noexcept {
        const auto address = reinterpret_cast<uintptr_t>(object);
        const auto first = reinterpret_cast<uintptr_t>(slots_.get());
        if (capacity_ == 0 || address < first) {
            return capacity_;
        }
        const uintptr_t offset = address - first;
        if (offset % sizeof(Slot) != 0 || offset / sizeof(Slot) >= capacity_) {
            return capacity_;
        }
        return static_cast<size_t>(offset / sizeof(Slot));
    }

    /// Destroys a live object of the pool and frees its block
    void Release(T* object) noexcept {
        if (object == nullptr) {
            return;
        }
        const size_t index = IndexOf(object);
        uint8_t expected = kLive;
        if (index >= capacity_ ||
            !states_[index].compare_exchange_strong(
                expected, kReleasing, std::memory_order_acq_rel)) {
            invalid_release_count_.fetch_add(1, std::memory_order_relaxed);
            return;
        }
        object->~T();
        LORAMESHER_POOL_POISON(&slots_[index], sizeof(Slot));
        in_use_.fetch_sub(1, std::memory_order_relaxed);
        states_[index].store(kFree, std::memory_order_release);
    }

    const size_t capacity_;
    std::unique_ptr<Slot[]> slots_;
    std::unique_ptr<std::atomic<uint8_t>[]> states_;
    std::atomic<size_t> next_hint_{0};
    std::atomic<size_t> in_use_{0};
    std::atomic<size_t> high_water_mark_{0};
    std::atomic<uint32_t> exhausted_count_{0};
    std::atomic<uint32_t> invalid_release_count_{0};
};

}  // namespace utils
}  // namespace loramesher
