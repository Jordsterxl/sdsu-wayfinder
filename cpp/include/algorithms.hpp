#pragma once

// Hand-written sorting and searching algorithms used by the Wayfinder.
//
//   merge_sort         stable O(n log n) sort; ranks search results and orders
//                      nearest-restroom candidates by distance
//   lower_bound_index  binary search, O(log n); finds where a prefix starts
//                      in the sorted search index

#include <cstddef>
#include <utility>
#include <vector>

namespace wayfinder::algo {

namespace detail {

template <class T, class Less>
void merge_sort_range(std::vector<T>& items, std::vector<T>& buffer, std::size_t lo, std::size_t hi, Less& less) {
    if (hi - lo < 2) return;
    const std::size_t mid = lo + (hi - lo) / 2;
    merge_sort_range(items, buffer, lo, mid, less);
    merge_sort_range(items, buffer, mid, hi, less);
    if (!less(items[mid], items[mid - 1])) return;  // halves already in order

    // Merge the two sorted halves into the buffer. Taking from the left half
    // on ties is what makes the sort stable.
    std::size_t left = lo, right = mid, out = lo;
    while (left < mid && right < hi) {
        if (less(items[right], items[left])) buffer[out++] = std::move(items[right++]);
        else buffer[out++] = std::move(items[left++]);
    }
    while (left < mid) buffer[out++] = std::move(items[left++]);
    while (right < hi) buffer[out++] = std::move(items[right++]);
    for (std::size_t i = lo; i < hi; ++i) items[i] = std::move(buffer[i]);
}

}  // namespace detail

// Stable top-down merge sort. Time O(n log n), extra space O(n).
// `less(a, b)` must return true when a belongs before b.
template <class T, class Less>
void merge_sort(std::vector<T>& items, Less less) {
    if (items.size() < 2) return;
    std::vector<T> buffer(items.size());
    detail::merge_sort_range(items, buffer, 0, items.size(), less);
}

// Binary search: index of the first element that is NOT less than `key`
// (items.size() if there is none). `items` must already be sorted by `less`.
// Time O(log n).
template <class T, class Key, class Less>
std::size_t lower_bound_index(const std::vector<T>& items, const Key& key, Less less) {
    std::size_t lo = 0, hi = items.size();
    while (lo < hi) {
        const std::size_t mid = lo + (hi - lo) / 2;
        if (less(items[mid], key)) lo = mid + 1;
        else hi = mid;
    }
    return lo;
}

}  // namespace wayfinder::algo
