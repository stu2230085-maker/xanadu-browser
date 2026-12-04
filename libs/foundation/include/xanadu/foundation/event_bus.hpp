#pragma once

#include <cstdint>
#include <functional>
#include <typeindex>
#include <unordered_map>
#include <vector>

namespace xanadu::foundation {

// Lightweight synchronous type-safe in-process EventBus (main-thread owned).
class EventBus {
public:
    using SubscriptionId = std::uint64_t;

    template <typename EventT>
    SubscriptionId subscribe(std::function<void(const EventT&)> handler) {
        const SubscriptionId id = next_id_++;
        auto& list = handlers_[std::type_index(typeid(EventT))];
        list.push_back(Entry{
            id,
            [fn = std::move(handler)](const void* raw) {
                fn(*static_cast<const EventT*>(raw));
            }
        });
        return id;
    }

    template <typename EventT>
    void publish(const EventT& event) const {
        auto it = handlers_.find(std::type_index(typeid(EventT)));
        if (it == handlers_.end()) return;
        const auto snapshot = it->second; // Copy so handlers may safely subscribe/unsubscribe
        for (const auto& entry : snapshot) {
            entry.callback(&event);
        }
    }

    void unsubscribe(SubscriptionId id) {
        for (auto& [_, list] : handlers_) {
            std::erase_if(list, [id](const Entry& e) { return e.id == id; });
        }
    }

private:
    struct Entry {
        SubscriptionId id{0};
        std::function<void(const void*)> callback;
    };

    SubscriptionId next_id_{1};
    std::unordered_map<std::type_index, std::vector<Entry>> handlers_;
};

} // namespace xanadu::foundation
