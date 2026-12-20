#ifndef __YUAN_BASE_NON_OWNING_PTR_H__
#define __YUAN_BASE_NON_OWNING_PTR_H__

#include <cstddef>
#include <type_traits>

namespace yuan::base
{
    // Non-owning borrowed pointer wrapper.
    // Prevents accidental `delete ptr` and implicit decay to raw `T*` at compile time,
    // while preserving zero-overhead pointer-like ergonomics (`->`, `*`, `bool`).
    template <typename T>
    class NonOwningPtr
    {
    public:
        constexpr NonOwningPtr() noexcept = default;
        constexpr NonOwningPtr(std::nullptr_t) noexcept : ptr_(nullptr) {}
        constexpr NonOwningPtr(T *ptr) noexcept : ptr_(ptr) {}
        constexpr explicit NonOwningPtr(T &ref) noexcept : ptr_(&ref) {}

        template <typename U, std::enable_if_t<std::is_convertible_v<U *, T *>, int> = 0>
        constexpr NonOwningPtr(NonOwningPtr<U> other) noexcept : ptr_(other.ptr_) {}

        constexpr NonOwningPtr &operator=(std::nullptr_t) noexcept
        {
            ptr_ = nullptr;
            return *this;
        }

        constexpr NonOwningPtr &operator=(T *ptr) noexcept
        {
            ptr_ = ptr;
            return *this;
        }

        constexpr T *operator->() const noexcept { return ptr_; }
        constexpr T &operator*() const noexcept { return *ptr_; }
        constexpr explicit operator bool() const noexcept { return ptr_ != nullptr; }

        constexpr void reset(T *ptr = nullptr) noexcept { ptr_ = ptr; }

        template <typename U>
        friend constexpr bool operator==(NonOwningPtr<T> lhs, NonOwningPtr<U> rhs) noexcept
        {
            return lhs.ptr_ == rhs.ptr_;
        }

        template <typename U>
        friend constexpr bool operator!=(NonOwningPtr<T> lhs, NonOwningPtr<U> rhs) noexcept
        {
            return lhs.ptr_ != rhs.ptr_;
        }

        friend constexpr bool operator==(NonOwningPtr<T> lhs, std::nullptr_t) noexcept
        {
            return lhs.ptr_ == nullptr;
        }

        friend constexpr bool operator==(std::nullptr_t, NonOwningPtr<T> rhs) noexcept
        {
            return rhs.ptr_ == nullptr;
        }

        friend constexpr bool operator!=(NonOwningPtr<T> lhs, std::nullptr_t) noexcept
        {
            return lhs.ptr_ != nullptr;
        }

        friend constexpr bool operator!=(std::nullptr_t, NonOwningPtr<T> rhs) noexcept
        {
            return rhs.ptr_ != nullptr;
        }

        template <typename U, std::enable_if_t<std::is_convertible_v<U *, const T *> || std::is_convertible_v<T *, const U *>, int> = 0>
        friend constexpr bool operator==(NonOwningPtr<T> lhs, const U *rhs) noexcept
        {
            return lhs.ptr_ == rhs;
        }

        template <typename U, std::enable_if_t<std::is_convertible_v<U *, const T *> || std::is_convertible_v<T *, const U *>, int> = 0>
        friend constexpr bool operator==(const U *lhs, NonOwningPtr<T> rhs) noexcept
        {
            return lhs == rhs.ptr_;
        }

        template <typename U, std::enable_if_t<std::is_convertible_v<U *, const T *> || std::is_convertible_v<T *, const U *>, int> = 0>
        friend constexpr bool operator!=(NonOwningPtr<T> lhs, const U *rhs) noexcept
        {
            return lhs.ptr_ != rhs;
        }

        template <typename U, std::enable_if_t<std::is_convertible_v<U *, const T *> || std::is_convertible_v<T *, const U *>, int> = 0>
        friend constexpr bool operator!=(const U *lhs, NonOwningPtr<T> rhs) noexcept
        {
            return lhs != rhs.ptr_;
        }

    private:
        template <typename U>
        friend class NonOwningPtr;

        T *ptr_ = nullptr;
    };

    template <typename T>
    constexpr NonOwningPtr<T> make_non_owning(T *ptr) noexcept
    {
        return NonOwningPtr<T>(ptr);
    }

    template <typename T>
    constexpr NonOwningPtr<T> make_non_owning(T &ref) noexcept
    {
        return NonOwningPtr<T>(ref);
    }
} // namespace yuan::base

namespace yuan
{
    using base::NonOwningPtr;
    using base::make_non_owning;
} // namespace yuan

#endif
