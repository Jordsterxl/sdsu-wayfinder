#pragma once

// Server-side place search for the "To" box.
//
// At start-up every searchable place contributes one or more keys (room
// number, room digits, building code, building name). The keys are sorted
// once with our merge sort. A query then uses binary search (lower bound) to
// jump to the first key that starts with the typed text and reads forward
// while the prefix still matches: O(log K + matches) instead of scanning all
// places. Only when the prefix pass finds fewer results than requested do we
// fall back to a linear substring scan. Results are ranked with merge sort by
// score (high first) and then by a natural label order (GMCS 2 < GMCS 10).
//
// The scoring rules are the same ones the browser uses in offline demo mode
// (frontend/js/app.js searchPlaces), so both modes rank results identically.

#include "algorithms.hpp"
#include "wayfinder_core.hpp"

#include <cctype>
#include <string>
#include <unordered_map>
#include <vector>

namespace wayfinder {

struct SearchHit {
    int node = -1;
    int score = 0;
};

class PlaceSearchIndex {
public:
    enum class KeyKind { RoomId, RoomDigits, BuildingCode, BuildingName };
    struct Key {
        std::string text;
        KeyKind kind;
        int node;
    };

    // Upper-case letters and digits only: "gmcs-314" -> "GMCS314".
    static std::string norm(const std::string& value) {
        std::string out;
        for (unsigned char c : value) {
            if (std::isalnum(c)) out.push_back(static_cast<char>(std::toupper(c)));
        }
        return out;
    }

    // "Geology Math and Computer Science (GMCS)" -> "GMCS"; "" if no code.
    static std::string building_code(const std::string& label) {
        std::size_t end = label.size();
        while (end > 0 && std::isspace(static_cast<unsigned char>(label[end - 1]))) --end;
        if (end < 3 || label[end - 1] != ')') return "";
        const std::size_t open = label.rfind('(', end - 1);
        if (open == std::string::npos) return "";
        const std::string code = label.substr(open + 1, end - 1 - open - 1);
        if (code.empty() || code.size() > 10 || !std::isupper(static_cast<unsigned char>(code[0]))) return "";
        for (unsigned char c : code) {
            if (!(std::isupper(c) || std::isdigit(c) || c == '/' || c == '&' || c == '-')) return "";
        }
        return code;
    }

    // Case-insensitive order in which digit runs compare as numbers.
    static bool natural_less(const std::string& a, const std::string& b) {
        std::size_t i = 0, j = 0;
        while (i < a.size() && j < b.size()) {
            const unsigned char ca = static_cast<unsigned char>(a[i]);
            const unsigned char cb = static_cast<unsigned char>(b[j]);
            if (std::isdigit(ca) && std::isdigit(cb)) {
                std::size_t i2 = i, j2 = j;
                while (i2 < a.size() && a[i2] == '0') ++i2;
                while (j2 < b.size() && b[j2] == '0') ++j2;
                std::size_t i3 = i2, j3 = j2;
                while (i3 < a.size() && std::isdigit(static_cast<unsigned char>(a[i3]))) ++i3;
                while (j3 < b.size() && std::isdigit(static_cast<unsigned char>(b[j3]))) ++j3;
                if (i3 - i2 != j3 - j2) return i3 - i2 < j3 - j2;
                const int cmp = a.compare(i2, i3 - i2, b, j2, j3 - j2);
                if (cmp != 0) return cmp < 0;
                i = i3;
                j = j3;
                continue;
            }
            const int la = std::tolower(ca), lb = std::tolower(cb);
            if (la != lb) return la < lb;
            ++i;
            ++j;
        }
        if ((a.size() - i) != (b.size() - j)) return (a.size() - i) < (b.size() - j);
        return a < b;  // deterministic final tie-break
    }

