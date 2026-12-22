#pragma once

// Ref<T>: a shared pointer to an object that counts its own references
// ("intrusive" reference counting, spec §7). The count lives inside the
// object, so a Ref is just one pointer (8 bytes), and there's no separate
// control block to allocate or step through.
//
// A type opts in by deriving from RefCounted and providing
//
//     void destroyRefCounted(const T* object);
//
// in its own namespace (found by argument-dependent lookup). Ref calls it
// when the last reference goes away; the type decides how to free itself
// (rope leaves, for instance, are allocated with their text inline).
//
// The count is atomic, so Refs to the same object may be copied and
// dropped on different threads at once. The object itself must not change
// while shared: Ref only makes sharing *immutable* objects safe.

#include <atomic>
#include <cstdint>
#include <utility>

namespace osmium {

class RefCounted
{
public:
    RefCounted() = default;
    // A copy is a new object, with no references yet.
    RefCounted(const RefCounted&) noexcept
    {
    }
    RefCounted& operator=(const RefCounted&) noexcept
    {
        return *this;
    }

    uint32_t referenceCount() const
    {
        return references.load(std::memory_order_relaxed);
    }

protected:
    ~RefCounted() = default;

private:
    template <typename T>
    friend class Ref;

    void retain() const
    {
        // Relaxed: taking a reference needs no ordering, only atomicity;
        // whoever handed us the pointer already holds one.
        references.fetch_add(1, std::memory_order_relaxed);
    }
    // True when that was the last reference.
    bool release() const
    {
        // acq_rel: every thread's last writes to the object must be visible
        // to whichever thread destroys it.
        return references.fetch_sub(1, std::memory_order_acq_rel) == 1;
    }

    mutable std::atomic<uint32_t> references{0};
};

template <typename T>
class Ref
{
public:
    Ref() = default;
    Ref(std::nullptr_t)
    {
    }
    // Takes a reference to `object` (which may be newly created, count 0).
    explicit Ref(T* object) : pointer(object)
    {
        retain();
    }
    Ref(const Ref& other) : pointer(other.pointer)
    {
        retain();
    }
    Ref(Ref&& other) noexcept : pointer(std::exchange(other.pointer, nullptr))
    {
    }
    // A Ref to a derived type converts to a Ref to its base.
    template <typename U>
    Ref(const Ref<U>& other) : pointer(other.get())
    {
        retain();
    }
    ~Ref()
    {
        releaseCurrent();
    }

    Ref& operator=(Ref other) noexcept
    {
        std::swap(pointer, other.pointer); // `other` releases the old one
        return *this;
    }

    T* get() const
    {
        return pointer;
    }
    T* operator->() const
    {
        return pointer;
    }
    T& operator*() const
    {
        return *pointer;
    }
    explicit operator bool() const
    {
        return pointer != nullptr;
    }
    bool operator==(const Ref& other) const = default;

private:
    void retain()
    {
        if (pointer)
        {
            static_cast<const RefCounted*>(pointer)->retain();
        }
    }
    void releaseCurrent()
    {
        if (pointer && static_cast<const RefCounted*>(pointer)->release())
        {
            destroyRefCounted(static_cast<const T*>(pointer));
        }
        pointer = nullptr;
    }

    T* pointer = nullptr;
};

} // namespace osmium
