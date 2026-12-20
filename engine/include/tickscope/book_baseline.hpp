// Baseline L3 order book: the standard way most implementations are written.
//
//   orders   std::unordered_map<OrderID, Order>          O(1) lookup by id
//   levels   std::map<price, Level> per security & side  sorted price levels
//   queue    std::list per level, ordered by MDOrderPriority (lower = earlier), O(1) unlink
//
// Queue rule (CME price-time priority, as published in MDOrderPriority):
//   new order                       -> placed by its priority (normally the back of the queue)
//   change, same price and priority -> keeps its place (e.g. quantity reduced, partial fill)
//   change of price or priority     -> leaves its place, re-queued by the new priority
//
// Every container allocates on the heap through the default allocator. This is the
// reference that later versions (flat arrays, pools, custom hash) are measured against.
#pragma once
#include <algorithm>
#include <cstdint>
#include <functional>
#include <iterator>
#include <list>
#include <map>
#include <unordered_map>

#include "mdp3.hpp"

namespace tickscope {

struct BookStats {
    uint64_t n_new = 0, n_change = 0, n_delete = 0;
    uint64_t new_existing = 0, change_unknown = 0, delete_unknown = 0;
    uint64_t change_in_place = 0;   // changes that kept their queue position
};

// Order seen through the queue-inspection API (viewer, queue validation).
struct QueuedOrder {
    uint64_t order_id;
    uint64_t priority;
    int32_t qty;
};

class BaselineBook {
public:
    struct Level {
        int64_t qty = 0;
        int32_t count = 0;
        std::list<QueuedOrder> queue;         // ordered by priority, front = next to fill
    };
    using BidMap = std::map<int64_t, Level, std::greater<int64_t>>;
    using AskMap = std::map<int64_t, Level>;

    struct Security {
        BidMap bids;
        AskMap asks;
    };

    struct Order {
        int32_t security_id;
        uint8_t side;
        int64_t price;
        int32_t qty;
        uint64_t priority;
        std::list<QueuedOrder>::iterator pos; // position in its level's queue
    };

    void apply(const OrderEvent& e) {
        auto it = orders_.find(e.order_id);
        switch (e.action) {
        case NEW:
            if (it != orders_.end()) {         // re-add of a live id: treat as replace
                remove_from_level(it->second, e.order_id);
                orders_.erase(it);
                ++stats_.new_existing;
            }
            insert(e);
            ++stats_.n_new;
            break;
        case CHANGE:
            if (it == orders_.end()) {         // order resting before the capture started
                insert(e);
                ++stats_.change_unknown;
                return;
            }
            {
                Order& o = it->second;
                const bool same_place = o.side == e.side && o.price == e.price &&
                                        (e.priority == UINT64_NULL || e.priority == o.priority);
                if (same_place) {              // keeps its queue position: only the size changes
                    Level* l = level_mut(o.security_id, o.side, o.price);
                    l->qty += e.qty - o.qty;
                    o.qty = e.qty;
                    o.pos->qty = e.qty;
                    ++stats_.change_in_place;
                } else {
                    remove_from_level(o, e.order_id);
                    o.side = e.side;           // security stays the order's own
                    o.price = e.price;
                    o.qty = e.qty;
                    if (e.priority != UINT64_NULL) o.priority = e.priority;
                    add_to_level(o, e.order_id);
                }
            }
            ++stats_.n_change;
            break;
        case DELETE:
            if (it == orders_.end()) { ++stats_.delete_unknown; return; }
            remove_from_level(it->second, e.order_id);
            orders_.erase(it);
            ++stats_.n_delete;
            break;
        default:
            break;
        }
    }

    // Aggregate at one price; nullptr if the level does not exist.
    const Level* level(int32_t sid, uint8_t side, int64_t px) const {
        auto s = secs_.find(sid);
        if (s == secs_.end()) return nullptr;
        if (side == BID) {
            auto l = s->second.bids.find(px);
            return l == s->second.bids.end() ? nullptr : &l->second;
        }
        auto l = s->second.asks.find(px);
        return l == s->second.asks.end() ? nullptr : &l->second;
    }

