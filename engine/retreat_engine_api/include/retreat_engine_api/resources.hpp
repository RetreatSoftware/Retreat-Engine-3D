// Typed resources: at most one value per type, owned by the World. Holders are heap objects, so a reference
// stays valid when other resources are inserted. Destroyed in reverse insertion order (deterministic).
// Not iterated by type: nothing here depends on hash order.
#pragma once

#include <algorithm>
#include <memory>
#include <string>
#include <type_traits>
#include <typeindex>
#include <unordered_map>
#include <utility>
#include <vector>

#include "retreat_engine_api/error.hpp"
#include "retreat_engine_api/type_name.hpp"

namespace retreat::engine_api {

namespace detail {

class ResourceHolderBase {
public:
    ResourceHolderBase() = default;
    ResourceHolderBase(const ResourceHolderBase&) = delete;
    ResourceHolderBase& operator=(const ResourceHolderBase&) = delete;
    virtual ~ResourceHolderBase() = default;
};

template <class T>
class ResourceHolder final : public ResourceHolderBase {
public:
    explicit ResourceHolder(T initial) : value(std::move(initial)) {}
    T value;
};

// What a system sees when it asks for a resource nobody inserted.
[[noreturn]] void throw_missing_resource(std::string_view type_name);

}  // namespace detail

class Resources {
public:
    Resources() = default;
    Resources(const Resources&) = delete;
    Resources& operator=(const Resources&) = delete;
    ~Resources();

    // Stores `value`; an existing resource of the type is replaced in its place (references to it end).
    template <class T>
    T& insert(T value) {
        static_assert(std::is_object_v<T> && !std::is_const_v<T>, "a resource type is a plain object type");
        const std::type_index key(typeid(T));
        auto holder = std::make_unique<detail::ResourceHolder<T>>(std::move(value));
        T& stored = holder->value;
        const auto existing = slots_.find(key);
        if (existing != slots_.end()) {
            existing->second = std::move(holder);
        } else {
            slots_.emplace(key, std::move(holder));
            order_.push_back(key);
        }
        return stored;
    }

    // The resource, or a default-constructed one inserted now. Lets several plugins ask for the same resource.
    template <class T>
    T& init() {
        if (T* found = try_get<T>()) {
            return *found;
        }
        return insert<T>(T{});
    }

    // `T` may be const-qualified: `get<const FixedTime>()` is read-only access.
    template <class T>
    [[nodiscard]] T& get() {
        T* found = try_get<T>();
        if (found == nullptr) {
            detail::throw_missing_resource(type_name<std::remove_const_t<T>>());
        }
        return *found;
    }

    template <class T>
    [[nodiscard]] T* try_get() {
        using Stored = std::remove_const_t<T>;
        const auto found = slots_.find(std::type_index(typeid(Stored)));
        if (found == slots_.end()) {
            return nullptr;
        }
        return &static_cast<detail::ResourceHolder<Stored>&>(*found->second).value;
    }

    template <class T>
    [[nodiscard]] bool contains() {
        return try_get<T>() != nullptr;
    }

    // Destroys the resource of type `T` (a network client drops its record store); true if there was one. References
    // to it end.
    template <class T>
    bool remove() {
        const std::type_index key(typeid(std::remove_const_t<T>));
        const auto existing = slots_.find(key);
        if (existing == slots_.end()) {
            return false;
        }
        slots_.erase(existing);
        order_.erase(std::ranges::find(order_, key));
        return true;
    }

private:
    std::unordered_map<std::type_index, std::unique_ptr<detail::ResourceHolderBase>> slots_;
    std::vector<std::type_index> order_;
};

}  // namespace retreat::engine_api