    explicit PlaceSearchIndex(const Graph& graph) : graph_(&graph) {
        const auto& nodes = graph.nodes();
        for (std::size_t i = 0; i < nodes.size(); ++i) {
            const Node& node = nodes[i];
            if (node.type == "building") building_by_id_[node.id] = static_cast<int>(i);
            if (node.type == "room" && !node.parent_building.empty()) ++room_count_[node.parent_building];
        }
        for (std::size_t i = 0; i < nodes.size(); ++i) {
            const Node& node = nodes[i];
            const int index = static_cast<int>(i);
            if (node.type == "room") {
                places_.push_back(index);
                const std::string id = norm(node.label);
                keys_.push_back({id, KeyKind::RoomId, index});
                std::size_t letters = 0;
                while (letters < id.size() && std::isalpha(static_cast<unsigned char>(id[letters]))) ++letters;
                if (letters > 0 && letters < id.size()) keys_.push_back({id.substr(letters), KeyKind::RoomDigits, index});
            } else if (node.type == "building") {
                places_.push_back(index);
                const std::string code = norm(building_code(node.label));
                if (!code.empty()) keys_.push_back({code, KeyKind::BuildingCode, index});
                keys_.push_back({lower(node.label), KeyKind::BuildingName, index});
            } else if (node.type == "restroom" || node.type == "building_level") {
                places_.push_back(index);
            }
        }
        algo::merge_sort(keys_, [](const Key& a, const Key& b) { return a.text < b.text; });
    }

    // Ranked search using the sorted key index (binary search), falling back
    // to a linear substring scan only when needed.
    std::vector<SearchHit> search(const std::string& query, std::size_t limit = 8, bool* used_linear_scan = nullptr) const {
        if (used_linear_scan) *used_linear_scan = false;
        const Query q = make_query(query);
        if (q.nq.empty() || limit == 0) return {};

        std::unordered_map<int, int> best;  // node -> best score
        auto keep = [&](int node, int score) {
            int& slot = best[node];
            if (score > slot) slot = score;
        };
        scan_prefix(q.nq, [&](const Key& key) {
            switch (key.kind) {
                case KeyKind::RoomId: keep(key.node, key.text == q.nq ? 100 : 90); break;
                case KeyKind::RoomDigits: if (std::isdigit(static_cast<unsigned char>(q.nq[0]))) keep(key.node, 80); break;
                case KeyKind::BuildingCode:
                    if (key.text == q.nq) keep(key.node, 98);
                    else if (q.nq.size() >= 2) keep(key.node, 75);
                    break;
                case KeyKind::BuildingName: break;
            }
        });
        scan_prefix(q.ql, [&](const Key& key) {
            if (key.kind == KeyKind::BuildingName) keep(key.node, 70);
        });

        std::vector<SearchHit> hits;
        if (best.size() >= limit) {
            // Every prefix hit scores >= 70 and every substring-only hit
            // scores <= 63, so the prefix hits already contain the top results.
            for (const auto& [node, score] : best) hits.push_back({node, score + building_bonus(node)});
        } else {
            if (used_linear_scan) *used_linear_scan = true;
            hits = linear_hits(q);
        }
        rank(hits);
        if (hits.size() > limit) hits.resize(limit);
        return hits;
    }

    // Reference implementation: score every place one by one, O(P). Used by
    // the tests to prove the indexed search returns exactly the same results.
    std::vector<SearchHit> search_linear(const std::string& query, std::size_t limit = 8) const {
        const Query q = make_query(query);
        if (q.nq.empty() || limit == 0) return {};
        std::vector<SearchHit> hits = linear_hits(q);
        rank(hits);
        if (hits.size() > limit) hits.resize(limit);
        return hits;
    }

    const std::vector<Key>& keys() const { return keys_; }
    std::size_t place_count() const { return places_.size(); }

private:
    struct Query {
        std::string nq;  // normalised (upper-case alphanumerics)
        std::string ql;  // trimmed lower-case text
        bool wants_restroom = false;
    };

    const Graph* graph_;
    std::vector<Key> keys_;
    std::vector<int> places_;
    std::unordered_map<std::string, int> room_count_;
    std::unordered_map<std::string, int> building_by_id_;

