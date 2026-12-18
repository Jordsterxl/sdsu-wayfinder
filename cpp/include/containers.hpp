#pragma once

// Two small containers used by the Wayfinder server.
//
//   LruCache<K, V>  least-recently-used cache = hand-written doubly linked
//                   list (recency order) + std::unordered_map (key -> list
//                   node). get/put/evict are all O(1) on average.
//   WorkQueue<T>    bounded FIFO queue (std::queue) shared by threads. The
//                   accept loop pushes sockets, worker threads pop them in
//                   arrival order.

#include <condition_variable>
#include <cstddef>
#include <mutex>
#include <queue>
#include <stdexcept>
#include <unordered_map>
#include <utility>
#include <vector>

namespace wayfinder {

template <class K, class V>
class LruCache {
    // One node of the doubly linked list. head_ is the most recently used
    // entry, tail_ the least recently used one (the next to be evicted).
    struct Entry {
        K key;
        V value;
        Entry* prev = nullptr;
        Entry* next = nullptr;
        Entry(K k, V v) : key(std::move(k)), value(std::move(v)) {}
    };

    Entry* head_ = nullptr;
    Entry* tail_ = nullptr;
    std::unordered_map<K, Entry*> index_;
    std::size_t capacity_;
    std::size_t hits_ = 0;
    std::size_t misses_ = 0;
    std::size_t evictions_ = 0;

    void unlink(Entry* entry) {
        if (entry->prev) entry->prev->next = entry->next; else head_ = entry->next;
        if (entry->next) entry->next->prev = entry->prev; else tail_ = entry->prev;
        entry->prev = entry->next = nullptr;
    }

    void push_front(Entry* entry) {
        entry->prev = nullptr;
        entry->next = head_;
        if (head_) head_->prev = entry;
        head_ = entry;
        if (!tail_) tail_ = entry;
    }

public:
    explicit LruCache(std::size_t capacity) : capacity_(capacity) {
        if (capacity == 0) throw std::invalid_argument("LruCache capacity must be at least 1.");
    }
    ~LruCache() { clear(); }
    LruCache(const LruCache&) = delete;
    LruCache& operator=(const LruCache&) = delete;

    // Copy the cached value into `out` and mark it most recently used.
    bool get(const K& key, V& out) {
        auto it = index_.find(key);
        if (it == index_.end()) { ++misses_; return false; }
        ++hits_;
        Entry* entry = it->second;
        unlink(entry);
        push_front(entry);
        out = entry->value;
        return true;
    }

    // Insert or replace; evicts the least recently used entry when full.
    void put(const K& key, V value) {
        auto it = index_.find(key);
        if (it != index_.end()) {
            Entry* entry = it->second;
            entry->value = std::move(value);
            unlink(entry);
            push_front(entry);
            return;
        }
        if (index_.size() >= capacity_) {
            Entry* victim = tail_;
            unlink(victim);
            index_.erase(victim->key);
            delete victim;
            ++evictions_;
        }
        Entry* entry = new Entry(key, std::move(value));
        push_front(entry);
        index_.emplace(key, entry);
    }

    bool contains(const K& key) const { return index_.find(key) != index_.end(); }

    void clear() {
        Entry* entry = head_;
        while (entry) {
            Entry* next = entry->next;
            delete entry;
            entry = next;
        }
        head_ = tail_ = nullptr;
        index_.clear();
    }

    // Keys from most to least recently used (walks the linked list).
    std::vector<K> keys_by_recency() const {
        std::vector<K> keys;
        for (const Entry* entry = head_; entry; entry = entry->next) keys.push_back(entry->key);
        return keys;
    }

    std::size_t size() const { return index_.size(); }
    std::size_t capacity() const { return capacity_; }
    std::size_t hits() const { return hits_; }
    std::size_t misses() const { return misses_; }
    std::size_t evictions() const { return evictions_; }
};

template <class T>
class WorkQueue {
    std::queue<T> items_;
    std::size_t capacity_;
    bool closed_ = false;
    mutable std::mutex mutex_;
    std::condition_variable ready_;

public:
    explicit WorkQueue(std::size_t capacity) : capacity_(capacity) {
        if (capacity == 0) throw std::invalid_argument("WorkQueue capacity must be at least 1.");
    }

    // Enqueue at the back. Returns false (and leaves `item` with the caller)
    // when the queue is full or closed, so the caller can reject the work.
    bool try_push(T item) {
        {
            std::lock_guard<std::mutex> lock(mutex_);
            if (closed_ || items_.size() >= capacity_) return false;
            items_.push(std::move(item));
        }
        ready_.notify_one();
        return true;
    }

    // Block until an item is available, then dequeue from the front.
    // Returns false once the queue is closed and empty.
    bool pop(T& out) {
        std::unique_lock<std::mutex> lock(mutex_);
        ready_.wait(lock, [this] { return closed_ || !items_.empty(); });
        if (items_.empty()) return false;
        out = std::move(items_.front());
        items_.pop();
        return true;
    }

    void close() {
        {
            std::lock_guard<std::mutex> lock(mutex_);
            closed_ = true;
        }
        ready_.notify_all();
    }

    std::size_t size() const {
        std::lock_guard<std::mutex> lock(mutex_);
        return items_.size();
    }
    std::size_t capacity() const { return capacity_; }
};

}  // namespace wayfinder
