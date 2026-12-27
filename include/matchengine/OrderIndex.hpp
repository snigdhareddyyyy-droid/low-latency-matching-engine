#pragma once

#include <cstddef>
#include <cstdint>
#include <utility>
#include <vector>

#include "OrderPool.hpp"
#include "Types.hpp"

namespace matchengine {

// order_id -> resting OrderNode*, as a flat open-addressing hash table.
//
// std::unordered_map allocates one heap node per entry, so every order that rested
// cost a malloc and every order that left cost a free. Here all entries sit in one
// contiguous array: insert and erase only write into slots that already exist. The
// array allocates only when it doubles, i.e. when the book reaches a new peak
// number of resting orders.
//
//  - Linear probing: on a collision, try the next slot. Slots are 16 bytes, so four
//    share a cache line and a short probe usually costs one cache miss.
//  - At most half full, which keeps probe runs short.
//  - Erase shifts later entries back into the hole instead of leaving a "deleted"
//    marker. Markers would pile up under constant submit/cancel and slow lookups.
//  - Order ids are usually sequential or share a pattern, so they are multiplied by
//    a large odd constant and the TOP bits pick the slot (Fibonacci hashing).
class OrderIndex {
public:
    OrderIndex() : slots_(std::size_t{1} << kInitialBits), shift_(64 - kInitialBits) {}

    std::size_t size() const noexcept { return size_; }

    // The resting node for `id`, or nullptr if there is none.
    OrderNode* find(OrderId id) const noexcept {
        for (std::size_t i = home(id); slots_[i].node != nullptr; i = next(i)) {
            if (slots_[i].id == id) return slots_[i].node;
        }
        return nullptr;
    }

    bool contains(OrderId id) const noexcept { return find(id) != nullptr; }

    // Preconditions: `id` is not present and `node` is not nullptr.
    void insert(OrderId id, OrderNode* node) {
        if ((size_ + 1) * 2 > slots_.size()) grow();
        place(id, node);
        ++size_;
    }

    // Remove `id` and return its node, or nullptr if it was not present.
    OrderNode* erase(OrderId id) noexcept {
        std::size_t i = home(id);
        while (slots_[i].node != nullptr && slots_[i].id != id) i = next(i);
        OrderNode* const removed = slots_[i].node;
        if (removed == nullptr) return nullptr;

        // Close the hole at i. An entry further along the run may move back into it
        // only if that does not put the entry before its own home slot, where find()
        // would never look.
        const std::size_t mask = slots_.size() - 1;
        for (std::size_t j = next(i); slots_[j].node != nullptr; j = next(j)) {
            const std::size_t from_home = (j - home(slots_[j].id)) & mask;
            const std::size_t from_hole = (j - i) & mask;
            if (from_home >= from_hole) {
                slots_[i] = slots_[j];
                i = j;
            }
        }
        slots_[i].node = nullptr;
        --size_;
        return removed;
    }

private:
    static constexpr int kInitialBits = 10;   // 1024 slots = 16 KB

    struct Slot {
        OrderId    id   = 0;
        OrderNode* node = nullptr;            // nullptr == empty (0 is a valid id)
    };

    std::size_t home(OrderId id) const noexcept {
        return static_cast<std::size_t>((id * 0x9E3779B97F4A7C15ULL) >> shift_);
    }
    std::size_t next(std::size_t i) const noexcept { return (i + 1) & (slots_.size() - 1); }

    void place(OrderId id, OrderNode* node) noexcept {
        std::size_t i = home(id);
        while (slots_[i].node != nullptr) i = next(i);
        slots_[i] = Slot{id, node};
    }

    void grow() {
        std::vector<Slot> old(slots_.size() * 2);
        std::swap(old, slots_);
        --shift_;
        for (const Slot& s : old) {
            if (s.node != nullptr) place(s.id, s.node);
        }
    }

    std::vector<Slot> slots_;                 // size is always a power of two
    std::size_t       size_ = 0;
    int               shift_;                 // 64 - log2(slots_.size())
};

} // namespace matchengine