    static Query make_query(const std::string& raw) {
        Query q;
        q.nq = norm(raw);
        std::size_t begin = 0, end = raw.size();
        while (begin < end && std::isspace(static_cast<unsigned char>(raw[begin]))) ++begin;
        while (end > begin && std::isspace(static_cast<unsigned char>(raw[end - 1]))) --end;
        q.ql = lower(raw.substr(begin, end - begin));
        for (const char* prefix : {"rest", "bath", "toil", "wc", "loo", "wash", "lav", "men", "women"}) {
            if (q.ql.rfind(prefix, 0) == 0) q.wants_restroom = true;
        }
        return q;
    }

    // Binary search to the first key >= prefix, then walk forward while the
    // keys still start with the prefix.
    template <class Visit>
    void scan_prefix(const std::string& prefix, Visit visit) const {
        if (prefix.empty()) return;
        std::size_t i = algo::lower_bound_index(keys_, prefix, [](const Key& key, const std::string& value) { return key.text < value; });
        for (; i < keys_.size() && keys_[i].text.compare(0, prefix.size(), prefix) == 0; ++i) visit(keys_[i]);
    }

    int building_bonus(int node) const {
        const Node& n = graph_->node(node);
        if (n.type != "building") return 0;
        auto it = room_count_.find(n.id);
        return it != room_count_.end() && it->second > 0 ? 3 : 0;
    }

    int score(int index, const Query& q) const {
        const Node& n = graph_->node(index);
        int s = 0;
        if (n.type == "room") {
            const std::string id = norm(n.label);
            std::size_t letters = 0;
            while (letters < id.size() && std::isalpha(static_cast<unsigned char>(id[letters]))) ++letters;
            const std::string digits = id.substr(letters);
            if (id == q.nq) s = 100;
            else if (id.rfind(q.nq, 0) == 0) s = 90;
            else if (std::isdigit(static_cast<unsigned char>(q.nq[0])) && digits.rfind(q.nq, 0) == 0) s = 80;
            else if (id.find(q.nq) != std::string::npos) s = 55;
        } else if (n.type == "building") {
            const std::string code = norm(building_code(n.label));
            const std::string name = lower(n.label);
            if (!code.empty() && code == q.nq) s = 98;
            else if (!code.empty() && code.rfind(q.nq, 0) == 0 && q.nq.size() >= 2) s = 75;
            else if (name.rfind(q.ql, 0) == 0) s = 70;
            else if (q.ql.size() >= 3 && name.find(q.ql) != std::string::npos) s = 60;
            if (s) s += building_bonus(index);
        } else if (n.type == "restroom") {
            if (q.wants_restroom) {
                s = 40;
                auto it = building_by_id_.find(n.parent_building);
                if (it != building_by_id_.end()) {
                    const std::string building = lower(graph_->node(it->second).label);
                    std::size_t start = 0;
                    while (start <= q.ql.size()) {
                        std::size_t space = q.ql.find(' ', start);
                        if (space == std::string::npos) space = q.ql.size();
                        const std::string word = q.ql.substr(start, space - start);
                        if (word.size() > 2 && building.find(word) != std::string::npos) { s += 20; break; }
                        start = space + 1;
                    }
                }
            }
        } else if (n.type == "building_level") {
            if (q.ql.size() >= 3 && lower(n.label).find(q.ql) != std::string::npos) s = 45;
        }
        return s;
    }

    std::vector<SearchHit> linear_hits(const Query& q) const {
        std::vector<SearchHit> hits;
        for (int index : places_) {
            const int s = score(index, q);
            if (s) hits.push_back({index, s});
        }
        return hits;
    }

    void rank(std::vector<SearchHit>& hits) const {
        const Graph& graph = *graph_;
        algo::merge_sort(hits, [&graph](const SearchHit& a, const SearchHit& b) {
            if (a.score != b.score) return a.score > b.score;
            const std::string& la = graph.node(a.node).label;
            const std::string& lb = graph.node(b.node).label;
            if (natural_less(la, lb)) return true;
            if (natural_less(lb, la)) return false;
            return a.node < b.node;
        });
    }
};

}  // namespace wayfinder