    // Best price and its quantity; false if that side is empty.
    bool best(int32_t sid, uint8_t side, int64_t& px, int64_t& qty) const {
        auto s = secs_.find(sid);
        if (s == secs_.end()) return false;
        if (side == BID) {
            if (s->second.bids.empty()) return false;
            px = s->second.bids.begin()->first;
            qty = s->second.bids.begin()->second.qty;
        } else {
            if (s->second.asks.empty()) return false;
            px = s->second.asks.begin()->first;
            qty = s->second.asks.begin()->second.qty;
        }
        return true;
    }

    size_t resting_orders() const { return orders_.size(); }
    const BookStats& stats() const { return stats_; }

    // ---- queue inspection (viewer and queue validation; not on the timed path) ----

    // Up to n levels from the best price outward: f(price, qty, count).
    template <class F>
    void for_each_level(int32_t sid, uint8_t side, int n, F f) const {
        auto s = secs_.find(sid);
        if (s == secs_.end()) return;
        auto walk = [&](const auto& m) {
            for (auto it = m.begin(); it != m.end() && n-- > 0; ++it) f(it->first, it->second.qty, it->second.count);
        };
        if (side == BID) walk(s->second.bids);
        else walk(s->second.asks);
    }

    // Orders at one price, front of the queue first: f(const QueuedOrder&).
    template <class F>
    void for_each_order(int32_t sid, uint8_t side, int64_t px, F f) const {
        if (const Level* l = level(sid, side, px))
            for (const auto& q : l->queue) f(q);
    }

    // Where an order rests; false if unknown.
    bool locate(uint64_t oid, int32_t& sid, uint8_t& side, int64_t& px, uint64_t* prio = nullptr) const {
        auto it = orders_.find(oid);
        if (it == orders_.end()) return false;
        sid = it->second.security_id; side = it->second.side; px = it->second.price;
        if (prio) *prio = it->second.priority;
        return true;
    }

    // Orders ahead of oid in its queue, not counting the ids in skip[]; -1 if unknown.
    int orders_ahead(uint64_t oid, const uint64_t* skip, int n_skip) const {
        auto it = orders_.find(oid);
        if (it == orders_.end()) return -1;
        const Level* l = level(it->second.security_id, it->second.side, it->second.price);
        int ahead = 0;
        for (auto q = l->queue.begin(); q != it->second.pos; ++q)
            if (std::find(skip, skip + n_skip, q->order_id) == skip + n_skip) ++ahead;
        return ahead;
    }

private:
    Level* level_mut(int32_t sid, uint8_t side, int64_t px) { return const_cast<Level*>(level(sid, side, px)); }

    void insert(const OrderEvent& e) {
        Order& o = orders_[e.order_id];
        o = Order{e.security_id, e.side, e.price, e.qty, e.priority, {}};
        add_to_level(o, e.order_id);
    }

    template <class M>
    static void add(M& book, Order& o, uint64_t oid) {
        Level& l = book[o.price];
        l.qty += o.qty;
        l.count += 1;
        auto at = l.queue.end();               // by priority; nearly always the back
        while (at != l.queue.begin() && std::prev(at)->priority > o.priority) --at;
        o.pos = l.queue.insert(at, QueuedOrder{oid, o.priority, o.qty});
    }

    template <class M>
    static void remove(M& book, Order& o) {
        auto l = book.find(o.price);
        if (l == book.end()) return;
        l->second.qty -= o.qty;
        l->second.count -= 1;
        l->second.queue.erase(o.pos);
        if (l->second.count <= 0) book.erase(l);
    }

    void add_to_level(Order& o, uint64_t oid) {
        Security& s = secs_[o.security_id];
        if (o.side == BID) add(s.bids, o, oid);
        else add(s.asks, o, oid);
    }

    void remove_from_level(Order& o, uint64_t) {
        Security& s = secs_[o.security_id];
        if (o.side == BID) remove(s.bids, o);
        else remove(s.asks, o);
    }

    std::unordered_map<uint64_t, Order> orders_;
    std::unordered_map<int32_t, Security> secs_;
    BookStats stats_;
};

}  // namespace tickscope
